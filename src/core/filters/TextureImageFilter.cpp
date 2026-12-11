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
#include "core/images/RasterizedImage.h"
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
// Limit materialized source crops to 4096 texels on their long edge while preserving the full
// physical sampling range.
constexpr int TextureFilterMaxSourceRasterDimension = 4096;
static_assert(QuantizedGradientMagnitudeBound * FractionDiagonalMagnitudeBound *
                  TextureGrainWeightSum() <
              TextureGrainDisplacementScale);

bool HasRepresentableGrainCoordinates(const TextureGrainParams& params, const Rect& sourceBounds) {
  auto checkAxis = [&](float low, float high, float center, float frequency) {
    auto localFrequency = frequency / params.sourcePixelsPerLayerUnit;
    auto lowGrain = (low - center) * localFrequency;
    auto highGrain = (high - center) * localFrequency;
    return std::isfinite(lowGrain) && std::isfinite(highGrain) &&
           std::isfinite(lowGrain * TextureGrainMaximumOctaveScale()) &&
           std::isfinite(highGrain * TextureGrainMaximumOctaveScale());
  };
  return checkAxis(sourceBounds.left, sourceBounds.right, params.centerInSourcePixels.x,
                   params.frequencyX) &&
         checkAxis(sourceBounds.top, sourceBounds.bottom, params.centerInSourcePixels.y,
                   params.frequencyY);
}

float ComputeTextureSourceRasterScale(const Rect& sourceBounds, float requestedScale,
                                      const TextureSourceRasterPolicy& policy,
                                      const TextureGrainParams& params) {
  if (policy.scale > 0.0f && std::isfinite(policy.scale)) {
    return std::min(requestedScale, policy.scale);
  }
  auto sourceLongEdge = std::max(static_cast<double>(sourceBounds.width()),
                                 static_cast<double>(sourceBounds.height()));
  auto sourceRange = sourceLongEdge * static_cast<double>(requestedScale) +
                     2.0 * static_cast<double>(TextureGrainMaximumDisplacement(params));
  if (!(sourceRange > 0.0) || !std::isfinite(sourceRange)) {
    return requestedScale;
  }
  auto fallbackPolicy = MakeTextureSourceRasterPolicy(sourceRange);
  return fallbackPolicy.scale > 0.0f ? std::min(requestedScale, fallbackPolicy.scale)
                                     : requestedScale;
}

void AlignCropToRasterGrid(Rect* crop, float rasterScale) {
  if (!(rasterScale > 0.0f) || rasterScale >= 1.0f || !std::isfinite(rasterScale)) {
    return;
  }
  auto step = 1.0f / rasterScale;
  crop->left = std::floor(crop->left / step) * step;
  crop->top = std::floor(crop->top / step) * step;
  crop->right = std::ceil(crop->right / step) * step;
  crop->bottom = std::ceil(crop->bottom / step) * step;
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

bool CoversSamplingRect(const FragmentProcessor* processor, const Rect& sourceRect,
                        const Matrix* sourceToDraw) {
  if (!processor->isTextureSampler() || processor->numCoordTransforms() != 1) {
    return false;
  }
  auto drawRect = sourceRect;
  if (sourceToDraw != nullptr) {
    drawRect = sourceToDraw->mapRect(drawRect);
  }
  auto uvRect = processor->coordTransform(0)->getTotalMatrix().mapRect(drawRect);
  constexpr float Epsilon = 1.0f / 1024.0f;
  return uvRect.left >= -Epsilon && uvRect.top >= -Epsilon && uvRect.right <= 1.0f + Epsilon &&
         uvRect.bottom <= 1.0f + Epsilon;
}

}  // namespace

TextureSourceRasterPolicy MakeTextureSourceRasterPolicy(double sourceRange) {
  if (!(sourceRange > 0.0) || !std::isfinite(sourceRange)) {
    return {};
  }
  constexpr double MaximumSourceRasterDimension =
      static_cast<double>(TextureFilterMaxSourceRasterDimension);
  auto rawScale = sourceRange <= MaximumSourceRasterDimension
                      ? 1.0
                      : MaximumSourceRasterDimension / sourceRange;
  // Use a reciprocal power-of-two so all tiles share one integer source-pixel grid.
  uint64_t step = 1;
  auto inverseScale = 1.0 / rawScale;
  while (static_cast<double>(step) < inverseScale && step < (1ULL << 31)) {
    step <<= 1;
  }
  TextureSourceRasterPolicy result = {};
  result.scale = 1.0f / static_cast<float>(step);
  return result;
}

TextureGrainParams MakeTextureGrainParams(float sizeX, float sizeY, float radius,
                                          const Point& centerInSourcePixels, uint32_t seed,
                                          float sourcePixelsPerLayerUnit, bool preserveInputAlpha) {
  TextureGrainParams params = {};
  auto frequencyX = std::isfinite(sizeX) && sizeX > 0.0f ? 1.0f / sizeX : 0.0f;
  auto frequencyY = std::isfinite(sizeY) && sizeY > 0.0f ? 1.0f / sizeY : 0.0f;
  params.frequencyX = std::isfinite(frequencyX) ? frequencyX : 0.0f;
  params.frequencyY = std::isfinite(frequencyY) ? frequencyY : 0.0f;
  params.radius = radius;
  params.seed = seed;
  params.centerInSourcePixels = centerInSourcePixels;
  params.sourcePixelsPerLayerUnit = sourcePixelsPerLayerUnit;
  params.preserveInputAlpha = preserveInputAlpha;
  return params;
}

float TextureGrainMaximumDisplacement(const TextureGrainParams& params) {
  return std::abs(params.radius) * params.sourcePixelsPerLayerUnit * TextureGrainDisplacementScale;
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

TextureImageFilter::TextureImageFilter(const TextureGrainParams& params,
                                       const TextureSourceRasterPolicy& sourceRasterPolicy)
    : params(params), sourceRasterPolicy(sourceRasterPolicy) {
  if (!std::isfinite(this->params.sourcePixelsPerLayerUnit) ||
      this->params.sourcePixelsPerLayerUnit <= 0.0f) {
    this->params.sourcePixelsPerLayerUnit = 1.0f;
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
  if (IsTextureGrainIdentity(params, mappedDrawRect)) {
    return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
  }

  // Reverse bounds answer the full-quality source-sampling question. Keep them separate from the
  // available portion so a tile-local fallback can preserve the source coordinate transform.
  auto requiredCrop = filterBounds(mappedDrawRect, MapDirection::Reverse);
  requiredCrop.roundOut();
  auto crop = requiredCrop;
  if (!crop.intersect(sourceBounds)) {
    return nullptr;
  }
  auto requestedScale =
      std::isfinite(args.drawScale) && args.drawScale > 0.0f ? args.drawScale : 1.0f;
  auto sourceRasterScale =
      ComputeTextureSourceRasterScale(sourceBounds, requestedScale, sourceRasterPolicy, params);
  AlignCropToRasterGrid(&crop, sourceRasterScale);
  if (!crop.intersect(sourceBounds)) {
    return nullptr;
  }
  crop.roundOut();

  if (crop.isEmpty()) {
    return nullptr;
  }

  // Keep the full reverse-expanded physical range and reduce only raster density. Sampling a
  // visible-region-only source makes the effect disappear again at high zoom.
  SamplingArgs samplingArgs(TileMode::Decal, TileMode::Decal, sampling, constraint);
  auto sourceArgs = args;
  auto allocator = args.context->drawingAllocator();
  Matrix sourceToDraw = Matrix::I();
  auto hasSourceToDraw = uvMatrix == nullptr || uvMatrix->invert(&sourceToDraw);
  const Matrix* sourceToDrawPtr = uvMatrix == nullptr ? nullptr : &sourceToDraw;
  auto makeProxyFragment = [&](const std::shared_ptr<TextureProxy>& proxy,
                               const Rect& targetCrop) -> PlacementPtr<FragmentProcessor> {
    if (proxy == nullptr) {
      return nullptr;
    }
    // TiledTextureEffect coordinates are proxy texels, so fold the crop raster scale into the UV.
    auto cropMatrix = Matrix::MakeScale(static_cast<float>(proxy->width()) / targetCrop.width(),
                                        static_cast<float>(proxy->height()) / targetCrop.height());
    cropMatrix.preTranslate(-targetCrop.left, -targetCrop.top);
    if (uvMatrix != nullptr) {
      cropMatrix.preConcat(*uvMatrix);
    }
    return TiledTextureEffect::Make(allocator, proxy, samplingArgs, &cropMatrix,
                                    source->isAlphaOnly());
  };
  auto makeNoiseFragment = [&]() -> PlacementPtr<FragmentProcessor> {
    auto noiseShader = TextureGrainNoiseShader::Make(params);
    return noiseShader == nullptr ? nullptr : FragmentProcessor::Make(noiseShader, args, uvMatrix);
  };

  PlacementPtr<FragmentProcessor> materializedExpandedSource = nullptr;
  if (hasSourceToDraw && source->isTextureBacked()) {
    auto expandedArgs = args;
    expandedArgs.drawScale = requestedScale;
    expandedArgs.drawRect = uvMatrix == nullptr ? requiredCrop : sourceToDraw.mapRect(requiredCrop);
    materializedExpandedSource =
        FragmentProcessor::Make(source, expandedArgs, samplingArgs, uvMatrix);
    if (materializedExpandedSource != nullptr &&
        !CoversSamplingRect(materializedExpandedSource.get(), requiredCrop, sourceToDrawPtr)) {
      materializedExpandedSource = nullptr;
    }
  } else if (hasSourceToDraw && Types::Get(source.get()) == Types::ImageType::Rasterized) {
    auto rasterizedSource = static_cast<const RasterizedImage*>(source.get());
    auto cachedProxy = rasterizedSource->findCachedTextureProxy(args.context, requestedScale);
    if (cachedProxy != nullptr) {
      materializedExpandedSource = makeProxyFragment(cachedProxy, sourceBounds);
      if (materializedExpandedSource != nullptr &&
          !CoversSamplingRect(materializedExpandedSource.get(), requiredCrop, nullptr)) {
        materializedExpandedSource = nullptr;
      }
    }
  }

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
    return makeProxyFragment(croppedSourceProxy, crop);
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
  std::shared_ptr<TextureProxy> originalBasisProxy = nullptr;
  auto makeOriginalBasisSourceFragment = [&]() -> PlacementPtr<FragmentProcessor> {
    auto sourceFragment = FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
    if (sourceFragment != nullptr && sourceFragment->numCoordTransforms() == 1) {
      return sourceFragment;
    }
    auto alphaCrop = mappedDrawRect;
    if (!alphaCrop.intersect(sourceBounds)) {
      return nullptr;
    }
    alphaCrop.roundOut();
    if (originalBasisProxy == nullptr) {
      originalBasisProxy = MakeCroppedTextureProxy(source, args, alphaCrop, requestedScale);
    }
    return makeProxyFragment(originalBasisProxy, alphaCrop);
  };
  auto displacedSourceFragment = std::move(materializedExpandedSource);
  if (displacedSourceFragment == nullptr) {
    displacedSourceFragment = makeSourceFragment();
  }
  if (displacedSourceFragment == nullptr) {
    return nullptr;
  }
  PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
  PlacementPtr<FragmentProcessor> attenuatedSourceFragment = nullptr;
  if (params.preserveInputAlpha) {
    if (sourceRasterScale < requestedScale) {
      unshiftedSourceFragment = makeOriginalBasisSourceFragment();
    } else {
      unshiftedSourceFragment =
          displacedSourceFragment->makeTextureSampler(allocator, samplingArgs);
    }
    if (unshiftedSourceFragment == nullptr) {
      unshiftedSourceFragment = sourceRasterScale < requestedScale
                                    ? makeOriginalBasisSourceFragment()
                                    : makeSourceFragment();
    }
    attenuatedSourceFragment = displacedSourceFragment->makeTextureSampler(allocator, samplingArgs);
    if (attenuatedSourceFragment == nullptr) {
      attenuatedSourceFragment = makeSourceFragment();
    }
    if (unshiftedSourceFragment == nullptr || attenuatedSourceFragment == nullptr) {
      return nullptr;
    }
  }
  auto noiseFragment = makeNoiseFragment();
  if (noiseFragment == nullptr) {
    return nullptr;
  }
  return TextureGrainFragmentProcessor::Make(
      allocator, std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
      std::move(attenuatedSourceFragment), std::move(noiseFragment), params, source->isAlphaOnly());
}

}  // namespace tgfx
