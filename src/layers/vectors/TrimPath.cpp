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

#include "tgfx/layers/vectors/TrimPath.h"
#include <cmath>
#include <vector>
#include "PathKitBridge.h"
#include "VectorContext.h"
#include "core/PathRef.h"
#include "core/TrimPathEffect.h"
#include "core/utils/Log.h"
#include "tgfx/core/PathEffect.h"
#include "tgfxPath/PathGeometry.h"

namespace tgfx {

std::shared_ptr<TrimPath> TrimPath::Make() {
  return std::shared_ptr<TrimPath>(new TrimPath());
}

void TrimPath::setStart(float value) {
  if (_start == value) {
    return;
  }
  _start = value;
  invalidateContent();
}

void TrimPath::setEnd(float value) {
  if (_end == value) {
    return;
  }
  _end = value;
  invalidateContent();
}

void TrimPath::setOffset(float value) {
  if (_offset == value) {
    return;
  }
  _offset = value;
  invalidateContent();
}

void TrimPath::setTrimType(TrimPathType value) {
  if (_trimType == value) {
    return;
  }
  _trimType = value;
  invalidateContent();
}

static void ClearGeometryShapes(const std::vector<Geometry*>& geometries) {
  for (auto* geometry : geometries) {
    if (geometry != nullptr) {
      geometry->shape = nullptr;
    }
  }
}

static bool MeasureGeometryLengths(const std::vector<Geometry*>& geometries,
                                   std::vector<float>* lengths) {
  lengths->assign(geometries.size(), 0.0f);
  for (size_t i = 0; i < geometries.size(); ++i) {
    auto* geometry = geometries[i];
    if (geometry == nullptr || geometry->shape == nullptr) {
      continue;
    }
    auto path = geometry->shape->getPath();
    float length = 0.0f;
    if (!tgfxPath::detail::MeasureSkPathLength(PathRef::ReadAccess(path), &length)) {
      return false;
    }
    (*lengths)[i] = length;
  }
  return true;
}

static void ApplyTrimContinuous(std::vector<Geometry*>& geometries, float start, float end) {
  std::vector<float> lengths = {};
  if (!MeasureGeometryLengths(geometries, &lengths)) {
    ClearGeometryShapes(geometries);
    return;
  }
  std::vector<tgfxPath::TrimSlotPlan> slots = {};
  if (!tgfxPath::PlanContinuousTrim(lengths, start, end, &slots) ||
      slots.size() != geometries.size()) {
    ClearGeometryShapes(geometries);
    return;
  }
  for (size_t i = 0; i < geometries.size(); ++i) {
    auto* geometry = geometries[i];
    if (geometry == nullptr) {
      continue;
    }
    const auto& slot = slots[i];
    if (slot.action == tgfxPath::TrimSlotAction::Keep) {
      continue;
    }
    if (slot.action == tgfxPath::TrimSlotAction::Drop) {
      geometry->shape = nullptr;
      continue;
    }
    auto shape = geometry->shape;
    if (shape == nullptr) {
      continue;
    }
    if (slot.reverseInput) {
      shape = Shape::ApplyReverse(shape);
    }
    auto trimEffect = TrimPathEffect::MakeForVectorTrim(slot.localStart, slot.localEnd);
    geometry->shape = Shape::ApplyEffect(shape, trimEffect);
  }
}

void TrimPath::apply(VectorContext* context) {
  DEBUG_ASSERT(context != nullptr);
  if (context->geometries.empty()) {
    return;
  }
  auto geometries = context->getShapeGeometries();

  auto offset = _offset / 360.0f;
  auto start = _start + offset;
  auto end = _end + offset;
  if (!std::isfinite(offset) || !std::isfinite(start) || !std::isfinite(end)) {
    return;
  }
  if (tgfxPath::ClassifyTrimRange(start, end) == tgfxPath::TrimRangeClass::Invalid) {
    return;
  }

  if (_trimType == TrimPathType::Separate) {
    auto trimEffect = TrimPathEffect::MakeForVectorTrim(start, end);
    for (auto* geometry : geometries) {
      geometry->shape = Shape::ApplyEffect(geometry->shape, trimEffect);
    }
  } else {
    ApplyTrimContinuous(geometries, start, end);
  }
}

}  // namespace tgfx
