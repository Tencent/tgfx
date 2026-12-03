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

#include "GLSLProgramBuilder.h"
#include <set>
#include <string>
#include "GLSLPrinter.h"
#include "core/utils/Log.h"
#include "gpu/ProgramAssembler.h"
#include "gpu/ShaderBindingLayout.h"
#include "gpu/ShaderDump.h"
#include "gpu/UniformData.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "tgfx/gpu/GPU.h"
#if defined(TGFX_USE_VULKAN)
#include "gpu/vulkan/VulkanProgramBuilder.h"
#endif
#if defined(TGFX_USE_METAL)
#include "gpu/metal/MetalProgramBuilder.h"
#endif
#if defined(TGFX_USE_WEBGPU)
#include "gpu/webgpu/WebGPUProgramBuilder.h"
#endif
#if defined(TGFX_USE_D3D12)
#include "gpu/hlsl/HLSLProgramBuilder.h"
#endif
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

/// FNV-1a over one stage's printed source. The Debug program-key audit uses the digest of the
/// whole program's source to prove that two draws sharing one cache key really emit the same
/// shader; Release never reads it.
uint64_t HashSource(uint64_t seed, const std::string& text) {
  for (const char raw : text) {
    seed ^= static_cast<unsigned char>(raw);
    seed *= 0x00000100000001B3ULL;
  }
  return seed;
}

/// The bundle must carry the backend's language section before the first program build. A failure
/// is logged with a rebuild hint and skips the draw instead of terminating the process; the
/// per-operator SPIR-V modules are checked where an operator is actually linked.
bool ValidateShaderLibrary(Context* context) {
  if (context == nullptr) {
    return true;
  }
  switch (context->backend()) {
    case Backend::Vulkan:
      return ShaderLibraryBundle::ValidateForBackend(ShaderLibraryLanguage::SPIRV, "Vulkan");
    case Backend::Metal:
      return ShaderLibraryBundle::ValidateForBackend(ShaderLibraryLanguage::MSL, "Metal");
    case Backend::WebGPU:
      return ShaderLibraryBundle::ValidateForBackend(ShaderLibraryLanguage::WGSL, "WebGPU");
    case Backend::D3D12:
      return ShaderLibraryBundle::ValidateForBackend(ShaderLibraryLanguage::HLSL, "D3D12");
    default:
      return ShaderLibraryBundle::ValidateForBackend(ShaderLibraryLanguage::GLSL, "OpenGL");
  }
}

}  // namespace
std::shared_ptr<Program> ProgramBuilder::CreateProgram(Context* context,
                                                       const ProgramInfo* programInfo) {
  if (!ValidateShaderLibrary(context)) {
    return nullptr;
  }
#if defined(TGFX_USE_VULKAN)
  if (context != nullptr && context->backend() == Backend::Vulkan) {
    return VulkanProgramBuilder::Create(context, programInfo);
  }
#endif
#if defined(TGFX_USE_METAL)
  if (context != nullptr && context->backend() == Backend::Metal) {
    return MetalProgramBuilder::Create(context, programInfo);
  }
#endif
#if defined(TGFX_USE_WEBGPU)
  if (context != nullptr && context->backend() == Backend::WebGPU) {
    return WebGPUProgramBuilder::Create(context, programInfo);
  }
#endif
#if defined(TGFX_USE_D3D12)
  if (context != nullptr && context->backend() == Backend::D3D12) {
    // Direct3D compiles HLSL, not GLSL: the builder below would hand the backend a language it
    // rejects at module creation, and this backend has no GLSL fallback by design.
    return HLSLProgramBuilder::Create(context, programInfo);
  }
#endif
  GLSLProgramBuilder builder(context, programInfo);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  return builder.finalize();
}

GLSLProgramBuilder::GLSLProgramBuilder(Context* context, const ProgramInfo* programInfo)
    : ProgramBuilder(context, programInfo), _varyingHandler(this), _vertexBuilder(this),
      _fragBuilder(this) {
}

std::shared_ptr<Program> GLSLProgramBuilder::finalize() {
  // The destination-color fetch rides the fragment output itself: when the IR reads it and the
  // device's GL extension supports fetching through the output variable, declaring the output
  // inout (declareCustomOutputColor below) and the extension together makes the read return the
  // previous fragment's color. Without the extension the dst copy covers the read instead.
  auto shaderCaps = getContext()->shaderCaps();
  if (ReadsDestinationColor(programIRBuilder().IR()) && shaderCaps->frameBufferFetchSupport &&
      !shaderCaps->frameBufferFetchUsesSubpassInput &&
      !shaderCaps->frameBufferFetchExtensionString.empty()) {
    fragmentShaderBuilder()->enableFramebufferFetch(shaderCaps->frameBufferFetchExtensionString);
  }
  fragmentShaderBuilder()->declareCustomOutputColor();
  ProgramAssembler assembler(this);
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string libraryText = {};
  if (!assembler.assemble(GLSL_Language, &vertexBody, &fragmentBody, &libraryText)) {
    return nullptr;
  }
  // A varying the fragment body reads must be written by the printed vertex body, or the link
  // stage rejects the program. The comparison runs on value ids: the names only print.
  {
    const auto& program = programIRBuilder().IR();
    std::set<ValueID> writtenVaryings = {};
    for (const auto& statement : program.statements) {
      if (statement.stage != ShaderStage::Vertex) {
        continue;
      }
      if (statement.kind == IRStatementKind::StoreVarying) {
        writtenVaryings.insert(statement.dst.base);
      }
    }
    std::set<ValueID> readValues = {};
    for (const auto& statement : program.statements) {
      if (statement.src < program.values.size()) {
        readValues.insert(statement.src);
      }
      if (statement.dst.base < program.values.size()) {
        readValues.insert(statement.dst.base);
      }
    }
    for (const auto& expr : program.exprs) {
      for (const auto arg : ExprArgs(expr)) {
        if (arg < program.values.size()) {
          readValues.insert(arg);
        }
      }
    }
    for (const auto id : readValues) {
      if (program.values[id].kind == IRValueKind::Varying && writtenVaryings.count(id) == 0) {
        LOGE("GLSLProgramBuilder: the varying '%s' has no vertex-side IR writer",
             program.values[id].debugName.c_str());
        return nullptr;
      }
    }
  }
  _vertexBuilder.setCodeText(vertexBody);
  _fragBuilder.setCodeText(fragmentBody);
  const auto vertexText = GLSLPrinter::PrintStage(
      *this, ShaderStage::Vertex, programIRBuilder().IR().interface, _vertexBuilder);
  const auto fragmentText = GLSLPrinter::PrintStage(
      *this, ShaderStage::Fragment, programIRBuilder().IR().interface, _fragBuilder);
  DumpShaderStage("opengl", ShaderStage::Vertex, "glsl", vertexText);
  DumpShaderStage("opengl", ShaderStage::Fragment, "glsl", fragmentText);
  auto modules = makeStageModules(vertexText, fragmentText, {ShaderCodeFormat::GLSL, {-1, -1}});
  if (modules.first == nullptr || modules.second == nullptr) {
    return nullptr;
  }
  auto descriptor = fillPipelineDescriptor(std::move(modules.first), std::move(modules.second),
                                           AttributeBinding::ByName, nullptr);
  auto vertexUniformData = makeUniformData(ShaderStage::Vertex);
  auto fragmentUniformData = makeUniformData(ShaderStage::Fragment);
  auto pipeline = context->gpu()->createRenderPipeline(descriptor);
  if (pipeline == nullptr) {
    return nullptr;
  }
  const auto sourceDigest = HashSource(HashSource(0xCBF29CE484222325ULL, vertexText), fragmentText);
  return std::make_shared<Program>(std::move(pipeline), std::move(vertexUniformData),
                                   std::move(fragmentUniformData), sourceDigest);
}

bool GLSLProgramBuilder::checkSamplerCounts() {
  auto shaderCaps = context->shaderCaps();
  if (numFragmentSamplers > shaderCaps->maxFragmentSamplers) {
    LOGE("Program would use too many fragment samplers.");
    return false;
  }
  return true;
}
}  // namespace tgfx
