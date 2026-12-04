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
#include <cmath>
#include "core/filters/ComposeImageFilter.h"
#include "core/utils/MathExtra.h"
#include "core/utils/TextureGrainNoise.h"
#include "core/utils/Types.h"
#include "gpu/DrawingManager.h"
#include "gpu/processors/TextureGrainFragmentProcessor.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/proxies/TextureProxy.h"
#include "gpu/resources/Resource.h"
#include "gpu/resources/TextureView.h"

namespace tgfx {

namespace {

constexpr float QuantizedGradientMagnitudeBound = 1.008f;
constexpr float FractionDiagonalMagnitudeBound = 1.41421356f;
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

std::shared_ptr<TextureProxy> MakeCroppedTextureProxy(const std::shared_ptr<Image>& source,
                                                      const FPArgs& args, const Rect& crop) {
  // A 1:1 crop copies exact source texels, so nearest sampling avoids intermediate quantization.
  auto copySampling = SamplingOptions(FilterMode::Nearest, MipmapMode::None);
  auto renderTarget = RenderTargetProxy::Make(
      args.context, static_cast<int>(crop.width()), static_cast<int>(crop.height()),
      source->isAlphaOnly(), 1, false, ImageOrigin::TopLeft, BackingFit::Exact);
  if (renderTarget == nullptr) {
    return nullptr;
  }
  FPArgs sourceArgs(args.context, args.renderFlags,
                    Rect::MakeWH(renderTarget->width(), renderTarget->height()));
  auto sourceMatrix = Matrix::MakeTrans(crop.left, crop.top);
  // The copy target covers exactly this crop. Clamp supports YUV texture views, while the Decal
  // specialization cannot sample buffers exposed as separate Y/U/V textures.
  auto sourceFP = FragmentProcessor::Make(source, sourceArgs, TileMode::Clamp, TileMode::Clamp,
                                          copySampling, SrcRectConstraint::Fast, &sourceMatrix);
  if (!args.context->drawingManager()->fillRTWithFP(renderTarget, std::move(sourceFP),
                                                    args.renderFlags)) {
    return nullptr;
  }
  return renderTarget->asTextureProxy();
}

std::shared_ptr<TextureView> GetTextureGrainGradientView(Context* context) {
  static const UniqueKey GradientViewKey = UniqueKey::Make();
  auto gradientView = Resource::Find<TextureView>(context, GradientViewKey);
  if (gradientView != nullptr) {
    return gradientView;
  }
  const auto& table = TextureGrainGradientTable();
  gradientView =
      TextureView::MakeRGBA(context, TextureGrainTableSize, TextureGrainTableSize, table.data(),
                            static_cast<size_t>(TextureGrainTableSize) * 4);
  if (gradientView != nullptr) {
    gradientView->assignUniqueKey(GradientViewKey);
  }
  return gradientView;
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
  auto outset = static_cast<double>(maximumDisplacement) + 3.0;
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
  // requested output, even when Forward output bounds intentionally stay clipped. The extra
  // pixel beyond the displacement bound prevents linear-filtering edge artifacts when a displaced
  // sample lands on the crop boundary.
  auto outset = TextureGrainMaximumDisplacement(params) + 3.0f;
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
  std::shared_ptr<TextureProxy> croppedSourceProxy = nullptr;
  auto makeCroppedSourceFragment = [&]() -> PlacementPtr<FragmentProcessor> {
    if (croppedSourceProxy == nullptr) {
      croppedSourceProxy = MakeCroppedTextureProxy(source, args, crop);
      if (croppedSourceProxy == nullptr) {
        return nullptr;
      }
    }
    auto cropMatrix = Matrix::MakeTrans(-crop.left, -crop.top);
    if (uvMatrix != nullptr) {
      cropMatrix.preConcat(*uvMatrix);
    }
    return TiledTextureEffect::Make(args.context->drawingAllocator(), croppedSourceProxy,
                                    samplingArgs, &cropMatrix);
  };
  auto makeSourceFragment = [&]() -> PlacementPtr<FragmentProcessor> {
    auto sourceFragment = FragmentProcessor::Make(source, args, samplingArgs, uvMatrix);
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
  PlacementPtr<FragmentProcessor> sourceFragment = nullptr;
  PlacementPtr<FragmentProcessor> originalSourceFragment = nullptr;
  if (params.preserveInputAlpha) {
    // This path samples the source twice with different coordinates. Share one materialized crop so
    // non-caching sources such as PictureImage are rendered once.
    sourceFragment = makeCroppedSourceFragment();
    if (sourceFragment == nullptr) {
      return nullptr;
    }
    originalSourceFragment = makeCroppedSourceFragment();
    if (originalSourceFragment == nullptr) {
      return nullptr;
    }
  } else {
    sourceFragment = makeSourceFragment();
    if (sourceFragment == nullptr) {
      return nullptr;
    }
  }
  auto gradientView = GetTextureGrainGradientView(args.context);
  if (gradientView == nullptr) {
    return nullptr;
  }
  return TextureGrainFragmentProcessor::Make(
      args.context->drawingAllocator(), std::move(sourceFragment),
      std::move(originalSourceFragment), std::move(gradientView), grainParams,
      source->isAlphaOnly(), uvMatrix != nullptr ? *uvMatrix : Matrix::I());
}

}  // namespace tgfx
