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

#include "FragmentSequenceCache.h"
#include "DrawPolygon3D.h"

namespace tgfx {

FragmentSequence FragmentSequence::FromTraversal(const std::vector<const DrawPolygon3D*>& fragments,
                                                 float baseScale, const Point& baseOrigin) {
  FragmentSequence sequence = {};
  sequence.baseScale = baseScale;
  sequence.baseOrigin = baseOrigin;
  sequence.fragments.reserve(fragments.size());
  for (const auto* fragment : fragments) {
    if (fragment == nullptr) {
      continue;
    }
    FragmentSequenceEntry entry = {};
    entry.layer = fragment->layer();
    entry.localBounds = fragment->localBounds();
    entry.depth = fragment->depth();
    entry.sequenceIndex = fragment->sequenceIndex();
    entry.isSplit = fragment->isSplit();
    if (entry.isSplit) {
      entry.points = fragment->points();
    }
    sequence.fragments.push_back(std::move(entry));
  }
  return sequence;
}

const FragmentSequence* FragmentSequenceCache::find(const Layer* root) const {
  for (const auto& sequence : _sequences) {
    if (sequence.first == root) {
      return &sequence.second;
    }
  }
  return nullptr;
}

void FragmentSequenceCache::store(const Layer* root, FragmentSequence sequence) {
  if (find(root) != nullptr) {
    return;
  }
  _sequences.emplace_back(root, std::move(sequence));
}

}  // namespace tgfx
