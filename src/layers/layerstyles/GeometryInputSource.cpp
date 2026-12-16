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

#include <memory>
#include <utility>
#include "core/utils/PictureUtils.h"
#include "layers/GeometryShapeContext.h"
#include "layers/LayerStyleSource.h"
#include "tgfx/core/ColorSpace.h"
#include "tgfx/core/Picture.h"
#include "tgfx/layers/layerstyles/LayerStyleInput.h"

namespace tgfx {

std::shared_ptr<GeometryInputSource> GeometryInputSource::Make(
    std::shared_ptr<Picture> picture, float contentScale, std::shared_ptr<ColorSpace> colorSpace) {
  return Make(std::move(picture), contentScale, std::move(colorSpace), Options{});
}

std::shared_ptr<GeometryInputSource> GeometryInputSource::Make(
    std::shared_ptr<Picture> picture, float contentScale, std::shared_ptr<ColorSpace> colorSpace,
    const Options& options) {
  if (picture == nullptr) {
    return nullptr;
  }
  auto shape = GeometryShapeContext::Extract(picture, contentScale);
  // The geometry extent is the path's own bounds: an inverse fill exposes the area inside its path,
  // and an empty path leaves no extent at all, which rejects the source. The optional layer bounds
  // clamp that extent to what the layer actually paints: an expanded Inside/Outside stroke records
  // a larger temporary outline than the layer covers, and consumers read this raster as coverage.
  auto pictureBounds = picture->getBounds();
  if (pictureBounds.isEmpty()) {
    return nullptr;
  }
  const Rect* imageBounds = nullptr;
  Rect scaledLayerBounds = {};
  if (options.layerBounds.has_value()) {
    if (options.layerBounds->isEmpty()) {
      return nullptr;
    }
    scaledLayerBounds = *options.layerBounds;
    scaledLayerBounds.scale(contentScale, contentScale);
    imageBounds = &scaledLayerBounds;
  }
  // The layer's own painted geometry bounds are authoritative over the picture's conservative
  // bounds: unused text glyphs and expanded stroke outlines otherwise enlarge or shift the raster
  // extent, moving the same content by a pixel between pooled and isolated recordings.
  auto rasterBounds = imageBounds != nullptr ? *imageBounds : pictureBounds;
  if (rasterBounds.isEmpty()) {
    return nullptr;
  }
  Point imageOffset = {};
  auto image =
      PictureUtils::ToImageWithOffset(picture, &imageOffset, &rasterBounds, std::move(colorSpace));
  if (image == nullptr) {
    return nullptr;
  }
  std::optional<Rect> recordedBounds = std::nullopt;
  if (!shape.has_value() && options.layerBounds.has_value()) {
    recordedBounds = *options.layerBounds;
  }
  return std::shared_ptr<GeometryInputSource>(
      new GeometryInputSource(picture, std::move(image), imageOffset, contentScale,
                              std::move(shape), options.geometryVersion, recordedBounds));
}

std::shared_ptr<StyleInputSource> GeometryInputSource::makeRasterized() const {
  auto rasterizedImage = image()->makeRasterized();
  return std::shared_ptr<StyleInputSource>(
      new GeometryInputSource(picture(), std::move(rasterizedImage), imageOffset(), _contentScale,
                              shape(), geometryVersion(), _layerBounds));
}

const Rect& GeometryInputSource::layerBounds() {
  if (!_layerBounds.has_value()) {
    _layerBounds = _shape.has_value() ? _shape->getBounds(true) : Rect::MakeEmpty();
  }
  return *_layerBounds;
}

Rect GeometryInputSource::computeTightBounds() const {
  if (shape().has_value()) {
    auto bounds = shape()->getBounds(true);
    bounds.scale(_contentScale, _contentScale);
    bounds.offset(-imageOffset().x, -imageOffset().y);
    return bounds;
  }
  return StyleInputSource::computeTightBounds();
}

}  // namespace tgfx
