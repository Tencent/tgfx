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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "ProgramAssembler.h"
#include <set>
#include <vector>
#include "GeneratedOperators.h"
#include "ProgramBuilder.h"
#include "core/utils/Log.h"
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/ir/OperatorManifest.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

/// One self-describing line per operator the program calls: which .inc the body came from, so a
/// dumped shader reads without the manifest at hand.
std::string DescribeOperatorLine(const OperatorDesc* desc) {
  std::string line = std::string(desc->debugName) + " -> " + desc->glslSymbol + " (";
  if (!desc->includes.empty() && desc->includes.front() != nullptr) {
    line += desc->includes.front();
  }
  line += ")";
  return line;
}

}  // namespace

ProgramAssembler::ProgramAssembler(ProgramBuilder* builder) : builder(builder) {
}

bool ProgramAssembler::assemble(const LanguageTraits& traits, std::string* vertexBody,
                                std::string* fragmentBody, std::string* libraryText) {
  builder->finalizeShaders();
  auto& ir = builder->programIRBuilder().IR();
  // The builder's exit validated this IR; re-running the whole check per assembly pass only costs
  // build time (the two backends that assemble twice would validate twice per program).
  // Names become print-only here: one pass rewrites every renameable value name so that a printed
  // reference and a printed definition can only match when they are the same value.
  ProgramBodyPrinter::Uniquify(ir);
  std::set<std::string> emittedFunctions = {};
  std::set<std::string> fragmentEmitted = {};
  std::set<const char*> notedOperators = {};
  std::vector<std::string> operatorNotes = {};
  const bool libraryTraits = traits.language == ShaderLibraryLanguage::WGSL;
  if (libraryTraits) {
    if (!ShaderLibraryBundle::Get().appendFunction(ShaderLibraryLanguage::WGSL, "__wgsl_support__",
                                                   &emittedFunctions, libraryText)) {
      LOGE("ProgramAssembler: the WGSL section carries no support prelude");
      return false;
    }
  }
  for (const auto& expr : ir.exprs) {
    const char* symbol = nullptr;
    if (expr.kind == IRExprKind::TextureSample) {
      if (libraryTraits) {
        // The WGSL section carries one reader for 2D textures only. An external or rect sampler
        // has no WGSL spelling in this backend, and reading it as a 2D texture would silently
        // sample the wrong data, so the program fails instead of drawing with wrong pixels.
        const auto* sample = ExprData<SampleData>(expr);
        const auto samplerType = sample != nullptr ? sample->samplerType : SLType::Void;
        if (samplerType == SLType::TextureExternalSampler ||
            samplerType == SLType::Texture2DRectSampler) {
          LOGE("ProgramAssembler: the WGSL backend cannot sample a %s texture",
               samplerType == SLType::TextureExternalSampler ? "external" : "rect");
          return false;
        }
        symbol = "tgfxTextureSample";
      } else {
        symbol = "tgfxTextureSample";
        const auto* sample = ExprData<SampleData>(expr);
        if (sample == nullptr) {
          continue;
        }
        if (sample->samplerType == SLType::Texture2DRectSampler) {
          symbol = "tgfxTextureSampleRect";
        } else if (sample->samplerType == SLType::TextureExternalSampler) {
          symbol = "tgfxTextureSampleExternal";
        }
      }
    } else if (expr.kind == IRExprKind::Call) {
      const auto* call = ExprData<CallData>(expr);
      if (call == nullptr) {
        continue;
      }
      const auto* desc = FindOperator(call->op);
      if (desc == nullptr || desc->glslSymbol == nullptr || desc->includes.empty()) {
        continue;
      }
      symbol = desc->glslSymbol;
      if (notedOperators.insert(symbol).second) {
        operatorNotes.push_back(DescribeOperatorLine(desc));
      }
    }
    if (symbol == nullptr) {
      continue;
    }
    if (libraryTraits) {
      if (!ShaderLibraryBundle::Get().appendFunction(traits.language, symbol, &emittedFunctions,
                                                     libraryText)) {
        LOGE("ProgramAssembler: the %u section is missing '%s'",
             static_cast<unsigned>(traits.language), symbol);
        return false;
      }
    } else {
      // Operators and texture readers belong to the fragment stage: their bodies may read
      // fragment-only builtins, so pulling them into the vertex shader would fail to compile.
      // The body comes from the section of the target language: a Metal or Direct3D shader must
      // never carry the GLSL text the bundle also stores.
      std::string fragmentText = {};
      if (!ShaderLibraryBundle::Get().appendFunction(traits.language, symbol, &fragmentEmitted,
                                                     &fragmentText)) {
        LOGE("ProgramAssembler: the %u section is missing '%s'",
             static_cast<unsigned>(traits.language), symbol);
        return false;
      }
      if (!fragmentText.empty()) {
        builder->fragmentShaderBuilder()->addFunction(fragmentText);
      }
    }
  }
  BodyPrintTraits bodyTraits = ProgramBodyPrinter::GLSLTraits();
  if (traits.language == ShaderLibraryLanguage::MSL) {
    bodyTraits = ProgramBodyPrinter::MSLTraits();
  } else if (traits.language == ShaderLibraryLanguage::HLSL) {
    bodyTraits = ProgramBodyPrinter::HLSLTraits();
  } else if (libraryTraits) {
    bodyTraits = ProgramBodyPrinter::WGSLTraits();
  }
  *vertexBody = ProgramBodyPrinter::PrintVertex(ir, bodyTraits);
  *fragmentBody = ProgramBodyPrinter::PrintFragment(ir, bodyTraits);
  if (vertexBody->empty() || fragmentBody->empty()) {
    LOGE("ProgramAssembler: the stage bodies cannot be printed from the IR");
    return false;
  }
  if (!operatorNotes.empty()) {
    // The notes lead the fragment body: each line names one operator's source .inc and the
    // uniforms its upload feeds, so a dumped shader points at the file to read without the
    // manifest at hand.
    std::string notes = {};
    for (const auto& note : operatorNotes) {
      notes += "// op ";
      notes += note;
      notes += "\n";
    }
    *fragmentBody = notes + *fragmentBody;
  }
  return true;
}
}  // namespace tgfx
