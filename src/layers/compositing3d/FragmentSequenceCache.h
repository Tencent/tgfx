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

#include <deque>
#include <memory>
#include <utility>
#include <vector>
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Vec.h"

namespace tgfx {

class DrawPolygon3D;
class Layer;

// A 3D fragment of the sequence built for one 3D subtree during one render.
struct FragmentSequenceEntry {
  Layer* layer = nullptr;
  Rect localBounds = {};
  int depth = 0;
  int sequenceIndex = 0;
  bool isSplit = false;
  // Only used when isSplit is true. These points are in the building pass's compositor space,
  // already translated by -baseOrigin and scaled by baseScale.
  std::vector<Vec3> points = {};
};

struct FragmentSequence {
  float baseScale = 1.0f;
  Point baseOrigin = {};
  std::vector<FragmentSequenceEntry> fragments = {};

  static FragmentSequence FromTraversal(const std::vector<const DrawPolygon3D*>& fragments,
                                        float baseScale, const Point& baseOrigin);
};

/**
 * Owns the 3D fragment sequences built during one render. Its lifetime is the render entry that
 * created it (DisplayList::render or Layer::draw). The cache is intentionally render-local.
 */
class FragmentSequenceCache {
 public:
  // Returns nullptr until a pass has stored a sequence for root in this render.
  const FragmentSequence* find(const Layer* root) const;

  // Stores the sequence a pass built for root. The first sequence for a root wins.
  void store(const Layer* root, FragmentSequence sequence);

 private:
  // A deque keeps references stable while a nested 3D context appends another sequence.
  std::deque<std::pair<const Layer*, FragmentSequence>> _sequences = {};
};

}  // namespace tgfx
