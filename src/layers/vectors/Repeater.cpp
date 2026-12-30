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

#include "tgfx/layers/vectors/Repeater.h"
#include <unordered_map>
#include "VectorContext.h"
#include "core/utils/Log.h"
#include "vector/RepeaterGeometry.h"

namespace tgfx {

struct RepeaterGeometryBinder {
  const std::unordered_map<Geometry*, Geometry*>* geometryMap = nullptr;

  bool rebindBinding(Geometry* source, std::vector<Geometry*>* out) const {
    if (geometryMap == nullptr || out == nullptr) {
      return false;
    }
    const auto found = geometryMap->find(source);
    out->push_back(found != geometryMap->end() ? found->second : source);
    return true;
  }
};

struct RepeaterCopyHost {
  std::vector<std::unique_ptr<Geometry>>* originalGeometries = nullptr;
  std::vector<std::unique_ptr<Painter>>* originalPainters = nullptr;
  VectorContext* context = nullptr;

  void visitCopy(const tgfx::evaluation::RepeaterCopyResult& copy, size_t) {
    const Matrix repeatMatrix = Matrix::MakeAll(copy.pose.a, copy.pose.c, copy.pose.tx, copy.pose.b,
                                                copy.pose.d, copy.pose.ty);
    std::unordered_map<Geometry*, Geometry*> geometryMap = {};
    for (auto& geometry : *originalGeometries) {
      auto cloned = geometry->clone();
      cloned->matrix.postConcat(repeatMatrix);
      geometryMap[geometry.get()] = cloned.get();
      context->geometries.push_back(std::move(cloned));
    }
    for (const auto& painter : *originalPainters) {
      auto copyPainter = painter->clone();
      if (copyPainter == nullptr) {
        return;
      }
      RepeaterGeometryBinder binder = {};
      binder.geometryMap = &geometryMap;
      if (!tgfx::evaluation::RebindRepeaterCopyBindings(painter->geometries,
                                                        &copyPainter->geometries, &binder)) {
        return;
      }
      copyPainter->applyAlpha(copy.alpha);
      context->painters.push_back(std::move(copyPainter));
    }
  }
};

std::shared_ptr<Repeater> Repeater::Make() {
  return std::shared_ptr<Repeater>(new Repeater());
}

void Repeater::setCopies(float value) {
  if (_copies == value) {
    return;
  }
  _copies = value;
  invalidateContent();
}

void Repeater::setOffset(float value) {
  if (_offset == value) {
    return;
  }
  _offset = value;
  invalidateContent();
}

void Repeater::setOrder(RepeaterOrder value) {
  if (_order == value) {
    return;
  }
  _order = value;
  invalidateContent();
}

void Repeater::setAnchor(const Point& value) {
  if (_anchor == value) {
    return;
  }
  _anchor = value;
  invalidateContent();
}

void Repeater::setPosition(const Point& value) {
  if (_position == value) {
    return;
  }
  _position = value;
  invalidateContent();
}

void Repeater::setRotation(float value) {
  if (_rotation == value) {
    return;
  }
  _rotation = value;
  invalidateContent();
}

void Repeater::setScale(const Point& value) {
  if (_scale == value) {
    return;
  }
  _scale = value;
  invalidateContent();
}

void Repeater::setStartAlpha(float value) {
  if (_startAlpha == value) {
    return;
  }
  _startAlpha = value;
  invalidateContent();
}

void Repeater::setEndAlpha(float value) {
  if (_endAlpha == value) {
    return;
  }
  _endAlpha = value;
  invalidateContent();
}

void Repeater::apply(VectorContext* context) {
  DEBUG_ASSERT(context != nullptr);
  if (context->geometries.empty() && context->painters.empty()) {
    return;
  }
  tgfx::evaluation::RepeaterCopyValues values = {};
  values.copies = _copies;
  values.offset = _offset;
  values.anchorX = _anchor.x;
  values.anchorY = _anchor.y;
  values.positionX = _position.x;
  values.positionY = _position.y;
  values.rotation = _rotation;
  values.scaleX = _scale.x;
  values.scaleY = _scale.y;
  values.startAlpha = _startAlpha;
  values.endAlpha = _endAlpha;
  const auto copies = tgfx::evaluation::ResolveRepeaterCopies(static_cast<double>(values.copies));
  if (copies.kind == tgfx::evaluation::RepeaterCopiesKind::Invalid ||
      copies.kind == tgfx::evaluation::RepeaterCopiesKind::Negative) {
    return;
  }
  if (copies.kind == tgfx::evaluation::RepeaterCopiesKind::Zero) {
    context->geometries.clear();
    context->painters.clear();
    return;
  }

  const tgfx::evaluation::RepeaterOrder order =
      _order == RepeaterOrder::BelowOriginal ? tgfx::evaluation::RepeaterOrder::BelowOriginal
                                             : tgfx::evaluation::RepeaterOrder::AboveOriginal;
  std::vector<std::unique_ptr<Geometry>> originalGeometries = std::move(context->geometries);
  std::vector<std::unique_ptr<Painter>> originalPainters = std::move(context->painters);
  context->geometries.clear();
  context->painters.clear();
  const auto copyCount = static_cast<size_t>(copies.count);
  if (originalGeometries.size() <= context->geometries.max_size() / copyCount) {
    context->geometries.reserve(originalGeometries.size() * copyCount);
  }
  if (originalPainters.size() <= context->painters.max_size() / copyCount) {
    context->painters.reserve(originalPainters.size() * copyCount);
  }
  RepeaterCopyHost host = {};
  host.originalGeometries = &originalGeometries;
  host.originalPainters = &originalPainters;
  host.context = context;
  tgfx::evaluation::VisitRepeaterCopies(values, order, copies.count, &host);
}

}  // namespace tgfx
