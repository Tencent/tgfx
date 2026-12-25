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

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// Word-aligned SPIR-V borrowed from the owning shader library or a test fixture.
struct OperatorArtifact {
  const uint32_t* spirv = nullptr;
  size_t spirvCount = 0;
};

/// A build-local operator id is a dense manifest index. Empty slots are unavailable modules.
class OperatorBundle {
 public:
  bool Add(OperatorID id, OperatorArtifact artifact);
  const OperatorArtifact* Find(OperatorID id) const;

 private:
  std::vector<OperatorArtifact> artifacts = {};
};

}  // namespace tgfx
