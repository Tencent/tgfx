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

#include "core/MeasureContext.h"
#include "core/utils/AtomicCache.h"
#include "core/utils/Log.h"
#include "core/utils/PictureUtils.h"
#include "tgfx/core/ColorSpace.h"
#include "tgfx/core/Picture.h"
#include "tgfx/layers/layerstyles/LayerStyleInput.h"

namespace tgfx {
namespace {

std::shared_ptr<Image> CreatePictureImage(std::shared_ptr<Picture> picture,
                                          std::shared_ptr<ColorSpace> colorSpace,
                                          Point* imageOffset) {
  if (picture == nullptr) {
    return nullptr;
  }
  auto rasterBounds = picture->getBounds();
  rasterBounds.roundOut();
  if (rasterBounds.isEmpty()) {
    return nullptr;
  }
  return PictureUtils::ToImageWithOffset(std::move(picture), imageOffset, &rasterBounds,
                                         std::move(colorSpace));
}

}  // namespace

StyleInputSource::~StyleInputSource() {
  AtomicCacheReset(_tightBounds);
}

std::shared_ptr<StyleInputSource> StyleInputSource::MakeFromPicture(
    std::shared_ptr<Picture> picture, std::shared_ptr<ColorSpace> colorSpace) {
  Point imageOffset = {};
  auto image = CreatePictureImage(picture, std::move(colorSpace), &imageOffset);
  if (image == nullptr) {
    return nullptr;
  }
  return std::shared_ptr<StyleInputSource>(
      new StyleInputSource(Type::Base, std::move(picture), std::move(image), imageOffset));
}

Rect StyleInputSource::getBounds(bool requestTightBounds) const {
  if (requestTightBounds && _picture != nullptr) {
    if (auto cachedBounds = AtomicCacheGet(_tightBounds)) {
      return *cachedBounds;
    }
    auto tightBounds = computeTightBounds();
    AtomicCacheSet(_tightBounds, &tightBounds);
    return tightBounds;
  }
  return _image != nullptr ? Rect::MakeWH(static_cast<float>(_image->width()),
                                          static_cast<float>(_image->height()))
                           : Rect::MakeEmpty();
}

Rect StyleInputSource::computeTightBounds() const {
  DEBUG_ASSERT(_picture != nullptr);
  auto bounds = MeasureContext::GetTightBounds(_picture);
  bounds.offset(-_imageOffset.x, -_imageOffset.y);
  return bounds;
}

std::shared_ptr<StyleInputSource> StyleInputSource::makeRasterized() const {
  if (_image == nullptr) {
    return nullptr;
  }
  auto rasterizedImage = _image->makeRasterized();
  if (rasterizedImage == nullptr) {
    return nullptr;
  }
  if (_picture != nullptr) {
    return std::shared_ptr<StyleInputSource>(
        new StyleInputSource(_type, _picture, std::move(rasterizedImage), _imageOffset));
  }
  return std::make_shared<StyleInputSource>(std::move(rasterizedImage), _imageOffset);
}

std::shared_ptr<ContourInputSource> ContourInputSource::MakeFromPicture(
    std::shared_ptr<Picture> picture, std::shared_ptr<ColorSpace> colorSpace,
    std::optional<StyledShape> contentShape) {
  Point imageOffset = {};
  auto image = CreatePictureImage(picture, std::move(colorSpace), &imageOffset);
  if (image == nullptr) {
    return nullptr;
  }
  return std::shared_ptr<ContourInputSource>(new ContourInputSource(
      std::move(picture), std::move(image), imageOffset, std::move(contentShape)));
}

std::shared_ptr<StyleInputSource> ContourInputSource::makeRasterized() const {
  if (image() == nullptr) {
    return nullptr;
  }
  auto rasterizedImage = image()->makeRasterized();
  if (rasterizedImage == nullptr) {
    return nullptr;
  }
  return std::shared_ptr<StyleInputSource>(
      new ContourInputSource(picture(), std::move(rasterizedImage), imageOffset(), contentShape()));
}

}  // namespace tgfx
