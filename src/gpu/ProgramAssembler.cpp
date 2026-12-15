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
#include <set>
#include <string_view>
#include <vector>
#include "core/utils/Log.h"
#include "gpu/ShaderDump.h"
#include "gpu/ir/OperatorManifest.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

// One self-describing line per operator the program calls: which .inc the body came from, so a
// dumped shader reads without the manifest at hand.
std::string DescribeOperatorLine(const OperatorDesc* desc) {
  std::string line = std::string(desc->debugName) + " -> " + desc->glslSymbol + " (";
  if (!desc->includes.empty() && desc->includes.front() != nullptr) {
    line += desc->includes.front();
  }
  line += ")";
  return line;
}

}  // namespace

std::string CollectOperatorNotes(const ProgramIR& ir) {
  // The set is keyed by the symbol's text, never by the pointer: two spellings of one name may
  // sit at different addresses, and a pointer-keyed set would note the operator twice.
  std::set<std::string_view> noted = {};
  std::string notes = {};
  for (const auto& expr : ir.exprs) {
    const auto* call = ExprData<CallData>(expr);
    if (call == nullptr) {
      continue;
    }
    const auto* desc = FindOperator(call->op);
    if (desc == nullptr || desc->glslSymbol == nullptr || desc->includes.empty()) {
      continue;
    }
    if (noted.insert(desc->glslSymbol).second) {
      notes += "// op ";
      notes += DescribeOperatorLine(desc);
      notes += "\n";
    }
  }
  return notes;
}

bool ProgramAssembler::assemble(const ProgramIR& ir, const TextDialect& dialect,
                                std::string* vertexBody, std::string* fragmentBody,
                                std::string* functions, std::string* vertexFunctions) {
  // Each shell owns its own de-duplication: the same helper may be needed by both stages, and its
  // text has to appear in both modules.
  std::set<std::string> emittedFunctions = {};
  std::set<std::string> emittedVertexFunctions = {};
  if (dialect.needsSupportPrelude) {
    // The prelude carries the diagnostic directive the shell's own textureSample needs, so both
    // shells take it even when a shell embeds no operator.
    if (!ShaderLibraryBundle::Get().appendFunction(dialect.language, "__wgsl_support__",
                                                   &emittedFunctions, functions) ||
        !ShaderLibraryBundle::Get().appendFunction(dialect.language, "__wgsl_support__",
                                                   &emittedVertexFunctions, vertexFunctions)) {
      LOGE("ProgramAssembler: the WGSL section carries no support prelude");
      return false;
    }
  }
  for (const auto& expr : ir.exprs) {
    const char* symbol = nullptr;
    bool vertexStage = false;
    const auto* sample = ExprData<SampleData>(expr);
    if (sample != nullptr) {
      if (!dialect.supportsRectOrExternalSampler) {
        // The language spells a 2D read only. An external or rect sampler has no spelling in it,
        // and reading it as a 2D texture would silently sample the wrong data, so the program
        // fails instead of drawing with wrong pixels.
        const auto samplerType = sample->samplerType;
        if (samplerType == SLType::TextureExternalSampler ||
            samplerType == SLType::Texture2DRectSampler) {
          LOGE("ProgramAssembler: the %u language cannot sample a %s texture",
               static_cast<unsigned>(dialect.language),
               samplerType == SLType::TextureExternalSampler ? "external" : "rect");
          return false;
        }
      }
      // The read is the language's own builtin: the IR node carries the sampler and the coordinate,
      // so no catalog function is linked for it.
      continue;
    } else {
      const auto* call = ExprData<CallData>(expr);
      if (call == nullptr) {
        continue;
      }
      const auto* desc = FindOperator(call->op);
      if (desc == nullptr) {
        LOGE("ProgramAssembler: the operator %u has no manifest entry",
             static_cast<unsigned>(call->op));
        return false;
      }
      // An operator without module sources is emitted inline by the printers; only a linked one
      // carries library text this assembler has to pull in.
      if (desc->glslSymbol == nullptr || desc->includes.empty()) {
        continue;
      }
      symbol = desc->glslSymbol;
      vertexStage = desc->stage == OperatorStage::Vertex;
    }
    if (symbol == nullptr) {
      continue;
    }
    // The body comes from the section of the target language: a Metal or Direct3D shader must
    // never carry the GLSL text the bundle also stores.
    std::string functionText = {};
    std::string* target = vertexStage ? vertexFunctions : functions;
    std::set<std::string>* emitted = vertexStage ? &emittedVertexFunctions : &emittedFunctions;
    if (!ShaderLibraryBundle::Get().appendFunction(dialect.language, symbol, emitted,
                                                   &functionText)) {
      LOGE("ProgramAssembler: the %u section is missing '%s'",
           static_cast<unsigned>(dialect.language), symbol);
      return false;
    }
    if (!functionText.empty()) {
      // A shared library goes to both shells; otherwise the vertex stage's operators travel to the
      // vertex shell alone and everything else to the fragment shell.
      if (!target->empty()) {
        target->append("\n");
      }
      target->append(functionText);
    }
  }
  if (!ProgramBodyPrinter::Print(ir, dialect, vertexBody, fragmentBody)) {
    LOGE("ProgramAssembler: the stage bodies cannot be printed from the IR");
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
