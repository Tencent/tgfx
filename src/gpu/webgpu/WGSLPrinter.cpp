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
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"

namespace tgfx {
namespace {

constexpr size_t kStageReserve = 4096;
constexpr ShaderLibraryLanguage kLanguage = ShaderLibraryLanguage::WGSL;

const char* TypeName(SLType type) {
  const char* name = ShellTypeName(kLanguage, type);
  // The interface validation rejects a type no shell can spell, so the fallback is unreachable.
  DEBUG_ASSERT(name != nullptr);
  return name != nullptr ? name : "vec4<f32>";
}

void AppendUniformBlockOpen(std::string* out, const char* blockName, int) {
  StageText::AppendParts(out, {"struct ", blockName, " {\n"});
}

void AppendUniformMember(std::string* out, const UniformIR& uniform, const TextDialect& dialect) {
  StageText::AppendParts(out, {dialect.indent, uniform.name, ": "});
  StageText::AppendArrayType(out, dialect, uniform.type, uniform.count);
  out->append(",\n");
}

std::string ArrayTypeName(SLType type, uint32_t count) {
  return std::string("array<") + TypeName(type) + ", " + std::to_string(count) + ">";
}

void AppendLocalDeclaration(std::string* out, const char* indent, const char* name, SLType type,
                            Precision, const char* initializer) {
  StageText::AppendParts(out, {indent, "var ", name});
  if (initializer == nullptr) {
    // WGSL has no uninitialized form: a plain local declares its type and the body assigns it.
    StageText::AppendParts(out, {": ", TypeName(type)});
    return;
  }
  out->append(" = ");
  out->append(initializer);
}

// The texture and its sampler state reach an operator as two parameters, spelled the way the shell
// declares the two bindings.
std::string SamplerArguments(const std::string& name) {
  return name + ", " + name + "_Sampler";
}

// WGSL addresses the texture and the sampler state as two resources: the shell declares the pair
// as the name and the name with _Sampler, so the call passes the same two names.
void AppendSample(std::string* out, const std::string& sampler, const std::string& coord) {
  StageText::AppendParts(out, {"textureSample(", sampler, ", ", sampler, "_Sampler, ", coord, ")"});
}

TextDialect MakeDialect() {
  TextDialect dialect = {};
  dialect.language = kLanguage;
  dialect.format = ShaderCodeFormat::WGSL;
  dialect.uniformSlots[0] = VERTEX_UBO_BINDING_POINT;
  dialect.uniformSlots[1] = FRAGMENT_UBO_BINDING_POINT;
  dialect.attributeBinding = AttributeBinding::ByLocation;
  dialect.libraryPlacement = LibraryPlacement::Shared;
  dialect.needsSupportPrelude = true;
  dialect.dumpName = "webgpu";
  dialect.dumpExtension = "wgsl";
  dialect.indent = "  ";
  dialect.positionTarget = "out.position";
  dialect.flipPositionY = true;
  dialect.discardStatement = "discard;";
  dialect.loopCounterPrefix = "var ";
  // WGSL removed the increment and decrement operators, so the loop update must spell the
  // compound assignment instead of i++.
  dialect.incrementShorthand = false;
  dialect.supportsVectorSwizzleAssignment = false;
  dialect.localKeyword = "let ";
  dialect.typedLocals = false;
  dialect.vertexUniformSource = "vb.";
  dialect.fragmentUniformSource = "fb.";
  dialect.openUniformBlock = AppendUniformBlockOpen;
  dialect.appendUniformMember = AppendUniformMember;
  dialect.arrayTypeName = ArrayTypeName;
  dialect.arrayDimensionPlacement = ArrayDimensionPlacement::InType;
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  dialect.samplerArguments = SamplerArguments;
  return dialect;
}

// Appends one varying member of a stage input or output struct.
void AppendVaryingMember(std::string* out, const TextDialect& dialect, const VaryingIR& varying) {
  StageText::AppendParts(out,
                         {dialect.indent, "@location(", std::to_string(varying.location), ") "});
  if (varying.flat) {
    out->append("@interpolate(flat) ");
  }
  StageText::AppendParts(out, {varying.name, ": ", TypeName(varying.type), ",\n"});
}

// Appends the samplers: each owns two physical bindings, so the second follows the first.
void AppendSamplers(std::string* out, const std::vector<SamplerIR>& samplers) {
  const auto group = std::to_string(TEXTURE_DESCRIPTOR_SET);
  for (const auto& sampler : samplers) {
    StageText::AppendParts(
        out, {"@group(", group, ") @binding(", std::to_string(sampler.binding * 2), ") var ",
              sampler.name, ": texture_2d<f32>;\n"});
    StageText::AppendParts(
        out, {"@group(", group, ") @binding(", std::to_string(sampler.binding * 2 + 1), ") var ",
              sampler.name, "_Sampler: sampler;\n"});
  }
  if (!samplers.empty()) {
    out->append("\n");
  }
}

}  // namespace

const TextDialect& WGSLPrinter::Dialect() {
  static const TextDialect dialect = MakeDialect();
  return dialect;
}

std::string WGSLPrinter::PrintStage(const TextDialect& dialect, const StageShellInputs& inputs) {
  const auto declarations = CollectStageDeclarations(*inputs.interface, inputs.stage);
  const auto& uniforms = declarations.uniforms;
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = isVertex ? VertexUniformBlockName : FragmentUniformBlockName;
  const char* uniformSource =
      isVertex ? dialect.vertexUniformSource : dialect.fragmentUniformSource;

  std::string out = {};
  out.reserve(kStageReserve + inputs.body.size() + inputs.functions.size());
  StageText::AppendSection(&out, inputs.functions);
  StageText::AppendUniformBlock(&out, dialect, blockName, 0, uniforms);
  if (isVertex) {
    if (!uniforms.empty()) {
      StageText::AppendParts(&out, {"@group(", std::to_string(VERTEX_UBO_DESCRIPTOR_SET),
                                    ") @binding(", std::to_string(VERTEX_UBO_BINDING_POINT),
                                    ") var<uniform> vb: ", blockName, ";\n\n"});
    }
    if (!declarations.attributes.empty()) {
      out.append("struct VertexIn {\n");
      for (const auto& attribute : declarations.attributes) {
        StageText::AppendParts(
            &out, {dialect.indent, "@location(", std::to_string(attribute.location), ") ",
                   attribute.name, ": ", TypeName(attribute.type), ",\n"});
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
    StageText::AppendParts(&out, {"@group(", std::to_string(FRAGMENT_UBO_DESCRIPTOR_SET),
                                  ") @binding(", std::to_string(FRAGMENT_UBO_BINDING_POINT),
                                  ") var<uniform> fb: ", blockName, ";\n\n"});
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
