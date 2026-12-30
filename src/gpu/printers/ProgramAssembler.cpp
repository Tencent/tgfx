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

#include "ProgramAssembler.h"
#include "core/utils/Log.h"
#include "gpu/ShaderDump.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {

bool ProgramAssembler::assemble(const ProgramIR& ir, const TextDialect& dialect,
                                std::string* vertexBody, std::string* fragmentBody,
                                std::string* functions, std::string* vertexFunctions) {
  const auto& bundle = ShaderLibraryBundle::Get();
  vertexPreamble.clear();
  fragmentPreamble.clear();
  if (dialect.language == ShaderLibraryLanguage::MSL) {
    for (const auto& uniform : ir.interface.uniforms) {
      if (uniform.count <= 1) {
        continue;
      }
      auto& preamble = uniform.stage == ShaderStage::Vertex ? vertexPreamble : fragmentPreamble;
      if (preamble.empty() && !bundle.appendMslArraySupport(&preamble)) {
        LOGE("ProgramAssembler: missing MSL array support");
        return false;
      }
    }
  }
  const auto originalSize = vertexFunctions->size();
  const auto fragmentSize = functions->size();
  if (!bundle.appendStage(dialect.language, ir.vertex, vertexFunctions) ||
      !bundle.appendStage(dialect.language, ir.fragment, functions)) {
    vertexFunctions->resize(originalSize);
    LOGE("ProgramAssembler: invalid operator reference for language %u",
         static_cast<unsigned>(dialect.language));
    return false;
  }
  const auto vertexStart = vertexBody->size();
  const auto fragmentStart = fragmentBody->size();
  std::string printError = {};
  if (!ProgramBodyPrinter::Print(ir, dialect, names, vertexBody, fragmentBody, &printError)) {
    vertexFunctions->resize(originalSize);
    vertexBody->resize(vertexStart);
    fragmentBody->resize(fragmentStart);
    functions->resize(fragmentSize);
    LOGE("ProgramAssembler: %s", printError.c_str());
    return false;
  }
  ShaderDump::PrependOperatorNotes(ir, fragmentBody);
  return true;
}
}  // namespace tgfx
