///////////////////////////////////////////////////////////////////////////////////////////////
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
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/**
 * The operator notes a dumped shader leads with: one "// op <name> -> <symbol> (<.glsl>)" line per
 * linked operator the program calls, so a dumped shader points at the file to read without the
 * manifest at hand. Empty when the program links no operator.
 */
std::string CollectOperatorNotes(const ProgramIR& ir);

/// A stable textual form of one program: the interface, then every value, then each stage's node
/// list in order. Two builds of the same draw produce byte-identical text, so a refactor that must
/// not change the node sequence can diff it. The text is a diagnostic, never an input.
std::string DumpProgramIR(const ProgramIR& program);

}  // namespace tgfx
