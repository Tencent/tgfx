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
#include <string_view>
#include "gpu/ir/ProgramIR.h"
#include "gpu/printers/StageNames.h"

namespace tgfx {

/**
 * The first half of the text route: pulls the operator sources the program calls and prints both
 * stage bodies. The dialect decides which stage embeds the library and how the bodies read; the
 * backend owns only the stage shells and the module/pipeline creation.
 */
/**
 * The operator notes a dumped shader leads with: one "// op <name> -> <symbol> (<.glsl>)" line per
 * linked operator the program calls, so a dumped shader points at the file to read without the
 * manifest at hand. Empty when the program links no operator.
 */
std::string CollectOperatorNotes(const ProgramIR& ir);

class ProgramAssembler {
 public:
  /// Names used by the body of the last assembled program.
  const StageNames& stageNames(ShaderStage stage) const {
    return stage == ShaderStage::Vertex ? names.vertex : names.fragment;
  }

  /// Types that must precede this stage's uniform block. Valid until the next assembly.
  std::string_view stagePreamble(ShaderStage stage) const {
    return stage == ShaderStage::Vertex ? vertexPreamble : fragmentPreamble;
  }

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

 private:
  ProgramNames names = {};
  std::string vertexPreamble;
  std::string fragmentPreamble;
};
}  // namespace tgfx
