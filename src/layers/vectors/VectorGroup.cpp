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

#include "tgfx/layers/vectors/VectorGroup.h"
#include <cmath>
#include "VectorContext.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "geometry_evaluation/VectorScope.h"
#include "tgfx/core/Shape.h"
#include "tgfx/layers/Layer.h"

namespace tgfx {

namespace {

struct VectorGroupScopeHost {
  using Scope = VectorContext;
  using Matrix = tgfx::Matrix;

  std::vector<std::unique_ptr<Geometry>>* scopeGeometries(Scope* scope) const {
    return scope != nullptr ? &scope->geometries : nullptr;
  }

  std::vector<std::unique_ptr<Painter>>* scopePainters(Scope* scope) const {
    return scope != nullptr ? &scope->painters : nullptr;
  }

  size_t scopeBoundary(const Scope& scope) const {
    return scope.geometries.size();
  }

  Matrix scopeComposeMatrix(const Matrix& outer, const Matrix& inner) const {
    return outer * inner;
  }

  void scopeApplyGroupMatrix(std::unique_ptr<Geometry>& geometry, const Matrix& matrix) const {
    if (geometry != nullptr) {
      geometry->matrix.postConcat(matrix);
    }
  }

  void scopeApplyGroupAlpha(std::unique_ptr<Painter>& painter, float alpha) const {
    if (painter != nullptr) {
      painter->applyAlpha(alpha);
    }
  }
};

}  // namespace

static void ApplySkew(Matrix* matrix, float skew, float skewAxis) {
  if (skew == 0.0f && skewAxis == 0.0f) {
    return;
  }
  auto u = cosf(skewAxis);
  auto v = sinf(skewAxis);
  Matrix temp = {};
  temp.setAll(u, -v, 0, v, u, 0);
  matrix->postConcat(temp);
  auto w = tanf(skew);
  temp.setAll(1, w, 0, 0, 1, 0);
  matrix->postConcat(temp);
  temp.setAll(u, v, 0, -v, u, 0);
  matrix->postConcat(temp);
}

std::shared_ptr<VectorGroup> VectorGroup::Make() {
  return std::shared_ptr<VectorGroup>(new VectorGroup());
}

void VectorGroup::setElements(std::vector<std::shared_ptr<VectorElement>> value) {
  for (const auto& owner : owners) {
    for (const auto& element : _elements) {
      DEBUG_ASSERT(element != nullptr);
      element->detachFromLayer(owner);
    }
  }
  _elements.clear();
  for (auto& element : value) {
    if (element == nullptr) {
      continue;
    }
    for (const auto& owner : owners) {
      element->attachToLayer(owner);
    }
    _elements.push_back(std::move(element));
  }
  invalidateContent();
}

void VectorGroup::attachToLayer(Layer* layer) {
  LayerProperty::attachToLayer(layer);
  for (const auto& element : _elements) {
    DEBUG_ASSERT(element != nullptr);
    element->attachToLayer(layer);
  }
}

void VectorGroup::detachFromLayer(Layer* layer) {
  for (const auto& element : _elements) {
    DEBUG_ASSERT(element != nullptr);
    element->detachFromLayer(layer);
  }
  LayerProperty::detachFromLayer(layer);
}

void VectorGroup::setAnchor(const Point& value) {
  if (_anchor == value) {
    return;
  }
  _anchor = value;
  _matrixDirty = true;
  invalidateContent();
}

void VectorGroup::setPosition(const Point& value) {
  if (_position == value) {
    return;
  }
  _position = value;
  _matrixDirty = true;
  invalidateContent();
}

void VectorGroup::setScale(const Point& value) {
  if (_scale == value) {
    return;
  }
  _scale = value;
  _matrixDirty = true;
  invalidateContent();
}

void VectorGroup::setRotation(float value) {
  if (_rotation == value) {
    return;
  }
  _rotation = value;
  _matrixDirty = true;
  invalidateContent();
}

void VectorGroup::setAlpha(float value) {
  if (_alpha == value) {
    return;
  }
  _alpha = value;
  invalidateContent();
}

void VectorGroup::setSkew(float value) {
  if (_skew == value) {
    return;
  }
  _skew = value;
  _matrixDirty = true;
  invalidateContent();
}

void VectorGroup::setSkewAxis(float value) {
  if (_skewAxis == value) {
    return;
  }
  _skewAxis = value;
  _matrixDirty = true;
  invalidateContent();
}

Matrix VectorGroup::getMatrix() {
  if (_matrixDirty) {
    _cachedMatrix = Matrix::I();
    _cachedMatrix.postTranslate(-_anchor.x, -_anchor.y);
    _cachedMatrix.postScale(_scale.x, _scale.y);
    if (_skew != 0.0f) {
      ApplySkew(&_cachedMatrix, DegreesToRadians(-_skew), DegreesToRadians(_skewAxis));
    }
    _cachedMatrix.postRotate(_rotation);
    _cachedMatrix.postTranslate(_position.x, _position.y);
    _matrixDirty = false;
  }
  return _cachedMatrix;
}

void VectorGroup::apply(VectorContext* context) {
  DEBUG_ASSERT(context != nullptr);
  auto groupMatrix = getMatrix();

  VectorContext groupContext = {};
  VectorGroupScopeHost host = {};
  const auto parentFrame =
      tgfx::evaluation::OpenVectorScopeFrame(&host, groupContext, Matrix::I(), 1.0f);
  const auto childFrame = tgfx::evaluation::EnterVectorChildScope(&host, groupContext, parentFrame,
                                                                  groupMatrix, _alpha);

  for (const auto& element : _elements) {
    DEBUG_ASSERT(element != nullptr);
    if (element->enabled()) {
      element->apply(&groupContext);
    }
  }

  tgfx::evaluation::CloseVectorGroupScope<VectorGroupScopeHost>(&host, context, &groupContext,
                                                                childFrame);
}

}  // namespace tgfx
