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

#include "WGSLPrinter.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"
#include "gpu/printers/WGSLDialect.h"

namespace tgfx {
namespace {

constexpr size_t STAGE_RESERVE = 4096;

// Appends one varying member of a stage input or output struct.
void AppendVaryingMember(std::string* out, const TextDialect& dialect, const VaryingIR& varying) {
  StageText::AppendParts(out,
                         {dialect.indent, "@location(", std::to_string(varying.location), ") "});
  if (varying.flat) {
    out->append("@interpolate(flat) ");
  }
  StageText::AppendParts(out, {varying.name, ": ", WGSLTypeName(varying.type), ",\n"});
}

// Appends the samplers: each owns two physical bindings, so the second follows the first.
void AppendSamplers(std::string* out, const std::vector<SamplerIR>& samplers) {
  const auto group = std::to_string(TEXTURE_DESCRIPTOR_SET);
  // The pair numbering starts at the contract's constant and follows the declaration order, the
  // derivation WebGPURenderPipeline runs; SamplerIR::binding is not a WGSL binding number.
  for (size_t index = 0; index < samplers.size(); ++index) {
    const auto& sampler = samplers[index];
    const auto textureBinding = WEBGPU_TEXTURE_BINDING_START + static_cast<int>(index) * 2;
    StageText::AppendParts(out, {"@group(", group, ") @binding(", std::to_string(textureBinding),
                                 ") var ", sampler.name, ": texture_2d<f32>;\n"});
    StageText::AppendParts(
        out, {"@group(", group, ") @binding(", std::to_string(textureBinding + 1), ") var ",
              sampler.name, "_Sampler: sampler;\n"});
  }
  if (!samplers.empty()) {
    out->append("\n");
  }
}

}  // namespace

const TextDialect& WGSLPrinter::Dialect() {
  return WGSLDialect();
}

std::string WGSLPrinter::PrintStage(const TextDialect& dialect, const StageShellInputs& inputs) {
  const auto declarations = CollectStageDeclarations(*inputs.interface, inputs.stage);
  const auto& uniforms = declarations.uniforms;
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = StageText::UniformBlockNameOf(*inputs.interface, inputs.stage);
  const char* uniformSource =
      isVertex ? dialect.vertexUniformSource : dialect.fragmentUniformSource;

  std::string out = {};
  out.reserve(STAGE_RESERVE + inputs.body.size() + inputs.functions.size());
  // The shell reads textures with textureSample inside branches, which WGSL rejects unless the
  // derivative-uniformity diagnostic is off. That is the shell's own requirement, so it is printed
  // here instead of riding along in the library the shader pulls.
  out.append("diagnostic(off, derivative_uniformity);\n\n");
  StageText::AppendSection(&out, inputs.functions);
  StageText::AppendUniformBlock(&out, dialect, blockName, inputs.stage, uniforms);
  if (isVertex) {
    if (!uniforms.empty()) {
      StageText::AppendParts(&out, {"@group(", std::to_string(VERTEX_UBO_DESCRIPTOR_SET),
                                    ") @binding(", std::to_string(dialect.uniformSlots[0]),
                                    ") var<uniform> vb: ", blockName, ";\n\n"});
    }
    if (!declarations.attributes.empty()) {
      out.append("struct VertexIn {\n");
      for (const auto& attribute : declarations.attributes) {
        StageText::AppendParts(
            &out, {dialect.indent, "@location(", std::to_string(attribute.location), ") ",
                   attribute.name, ": ", WGSLTypeName(attribute.type), ",\n"});
      }
      out.append("};\n\n");
    }
    out.append("struct VertexOut {\n");
    StageText::AppendParts(&out, {dialect.indent, "@builtin(position) position: vec4<f32>,\n"});
    for (const auto& varying : declarations.varyings) {
      AppendVaryingMember(&out, dialect, varying);
    }
    out.append("};\n\n");
    out.append("@vertex\nfn main(");
    if (!declarations.attributes.empty()) {
      out.append("in: VertexIn");
    }
    out.append(") -> VertexOut {\n");
    StageText::AppendParts(&out, {dialect.indent, "var out: VertexOut;\n"});
    StageText::AppendAttributeLocals(&out, dialect, declarations.attributes, "in");
    StageText::AppendUniformLocals(&out, dialect, uniforms, uniformSource);
    StageText::AppendZeroVaryingLocals(&out, dialect, declarations.varyings);
    out.append(inputs.body);
    StageText::AppendVaryingStores(&out, dialect, declarations.varyings, "out");
    StageText::AppendParts(&out, {dialect.indent, "return out;\n", "}\n"});
    return out;
  }
  if (!uniforms.empty()) {
    StageText::AppendParts(
        &out, {"@group(", std::to_string(FRAGMENT_UBO_DESCRIPTOR_SET), ") @binding(",
               std::to_string(dialect.uniformSlots[1]), ") var<uniform> fb: ", blockName, ";\n\n"});
  }
  AppendSamplers(&out, declarations.samplers);
  out.append("struct FragmentIn {\n");
  StageText::AppendParts(&out, {dialect.indent, "@builtin(position) position: vec4<f32>,\n"});
  for (const auto& varying : declarations.varyings) {
    AppendVaryingMember(&out, dialect, varying);
  }
  out.append("};\n\n");
  out.append("@fragment\nfn main(in: FragmentIn) -> @location(0) vec4<f32> {\n");
  StageText::AppendParts(
      &out, {dialect.indent, "var ", CUSTOM_COLOR_OUTPUT_NAME, " = vec4<f32>(0.0);\n"});
  StageText::AppendInputVaryingLocals(&out, dialect, declarations.varyings, "in");
  StageText::AppendUniformLocals(&out, dialect, uniforms, uniformSource);
  out.append(inputs.body);
  StageText::AppendParts(&out, {dialect.indent, "return ", CUSTOM_COLOR_OUTPUT_NAME, ";\n", "}\n"});
  return out;
}

}  // namespace tgfx
