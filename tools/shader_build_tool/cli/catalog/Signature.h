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

namespace tgfx {

/// One parameter of a parsed signature. The parser only reads the spelling: the base type with
/// the precision and direction qualifiers and the array suffix removed, the name, the array length
/// and whether the parameter is written back.
struct ParsedParam {
  std::string type = {};
  std::string name = {};
  uint32_t arrayCount = 0;
  bool isOutput = false;
};

struct ParsedSignature {
  std::string returnType = {};
  std::vector<ParsedParam> params = {};
};

/// Reads one function signature: the return type and the parameter list, in order. The parse is
/// deliberately permissive — a helper may take a bool or a struct return the operator ABI cannot
/// carry — so the callers that need a narrower set of types check it themselves.
bool ParseSignature(const std::string& source, const std::string& name, ParsedSignature* signature,
                    std::string* error);

/// One dummy value for a parsed parameter; a sampler parameter takes a module-level uniform instead
/// of a literal. The catalog is pure GLSL arithmetic over scalars and vectors, so the table is
/// closed and an unknown type fails the build.
bool DummyCallArgument(const ParsedParam& param, std::vector<std::string>* samplerNames,
                       std::vector<std::string>* locals, std::string* argument, std::string* error);

}  // namespace tgfx
