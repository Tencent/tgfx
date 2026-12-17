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
#include <limits>
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "layers/CanvasUtils.h"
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

// Sampling parameters of the refraction and edge-light UDF textures.
struct GlassStyle::UDFSampling {
  Point pixelToLayerPixel;
  float gradientSampleRadius = 0.0f;
  Point edgeSpan;
  Point textureOrigin;
  Point edgePixelToLayerPixel;
  Point edgeTextureOrigin;
};

static bool RadiusWithinTolerance(float first, float second, float tolerance) {
  return std::abs(first - second) <= tolerance;
}

static float RadiusTolerance(const RRect& rRect) {
  const auto& rect = rRect.rect();
  const auto maxCoord = std::max(
      {std::abs(rect.left), std::abs(rect.top), std::abs(rect.right), std::abs(rect.bottom), 1.0f});
  return std::max(1e-5f, 4.0f * std::numeric_limits<float>::epsilon() * maxCoord);
}

static constexpr float MaxFrostSigma = 50.0f;
static constexpr float MaxBackgroundSize = 2048.0f;
// Fallback texture size limit used when no GPU context is available at record time. Kept equal to
// the UDF size cap so recorded intermediate sizes stay allocatable on any playback device.
static constexpr int DefaultMaxTextureSize = 2048;

// Parameter values enter from editors; reject non-finite input at the boundary instead of letting
// it reach shader uniforms, where a NaN would propagate into the rendered pixels.
static float SanitizePercent(float value) {
  return std::isfinite(value) ? std::clamp(value, 0.0f, 100.0f) : 0.0f;
}

static float SanitizeAngle(float value) {
  return std::isfinite(value) ? value : 0.0f;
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

// Below this content scale the edge light field is too coarse to reconstruct, so it is switched off
// instead of rendered from unreliable gradients.
static constexpr float EdgeLightMinContentScale = 0.5f;

// The edge light is drawn on the glass bevel, so the band is the bevel width in layer pixels. 1.5
// keeps the visible highlight near one pixel wide, tuned below the ~2px measured from Figma. The
// one-screen-pixel floor keeps the falloff from collapsing into a hard threshold at reduced content
// scales, and it also sets the lower bound where the band would start flickering on sub-pixel edges.
static float GetEdgeBandLayerPixels(float contentScale) {
  if (contentScale <= 0.0f) {
    return 1.5f;
  }
  return std::max(1.5f, 1.0f / contentScale);
}

// Both paths use the same physical displacement bound in layer pixels. The UDF applies its
// proximity shaping before the refraction shader clamps the final displacement to this bound, so
// the sampling outset always covers the shader result; dispersion extends the channel spread.
static float GetRefractionOutset(float maxDisplacement, float dispersion) {
  return std::max(maxDisplacement * (1.0f + dispersion), 1.0f);
}

static float GetGradientSampleRadius(float glassThickness, float minHalf,
                                     const Point& udfPixelToLayerPixel) {
  // A one-texel floor changes the normalized gradient span whenever UDF density changes with K.
  // Use a fixed fraction of the shape instead, so uniform scaling only changes the displacement
  // magnitude and leaves the reconstructed gradient profile scale-invariant. The actual texel size
  // remains a fallback for resource-limited UDFs whose density cap drops below the short-side floor.
  static constexpr float MinGradientSpanRatio = 1.0f / 128.0f;
  auto normalizedSpan =
      std::max(glassThickness * 0.05f, std::max(minHalf, 0.0f) * MinGradientSpanRatio);
  return std::max(normalizedSpan, std::max(udfPixelToLayerPixel.x, udfPixelToLayerPixel.y));
}

struct GlassShapeInfo {
  GlassShapeType type = GlassShapeType::AlphaMask;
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
    // Path::isRRect() reconstructs radii from path points, so transformed fractional radii can
    // drift by a few ULPs of the coordinate magnitude. Treat near-uniform corners as uniform to
    // keep the SDF path stable, while real corner differences still fall back to AlphaMask.
    auto radii = rRect.radii();
    auto avgX = (radii[0].x + radii[1].x + radii[2].x + radii[3].x) * 0.25f;
    auto avgY = (radii[0].y + radii[1].y + radii[2].y + radii[3].y) * 0.25f;
    auto tolerance = RadiusTolerance(rRect);
    auto nearAverage = true;
    for (const auto& radius : radii) {
      nearAverage = nearAverage && RadiusWithinTolerance(radius.x, avgX, tolerance) &&
                    RadiusWithinTolerance(radius.y, avgY, tolerance);
    }
    if (nearAverage && RadiusWithinTolerance(avgX, rRect.rect().width() * 0.5f, tolerance) &&
        RadiusWithinTolerance(avgY, rRect.rect().height() * 0.5f, tolerance)) {

      info.type = GlassShapeType::Ellipse;
      if (!rRect.isOval()) {
        info.shapeRRect = RRect::MakeOval(rRect.rect());
      }
    } else if (nearAverage && RadiusWithinTolerance(avgX, avgY, tolerance)) {
      info.type = GlassShapeType::RoundedRect;
      info.cornerRadius = (avgX + avgY) * 0.5f;

      info.shapeRRect = RRect::MakeRectXY(rRect.rect(), info.cornerRadius, info.cornerRadius);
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
  auto origWidth = contentWidth / input.contentScale;
  auto origHeight = contentHeight / input.contentScale;
  auto exactBounds = Rect::MakeEmpty();
  if (shapeInfo.type != GlassShapeType::AlphaMask) {
    exactBounds = input.content->getBounds(true);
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
      // recorded layer bounds removes the zoom-dependent raster tight-bounds jitter from frameShift.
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
      // them back introduces a one-ulp round-trip that changes derived geometry across zoom steps.
      origWidth = layerShapeBounds.width();
      origHeight = layerShapeBounds.height();
    } else if (!exactBounds.isEmpty()) {
      // Fallback sources without recorded layer-space bounds carry the same zoom round-trip noise;
      // snap the extent to a fine grid so the geometry stays stable across fractional zoom steps.
      origWidth = QuantizeLayerExtent(exactBounds.width() / input.contentScale);
      origHeight = QuantizeLayerExtent(exactBounds.height() / input.contentScale);
      exactBounds.right = exactBounds.left + origWidth * input.contentScale;
      exactBounds.bottom = exactBounds.top + origHeight * input.contentScale;
    }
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
  bool edgeLightEnabled = input.contentScale > EdgeLightMinContentScale;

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
      // Refraction samples toward the layer interior (UDF gradient points inward), so the
      // sampling range never extends past the layer content bounds.
      refractInputRect.intersect(Rect::MakeWH(contentWidth, contentHeight));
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
      // Tent blur approximates the UDF. The radius is in layer pixels and follows the physical
      // thickness; the density cap below, not an absolute depth cap, keeps the kernel texel-bounded.
      float blurRadius = glassThickness * 0.3f;
      // Nominal layer-space tent reach, before the texel-count floors below are applied. The
      // density budget uses this value so the cap tracks the physical radius, not the floors.
      float nominalTentRadius = std::min(blurRadius, minHalf);
      auto visibleContentRect = Rect::MakeWH(contentWidth, contentHeight);
      if (clipBounds.has_value() && !visibleContentRect.intersect(*clipBounds)) {
        return;
      }
      float fullMaxDim = std::max(contentWidth, contentHeight);
      float maxTextureSizeF = static_cast<float>(maxTextureSize);
      if (maxTextureSizeF < 1.0f) {
        return;
      }
      // The refraction field is low frequency but needs a large layer-space reach, so its density
      // is anchored to the layer size. The cap leaves room for the widest tent and shader halos
      // that can be added around the generated window.
      static constexpr float MAX_UDF_SHADER_HALO = GlassUDFMaxTentRadius * 0.5f + 1.0f;
      static constexpr float MAX_UDF_BLUR_HALO = GlassUDFMaxTentRadius + 1.0f;
      static constexpr float MAX_UDF_SIZE = 2048.0f;
      float maxAllowedDim = std::min(maxTextureSizeF, MAX_UDF_SIZE) -
                            (MAX_UDF_SHADER_HALO + MAX_UDF_BLUR_HALO) * 2.0f;
      if (maxAllowedDim < 1.0f) {
        return;
      }
      static constexpr float MIN_SHORT_SIDE_TEXELS = 256.0f;
      float fullMinDim = std::min(contentWidth, contentHeight);
      float udfScale =
          CalculateGlassUDFScale(fullMaxDim, fullMinDim, maxAllowedDim, MIN_SHORT_SIDE_TEXELS);
      // Layer-pixel-to-source-pixel ratio per axis (= contentScale on both axes). Used to convert
      // the layer-space radius into the UDF texel density.
      float layerToSourceX = contentWidth / origBounds.width();
      float layerToSourceY = contentHeight / origBounds.height();
      // The UDF has a hard box-limited tent radius (GlassUDFMaxTentRadius). Clamping the radius
      // would shrink the layer-space transition band as the density grows with zoom * DPR, so the
      // density is lowered instead: the physical radius has priority, and the density is capped so
      // that radius * density never exceeds the tent box. This can leave the short axis of a narrow
      // shape below MIN_SHORT_SIDE_TEXELS, which is the intended trade-off for a stable radius.
      float layerToSourceMax = std::max(layerToSourceX, layerToSourceY);
      float densityCap =
          static_cast<float>(GlassUDFMaxTentRadius) / std::max(nominalTentRadius, 1e-4f);
      udfScale = std::min(udfScale, densityCap / layerToSourceMax);
      if (!(udfScale > 0.0f) || !std::isfinite(udfScale)) {
        return;
      }
      int udfWidth = std::max(1, static_cast<int>(std::round(contentWidth * udfScale)));
      int udfHeight = std::max(1, static_cast<int>(std::round(contentHeight * udfScale)));
      // The UDF dimensions are rounded independently, so each axis needs its own layer-pixel
      // conversion ratio. Both values use origBounds so the shader still operates in layer space.
      float udfPixelToLayerPixelX = origBounds.width() / static_cast<float>(udfWidth);
      float udfPixelToLayerPixelY = origBounds.height() / static_cast<float>(udfHeight);
      // Blur radius in UDF pixel space. The horizontal pass samples the content image directly into
      // the target UDF core, so resizing does not require an intermediate texture.
      // The radius scales with udfScale, keeping the layer-space radius constant.
      //
      // The radius is converted back to layer pixels through the *rounded* per-axis texel density
      // (rhoX/rhoY), not the ideal udfScale, so independent rounding cannot shift the tent reach.
      float rhoX = static_cast<float>(udfWidth) / origBounds.width();
      float rhoY = static_cast<float>(udfHeight) / origBounds.height();
      // Low depth on a large layer leaves the refraction kernel below one UDF texel, which turns
      // the coverage ramp into per-texel steps. The internal floor lifts the layer-space radius so
      // the kernel spans at least MIN_FINE_TENT_TEXELS texels on both axes: it divides by the
      // rounded per-axis density min(rhoX, rhoY), so an axis that rounds down still stays covered.
      // The density cap above runs first, so this floor only widens the physical radius; it never
      // shrinks it.
      static constexpr float MIN_FINE_TENT_TEXELS = 2.0f;
      float minBlurRadius = MIN_FINE_TENT_TEXELS / std::min(rhoX, rhoY);
      blurRadius = std::max(blurRadius, minBlurRadius);
      float effectiveBlurRadius = std::min(blurRadius, minHalf);
      Point fineRadius = {
          std::min(effectiveBlurRadius * rhoX, static_cast<float>(GlassUDFMaxTentRadius)),
          std::min(effectiveBlurRadius * rhoY, static_cast<float>(GlassUDFMaxTentRadius))};
      Point udfPixelToLayerPixel = {udfPixelToLayerPixelX, udfPixelToLayerPixelY};
      float gradientSampleRadius =
          GetGradientSampleRadius(glassThickness, minHalf, udfPixelToLayerPixel);
      float fineHaloX = std::ceil(gradientSampleRadius / udfPixelToLayerPixelX) + 1.0f;
      float fineHaloY = std::ceil(gradientSampleRadius / udfPixelToLayerPixelY) + 1.0f;
      // Only the visible window of the refraction field is generated, plus the halo the shader
      // samples for its gradient. A window that already spans most of the field is widened to the
      // whole field instead, so the two cases do not differ by a few pixels of allocation.
      float contentToUDFX = static_cast<float>(udfWidth) / contentWidth;
      float contentToUDFY = static_cast<float>(udfHeight) / contentHeight;
      auto visibleUDFRect = Rect::MakeLTRB(std::floor(visibleContentRect.left * contentToUDFX),
                                           std::floor(visibleContentRect.top * contentToUDFY),
                                           std::ceil(visibleContentRect.right * contentToUDFX),
                                           std::ceil(visibleContentRect.bottom * contentToUDFY));
      auto fullFineRect =
          Rect::MakeLTRB(-fineHaloX, -fineHaloY, static_cast<float>(udfWidth) + fineHaloX,
                         static_cast<float>(udfHeight) + fineHaloY);
      auto fineTextureRect = visibleUDFRect.makeOutset(fineHaloX, fineHaloY);
      if (!fineTextureRect.intersect(fullFineRect)) {
        return;
      }
      fineTextureRect.roundOut();
      static constexpr float LOCAL_UDF_AREA_THRESHOLD = 0.7f;
      if (fineTextureRect.area() >= fullFineRect.area() * LOCAL_UDF_AREA_THRESHOLD) {
        fineTextureRect = fullFineRect;
        fineTextureRect.roundOut();
      }
      Point udfTextureOrigin = {fineTextureRect.left, fineTextureRect.top};

      // The edge light field needs a narrow layer-space reach but high precision, so its texture
      // covers a grid cell instead of the whole layer. The grid is anchored to the content origin
      // and each cell is a fixed screen-space footprint converted to layer space; cells are
      // disjoint, so each tile samples the single cell it falls into.
      bool enableEdgeLighting = getLightIntensityFactor() > 0.0f && edgeLightEnabled;

      auto contentRect = Rect::MakeWH(contentWidth, contentHeight);
      auto tileClip = clipBounds.has_value() ? *clipBounds : contentRect;
      // The grid granularity is a fixed screen-space footprint; the clip bounds are in content
      // pixels, which map one-to-one with screen pixels here, so no scale conversion is needed.
      static constexpr float EDGE_CELL_SCREEN_PIXELS = 1024.0f;
      float cellSize = EDGE_CELL_SCREEN_PIXELS;
      // The cell is anchored to the content origin so its boundaries stay stable across frames, and
      // it is expanded outwards to fully contain the draw region. A single edge texture is bound
      // for the whole draw, and the draw region is neither one tile nor in phase with this grid:
      // continuous tiles are merged into one rect. Fragments outside the cell would sample past the
      // texture and read zero, turning the shape interior into a false edge.
      auto cell = Rect::MakeLTRB(std::floor(tileClip.left / cellSize) * cellSize,
                                 std::floor(tileClip.top / cellSize) * cellSize,
                                 std::ceil(tileClip.right / cellSize) * cellSize,
                                 std::ceil(tileClip.bottom / cellSize) * cellSize);
      if (!cell.intersect(contentRect)) {
        cell = tileClip;
        cell.intersect(contentRect);
      }

      // Keep at least one edge-field texel per layer pixel. Below 2x zoom this raises the density
      // continuously as contentScale falls; edgeCoreWidth/Height then stay approximately equal to
      // the layer dimensions instead of changing at a zoom threshold. The cell window remains at
      // most about 2048 texels while edge lighting is enabled (contentScale > 0.5).
      static constexpr float MIN_EDGE_CORE_SCALE = 0.5f;
      float edgeScale =
          std::max(MIN_EDGE_CORE_SCALE, 1.0f / std::min(layerToSourceX, layerToSourceY));
      int edgeCoreWidth = std::max(1, static_cast<int>(std::round(contentWidth * edgeScale)));
      int edgeCoreHeight = std::max(1, static_cast<int>(std::round(contentHeight * edgeScale)));
      float edgePixelToLayerPixelX = 1.0f / (edgeScale * layerToSourceX);
      float edgePixelToLayerPixelY = 1.0f / (edgeScale * layerToSourceY);
      // The cell is expressed in the full-layer UDF space, so it must be scaled with the same
      // density as the core. Any other factor would shift the texture origin away from the
      // coordinates the shader derives from the full-layer mapping.

      // This radius controls only the smoothness and reach of the distance field, which the shader
      // turns into a layer-pixel distance by dividing the field height by its reconstructed
      // gradient. Four layer pixels and at least four texels prevent sparse point-like gradients.
      // The visible edge-light width is controlled independently by edgeBandLayerPixels (see
      // GetEdgeBandLayerPixels) and is not coupled to this radius.
      static constexpr float EDGE_FIELD_RADIUS_LAYER_PIXELS = 4.0f;
      static constexpr float MIN_COARSE_TENT_TEXELS = 4.0f;
      Point coarseRadius = {
          std::min(std::max(EDGE_FIELD_RADIUS_LAYER_PIXELS / edgePixelToLayerPixelX,
                            MIN_COARSE_TENT_TEXELS),
                   static_cast<float>(GlassUDFMaxTentRadius)),
          std::min(std::max(EDGE_FIELD_RADIUS_LAYER_PIXELS / edgePixelToLayerPixelY,
                            MIN_COARSE_TENT_TEXELS),
                   static_cast<float>(GlassUDFMaxTentRadius))};
      // edgeSpan describes the field's physical gradient sampling distance, not the visible width.
      float edgeSpanX = coarseRadius.x * edgePixelToLayerPixelX;
      float edgeSpanY = coarseRadius.y * edgePixelToLayerPixelY;
      float edgeHaloX = std::ceil(coarseRadius.x * 0.5f) + 1.0f;
      float edgeHaloY = std::ceil(coarseRadius.y * 0.5f) + 1.0f;
      // The physical texture covers the cell (in the full-layer UDF space) plus the sampling
      // halo; the UDF coordinates keep the full-layer mapping so sampling stays uniform.
      auto edgeWindowUDF = cell;
      edgeWindowUDF.scale(edgeScale, edgeScale);
      auto edgeTextureRect = edgeWindowUDF.makeOutset(edgeHaloX, edgeHaloY);
      edgeTextureRect.roundOut();
      Point edgeTextureOrigin = {edgeTextureRect.left, edgeTextureRect.top};

      // The UDF distance field is computed from the content image directly: its alpha is the
      // layer's geometry as a hard mask, so only image shaders keep transparent holes.
      GlassUDFRequest maskRequest = {};
      maskRequest.source = effectImage;
      maskRequest.coreWidth = udfWidth;
      maskRequest.coreHeight = udfHeight;
      maskRequest.textureRect = fineTextureRect;
      maskRequest.fineRadius = fineRadius;
      maskRequest.field = GlassUDFField::Refraction;
      if (!maskRequest.isValid()) {
        LOGE("GlassStyle: Failed to create refraction UDF.");
        return;
      }
      GlassUDFRequest edgeMaskRequest = {};
      if (enableEdgeLighting) {
        edgeMaskRequest.source = effectImage;
        edgeMaskRequest.coreWidth = edgeCoreWidth;
        edgeMaskRequest.coreHeight = edgeCoreHeight;
        edgeMaskRequest.textureRect = edgeTextureRect;
        edgeMaskRequest.coarseRadius = coarseRadius;
        edgeMaskRequest.field = GlassUDFField::EdgeLight;
        if (!edgeMaskRequest.isValid()) {
          LOGE("GlassStyle: Failed to create edge light UDF.");
          return;
        }
      }
      UDFSampling udf = {};
      udf.pixelToLayerPixel = {udfPixelToLayerPixelX, udfPixelToLayerPixelY};
      udf.gradientSampleRadius = gradientSampleRadius;
      udf.edgeSpan = {edgeSpanX, edgeSpanY};
      udf.textureOrigin = udfTextureOrigin;
      udf.edgePixelToLayerPixel = {edgePixelToLayerPixelX, edgePixelToLayerPixelY};
      udf.edgeTextureOrigin = edgeTextureOrigin;
      glassFilter = getUDFRefractionFilter(halfW, halfH, udf, mapping, maskRequest, edgeMaskRequest,
                                           input.contentScale);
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
  // The analytical SDF light needs no edge field, so it is not bound by the UDF field budget that
  // EdgeLightMinContentScale protects; it stays on for any positive content scale. Only a
  // non-positive scale would make the derived geometry degenerate, so that alone disables it.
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
  return std::make_shared<GlassRefractionImageFilter>(params, sdfParams, GlassUDFGeometryParams{});
}

std::shared_ptr<GlassRefractionImageFilter> GlassStyle::getUDFRefractionFilter(
    float halfWidth, float halfHeight, const UDFSampling& udf, const BackgroundMapping& mapping,
    const GlassUDFRequest& maskRequest, const GlassUDFRequest& edgeMaskRequest,
    float contentScale) {
  auto params = makeBaseRefractionParams(halfWidth, halfHeight, mapping);
  if (contentScale <= EdgeLightMinContentScale) {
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
  udfParams.refractionFactor = getRefractionFactor();
  udfParams.splay = std::clamp(_splay / 100.0f, 0.0f, 1.0f);
  udfParams.gradientSampleRadiusLayerPixels = udf.gradientSampleRadius;
  udfParams.lightAngle = _lightAngle;
  udfParams.edgeBandLayerPixels = GetEdgeBandLayerPixels(contentScale);
  udfParams.udfPixelToLayerPixelX = udf.pixelToLayerPixel.x;
  udfParams.udfPixelToLayerPixelY = udf.pixelToLayerPixel.y;
  udfParams.edgeSpanX = udf.edgeSpan.x;
  udfParams.edgeSpanY = udf.edgeSpan.y;
  udfParams.textureOriginX = udf.textureOrigin.x;
  udfParams.textureOriginY = udf.textureOrigin.y;
  udfParams.edgeTextureOriginX = udf.edgeTextureOrigin.x;
  udfParams.edgeTextureOriginY = udf.edgeTextureOrigin.y;
  udfParams.edgePixelToLayerPixelX = udf.edgePixelToLayerPixel.x;
  udfParams.edgePixelToLayerPixelY = udf.edgePixelToLayerPixel.y;
  return std::make_shared<GlassRefractionImageFilter>(params, GlassSDFGeometryParams{}, udfParams,
                                                      maskRequest, edgeMaskRequest);
}

}  // namespace tgfx
