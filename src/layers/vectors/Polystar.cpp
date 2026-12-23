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

#include "tgfx/layers/vectors/Polystar.h"
#include "VectorContext.h"
#include "core/PathRef.h"
#include "core/utils/Log.h"
#include "geometry_evaluation/PolystarGeometry.h"

namespace tgfx {

namespace {

class PolystarSkPathWriter final : public tgfx::evaluation::PolystarPathWriter {
 public:
  explicit PolystarSkPathWriter(pk::SkPath* path) : _path(path) {
  }

  void moveTo(float x, float y) override {
    _path->moveTo(x, y);
  }

  void lineTo(float x, float y) override {
    _path->lineTo(x, y);
  }

  void cubicTo(float controlX1, float controlY1, float controlX2, float controlY2, float x,
               float y) override {
    _path->cubicTo(controlX1, controlY1, controlX2, controlY2, x, y);
  }

  void close() override {
    _path->close();
  }

 private:
  pk::SkPath* _path;
};

}  // namespace

class PolystarPathProvider final : public PathProvider {
 public:
  PolystarPathProvider(Point position, PolystarType polystarType, float pointCount, float rotation,
                       float outerRadius, float outerRoundness, float innerRadius,
                       float innerRoundness, bool reversed)
      : _position(position), _polystarType(polystarType), _pointCount(pointCount),
        _rotation(rotation), _outerRadius(outerRadius), _outerRoundness(outerRoundness),
        _innerRadius(innerRadius), _innerRoundness(innerRoundness), _reversed(reversed) {
  }

  Path getPath() const override {
    tgfx::evaluation::PolystarGeometry geometry = {};
    geometry.polygon = _polystarType == PolystarType::Polygon;
    geometry.pointCount = _pointCount;
    geometry.rotation = _rotation;
    geometry.outerRadius = _outerRadius;
    geometry.outerRoundness = _outerRoundness;
    geometry.innerRadius = _innerRadius;
    geometry.innerRoundness = _innerRoundness;
    geometry.reversed = _reversed;
    geometry.center = {_position.x, _position.y};
    geometry.scale = 1.0f;
    Path path;
    auto& skPath = PathRef::WriteAccess(path);
    PolystarSkPathWriter writer(&skPath);
    if (!tgfx::evaluation::BuildPolystarOutline(geometry, &writer)) {
      return Path();
    }
    return path;
  }

  Rect getBounds() const override {
    auto radius = _outerRadius;
    return Rect::MakeXYWH(_position.x - radius, _position.y - radius, radius * 2, radius * 2);
  }

 private:
  Point _position = Point::Zero();
  PolystarType _polystarType = PolystarType::Star;
  float _pointCount = 5.0f;
  float _rotation = 0.0f;
  float _outerRadius = 100.0f;
  float _outerRoundness = 0.0f;
  float _innerRadius = 50.0f;
  float _innerRoundness = 0.0f;
  bool _reversed = false;
};

std::shared_ptr<Polystar> Polystar::Make() {
  return std::shared_ptr<Polystar>(new Polystar());
}

void Polystar::setPosition(const Point& value) {
  if (_position == value) {
    return;
  }
  _position = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::setPolystarType(PolystarType value) {
  if (_polystarType == value) {
    return;
  }
  _polystarType = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::setPointCount(float value) {
  if (_pointCount == value) {
    return;
  }
  _pointCount = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::setRotation(float value) {
  if (_rotation == value) {
    return;
  }
  _rotation = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::setOuterRadius(float value) {
  if (_outerRadius == value) {
    return;
  }
  _outerRadius = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::setOuterRoundness(float value) {
  if (_outerRoundness == value) {
    return;
  }
  _outerRoundness = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::setInnerRadius(float value) {
  if (_innerRadius == value) {
    return;
  }
  _innerRadius = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::setInnerRoundness(float value) {
  if (_innerRoundness == value) {
    return;
  }
  _innerRoundness = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::setReversed(bool value) {
  if (_reversed == value) {
    return;
  }
  _reversed = value;
  _cachedShape = nullptr;
  invalidateContent();
}

void Polystar::apply(VectorContext* context) {
  DEBUG_ASSERT(context != nullptr);
  if (_cachedShape == nullptr) {
    // Keep radii above the minimum extent so downstream stroke, dash and measure stay defined;
    // the value is above the stroker precision threshold and below any sampling grid.
    const auto outerRadius = tgfx::evaluation::ResolvePolystarRadius(_outerRadius, 1.0f);
    const auto innerRadius = tgfx::evaluation::ResolvePolystarRadius(_innerRadius, 1.0f);
    auto pathProvider = std::make_shared<PolystarPathProvider>(
        _position, _polystarType, _pointCount, _rotation, outerRadius, _outerRoundness, innerRadius,
        _innerRoundness, _reversed);
    _cachedShape = Shape::MakeFrom(std::move(pathProvider));
  }
  if (_cachedShape) {
    context->addShape(_cachedShape);
  }
}

}  // namespace tgfx
