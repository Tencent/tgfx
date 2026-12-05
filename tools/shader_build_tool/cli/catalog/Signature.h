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

#include <string>
#include <utility>
#include <vector>

namespace tgfx {

/// The parameters of the function's signature, in order, as (type, name).
std::vector<std::pair<std::string, std::string>> SignatureParams(const std::string& source,
                                                                const std::string& name);

/// The GLSL return type of the annotated function, precision qualifiers dropped. Empty when the
/// signature before the opening parenthesis carries no type token.
std::string ReturnTypeOf(const std::string& source, const std::string& name);

/// One dummy value for a parameter type; a sampler parameter takes a module-level uniform instead
/// of a literal. The catalog is pure GLSL arithmetic over scalars and vectors, so the table is
/// closed and an unknown type fails the build.
bool DummyCallArgument(const std::string& typeWithMarker, const std::string& name,
                       std::vector<std::string>* samplerNames, std::vector<std::string>* locals,
                       std::string* argument, std::string* error);

}  // namespace tgfx
