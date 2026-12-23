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

#include "VectorContext.h"
#include "geometry_evaluation/VectorScope.h"

namespace tgfx {

namespace {

struct VectorScopeContextHost {
  tgfx::evaluation::VectorScopeRole scopeRole(const std::unique_ptr<Geometry>& geometry) const {
    if (geometry == nullptr) {
      return tgfx::evaluation::VectorScopeRole::Other;
    }
    return geometry->hasText() ? tgfx::evaluation::VectorScopeRole::Text
                               : tgfx::evaluation::VectorScopeRole::Shape;
  }
};

struct VectorScopeGeometryCollector {
  std::vector<Geometry*>* result = nullptr;

  bool visit(size_t, const std::unique_ptr<Geometry>& geometry) const {
    if (geometry != nullptr && result != nullptr) {
      result->push_back(geometry.get());
    }
    return true;
  }
};

}  // namespace

void VectorContext::addShape(std::shared_ptr<Shape> shape) {
  if (shape == nullptr) {
    return;
  }
  auto geometry = std::make_unique<Geometry>();
  geometry->shape = std::move(shape);
  geometries.push_back(std::move(geometry));
}

void VectorContext::addShape(std::shared_ptr<Shape> shape, const Point& position) {
  if (shape == nullptr) {
    return;
  }
  auto geometry = std::make_unique<Geometry>();
  geometry->shape = std::move(shape);
  geometry->matrix = Matrix::MakeTrans(position.x, position.y);
  geometries.push_back(std::move(geometry));
}

void VectorContext::addTextBlob(std::shared_ptr<TextBlob> blob, const Point& position,
                                const std::vector<Point>& textAnchors) {
  if (blob == nullptr) {
    return;
  }
  auto geometry = std::make_unique<Geometry>();
  geometry->textBlob = std::move(blob);
  geometry->matrix = Matrix::MakeTrans(position.x, position.y);
  geometry->textAnchors = textAnchors;
  geometries.push_back(std::move(geometry));
}

std::vector<Geometry*> VectorContext::getShapeGeometries() {
  std::vector<Geometry*> result = {};
  result.reserve(geometries.size());
  VectorScopeContextHost host = {};
  VectorScopeGeometryCollector collector = {};
  collector.result = &result;
  tgfx::evaluation::VisitVectorScopeSlots(
      geometries, 0, tgfx::evaluation::VectorScopeSelection::LiveGeometry, &host, &collector);
  for (auto* geometry : result) {
    if (geometry->hasText()) {
      geometry->convertToShape();
    }
  }
  return result;
}

std::vector<Geometry*> VectorContext::getGlyphGeometries() {
  std::vector<Geometry*> result = {};
  VectorScopeContextHost host = {};
  VectorScopeGeometryCollector collector = {};
  collector.result = &result;
  tgfx::evaluation::VisitVectorScopeSlots(
      geometries, 0, tgfx::evaluation::VectorScopeSelection::TextOnly, &host, &collector);
  for (auto* geometry : result) {
    if (geometry->textBlob != nullptr) {
      geometry->expandToGlyphs();
    }
  }
  return result;
}

bool VectorContext::hasLiveGeometry() const {
  VectorScopeContextHost host = {};
  const auto capture = tgfx::evaluation::CaptureVectorScope(geometries, 0, 1.0f, &host);
  return !capture.empty();
}

void VectorContext::prepareShapeGeometry(Geometry* geometry) {
  if (geometry != nullptr && geometry->hasText()) {
    geometry->convertToShape();
  }
}

}  // namespace tgfx
