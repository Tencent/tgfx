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
#include <vector>
#include "core/utils/PictureUtils.h"
#include "layers/BackgroundHandler.h"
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

}  // namespace

OffscreenResult OffscreenRenderer::RenderContent(Layer* layer, const DrawArgs& args,
                                                 const Matrix& contentMatrix,
                                                 const std::optional<Rect>& clipBounds) {
  bool hasFilter = !args.excludeEffects && !layer->filters().empty();
  auto mappedClipBounds = clipBounds;
  if (hasFilter && mappedClipBounds.has_value()) {
    mappedClipBounds = layer->mapOutputBoundsToInput(*mappedClipBounds, 1.0f);
  }
  auto inputBounds = layer->computeContentBounds(mappedClipBounds, args.excludeEffects, true);
  if (!inputBounds.has_value() || inputBounds->isEmpty()) {
    return {};
  }

  DrawArgs contentArgs = args;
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
  auto inputBounds = layer->computeContentBounds(clipBounds, true, true);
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
      return RenderPassThroughOnSurface(layer, args, std::move(surface), backdrop, parentMatrix,
                                        surfaceRect, *inputBounds);
    }
  }
  return RenderPassThroughOnPicture(layer, args, backdrop, parentMatrix, surfaceRect);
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
