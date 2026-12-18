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

#pragma once

#include <cstddef>
#include "gpu/emit/OpValue.h"
#include "gpu/ir/CoordValue.h"

namespace tgfx {

class FragmentProcessor;
class ProgramIRBuilder;

/// The child slice of one emission: the processor whose coordinate table the reads resolve
/// against, and a child's own slice of that table. A parent that emits a child slices its table
/// down to the child's here, so no processor walks the tree itself. The owner travels with the
/// coordinates because a child slice is found by walking the owner's subtree.
class ProcessorChildren {
 public:
  ProcessorChildren() = default;

  /// Sets the processor whose coordinate table and children the reads resolve against.
  void setOwner(const FragmentProcessor* owner) {
    owner_ = owner;
  }

  /// Sets the coordinate table the reads resolve against.
  void setCoords(const CoordValue* coords, size_t count) {
    coords_ = coords;
    coordCount_ = count;
  }

  const FragmentProcessor* owner() const {
    return owner_;
  }

  const CoordValue* coords() const {
    return coords_;
  }

  size_t coordCount() const {
    return coordCount_;
  }

  /// A child's own coordinate slice, or null when the child or the index is out of range.
  const CoordValue* childCoords(size_t childIndex, size_t* count) const;

  /// One of a child's own transformed coordinates, as a float2 value. A coordinate of another type
  /// reports through the builder and yields the invalid handle: a parent that needs the raw vec2
  /// must not silently take a perspective varying.
  Value<Float2> childCoord(ProgramIRBuilder* ir, size_t childIndex, size_t coordIndex) const;

  /// The same child coordinate projected to 2D: a perspective one divides xy/zz, an affine one
  /// passes through.
  Value<Float2> childProjectedCoord(ProgramIRBuilder* ir, size_t childIndex,
                                    size_t coordIndex) const;

 private:
  const FragmentProcessor* owner_ = nullptr;
  const CoordValue* coords_ = nullptr;
  size_t coordCount_ = 0;
};

}  // namespace tgfx
