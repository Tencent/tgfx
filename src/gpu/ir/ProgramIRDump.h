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

/// A stable textual form of one program: the interface, then every value, expression and statement
/// in declaration order. Two builds of the same draw produce byte-identical text, so a refactor
/// that must not change the node sequence can diff it. The text is a diagnostic, never an input.
std::string DumpProgramIR(const ProgramIR& program);

/// Returns the dump directory named by TGFX_DUMP_IR_DIR, or null when the IR dump is off (the
/// default). The environment is read once so the enabled state stays stable per process.
const char* ProgramIRDumpDirectory();

/// Writes the program into the dump directory under a name derived from the text's own hash, so
/// two runs that build the same programs leave the same file set and `diff -r` compares them
/// directly. Does nothing when the dump is off; a write failure logs and continues, because
/// diagnostics must never fail the render.
void DumpProgramIRToDirectory(const ProgramIR& program);

}  // namespace tgfx
