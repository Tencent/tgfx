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
#include <vector>
#include "core/utils/Log.h"
#include "gpu/ShaderDump.h"
#include "gpu/ir/OperatorManifest.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

// One self-describing line per operator the program calls: which .glsl the body came from, so a
// dumped shader reads without the manifest at hand.
std::string DescribeOperatorLine(const OperatorDesc* desc) {
  std::string line = std::string(desc->debugName) + " -> " + desc->linkSymbol + " (";
  line += desc->sourcePath;
  line += ":" + std::to_string(desc->sourceLine);
  line += ")";
  return line;
}

}  // namespace

std::string CollectOperatorNotes(const ProgramIR& ir) {
  std::vector<uint8_t> noted(OperatorCount());
  std::string notes;
  for (const auto stage : {ShaderStage::Vertex, ShaderStage::Fragment}) {
    const auto& list = ir.Stage(stage);
    for (auto index : list.calls) {
      if (index >= list.nodes.size()) continue;
      const auto id = list.nodes[index].aux;
      if (id < noted.size() && !noted[id]) {
        noted[id] = 1;
        const auto* desc = OperatorAt(id);
        notes += "// op ";
        notes += DescribeOperatorLine(desc);
        notes += "\n";
      }
    }
  }
  return notes;
}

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
  // The notes lead the fragment body, so a dumped shader names the operators it links.
  if (ShaderDump::ShaderDirectory() != nullptr) {
    const std::string notes = CollectOperatorNotes(ir);
    if (!notes.empty()) {
      fragmentBody->insert(0, notes);
    }
  }
  return true;
}
}  // namespace tgfx
