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
#include "gpu/UniformLayout.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageNames.h"
#include "gpu/printers/StageText.h"
#include "gpu/webgpu/WGSLDialect.h"

namespace tgfx {
namespace {

constexpr size_t STAGE_RESERVE = 4096;

void AppendUniformBlockOpen(std::string* out, const char* blockName) {
  StageText::AppendParts(out, {"struct ", blockName, " {\n"});
}

void AppendArrayType(std::string* out, SLType type, uint32_t count) {
  if (count > 1) {
    StageText::AppendParts(out, {"array<", WGSLTypeName(type), ", ", std::to_string(count), ">"});
  } else {
    out->append(WGSLTypeName(type));
  }
}

void AppendUniformMember(std::string* out, const UniformIR& uniform, const TextDialect& dialect) {
  StageText::AppendParts(out, {dialect.indent, uniform.name, ": "});
  AppendArrayType(out, uniform.type, uniform.count);
  out->append(",\n");
}

// WGSL strides an array by the element's own alignment, so a scalar or two-component array would
// read the wrong elements against the std140 stride. Such a member is declared with
// four-component elements, which stride at the same 16 bytes, and the local copies the components
// it reads out of each one.
void AppendUniformBlockMembers(std::string* out, const StageUniforms& uniforms,
                               const TextDialect& dialect) {
  for (const auto* member : uniforms) {
    const auto& uniform = *member;
    if (!Std140ArrayNeedsWidening(uniform.type, uniform.count)) {
      AppendUniformMember(out, uniform, dialect);
      continue;
    }
    StageText::AppendParts(out, {dialect.indent, uniform.name, ": "});
    AppendArrayType(out, Std140WidenedElement(uniform.type), uniform.count);
    out->append(",\n");
  }
}

void AppendUniformLocals(std::string* out, const StageUniforms& uniforms, const char* source,
                         const StageNames& names, const TextDialect& dialect) {
  for (const auto* member : uniforms) {
    const auto& uniform = *member;
    if (!Std140ArrayNeedsWidening(uniform.type, uniform.count)) {
      StageText::AppendParts(out, {dialect.indent, "let ", uniform.name});
      StageText::AppendParts(out, {" = ", source, uniform.name, ";\n"});
      continue;
    }
    // A `let` local cannot be filled element by element, so the widened member's local is a var.
    StageText::AppendParts(out, {dialect.indent, "var ", uniform.name, ": "});
    AppendArrayType(out, uniform.type, uniform.count);
    const auto index = names.scopedName("i");
    StageText::AppendParts(out,
                           {";\n", dialect.indent, "for (var ", index, " = 0u; ", index, " < "});
    StageText::AppendParts(
        out, {std::to_string(uniform.count), "u; ", index, " = ", index, " + 1u", ") {\n"});
    StageText::AppendParts(out, {dialect.indent, dialect.indent, uniform.name, "[", index,
                                 "] = ", source, uniform.name});
    StageText::AppendParts(out, {"[", index, "].", Std140WidenedComponents(uniform.type), ";\n",
                                 dialect.indent, "}\n"});
  }
}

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
void AppendSamplers(std::string* out, size_t count, const StageNames& names) {
  const auto group = std::to_string(TEXTURE_DESCRIPTOR_SET);
  // The pair numbering starts at the contract's constant and follows the declaration order, the
  // derivation WebGPURenderPipeline runs; SamplerIR::binding is not a WGSL binding number.
  for (size_t index = 0; index < count; ++index) {
    const auto& sampler = names.sampler(index);
    const auto textureBinding = WebGPUBinding::Texture(static_cast<uint32_t>(index));
    const auto samplerBinding = WebGPUBinding::SamplerForTexture(textureBinding);
    StageText::AppendParts(out, {"@group(", group, ") @binding(", std::to_string(textureBinding),
                                 ") var ", sampler.texture, ": texture_2d<f32>;\n"});
    StageText::AppendParts(out, {"@group(", group, ") @binding(", std::to_string(samplerBinding),
                                 ") var ", sampler.sampler, ": sampler;\n"});
  }
  if (count > 0) {
    out->append("\n");
  }
}

}  // namespace

const TextDialect& WGSLPrinter::Dialect() {
  return WGSLDialect();
}

std::string WGSLPrinter::PrintStage(const TextDialect& dialect, const StageShellInputs& inputs) {
  StageNames fallback;
  const auto stage = StageText::Prepare(dialect, inputs, fallback);
  if (!stage) {
    return {};
  }
  const auto& [names, declarations] = *stage;
  const auto& uniforms = declarations.uniforms;
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = isVertex ? VertexUniformBlockName : FragmentUniformBlockName;
  const char* uniformSource = isVertex ? "vb." : "fb.";

  std::string out = {};
  out.reserve(STAGE_RESERVE + inputs.body.size() + inputs.functions.size());
  // The shell reads textures with textureSample inside branches, which WGSL rejects unless the
  // derivative-uniformity diagnostic is off. That is the shell's own requirement, so it is printed
  // here instead of riding along in the library the shader pulls.
  out.append("diagnostic(off, derivative_uniformity);\n\n");
  StageText::AppendSection(&out, inputs.functions);
  if (!uniforms.empty()) {
    AppendUniformBlockOpen(&out, blockName);
    AppendUniformBlockMembers(&out, uniforms, dialect);
    out.append("};\n");
  }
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
    AppendUniformLocals(&out, uniforms, uniformSource, names, dialect);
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
  AppendSamplers(&out, declarations.samplers.size(), names);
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
  AppendUniformLocals(&out, uniforms, uniformSource, names, dialect);
  out.append(inputs.body);
  StageText::AppendParts(&out, {dialect.indent, "return ", CUSTOM_COLOR_OUTPUT_NAME, ";\n", "}\n"});
  return out;
}

}  // namespace tgfx
