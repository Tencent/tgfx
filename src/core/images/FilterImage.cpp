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

#include "FilterImage.h"
#include "core/filters/ComposeImageFilter.h"
#include "core/images/ScaledImage.h"
#include "core/images/SubsetImage.h"
#include "core/utils/AddressOf.h"
#include "gpu/FilterEvaluationContext.h"
#include "gpu/processors/TiledTextureEffect.h"

namespace tgfx {
std::shared_ptr<Image> FilterImage::MakeFrom(std::shared_ptr<Image> source,
                                             std::shared_ptr<ImageFilter> filter, Point* offset,
                                             const Rect* clipRect) {
  if (source == nullptr) {
    return nullptr;
  }
  if (filter == nullptr) {
    return source;
  }
  auto bounds = Rect::MakeWH(source->width(), source->height());
  bounds = filter->filterBounds(bounds);
  if (bounds.isEmpty()) {
    return nullptr;
  }
  if (clipRect != nullptr) {
    if (!bounds.intersect(*clipRect)) {
      return nullptr;
    }
    bounds.roundOut();
  }
  if (offset != nullptr) {
    offset->x = bounds.left;
    offset->y = bounds.top;
  }
  return Wrap(std::move(source), bounds, std::move(filter));
}

std::shared_ptr<Image> FilterImage::Wrap(std::shared_ptr<Image> source, const Rect& bounds,
                                         std::shared_ptr<ImageFilter> filter) {
  auto image =
      std::shared_ptr<FilterImage>(new FilterImage(std::move(source), bounds, std::move(filter)));
  image->weakThis = image;
  return image;
}

FilterImage::FilterImage(std::shared_ptr<Image> source, const Rect& bounds,
                         std::shared_ptr<ImageFilter> filter)
    : SubsetImage(std::move(source), bounds), filter(std::move(filter)) {
}

std::shared_ptr<Image> FilterImage::onCloneWith(std::shared_ptr<Image> newSource) const {
  return FilterImage::Wrap(std::move(newSource), bounds, filter);
}

std::shared_ptr<Image> FilterImage::onMakeSubset(const Rect& subset) const {
  auto newBounds = subset;
  newBounds.offset(bounds.x(), bounds.y());
  return FilterImage::Wrap(source, newBounds, filter);
}

std::shared_ptr<Image> FilterImage::onMakeWithFilter(std::shared_ptr<ImageFilter> imageFilter,
                                                     Point* offset, const Rect* clipRect) const {
  if (imageFilter == nullptr) {
    return nullptr;
  }
  auto inputBounds = Rect::MakeWH(source->width(), source->height());
  if (filter->filterBounds(inputBounds) != bounds) {
    return FilterImage::MakeFrom(weakThis.lock(), std::move(imageFilter), offset, clipRect);
  }
  auto filterBounds = imageFilter->filterBounds(Rect::MakeWH(width(), height()));
  if (filterBounds.isEmpty()) {
    return nullptr;
  }
  bool hasClip = false;
  if (clipRect != nullptr) {
    auto oldBounds = filterBounds;
    if (!filterBounds.intersect(*clipRect)) {
      return nullptr;
    }
    filterBounds.roundOut();
    hasClip = (filterBounds != oldBounds);
  }
  if (offset != nullptr) {
    offset->x = filterBounds.left;
    offset->y = filterBounds.top;
  }
  if (hasClip) {
    return FilterImage::Wrap(weakThis.lock(), filterBounds, std::move(imageFilter));
  }
  filterBounds.offset(bounds.x(), bounds.y());
  auto composeFilter = ImageFilter::Compose(filter, std::move(imageFilter));
  return FilterImage::Wrap(source, filterBounds, std::move(composeFilter));
}

std::shared_ptr<Image> FilterImage::onMakeScaled(int newWidth, int newHeight,
                                                 const SamplingOptions& sampling) const {
  return Image::onMakeScaled(newWidth, newHeight, sampling);
}

ISize FilterImage::getRasterizedSize(float) const {
  // The filter renders into a target sized by the rounded-out bounds (see
  // ImageFilter::lockTextureProxy), which may be a pixel larger than the truncated logical size, so
  // report that size directly instead of the logical one.
  auto rect = bounds;
  rect.roundOut();
  return ISize::Make(static_cast<int>(rect.width()), static_cast<int>(rect.height()));
}

std::shared_ptr<TextureProxy> FilterImage::lockTextureProxy(const TPArgs& args) const {
  return filter->lockTextureProxy(source, bounds, args);
}

PlacementPtr<FragmentProcessor> FilterImage::asFragmentProcessor(const FPArgs& args,
                                                                 const SamplingArgs& samplingArgs,
                                                                 const Matrix* uvMatrix) const {
  auto context = args.filterContext;
  if (context != nullptr && context->hasError()) {
    return nullptr;
  }
  auto fpMatrix = concatUVMatrix(uvMatrix);
  auto inputBounds = Rect::MakeWH(source->width(), source->height());
  auto drawBounds = args.drawRect;
  auto materializationBounds = GetMaterializationRect(args);
  if (fpMatrix) {
    drawBounds = fpMatrix->mapRect(drawBounds);
    materializationBounds = fpMatrix->mapRect(materializationBounds);
  }
  auto visibleBounds = bounds;
  if (!visibleBounds.intersect(drawBounds)) {
    return nullptr;
  }
  auto clipBounds = bounds;
  if (!clipBounds.intersect(materializationBounds)) {
    return nullptr;
  }
  Rect dstBounds = {};
  if (!filter->applyCropRect(inputBounds, &dstBounds, &clipBounds)) {
    return nullptr;
  }
  auto sampling = samplingArgs.sampling;
  if (dstBounds.contains(materializationBounds)) {
    auto processor = filter->asFragmentProcessor(source, args, sampling, samplingArgs.constraint,
                                                 AddressOf(fpMatrix));
    return context != nullptr && context->hasError() ? PlacementPtr<FragmentProcessor>(nullptr)
                                                     : std::move(processor);
  }
  auto mipmapped = source->hasMipmaps() && sampling.mipmapMode != MipmapMode::None;
  TPArgs tpArgs(args.context, args.renderFlags, mipmapped, args.drawScale);
  tpArgs.filterContext = context;
  auto makeSampledProxy = [&](const std::shared_ptr<TextureProxy>& textureProxy,
                              const Rect& bounds) {
    auto matrix = Matrix::MakeTrans(-bounds.x(), -bounds.y());
    matrix.postScale(static_cast<float>(textureProxy->width()) / bounds.width(),
                     static_cast<float>(textureProxy->height()) / bounds.height());
    if (fpMatrix) {
      matrix.preConcat(*fpMatrix);
    }
    auto allocator = args.context->drawingAllocator();
    return TiledTextureEffect::Make(allocator, textureProxy, samplingArgs, &matrix,
                                    source->isAlphaOnly());
  };
  FilterWindowKey key = {};
  std::shared_ptr<TextureProxy> textureProxy = nullptr;
  if (context != nullptr) {
    key = MakeImageFilterWindowKey(filter.get(), source.get(), dstBounds, tpArgs);
    textureProxy = context->findTexture(key);
  }
  if (textureProxy == nullptr) {
    textureProxy = filter->lockTextureProxy(source, dstBounds, tpArgs);
    if (textureProxy != nullptr && context != nullptr) {
      if (context->hasError()) {
        textureProxy = nullptr;
      } else {
        context->addTexture(key, textureProxy);
      }
    }
  }
  if (textureProxy != nullptr) {
    return makeSampledProxy(textureProxy, dstBounds);
  }
  if (args.materializationRect.isEmpty()) {
    return nullptr;
  }
  if (context != nullptr) {
    context->markFallback();
  }
  Rect tileDstBounds = {};
  if (!filter->applyCropRect(inputBounds, &tileDstBounds, &visibleBounds) ||
      tileDstBounds == dstBounds) {
    return nullptr;
  }
  FilterEvaluationContext localContext = {};
  TPArgs tileArgs = tpArgs;
  tileArgs.filterContext = &localContext;
  auto tileProxy = filter->lockTextureProxy(source, tileDstBounds, tileArgs);
  if (tileProxy == nullptr || localContext.hasError()) {
    return nullptr;
  }
  return makeSampledProxy(tileProxy, tileDstBounds);
}

std::shared_ptr<TextureProxy> FilterImage::lockTextureProxyForLocalBounds(
    const Rect& localBounds, const TPArgs& args) const {
  auto sourceBounds = localBounds;
  sourceBounds.offset(bounds.x(), bounds.y());
  return filter->lockTextureProxy(source, sourceBounds, args);
}
}  // namespace tgfx
