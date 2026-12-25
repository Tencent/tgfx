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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include "gpu/ir/ProgramIR.h"
#include "gpu/printers/TextDialect.h"

namespace tgfx {
struct StageDeclarations;

/// The text pieces every stage shell shares, each written once for all languages:
///
///   stage shell
///   |- prelude and support                (language specific)
///   |- uniform block / struct / cbuffer    (language specific)
///   |- library functions                  (dialect decides the stage)
///   |- interface declarations             (language specific: globals or structs)
///   |- entry point
///   |    |- AppendAttributeLocals         attributes  -> plain locals
///   |    |- uniform locals                (language specific)
///   |    |- AppendInputVaryingLocals      varyings in  -> plain locals      (fragment)
///   |    |- AppendZeroVaryingLocals       varyings out -> plain locals      (vertex)
///   |    |- body
///   |    |- AppendVaryingStores           locals -> output struct           (vertex)
///   |- epilogue and closing brace
///
/// Every function appends to one buffer; none builds an intermediate string.
namespace StageText {

/// Appends a non-empty section followed by a blank line.
void AppendSection(std::string* out, std::string_view section);

/// Appends the parts in order.
void AppendParts(std::string* out, std::initializer_list<std::string_view> parts);

/// Reject an incomplete target mapping before writing any source.
bool CanDeclare(const TextDialect& dialect, const StageDeclarations& declarations);

/// Appends one local per vertex attribute, copied from the stage input `inputName`.
void AppendAttributeLocals(std::string* out, const TextDialect& dialect,
                           const std::vector<AttributeIR>& attributes, const char* inputName);

/// Appends one local per varying, copied from the stage input `inputName`.
void AppendInputVaryingLocals(std::string* out, const TextDialect& dialect,
                              const std::vector<VaryingIR>& varyings, const char* inputName);

/// Appends one zeroed local per varying the vertex stage writes.
void AppendZeroVaryingLocals(std::string* out, const TextDialect& dialect,
                             const std::vector<VaryingIR>& varyings);

/// Appends one store per varying, from the local into the stage output `outputName`.
void AppendVaryingStores(std::string* out, const TextDialect& dialect,
                         const std::vector<VaryingIR>& varyings, const char* outputName);

}  // namespace StageText
}  // namespace tgfx
