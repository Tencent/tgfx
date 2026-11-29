////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
////////////////////////////////////////////////////////////////////////////////////////////////

#include "WebGPUProgramBuilder.h"
#include <string>
#include "WGSLPrinter.h"
#include "core/utils/Log.h"
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/ProgramAssembler.h"
#include "gpu/ShaderBindingLayout.h"
#include "gpu/ShaderVar.h"
#include "gpu/VertexShaderBuilder.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
namespace {

bool IRWritesPosition(const ProgramIR& program) {
  for (const auto& statement : program.vertexStatements) {
    if (statement.kind == IRStatementKind::StoreOutput &&
        statement.dst.base < program.values.size() &&
        program.values[statement.dst.base].debugName == "gl_Position") {
      return true;
    }
  }
  return false;
}

}  // namespace

std::shared_ptr<Program> WebGPUProgramBuilder::Create(Context* context,
                                                      const ProgramInfo* programInfo) {
  WebGPUProgramBuilder builder(context, programInfo);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  return builder.finalize();
}

WebGPUProgramBuilder::WebGPUProgramBuilder(Context* context, const ProgramInfo* programInfo)
    : ProgramBuilder(context, programInfo), _varyingHandler(this), _uniformHandler(this),
      _vertexBuilder(this), _fragBuilder(this) {
  _vertexBuilder.setLibraryLanguage(ShaderLibraryLanguage::WGSL);
  _fragBuilder.setLibraryLanguage(ShaderLibraryLanguage::WGSL);
}

std::string WebGPUProgramBuilder::getShaderVarDeclarations(const ShaderVar&, ShaderStage) const {
  return "";
}

std::string WebGPUProgramBuilder::getUniformBlockDeclaration(ShaderStage,
                                                             const std::vector<Uniform>&) const {
  return "";
}

std::string WebGPUProgramBuilder::getUniformBlockDeclaration(
    ShaderStage, const std::vector<UniformDesc>&) const {
  return "";
}

bool WebGPUProgramBuilder::checkSamplerCounts() {
  auto shaderCaps = context->shaderCaps();
  if (numFragmentSamplers > shaderCaps->maxFragmentSamplers) {
    LOGE("Program would use too many fragment samplers.");
    return false;
  }
  return true;
}

std::shared_ptr<Program> WebGPUProgramBuilder::finalize() {
  fragmentShaderBuilder()->declareCustomOutputColor();
  ProgramAssembler assembler(this);
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string libraryText = {};
  if (!assembler.assemble(WGSL_Language, &vertexBody, &fragmentBody, &libraryText)) {
    return nullptr;
  }
  if (!IRWritesPosition(programIRBuilder().IR())) {
    LOGE("WebGPUProgramBuilder: the vertex stage never writes the clip-space position");
    return nullptr;
  }

  WgslCallSite callSite = {};
  for (const auto& sampler : programIRBuilder().IR().interface.samplers) {
    callSite.samplerNames.insert(sampler.name);
  }
  auto vertexText = WGSLPrinter::PrintVertex(programIRBuilder().IR().interface, libraryText,
                                             vertexBody, callSite);
  auto fragmentText = WGSLPrinter::PrintFragment(programIRBuilder().IR().interface, libraryText,
                                                 fragmentBody, callSite);

  auto modules = makeStageModules(
      vertexText, fragmentText,
      {ShaderCodeFormat::WGSL, {VERTEX_UBO_BINDING_POINT, FRAGMENT_UBO_BINDING_POINT}});
  if (modules.first == nullptr || modules.second == nullptr) {
    return nullptr;
  }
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
