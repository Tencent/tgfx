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

#include "WGSLPrinter.h"
#include <string>
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/ShaderBindingLayout.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

constexpr char Indent[] = "  ";

const char* WgslType(SLType type) {
  const char* name = ShellTypeName(ShaderLibraryLanguage::WGSL, type);
  return name != nullptr ? name : "vec4<f32>";
}

void AppendUniformStruct(std::string* out, const char* blockName,
                         const std::vector<UniformIR>& uniforms) {
  if (uniforms.empty()) {
    return;
  }
  *out += "struct ";
  *out += blockName;
  *out += " {\n";
  for (const auto& uniform : uniforms) {
    *out += Indent;
    *out += uniform.name;
    *out += ": ";
    if (uniform.count > 1) {
      *out += std::string("array<") + WgslType(uniform.type) + ", " +
              std::to_string(uniform.count) + ">";
    } else {
      *out += WgslType(uniform.type);
    }
    *out += ",\n";
  }
  *out += "};\n\n";
}

void AppendSamplers(std::string* out, const std::vector<SamplerIR>& samplers) {
  for (const auto& sampler : samplers) {
    const std::string group = std::to_string(TEXTURE_DESCRIPTOR_SET);
    // Each sampler owns two physical bindings, so the second one follows the first.
    const auto textureBinding = sampler.binding * 2;
    *out += "@group(" + group + ") @binding(" + std::to_string(textureBinding) + ") var " +
            sampler.name + ": texture_2d<f32>;\n";
    *out += "@group(" + group + ") @binding(" + std::to_string(textureBinding + 1) + ") var " +
            sampler.name + "_Sampler: sampler;\n";
  }
  if (!samplers.empty()) {
    *out += "\n";
  }
}

void AppendVaryingField(std::string* out, const VaryingIR& varying) {
  *out += Indent;
  *out += "@location(" + std::to_string(varying.location) + ") ";
  if (varying.flat) {
    *out += "@interpolate(flat) ";
  }
  *out += varying.name;
  *out += ": ";
  *out += WgslType(varying.type);
  *out += ",\n";
}

}  // namespace

std::string WGSLPrinter::PrintVertex(const InterfaceIR& interface, const std::string& functions,
                                     const std::string& body) {
  const auto declarations = CollectStageDeclarations(interface, ShaderStage::Vertex);
  std::string out = {};
  if (!functions.empty()) {
    out += functions;
    out += "\n";
  }
  AppendUniformStruct(&out, VertexUniformBlockName, declarations.uniforms);
  if (!declarations.uniforms.empty()) {
    out += "@group(" + std::to_string(VERTEX_UBO_DESCRIPTOR_SET) + ") @binding(" +
           std::to_string(VERTEX_UBO_BINDING_POINT) + ") var<uniform> vb: ";
    out += VertexUniformBlockName;
    out += ";\n\n";
  }

  if (!declarations.attributes.empty()) {
    out += "struct VertexIn {\n";
    for (const auto& attribute : declarations.attributes) {
      out += Indent;
      out += "@location(" + std::to_string(attribute.location) + ") " + attribute.name + ": " +
             WgslType(attribute.type) + ",\n";
    }
    out += "};\n\n";
  }

  out += "struct VertexOut {\n";
  out += std::string(Indent) + "@builtin(position) position: vec4<f32>,\n";
  for (const auto& varying : declarations.varyings) {
    AppendVaryingField(&out, varying);
  }
  out += "};\n\n";

  out += "@vertex\nfn main(";
  if (!declarations.attributes.empty()) {
    out += "in: VertexIn";
  }
  out += ") -> VertexOut {\n";
  out += std::string(Indent) + "var out: VertexOut;\n";
  for (const auto& attribute : declarations.attributes) {
    out += Indent + std::string("let ") + attribute.name + " = in." + attribute.name + ";\n";
  }
  for (const auto& uniform : declarations.uniforms) {
    out += Indent + std::string("let ") + uniform.name + " = vb." + uniform.name + ";\n";
  }
  for (const auto& varying : declarations.varyings) {
    out += Indent + std::string("var ") + varying.name + ": " + WgslType(varying.type) + ";\n";
  }
  out += body;
  for (const auto& varying : declarations.varyings) {
    out += Indent + std::string("out.") + varying.name + " = " + varying.name + ";\n";
  }
  out += std::string(Indent) + "return out;\n}\n";
  return out;
}

std::string WGSLPrinter::PrintFragment(const InterfaceIR& interface, const std::string& functions,
                                       const std::string& body) {
  const auto declarations = CollectStageDeclarations(interface, ShaderStage::Fragment);
  std::string out = {};
  if (!functions.empty()) {
    out += functions;
    out += "\n";
  }
  AppendUniformStruct(&out, FragmentUniformBlockName, declarations.uniforms);
  if (!declarations.uniforms.empty()) {
    out += "@group(" + std::to_string(FRAGMENT_UBO_DESCRIPTOR_SET) + ") @binding(" +
           std::to_string(FRAGMENT_UBO_BINDING_POINT) + ") var<uniform> fb: ";
    out += FragmentUniformBlockName;
    out += ";\n\n";
  }
  AppendSamplers(&out, declarations.samplers);

  out += "struct FragmentIn {\n";
  out += std::string(Indent) + "@builtin(position) position: vec4<f32>,\n";
  for (const auto& varying : declarations.varyings) {
    AppendVaryingField(&out, varying);
  }
  out += "};\n\n";

  out += "@fragment\nfn main(in: FragmentIn) -> @location(0) vec4<f32> {\n";
  out += std::string(Indent) + "var ";
  out += CUSTOM_COLOR_OUTPUT_NAME;
  out += " = vec4<f32>(0.0);\n";
  for (const auto& varying : declarations.varyings) {
    out += Indent + std::string("let ") + varying.name + " = in." + varying.name + ";\n";
  }
  for (const auto& uniform : declarations.uniforms) {
    out += Indent + std::string("let ") + uniform.name + " = fb." + uniform.name + ";\n";
  }
  out += body;
  out += std::string(Indent) + "return ";
  out += CUSTOM_COLOR_OUTPUT_NAME;
  out += ";\n}\n";
  return out;
}

}  // namespace tgfx
