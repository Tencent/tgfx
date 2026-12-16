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
#include <cmath>
#include "core/FilterWindow.h"
#include "core/filters/ComposeImageFilter.h"
#include "core/images/ScaledImage.h"
#include "core/images/SubsetImage.h"
#include "core/utils/AddressOf.h"
#include "gpu/DrawingManager.h"
#include "gpu/FilterEvaluationContext.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"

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
  auto makeSampledProxy = [&](std::shared_ptr<TextureProxy> textureProxy, const Rect& bounds) {
    auto matrix = Matrix::MakeTrans(-bounds.x(), -bounds.y());
    matrix.postScale(static_cast<float>(textureProxy->width()) / bounds.width(),
                     static_cast<float>(textureProxy->height()) / bounds.height());
    if (fpMatrix) {
      matrix.preConcat(*fpMatrix);
    }
    auto allocator = args.context->drawingAllocator();
    return TiledTextureEffect::Make(allocator, std::move(textureProxy), samplingArgs, &matrix,
                                    source->isAlphaOnly());
  };
  return MaterializeFilterWindow(
      source.get(), filter.get(), args, sampling, dstBounds, dstBounds,
      [this](const Rect& bounds, const TPArgs& tpArgs) {
        return filter->lockTextureProxy(source, bounds, tpArgs);
      },
      [&](std::shared_ptr<TextureProxy> textureProxy, const Rect& bounds, const Rect&) {
        return makeSampledProxy(std::move(textureProxy), bounds);
      },
      [&](Rect* fallbackBounds, Rect* fallbackClip) {
        if (!filter->applyCropRect(inputBounds, fallbackBounds, &visibleBounds) ||
            *fallbackBounds == dstBounds) {
          return false;
        }
        *fallbackClip = visibleBounds;
        return true;
      });
}

std::shared_ptr<TextureProxy> FilterImage::lockTextureProxyForLocalBounds(
    const Rect& localBounds, const TPArgs& args) const {
  auto sourceBounds = localBounds;
  sourceBounds.offset(bounds.x(), bounds.y());
  return filter->lockTextureProxy(source, sourceBounds, args);
}

std::shared_ptr<TextureProxy> FilterImage::lockTextureProxyForGrid(const Rect& localBounds,
                                                                   int width, int height,
                                                                   float scaleX, float scaleY,
                                                                   const TPArgs& args) const {
  if (args.context == nullptr || source == nullptr || filter == nullptr || localBounds.isEmpty() ||
      width <= 0 || height <= 0 || !std::isfinite(scaleX) || !std::isfinite(scaleY) ||
      scaleX <= 0.0f || scaleY <= 0.0f) {
    return nullptr;
  }
  auto renderTarget =
      RenderTargetProxy::Make(args.context, width, height, isAlphaOnly(), 1, args.mipmapped,
                              ImageOrigin::TopLeft, args.backingFit);
  if (renderTarget == nullptr) {
    return nullptr;
  }
  auto sourceBounds = localBounds;
  sourceBounds.offset(bounds.x(), bounds.y());
  FPArgs fpArgs(args.context, args.renderFlags,
                Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)),
                std::max(scaleX, scaleY));
  fpArgs.filterContext = args.filterContext;
  Matrix matrix = Matrix::MakeTrans(sourceBounds.left, sourceBounds.top);
  matrix.preScale(1.0f / scaleX, 1.0f / scaleY);
  auto processor =
      filter->asFragmentProcessor(source, fpArgs, {}, SrcRectConstraint::Fast, &matrix);
  if (processor == nullptr || (args.filterContext != nullptr && args.filterContext->hasError())) {
    return nullptr;
  }
  auto drawingManager = args.context->drawingManager();
  if (!drawingManager->fillRTWithFP(renderTarget, std::move(processor), args.renderFlags)) {
    return nullptr;
  }
  return renderTarget->asTextureProxy();
}
}  // namespace tgfx
