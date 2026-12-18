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

#include "gpu/printers/HLSLDialect.h"
#include <cstdint>
#include <string>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"

namespace tgfx {
namespace {

constexpr ShaderLibraryLanguage LANGUAGE = ShaderLibraryLanguage::HLSL;

const char* TypeName(SLType type) {
  const char* name = ShellTypeName(LANGUAGE, type);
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

void AppendUniformBlockAt(std::string* out, const char* blockName, int slot) {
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

void AppendSampleLod(std::string* out, const std::string& sampler, const std::string& coord,
                     const std::string& level) {
  StageText::AppendParts(
      out, {sampler, ".SampleLevel(", sampler, "_sampler, ", coord, ", ", level, ")"});
}

void AppendFetch(std::string* out, const std::string& sampler, const std::string& coord,
                 const std::string& level) {
  StageText::AppendParts(out, {sampler, ".Load(int3(", coord, ", ", level, "))"});
}

void AppendSampleGrad(std::string* out, const std::string& sampler, const std::string& coord,
                      const std::string& dPdx, const std::string& dPdy) {
  StageText::AppendParts(
      out, {sampler, ".SampleGrad(", sampler, "_sampler, ", coord, ", ", dPdx, ", ", dPdy, ")"});
}

// HLSL reads a texture's size through out parameters, so the query is a helper the shell declares
// beside the samplers rather than an expression of its own.
void AppendTextureSize(std::string* out, const std::string& sampler, const std::string& level) {
  StageText::AppendParts(out, {"tgfxTextureSize(", sampler, ", ", level, ")"});
}

TextDialect MakeDialect() {
  TextDialect dialect = {};
  dialect.language = LANGUAGE;
  dialect.format = ShaderCodeFormat::HLSL;
  dialect.uniformSlots[0] = VERTEX_UBO_BINDING_POINT;
  dialect.uniformSlots[1] = FRAGMENT_UBO_BINDING_POINT;
  dialect.attributeBinding = AttributeBinding::ByLocation;
  dialect.dumpName = "d3d12";
  dialect.dumpExtension = "hlsl";
  dialect.indent = "    ";
  dialect.positionTarget = "stage_output.position";
  dialect.flipPositionY = true;
  dialect.shellLocals[0] = "stage_input";
  dialect.shellLocals[1] = "stage_output";
  dialect.shellLocalCount = 2;
  dialect.discardStatement = "discard;";
  dialect.loopCounterPrefix = "int ";
  dialect.typedLocals = true;
  dialect.zeroInitializer = "= 0";
  dialect.vertexUniformSource = "ub_";
  dialect.fragmentUniformSource = "ub_";
  dialect.openUniformBlockAt = AppendUniformBlockAt;
  dialect.appendUniformMember = AppendUniformMember;
  dialect.arrayTypeName = ArrayTypeName;
  dialect.arrayDimensionPlacement = ArrayDimensionPlacement::AfterName;
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  dialect.appendSampleLod = AppendSampleLod;
  dialect.appendFetch = AppendFetch;
  dialect.appendSampleGrad = AppendSampleGrad;
  dialect.appendTextureSize = AppendTextureSize;
  dialect.samplerArguments = SamplerArguments;
  return dialect;
}

}  // namespace

/// The HLSL dialect the body printer and the Direct3D shell share. It sits outside the D3D12
/// backend directory so a build without that backend still spells HLSL bodies with the production
/// dialect instead of a copy that can drift from it.
const TextDialect& HLSLDialect() {
  static const TextDialect dialect = MakeDialect();
  return dialect;
}

}  // namespace tgfx
