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
#include <set>
#include <vector>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

constexpr size_t kStageReserve = 4096;
constexpr ShaderLibraryLanguage kLanguage = ShaderLibraryLanguage::HLSL;

const char* TypeName(SLType type) {
  const char* name = ShellTypeName(kLanguage, type);
  // The interface validation rejects a type no shell can spell, so the fallback is unreachable.
  DEBUG_ASSERT(name != nullptr);
  return name != nullptr ? name : "float4";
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

void AppendUniformBlockOpen(std::string* out, const char* blockName, int slot) {
  StageText::AppendParts(out,
                         {"cbuffer ", blockName, " : register(b", std::to_string(slot), ") {\n"});
}

void AppendUniformMember(std::string* out, const UniformIR& uniform, const TextDialect& dialect) {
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
  StageText::AppendParts(out, {TypeName(uniform.type), " ub_", uniform.name});
  if (uniform.count > 1) {
    out->append("[" + std::to_string(uniform.count) + "]");
  }
  out->append(PackOffset(uniform));
  out->append(";\n");
}

std::string ArrayTypeName(SLType type, uint32_t count) {
  return std::string(TypeName(type)) + "[" + std::to_string(count) + "]";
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

// The texture and its sampler state reach an operator as two parameters, spelled the way the shell
// declares them.
std::string SamplerArguments(const std::string& name) {
  return name + ", " + name + "_sampler";
}

// The read is a method on the texture that takes the sampler state. The shell declares the pair
// as the name and the name with _sampler, so the call derives the same two names.
void AppendSample(std::string* out, const std::string& sampler, const std::string& coord) {
  StageText::AppendParts(out, {sampler, ".Sample(", sampler, "_sampler, ", coord, ")"});
}

TextDialect MakeDialect() {
  TextDialect dialect = {};
  dialect.language = kLanguage;
  dialect.format = ShaderCodeFormat::HLSL;
  dialect.uniformSlots[0] = VERTEX_UBO_BINDING_POINT;
  dialect.uniformSlots[1] = FRAGMENT_UBO_BINDING_POINT;
  dialect.attributeBinding = AttributeBinding::ByLocation;
  dialect.dumpName = "d3d12";
  dialect.dumpExtension = "hlsl";
  dialect.indent = "    ";
  dialect.positionTarget = "stage_output.position";
  dialect.flipPositionY = true;
  dialect.discardStatement = "discard;";
  dialect.loopCounterPrefix = "int ";
  dialect.typedLocals = true;
  dialect.zeroInitializer = "= 0";
  dialect.vertexUniformSource = "ub_";
  dialect.fragmentUniformSource = "ub_";
  dialect.openUniformBlock = AppendUniformBlockOpen;
  dialect.appendUniformMember = AppendUniformMember;
  dialect.arrayTypeName = ArrayTypeName;
  dialect.arrayDimensionPlacement = ArrayDimensionPlacement::AfterName;
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  dialect.samplerArguments = SamplerArguments;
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
  const auto declarations = CollectStageDeclarations(*inputs.interface, inputs.stage);
  const auto& uniforms = declarations.uniforms;
  // A sampler may be registered more than once (two processors sharing one binding); the shell
  // declares each name once and a call site expands it once.
  std::vector<SamplerIR> samplers = {};
  std::set<std::string> samplerNames = {};
  for (const auto& sampler : declarations.samplers) {
    if (samplerNames.insert(sampler.name).second) {
      samplers.push_back(sampler);
    }
  }
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = isVertex ? VertexUniformBlockName : FragmentUniformBlockName;
  const int blockRegister = isVertex ? VERTEX_UBO_BINDING_POINT : FRAGMENT_UBO_BINDING_POINT;
  const char* uniformSource =
      isVertex ? dialect.vertexUniformSource : dialect.fragmentUniformSource;

  std::string out = {};
  out.reserve(kStageReserve + inputs.body.size() + inputs.functions.size());
  // The support types the translator emitted travel once, ahead of the functions that use them.
  std::set<std::string> emitted = {};
  std::string supportText = {};
  if (!ShaderLibraryBundle::Get().appendFunction(kLanguage, "__hlsl_support__", &emitted,
                                                 &supportText)) {
    // The support types precede every function that uses them; a missing entry would surface as a
    // driver error inside the generated text.
    return {};
  }
  StageText::AppendSection(&out, supportText);
  StageText::AppendUniformBlock(&out, dialect, blockName, blockRegister, uniforms);
  for (const auto& sampler : samplers) {
    const auto slot = std::to_string(sampler.binding);
    StageText::AppendParts(
        &out, {"Texture2D<float4> ", sampler.name, " : register(t", slot, ");\nSamplerState ",
               sampler.name, "_sampler : register(s", slot, ");\n"});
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
    StageText::AppendUniformLocals(&out, dialect, uniforms, uniformSource);
    StageText::AppendZeroVaryingLocals(&out, dialect, declarations.varyings);
    out.append(inputs.body);
    StageText::AppendVaryingStores(&out, dialect, declarations.varyings, "stage_output");
    StageText::AppendParts(&out, {dialect.indent, "return stage_output;\n", "}\n"});
    return out;
  }
  out.append("float4 main(FragmentIn stage_input) : SV_Target {\n");
  StageText::AppendParts(&out, {dialect.indent, "float4 ", CUSTOM_COLOR_OUTPUT_NAME,
                                " = float4(0.0, 0.0, 0.0, 0.0);\n"});
  StageText::AppendUniformLocals(&out, dialect, uniforms, uniformSource);
  StageText::AppendInputVaryingLocals(&out, dialect, declarations.varyings, "stage_input");
  out.append(inputs.body);
  StageText::AppendParts(&out, {dialect.indent, "return ", CUSTOM_COLOR_OUTPUT_NAME, ";\n", "}\n"});
  return out;
}

}  // namespace tgfx
