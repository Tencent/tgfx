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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "core/filters/TextureImageFilter.h"
#include <algorithm>
#include <cmath>
#include "core/filters/ComposeImageFilter.h"
#include "core/shaders/TextureGrainNoiseShader.h"
#include "core/utils/MathExtra.h"
#include "core/utils/TextureGrainNoise.h"
#include "core/utils/Types.h"
#include "gpu/RasterizationUtils.h"
#include "gpu/processors/TextureGrainFragmentProcessor.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/proxies/TextureProxy.h"

namespace tgfx {

namespace {

constexpr float QuantizedGradientMagnitudeBound = 1.008f;
constexpr float FractionDiagonalMagnitudeBound = 1.41421356f;
// Limit materialized source crops to 4096 texels on their long edge. The crop still covers the
// reverse-expanded sampling range; only its raster density is reduced at extreme zoom.
constexpr int TextureFilterMaxSourceRasterDimension = 4096;
static_assert(QuantizedGradientMagnitudeBound * FractionDiagonalMagnitudeBound *
                  TextureGrainWeightSum() <
              TextureGrainDisplacementScale);

bool HasRepresentableGrainCoordinates(const TextureGrainParams& params, const Rect& sourceBounds) {
  auto checkAxis = [](float low, float high, float center, float frequency) {
    auto lowGrain = (low - center) * frequency;
    auto highGrain = (high - center) * frequency;
    return std::isfinite(lowGrain) && std::isfinite(highGrain) &&
           std::isfinite(lowGrain * TextureGrainMaximumOctaveScale()) &&
           std::isfinite(highGrain * TextureGrainMaximumOctaveScale());
  };
  auto localLeft = sourceBounds.left / params.pixelsPerLocalUnit;
  auto localRight = sourceBounds.right / params.pixelsPerLocalUnit;
  auto localTop = sourceBounds.top / params.pixelsPerLocalUnit;
  auto localBottom = sourceBounds.bottom / params.pixelsPerLocalUnit;
  return checkAxis(localLeft, localRight, params.nodeCenter.x, params.frequencyX) &&
         checkAxis(localTop, localBottom, params.nodeCenter.y, params.frequencyY);
}

float ComputeTextureSourceRasterScale(const Rect& crop, const Rect& drawRect,
                                      float requestedScale) {
  auto cropLongEdge = std::max(crop.width(), crop.height());
  if (!(cropLongEdge > 0.0f) ||
      cropLongEdge * requestedScale <= static_cast<float>(TextureFilterMaxSourceRasterDimension)) {
    return requestedScale;
  }
  auto outputLongEdge = std::max(drawRect.width(), drawRect.height()) * requestedScale;
  auto targetLongEdge =
      std::isfinite(outputLongEdge) && outputLongEdge > 0.0f
          ? std::min(outputLongEdge, static_cast<float>(TextureFilterMaxSourceRasterDimension))
          : static_cast<float>(TextureFilterMaxSourceRasterDimension);
  targetLongEdge = std::max(targetLongEdge, 1.0f);
  return std::min(requestedScale, targetLongEdge / cropLongEdge);
}

std::shared_ptr<TextureProxy> MakeCroppedTextureProxy(const std::shared_ptr<Image>& source,
                                                      const FPArgs& args, const Rect& crop,
                                                      float rasterScale) {
  TPArgs tpArgs(args.context, args.renderFlags, false, rasterScale, BackingFit::Exact);
  return RasterizeFragmentProcessor(
      tpArgs, crop, source->isAlphaOnly(),
      [source](const FPArgs& sourceArgs, const Matrix& sourceMatrix, float scaleX, float scaleY) {
        // Preserve exact texels at 1:1; use linear filtering when either axis downsamples.
        auto copyFilterMode = FloatNearlyEqual(scaleX, 1.0f) && FloatNearlyEqual(scaleY, 1.0f)
                                  ? FilterMode::Nearest
                                  : FilterMode::Linear;
        auto copySampling = SamplingOptions(copyFilterMode, MipmapMode::None);
        // Clamp supports YUV texture views, while the Decal specialization cannot sample buffers
        // exposed as separate Y/U/V textures.
        return FragmentProcessor::Make(source, sourceArgs, TileMode::Clamp, TileMode::Clamp,
                                       copySampling, SrcRectConstraint::Fast, &sourceMatrix);
      });
}

}  // namespace

TextureGrainParams MakeTextureGrainParams(float sizeX, float sizeY, float radius,
                                          const Point& nodeCenter, uint32_t seed,
                                          float pixelsPerLocalUnit, bool preserveInputAlpha) {
  TextureGrainParams params = {};
  auto frequencyX = std::isfinite(sizeX) && sizeX > 0.0f ? 1.0f / sizeX : 0.0f;
  auto frequencyY = std::isfinite(sizeY) && sizeY > 0.0f ? 1.0f / sizeY : 0.0f;
  params.frequencyX = std::isfinite(frequencyX) ? frequencyX : 0.0f;
  params.frequencyY = std::isfinite(frequencyY) ? frequencyY : 0.0f;
  params.radius = radius;
  params.seed = seed;
  params.nodeCenter = nodeCenter;
  params.pixelsPerLocalUnit = pixelsPerLocalUnit;
  params.preserveInputAlpha = preserveInputAlpha;
  return params;
}

float TextureGrainMaximumDisplacement(const TextureGrainParams& params) {
  return std::abs(params.radius) * params.pixelsPerLocalUnit * TextureGrainDisplacementScale;
}

bool IsTextureGrainIdentity(const TextureGrainParams& params, const Rect& sourceBounds) {
  auto maximumDisplacement = TextureGrainMaximumDisplacement(params);
  // Both forward output and reverse sampling bounds must fit Image's integer dimensions.
  // Use doubles for bounds arithmetic so adding a finite displacement cannot overflow.
  auto outset = static_cast<double>(maximumDisplacement);
  auto integerLimit = static_cast<double>(MaxS32FitsInFloat);
  auto boundsRepresentable =
      sourceBounds.left - outset >= -integerLimit && sourceBounds.top - outset >= -integerLimit &&
      sourceBounds.right + outset <= integerLimit && sourceBounds.bottom + outset <= integerLimit &&
      sourceBounds.width() + 2.0 * outset <= integerLimit &&
      sourceBounds.height() + 2.0 * outset <= integerLimit;
  return params.radius == 0.0f || params.frequencyX <= 0.0f || params.frequencyY <= 0.0f ||
         !std::isfinite(maximumDisplacement) || !boundsRepresentable ||
         !HasRepresentableGrainCoordinates(params, sourceBounds);
}

bool ContainsTextureImageFilter(const std::shared_ptr<ImageFilter>& filter) {
  if (filter == nullptr) {
    return false;
  }
  auto type = Types::Get(filter.get());
  if (type == Types::ImageFilterType::Texture) {
    return true;
  }
  if (type != Types::ImageFilterType::Compose) {
    return false;
  }
  const auto composeFilter = static_cast<const ComposeImageFilter*>(filter.get());
  for (const auto& child : composeFilter->filters) {
    if (ContainsTextureImageFilter(child)) {
      return true;
    }
  }
  return false;
}

TextureImageFilter::TextureImageFilter(const TextureGrainParams& params) : params(params) {
  if (!std::isfinite(this->params.pixelsPerLocalUnit) || this->params.pixelsPerLocalUnit <= 0.0f) {
    this->params.pixelsPerLocalUnit = 1.0f;
  }
}

Rect TextureImageFilter::onFilterBounds(const Rect& rect, MapDirection direction) const {
  if (IsTextureGrainIdentity(params, rect) ||
      (params.preserveInputAlpha && direction == MapDirection::Forward)) {
    return rect;
  }
  // Reverse is the source-sampling direction. It must account for displaced reads outside the
  // requested output, even when Forward output bounds intentionally stay clipped.
  auto outset = TextureGrainMaximumDisplacement(params);
  return rect.makeOutset(outset, outset);
}

PlacementPtr<FragmentProcessor> TextureImageFilter::asFragmentProcessor(
    std::shared_ptr<Image> source, const FPArgs& args, const SamplingOptions& sampling,
    SrcRectConstraint constraint, const Matrix* uvMatrix) const {
  if (source == nullptr || args.context == nullptr) {
    return nullptr;
  }
  if (params.preserveInputAlpha && source->isAlphaOnly()) {
    return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
  }
  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source->width()), static_cast<float>(source->height()));
  auto mappedDrawRect = args.drawRect;
  if (uvMatrix != nullptr) {
    mappedDrawRect = uvMatrix->mapRect(mappedDrawRect);
  }

  // Reverse bounds answer the filter-sampling question: which source pixels are required to fill
  // the requested output? Forward bounds answer the output-bounds question and intentionally keep
  // the clipped input silhouette when preserveInputAlpha is enabled.
  auto crop = filterBounds(mappedDrawRect, MapDirection::Reverse);
  if (!crop.intersect(sourceBounds)) {
    return nullptr;
  }
  crop.roundOut();

  if (IsTextureGrainIdentity(params, crop)) {
    return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
  }
  if (crop.isEmpty()) {
    return nullptr;
  }

  auto grainParams = params;
  SamplingArgs samplingArgs(TileMode::Decal, TileMode::Decal, sampling, constraint);
  auto sourceArgs = args;
  auto requestedScale =
      std::isfinite(args.drawScale) && args.drawScale > 0.0f ? args.drawScale : 1.0f;
  auto sourceRasterScale = ComputeTextureSourceRasterScale(crop, mappedDrawRect, requestedScale);
  sourceArgs.drawScale = sourceRasterScale;
  // Materialize one shared crop when clip-enabled output needs two source samples, or when source
  // LOD must use the bounded raster basis. Reusing the proxy avoids duplicating source work.
  auto materializeSource = params.preserveInputAlpha || sourceRasterScale < requestedScale;
  if (!materializeSource) {
    // Lazy images only rasterize args.drawRect. Request the full reverse-expanded source crop so
    // displaced samples remain available across clipping and tile boundaries.
    if (uvMatrix != nullptr) {
      Matrix inverseUVMatrix = Matrix::I();
      if (uvMatrix->invert(&inverseUVMatrix)) {
        sourceArgs.drawRect = inverseUVMatrix.mapRect(crop);
      } else {
        materializeSource = true;
      }
    } else {
      sourceArgs.drawRect = crop;
    }
  }
  std::shared_ptr<TextureProxy> croppedSourceProxy = nullptr;
  auto makeCroppedSourceFragment = [&]() -> PlacementPtr<FragmentProcessor> {
    if (croppedSourceProxy == nullptr) {
      croppedSourceProxy = MakeCroppedTextureProxy(source, args, crop, sourceRasterScale);
      if (croppedSourceProxy == nullptr) {
        return nullptr;
      }
    }
    // TiledTextureEffect coordinates are proxy texels, so fold the crop raster scale into the UV.
    auto cropMatrix =
        Matrix::MakeScale(static_cast<float>(croppedSourceProxy->width()) / crop.width(),
                          static_cast<float>(croppedSourceProxy->height()) / crop.height());
    cropMatrix.preTranslate(-crop.left, -crop.top);
    if (uvMatrix != nullptr) {
      cropMatrix.preConcat(*uvMatrix);
    }
    return TiledTextureEffect::Make(args.context->drawingAllocator(), croppedSourceProxy,
                                    samplingArgs, &cropMatrix, source->isAlphaOnly());
  };
  auto makeSourceFragment = [&]() -> PlacementPtr<FragmentProcessor> {
    if (materializeSource) {
      return makeCroppedSourceFragment();
    }
    auto sourceFragment = FragmentProcessor::Make(source, sourceArgs, samplingArgs, uvMatrix);
    if (sourceFragment == nullptr) {
      return nullptr;
    }
    if (sourceFragment->numCoordTransforms() == 1) {
      return sourceFragment;
    }
    // A composed child may own several coordinate transforms. Materialize the required crop so
    // this processor has one coordinate basis for the displaced sample.
    return makeCroppedSourceFragment();
  };
  auto displacedSourceFragment = makeSourceFragment();
  if (displacedSourceFragment == nullptr) {
    return nullptr;
  }
  PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
  if (params.preserveInputAlpha) {
    unshiftedSourceFragment = makeSourceFragment();
    if (unshiftedSourceFragment == nullptr) {
      return nullptr;
    }
  }
  auto noiseShader = TextureGrainNoiseShader::Make(grainParams);
  if (noiseShader == nullptr) {
    return nullptr;
  }
  auto noiseFragment = FragmentProcessor::Make(noiseShader, args, uvMatrix);
  if (noiseFragment == nullptr) {
    return nullptr;
  }
  return TextureGrainFragmentProcessor::Make(
      args.context->drawingAllocator(), std::move(displacedSourceFragment),
      std::move(unshiftedSourceFragment), std::move(noiseFragment), grainParams,
      source->isAlphaOnly());
}

}  // namespace tgfx
