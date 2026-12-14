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
#include <utility>

namespace tgfx {

const FragmentSequence* FragmentSequenceCache::find(const Layer* root) const {
  auto it = _sequences.find(root);
  return it == _sequences.end() ? nullptr : &it->second;
}

void FragmentSequenceCache::store(const Layer* root, FragmentSequence sequence) {
  auto result = _sequences.try_emplace(root, std::move(sequence));
  if (result.second) {
    ++_storeCount;
  }
}

}  // namespace tgfx
