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

namespace tgfx {

bool OperatorBundle::Add(OperatorID id, OperatorArtifact artifact) {
  const auto index = static_cast<size_t>(id);
  if (index >= OperatorCount() || !artifact.spirv || !artifact.spirvCount) return false;
  if (artifacts.empty()) artifacts.resize(OperatorCount());
  if (artifacts[index].spirv) return false;
  artifacts[index] = artifact;
  return true;
}

const OperatorArtifact* OperatorBundle::Find(OperatorID id) const {
  const auto index = static_cast<size_t>(id);
  if (index >= artifacts.size() || !artifacts[index].spirv) return nullptr;
  return &artifacts[index];
}

}  // namespace tgfx
