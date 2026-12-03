////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
////////////////////////////////////////////////////////////////////////////////////////////////

#include "HLSLPrinter.h"
#include <set>
#include <string>
#include <vector>
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/ShaderBindingLayout.h"
#include "gpu/ShaderBuilder.h"
#include "gpu/ir/ShaderLanguageNaming.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

constexpr char Indent[] = "    ";

/// The HLSL spelling of a shell declaration. The arithmetic types come from the shared naming
/// table; the entries below cover what only a shell declares (half precision and the sampler
/// textures) plus the fallback for a type the body never declares.
const char* HlslTypeName(SLType type) {
  if (const char* name = ValueTypeName(ShaderLibraryLanguage::HLSL, type)) {
    return name;
  }
  switch (type) {
    case SLType::Half:
      return "half";
    case SLType::Half2:
      return "half2";
    case SLType::Half3:
      return "half3";
    case SLType::Half4:
      return "half4";
    case SLType::Texture2DSampler:
    case SLType::Texture2DRectSampler:
    case SLType::TextureExternalSampler:
      return "Texture2D<float4>";
    default:
      return "float4";
  }
}

const char* ComponentOf(size_t index) {
  static const char* components[] = {"x", "y", "z", "w"};
  return components[index % 4];
}

/// The member's std140 placement as the packoffset that reproduces it. HLSL packs a float3 and a
/// following scalar into one register and a matrix by rows unless told otherwise; pinning every
/// member is what keeps the block byte-identical to what the CPU uploads.
std::string PackOffset(const UniformIR& uniform) {
  return " : packoffset(c" + std::to_string(uniform.offset / 16) + "." +
         ComponentOf((uniform.offset % 16) / 4) + ")";
}

void AppendSection(std::string* out, const std::string& section) {
  if (section.empty()) {
    return;
  }
  *out += section;
  *out += "\n";
}

std::string PrintStructMembers(const std::vector<VaryingIR>& varyings) {
  std::string out = {};
  for (const auto& varying : varyings) {
    out += Indent;
    if (varying.flat) {
      out += "nointerpolation ";
    }
    out += std::string(HlslTypeName(varying.type)) + " " + varying.name + " : TEXCOORD" +
           std::to_string(varying.location) + ";\n";
  }
  return out;
}

}  // namespace

std::string HLSLPrinter::PrintStage(const ProgramBuilder& programBuilder, ShaderStage stage,
                                    const InterfaceIR& interface, const ShaderBuilder& builder) {
  (void)programBuilder;
  const auto declarations = CollectStageDeclarations(interface, stage);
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
  const bool isVertex = stage == ShaderStage::Vertex;
  const char* blockName = isVertex ? VertexUniformBlockName : FragmentUniformBlockName;
  const int blockRegister = isVertex ? VERTEX_UBO_BINDING_POINT : FRAGMENT_UBO_BINDING_POINT;

  std::string out = {};
  // The support types the translator emitted travel once, ahead of the functions that use them.
  std::set<std::string> supportEmitted = {};
  std::string supportText = {};
  ShaderLibraryBundle::Get().appendFunction(ShaderLibraryLanguage::HLSL, "__hlsl_support__",
                                            &supportEmitted, &supportText);
  AppendSection(&out, supportText);

  if (!uniforms.empty()) {
    out += "cbuffer ";
    out += blockName;
    out += " : register(b";
    out += std::to_string(blockRegister);
    out += ") {\n";
    for (const auto& uniform : uniforms) {
      out += Indent;
      // Matrices are row-major and products spell mul(vector, matrix), the same form the
      // SPIRV-Cross route emits: equal math, but only the same operand order reproduces that
      // route's floating-point result bit for bit.
      if (uniform.type == SLType::Float2x2 || uniform.type == SLType::Float3x3 ||
          uniform.type == SLType::Float4x4) {
        out += "row_major ";
      }
      out += HlslTypeName(uniform.type);
      // The block's members carry a prefix and main copies them into plain locals: a cbuffer
      // member is implicitly const, and the operator library takes some of its parameters as
      // inout (a noise stitch offset, for one), which Direct3D refuses to bind to a global.
      out += " ub_";
      out += uniform.name;
      if (uniform.count > 1) {
        out += "[" + std::to_string(uniform.count) + "]";
      }
      out += PackOffset(uniform);
      out += ";\n";
    }
    out += "};\n\n";
  }

  if (!samplers.empty()) {
    for (size_t index = 0; index < samplers.size(); ++index) {
      const auto& sampler = samplers[index];
      const std::string slot = std::to_string(sampler.binding);
      out += "Texture2D<float4> " + sampler.name + " : register(t" + slot + ");\n";
      out += "SamplerState " + sampler.name + "_sampler : register(s" + slot + ");\n";
    }
    out += "\n";
  }

  if (isVertex) {
    if (!declarations.attributes.empty()) {
      out += "struct VertexAttributes {\n";
      for (const auto& attribute : declarations.attributes) {
        // The input layout numbers the slots by the attribute's shader location, which is the
        // dense per-vertex-then-per-instance order the pipeline descriptor carries.
        out += Indent + std::string(HlslTypeName(attribute.type)) + " " + attribute.name +
               " : TEXCOORD" + std::to_string(attribute.location) + ";\n";
      }
      out += "};\n\n";
    }
    out += "struct VertexOut {\n";
    out += std::string(Indent) + "float4 position : SV_Position;\n";
    out += PrintStructMembers(declarations.varyings);
    out += "};\n\n";
  } else {
    out += "struct FragmentIn {\n";
    out += std::string(Indent) + "float4 position : SV_Position;\n";
    out += PrintStructMembers(declarations.varyings);
    out += "};\n\n";
  }

  AppendSection(&out, builder.functions());

  const std::string& body = builder.code();

  if (isVertex) {
    out += "VertexOut main(";
    if (!declarations.attributes.empty()) {
      out += "VertexAttributes stage_input";
    }
    out += ") {\n";
    out += std::string(Indent) + "VertexOut stage_output = (VertexOut)0;\n";
    for (const auto& attribute : declarations.attributes) {
      out += Indent + std::string(HlslTypeName(attribute.type)) + " " + attribute.name +
             " = stage_input." + attribute.name + ";\n";
    }
    for (const auto& uniform : uniforms) {
      out += Indent + std::string(HlslTypeName(uniform.type)) + " " + uniform.name;
      if (uniform.count > 1) {
        out += "[" + std::to_string(uniform.count) + "]";
      }
      out += " = ub_" + uniform.name + ";\n";
    }
    for (const auto& varying : declarations.varyings) {
      out += Indent + std::string(HlslTypeName(varying.type)) + " " + varying.name + " = 0;\n";
    }
    out += body;
    for (const auto& varying : declarations.varyings) {
      out += std::string(Indent) + "stage_output." + varying.name + " = " + varying.name + ";\n";
    }
    out += std::string(Indent) + "return stage_output;\n}\n";
    return out;
  }

  out += "float4 main(FragmentIn stage_input) : SV_Target {\n";
  out += std::string(Indent) + "float4 ";
  out += CUSTOM_COLOR_OUTPUT_NAME;
  out += " = float4(0.0, 0.0, 0.0, 0.0);\n";
  for (const auto& uniform : uniforms) {
    out += Indent + std::string(HlslTypeName(uniform.type)) + " " + uniform.name;
    if (uniform.count > 1) {
      out += "[" + std::to_string(uniform.count) + "]";
    }
    out += " = ub_" + uniform.name + ";\n";
  }
  for (const auto& varying : declarations.varyings) {
    out += Indent + std::string(HlslTypeName(varying.type)) + " " + varying.name +
           " = stage_input." + varying.name + ";\n";
  }
  out += body;
  out += std::string(Indent) + "return ";
  out += CUSTOM_COLOR_OUTPUT_NAME;
  out += ";\n}\n";
  return out;
}

}  // namespace tgfx
