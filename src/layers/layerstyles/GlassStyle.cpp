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

#include "tgfx/layers/layerstyles/GlassStyle.h"
#include <algorithm>
#include <cmath>
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "layers/CanvasUtils.h"
#include "layers/OpaqueContext.h"
#include "layers/imagefilters/GlassRefractionImageFilter.h"
#include "layers/layerstyles/GlassUDF.h"
#include "layers/processors/GlassRefractionFragmentProcessor.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/RRect.h"
#include "tgfx/core/SamplingOptions.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/layers/Layer.h"
#include "tgfx/layers/layerstyles/StyledShape.h"

namespace tgfx {

// Coordinate mappings shared by both refraction paths: the background source texture's
// origin in content pixels, its texel-to-content scale, and the layer-to-source scale.
struct GlassStyle::BackgroundMapping {
  Point sourceOrigin;
  Point sourcePixelToContentPixel;
  Point layerPixelToSourcePixel;
  float contentWidth;
  float contentHeight;
  // Sampled content frame size in layer pixels and the offset of its center from the exact
  // shape-bounds center (y down). The content frame is the rounded tight raster; the optical
  // shapes use the exact vector bounds.
  Point geometryFrameSize;
  Point geometryFrameShift;
};

// Sampling parameters of the refraction UDF texture.
struct GlassStyle::UDFSampling {
  Point pixelToLayerPixel;
  float gradientStep = 0.0f;
  float smoothingRadius = 0.0f;
  Point textureOrigin;
  Point fieldSize;
};

static constexpr float MaxFrostSigma = 50.0f;
static constexpr float MaxBackgroundSize = 2048.0f;
// Fallback texture size limit used when no GPU context is available at record time. Kept equal to
// the UDF size cap so recorded intermediate sizes stay allocatable on any playback device.
static constexpr int DefaultMaxTextureSize = 2048;

// Parameter values enter from editors; reject non-finite input at the boundary instead of letting
// it reach shader uniforms, where a NaN would propagate into the rendered pixels.
static float SanitizePercent(float value) {
  if (std::isnan(value)) {
    return 0.0f;
  }
  return std::clamp(value, 0.0f, 100.0f);
}

static float SanitizeAngle(float value) {
  if (!std::isfinite(value)) {
    return 0.0f;
  }
  value = std::fmod(value, 360.0f);
  if (value > 180.0f) {
    value -= 360.0f;
  } else if (value < -180.0f) {
    value += 360.0f;
  }
  return value;
}

// Both paths use the same physical displacement bound in layer pixels. The shader clamps its final
// displacement to this bound, so the sampling outset always covers it; dispersion extends the
// channel spread.
static float GetRefractionOutset(float maxDisplacement, float dispersion) {
  return std::max(maxDisplacement * (1.0f + dispersion), 1.0f);
}

static float GetGradientStep(float glassThickness, const Point& udfPixelToLayerPixel) {
  auto step = std::clamp(glassThickness, 1.0f, 6.0f);
  return std::max(step, std::max(udfPixelToLayerPixel.x, udfPixelToLayerPixel.y));
}

static float GetSmoothingRadius(float glassThickness, float minHalf) {
  auto radius = std::floor(std::clamp(glassThickness * 0.5f, 2.0f, 64.0f) + 0.5f);
  return std::max(std::min(radius, std::max(minHalf, 0.0f)), 0.0001f);
}

struct GlassShapeInfo {
  GlassShapeType type = GlassShapeType::AlphaMask;
  float cornerRadius = 0.0f;
  RRect shapeRRect = {};
  Path shapePath = {};
  bool hasPath = false;
  Rect opticalBounds = {};
  bool coverageDiffersFromOptical = false;
};

// Detects whether the layer's optical base shape is a regular shape (General RoundedRect or
// Ellipse) that can use the analytical SDF path. Stroked content shares that optical shape while
// its painted coverage is applied as an output mask, so the analytical path still applies. Shapes
// without a single base outline fall back to AlphaMask, which reads the sampled recording's
// alpha: the layer's geometry painted as a hard mask. Only image shaders keep transparent holes
// there; every other shader, a gradient included, is flattened to opaque.
static GlassShapeInfo DetectGlassShape(const LayerStyleInput& input) {
  GlassShapeInfo info;
  // The SDF path needs an exact outline of the sampled recording, and only the geometry readback
  // provides one: the shared content and the contour fallback describe no single outline.
  if (input.content == nullptr || input.content->type() != StyleInputSource::Type::Geometry) {
    return info;
  }
  auto* geometrySource = static_cast<const GeometryInputSource*>(input.content.get());
  const auto& coverageShape = geometrySource->shape();
  if (coverageShape.has_value() && coverageShape->shape != nullptr) {
    auto coveragePath = coverageShape->shape->getPath();
    if (!coveragePath.isEmpty()) {
      info.shapePath = std::move(coveragePath);
      info.hasPath = true;
    }
  }
  const auto& optShape =
      geometrySource->opticalShape().has_value() ? geometrySource->opticalShape() : coverageShape;
  if (!optShape.has_value()) {
    return info;
  }
  if (optShape->shape == nullptr) {
    return info;
  }
  auto path = optShape->shape->getPath();
  if (path.isEmpty()) {
    return info;
  }
  info.opticalBounds = optShape->getBounds(true);
  info.coverageDiffersFromOptical = geometrySource->coverageDiffersFromOptical();
  RRect rRect = {};
  Rect rect = {};
  if (path.isRRect(&rRect) && rRect.smoothness() == 0.0f) {
    info.shapeRRect = rRect;
    if (rRect.isOval()) {
      info.type = GlassShapeType::Ellipse;
    } else {
      // Shader SDF assumes a single uniform circular radius (rx == ry) across all four corners.
      // Non-uniform or elliptical corners fall back to AlphaMask for accuracy.
      auto radii = rRect.radii();
      bool uniformCircular = radii[0] == radii[1] && radii[1] == radii[2] && radii[2] == radii[3] &&
                             radii[0].x == radii[0].y;
      if (uniformCircular) {
        info.type = GlassShapeType::RoundedRect;
        info.cornerRadius = radii[0].x;
      }
    }
  } else if (path.isOval(&rect)) {
    info.type = GlassShapeType::Ellipse;
    info.shapeRRect = RRect::MakeOval(rect);
  } else if (path.isRect(&rect)) {
    info.type = GlassShapeType::RoundedRect;
    info.cornerRadius = 0.0f;
    info.shapeRRect = RRect::MakeRect(rect);
  }
  return info;
}

static bool DrawWithCoverageMask(Canvas* canvas, const std::shared_ptr<Image>& sourceImage,
                                 int maxTextureSize, const Paint& paint) {
  if (sourceImage == nullptr) {
    return false;
  }
  auto maskImage = sourceImage;
  float maskScaleX = 1.0f;
  float maskScaleY = 1.0f;
  auto maskMaxDimension = std::max(maskImage->width(), maskImage->height());
  if (maskMaxDimension > maxTextureSize) {
    float maskScale = static_cast<float>(maxTextureSize) / static_cast<float>(maskMaxDimension);
    int maskWidth = std::max(
        1, static_cast<int>(std::round(static_cast<float>(maskImage->width()) * maskScale)));
    int maskHeight = std::max(
        1, static_cast<int>(std::round(static_cast<float>(maskImage->height()) * maskScale)));
    maskImage = maskImage->makeScaled(maskWidth, maskHeight, SamplingOptions(FilterMode::Linear));
    if (maskImage == nullptr) {
      return false;
    }
    maskScaleX = static_cast<float>(sourceImage->width()) / static_cast<float>(maskWidth);
    maskScaleY = static_cast<float>(sourceImage->height()) / static_cast<float>(maskHeight);
  }
  auto maskShader = Shader::MakeImageShader(maskImage, TileMode::Decal, TileMode::Decal,
                                            SamplingOptions(FilterMode::Linear));
  maskShader = maskShader->makeWithMatrix(Matrix::MakeScale(maskScaleX, maskScaleY));
  Paint maskPaint = paint;
  maskPaint.setMaskFilter(MaskFilter::MakeShader(maskShader, false));
  auto contentRect = Rect::MakeWH(static_cast<float>(sourceImage->width()),
                                  static_cast<float>(sourceImage->height()));
  canvas->drawRect(contentRect, maskPaint);
  return true;
}

static void DrawCoveragePath(Canvas* canvas, Path path, float contentScale, Point contentOffset,
                             const Paint& paint) {
  auto pathMatrix = Matrix::MakeScale(contentScale, contentScale);
  pathMatrix.postTranslate(-contentOffset.x, -contentOffset.y);
  path.transform(pathMatrix);
  canvas->drawPath(path, paint);
}

static std::shared_ptr<Image> MakeOpticalFieldImage(const std::shared_ptr<Shape>& shape,
                                                    const Rect& opticalBounds, int width,
                                                    int height, float contentScale) {
  if (shape == nullptr || width <= 0 || height <= 0 || !(contentScale > 0.0f)) {
    return nullptr;
  }
  auto fieldWidth = static_cast<float>(width) / contentScale;
  auto fieldHeight = static_cast<float>(height) / contentScale;
  auto left = opticalBounds.centerX() - fieldWidth * 0.5f;
  auto top = opticalBounds.centerY() - fieldHeight * 0.5f;
  OpaqueContext context = {};
  auto* canvas = context.beginRecording();
  if (canvas == nullptr) {
    return nullptr;
  }
  canvas->scale(contentScale, contentScale);
  canvas->translate(-left, -top);
  Paint paint = {};
  paint.setAntiAlias(true);
  paint.setColor(Color::White());
  canvas->drawShape(shape, paint);
  auto picture = context.finishRecordingAsPicture();
  if (picture == nullptr) {
    return nullptr;
  }
  return Image::MakeFrom(std::move(picture), width, height);
}

std::shared_ptr<GlassStyle> GlassStyle::Make(float refraction, float depth, float frost,
                                             float dispersion, float splay, float lightAngle,
                                             float lightIntensity) {
  return std::shared_ptr<GlassStyle>(
      new GlassStyle(refraction, depth, frost, dispersion, splay, lightAngle, lightIntensity));
}

GlassStyle::GlassStyle(float refraction, float depth, float frost, float dispersion, float splay,
                       float lightAngle, float lightIntensity)
    : _refraction(SanitizePercent(refraction)), _depth(depth), _frost(SanitizePercent(frost)),
      _dispersion(SanitizePercent(dispersion)), _splay(SanitizePercent(splay)),
      _lightAngle(SanitizeAngle(lightAngle)), _lightIntensity(SanitizePercent(lightIntensity)) {
}

void GlassStyle::setRefraction(float value) {
  value = SanitizePercent(value);
  if (_refraction == value) {
    return;
  }
  _refraction = value;
  invalidateTransform();
}

void GlassStyle::setDepth(float value) {
  if (_depth == value) {
    return;
  }
  _depth = value;
  invalidateTransform();
}

void GlassStyle::setFrost(float value) {
  value = SanitizePercent(value);
  if (_frost == value) {
    return;
  }
  _frost = value;
  invalidateFrostFilter();
}

void GlassStyle::setDispersion(float value) {
  value = SanitizePercent(value);
  if (_dispersion == value) {
    return;
  }
  _dispersion = value;
  invalidateTransform();
}

void GlassStyle::setSplay(float value) {
  value = SanitizePercent(value);
  if (_splay == value) {
    return;
  }
  _splay = value;
  invalidateTransform();
}

void GlassStyle::setLightAngle(float degrees) {
  degrees = SanitizeAngle(degrees);
  if (_lightAngle == degrees) {
    return;
  }
  _lightAngle = degrees;
  invalidateTransform();
}

void GlassStyle::setLightIntensity(float value) {
  value = SanitizePercent(value);
  if (_lightIntensity == value) {
    return;
  }
  _lightIntensity = value;
  invalidateTransform();
}

Rect GlassStyle::filterBackgroundSoft(const Rect& srcRect, float contentScale) {
  // Do not cache the frost filter: onDraw applies frost at a different scale
  // (contentScale * bgScale) to the downsampled background image, invalidating any cache here.
  float sigma = std::max(0.5f, (_frost / 100.0f) * MaxFrostSigma) * contentScale;
  auto filter = ImageFilter::Blur(sigma, sigma, TileMode::Mirror);
  auto bounds = filter == nullptr ? srcRect : filter->filterBounds(srcRect);
  return bounds.makeOutset(1.0f, 1.0f);
}

Rect GlassStyle::filterBackgroundSharp(const Rect& srcRect, float contentScale) {
  if (_refraction <= 0 && _lightIntensity <= 0) {
    return srcRect.makeOutset(1.0f, 1.0f);
  }
  float maxWidth = FloatNearlyZero(contentScale) ? srcRect.width() : srcRect.width() / contentScale;
  float maxHeight =
      FloatNearlyZero(contentScale) ? srcRect.height() : srcRect.height() / contentScale;
  // Refraction displacement is defined in the Glass layer's local coordinates. Map the resulting
  // local outset by contentScale instead of deriving it from a transformed AABB, which can
  // underestimate the dependency under non-uniform scaling.
  for (auto owner : owners) {
    if (owner == nullptr) {
      continue;
    }
    auto ownerBounds = owner->getBounds(owner, false);
    maxWidth = std::max(maxWidth, ownerBounds.width());
    maxHeight = std::max(maxHeight, ownerBounds.height());
  }
  // filterBackground() may run before shapeType is determined, so cover both paths.
  auto minHalf = std::min(maxWidth, maxHeight) * 0.5f;
  float refractionOutset =
      GetRefractionOutset(getRefractionMaxDisplacement(minHalf), getDispersionFactor());
  refractionOutset = refractionOutset * contentScale + 1.0f;
  float sigma = std::max(0.5f, (_frost / 100.0f) * MaxFrostSigma) * contentScale;
  refractionOutset += sigma * 2.0f + 1.0f;
  return srcRect.makeOutset(refractionOutset, refractionOutset);
}

void GlassStyle::onDraw(Canvas* canvas, const LayerStyleInput& input, float alpha,
                        BlendMode blendMode) {
  auto* backgroundSource = input.findExtraSource(StyleInputSource::Type::Base);
  if (backgroundSource == nullptr || backgroundSource->image() == nullptr) {
    DEBUG_ASSERT(false);
    return;
  }

  auto bgImage = backgroundSource->image();
  if (input.content == nullptr || FloatNearlyZero(input.contentScale)) {
    return;
  }
  const auto& contentImage = input.content->image();
  const auto contentOffset = input.content->imageOffset();
  auto bgOffset = backgroundSource->imageOffset();
  // The UDF generation is deferred to the refraction filter, so a missing GPU context
  // at record time (e.g. recording into a Picture) no longer skips the effect. The texture size
  // limit is only used to size the intermediate images; without a context the default is capped at
  // the UDF size limit so the recorded layout never exceeds what playback can allocate.
  auto surface = canvas->getSurface();
  auto context = surface ? surface->getContext() : nullptr;
  auto maxTextureSize =
      context ? context->gpu()->limits()->maxTextureDimension2D : DefaultMaxTextureSize;
  auto fullContentBounds = Rect::MakeWH(static_cast<float>(contentImage->width()),
                                        static_cast<float>(contentImage->height()));
  auto tightContentBounds = input.content->getBounds(true);
  tightContentBounds.roundOut();
  if (!tightContentBounds.intersect(fullContentBounds) || tightContentBounds.isEmpty()) {
    return;
  }
  auto tightOrigin = Point::Make(tightContentBounds.left, tightContentBounds.top);
  auto usesTightFrame = tightContentBounds != fullContentBounds;
  auto effectImage = usesTightFrame ? contentImage->makeSubset(tightContentBounds) : contentImage;
  if (effectImage == nullptr) {
    return;
  }
  auto contentWidth = static_cast<float>(effectImage->width());
  auto contentHeight = static_cast<float>(effectImage->height());
  // The optical geometry uses the exact vector bounds, not the rounded raster size. Dividing the
  // integer raster dimensions by the content scale jitters by up to half a pixel per zoom step,
  // which changes derived shape parameters across zoom.
  auto shapeInfo = DetectGlassShape(input);
  auto* geometrySource = input.content->type() == StyleInputSource::Type::Geometry
                             ? static_cast<const GeometryInputSource*>(input.content.get())
                             : nullptr;
  bool usesOpticalUDF = shapeInfo.type == GlassShapeType::AlphaMask && geometrySource != nullptr &&
                        geometrySource->opticalShape().has_value() &&
                        geometrySource->opticalShape()->shape != nullptr &&
                        !shapeInfo.opticalBounds.isEmpty();
  auto origWidth = contentWidth / input.contentScale;
  auto origHeight = contentHeight / input.contentScale;
  auto exactBounds = Rect::MakeEmpty();
  if (shapeInfo.type != GlassShapeType::AlphaMask || usesOpticalUDF) {
    // The optical paths always use the optical base outline, while the raster frame and coverage
    // mask can be enlarged by stroke expansion. Convert the optical bounds into the content
    // raster's local pixel frame so the shader frame shift stays aligned with the mask.
    auto opticalBounds = shapeInfo.opticalBounds;
    if (!opticalBounds.isEmpty()) {
      exactBounds = opticalBounds;
      exactBounds.scale(input.contentScale, input.contentScale);
      exactBounds.offset(-contentOffset.x, -contentOffset.y);
      origWidth = opticalBounds.width();
      origHeight = opticalBounds.height();
    } else if (shapeInfo.type != GlassShapeType::AlphaMask) {
      exactBounds = input.content->getBounds(true);
      const auto& layerShapeBounds = geometrySource->layerBounds();
      if (!layerShapeBounds.isEmpty() && layerShapeBounds.width() > 0.0f &&
          layerShapeBounds.height() > 0.0f) {
        origWidth = layerShapeBounds.width();
        origHeight = layerShapeBounds.height();
      }
    }
  }
  auto origBounds = Rect::MakeWH(origWidth, origHeight);

  if (usesTightFrame) {
    // Glass works in the tight raster's coordinate frame. The content raster remains conservative
    // so sibling styles share one recording. Crop before filtering so convolution and shader
    // phases cannot retain the conservative raster's dimensions. Keep the refraction sampling
    // outset around the tight frame so deep displacement can read the background outside it.
    bgOffset -= tightOrigin;
    auto tightOutset = 0.0f;
    if (_refraction > 0 || _lightIntensity > 0) {
      auto minHalf = std::min(origWidth, origHeight) * 0.5f;
      auto refractionOutset =
          GetRefractionOutset(getRefractionMaxDisplacement(minHalf), getDispersionFactor());
      tightOutset = std::ceil(refractionOutset * input.contentScale + 1.0f);
    }
    auto normalizedBgRect = Rect::MakeWH(contentWidth, contentHeight);
    normalizedBgRect.outset(tightOutset, tightOutset);
    auto normalizedBgSubset = normalizedBgRect;
    normalizedBgSubset.offset(-bgOffset.x, -bgOffset.y);
    normalizedBgSubset.roundOut();
    if (!normalizedBgSubset.intersect(Rect::MakeWH(static_cast<float>(bgImage->width()),
                                                   static_cast<float>(bgImage->height())))) {
      return;
    }
    auto normalizedBgImage = bgImage->makeSubset(normalizedBgSubset);
    if (normalizedBgImage == nullptr) {
      return;
    }
    bgImage = std::move(normalizedBgImage);
    bgOffset += Point::Make(normalizedBgSubset.left, normalizedBgSubset.top);
  }
  float scaleRatioX = 1.0f;
  float scaleRatioY = 1.0f;
  bool usesLocalEvaluation = false;
  Rect visibleRect = {};
  Rect refractInputRect = {};
  float frostDownscale = 1.0f;
  auto evaluationLimit = std::min(static_cast<float>(maxTextureSize), MaxBackgroundSize);
  auto clipBounds = GetClipBounds(canvas);
  if (clipBounds.has_value()) {
    clipBounds->offset(-tightOrigin.x, -tightOrigin.y);
  }

  // Frost and refraction have bounded sampling radii, so evaluate against the visible clip
  // whenever it is known; subsets exceeding the texture limit fall back to the full background.
  if (clipBounds.has_value() && !clipBounds->isEmpty()) {
    visibleRect = *clipBounds;
    if (!visibleRect.intersect(Rect::MakeWH(contentWidth, contentHeight))) {
      return;
    }
    visibleRect.roundOut();

    // Downscale the full background before the subset so every tile reads the same source grid.
    // Applying the scale to the subset would give each tile its own size and sampling phase.
    static constexpr float MAX_FROST_AREA = 1024.0f * 1024.0f;
    if (_refraction > 0 || _lightIntensity > 0) {
      auto minHalf = std::min(origWidth, origHeight) * 0.5f;
      float fullRefractionOutset =
          GetRefractionOutset(getRefractionMaxDisplacement(minHalf), getDispersionFactor());
      fullRefractionOutset = std::ceil(fullRefractionOutset * input.contentScale + 1.0f);
      float fullWidth = contentWidth + 2.0f * fullRefractionOutset;
      float fullHeight = contentHeight + 2.0f * fullRefractionOutset;
      float fullArea = fullWidth * fullHeight;
      if (fullArea > MAX_FROST_AREA) {
        frostDownscale = std::sqrt(MAX_FROST_AREA / fullArea);
      }
    }
    if (frostDownscale < 1.0f) {
      int scaledW = std::max(
          1, static_cast<int>(std::round(static_cast<float>(bgImage->width()) * frostDownscale)));
      int scaledH = std::max(
          1, static_cast<int>(std::round(static_cast<float>(bgImage->height()) * frostDownscale)));
      auto scaledBg = bgImage->makeScaled(scaledW, scaledH, SamplingOptions(FilterMode::Linear));
      if (scaledBg != nullptr) {
        bgImage = std::move(scaledBg);
        bgOffset.x *= frostDownscale;
        bgOffset.y *= frostDownscale;
        scaleRatioX *= frostDownscale;
        scaleRatioY *= frostDownscale;
      } else {
        frostDownscale = 1.0f;
      }
    }

    refractInputRect = visibleRect;
    if (_refraction > 0 || _lightIntensity > 0) {
      auto minHalf = std::min(origWidth, origHeight) * 0.5f;
      float refractionOutset =
          GetRefractionOutset(getRefractionMaxDisplacement(minHalf), getDispersionFactor());
      refractionOutset = std::ceil(refractionOutset * input.contentScale + 1.0f);
      refractInputRect.outset(refractionOutset, refractionOutset);
      refractInputRect.roundOut();
    }
    auto backgroundInputRect = refractInputRect;
    backgroundInputRect.scale(frostDownscale, frostDownscale);
    // The frost blur runs on the subset, so the window must already carry the blur's own sampling
    // halo; otherwise the mirrored edge of the subset would leak into the visible pixels.
    auto backgroundBlur = getFrostFilter(input.contentScale * scaleRatioX);
    if (backgroundBlur != nullptr) {
      backgroundInputRect = backgroundBlur->filterBounds(backgroundInputRect);
      backgroundInputRect.outset(1.0f, 1.0f);
    }
    backgroundInputRect.roundOut();
    auto availableBackground =
        Rect::MakeXYWH(bgOffset.x, bgOffset.y, static_cast<float>(bgImage->width()),
                       static_cast<float>(bgImage->height()));
    if (backgroundInputRect.intersect(availableBackground)) {
      auto subsetRect = backgroundInputRect;
      subsetRect.offset(-bgOffset.x, -bgOffset.y);
      subsetRect.roundOut();
      if (subsetRect.intersect(Rect::MakeWH(bgImage->width(), bgImage->height()))) {
        if (subsetRect.width() <= evaluationLimit && subsetRect.height() <= evaluationLimit) {
          auto subsetImage = bgImage->makeSubset(subsetRect);
          if (subsetImage != nullptr) {
            bgImage = std::move(subsetImage);
            bgOffset += Point{subsetRect.left, subsetRect.top};
            usesLocalEvaluation = true;
          }
        }
      }
    }
  }

  if (!usesLocalEvaluation) {
    float bgMaxDim = static_cast<float>(std::max(bgImage->width(), bgImage->height()));
    float targetMaxDim =
        std::min(bgMaxDim, std::min(static_cast<float>(maxTextureSize), MaxBackgroundSize));
    float bgScale = targetMaxDim / bgMaxDim;
    int scaledW =
        std::max(1, static_cast<int>(std::round(static_cast<float>(bgImage->width()) * bgScale)));
    int scaledH =
        std::max(1, static_cast<int>(std::round(static_cast<float>(bgImage->height()) * bgScale)));
    float bgScaleX = static_cast<float>(scaledW) / static_cast<float>(bgImage->width());
    float bgScaleY = static_cast<float>(scaledH) / static_cast<float>(bgImage->height());
    bgImage = bgImage->makeScaled(scaledW, scaledH, SamplingOptions(FilterMode::Linear));
    if (bgImage == nullptr) {
      return;
    }
    bgOffset.x *= bgScaleX;
    bgOffset.y *= bgScaleY;
    scaleRatioX *= bgScaleX;
    scaleRatioY *= bgScaleY;
  }
  std::shared_ptr<Image> processedBg = bgImage;
  Point processedOffset = bgOffset;
  auto blurFilter = getFrostFilter(input.contentScale * scaleRatioX);
  if (blurFilter != nullptr) {
    Point blurOffset = {};
    auto frostedImage = bgImage->makeWithFilter(blurFilter, &blurOffset, nullptr);
    if (frostedImage != nullptr) {
      processedBg = std::move(frostedImage);
      processedOffset += blurOffset;
    }
  }
  // Step 2 & 3: Apply refraction with dispersion and lighting (computed entirely in GPU shader)
  std::shared_ptr<GlassRefractionImageFilter> glassFilter = nullptr;
  if (_refraction > 0 || _lightIntensity > 0) {
    // Use origBounds (not zoom-affected) for all refraction parameters so the effect is
    // zoom-invariant regardless of bgScale downsampling.
    float halfW = origBounds.width() * 0.5f;
    float halfH = origBounds.height() * 0.5f;
    BackgroundMapping mapping = {};
    mapping.sourceOrigin = {processedOffset.x / scaleRatioX, processedOffset.y / scaleRatioY};
    mapping.sourcePixelToContentPixel = {1.0f / scaleRatioX, 1.0f / scaleRatioY};
    mapping.layerPixelToSourcePixel = {input.contentScale * scaleRatioX,
                                       input.contentScale * scaleRatioY};
    mapping.contentWidth = contentWidth;
    mapping.contentHeight = contentHeight;
    mapping.geometryFrameSize = {contentWidth / input.contentScale,
                                 contentHeight / input.contentScale};
    mapping.geometryFrameShift = {};
    if (!exactBounds.isEmpty()) {
      mapping.geometryFrameShift.x = (tightOrigin.x - exactBounds.left) / input.contentScale +
                                     (mapping.geometryFrameSize.x - origWidth) * 0.5f;
      mapping.geometryFrameShift.y = (tightOrigin.y - exactBounds.top) / input.contentScale +
                                     (mapping.geometryFrameSize.y - origHeight) * 0.5f;
    }
    if (shapeInfo.type == GlassShapeType::AlphaMask) {
      float minHalf = std::min(origBounds.width(), origBounds.height()) * 0.5f;
      float glassThickness = getGlassThickness(minHalf);
      // The base tent radius follows the physical thickness, clamped to [2, 64] layer pixels and
      // by the shape's half extent. The density cap below keeps the kernel texel-bounded.
      float blurRadius = GetSmoothingRadius(glassThickness, minHalf);
      auto visibleContentRect = Rect::MakeWH(contentWidth, contentHeight);
      if (clipBounds.has_value() && !visibleContentRect.intersect(*clipBounds)) {
        return;
      }
      float fieldFrameWidth = contentWidth / input.contentScale;
      float fieldFrameHeight = contentHeight / input.contentScale;
      float fieldSourceWidth = contentWidth;
      float fieldSourceHeight = contentHeight;
      int fieldPixelWidth = static_cast<int>(contentWidth);
      int fieldPixelHeight = static_cast<int>(contentHeight);
      std::shared_ptr<Image> udfSourceImage = effectImage;
      if (usesOpticalUDF) {
        auto opticalShape = geometrySource->opticalShape();
        // Anchor the field frame to the optical shape plus a fixed transparent margin derived
        // from the optical blur and gradient terms. Keeping the frame independent of painted
        // stroke coverage ensures adding a stroke cannot resample or change the body field.
        auto gradientReserve = std::clamp(glassThickness, 1.0f, 6.0f) + 2.0f;
        auto paddingLayer = std::ceil(blurRadius + gradientReserve);
        auto requiredWidth =
            (shapeInfo.opticalBounds.width() + 2.0f * paddingLayer) * input.contentScale;
        auto requiredHeight =
            (shapeInfo.opticalBounds.height() + 2.0f * paddingLayer) * input.contentScale;
        fieldPixelWidth = std::max(1, static_cast<int>(std::ceil(requiredWidth)));
        fieldPixelHeight = std::max(1, static_cast<int>(std::ceil(requiredHeight)));
        fieldSourceWidth = static_cast<float>(fieldPixelWidth);
        fieldSourceHeight = static_cast<float>(fieldPixelHeight);
        fieldFrameWidth = fieldSourceWidth / input.contentScale;
        fieldFrameHeight = fieldSourceHeight / input.contentScale;
        udfSourceImage =
            MakeOpticalFieldImage(opticalShape->shape, shapeInfo.opticalBounds, fieldPixelWidth,
                                  fieldPixelHeight, input.contentScale);
        if (udfSourceImage == nullptr) {
          return;
        }
      }
      float fullMaxDim = std::max(fieldSourceWidth, fieldSourceHeight);
      float maxTextureSizeF = static_cast<float>(maxTextureSize);
      if (maxTextureSizeF < 1.0f) {
        return;
      }
      // The refraction field is low frequency but needs a large layer-space reach, so its density
      // is anchored to the layer size. The cap leaves room for the widest tent and shader halos
      // that can be added around the generated window; the exact per-axis halo is rechecked after
      // the field dimensions are rounded.
      static constexpr float MAX_UDF_SHADER_HALO = GlassUDFMaxTentRadius * 0.5f + 1.0f;
      static constexpr float MAX_UDF_BLUR_HALO = GlassUDFMaxTentRadius + 1.0f;
      static constexpr float MAX_UDF_SIZE = 2048.0f;
      auto maxUdfDim = std::min(maxTextureSizeF, MAX_UDF_SIZE);
      float maxAllowedDim = maxUdfDim - (MAX_UDF_SHADER_HALO + MAX_UDF_BLUR_HALO) * 2.0f;
      if (maxAllowedDim < 1.0f) {
        return;
      }
      static constexpr float MIN_SHORT_SIDE_TEXELS = 256.0f;
      float fullMinDim = std::min(fieldSourceWidth, fieldSourceHeight);
      float udfScale =
          CalculateGlassUDFScale(fullMaxDim, fullMinDim, maxAllowedDim, MIN_SHORT_SIDE_TEXELS);
      // Layer-pixel-to-source-pixel ratio per axis (= contentScale on both axes). Used to convert
      // the layer-space radius into the UDF texel density.
      float layerToSourceX = input.contentScale;
      float layerToSourceY = input.contentScale;
      // The UDF has a hard box-limited tent radius (GlassUDFMaxTentRadius). Clamping the radius
      // would shrink the layer-space transition band as the density grows with zoom * DPR, so the
      // density is lowered instead: the physical radius has priority, and the density is capped so
      // that radius * density never exceeds the tent box. This can leave the short axis of a narrow
      // shape below MIN_SHORT_SIDE_TEXELS, which is the intended trade-off for a stable radius.
      float layerToSourceMax = std::max(layerToSourceX, layerToSourceY);
      float densityCap = static_cast<float>(GlassUDFMaxTentRadius) / std::max(blurRadius, 1e-4f);
      udfScale = std::min(udfScale, densityCap / layerToSourceMax);
      if (!(udfScale > 0.0f) || !std::isfinite(udfScale)) {
        return;
      }
      int udfWidth = 0;
      int udfHeight = 0;
      float udfPixelToLayerPixelX = 1.0f;
      float udfPixelToLayerPixelY = 1.0f;
      float rhoX = 1.0f;
      float rhoY = 1.0f;
      float gradientStep = 0.0f;
      float fieldHaloX = 0.0f;
      float fieldHaloY = 0.0f;
      float effectiveBlurRadius = blurRadius;
      Point tentRadius = {};
      static constexpr float MIN_TENT_TEXELS = 2.0f;
      bool udfSizeFits = false;
      for (int attempt = 0; attempt < 4; ++attempt) {
        if (!(udfScale > 0.0f) || !std::isfinite(udfScale)) {
          return;
        }
        udfWidth = std::max(1, static_cast<int>(std::round(fieldSourceWidth * udfScale)));
        udfHeight = std::max(1, static_cast<int>(std::round(fieldSourceHeight * udfScale)));
        // The UDF dimensions are rounded independently, so each axis needs its own layer-pixel
        // conversion ratio. The field grid is anchored to the optical shape frame and is
        // independent of any stroke expansion.
        udfPixelToLayerPixelX = fieldFrameWidth / static_cast<float>(udfWidth);
        udfPixelToLayerPixelY = fieldFrameHeight / static_cast<float>(udfHeight);
        // Blur radius in UDF pixel space. The horizontal pass samples the optical field image
        // directly into the target UDF core, so resizing does not require an intermediate texture.
        // The radius scales with udfScale, keeping the layer-space radius constant.
        //
        // The radius is converted back to layer pixels through the *rounded* per-axis texel density
        // (rhoX/rhoY), not the ideal udfScale, so independent rounding cannot shift the tent reach.
        rhoX = static_cast<float>(udfWidth) / fieldFrameWidth;
        rhoY = static_cast<float>(udfHeight) / fieldFrameHeight;
        // Low depth on a large layer leaves the refraction kernel below one UDF texel, which turns
        // the coverage ramp into per-texel steps. The internal floor lifts the layer-space radius
        // so the kernel spans at least MIN_TENT_TEXELS texels on both axes: it divides by the
        // rounded per-axis density min(rhoX, rhoY), so an axis that rounds down still stays covered.
        // The density cap above runs first, so this floor only widens the physical radius; it never
        // shrinks it.
        auto minBlurRadius = MIN_TENT_TEXELS / std::min(rhoX, rhoY);
        auto blurWithFloor = std::max(blurRadius, minBlurRadius);
        effectiveBlurRadius = std::min(blurWithFloor, minHalf);
        tentRadius = {
            std::min(effectiveBlurRadius * rhoX, static_cast<float>(GlassUDFMaxTentRadius)),
            std::min(effectiveBlurRadius * rhoY, static_cast<float>(GlassUDFMaxTentRadius))};
        Point udfPixelToLayerPixel = {udfPixelToLayerPixelX, udfPixelToLayerPixelY};
        gradientStep = GetGradientStep(glassThickness, udfPixelToLayerPixel);
        fieldHaloX = std::ceil(gradientStep / udfPixelToLayerPixelX) + 1.0f;
        fieldHaloY = std::ceil(gradientStep / udfPixelToLayerPixelY) + 1.0f;
        auto requiredWidth = static_cast<float>(udfWidth) + 2.0f * fieldHaloX;
        auto requiredHeight = static_cast<float>(udfHeight) + 2.0f * fieldHaloY +
                              2.0f * (std::ceil(tentRadius.y) + 1.0f);
        auto requiredMax = std::max(requiredWidth, requiredHeight);
        if (requiredMax <= maxUdfDim) {
          udfSizeFits = true;
          break;
        }
        udfScale *= maxUdfDim / requiredMax;
      }
      if (!udfSizeFits) {
        return;
      }
      // Only the visible window of the refraction field is generated, plus the halo the shader
      // samples for its gradient. A window that already spans most of the field is widened to the
      // whole field instead, so the two cases do not differ by a few pixels of allocation.
      Rect visibleUDFRect = {};
      if (usesOpticalUDF) {
        auto opticalCenterLocalX =
            shapeInfo.opticalBounds.centerX() * input.contentScale - contentOffset.x;
        auto opticalCenterLocalY =
            shapeInfo.opticalBounds.centerY() * input.contentScale - contentOffset.y;
        auto coverageOriginX = (tightOrigin.x - opticalCenterLocalX) / input.contentScale;
        auto coverageOriginY = (tightOrigin.y - opticalCenterLocalY) / input.contentScale;
        auto leftLayer = coverageOriginX + visibleContentRect.left / input.contentScale;
        auto topLayer = coverageOriginY + visibleContentRect.top / input.contentScale;
        auto rightLayer = coverageOriginX + visibleContentRect.right / input.contentScale;
        auto bottomLayer = coverageOriginY + visibleContentRect.bottom / input.contentScale;
        auto leftUDF = (leftLayer / fieldFrameWidth + 0.5f) * static_cast<float>(udfWidth);
        auto topUDF = (topLayer / fieldFrameHeight + 0.5f) * static_cast<float>(udfHeight);
        auto rightUDF = (rightLayer / fieldFrameWidth + 0.5f) * static_cast<float>(udfWidth);
        auto bottomUDF = (bottomLayer / fieldFrameHeight + 0.5f) * static_cast<float>(udfHeight);
        visibleUDFRect = Rect::MakeLTRB(std::floor(leftUDF), std::floor(topUDF),
                                        std::ceil(rightUDF), std::ceil(bottomUDF));
      } else {
        float contentToUDFX = static_cast<float>(udfWidth) / contentWidth;
        float contentToUDFY = static_cast<float>(udfHeight) / contentHeight;
        visibleUDFRect = Rect::MakeLTRB(std::floor(visibleContentRect.left * contentToUDFX),
                                        std::floor(visibleContentRect.top * contentToUDFY),
                                        std::ceil(visibleContentRect.right * contentToUDFX),
                                        std::ceil(visibleContentRect.bottom * contentToUDFY));
      }
      auto fullFieldRect =
          Rect::MakeLTRB(-fieldHaloX, -fieldHaloY, static_cast<float>(udfWidth) + fieldHaloX,
                         static_cast<float>(udfHeight) + fieldHaloY);
      auto fieldTextureRect = visibleUDFRect.makeOutset(fieldHaloX, fieldHaloY);
      if (!fieldTextureRect.intersect(fullFieldRect)) {
        return;
      }
      fieldTextureRect.roundOut();
      static constexpr float LOCAL_UDF_AREA_THRESHOLD = 0.7f;
      if (fieldTextureRect.area() >= fullFieldRect.area() * LOCAL_UDF_AREA_THRESHOLD) {
        fieldTextureRect = fullFieldRect;
        fieldTextureRect.roundOut();
      }
      Point udfTextureOrigin = {fieldTextureRect.left, fieldTextureRect.top};

      // The optical field comes from the base geometry only; painted stroke coverage is applied
      // separately as an output mask. Without a single optical shape the existing coverage image
      // keeps the original behavior, preserving image-shader holes.
      GlassUDFRequest udfRequest = {};
      udfRequest.source = udfSourceImage;
      udfRequest.coreWidth = udfWidth;
      udfRequest.coreHeight = udfHeight;
      udfRequest.textureRect = fieldTextureRect;
      udfRequest.radius = tentRadius;
      if (!udfRequest.isValid()) {
        LOGE("GlassStyle: Failed to create refraction UDF.");
        return;
      }
      UDFSampling udf = {};
      udf.pixelToLayerPixel = {udfPixelToLayerPixelX, udfPixelToLayerPixelY};
      udf.gradientStep = gradientStep;
      udf.smoothingRadius =
          std::min({effectiveBlurRadius, tentRadius.x / rhoX, tentRadius.y / rhoY});
      udf.textureOrigin = udfTextureOrigin;
      udf.fieldSize = {fieldFrameWidth, fieldFrameHeight};
      glassFilter =
          getUDFRefractionFilter(halfW, halfH, udf, mapping, udfRequest, input.contentScale);
    } else {
      glassFilter = getSDFRefractionFilter(shapeInfo.type, shapeInfo.cornerRadius, halfW, halfH,
                                           mapping, input.contentScale);
    }
  }

  float finalOffsetX = processedOffset.x / scaleRatioX;
  float finalOffsetY = processedOffset.y / scaleRatioY;
  float finalScaleX = 1.0f / scaleRatioX;
  float finalScaleY = 1.0f / scaleRatioY;
  finalOffsetX += tightOrigin.x;
  finalOffsetY += tightOrigin.y;

  Paint paint = {};
  paint.setBlendMode(blendMode);
  paint.setAlpha(alpha);

  auto imageMatrix =
      Matrix::MakeAll(finalScaleX, 0.0f, finalOffsetX, 0.0f, finalScaleY, finalOffsetY);
  // The filter rides on the standard FilterImage path: onFilterBounds outsets the output bounds
  // past the draw bounds, so FilterImage attaches the refraction processor directly at draw
  // (screen) resolution instead of baking it into an offscreen texture.
  std::shared_ptr<Shader> glassShader = nullptr;
  if (glassFilter != nullptr) {
    Point filterOffset = {};
    auto filteredBg = processedBg->makeWithFilter(std::move(glassFilter), &filterOffset, nullptr);
    if (filteredBg != nullptr) {
      // The filtered image's origin sits at filterOffset within the background image, so the
      // shader matrix translates by the combined offset.
      auto filteredMatrix = Matrix::MakeAll(
          finalScaleX, 0.0f, (processedOffset.x + filterOffset.x) / scaleRatioX + tightOrigin.x,
          0.0f, finalScaleY, (processedOffset.y + filterOffset.y) / scaleRatioY + tightOrigin.y);
      auto imageShader =
          Shader::MakeImageShader(std::move(filteredBg), TileMode::Decal, TileMode::Decal,
                                  SamplingOptions(FilterMode::Linear));
      glassShader = imageShader->makeWithMatrix(filteredMatrix);
    }
  }
  if (glassShader == nullptr) {
    auto imageShader = Shader::MakeImageShader(processedBg, TileMode::Decal, TileMode::Decal,
                                               SamplingOptions(FilterMode::Linear));
    glassShader = imageShader->makeWithMatrix(imageMatrix);
  }
  paint.setShader(glassShader);

  if (shapeInfo.type != GlassShapeType::AlphaMask) {
    if (shapeInfo.coverageDiffersFromOptical) {
      // The optical shape drives the SDF while painted coverage (fill + strokes) only masks the
      // output. Pixels outside the base shape evaluate the clamped outer branch of the same SDF.
      // When the coverage resolves to one vector outline, draw through it to keep GPU-native AA;
      // multi-contour coverage (for example fill + outside/Center stroke) uses the raster mask.
      if (shapeInfo.hasPath) {
        DrawCoveragePath(canvas, shapeInfo.shapePath, input.contentScale, contentOffset, paint);
      } else {
        DrawWithCoverageMask(canvas, contentImage, maxTextureSize, paint);
      }
    } else {
      // SDF path: draw through the vector shape (RRect) so the glass effect is clipped to the
      // layer's analytical outline. Scale layer-local coordinates to content pixel space, then
      // subtract contentOffset because the canvas is in the conservative content raster's frame.
      auto drawRRect = shapeInfo.shapeRRect;
      drawRRect.scale(input.contentScale, input.contentScale);
      drawRRect.offset(-contentOffset.x, -contentOffset.y);
      canvas->drawRRect(drawRRect, paint);
    }
  } else {
    // AlphaMask path: use the vector path for GPU-native AA when available, avoiding the
    // resolution-dependent alpha mask that produces stair-stepping on low-zoom diagonal edges.
    if (shapeInfo.hasPath) {
      DrawCoveragePath(canvas, shapeInfo.shapePath, input.contentScale, contentOffset, paint);
    } else {
      DrawWithCoverageMask(canvas, contentImage, maxTextureSize, paint);
    }
  }
}

std::shared_ptr<ImageFilter> GlassStyle::getFrostFilter(float contentScale) {
  if (frostFilter && FloatNearlyEqual(currentFrostScale, contentScale)) {
    return frostFilter;
  }
  currentFrostScale = contentScale;
  float sigma = std::max(0.5f, (_frost / 100.0f) * MaxFrostSigma) * contentScale;
  frostFilter = ImageFilter::Blur(sigma, sigma, TileMode::Mirror);
  return frostFilter;
}

void GlassStyle::invalidateFrostFilter() {
  frostFilter = nullptr;
  invalidateTransform();
}

GlassRefractionParams GlassStyle::makeBaseRefractionParams(float halfW, float halfH,
                                                           const BackgroundMapping& mapping) const {
  GlassRefractionParams params = {};
  params.dispersion = getDispersionFactor();
  params.lightIntensity = getLightIntensityFactor();
  params.origWidth = halfW * 2.0f;
  params.origHeight = halfH * 2.0f;
  params.glassUVScaleX = mapping.sourcePixelToContentPixel.x / mapping.contentWidth;
  params.glassUVScaleY = mapping.sourcePixelToContentPixel.y / mapping.contentHeight;
  params.glassUVOffsetX = mapping.sourceOrigin.x / mapping.contentWidth;
  params.glassUVOffsetY = mapping.sourceOrigin.y / mapping.contentHeight;
  params.layerPixelToSourcePixelX = mapping.layerPixelToSourcePixel.x;
  params.layerPixelToSourcePixelY = mapping.layerPixelToSourcePixel.y;
  params.frost = _frost;
  return params;
}

std::shared_ptr<GlassRefractionImageFilter> GlassStyle::getSDFRefractionFilter(
    GlassShapeType shapeType, float cornerRadius, float halfWidth, float halfHeight,
    const BackgroundMapping& mapping, float contentScale) {
  auto params = makeBaseRefractionParams(halfWidth, halfHeight, mapping);
  // A non-positive content scale would make the derived geometry degenerate, so that alone
  // disables the edge light.
  if (contentScale <= 0.0f) {
    params.lightIntensity = 0.0f;
  }
  params.shapeType = shapeType;
  float minHalf = std::min(halfWidth, halfHeight);
  // The analytical SDF displaces by at most refractionFactor * glassThickness, so the shader clamp
  // is an identity here. Carrying the real bound instead of a sentinel lets the image filter derive
  // its sampling outset from this value alone.
  params.maxDisplacement = getRefractionMaxDisplacement(minHalf);

  GlassSDFGeometryParams sdfParams = {};
  sdfParams.halfW = halfWidth;
  sdfParams.halfH = halfHeight;
  sdfParams.cornerRadius = cornerRadius;
  auto thickness = getGlassThickness(minHalf);
  sdfParams.glassThickness = thickness;
  sdfParams.bevelSize = 1.0f;
  sdfParams.refractionFactor = getRefractionFactor();
  sdfParams.splay = std::clamp(_splay / 100.0f, 0.0f, 1.0f);
  sdfParams.lightAngle = _lightAngle;
  sdfParams.enableEdgeLighting = params.lightIntensity > 0.0f;
  sdfParams.frameWidth = mapping.geometryFrameSize.x;
  sdfParams.frameHeight = mapping.geometryFrameSize.y;
  sdfParams.frameShiftX = mapping.geometryFrameShift.x;
  sdfParams.frameShiftY = mapping.geometryFrameShift.y;
  return std::make_shared<GlassRefractionImageFilter>(params, sdfParams, GlassUDFGeometryParams{});
}

std::shared_ptr<GlassRefractionImageFilter> GlassStyle::getUDFRefractionFilter(
    float halfWidth, float halfHeight, const UDFSampling& udf, const BackgroundMapping& mapping,
    const GlassUDFRequest& udfRequest, float contentScale) {
  auto params = makeBaseRefractionParams(halfWidth, halfHeight, mapping);
  if (contentScale <= 0.0f) {
    params.lightIntensity = 0.0f;
  }
  params.shapeType = GlassShapeType::AlphaMask;
  float minHalf = std::min(halfWidth, halfHeight);
  float glassThickness = getGlassThickness(minHalf);
  params.maxDisplacement = getRefractionMaxDisplacement(minHalf);

  GlassUDFGeometryParams udfParams = {};
  udfParams.halfW = halfWidth;
  udfParams.halfH = halfHeight;
  udfParams.glassThickness = glassThickness;
  udfParams.smoothingRadiusLayerPixels = udf.smoothingRadius;
  udfParams.gradientStepLayerPixels = udf.gradientStep;
  udfParams.bevelSize = 1.0f;
  udfParams.refractionFactor = getRefractionFactor();
  udfParams.splay = std::clamp(_splay / 100.0f, 0.0f, 1.0f);
  udfParams.lightAngle = _lightAngle;
  udfParams.enableEdgeLighting = params.lightIntensity > 0.0f;
  udfParams.udfPixelToLayerPixelX = udf.pixelToLayerPixel.x;
  udfParams.udfPixelToLayerPixelY = udf.pixelToLayerPixel.y;
  udfParams.textureOriginX = udf.textureOrigin.x;
  udfParams.textureOriginY = udf.textureOrigin.y;
  udfParams.frameWidth = mapping.geometryFrameSize.x;
  udfParams.frameHeight = mapping.geometryFrameSize.y;
  udfParams.frameShiftX = mapping.geometryFrameShift.x;
  udfParams.frameShiftY = mapping.geometryFrameShift.y;
  udfParams.fieldWidth = udf.fieldSize.x;
  udfParams.fieldHeight = udf.fieldSize.y;
  return std::make_shared<GlassRefractionImageFilter>(params, GlassSDFGeometryParams{}, udfParams,
                                                      udfRequest);
}

}  // namespace tgfx
