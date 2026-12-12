/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "tgfx/core/ImageFilter.h"
#include "gpu/RasterizationUtils.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/processors/TiledTextureEffect.h"

namespace tgfx {
Rect ImageFilter::filterBounds(const Rect& rect, MapDirection mapDirection) const {
  auto result = onFilterBounds(rect, mapDirection);
  result.roundOut();
  return result;
}

Rect ImageFilter::filterBoundsExact(const Rect& rect, MapDirection mapDirection) const {
  return onFilterBounds(rect, mapDirection);
}

Rect ImageFilter::onFilterBounds(const Rect& rect, MapDirection) const {
  return rect;
}

std::shared_ptr<TextureProxy> ImageFilter::lockTextureProxy(std::shared_ptr<Image> source,
                                                            const Rect& renderBounds,
                                                            const TPArgs& args) const {
  if (source == nullptr) {
    return nullptr;
  }
  auto alphaOnly = source->isAlphaOnly();
  return RasterizeFragmentProcessor(
      args, renderBounds, alphaOnly,
      [this, source = std::move(source)](const FPArgs& fpArgs, const Matrix& sourceMatrix, float,
                                         float) {
        return asFragmentProcessor(source, fpArgs, {}, SrcRectConstraint::Fast, &sourceMatrix);
      });
}

bool ImageFilter::applyCropRect(const Rect& srcRect, Rect* dstRect, const Rect* clipBounds) const {
  *dstRect = onFilterBounds(srcRect, MapDirection::Forward);
  if (clipBounds) {
    if (!dstRect->intersect(*clipBounds)) {
      return false;
    }
  }
  dstRect->roundOut();
  return true;
}

PlacementPtr<FragmentProcessor> ImageFilter::makeFPFromTextureProxy(
    std::shared_ptr<Image> source, const FPArgs& args, const SamplingOptions& sampling,
    const SrcRectConstraint constraint, const Matrix* uvMatrix) const {
  auto inputBounds = Rect::MakeWH(source->width(), source->height());
  auto clipBounds = args.drawRect;
  if (uvMatrix) {
    clipBounds = uvMatrix->mapRect(clipBounds);
  }
  Rect dstBounds = {};
  if (!applyCropRect(inputBounds, &dstBounds, &clipBounds)) {
    return nullptr;
  }
  auto isAlphaOnly = source->isAlphaOnly();
  auto mipmapped = source->hasMipmaps() && sampling.mipmapMode != MipmapMode::None;
  TPArgs tpArgs(args.context, args.renderFlags, mipmapped, args.drawScale);
  auto textureProxy = lockTextureProxy(std::move(source), dstBounds, tpArgs);
  if (textureProxy == nullptr) {
    return nullptr;
  }
  auto fpMatrix = Matrix::MakeTrans(-dstBounds.x(), -dstBounds.y());
  fpMatrix.postScale(static_cast<float>(textureProxy->width()) / dstBounds.width(),
                     static_cast<float>(textureProxy->height()) / dstBounds.height());
  if (uvMatrix != nullptr) {
    fpMatrix.preConcat(*uvMatrix);
  }
  SamplingArgs samplingArgs = {TileMode::Decal, TileMode::Decal, sampling, constraint};
  auto allocator = args.context->drawingAllocator();
  if (dstBounds.contains(clipBounds)) {
    return TextureEffect::Make(allocator, std::move(textureProxy), samplingArgs, &fpMatrix,
                               isAlphaOnly);
  }
  return TiledTextureEffect::Make(allocator, std::move(textureProxy), samplingArgs, &fpMatrix,
                                  isAlphaOnly);
}
}  // namespace tgfx
