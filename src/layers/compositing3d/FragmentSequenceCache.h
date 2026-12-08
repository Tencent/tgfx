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
#include <unordered_map>
#include <vector>
#include "DrawPolygon3D.h"
#include "tgfx/core/Point.h"

namespace tgfx {

class Layer;

struct FragmentSequence {
  float baseScale = 1.0f;
  Point baseOrigin = {};
  // Copies stay in traversal order. Their points use the building pass's compositor space.
  std::vector<DrawPolygon3D> fragments = {};
};

/**
 * Owns the 3D fragment sequences built by one raster-scale capture. Its lifetime is the render
 * entry that created it (DisplayList::render or Layer::draw), and the cache is intentionally
 * render-local.
 */
class FragmentSequenceCache {
 public:
  // Returns nullptr until a pass has stored a sequence for root in this render.
  const FragmentSequence* find(const Layer* root) const;

  // Stores the sequence a pass built for root. The first sequence for a root wins.
  void store(const Layer* root, FragmentSequence sequence);

  size_t storeCount() const {
    return _storeCount;
  }

 private:
  // References to unordered_map values remain stable while nested contexts insert other sequences.
  std::unordered_map<const Layer*, FragmentSequence> _sequences = {};
  size_t _storeCount = 0;
};

}  // namespace tgfx
