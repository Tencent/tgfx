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

#include "tgfx/layers/vectors/MergePath.h"
#include "VectorContext.h"
#include "core/utils/Log.h"
#include "geometry_evaluation/VectorScope.h"

namespace tgfx {

namespace {

struct MergePathScopeHost {
  using Entries = std::vector<std::unique_ptr<Geometry>>;
  using Matrix = tgfx::Matrix;

  VectorContext* context = nullptr;
  PathOp op = PathOp::Append;
  std::shared_ptr<Shape> mergedShape = nullptr;

  tgfx::evaluation::VectorScopeRole scopeRole(const std::unique_ptr<Geometry>& geometry) const {
    if (geometry == nullptr) {
      return tgfx::evaluation::VectorScopeRole::Other;
    }
    return geometry->hasText() ? tgfx::evaluation::VectorScopeRole::Text
                               : tgfx::evaluation::VectorScopeRole::Shape;
  }

  void scopePrepareEntry(const std::unique_ptr<Geometry>& geometry) {
    if (context != nullptr && geometry != nullptr) {
      context->prepareShapeGeometry(geometry.get());
    }
  }

  const Entries* scopeGroupEntries(const std::unique_ptr<Geometry>&) const {
    return nullptr;
  }

  Matrix scopeIdentityMatrix() const {
    return Matrix::I();
  }

  Matrix scopeComposeMatrix(const Matrix& outer, const Matrix& inner) const {
    return outer * inner;
  }

  Matrix scopeGroupMatrix(const std::unique_ptr<Geometry>&) const {
    return Matrix::I();
  }

  Matrix scopeEntryMatrix(const std::unique_ptr<Geometry>& geometry) const {
    return geometry != nullptr ? geometry->matrix : Matrix::I();
  }

  tgfx::evaluation::VectorScopeSlotMerge scopeMergeSlot(const std::unique_ptr<Geometry>& entry,
                                                        const Matrix& transform) {
    if (context == nullptr || entry == nullptr) {
      return tgfx::evaluation::VectorScopeSlotMerge::Empty;
    }
    auto shape = entry->getShape();
    if (shape == nullptr) {
      return tgfx::evaluation::VectorScopeSlotMerge::Empty;
    }
    auto transformed = Shape::ApplyMatrix(std::move(shape), transform);
    if (transformed == nullptr) {
      return tgfx::evaluation::VectorScopeSlotMerge::Empty;
    }
    mergedShape = Shape::Merge(std::move(mergedShape), std::move(transformed), op);
    return mergedShape != nullptr ? tgfx::evaluation::VectorScopeSlotMerge::Merged
                                  : tgfx::evaluation::VectorScopeSlotMerge::Empty;
  }

  void scopeClearScope(size_t begin) {
    if (context == nullptr) {
      return;
    }
    if (begin < context->geometries.size()) {
      context->geometries.resize(begin);
    }
    context->painters.clear();
  }

  bool scopePrepareMerged(bool hasMergedGeometry) const {
    return context != nullptr && (!hasMergedGeometry || mergedShape != nullptr);
  }

  void scopeAppendMerged(bool hasMergedGeometry) {
    if (context != nullptr && hasMergedGeometry && mergedShape != nullptr) {
      context->addShape(std::move(mergedShape));
    }
  }
};

}  // namespace

static PathOp ToPathOp(MergePathOp mode) {
  switch (mode) {
    case MergePathOp::Append:
      return PathOp::Append;
    case MergePathOp::Union:
      return PathOp::Union;
    case MergePathOp::Difference:
      return PathOp::Difference;
    case MergePathOp::Intersect:
      return PathOp::Intersect;
    case MergePathOp::XOR:
      return PathOp::XOR;
  }
  return PathOp::Append;
}

std::shared_ptr<MergePath> MergePath::Make() {
  return std::shared_ptr<MergePath>(new MergePath());
}

void MergePath::setMode(MergePathOp value) {
  if (_mode == value) {
    return;
  }
  _mode = value;
  invalidateContent();
}

void MergePath::apply(VectorContext* context) {
  DEBUG_ASSERT(context != nullptr);
  MergePathScopeHost host = {};
  host.context = context;
  host.op = ToPathOp(_mode);
  tgfx::evaluation::MergeVectorScope<MergePathScopeHost>(&host, &context->geometries, 0);
}

}  // namespace tgfx
