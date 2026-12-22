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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstdint>
#include "GeneratedOperatorIDs.h"
#include "gpu/SLType.h"

namespace tgfx {

struct OperatorParam {
  SLType type = SLType::Void;
  bool uniform = false;
};

/// A borrowed slice of the generated parameter table, in call order.
struct OperatorParams {
  const OperatorParam* data = nullptr;
  size_t count = 0;
  constexpr const OperatorParam* begin() const {
    return data;
  }
  constexpr const OperatorParam* end() const {
    return data + count;
  }
  constexpr size_t size() const {
    return count;
  }
  constexpr const OperatorParam& operator[](size_t i) const {
    return data[i];
  }
};

/// The stage an operator's body may be called from.
enum class OperatorStage : uint8_t {
  Vertex,
  Fragment,
};

struct OperatorDesc {
  OperatorID id = INVALID_OPERATOR_ID;
  const char* debugName = nullptr;
  const char* linkSymbol = nullptr;
  SLType returnType = SLType::Void;
  OperatorParams params = {};
  const char* sourcePath = nullptr;
  size_t sourceLine = 0;
  /// The stage the operator's body may be called from. A vertex-stage operator's body travels to
  /// the vertex shell alone and a fragment-stage operator's to the fragment shell alone, so a call
  /// from the other stage would name a function the shader does not carry.
  OperatorStage stage = OperatorStage::Fragment;
  bool requiresUniformExecution = false;
  bool resultMayVary = false;
};

/// Returns the manifest entry for an operator, or null when the id is unknown.
const OperatorDesc* FindOperator(OperatorID id);

/// Iterates the manifest without exposing its storage. The runtime Vulkan program builder walks
/// this list to pair every operator id with the module the shader library bundle carries for it.
size_t OperatorCount();
const OperatorDesc* OperatorAt(size_t index);

}  // namespace tgfx
