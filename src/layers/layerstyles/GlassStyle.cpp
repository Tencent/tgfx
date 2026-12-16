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
#include "layers/imagefilters/GlassRefractionImageFilter.h"
#include "layers/layerstyles/GlassHeightField.h"
#include "layers/processors/GlassRefractionFragmentProcessor.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PictureRecorder.h"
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
  // fields use the exact vector bounds.
  Point geometryFrameSize;
  Point geometryFrameShift;
};

// Sampling parameters of the shape-derived height field.
struct GlassStyle::HeightFieldSampling {
  Point pixelToLayerPixel;
};

static constexpr float MaxFrostSigma = 50.0f;
static constexpr float MaxBackgroundSize = 2048.0f;
// The captured backdrop atlas holds about one texel per three device pixels and is pre-filtered by
// frost. Running the frost on that reduced grid is nine times cheaper than blurring the full
// resolution backdrop and then reducing it, and the sigma follows the density through scaleRatio.
static constexpr int BackdropCoarsenFactor = 3;
// Fallback texture size limit used when no GPU context is available at record time. Kept equal to
// the height-field size cap so recorded intermediate sizes stay allocatable on any playback device.
static constexpr int DefaultMaxTextureSize = 2048;

// The edge light is drawn in a band next to the glass outline. One layer pixel matches the captured
// optical bevel; the one-screen-pixel floor keeps the falloff from collapsing into a hard threshold
// at reduced content scales and avoids flicker on sub-pixel edges.
// Parameter values enter from editors; reject non-finite input at the boundary instead of letting
// it reach shader uniforms, where a NaN would propagate into the rendered pixels.
static float SanitizePercent(float value) {
  return std::isfinite(value) ? std::clamp(value, 0.0f, 100.0f) : 0.0f;
}

static float SanitizeAngle(float value) {
  return std::isfinite(value) ? value : 0.0f;
}

// Frost sigma in layer pixels. The mapping is convex: equal slider steps should feel like equal
// blur change, but a linear sigma makes the first fifth of the range blur small panels flat while
// the rest appears unchanged. Squaring the normalized value keeps the low end subtle and lets the
// upper half of the range keep spreading the backdrop.
static float FrostSigmaLayerPixels(float frost) {
  auto normalized = std::clamp(frost, 0.0f, 100.0f) / 100.0f;
  return std::max(0.5f, std::sqrt(normalized) * normalized * MaxFrostSigma);
}

// Dense outlines take their density from the zoom in power-of-two steps, clamped to the range the
// bevel uses. The raw contentScale would change the field on every zoom step and defeat its cache.
// Field densities are independent of zoom. Scaling them with the zoom made the glass snap at every
// density boundary (most visibly at 200%, where both the bevel and the height field doubled); a
// fixed density is also reused across the whole zoom range instead of regenerating per level.
// The bevel keeps at least one texel per screen pixel up to 800% zoom. The height field is a
// tent-blurred coverage and is sampled over several layer pixels for its gradient, so four texels
// per layer pixel is enough even at high zoom.
static constexpr float DenseFieldTexelsPerLayerPixel = 4.0f;
static constexpr float BevelTexelsPerLayerPixel = 8.0f;

// Both paths use the same physical displacement bound in layer pixels. The height-field shader
// clamps its final vector to this bound, so the sampling outset always covers the shader result;
// dispersion extends the channel spread.
static float GetRefractionOutset(float maxDisplacement, float dispersion) {
  return std::max(maxDisplacement * (1.0f + dispersion), 1.0f);
}

static float QuantizeLayerExtent(float value) {
  static constexpr float ExtentGrid = 8.0f;
  auto quantized = std::round(value * ExtentGrid) / ExtentGrid;
  return std::max(1.0f / ExtentGrid, quantized);
}

static bool RadiusWithinTolerance(float first, float second) {
  constexpr float RadiusTolerance = 1e-3f;
  return std::abs(first - second) <= RadiusTolerance;
}

struct GlassShapeInfo {
  GlassShapeType type = GlassShapeType::AlphaMask;
  bool textureGeometry = true;
  float cornerRadius = 0.0f;
  RRect shapeRRect = {};
  Path shapePath = {};
  bool hasPath = false;
};

// Detects whether the layer's fill surface is a regular shape (General RoundedRect or Ellipse) that can
// use the analytical SDF path. Only fill-only shapes take the analytical path; any stroked
// content (FillStroke, Stroke) falls back to AlphaMask, which reads the sampled recording's
// alpha: the layer's geometry painted as a hard mask. Only image shaders keep transparent holes
// there; every other shader, a gradient included, is flattened to opaque.
static GlassShapeInfo DetectGlassShape(const LayerStyleInput& input) {
  GlassShapeInfo info;
  // The SDF path needs an exact outline of the sampled recording, and only the geometry readback
  // provides one: the shared content and the contour fallback describe no single outline.
  if (input.content == nullptr || input.content->type() != StyleInputSource::Type::Geometry) {
    return info;
  }
  const auto& optShape = static_cast<const GeometryInputSource*>(input.content.get())->shape();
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
  info.shapePath = path;
  info.hasPath = true;
  RRect rRect = {};
  Rect rect = {};
  auto isRRect = path.isRRect(&rRect) && rRect.smoothness() == 0.0f;
  if (isRRect) {
    info.shapeRRect = rRect;
    auto radii = rRect.radii();
    // Corner radii survive a non-axis-aligned recording through float math, so compare them
    // within a sub-pixel tolerance instead of bit equality: a bit-exact test flips the layer to
    // the height-field path at some content scales and back at others.
    auto isOval = true;
    auto uniformCircular = true;
    for (const auto& radius : radii) {
      isOval = isOval && RadiusWithinTolerance(radius.x, rRect.rect().width() * 0.5f) &&
               RadiusWithinTolerance(radius.y, rRect.rect().height() * 0.5f);
      uniformCircular = uniformCircular && RadiusWithinTolerance(radius.x, radii[0].x) &&
                        RadiusWithinTolerance(radius.y, radii[0].y) &&
                        RadiusWithinTolerance(radius.x, radius.y);
    }
    if (rRect.isOval() || isOval) {
      info.type = GlassShapeType::Ellipse;
      info.textureGeometry = false;
      if (!rRect.isOval()) {
        info.shapeRRect = RRect::MakeOval(rRect.rect());
      }
    } else if (uniformCircular) {
      // Shader SDF assumes a single uniform circular radius (rx == ry) across all four corners.
      // Non-uniform or elliptical corners fall back to AlphaMask for accuracy. Snap the tiny
      // float spread to one radius so the drawn outline matches the SDF exactly.
      info.type = GlassShapeType::RoundedRect;
      info.textureGeometry = false;
      auto radiusX = (radii[0].x + radii[1].x + radii[2].x + radii[3].x) * 0.25f;
      auto radiusY = (radii[0].y + radii[1].y + radii[2].y + radii[3].y) * 0.25f;
      info.cornerRadius = (radiusX + radiusY) * 0.5f;
      info.shapeRRect = RRect::MakeRectXY(rRect.rect(), info.cornerRadius, info.cornerRadius);
    }
  } else if (path.isOval(&rect)) {
    info.type = GlassShapeType::Ellipse;
    info.textureGeometry = false;
    info.shapeRRect = RRect::MakeOval(rect);
  } else if (path.isRect(&rect)) {
    info.type = GlassShapeType::RoundedRect;
    info.textureGeometry = false;
    info.cornerRadius = 0.0f;
    info.shapeRRect = RRect::MakeRect(rect);
  }
  return info;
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
  // The value is constrained on entry, so the render path can convert it without re-clamping.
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
  float sigma = FrostSigmaLayerPixels(_frost) * contentScale;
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
  auto minHalf = std::min(maxWidth, maxHeight) * 0.5f;
  float refractionOutset =
      GetRefractionOutset(getRefractionMaxDisplacement(minHalf), getDispersionFactor());
  refractionOutset = refractionOutset * contentScale + 1.0f;
  float sigma = FrostSigmaLayerPixels(_frost) * contentScale;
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
  // Distance-field generation is deferred to the refraction filter, so a missing GPU context at
  // record time (for example, recording into a Picture) does not skip the effect. The texture size
  // limit is only used to size intermediates; without a context the conservative default keeps
  // every recorded layout allocatable during playback.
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
  // The field geometry uses the exact vector bounds, not the rounded raster size. Dividing the
  // integer raster dimensions by the content scale jitters by up to half a pixel per zoom step,
  // which changes every derived field parameter and defeats the field cache.
  auto origWidth = contentWidth / input.contentScale;
  auto origHeight = contentHeight / input.contentScale;
  auto exactBounds = input.content->getBounds(true);
  Rect layerShapeBounds = {};
  bool hasExactShape = false;
  if (input.content->type() == StyleInputSource::Type::Geometry) {
    auto* geometrySource = static_cast<GeometryInputSource*>(input.content.get());
    layerShapeBounds = geometrySource->layerBounds();
    hasExactShape = geometrySource->shape().has_value();
  }
  if (!hasExactShape && !layerShapeBounds.isEmpty() &&
      input.content->type() == StyleInputSource::Type::Geometry) {
    // A Geometry raster source starts at the layer's own content bounds, so its exact vector-frame
    // bounds sit at the source-image origin with the layer-space size. Deriving them from the
    // recorded layer bounds removes the zoom-dependent raster tight-bounds jitter from frameShift
    // and sourceCrop.
    exactBounds = Rect::MakeWH(layerShapeBounds.width() * input.contentScale,
                               layerShapeBounds.height() * input.contentScale);
  } else if (!hasExactShape && !exactBounds.isEmpty()) {
    // Raster-backed sources report tight bounds that can exceed the raster (for example expanded
    // stroke outlines); the painted region is the intersection with the content image.
    if (!exactBounds.intersect(fullContentBounds) || exactBounds.isEmpty()) {
      return;
    }
  }
  if (!layerShapeBounds.isEmpty() && layerShapeBounds.width() > 0.0f &&
      layerShapeBounds.height() > 0.0f) {
    // Read the size in layer space directly. Scaling the shape bounds by contentScale and dividing
    // them back introduces a one-ulp round-trip that changes the field cache key across zoom steps.
    origWidth = layerShapeBounds.width();
    origHeight = layerShapeBounds.height();
  } else if (!exactBounds.isEmpty()) {
    // Fallback sources without recorded layer-space bounds carry the same zoom round-trip noise;
    // snap the extent to a fine grid so the field cache key stays stable across fractional zoom
    // steps. Keep the frame extent and the source crop on the same snapped size so the field core
    // stays aligned with the shader.
    origWidth = QuantizeLayerExtent(exactBounds.width() / input.contentScale);
    origHeight = QuantizeLayerExtent(exactBounds.height() / input.contentScale);
    exactBounds.right = exactBounds.left + origWidth * input.contentScale;
    exactBounds.bottom = exactBounds.top + origHeight * input.contentScale;
  }
  auto origBounds = Rect::MakeWH(origWidth, origHeight);
  if (usesTightFrame) {
    // Glass works in the tight raster's coordinate frame. The content raster remains conservative
    // so sibling styles share one recording. Crop before filtering so convolution and shader
    // phases cannot retain the conservative raster's dimensions.
    bgOffset -= tightOrigin;
    auto normalizedBgRect = Rect::MakeWH(contentWidth, contentHeight);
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
  auto shapeInfo = DetectGlassShape(input);
  shapeInfo.textureGeometry = shouldUseTextureGeometry(shapeInfo.type);
  // Only geometry read from the layer carries a version, and the height-field cache is keyed by it.
  auto geometryVersion = input.content->contentVersion();

  float scaleRatioX = 1.0f;
  float scaleRatioY = 1.0f;
  bool usesLocalEvaluation = false;
  bool backgroundCoarsened = false;
  Rect visibleRect = {};
  Rect refractInputRect = {};
  float frostDownscale = 1.0f;
  float frostScaleX = 1.0f;
  float frostScaleY = 1.0f;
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
      frostDownscale = std::min(frostDownscale, 1.0f / static_cast<float>(BackdropCoarsenFactor));
    }
    if (frostDownscale < 1.0f) {
      int scaledW = std::max(
          1, static_cast<int>(std::round(static_cast<float>(bgImage->width()) * frostDownscale)));
      int scaledH = std::max(
          1, static_cast<int>(std::round(static_cast<float>(bgImage->height()) * frostDownscale)));
      auto scaledBg = bgImage->makeScaled(scaledW, scaledH, SamplingOptions(FilterMode::Linear));
      if (scaledBg != nullptr) {
        // Integer sizes make the real scale differ slightly from the requested one. Carry the real
        // ratios into the pixel mappings; the nominal factor would misplace displaced samples.
        frostScaleX = static_cast<float>(scaledW) / static_cast<float>(bgImage->width());
        frostScaleY = static_cast<float>(scaledH) / static_cast<float>(bgImage->height());
        bgImage = std::move(scaledBg);
        bgOffset.x *= frostScaleX;
        bgOffset.y *= frostScaleY;
        scaleRatioX *= frostScaleX;
        scaleRatioY *= frostScaleY;
        backgroundCoarsened = true;
      } else {
        frostDownscale = 1.0f;
        frostScaleX = 1.0f;
        frostScaleY = 1.0f;
      }
    }

    refractInputRect = visibleRect;
    if (_refraction > 0 || _lightIntensity > 0) {
      auto minHalf = std::min(origWidth, origHeight) * 0.5f;
      float refractionOutset =
          GetRefractionOutset(getRefractionMaxDisplacement(minHalf), getDispersionFactor());
      refractionOutset = std::ceil(refractionOutset * input.contentScale + 1.0f);
      refractInputRect.outset(refractionOutset, refractionOutset);
      // Refraction samples toward the layer interior (the distance-field gradient points inward),
      // so the sampling range never extends past the layer content bounds.
      refractInputRect.intersect(Rect::MakeWH(contentWidth, contentHeight));
      refractInputRect.roundOut();
    }
    auto backgroundInputRect = refractInputRect;
    backgroundInputRect.scale(frostScaleX, frostScaleY);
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
    if ((_refraction > 0 || _lightIntensity > 0) && !backgroundCoarsened) {
      bgScale = std::min(bgScale, 1.0f / static_cast<float>(BackdropCoarsenFactor));
    }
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
    if (shapeInfo.textureGeometry) {
      float minHalf = std::min(origBounds.width(), origBounds.height()) * 0.5f;
      float glassThickness = getGlassThickness(minHalf);
      // Captured single-channel tent passes use a layer-space radius of depth / 2. A tent of that
      // radius spans about depth layer pixels, matching the captured inward bevel extent. The
      // minimum and maximum remain TGFX field-resolution limits, not reference-renderer guarantees.
      float smoothingRadiusLayerPixels =
          std::clamp(glassThickness * 0.5f, 2.0f, static_cast<float>(MaxHeightFieldBlurRadius));
      // Quantizing the blur radius to whole layer pixels lets a depth-slider drag reuse a field for
      // several adjacent steps instead of regenerating one per slider value; the shader's
      // displacement still uses the exact depth. The gradient stencil reach is bounded by a fixed
      // constant instead of a quantized per-depth value, so it does not split otherwise identical
      // fields into extra cache entries.
      smoothingRadiusLayerPixels = std::round(smoothingRadiusLayerPixels);
      float fullMaxDim = std::max(origBounds.width(), origBounds.height());
      float fullMinDim = std::min(origBounds.width(), origBounds.height());
      float maxTextureSizeF = static_cast<float>(maxTextureSize);
      if (maxTextureSizeF < 1.0f || fullMaxDim <= 0.0f || fullMinDim <= 0.0f) {
        return;
      }
      static constexpr float MAX_HEIGHT_FIELD_SIZE = 2048.0f;
      static constexpr float MIN_SHORT_SIDE_TEXELS = 256.0f;
      float maxAllowedDim = std::min(maxTextureSizeF, MAX_HEIGHT_FIELD_SIZE);
      if (maxAllowedDim < 1.0f) {
        return;
      }
      float minShortSideScale = MIN_SHORT_SIDE_TEXELS / fullMinDim;
      float fieldScale = std::min(maxAllowedDim / fullMaxDim, std::max(1.0f, minShortSideScale));
      // Every exact outline, not only complex text, seeds its bevel from the path and takes a
      // zoom-quantized density. The highlight is only about 0.7 layer pixels of signed distance;
      // below one bevel texel per screen pixel it cannot be reconstructed and stair-steps. The
      // density quantization keeps each zoom level on one cached field, and the path seed avoids
      // the half-texel error of thresholding raster coverage.
      const bool hasExactOutline = shapeInfo.hasPath;
      auto needsDenseCoverage = hasExactOutline && shapeInfo.shapePath.countPoints() > 64;
      if (needsDenseCoverage) {
        // Complex text outlines also need a field-resolution height source; simple large shapes
        // keep the captured density to bound height-field cost.
        fieldScale = std::max(fieldScale,
                              std::min(DenseFieldTexelsPerLayerPixel, maxAllowedDim / fullMaxDim));
      }
      // The tent blur has a fixed 64-texel radius limit. Cap the field density so the requested
      // layer-space smoothing radius stays below that limit; at four texels per layer pixel any
      // radius above 16 layer pixels would otherwise be truncated.
      fieldScale = std::min(fieldScale, static_cast<float>(MaxHeightFieldBlurRadius) * 0.95f /
                                            smoothingRadiusLayerPixels);
      if (!(fieldScale > 0.0f) || !std::isfinite(fieldScale)) {
        return;
      }

      auto makeFullDimensions = [&](int* width, int* height) {
        *width = std::max(1, static_cast<int>(std::round(origBounds.width() * fieldScale)));
        *height = std::max(1, static_cast<int>(std::round(origBounds.height() * fieldScale)));
      };
      int fieldWidth = 0;
      int fieldHeight = 0;
      makeFullDimensions(&fieldWidth, &fieldHeight);
      Point fieldPixelToLayerPixel = {origBounds.width() / static_cast<float>(fieldWidth),
                                      origBounds.height() / static_cast<float>(fieldHeight)};
      // Rounding the dimensions or the one-texel minimum can still raise the effective texel
      // radius above the blur limit; clamp the smoothing radius to the actual allocation.
      auto maxSmoothingLayerPixels =
          std::floor((static_cast<float>(MaxHeightFieldBlurRadius) - 1.0f) *
                     std::min(fieldPixelToLayerPixel.x, fieldPixelToLayerPixel.y));
      if (maxSmoothingLayerPixels >= 2.0f && smoothingRadiusLayerPixels > maxSmoothingLayerPixels) {
        smoothingRadiusLayerPixels = maxSmoothingLayerPixels;
      }
      float fieldReach = smoothingRadiusLayerPixels + MaxHeightFieldGradientReach + 2.0f;
      // The allocation limit includes transparent blur support, not just the coverage grid.
      fieldScale = std::min(fieldScale, (maxAllowedDim - 3.0f) / (fullMaxDim + 2.0f * fieldReach));
      if (!(fieldScale > 0.0f)) {
        return;
      }
      makeFullDimensions(&fieldWidth, &fieldHeight);
      Rect textureRect =
          Rect::MakeWH(static_cast<float>(fieldWidth), static_cast<float>(fieldHeight));
      // The field covers the whole layer rather than the visible window. A field independent of the
      // window lets every tile, pan, and zoom step within one density level share one cached field,
      // and the full layer always fits the allocation limit checked above.
      textureRect.outset(std::ceil(fieldReach * fieldScale), std::ceil(fieldReach * fieldScale));
      if (textureRect.isEmpty()) {
        return;
      }
      fieldPixelToLayerPixel = {origBounds.width() / static_cast<float>(fieldWidth),
                                origBounds.height() / static_cast<float>(fieldHeight)};
      GlassHeightFieldRequest heightFieldRequest = {};
      std::shared_ptr<Image> fieldSource = contentImage;
      // The path raster is drawn in the exact shape-bounds frame at a density derived from the
      // field and is independent of zoom, so it serves as both the bevel source and the height
      // source. Using the zoom-scaled content raster for height would make the cached field depend
      // on the zoom it was first generated at. Recording the picture and transforming the outline
      // are deferred to a cache miss so cache hits pay no per-draw picture or path copy cost.
      if (shapeInfo.hasPath) {
        auto maxPathScale = maxAllowedDim / std::max(origBounds.width(), origBounds.height());
        // The path raster follows the field density rather than the zoom, so it stays the same
        // while the view zooms within one density level.
        auto pathScale = std::min(std::max(fieldScale, 2.0f), maxPathScale);
        if (!(pathScale > 0.0f)) {
          pathScale = fieldScale;
        }
        int pathWidth = std::max(1, static_cast<int>(std::round(origBounds.width() * pathScale)));
        int pathHeight = std::max(1, static_cast<int>(std::round(origBounds.height() * pathScale)));
        // The path raster and the bevel seed share the exact shape-bounds frame used by the
        // fields. Anchoring them to the rounded content-raster offset shifts the outline by a
        // fraction of a pixel per zoom and clips the leading extent at the raster border.
        Point shapeOrigin = {contentOffset.x / input.contentScale,
                             contentOffset.y / input.contentScale};
        if (!layerShapeBounds.isEmpty()) {
          shapeOrigin.x = layerShapeBounds.left;
          shapeOrigin.y = layerShapeBounds.top;
        } else if (!exactBounds.isEmpty()) {
          shapeOrigin.x = (contentOffset.x + exactBounds.left) / input.contentScale;
          shapeOrigin.y = (contentOffset.y + exactBounds.top) / input.contentScale;
        }
        auto pathScaleX = static_cast<float>(pathWidth) / origBounds.width();
        auto pathScaleY = static_cast<float>(pathHeight) / origBounds.height();
        auto pathMatrix = Matrix::MakeScale(pathScaleX, pathScaleY);
        pathMatrix.postTranslate(-shapeOrigin.x * pathScaleX, -shapeOrigin.y * pathScaleY);
        heightFieldRequest.pathOutline = shapeInfo.shapePath;
        heightFieldRequest.pathMatrix = pathMatrix;
        heightFieldRequest.pathRasterWidth = pathWidth;
        heightFieldRequest.pathRasterHeight = pathHeight;
        fieldSource = nullptr;
      }
      if (fieldSource == contentImage) {
        if (!exactBounds.isEmpty() && exactBounds.width() > 0.0f && exactBounds.height() > 0.0f) {
          // The conservative content raster covers the full node frame while the field core covers
          // the exact shape bounds. Record the crop here and let field generation build the
          // remapped source only on a cache miss.
          heightFieldRequest.sourceCrop = exactBounds;
        } else {
          fieldSource = effectImage;
        }
      }
      heightFieldRequest.source = fieldSource;
      heightFieldRequest.width = fieldWidth;
      heightFieldRequest.height = fieldHeight;
      heightFieldRequest.textureRect = textureRect;
      heightFieldRequest.smoothingRadiusLayerPixels = smoothingRadiusLayerPixels;
      // The captured reference uses a one-layer-pixel optical bevel, independent of depth.
      heightFieldRequest.bevelWidthLayerPixels = 1.0f;
      heightFieldRequest.bevelTexelsPerLayerPixel =
          hasExactOutline ? BevelTexelsPerLayerPixel : 2.0f;
      heightFieldRequest.pixelToLayerPixel = fieldPixelToLayerPixel;
      // Fields are cached per geometry version, so only geometry read from the layer can use the
      // cache.
      // The cache is context independent: it holds parameter keys and lets the playback resolve the
      // textures with its own context. Attaching it at record time matters because an editor may
      // record the style into a picture first, where no surface exists yet.
      if (geometryVersion != 0) {
        heightFieldRequest.cache = GetGlassHeightFieldCache(geometryVersion);
      }
      if (!heightFieldRequest.isValid()) {
        // The parameters passed validation, so this is a generation failure rather than bad input.
        // Keep glassFilter null and draw the frosted backdrop instead of dropping the layer.
        LOGE("GlassStyle: Failed to create the height field request.");
      } else {
        HeightFieldSampling heightFieldSampling = {};
        heightFieldSampling.pixelToLayerPixel = fieldPixelToLayerPixel;
        glassFilter = getHeightFieldRefractionFilter(halfW, halfH, heightFieldSampling, mapping,
                                                     heightFieldRequest);
      }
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

  if (!shapeInfo.textureGeometry) {
    // SDF path: draw through the vector shape (RRect) so the glass effect is clipped to the
    // layer's analytical outline. Scale layer-local coordinates to content pixel space, then
    // subtract contentOffset because the canvas is in the conservative content raster's frame.
    auto drawRRect = shapeInfo.shapeRRect;
    drawRRect.scale(input.contentScale, input.contentScale);
    drawRRect.offset(-contentOffset.x, -contentOffset.y);
    canvas->drawRRect(drawRRect, paint);
  } else {
    // AlphaMask path: use the vector path for GPU-native AA when available, avoiding the
    // resolution-dependent alpha mask that produces stair-stepping on low-zoom diagonal edges.
    if (shapeInfo.hasPath) {
      auto drawPath = shapeInfo.shapePath;
      auto pathMatrix = Matrix::MakeScale(input.contentScale, input.contentScale);
      pathMatrix.postTranslate(-contentOffset.x, -contentOffset.y);
      drawPath.transform(pathMatrix);
      canvas->drawPath(drawPath, paint);
    } else {
      auto maskImage = contentImage;
      float maskScaleX = 1.0f;
      float maskScaleY = 1.0f;
      auto maskMaxDimension = std::max(maskImage->width(), maskImage->height());
      if (maskMaxDimension > maxTextureSize) {
        float maskScale = static_cast<float>(maxTextureSize) / static_cast<float>(maskMaxDimension);
        int maskWidth = std::max(
            1, static_cast<int>(std::round(static_cast<float>(maskImage->width()) * maskScale)));
        int maskHeight = std::max(
            1, static_cast<int>(std::round(static_cast<float>(maskImage->height()) * maskScale)));
        maskImage =
            maskImage->makeScaled(maskWidth, maskHeight, SamplingOptions(FilterMode::Linear));
        if (maskImage == nullptr) {
          return;
        }
        maskScaleX = static_cast<float>(contentImage->width()) / static_cast<float>(maskWidth);
        maskScaleY = static_cast<float>(contentImage->height()) / static_cast<float>(maskHeight);
      }
      auto maskShader = Shader::MakeImageShader(maskImage, TileMode::Decal, TileMode::Decal,
                                                SamplingOptions(FilterMode::Linear));
      maskShader = maskShader->makeWithMatrix(Matrix::MakeScale(maskScaleX, maskScaleY));
      paint.setMaskFilter(MaskFilter::MakeShader(maskShader, false));
      auto contentRect = Rect::MakeWH(static_cast<float>(contentImage->width()),
                                      static_cast<float>(contentImage->height()));
      canvas->drawRect(contentRect, paint);
    }
  }
}

std::shared_ptr<ImageFilter> GlassStyle::getFrostFilter(float contentScale) {
  if (frostFilter && FloatNearlyEqual(currentFrostScale, contentScale)) {
    return frostFilter;
  }
  currentFrostScale = contentScale;
  float sigma = FrostSigmaLayerPixels(_frost) * contentScale;
  frostFilter = ImageFilter::Blur(sigma, sigma, TileMode::Mirror);
  return frostFilter;
}

void GlassStyle::invalidateFrostFilter() {
  frostFilter = nullptr;
  invalidateTransform();
}

bool GlassStyle::shouldUseTextureGeometry(GlassShapeType shapeType) const {
  return shapeType == GlassShapeType::AlphaMask;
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
  // A non-positive scale makes the derived geometry degenerate, so that alone disables lighting.
  // Texture evaluation keeps its light enabled at every positive scale.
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
  sdfParams.glassThickness = getGlassThickness(minHalf);
  sdfParams.refractionFactor = getRefractionFactor();
  sdfParams.splay = std::clamp(_splay / 100.0f, 0.0f, 1.0f);
  sdfParams.lightAngle = _lightAngle;
  sdfParams.enableEdgeLighting = params.lightIntensity > 0.0f;
  sdfParams.frameWidth = mapping.geometryFrameSize.x;
  sdfParams.frameHeight = mapping.geometryFrameSize.y;
  sdfParams.frameShiftX = mapping.geometryFrameShift.x;
  sdfParams.frameShiftY = mapping.geometryFrameShift.y;
  return std::make_shared<GlassRefractionImageFilter>(params, sdfParams,
                                                      GlassHeightFieldGeometryParams{});
}

std::shared_ptr<GlassRefractionImageFilter> GlassStyle::getHeightFieldRefractionFilter(
    float halfWidth, float halfHeight, const HeightFieldSampling& heightFieldSampling,
    const BackgroundMapping& mapping, const GlassHeightFieldRequest& heightFieldRequest) {
  auto params = makeBaseRefractionParams(halfWidth, halfHeight, mapping);
  params.shapeType = GlassShapeType::AlphaMask;
  float minHalf = std::min(halfWidth, halfHeight);
  params.maxDisplacement = getRefractionMaxDisplacement(minHalf);

  GlassHeightFieldGeometryParams heightFieldParams = {};
  heightFieldParams.halfW = halfWidth;
  heightFieldParams.halfH = halfHeight;
  heightFieldParams.refractionFactor = getRefractionFactor();
  heightFieldParams.splay = std::clamp(_splay / 100.0f, 0.0f, 1.0f);
  heightFieldParams.glassThickness = getGlassThickness(minHalf);
  heightFieldParams.lightAngle = _lightAngle;
  heightFieldParams.enableEdgeLighting = params.lightIntensity > 0.0f;
  heightFieldParams.fieldPixelToLayerPixelX = heightFieldSampling.pixelToLayerPixel.x;
  heightFieldParams.fieldPixelToLayerPixelY = heightFieldSampling.pixelToLayerPixel.y;
  heightFieldParams.frameWidth = mapping.geometryFrameSize.x;
  heightFieldParams.frameHeight = mapping.geometryFrameSize.y;
  heightFieldParams.frameShiftX = mapping.geometryFrameShift.x;
  heightFieldParams.frameShiftY = mapping.geometryFrameShift.y;
  return std::make_shared<GlassRefractionImageFilter>(params, GlassSDFGeometryParams{},
                                                      heightFieldParams, heightFieldRequest);
}

}  // namespace tgfx
