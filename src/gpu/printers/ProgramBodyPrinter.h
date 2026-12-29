/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied.  see the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include "gpu/ir/ProgramIR.h"
#include "gpu/printers/TextDialect.h"

namespace tgfx {
struct ProgramNames;

/// Prints the body of each stage from the program.
///
/// The printer makes every decision in one place: which values become locals, where each one is
/// declared, and what every local is called. It walks a stage's node list once to learn how often
/// each value is read and whether it depends on a region value, then walks the list once more and
/// writes it. A value that prints in place never needs a name; a value that becomes a local is
/// declared where its node stands, which is ahead of every read of it.
class ProgramBodyPrinter {
 public:
  /// Writes both stage bodies.
  /// @param program      The program to print.
  /// @param dialect      The language's spelling hooks.
  /// @param vertexBody   Receives the vertex statements, without an entry point.
  /// @param fragmentBody Receives the fragment statements, without an entry point.
  /// @param error        Receives the reason a stage cannot be printed; the caller writes it to
  ///                     the log, so one failed build reports one line.
  /// @return Whether both bodies were printed.
  static bool Print(const ProgramIR& program, const TextDialect& dialect, std::string* vertexBody,
                    std::string* fragmentBody, std::string* error);
  /// Retain the resolved declarations for the shells of this program.
  static bool Print(const ProgramIR& program, const TextDialect& dialect, ProgramNames& names,
                    std::string* vertexBody, std::string* fragmentBody, std::string* error);
};

}  // namespace tgfx
