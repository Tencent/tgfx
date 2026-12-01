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
#include "core/utils/PictureUtils.h"
#include "tgfx/core/ColorSpace.h"
#include "tgfx/core/Picture.h"
#include "tgfx/layers/layerstyles/LayerStyleInput.h"

namespace tgfx {

StyleInputSource::StyleInputSource(Type type, std::shared_ptr<Picture> picture,
                                   std::shared_ptr<Image> image, Rect rasterBounds,
                                   float contentScale, std::shared_ptr<ColorSpace> colorSpace)
    : _type(type), _image(std::move(image)), _picture(std::move(picture)),
      _rasterBounds(rasterBounds), _contentScale(contentScale), _colorSpace(std::move(colorSpace)) {
  _rasterBounds.roundOut();
  _imageOffset = Point::Make(_rasterBounds.left, _rasterBounds.top);
}

std::shared_ptr<StyleInputSource> StyleInputSource::MakeFromPicture(
    std::shared_ptr<Picture> picture, Rect rasterBounds, float contentScale,
    std::shared_ptr<ColorSpace> colorSpace) {
  if (picture == nullptr) {
    return nullptr;
  }
  if (rasterBounds.isEmpty()) {
    return nullptr;
  }
  return std::shared_ptr<StyleInputSource>(new StyleInputSource(
      Type::Base, std::move(picture), nullptr, rasterBounds, contentScale, std::move(colorSpace)));
}

const std::shared_ptr<Image>& StyleInputSource::image() const {
  if (_image == nullptr && _picture != nullptr) {
    _image = PictureUtils::ToImageWithOffset(_picture, nullptr, &_rasterBounds, _colorSpace);
  }
  return _image;
}

Rect StyleInputSource::getBounds(bool requestTightBounds) const {
  if (requestTightBounds) {
    if (!_tightBoundsComputed) {
      _tightBounds = computeTightBounds();
      _tightBoundsComputed = true;
    }
    if (_tightBounds.has_value()) {
      return *_tightBounds;
    }
  }
  if (_picture != nullptr) {
    return Rect::MakeWH(_rasterBounds.width(), _rasterBounds.height());
  }
  return _image != nullptr ? Rect::MakeWH(static_cast<float>(_image->width()),
                                          static_cast<float>(_image->height()))
                           : Rect::MakeEmpty();
}

std::shared_ptr<Image> StyleInputSource::getTightImage() const {
  if (_picture == nullptr) {
    return image();
  }
  if (_tightImage == nullptr) {
    auto bounds = getBounds(true);
    if (bounds.isEmpty()) {
      return image();
    }
    bounds.offset(_imageOffset.x, _imageOffset.y);
    _tightImage = PictureUtils::ToImageWithOffset(_picture, nullptr, &bounds, _colorSpace);
  }
  return _tightImage;
}

std::optional<Rect> StyleInputSource::computeTightBounds() const {
  if (_picture == nullptr) {
    return std::nullopt;
  }
  auto bounds = MeasureContext::GetTightBounds(_picture);
  bounds.offset(-_imageOffset.x, -_imageOffset.y);
  return bounds;
}

std::shared_ptr<StyleInputSource> StyleInputSource::makeRasterized() const {
  auto currentImage = image();
  if (currentImage == nullptr) {
    return nullptr;
  }
  auto rasterizedImage = currentImage->makeRasterized();
  if (_picture != nullptr) {
    return std::shared_ptr<StyleInputSource>(new StyleInputSource(
        _type, _picture, std::move(rasterizedImage), _rasterBounds, _contentScale, _colorSpace));
  }
  return std::make_shared<StyleInputSource>(std::move(rasterizedImage), _imageOffset);
}

std::shared_ptr<ContourInputSource> ContourInputSource::MakeFromPicture(
    std::shared_ptr<Picture> picture, Rect rasterBounds, float contentScale,
    std::shared_ptr<ColorSpace> colorSpace, std::optional<StyledShape> contentShape) {
  if (picture == nullptr) {
    return nullptr;
  }
  if (rasterBounds.isEmpty()) {
    return nullptr;
  }
  return std::shared_ptr<ContourInputSource>(
      new ContourInputSource(std::move(picture), nullptr, rasterBounds, contentScale,
                             std::move(colorSpace), std::move(contentShape)));
}

std::shared_ptr<StyleInputSource> ContourInputSource::makeRasterized() const {
  auto currentImage = image();
  if (currentImage == nullptr) {
    return nullptr;
  }
  return std::shared_ptr<StyleInputSource>(
      new ContourInputSource(picture(), currentImage->makeRasterized(), rasterBounds(),
                             contentScale(), colorSpace(), contentShape()));
}

}  // namespace tgfx
