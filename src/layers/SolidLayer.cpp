/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
//
//  Licensed under the Apache License, Version 2.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "tgfx/layers/SolidLayer.h"
#include "layers/TilePerformanceLog.h"

namespace tgfx {
std::shared_ptr<SolidLayer> SolidLayer::Make() {
  return std::shared_ptr<SolidLayer>(new SolidLayer());
}

void SolidLayer::setWidth(float width) {
  if (width < 0) {
    width = 0;
  }
  if (_width == width) {
    return;
  }
  _width = width;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "width");
  invalidateContent();
}

void SolidLayer::setHeight(float height) {
  if (height < 0) {
    height = 0;
  }
  if (_height == height) {
    return;
  }
  _height = height;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "height");
  invalidateContent();
}

void SolidLayer::setRadiusX(float radiusX) {
  if (_radiusX == radiusX) {
    return;
  }
  _radiusX = radiusX;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "radiusX");
  invalidateContent();
}

void SolidLayer::setRadiusY(float radiusY) {
  if (_radiusY == radiusY) {
    return;
  }
  _radiusY = radiusY;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "radiusY");
  invalidateContent();
}

void SolidLayer::setColor(const Color& color) {
  if (_color == color) {
    return;
  }
  _color = color;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "color");
  invalidateContent();
}

void SolidLayer::onUpdateContent(LayerRecorder* recorder) {
  if (_width == 0 || _height == 0) {
    return;
  }
  auto rRect = RRect::MakeRectXY(Rect::MakeLTRB(0, 0, _width, _height), _radiusX, _radiusY);
  LayerPaint paint = LayerPaint(_color);
  recorder->addRRect(rRect, &paint);
}

std::optional<StyledShape> SolidLayer::onGetContentShape() {
  if (_width == 0 || _height == 0) {
    return std::nullopt;
  }

  auto rect = Rect::MakeLTRB(0, 0, _width, _height);
  Path path = {};
  if (_radiusX > 0 || _radiusY > 0) {
    path.addRRect(RRect::MakeRectXY(rect, _radiusX, _radiusY));
  } else {
    path.addRect(rect);
  }
  return StyledShape::Make(Shape::MakeFrom(path), StyledShapeType::Fill, 0, StrokeAlign::Center);
}

}  // namespace tgfx
