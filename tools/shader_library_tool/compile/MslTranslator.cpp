/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "compile/MslTranslator.h"
#include <string>
#include <utility>
#include <vector>
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
#include <spirv_msl.hpp>
#include <spirv_parser.hpp>
#include "compile/SpirvCrossError.h"
#endif

namespace tgfx {

#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
static std::string CompileMSL(const std::vector<uint32_t>& spirv, ShaderStageType stage) {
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

  auto executionModel =
      (stage == ShaderStageType::Vertex) ? spv::ExecutionModelVertex : spv::ExecutionModelFragment;

  // Map SPIR-V resource bindings to MSL buffer/texture/sampler indices.
  // mslBuffer = spvBinding, mslTexture = spvBinding, mslSampler = spvBinding.
  const auto resources = mslCompiler.get_shader_resources();
  for (const auto& ubo : resources.uniform_buffers) {
    uint32_t spvBinding = mslCompiler.get_decoration(ubo.id, spv::DecorationBinding);
    uint32_t spvDescSet = mslCompiler.get_decoration(ubo.id, spv::DecorationDescriptorSet);
    spirv_cross::MSLResourceBinding binding = {};
    binding.stage = executionModel;
    binding.desc_set = spvDescSet;
    binding.binding = spvBinding;
    binding.msl_buffer = spvBinding;
    mslCompiler.add_msl_resource_binding(binding);
  }

  // SPIRV-Cross derives sampler names after assigning resource names. Avoid a suffix present
  // in any named ID, including block instances whose resource.name is the block type.
  if (!resources.sampled_images.empty()) {
    std::string suffix = mslCompiler.get_combined_sampler_suffix();
    for (uint32_t id = 1; id < mslCompiler.get_current_id_bound(); ++id) {
      const auto& name = mslCompiler.get_name(id);
      while (name.find(suffix) != std::string::npos) suffix += "0";
    }
    mslCompiler.set_combined_sampler_suffix(suffix.c_str());
  }
  for (const auto& image : resources.sampled_images) {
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
}

std::string TranslateToMSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                           std::string* error) {
  return RunSpirvCross("spirv-cross MSL error: ", error, CompileMSL, spirv, stage);
}
#else   // TGFX_SHADER_TOOL_HAS_TRANSLATOR
std::string TranslateToMSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                           std::string* error) {
  (void)spirv;
  (void)stage;
  *error = "MSL translation is unavailable: this build links no shader translator";
  return {};
}
#endif  // TGFX_SHADER_TOOL_HAS_TRANSLATOR

}  // namespace tgfx
