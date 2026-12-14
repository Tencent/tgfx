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

/// One operator's precompiled SPIR-V module: the physical function the Vulkan emitter links and
/// calls. The manifest remains the single source of the logical signature and of the function
/// name, and the text backends resolve their functions by name through ShaderLibraryBundle; this
/// artifact carries only what the text sections lack, the linkable module words.
struct OperatorArtifact {
  OperatorID id = INVALID_OPERATOR_ID;
  /// The precompiled module words, borrowed from the library bundle (process-lifetime read-only);
  /// copying them per program build would move the whole library on every draw.
  const uint32_t* spirv = nullptr;
  size_t spirvCount = 0;
};

class OperatorBundle {
 public:
  explicit OperatorBundle(std::vector<OperatorArtifact> artifacts = {});

  const OperatorArtifact* Find(OperatorID id) const;

 private:
  std::vector<OperatorArtifact> artifacts = {};
  /// Whether the artifacts are strictly sorted by id, the invariant Find's binary search rides
  /// on. A table that breaks it disables the lookup in release builds instead of serving a
  /// wrong module.
  bool isSorted = true;
};

}  // namespace tgfx
