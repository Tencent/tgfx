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
#include "VectorContext.h"
#include "core/PathAlgorithms.h"
#include "core/PathKitBridge.h"
#include "core/PathRef.h"
#include "core/TrimPathEffect.h"
#include "core/utils/Log.h"
#include "tgfx/core/PathEffect.h"
#include "vector/TrimPathPlan.h"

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

struct TrimContinuousHost {
  std::vector<Geometry*>* geometries = nullptr;

  size_t slotCount() const {
    return geometries->size();
  }

  bool measure(size_t index, float* outLength) {
    *outLength = 0.0f;
    auto* geometry = (*geometries)[index];
    if (geometry == nullptr || geometry->shape == nullptr) {
      return true;
    }
    auto path = geometry->shape->getPath();
    float length = 0.0f;
    if (!tgfx::evaluation::detail::MeasureSkPathLength(PathRef::ReadAccess(path), &length)) {
      return false;
    }
    *outLength = length;
    return true;
  }

  bool drop(size_t index) {
    auto* geometry = (*geometries)[index];
    if (geometry != nullptr) {
      geometry->shape = nullptr;
    }
    return true;
  }

  bool reverse(size_t index) {
    auto* geometry = (*geometries)[index];
    if (geometry == nullptr || geometry->shape == nullptr) {
      return true;
    }
    geometry->shape = Shape::ApplyReverse(geometry->shape);
    return true;
  }

  bool apply(size_t index, float localStart, float localEnd) {
    auto* geometry = (*geometries)[index];
    if (geometry == nullptr || geometry->shape == nullptr) {
      return true;
    }
    auto trimEffect = TrimPathEffect::MakeForVectorTrim(localStart, localEnd);
    geometry->shape = Shape::ApplyEffect(geometry->shape, trimEffect);
    return true;
  }
};

static void ApplyTrimContinuous(std::vector<Geometry*>& geometries, float start, float end) {
  TrimContinuousHost host = {};
  host.geometries = &geometries;
  if (!tgfx::evaluation::ApplyContinuousTrim(&host, start, end)) {
    ClearGeometryShapes(geometries);
  }
}

void TrimPath::apply(VectorContext* context) {
  DEBUG_ASSERT(context != nullptr);
  if (!context->hasLiveGeometry()) {
    return;
  }
  auto geometries = context->getShapeGeometries();

  auto offset = _offset / 360.0f;
  auto start = _start + offset;
  auto end = _end + offset;
  if (!std::isfinite(offset) || !std::isfinite(start) || !std::isfinite(end)) {
    return;
  }
  if (tgfx::evaluation::ClassifyTrimRange(start, end) ==
      tgfx::evaluation::TrimRangeClass::Invalid) {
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
