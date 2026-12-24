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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/emit/ProcessorChildren.h"
#include "core/utils/Log.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

const CoordValue* ProcessorChildren::childCoords(size_t childIndex, size_t* count) const {
  *count = 0;
  if (owner_ == nullptr || coords_ == nullptr || childIndex >= owner_->numChildProcessors()) {
    return nullptr;
  }
  const auto* child = owner_->childProcessor(childIndex);
  // Coordinates follow processor preorder, including the subtrees of earlier siblings.
  FragmentProcessor::Iter iter(owner_);
  size_t offset = 0;
  while (const auto* processor = iter.next()) {
    if (processor == child) {
      *count = child->numCoordTransforms();
      return coords_ + offset;
    }
    offset += processor->numCoordTransforms();
  }
  return nullptr;
}

Value<Float2> ProcessorChildren::childCoord(ProgramIRBuilder* ir, size_t childIndex,
                                            size_t coordIndex) const {
  if (ir == nullptr) {
    return {};
  }
  size_t count = 0;
  const auto* childValues = childCoords(childIndex, &count);
  if (childValues == nullptr || coordIndex >= count) {
    ir->MarkFailed("child transformed coordinate");
    return {};
  }
  // The wrapper checks the coordinate's declared width, so a coordinate that is not a vec2 fails
  // here instead of being read as one.
  return Value<Float2>::Make(ir, childValues[coordIndex].value());
}

Value<Float2> ProcessorChildren::childProjectedCoord(ProgramIRBuilder* ir, size_t childIndex,
                                                     size_t coordIndex) const {
  if (ir == nullptr) {
    return {};
  }
  size_t count = 0;
  const auto* childValues = childCoords(childIndex, &count);
  if (childValues == nullptr || coordIndex >= count) {
    ir->MarkFailed("child transformed coordinate");
    return {};
  }
  return Value<Float2>::Make(ir, EmitPerspCoordIR(ir, childValues[coordIndex]));
}

}  // namespace tgfx
