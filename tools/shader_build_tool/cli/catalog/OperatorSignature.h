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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "cli/catalog/CatalogEntry.h"

namespace tgfx {

/// One parameter of a declared operator, derived from the .inc signature. Every parameter is an
/// ordinary function argument: the caller decides at the call site whether the value comes from
/// an IR value, a registered uniform or a baked constant.
struct OperatorParamInfo {
  /// The GLSL type spelled in the signature ("float", "vec4", "mat3", "sampler2D", ...).
  std::string type;
  std::string name;
  /// The array length, zero when the parameter is not an array.
  uint32_t arrayCount = 0;
};

/// One `//@op`-annotated catalog function: the operator the runtime may call directly.
struct OperatorSignature {
  /// The operator name from `//@op <Name>`, Pascal-cased ("Luma").
  std::string opName;
  /// The one-based line the `//@op` annotation sits on, in the operator's own source file.
  size_t opLine = 0;
  /// The GLSL function name the printers spell at the call site.
  std::string functionName;
  /// "vertex" or "fragment".
  std::string stage;
  /// The GLSL return type of the function ("vec4"), mapped to SLType at generation.
  std::string returnType;
  /// The module sources in compile order (the dependency closure, callees before callers), paths
  /// relative to the shader directory — the runtime manifest's includes.
  std::vector<std::string> includes;
  std::vector<OperatorParamInfo> params;
  bool requiresUniformExecution = false;
  bool resultMayVary = false;
};

/// Reads an operator's declared signature into the manifest's parameter table, rejecting the
/// types and array shapes the runtime ABI cannot carry.
bool DeriveOperatorParams(const CatalogEntry& entry, std::string* returnType,
                          std::vector<OperatorParamInfo>* params, std::string* error);

/// Reads every //@op entry of one immutable catalog snapshot into the signature list the operator
/// manifest and the SPIR-V section are generated from.
bool CollectOperatorSignatures(const std::vector<CatalogEntry>& entries,
                               std::vector<OperatorSignature>* signatures, std::string* error);

}  // namespace tgfx
