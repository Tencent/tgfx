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

#include "compile/HlslTranslator.h"
#include <string>
#include <utility>
#include <vector>
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
#include <spirv_hlsl.hpp>
#include <spirv_parser.hpp>
#include "compile/SpirvCrossError.h"
#include "gpu/ShaderBindingContract.h"
#endif

namespace tgfx {

#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
struct IsolatePrivateName {
  spirv_cross::ParsedIR& ir;

  void operator()(uint32_t id, const spirv_cross::SPIRVariable& variable) const {
    if (variable.storage == spv::StorageClassPrivate) isolate(id);
  }
  void operator()(uint32_t id, const spirv_cross::SPIRFunction&) const {
    isolate(id);
  }
  void isolate(uint32_t id) const {
    const auto& name = ir.get_name(id);
    const auto length = name.find('(');  // Function names may include their parameter types.
    if (name.compare(0, length, "frag_main") == 0 || name.compare(0, length, "vert_main") == 0 ||
        name.rfind("SPIRV_Cross_", 0) == 0) {
      ir.set_name(id, "tgfxPrivate" + std::to_string(id));
    }
  }
};

static std::string CompileHLSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                               std::string* error) {
  spirv_cross::Parser parser(spirv);
  parser.parse();
  // The library stitcher locates helpers by name. Only isolate private symbols that can
  // collide with the SPIRV-Cross wrapper, leaving interface and library names intact.
  auto& ir = parser.get_parsed_ir();
  ir.for_each_typed_id<spirv_cross::SPIRVariable>(IsolatePrivateName{ir});
  ir.for_each_typed_id<spirv_cross::SPIRFunction>(IsolatePrivateName{ir});
  spirv_cross::CompilerHLSL hlslCompiler(std::move(ir));

  spirv_cross::CompilerHLSL::Options hlslOptions;
  // Match the vs_5_0 and ps_5_0 profiles used by D3D12ShaderModule and the offline tool.
  hlslOptions.shader_model = 50;
  hlslOptions.support_nonzero_base_vertex_base_instance = true;
  hlslCompiler.set_hlsl_options(hlslOptions);

  auto commonOptions = hlslCompiler.get_common_options();
  // The templates are Vulkan GLSL, whose clip space has +y pointing down. Direct3D, like Metal,
  // has +y pointing up, so the emitted vertex shader must negate it. The other backends keep the
  // axis untouched, which is why this lives here and not in the shared sources.
  commonOptions.vertex.flip_vert_y = true;
  hlslCompiler.set_common_options(commonOptions);

  auto executionModel =
      (stage == ShaderStageType::Vertex) ? spv::ExecutionModelVertex : spv::ExecutionModelFragment;

  // Pin every register explicitly instead of letting spirv-cross assign them. The D3D12 root
  // signature is built from the same logical bindings (see D3D12RenderPipeline.h), so an
  // automatic assignment that happened to disagree would produce a pipeline whose CBV and
  // descriptor-table registers do not match the bytecode.
  auto resources = hlslCompiler.get_shader_resources();
  // Interface variables bind by semantic or register. Give their HLSL globals unique
  // internal names so they cannot shadow the entry point or its generated wrapper.
  for (const auto* list :
       {&resources.stage_inputs, &resources.stage_outputs, &resources.sampled_images}) {
    for (const auto& resource : *list) {
      hlslCompiler.set_name(resource.id, "tgfxResource" + std::to_string(resource.id));
    }
  }
  for (auto& ubo : resources.uniform_buffers) {
    uint32_t spvBinding = hlslCompiler.get_decoration(ubo.id, spv::DecorationBinding);
    uint32_t spvDescSet = hlslCompiler.get_decoration(ubo.id, spv::DecorationDescriptorSet);
    spirv_cross::HLSLResourceBinding binding = {};
    binding.stage = executionModel;
    binding.desc_set = spvDescSet;
    binding.binding = spvBinding;
    if (spvBinding >= D3D12_SM50_CBUFFER_SLOTS) {
      *error = "D3D12 constant buffer slot limit exceeded by " + ubo.name;
      return {};
    }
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

  auto source = hlslCompiler.compile();
  // SPIRV-Cross injects a cbuffer and two global names only for indexed vertex inputs.
  if (hlslCompiler.is_hlsl_aux_buffer_binding_used(
          spirv_cross::HLSL_AUX_BINDING_BASE_VERTEX_INSTANCE)) {
    if (resources.uniform_buffers.size() >= D3D12_SM50_CBUFFER_SLOTS) {
      *error = "D3D12 constant buffer slot limit exceeded by SPIRV_Cross_VertexInfo";
      return {};
    }
    for (const auto* list :
         {&resources.uniform_buffers, &resources.stage_inputs, &resources.stage_outputs}) {
      for (const auto& resource : *list) {
        const auto& name = resource.name;
        if (name == "SPIRV_Cross_VertexInfo" || name == "SPIRV_Cross_BaseVertex" ||
            name == "SPIRV_Cross_BaseInstance") {
          *error = "D3D12 reserves " + name +
                   " for vertex and instance indices. Choose a different name.";
          return {};
        }
      }
    }
  }
  return source;
}

std::string TranslateToHLSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                            std::string* error) {
  return RunSpirvCross("spirv-cross HLSL error: ", error, CompileHLSL, spirv, stage, error);
}
#else   // TGFX_SHADER_TOOL_HAS_TRANSLATOR
std::string TranslateToHLSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                            std::string* error) {
  (void)spirv;
  (void)stage;
  *error = "HLSL translation is unavailable: this build links no shader translator";
  return {};
}
#endif  // TGFX_SHADER_TOOL_HAS_TRANSLATOR

}  // namespace tgfx
