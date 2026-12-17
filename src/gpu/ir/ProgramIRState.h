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

#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// The mutable state one program build carries: the program every builder appends to, the stage
/// and the region scopes its nodes are recorded under, the processor context that prefixes a
/// failure, and the first failure itself. The collaborators in this directory share one instance
/// through pointers; ProgramIRBuilder owns it.
struct ProgramIRState {
  ProgramIR ir = {};
  std::string failure = {};
  ShaderStage stage = ShaderStage::Fragment;
  std::string processorSuffix = {};
  std::vector<uint32_t> openRegions = {};
  std::string outputSwizzle = {};
  uint32_t nextTemp = 0;
  uint32_t nextCoordIndex = 0;

  bool Failed() const {
    return !failure.empty();
  }

  /// Records why the program cannot be built. The first error wins: a later stage of the same
  /// emission usually reports a symptom of the same cause, and overwriting it loses the origin.
  void Fail(std::string error) {
    if (failure.empty()) {
      // The processor on top of the stack names the emission the failure came from; a failure
      // outside every processor scope keeps the bare reason.
      failure = processorSuffix.empty() ? std::move(error) : processorSuffix + ": " + error;
    }
  }

  /// The innermost open branch or loop as the index of the node that opens it, or NO_SCOPE.
  uint32_t Scope() const {
    return openRegions.empty() ? NO_SCOPE : openRegions.back();
  }

  StageIR& Stage() {
    return stage == ShaderStage::Vertex ? ir.vertex : ir.fragment;
  }

  const StageIR& ConstantStage() const {
    return stage == ShaderStage::Vertex ? ir.vertex : ir.fragment;
  }

  /// The value's debug name in quotes, or its id when it carries none: the subject of an error.
  std::string Describe(ValueID id) const {
    if (id >= ir.values.size()) {
      return "#" + std::to_string(id);
    }
    const auto* name = ir.DebugNameOf(id);
    return name == nullptr ? "#" + std::to_string(id) : "'" + *name + "'";
  }

  /// The uniform declaration that owns the value, or null when the value is not one.
  const UniformIR* UniformByValue(ValueID id) const {
    for (const auto& uniform : ir.interface.uniforms) {
      if (uniform.value == id) {
        return &uniform;
      }
    }
    return nullptr;
  }
};

}  // namespace tgfx
