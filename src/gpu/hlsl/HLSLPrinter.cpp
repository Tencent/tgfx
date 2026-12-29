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

#include "HLSLPrinter.h"
#include <algorithm>
#include <vector>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageNames.h"
#include "gpu/printers/StageText.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

bool IsReservedName(std::string_view name) {
  // Keep sorted for binary search.
  // clang-format off
  static constexpr std::string_view keywords[] = {
      "Buffer", "SamplerState", "Texture2D", "bool", "bool2", "bool3", "bool4", "break", "case",
      "cbuffer", "centroid", "class", "const", "continue", "default", "discard", "do", "double",
      "else", "false", "float", "float2", "float2x2", "float2x3", "float2x4", "float3",
      "float3x2", "float3x3", "float3x4", "float4", "float4x2", "float4x3", "float4x4", "for",
      "half", "half2", "half2x2", "half2x3", "half2x4", "half3", "half3x2", "half3x3", "half3x4",
      "half4", "half4x2", "half4x3", "half4x4", "if", "in", "inline", "inout", "int", "int2",
      "int3", "int4", "interface", "matrix", "namespace", "nointerpolation", "out", "register",
      "return", "sample", "sampler", "sampler2D", "static", "struct", "switch", "tbuffer",
      "texture", "true", "typedef", "uint", "uint2", "uint3", "uint4", "uniform", "vector",
      "void", "volatile", "while"
  };
  // clang-format on
  return std::binary_search(std::begin(keywords), std::end(keywords), name);
}

constexpr size_t STAGE_RESERVE = 4096;
constexpr ShaderLibraryLanguage LANGUAGE = ShaderLibraryLanguage::HLSL;

const char* TypeName(SLType type) {
  return ShellTypeName(LANGUAGE, type);
}

const char* ComponentOf(size_t index) {
  static const char* components[] = {"x", "y", "z", "w"};
  return components[index % 4];
}

// The member's std140 placement as the packoffset that reproduces it. HLSL packs a float3 and a
// following scalar into one register and a matrix by rows unless told otherwise; pinning every
// member is what keeps the block byte-identical to what the CPU uploads.
std::string PackOffset(const UniformIR& uniform) {
  return " : packoffset(c" + std::to_string(uniform.offset / 16) + "." +
         ComponentOf((uniform.offset % 16) / 4) + ")";
}

void AppendUniformBlockAt(std::string* out, const char* blockName, int slot) {
  StageText::AppendParts(out,
                         {"cbuffer ", blockName, " : register(b", std::to_string(slot), ") {\n"});
}

void AppendUniformMember(std::string* out, const UniformIR& uniform, std::string_view memberName,
                         const TextDialect& dialect) {
  out->append(dialect.indent);
  // Matrices are row-major and products spell mul(vector, matrix), the same form the SPIRV-Cross
  // route emits: equal math, but only the same operand order reproduces that route's
  // floating-point result bit for bit.
  if (uniform.type == SLType::Float2x2 || uniform.type == SLType::Float3x3 ||
      uniform.type == SLType::Float4x4) {
    out->append("row_major ");
  }
  // The prefixed member and the plain local: a cbuffer member is implicitly const, and the
  // operator library takes some of its parameters as inout (a noise stitch offset, for one),
  // which Direct3D refuses to bind to a global.
  StageText::AppendParts(out, {TypeName(uniform.type), " ", memberName});
  if (uniform.count > 1) {
    out->append("[" + std::to_string(uniform.count) + "]");
  }
  out->append(PackOffset(uniform));
  out->append(";\n");
}

// HLSL packs an array element by its natural size, so a scalar or two-component array would read
// the wrong elements against the std140 stride. Such a member is declared with four-component
// elements, which each take a whole register, and the local copies the components it reads out of
// each one.
void AppendUniformBlockMembers(std::string* out, const std::vector<UniformIR>& uniforms,
                               const StageNames& names, const TextDialect& dialect) {
  for (size_t i = 0; i < uniforms.size(); ++i) {
    const auto& uniform = uniforms[i];
    const auto memberName = names.uniformMember(i);
    if (!Std140ArrayNeedsWidening(uniform.type, uniform.count)) {
      AppendUniformMember(out, uniform, memberName, dialect);
      continue;
    }
    out->append(dialect.indent);
    StageText::AppendParts(out, {TypeName(Std140WidenedElement(uniform.type)), " ", memberName, "[",
                                 std::to_string(uniform.count), "]"});
    out->append(PackOffset(uniform));
    out->append(";\n");
  }
}

void AppendUniformLocals(std::string* out, const std::vector<UniformIR>& uniforms,
                         const StageNames& names, const TextDialect& dialect) {
  for (size_t i = 0; i < uniforms.size(); ++i) {
    const auto& uniform = uniforms[i];
    const auto memberName = names.uniformMember(i);
    StageText::AppendParts(out, {dialect.indent, TypeName(uniform.type), " ", uniform.name});
    if (uniform.count > 1) {
      StageText::AppendParts(out, {"[", std::to_string(uniform.count), "]"});
    }
    if (!Std140ArrayNeedsWidening(uniform.type, uniform.count)) {
      StageText::AppendParts(out, {" = ", memberName, ";\n"});
      continue;
    }
    StageText::AppendParts(
        out, {";\n", dialect.indent, "for (uint i = 0u; i < ", std::to_string(uniform.count),
              "u; ++i) {\n", dialect.indent, dialect.indent, uniform.name, "[i] = ", memberName,
              "[i].", Std140WidenedComponents(uniform.type), ";\n", dialect.indent, "}\n"});
  }
}

void AppendLocalDeclaration(std::string* out, const char* indent, const char* name, SLType type,
                            Precision, const char* initializer) {
  StageText::AppendParts(out, {indent, TypeName(type), " ", name});
  if (initializer == nullptr) {
    return;
  }
  out->append(initializer[0] == '\0' ? " = " : " ");
  out->append(initializer);
}

void AppendSample(std::string* out, const SamplerNames& names, const std::string& coord) {
  StageText::AppendParts(out, {names.texture, ".Sample(", names.sampler, ", ", coord, ")"});
}

TextDialect MakeDialect() {
  TextDialect dialect = {};
  dialect.language = LANGUAGE;
  dialect.expandScalarBroadcast = true;
  dialect.reversedMatrixProduct = "mul";
  dialect.isReserved = IsReservedName;
  dialect.format = ShaderCodeFormat::HLSL;
  dialect.uniformSlots[0] = VERTEX_UBO_BINDING_POINT;
  dialect.uniformSlots[1] = FRAGMENT_UBO_BINDING_POINT;
  dialect.attributeBinding = AttributeBinding::ByLocation;
  dialect.dumpName = "d3d12";
  dialect.dumpExtension = "hlsl";
  dialect.indent = "    ";
  dialect.positionTarget = "stage_output.position";
  dialect.flipPositionY = true;
  dialect.vertexNames = {"main", "VertexAttributes", "VertexOut", "stage_input", "stage_output"};
  dialect.fragmentNames = {"main", "FragmentIn", "stage_input"};
  dialect.positionMember = "position";
  dialect.samplerSuffix = "_sampler";
  dialect.uniformMemberPrefix = "ub_";
  dialect.discardStatement = "discard;";
  dialect.loopCounterPrefix = "int ";
  dialect.typedLocals = true;
  dialect.zeroInitializer = "= 0";
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  return dialect;
}

// Appends one member of a stage input or output struct: the dense location order as the TEXCOORD
// semantic.
void AppendStructMember(std::string* out, const TextDialect& dialect, const VaryingIR& varying) {
  out->append(dialect.indent);
  if (varying.flat) {
    out->append("nointerpolation ");
  }
  StageText::AppendParts(out, {TypeName(varying.type), " ", varying.name, " : TEXCOORD",
                               std::to_string(varying.location), ";\n"});
}

}  // namespace

const TextDialect& HLSLPrinter::Dialect() {
  static const TextDialect dialect = MakeDialect();
  return dialect;
}

std::string HLSLPrinter::PrintStage(const TextDialect& dialect, const StageShellInputs& inputs) {
  StageNames fallback;
  const auto* names = fallback.resolve(dialect, inputs);
  if (!names) {
    return {};
  }
  const auto declarations = CollectStageDeclarations(*inputs.interface, inputs.stage);
  if (!StageText::CanDeclare(dialect, declarations)) {
    return {};
  }
  const auto& uniforms = declarations.uniforms;
  const auto& samplers = declarations.samplers;
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = isVertex ? VertexUniformBlockName : FragmentUniformBlockName;

  std::string out = {};
  out.reserve(STAGE_RESERVE + inputs.body.size() + inputs.functions.size());
  // The translator's helper overloads arrive through the requires edge the bundle records on the
  // functions that need them, so a stage that calls none carries none.
  if (!uniforms.empty()) {
    AppendUniformBlockAt(&out, blockName, dialect.uniformSlots[isVertex ? 0 : 1]);
    AppendUniformBlockMembers(&out, uniforms, *names, dialect);
    out.append("};\n");
  }
  for (size_t i = 0; i < samplers.size(); ++i) {
    const auto& sampler = names->sampler(i);
    const auto slot = std::to_string(samplers[i].binding);
    StageText::AppendParts(
        &out, {"Texture2D<float4> ", sampler.texture, " : register(t", slot, ");\nSamplerState ",
               sampler.sampler, " : register(s", slot, ");\n"});
  }
  if (!samplers.empty()) {
    out.append("\n");
  }
  if (isVertex) {
    if (!declarations.attributes.empty()) {
      out.append("struct VertexAttributes {\n");
      for (const auto& attribute : declarations.attributes) {
        // The input layout numbers the slots by the attribute's shader location, which is the
        // dense per-vertex-then-per-instance order the pipeline descriptor carries.
        StageText::AppendParts(&out, {dialect.indent, TypeName(attribute.type), " ", attribute.name,
                                      " : TEXCOORD", std::to_string(attribute.location), ";\n"});
      }
      out.append("};\n\n");
    }
    out.append("struct VertexOut {\n");
    StageText::AppendParts(&out, {dialect.indent, "float4 position : SV_Position;\n"});
    for (const auto& varying : declarations.varyings) {
      AppendStructMember(&out, dialect, varying);
    }
    out.append("};\n\n");
  } else {
    out.append("struct FragmentIn {\n");
    StageText::AppendParts(&out, {dialect.indent, "float4 position : SV_Position;\n"});
    for (const auto& varying : declarations.varyings) {
      AppendStructMember(&out, dialect, varying);
    }
    out.append("};\n\n");
  }
  StageText::AppendSection(&out, inputs.functions);

  if (isVertex) {
    out.append("VertexOut main(");
    if (!declarations.attributes.empty()) {
      out.append("VertexAttributes stage_input");
    }
    out.append(") {\n");
    StageText::AppendParts(&out, {dialect.indent, "VertexOut stage_output = (VertexOut)0;\n"});
    StageText::AppendAttributeLocals(&out, dialect, declarations.attributes, "stage_input");
    AppendUniformLocals(&out, uniforms, *names, dialect);
    StageText::AppendZeroVaryingLocals(&out, dialect, declarations.varyings);
    out.append(inputs.body);
    StageText::AppendVaryingStores(&out, dialect, declarations.varyings, "stage_output");
    StageText::AppendParts(&out, {dialect.indent, "return stage_output;\n", "}\n"});
    return out;
  }
  out.append("float4 main(FragmentIn stage_input) : SV_Target {\n");
  StageText::AppendParts(&out, {dialect.indent, "float4 ", CUSTOM_COLOR_OUTPUT_NAME,
                                " = float4(0.0, 0.0, 0.0, 0.0);\n"});
  AppendUniformLocals(&out, uniforms, *names, dialect);
  StageText::AppendInputVaryingLocals(&out, dialect, declarations.varyings, "stage_input");
  out.append(inputs.body);
  StageText::AppendParts(&out, {dialect.indent, "return ", CUSTOM_COLOR_OUTPUT_NAME, ";\n", "}\n"});
  return out;
}

}  // namespace tgfx
