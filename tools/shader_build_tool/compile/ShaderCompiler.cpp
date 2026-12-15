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

#include "compile/ShaderCompiler.h"
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
#include <shaderc/shaderc.hpp>
#include <spirv-tools/optimizer.hpp>
#include <spirv_hlsl.hpp>
#include <spirv_msl.hpp>
#include <spirv_parser.hpp>
#endif
#include "compile/WebGPUDialect.h"
#ifdef TGFX_SHADER_TOOL_HAS_TINT
#include "src/tint/lang/spirv/reader/reader.h"
#include "src/tint/lang/wgsl/writer/writer.h"
#endif

namespace tgfx {

#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
std::string PreprocessGLSL(const std::string& source, ShaderStageType stage, std::string* error) {
  shaderc::Compiler compiler;
  shaderc::CompileOptions options;
  auto shaderKind =
      (stage == ShaderStageType::Vertex) ? shaderc_vertex_shader : shaderc_fragment_shader;
  auto preprocessed = compiler.PreprocessGlsl(source, shaderKind, "shader", options);
  if (preprocessed.GetCompilationStatus() != shaderc_compilation_status_success) {
    *error = preprocessed.GetErrorMessage();
    return {};
  }
  std::string result{preprocessed.cbegin(), preprocessed.cend()};
  // The #line directives can sit between a layout qualifier and its declaration, which breaks
  // the line-oriented rewrites that consume this text. Walking the lines drops every directive
  // line while keeping the newline that ends it.
  std::string cleaned = {};
  cleaned.reserve(result.size());
  size_t lineStart = 0;
  while (lineStart < result.size()) {
    const size_t newline = result.find('\n', lineStart);
    const size_t lineEnd = newline == std::string::npos ? result.size() : newline;
    size_t position = lineStart;
    while (position < lineEnd && (result[position] == ' ' || result[position] == '\t')) {
      ++position;
    }
    bool directive = false;
    if (position < lineEnd && result[position] == '#') {
      ++position;
      while (position < lineEnd && (result[position] == ' ' || result[position] == '\t')) {
        ++position;
      }
      directive = result.compare(position, 4, "line") == 0;
    }
    if (!directive) {
      cleaned.append(result, lineStart, lineEnd - lineStart);
    }
    if (newline == std::string::npos) {
      break;
    }
    cleaned += '\n';
    lineStart = newline + 1;
  }
  return cleaned;
}

namespace {

// The SPIR-V environment every translated section is compiled for. SPIRV-Cross takes one target
// version for every language, and the runtime validates the linked Vulkan modules against 1.0, so
// a higher version here would let a translation rely on what that validator rejects.
constexpr auto SPIRV_TARGET_ENV = shaderc_env_version_vulkan_1_0;

// One GLSL to SPIR-V compile with the options every translated section shares: zero optimization
// (the library slices the module by function) and the Vulkan 1.0 target the runtime validates
// against. Returns the words, or an empty vector with the compiler's raw diagnostic.
std::vector<uint32_t> CompileGLSLToSPIRV(const std::string& source, ShaderStageType stage,
                                         const std::string& filename, std::string* diagnostic) {
  shaderc::Compiler compiler;
  shaderc::CompileOptions options;
  options.SetOptimizationLevel(shaderc_optimization_level_zero);
  options.SetTargetEnvironment(shaderc_target_env_vulkan, SPIRV_TARGET_ENV);
  auto shaderKind =
      (stage == ShaderStageType::Vertex) ? shaderc_vertex_shader : shaderc_fragment_shader;
  auto spvResult = compiler.CompileGlslToSpv(source, shaderKind, filename.c_str(), "main", options);
  if (spvResult.GetCompilationStatus() != shaderc_compilation_status_success) {
    *diagnostic = spvResult.GetErrorMessage();
    return {};
  }
  return {spvResult.cbegin(), spvResult.cend()};
}

}  // namespace

std::vector<uint32_t> CompileGLSL(const std::string& source, ShaderStageType stage,
                                  const std::string& shaderName, uint32_t variantIndex,
                                  std::string* error) {
  std::string diagnostic = {};
  auto words = CompileGLSLToSPIRV(
      source, stage, shaderName + "_variant_" + std::to_string(variantIndex), &diagnostic);
  if (words.empty()) {
    *error = "[" + shaderName + " variant " + std::to_string(variantIndex) + "] " + diagnostic;
    return {};
  }
  return words;
}

std::string TranslateToMSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                           std::string* error) {
  // spirv-cross uses C++ exceptions internally for error reporting. This catch block is a
  // necessary boundary isolation to convert third-party exceptions into return values, as
  // TGFX project rules forbid exceptions in our own code.
  try {
    spirv_cross::Parser parser(spirv);
    parser.parse();
    spirv_cross::CompilerMSL mslCompiler(std::move(parser.get_parsed_ir()));

    spirv_cross::CompilerMSL::Options mslOptions;
    mslOptions.set_msl_version(2, 3);
    mslOptions.enable_decoration_binding = true;
    if (stage == ShaderStageType::Fragment) {
      mslOptions.use_framebuffer_fetch_subpasses = true;
    }
    mslCompiler.set_msl_options(mslOptions);

    auto commonOptions = mslCompiler.get_common_options();
    commonOptions.vertex.flip_vert_y = true;
    mslCompiler.set_common_options(commonOptions);

    auto executionModel = (stage == ShaderStageType::Vertex) ? spv::ExecutionModelVertex
                                                             : spv::ExecutionModelFragment;

    // Map SPIR-V resource bindings to MSL buffer/texture/sampler indices.
    // This must match the runtime MetalShaderModule::convertSPIRVToMSL logic:
    // mslBuffer = spvBinding, mslTexture = spvBinding, mslSampler = spvBinding.
    auto uboResources = mslCompiler.get_shader_resources().uniform_buffers;
    for (auto& ubo : uboResources) {
      uint32_t spvBinding = mslCompiler.get_decoration(ubo.id, spv::DecorationBinding);
      uint32_t spvDescSet = mslCompiler.get_decoration(ubo.id, spv::DecorationDescriptorSet);
      spirv_cross::MSLResourceBinding binding = {};
      binding.stage = executionModel;
      binding.desc_set = spvDescSet;
      binding.binding = spvBinding;
      binding.msl_buffer = spvBinding;
      mslCompiler.add_msl_resource_binding(binding);
    }

    auto sampledImages = mslCompiler.get_shader_resources().sampled_images;
    for (auto& image : sampledImages) {
      uint32_t spvBinding = mslCompiler.get_decoration(image.id, spv::DecorationBinding);
      uint32_t spvDescSet = mslCompiler.get_decoration(image.id, spv::DecorationDescriptorSet);
      spirv_cross::MSLResourceBinding binding = {};
      binding.stage = executionModel;
      binding.desc_set = spvDescSet;
      binding.binding = spvBinding;
      binding.msl_texture = spvBinding;
      binding.msl_sampler = spvBinding;
      mslCompiler.add_msl_resource_binding(binding);
    }

    // Note: subpass_inputs are NOT mapped here. When use_framebuffer_fetch_subpasses=true,
    // spirv-cross automatically converts subpassInput to [[color(N)]] in MSL without
    // needing explicit resource binding.

    return mslCompiler.compile();

  } catch (const spirv_cross::CompilerError& e) {
    *error = std::string("spirv-cross MSL error: ") + e.what();
  } catch (const std::exception& e) {
    *error = std::string("spirv-cross exception: ") + e.what();
  }
  return {};
}

std::string TranslateToHLSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                            std::string* error) {
  // Same exception boundary as TranslateToMSL: spirv-cross reports through exceptions internally
  // and tgfx code does not use them.
  try {
    spirv_cross::Parser parser(spirv);
    parser.parse();
    spirv_cross::CompilerHLSL hlslCompiler(std::move(parser.get_parsed_ir()));

    spirv_cross::CompilerHLSL::Options hlslOptions;
    // Shader model 5.0 is what D3D12ShaderModule asks D3DCompile for (vs_5_0 / ps_5_0), and the
    // highest model that still produces DXBC. SM 5.1+ would need DXIL.
    hlslOptions.shader_model = 50;
    hlslCompiler.set_hlsl_options(hlslOptions);

    auto commonOptions = hlslCompiler.get_common_options();
    // The templates are Vulkan GLSL, whose clip space has +y pointing down. Direct3D, like Metal,
    // has +y pointing up, so the emitted vertex shader must negate it. The other backends keep the
    // axis untouched, which is why this lives here and not in the shared sources.
    commonOptions.vertex.flip_vert_y = true;
    hlslCompiler.set_common_options(commonOptions);

    auto executionModel = (stage == ShaderStageType::Vertex) ? spv::ExecutionModelVertex
                                                             : spv::ExecutionModelFragment;

    // Pin every register explicitly instead of letting spirv-cross assign them. The D3D12 root
    // signature is built from the same logical bindings (see D3D12RenderPipeline.h), so an
    // automatic assignment that happened to disagree would produce a pipeline whose CBV and
    // descriptor-table registers do not match the bytecode.
    auto resources = hlslCompiler.get_shader_resources();
    for (auto& ubo : resources.uniform_buffers) {
      uint32_t spvBinding = hlslCompiler.get_decoration(ubo.id, spv::DecorationBinding);
      uint32_t spvDescSet = hlslCompiler.get_decoration(ubo.id, spv::DecorationDescriptorSet);
      spirv_cross::HLSLResourceBinding binding = {};
      binding.stage = executionModel;
      binding.desc_set = spvDescSet;
      binding.binding = spvBinding;
      binding.cbv.register_binding = spvBinding;
      hlslCompiler.add_hlsl_resource_binding(binding);
    }

    for (auto& image : resources.sampled_images) {
      uint32_t spvBinding = hlslCompiler.get_decoration(image.id, spv::DecorationBinding);
      uint32_t spvDescSet = hlslCompiler.get_decoration(image.id, spv::DecorationDescriptorSet);
      spirv_cross::HLSLResourceBinding binding = {};
      binding.stage = executionModel;
      binding.desc_set = spvDescSet;
      binding.binding = spvBinding;
      // A combined image sampler becomes Texture2D at register(t{i}) plus a SamplerState at
      // register(s{i}). Both are pinned so the pipeline's separate SRV and Sampler descriptor
      // tables address the same index, which is what SamplerBinding(D3D12, i) == {i, i} states.
      binding.srv.register_binding = spvBinding;
      binding.sampler.register_binding = spvBinding;
      hlslCompiler.add_hlsl_resource_binding(binding);
    }

    return hlslCompiler.compile();

  } catch (const spirv_cross::CompilerError& e) {
    *error = std::string("spirv-cross HLSL error: ") + e.what();
  } catch (const std::exception& e) {
    *error = std::string("spirv-cross exception: ") + e.what();
  }
  return {};
}
#else
// A build that packs the GLSL section alone links no translator. The entry points still exist so
// the rest of the tool compiles; they fail loudly if an invocation asks for a translated section.
std::string PreprocessGLSL(const std::string& source, ShaderStageType stage, std::string* error) {
  (void)source;
  (void)stage;
  *error = "GLSL preprocessing is unavailable: this build links no shader translator";
  return {};
}

std::vector<uint32_t> CompileGLSL(const std::string& source, ShaderStageType stage,
                                  const std::string& shaderName, uint32_t variantIndex,
                                  std::string* error) {
  (void)source;
  (void)stage;
  *error = "[" + shaderName + " variant " + std::to_string(variantIndex) +
           "] GLSL compilation is unavailable: this build links no shader translator";
  return {};
}

std::string TranslateToMSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                           std::string* error) {
  (void)spirv;
  (void)stage;
  *error = "MSL translation is unavailable: this build links no shader translator";
  return {};
}

std::string TranslateToHLSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                            std::string* error) {
  (void)spirv;
  (void)stage;
  *error = "HLSL translation is unavailable: this build links no shader translator";
  return {};
}
#endif

#ifdef TGFX_SHADER_TOOL_HAS_TINT
namespace {

/// The preprocessed text carries no #line, so a compiler diagnostic's line number points into the
/// assembled source rather than the .inc it came from. Return the named line with its neighbours,
/// annotated, so the reader does not have to count includes by hand.
std::string ExtractSourceContext(const std::string& source, const std::string& diagnostic) {
  long line = -1;
  size_t position = 0;
  while ((position = diagnostic.find(':', position)) != std::string::npos) {
    const size_t digitsStart = position + 1;
    size_t digitsEnd = digitsStart;
    while (digitsEnd < diagnostic.size() &&
           std::isdigit(static_cast<unsigned char>(diagnostic[digitsEnd])) != 0) {
      ++digitsEnd;
    }
    if (digitsEnd > digitsStart && digitsEnd < diagnostic.size() && diagnostic[digitsEnd] == ':') {
      line =
          std::strtol(diagnostic.substr(digitsStart, digitsEnd - digitsStart).c_str(), nullptr, 10);
      break;
    }
    ++position;
  }
  if (line <= 0) {
    return {};
  }
  std::vector<std::string> lines;
  size_t start = 0;
  while (start <= source.size()) {
    const size_t newline = source.find('\n', start);
    lines.push_back(
        source.substr(start, newline == std::string::npos ? std::string::npos : newline - start));
    if (newline == std::string::npos) {
      break;
    }
    start = newline + 1;
  }
  const size_t target = static_cast<size_t>(line) - 1;
  if (target >= lines.size()) {
    return {};
  }
  const size_t first = target > 2 ? target - 2 : 0;
  const size_t last = target + 2 < lines.size() ? target + 2 : lines.size() - 1;
  std::string context;
  for (size_t index = first; index <= last; ++index) {
    context += std::to_string(index + 1) + " | " + lines[index] + "\n";
  }
  return context;
}

std::vector<uint32_t> CompileSPIRVForWGSL(const std::string& source, ShaderStageType stage,
                                          std::string* error) {
  std::string diagnostic = {};
  auto words = CompileGLSLToSPIRV(source, stage, "shader", &diagnostic);
  if (words.empty()) {
    const auto context = ExtractSourceContext(source, diagnostic);
    *error = context.empty() ? diagnostic : diagnostic + "\n" + context;
    return {};
  }
  return words;
}

}  // namespace
#endif

bool OptimizeForTranslation(std::vector<uint32_t>* spirv, std::string* error) {
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
  spvtools::Optimizer optimizer(SPV_ENV_UNIVERSAL_1_0);
  std::string diagnostic = {};
  optimizer.SetMessageConsumer(
      [&diagnostic](spv_message_level_t, const char*, const spv_position_t&, const char* message) {
        if (message != nullptr) {
          diagnostic = message;
        }
      });
  optimizer.RegisterPass(spvtools::CreateDeadBranchElimPass())
      .RegisterPass(spvtools::CreateMergeReturnPass())
      .RegisterPass(spvtools::CreateAggressiveDCEPass())
      .RegisterPass(spvtools::CreatePrivateToLocalPass())
      .RegisterPass(spvtools::CreateLocalSingleBlockLoadStoreElimPass())
      .RegisterPass(spvtools::CreateLocalSingleStoreElimPass())
      .RegisterPass(spvtools::CreateScalarReplacementPass())
      .RegisterPass(spvtools::CreateLocalAccessChainConvertPass())
      .RegisterPass(spvtools::CreateLocalMultiStoreElimPass())
      .RegisterPass(spvtools::CreateCCPPass())
      .RegisterPass(spvtools::CreateRedundancyEliminationPass())
      .RegisterPass(spvtools::CreateSimplificationPass())
      .RegisterPass(spvtools::CreateBlockMergePass())
      .RegisterPass(spvtools::CreateAggressiveDCEPass());
  std::vector<uint32_t> optimized = {};
  if (!optimizer.Run(spirv->data(), spirv->size(), &optimized) || optimized.empty()) {
    *error = diagnostic.empty() ? "the module failed to optimize before translation" : diagnostic;
    return false;
  }
  *spirv = std::move(optimized);
  return true;
#else
  // Without a translator nothing reaches a translation, so the module stays as it is.
  return true;
#endif
}

std::string CompileGLSLToWGSL(const std::string& source, ShaderStageType stage,
                              const std::string& shaderName, uint32_t variantIndex,
                              std::string* error) {
  std::string errorPrefix = "[" + shaderName + " variant " + std::to_string(variantIndex) + "] ";
#ifdef TGFX_SHADER_TOOL_HAS_TINT
  std::string compileError;
  // Template shaders wrap conditional sampler declarations in #if blocks; the regex passes of
  // preprocessWebGPU must see only the live declarations, or the reassigned binding numbers
  // would leave holes against the reflection's sampler list.
  auto expandedSource = PreprocessGLSL(source, stage, &compileError);
  if (expandedSource.empty()) {
    *error = errorPrefix + "GLSL preprocess: " + compileError;
    return {};
  }
  auto vulkanGLSL = RewriteSamplerLayoutForWGSL(expandedSource);
  auto spirv = CompileSPIRVForWGSL(vulkanGLSL, stage, &compileError);
  if (spirv.empty()) {
    *error = errorPrefix + "GLSL to SPIR-V: " + compileError;
    return {};
  }
  if (!OptimizeForTranslation(&spirv, &compileError)) {
    *error = errorPrefix + "SPIR-V optimize: " + compileError;
    return {};
  }
  // The reader options mirror WebGPUShaderModule::compileShader so the AOT and JIT paths
  // produce equivalent WGSL from the same shader sources.
  tint::spirv::reader::Options readerOptions;
  readerOptions.allow_non_uniform_derivatives = true;
  auto program = tint::spirv::reader::Read(spirv, readerOptions);
  if (!program.IsValid()) {
    std::string diagnostics;
    for (const auto& diag : program.Diagnostics()) {
      diagnostics += " " + diag.message.Plain();
    }
    *error = errorPrefix + "tint SPIR-V reader:" + diagnostics;
    return {};
  }
  tint::wgsl::writer::Options writerOptions;
  auto wgslResult = tint::wgsl::writer::Generate(program, writerOptions);
  if (wgslResult != tint::Success) {
    *error = errorPrefix + "tint WGSL writer failed to generate WGSL";
    return {};
  }
  if (wgslResult->wgsl.empty()) {
    *error = errorPrefix + "tint generated empty WGSL code";
    return {};
  }
  return std::move(wgslResult->wgsl);
#else
  // Unreachable in practice: the CMake wiring defines TGFX_SHADER_TOOL_HAS_TINT exactly when
  // "wgsl" can appear in --library-languages. Kept explicit so a misconfigured build fails loudly
  // instead of silently emitting an empty WebGPU bundle.
  (void)source;
  (void)stage;
  *error =
      errorPrefix + "WebGPU translation is unavailable: build with -DTGFX_BUILD_WEBGPU_BUNDLE=ON";
  return {};
#endif
}

}  // namespace tgfx
