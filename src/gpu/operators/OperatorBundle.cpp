/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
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

#include "OperatorBundle.h"
#include "core/utils/Log.h"

namespace tgfx {

namespace {

// The binary search rides on the artifacts being strictly sorted by id. A generator regression
// would otherwise make a release build miss a module that is present or find the wrong one, so
// the check runs in every build and a broken table disables the lookup instead of returning junk.
bool ArtifactsAreSorted(const std::vector<OperatorArtifact>& artifacts) {
  for (size_t index = 1; index < artifacts.size(); ++index) {
    if (static_cast<uint32_t>(artifacts[index].id) <=
        static_cast<uint32_t>(artifacts[index - 1].id)) {
      return false;
    }
  }
  return true;
}

}  // namespace

OperatorBundle::OperatorBundle(std::vector<OperatorArtifact> artifacts)
    : artifacts(std::move(artifacts)) {
  isSorted = ArtifactsAreSorted(this->artifacts);
  DEBUG_ASSERT(isSorted);
  if (!isSorted) {
    LOGE("OperatorBundle: the artifacts are not sorted by id, the lookup is disabled");
  }
}

const OperatorArtifact* OperatorBundle::Find(OperatorID id) const {
  if (!isSorted) {
    return nullptr;
  }
  const auto target = static_cast<uint32_t>(id);
  size_t low = 0;
  size_t high = artifacts.size();
  while (low < high) {
    const auto mid = low + (high - low) / 2;
    const auto midId = static_cast<uint32_t>(artifacts[mid].id);
    if (midId < target) {
      low = mid + 1;
    } else if (midId > target) {
      high = mid;
    } else {
      return &artifacts[mid];
    }
  }
  return nullptr;
}

}  // namespace tgfx
