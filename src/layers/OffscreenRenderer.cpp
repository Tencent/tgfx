/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "layers/OffscreenRenderer.h"
#include <cmath>
#include <vector>
#include "core/Matrix3DUtils.h"
#include "core/images/RasterizedImage.h"
#include "core/utils/MathExtra.h"
#include "core/utils/PictureUtils.h"
#include "gpu/FilterEvaluationContext.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/proxies/TextureProxy.h"
#include "layers/BackgroundHandler.h"
#include "layers/FrameRenderCache.h"
#include "layers/filters/FilterWindowSupport.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/Layer.h"

namespace tgfx {

namespace {

std::shared_ptr<Image> SnapshotOf(Canvas* canvas) {
  auto surface = canvas->getSurface();
  if (surface == nullptr) {
    return nullptr;
  }
  return surface->makeImageSnapshot();
}

void SeedBackdrop(Canvas* canvas, const std::shared_ptr<Image>& backdrop, const Rect& surfaceRect) {
  canvas->save();
  canvas->resetMatrix();
  canvas->drawImageRect(
      backdrop, surfaceRect, Rect::MakeWH(surfaceRect.width(), surfaceRect.height()),
      SamplingOptions(FilterMode::Nearest, MipmapMode::None), nullptr, SrcRectConstraint::Strict);
  canvas->restore();
}

Point GetScaledImageOrigin(const Matrix& imageMatrix, float imageScale) {
  // imageMatrix maps image pixels to layer-local coordinates; return the origin in density pixels.
  auto origin = imageMatrix.mapXY(0.0f, 0.0f);
  return Point::Make(origin.x * imageScale, origin.y * imageScale);
}

double RectArea(const Rect& rect) {
  return static_cast<double>(rect.width()) * static_cast<double>(rect.height());
}

bool CanShareFilterEvaluation(const Layer* layer) {
  for (const auto& filter : layer->filters()) {
    if (filter != nullptr && !IsWindowInvariantFilter(filter.get())) {
      return false;
    }
  }
  return true;
}

/**
 * Transient wrapper that gives every tile of a frame-local layer group the same materialization
 * region and filter evaluation context. RasterizedImage supplies the full-image cache fallback,
 * while asFragmentProcessor() specializes the shared per-tile evaluation. The wrapper is never
 * exposed outside the current frame.
 */
class SharedFrameImage : public RasterizedImage {
 public:
  static std::shared_ptr<SharedFrameImage> Make(
      std::shared_ptr<Image> source, const Rect& materializationRect,
      std::shared_ptr<FilterEvaluationContext> filterContext) {
    if (source == nullptr || filterContext == nullptr || materializationRect.isEmpty()) {
      return nullptr;
    }
    auto image = std::shared_ptr<SharedFrameImage>(
        new SharedFrameImage(std::move(source), materializationRect, std::move(filterContext)));
    image->weakThis = image;
    return image;
  }

 protected:
  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override {
    if (getSource() == nullptr || filterContext == nullptr) {
      return nullptr;
    }
    auto fallback = [&]() {
      auto fallbackArgs = args;
      fallbackArgs.materializationRect = {};
      if (fallbackArgs.filterContext == filterContext.get()) {
        fallbackArgs.filterContext = nullptr;
      }
      return FragmentProcessor::Make(getSource(), fallbackArgs, samplingArgs, uvMatrix);
    };
    // Filtered layer results are already scaled to the frame's raster density. Preserve the
    // ordinary per-draw resampling path when a caller asks for a different scale.
    if (filterContext->hasError() || filterContext->shouldFallback() ||
        !FloatNearlyEqual(args.drawScale, 1.0f)) {
      return fallback();
    }
    auto sharedArgs = args;
    sharedArgs.materializationRect = materializationRect;
    sharedArgs.filterContext = filterContext.get();
    FilterEvaluationContext::Scope sharedAttempt(filterContext.get());
    auto processor = FragmentProcessor::Make(getSource(), sharedArgs, samplingArgs, uvMatrix);
    if (processor != nullptr && !sharedAttempt.failed()) {
      return processor;
    }
    sharedAttempt.dismiss();
    filterContext->markFallback();
    return fallback();
  }

 private:
  SharedFrameImage(std::shared_ptr<Image> source, const Rect& materializationRect,
                   std::shared_ptr<FilterEvaluationContext> filterContext)
      : RasterizedImage(UniqueKey::Make(), std::move(source)),
        materializationRect(materializationRect), filterContext(std::move(filterContext)) {
  }

  Rect materializationRect = {};
  std::shared_ptr<FilterEvaluationContext> filterContext = nullptr;
};

}  // namespace

bool OffscreenRenderer::TryRenderSharedContent(Layer* layer, const DrawArgs& args,
                                               const Matrix& contentMatrix,
                                               OffscreenResult* sharedOutput) {
  auto cache = args.frameRenderCache;
  auto hasActiveBackgroundHandler =
      args.backgroundHandler != nullptr && args.backgroundHandler != BackgroundHandler::NoOp();
  if (cache == nullptr || args.context == nullptr || args.render3DContext != nullptr ||
      args.opaqueContext != nullptr ||
      (hasActiveBackgroundHandler && args.backgroundHandler->asCapturer() != nullptr) ||
      contentMatrix.hasPerspective() || !CanShareFilterEvaluation(layer) ||
      !Matrix3DUtils::IsMatrix3DAffine(layer->getGlobalMatrix()) ||
      (hasActiveBackgroundHandler && layer->hasBackgroundStyle(1.0f))) {
    return false;
  }
  auto contentScale = contentMatrix.getMaxScale();
  if (!std::isfinite(contentScale) || contentScale <= 0.0f) {
    return false;
  }
  FrameLayerKey key = {layer, args.renderFlags, args.dstColorSpace.get(), contentScale};
  if (const auto* cached = cache->findLayerResult(key)) {
    if (cached->image != nullptr) {
      sharedOutput->image = cached->image;
      sharedOutput->imageMatrix = cached->imageMatrix;
      return true;
    }
    return false;
  }

  FrameLayerResult perTile = {};
  const auto& worldRects = cache->getTileRects();
  if (worldRects.size() < 2) {
    cache->setLayerResult(key, perTile);
    return false;
  }
  auto globalToLocal = Matrix::I();
  if (!layer->getGlobalMatrix().asMatrix().invert(&globalToLocal)) {
    cache->setLayerResult(key, perTile);
    return false;
  }

  std::vector<Rect> tileClips = {};
  tileClips.reserve(worldRects.size());
  auto sharedClip = Rect::MakeEmpty();
  double individualArea = 0.0;
  for (const auto& worldRect : worldRects) {
    auto localClip = globalToLocal.mapRect(worldRect);
    localClip.roundOut();
    auto inputBounds = layer->computeContentBounds(localClip, false);
    if (!inputBounds.has_value() || inputBounds->isEmpty()) {
      continue;
    }
    sharedClip.join(localClip);
    individualArea += RectArea(*inputBounds);
    tileClips.push_back(localClip);
  }
  if (tileClips.size() < 2) {
    cache->setLayerResult(key, perTile);
    return false;
  }

  auto sharedInput = layer->computeContentBounds(sharedClip, false);
  if (!sharedInput.has_value() || sharedInput->isEmpty() ||
      RectArea(*sharedInput) > individualArea) {
    cache->setLayerResult(key, perTile);
    return false;
  }

  auto density = Matrix::MakeScale(contentScale, contentScale);
  auto sharedImageClip = density.mapRect(*sharedInput);
  sharedImageClip.roundOut();
  auto maxTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  auto maxTextureSize = static_cast<float>(maxTextureDimension);
  if (sharedImageClip.isEmpty() || sharedImageClip.width() > maxTextureSize ||
      sharedImageClip.height() > maxTextureSize) {
    cache->setLayerResult(key, perTile);
    return false;
  }

  DrawArgs sharedArgs = args;
  sharedArgs.frameRenderCache = nullptr;
  // The shared recording has a different clip and density from the capture unit, so it cannot reuse
  // render-local 3D fragment snapshots.
  sharedArgs.fragmentSequences = nullptr;
  // A subtree without background styles cannot touch the consumer's snapshot cursor, so its shared
  // recording can use NoOp without changing the rendered result.
  if (hasActiveBackgroundHandler) {
    sharedArgs.backgroundHandler = BackgroundHandler::NoOp();
  }
  auto sharedResult =
      OffscreenRenderer::RenderContent(layer, sharedArgs, contentMatrix, sharedClip);
  if (sharedResult.image == nullptr || sharedResult.image->width() > maxTextureDimension ||
      sharedResult.image->height() > maxTextureDimension) {
    cache->setLayerResult(key, perTile);
    return false;
  }

  auto localToImage = Matrix::I();
  if (!sharedResult.imageMatrix.invert(&localToImage)) {
    cache->setLayerResult(key, perTile);
    return false;
  }
  auto imageBounds = Rect::MakeWH(static_cast<float>(sharedResult.image->width()),
                                  static_cast<float>(sharedResult.image->height()));
  auto materializationRect = Rect::MakeEmpty();
  for (const auto& tileClip : tileClips) {
    auto rect = localToImage.mapRect(tileClip);
    rect.roundOut();
    if (rect.intersect(imageBounds)) {
      materializationRect.join(rect);
    }
  }
  if (materializationRect.isEmpty()) {
    cache->setLayerResult(key, perTile);
    return false;
  }

  auto filterContext = std::make_shared<FilterEvaluationContext>();
  auto sharedImage =
      SharedFrameImage::Make(sharedResult.image, materializationRect, std::move(filterContext));
  if (sharedImage == nullptr) {
    cache->setLayerResult(key, perTile);
    return false;
  }
  FrameLayerResult layerResult = {sharedImage, sharedResult.imageMatrix};
  cache->setLayerResult(key, layerResult);
  sharedOutput->image = std::move(sharedImage);
  sharedOutput->imageMatrix = sharedResult.imageMatrix;
  return true;
}

OffscreenResult OffscreenRenderer::RenderContent(Layer* layer, const DrawArgs& args,
                                                 const Matrix& contentMatrix,
                                                 const std::optional<Rect>& clipBounds) {
  auto inputBounds = layer->computeContentBounds(clipBounds, args.excludeEffects);
  if (!inputBounds.has_value() || inputBounds->isEmpty()) {
    return {};
  }
  bool hasFilter = !args.excludeEffects && !layer->filters().empty();
  if (hasFilter) {
    OffscreenResult sharedResult = {};
    if (TryRenderSharedContent(layer, args, contentMatrix, &sharedResult)) {
      return sharedResult;
    }
  }

  DrawArgs contentArgs = args;
  contentArgs.frameRenderCache = nullptr;
  std::vector<Rect> filterRenderRects = {};
  if (hasFilter) {
    // A filter can sample content outside the visible render rects. Keep the filter input region
    // visible to descendant culling while preserving nullptr/empty as "no culling".
    auto filterInputRect = layer->getGlobalMatrix().asMatrix().mapRect(*inputBounds);
    filterInputRect.roundOut();
    if (args.renderRects != nullptr && !args.renderRects->empty()) {
      filterRenderRects = *args.renderRects;
      filterRenderRects.push_back(filterInputRect);
      contentArgs.renderRects = &filterRenderRects;
    }
  }

  // With filters active, force an isotropic scale so blur / drop-shadow operate in pixel space;
  // otherwise keep the full contentMatrix to preserve rotation/skew fidelity.
  Matrix density = hasFilter
                       ? Matrix::MakeScale(contentMatrix.getMaxScale(), contentMatrix.getMaxScale())
                       : contentMatrix;
  auto imageClip = density.mapRect(*inputBounds);
  imageClip.roundOut();

  // Compute scaled content bounds. The actual input origin is applied before filtering so clipping
  // and tiling cannot reset a geometry-anchored filter's phase.
  auto contentBounds = layer->getScaledContentBounds(density.getMaxScale());

  OffscreenResult result;
  // Need a Surface backing only when a descendant Background-sourced style will read back
  // through this subtree; otherwise a PictureRecorder is cheaper.
  if (args.backgroundHandler != nullptr && args.backgroundHandler->needsSurface(layer) &&
      args.context != nullptr) {
    auto surface =
        Surface::Make(args.context, static_cast<int>(imageClip.width()),
                      static_cast<int>(imageClip.height()), false, 1, false, 0, args.dstColorSpace);
    if (surface != nullptr) {
      result = RenderContentOnSurface(layer, contentArgs, std::move(surface), density, imageClip,
                                      *inputBounds, contentMatrix);
    } else {
      result = RenderContentOnPicture(layer, contentArgs, density, imageClip, contentMatrix);
    }
  } else {
    result = RenderContentOnPicture(layer, contentArgs, density, imageClip, contentMatrix);
  }

  if (result.image == nullptr || !hasFilter) {
    return result;
  }
  auto imageOrigin = GetScaledImageOrigin(result.imageMatrix, density.getMaxScale());
  contentBounds.offset(-imageOrigin.x, -imageOrigin.y);
  Point filterOffset = {};
  result.image = layer->applyFilters(std::move(result.image), density.getMaxScale(), contentBounds,
                                     &filterOffset);
  if (result.image == nullptr) {
    return {};
  }
  result.imageMatrix.preTranslate(filterOffset.x, filterOffset.y);
  return result;
}

OffscreenResult OffscreenRenderer::RenderPassThrough(Layer* layer, const DrawArgs& args,
                                                     Canvas* parentCanvas,
                                                     const std::optional<Rect>& clipBounds) {
  DrawArgs passArgs = args;
  passArgs.frameRenderCache = nullptr;
  auto inputBounds = layer->computeContentBounds(clipBounds, true);
  if (!inputBounds.has_value() || inputBounds->isEmpty()) {
    return {};
  }
  auto backdrop = SnapshotOf(parentCanvas);
  if (!backdrop) {
    return {};
  }
  auto parentMatrix = parentCanvas->getMatrix();
  auto surfaceRect = parentMatrix.mapRect(*inputBounds);
  surfaceRect.roundOut();
  if (!surfaceRect.intersect(Rect::MakeWH(backdrop->width(), backdrop->height())) ||
      surfaceRect.isEmpty()) {
    return {};
  }

  if (args.context != nullptr) {
    auto surface = Surface::Make(args.context, static_cast<int>(surfaceRect.width()),
                                 static_cast<int>(surfaceRect.height()), false, 1, false, 0,
                                 args.dstColorSpace);
    if (surface != nullptr) {
      return RenderPassThroughOnSurface(layer, passArgs, std::move(surface), backdrop, parentMatrix,
                                        surfaceRect, *inputBounds);
    }
  }
  return RenderPassThroughOnPicture(layer, passArgs, backdrop, parentMatrix, surfaceRect);
}

OffscreenResult OffscreenRenderer::RenderContentOnSurface(
    Layer* layer, const DrawArgs& args, std::shared_ptr<Surface> surface, const Matrix& density,
    const Rect& imageClip, const Rect& inputBounds, const Matrix& contentMatrix) {
  // Translate the basis so (0,0) maps to imageClip.topLeft, giving the allocated pixel grid a
  // canonical origin.
  auto localToSurface = density;
  localToSurface.postTranslate(-imageClip.x(), -imageClip.y());
  auto* canvas = surface->getCanvas();
  canvas->setMatrix(localToSurface);

  auto drawArgs = args;
  std::unique_ptr<BackgroundHandler> subHandler;
  if (args.backgroundHandler != nullptr) {
    subHandler = args.backgroundHandler->createSubHandler(surface.get(), args, inputBounds,
                                                          contentMatrix, localToSurface);
    if (subHandler != nullptr) {
      drawArgs.backgroundHandler = subHandler.get();
      if (auto* rects = subHandler->renderRects()) {
        drawArgs.renderRects = rects;
      }
    }
    // Null sub-handler means the parent handler does not need rebinding for this offscreen
    // subtree (e.g. Consumer keys snapshots by Layer*/Style*, independent of canvas matrix).
  }

  layer->drawDirectly(drawArgs, canvas, 1.0f);

  OffscreenResult result;
  result.image = surface->makeImageSnapshot();
  if (result.image == nullptr) {
    return {};
  }
  if (!localToSurface.invert(&result.imageMatrix)) {
    return {};
  }
  return result;
}

OffscreenResult OffscreenRenderer::RenderContentOnPicture(Layer* layer, const DrawArgs& args,
                                                          const Matrix& density,
                                                          const Rect& imageClip,
                                                          const Matrix& contentMatrix) {
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  if (!imageClip.isEmpty()) {
    canvas->clipRect(imageClip, false);
  }
  canvas->setMatrix(density);

  // The recording canvas starts at the layer-local origin (scaled by density), so a background
  // style drawn during the recording cannot recover the layer's world placement from
  // canvas->getMatrix(). Publish contentMatrix on the capturer instead, but only when the
  // recorded subtree cannot draw a descendant background style (needsSurface is false). When the
  // subtree has descendant background styles, it normally records onto a surface; if that falls
  // back to a picture, the descendants keep using canvas->getMatrix(), which still carries their
  // placement inside the recording. Restore any previous value afterwards so nested offscreen
  // recordings stay balanced.
  auto* capturer = args.backgroundHandler ? args.backgroundHandler->asCapturer() : nullptr;
  if (capturer != nullptr && !capturer->needsSurface(layer)) {
    auto savedMatrix = capturer->captureWorldMatrix();
    // contentMatrix maps layer-local coordinates into the coordinate space of the canvas the
    // capture pass is replaying into (world space on the main surface, or the downsampled
    // background-source space during capture), matching what canvas->getMatrix() would provide
    // on the direct path. The recording pixels themselves (density-scaled) are NOT the space
    // the consumer works in — layer bounds arrive in layer-local coordinates.
    capturer->setCaptureWorldMatrix(contentMatrix);
    layer->drawDirectly(args, canvas, 1.0f);
    capturer->setCaptureWorldMatrix(std::move(savedMatrix));
  } else {
    layer->drawDirectly(args, canvas, 1.0f);
  }

  OffscreenResult result;
  Point offset = {};
  auto dstColorSpace = args.dstColorSpace;
  result.image = PictureUtils::ToImageWithOffset(recorder.finishRecordingAsPicture(), &offset,
                                                 nullptr, std::move(dstColorSpace));
  if (result.image == nullptr) {
    return {};
  }
  if (!density.invert(&result.imageMatrix)) {
    return {};
  }
  result.imageMatrix.preTranslate(offset.x, offset.y);
  return result;
}

OffscreenResult OffscreenRenderer::RenderPassThroughOnSurface(
    Layer* layer, const DrawArgs& args, std::shared_ptr<Surface> surface,
    const std::shared_ptr<Image>& backdrop, const Matrix& parentMatrix, const Rect& surfaceRect,
    const Rect& inputBounds) {
  auto localToSurface = parentMatrix;
  localToSurface.postTranslate(-surfaceRect.x(), -surfaceRect.y());

  auto* canvas = surface->getCanvas();
  SeedBackdrop(canvas, backdrop, surfaceRect);
  canvas->setMatrix(localToSurface);

  auto drawArgs = args;
  std::unique_ptr<BackgroundHandler> subHandler;
  if (args.backgroundHandler != nullptr) {
    subHandler = args.backgroundHandler->createSubHandler(surface.get(), args, inputBounds,
                                                          parentMatrix, localToSurface);
    if (subHandler != nullptr) {
      drawArgs.backgroundHandler = subHandler.get();
      if (auto* rects = subHandler->renderRects()) {
        drawArgs.renderRects = rects;
      }
    }
  }

  layer->drawDirectly(drawArgs, canvas, 1.0f);

  OffscreenResult result;
  result.image = surface->makeImageSnapshot();
  if (result.image == nullptr) {
    return {};
  }
  if (!localToSurface.invert(&result.imageMatrix)) {
    return {};
  }
  return result;
}

OffscreenResult OffscreenRenderer::RenderPassThroughOnPicture(
    Layer* layer, const DrawArgs& args, const std::shared_ptr<Image>& backdrop,
    const Matrix& parentMatrix, const Rect& surfaceRect) {
  auto localToSurface = parentMatrix;
  localToSurface.postTranslate(-surfaceRect.x(), -surfaceRect.y());

  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  canvas->clipRect(Rect::MakeWH(surfaceRect.width(), surfaceRect.height()));
  SeedBackdrop(canvas, backdrop, surfaceRect);
  canvas->setMatrix(localToSurface);

  layer->drawDirectly(args, canvas, 1.0f);

  OffscreenResult result;
  Point offset = {};
  auto dstColorSpace = args.dstColorSpace;
  result.image = PictureUtils::ToImageWithOffset(recorder.finishRecordingAsPicture(), &offset,
                                                 nullptr, std::move(dstColorSpace));
  if (result.image == nullptr) {
    return {};
  }
  if (!localToSurface.invert(&result.imageMatrix)) {
    return {};
  }
  result.imageMatrix.preTranslate(offset.x, offset.y);
  return result;
}

}  // namespace tgfx
