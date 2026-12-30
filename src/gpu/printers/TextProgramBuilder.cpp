/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "core/utils/Log.h"
#include "gpu/Program.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderDump.h"
#include "gpu/printers/ProgramAssembler.h"

namespace tgfx {

bool ProgramBuilder::hasUniformBlock(ShaderStage stage) const {
  for (const auto& block : programIR.IR().interface.uniformBlocks) {
    if (block.stage == stage) {
      return true;
    }
  }
  return false;
}

static const char* UniformBlockNameOf(ShaderStage stage) {
  return stage == ShaderStage::Vertex ? VertexUniformBlockName : FragmentUniformBlockName;
}

std::shared_ptr<Program> ProgramBuilder::buildTextProgram(const TextDialect& dialect,
                                                          StageShellPrinter printShell) {
  ProgramAssembler assembler;
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string functions = {};
  std::string vertexFunctions = {};
  if (!assembler.assemble(programIR.IR(), dialect, &vertexBody, &fragmentBody, &functions,
                          &vertexFunctions)) {
    return nullptr;
  }
  if (!programIR.IR().vertex.hasStorePosition) {
    LOGE("ProgramBuilder: the vertex stage never writes the clip-space position");
    return nullptr;
  }
  const bool readsDestinationColor = programIR.IR().fragment.readsDestinationColor;
  const std::string* bodies[2] = {&vertexBody, &fragmentBody};
  std::shared_ptr<ShaderModule> modules[2];
  for (size_t index = 0; index < 2; ++index) {
    const auto stage = index == 0 ? ShaderStage::Vertex : ShaderStage::Fragment;
    StageShellInputs inputs = {};
    inputs.stage = stage;
    inputs.names = &assembler.stageNames(stage);
    inputs.preamble = assembler.stagePreamble(stage);
    inputs.interface = &programIR.IR().interface;
    inputs.body = *bodies[index];
    inputs.readsDestinationColor = index != 0 && readsDestinationColor;
    // The vertex shell carries the vertex-stage operators alone, since the fragment ones may read
    // fragment-only builtins.
    inputs.functions = index == 0 ? vertexFunctions : functions;
    inputs.caps = context->shaderCaps();
    ShaderModuleDescriptor module = {};
    module.stage = stage;
    module.format = dialect.format;
    module.code = printShell(dialect, inputs);
    if (module.code.empty()) {
      LOGE("ProgramBuilder: the %s stage shell cannot be printed",
           stage == ShaderStage::Vertex ? "vertex" : "fragment");
      return nullptr;
    }
    const int slot = dialect.uniformSlots[index];
    if (slot >= 0 && hasUniformBlock(stage)) {
      module.uniformSlots[UniformBlockNameOf(stage)] = static_cast<unsigned>(slot);
    }
    DumpIdentityScope identityScope(dumpIdentity.get());
    modules[index] = context->gpu()->createShaderModule(module);
    if (modules[index] == nullptr) {
      return nullptr;
    }
  }
  auto descriptor = fillPipelineDescriptor(std::move(modules[0]), std::move(modules[1]),
                                           dialect.attributeBinding);
  auto vertexUniformData = makeUniformData(ShaderStage::Vertex);
  auto fragmentUniformData = makeUniformData(ShaderStage::Fragment);
  auto pipeline = context->gpu()->createRenderPipeline(descriptor);
  if (pipeline == nullptr) {
    return nullptr;
  }
  return std::make_shared<Program>(std::move(pipeline), std::move(vertexUniformData),
                                   std::move(fragmentUniformData));
}

}  // namespace tgfx
