////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
////////////////////////////////////////////////////////////////////////////////////////////////

#include "HLSLProgramBuilder.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "core/utils/Log.h"
#include "gpu/ProgramAssembler.h"
#include "gpu/ShaderBindingLayout.h"
#include "gpu/hlsl/HLSLPrinter.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "tgfx/gpu/GPU.h"

// <windows.h> (pulled in by the D3D12 headers this backend compiles against) defines `interface`
// as a macro expanding to `struct`, while InterfaceIR's member carries that name.
#ifdef interface
#undef interface
#endif

namespace tgfx {

std::shared_ptr<Program> HLSLProgramBuilder::Create(Context* context,
                                                    const ProgramInfo* programInfo) {
  HLSLProgramBuilder builder(context, programInfo);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  return builder.finalize();
}

HLSLProgramBuilder::HLSLProgramBuilder(Context* context, const ProgramInfo* programInfo)
    : ProgramBuilder(context, programInfo), _varyingHandler(this), _uniformHandler(this),
      _vertexBuilder(this), _fragBuilder(this) {
  _vertexBuilder.setLibraryLanguage(ShaderLibraryLanguage::HLSL);
  _fragBuilder.setLibraryLanguage(ShaderLibraryLanguage::HLSL);
}

bool HLSLProgramBuilder::checkSamplerCounts() {
  auto shaderCaps = context->shaderCaps();
  if (numFragmentSamplers > shaderCaps->maxFragmentSamplers) {
    LOGE("HLSLProgramBuilder: the program would use too many fragment samplers.");
    return false;
  }
  return true;
}

std::shared_ptr<Program> HLSLProgramBuilder::finalize() {
  fragmentShaderBuilder()->declareCustomOutputColor();
  ProgramAssembler assembler(this);
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string libraryText = {};
  if (!assembler.assemble(HLSL_Language, &vertexBody, &fragmentBody, &libraryText)) {
    return nullptr;
  }
  if (!WritesVertexPosition(programIRBuilder().IR())) {
    LOGE("HLSLProgramBuilder: the vertex stage never writes the clip-space position");
    return nullptr;
  }
  _vertexBuilder.setCodeText(vertexBody);
  _fragBuilder.setCodeText(fragmentBody);
  const auto& ir = programIRBuilder().IR();
  const auto vertexText = HLSLPrinter::PrintStage(*this, ShaderStage::Vertex, ir.interface,
                                                  _vertexBuilder);
  const auto fragmentText = HLSLPrinter::PrintStage(*this, ShaderStage::Fragment, ir.interface,
                                                    _fragBuilder);
  // Diagnostic dump of the emitted stage texts (TGFX_DUMP_PROGRAM=dir): the HLSL route's shader is
  // otherwise only visible to D3DCompile.
  if (const char* dumpDir = std::getenv("TGFX_DUMP_PROGRAM")) {
    static std::atomic<int> dumpIndex{0};
    const int index = dumpIndex.fetch_add(1);
    const std::string base = std::string(dumpDir) + "/hlsl_program_" + std::to_string(index);
    if (auto* file = fopen((base + ".vert").c_str(), "wb")) {
      fwrite(vertexText.data(), 1, vertexText.size(), file);
      fclose(file);
    }
    if (auto* file = fopen((base + ".frag").c_str(), "wb")) {
      fwrite(fragmentText.data(), 1, fragmentText.size(), file);
      fclose(file);
    }
  }
  ModuleTraits traits = {};
  traits.format = ShaderCodeFormat::HLSL;
  traits.uniformSlots[0] = VERTEX_UBO_BINDING_POINT;
  traits.uniformSlots[1] = FRAGMENT_UBO_BINDING_POINT;
  auto modules = makeStageModules(vertexText, fragmentText, traits);
  if (modules.first == nullptr || modules.second == nullptr) {
    return nullptr;
  }
  // Direct3D matches the vertex inputs by semantic index, which is the dense location order the
  // shared descriptor carries for the location-based backends.
  auto descriptor = fillPipelineDescriptor(std::move(modules.first), std::move(modules.second),
                                           AttributeBinding::ByLocation, nullptr);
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
