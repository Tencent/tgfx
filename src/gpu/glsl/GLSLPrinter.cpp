/////////////////////////////////////////////////////////////////////////////////////////////////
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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "GLSLPrinter.h"
#include "GLSLOperatorEmitter.h"
#include "core/utils/Log.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderBindingLayout.h"
#include "gpu/ShaderBuilder.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ShaderVar.h"
#include "gpu/ir/StageDeclarations.h"

namespace tgfx {
namespace {

void AppendSection(std::string* out, const std::string& section) {
  if (section.empty()) {
    return;
  }
  *out += section;
  *out += "\n";
}

std::string TypeModifierString(ShaderVar::TypeModifier t, ShaderStage stage) {
  switch (t) {
    case ShaderVar::TypeModifier::Attribute:
      return "in";
    case ShaderVar::TypeModifier::Varying:
      return stage == ShaderStage::Vertex ? "out" : "in";
    case ShaderVar::TypeModifier::FlatVarying:
      return stage == ShaderStage::Vertex ? "flat out" : "flat in";
    case ShaderVar::TypeModifier::Uniform:
      return "uniform";
    case ShaderVar::TypeModifier::Out:
      return "out";
    case ShaderVar::TypeModifier::InOut:
      return "inout";
    default:
      return "";
  }
}

constexpr std::pair<SLType, const char*> SLTypes[] = {
    {SLType::Void, "void"},
    {SLType::Float, "float"},
    {SLType::Float2, "vec2"},
    {SLType::Float3, "vec3"},
    {SLType::Float4, "vec4"},
    {SLType::Float2x2, "mat2"},
    {SLType::Float3x3, "mat3"},
    {SLType::Float4x4, "mat4"},
    {SLType::Half, "float"},
    {SLType::Half2, "vec2"},
    {SLType::Half3, "vec3"},
    {SLType::Half4, "vec4"},
    {SLType::Int, "int"},
    {SLType::Int2, "ivec2"},
    {SLType::Int3, "ivec3"},
    {SLType::Int4, "ivec4"},
    {SLType::Texture2DRectSampler, "sampler2DRect"},
    {SLType::TextureExternalSampler, "samplerExternalOES"},
    {SLType::Texture2DSampler, "sampler2D"},
};

std::string SLTypePrecision(SLType t) {
  switch (t) {
    case SLType::Float:
    case SLType::Float2:
    case SLType::Float3:
    case SLType::Float4:
    case SLType::Float2x2:
    case SLType::Float3x3:
    case SLType::Float4x4:
    case SLType::Int:
    case SLType::Int2:
    case SLType::Int3:
    case SLType::Int4:
      return "highp";
    case SLType::Half:
    case SLType::Half2:
    case SLType::Half3:
    case SLType::Half4:
      return "mediump";
    default:
      return "";
  }
}

std::string SLTypeString(SLType t) {
  for (const auto& pair : SLTypes) {
    if (pair.first == t) {
      return pair.second;
    }
  }
  return "";
}

std::string ShaderVarDeclaration(const ShaderVar& var, ShaderStage stage, const ShaderCaps* caps) {
  std::string ret = {};
  if (var.modifier() != ShaderVar::TypeModifier::None) {
    ret += TypeModifierString(var.modifier(), stage);
    ret += " ";
  }
  if (caps->usesPrecisionModifiers) {
    ret += SLTypePrecision(var.type());
    ret += " ";
  }
  ret += SLTypeString(var.type());
  ret += " ";
  ret += var.name();
  return ret;
}

std::string UniformBlockDeclaration(ShaderStage stage, const StageDeclarations& declarations,
                                    const ShaderCaps* caps) {
  if (declarations.uniforms.empty()) {
    return "";
  }
  std::string result = {};
  const std::string& blockName =
      stage == ShaderStage::Vertex ? VertexUniformBlockName : FragmentUniformBlockName;
  static const std::string INDENT_STR = "    ";  // 4 spaces
  result += "layout(std140) uniform " + blockName + " {\n";
  for (const auto& uniform : declarations.uniforms) {
    const std::string precision = caps->usesPrecisionModifiers ? SLTypePrecision(uniform.type) : "";
    result += INDENT_STR + precision + " " + SLTypeString(uniform.type) + " " + uniform.name;
    if (uniform.count > 1) {
      result += "[" + std::to_string(uniform.count) + "]";
    }
    result += ";\n";
  }
  result += "};\n";
  return result;
}

}  // namespace

std::string GLSLPrinter::PrintStage(const ProgramBuilder& programBuilder, ShaderStage stage,
                                    const InterfaceIR& interface, const ShaderBuilder& builder) {
  const auto declarations = CollectStageDeclarations(interface, stage);
  const auto* shaderCaps = programBuilder.getContext()->shaderCaps();
  std::string uniforms = builder.extraUniforms();
  uniforms += UniformBlockDeclaration(stage, declarations, shaderCaps);
  for (const auto& sampler : declarations.samplers) {
    ShaderVar var(sampler.name, sampler.type, ShaderVar::TypeModifier::Uniform);
    uniforms += ShaderVarDeclaration(var, stage, shaderCaps);
    uniforms += ";\n";
  }

  std::string inputs = {};
  std::string outputs = {};
  for (const auto& input : builder.inputVars()) {
    inputs += ShaderVarDeclaration(input, stage, shaderCaps);
    inputs += ";\n";
  }
  for (const auto& output : builder.outputVars()) {
    outputs += ShaderVarDeclaration(output, stage, shaderCaps);
    outputs += ";\n";
  }
  for (const auto& attribute : declarations.attributes) {
    ShaderVar var(attribute.name, attribute.type, ShaderVar::TypeModifier::Attribute);
    inputs += ShaderVarDeclaration(var, stage, shaderCaps);
    inputs += ";\n";
  }
  std::string& varyingTarget = stage == ShaderStage::Vertex ? outputs : inputs;
  for (const auto& varying : declarations.varyings) {
    ShaderVar var(
        varying.name, varying.type,
        varying.flat ? ShaderVar::TypeModifier::FlatVarying : ShaderVar::TypeModifier::Varying);
    varyingTarget += ShaderVarDeclaration(var, stage, shaderCaps);
    varyingTarget += ";\n";
  }

  std::string out = {};
  AppendSection(&out, builder.versionDecl());
  AppendSection(&out, builder.extensions());
  AppendSection(&out, builder.definitions());
  AppendSection(&out, builder.precisionQualifier());
  AppendSection(&out, uniforms);
  AppendSection(&out, inputs);
  AppendSection(&out, outputs);
  AppendSection(&out, builder.functions());
  AppendSection(&out, builder.mainHeader());
  // The assembled body carries no closing brace: the printer that opens the function shell also
  // closes it, so the MSL and WGSL shells can append their own epilogues before the brace.
  AppendSection(&out, builder.code() + "}\n");
  return out;
}

}  // namespace tgfx
