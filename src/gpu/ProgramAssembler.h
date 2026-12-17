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

#include <string>
#include "gpu/ir/ProgramIR.h"
#include "gpu/printers/TextDialect.h"

namespace tgfx {

/**
 * The first half of the text route: pulls the operator sources the program calls and prints both
 * stage bodies. The dialect decides which stage embeds the library and how the bodies read; the
 * backend owns only the stage shells and the module/pipeline creation.
 */
/**
 * The operator notes a dumped shader leads with: one "// op <name> -> <symbol> (<.inc>)" line per
 * linked operator the program calls, so a dumped shader points at the file to read without the
 * manifest at hand. Empty when the program links no operator.
 */
std::string CollectOperatorNotes(const ProgramIR& ir);

class ProgramAssembler {
 public:
  /**
   * Assembles both stage bodies and the library texts. The text carries the operator sources in
   * the dialect's language, split by the stage each operator declares: the vertex shell may not
   * carry the fragment operators' bodies, since those may read fragment-only builtins. Returns
   * false when a called operator is missing from the bundle or the bodies cannot be printed.
   * @param vertexBody The printed vertex statements, without an entry point.
   * @param fragmentBody The printed fragment statements, without an entry point.
   * @param functions The fragment-stage operator library text the fragment shell embeds.
   * @param vertexFunctions The vertex-stage operator text the vertex shell embeds. A dialect
   *        that embeds one library in both shells appends its share to functions instead.
   */
  bool assemble(const ProgramIR& ir, const TextDialect& dialect, std::string* vertexBody,
                std::string* fragmentBody, std::string* functions, std::string* vertexFunctions);

  /**
   * Assembles one stage of a program that carries it. The runtime GLSL front end builds one
   * program per stage, so its text comes from here rather than from the two-stage entry.
   * @param ir        The program; the other stage may be empty.
   * @param dialect   The language's spelling hooks.
   * @param stage     The stage to print.
   * @param body      Receives the printed statements, without an entry point.
   * @param functions Receives the operator library text that stage embeds.
   * @return Whether the stage was assembled.
   */
  bool assembleStage(const ProgramIR& ir, const TextDialect& dialect, ShaderStage stage,
                     std::string* body, std::string* functions);
};
}  // namespace tgfx
