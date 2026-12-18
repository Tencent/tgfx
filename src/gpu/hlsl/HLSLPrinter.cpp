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
#include "gpu/printers/HLSLDialect.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

constexpr size_t STAGE_RESERVE = 4096;

const char* TypeName(SLType type) {
  const char* name = ShellTypeName(ShaderLibraryLanguage::HLSL, type);
  // The interface validation rejects a type no shell can spell, so the fallback is unreachable.
  DEBUG_ASSERT(name != nullptr);
  return name != nullptr ? name : "float4";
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
  return HLSLDialect();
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
  const char* blockName = StageText::UniformBlockNameOf(*inputs.interface, inputs.stage);
  const char* uniformSource =
      isVertex ? dialect.vertexUniformSource : dialect.fragmentUniformSource;

  std::string out = {};
  out.reserve(STAGE_RESERVE + inputs.body.size() + inputs.functions.size());
  // The translator's helper overloads arrive through the requires edge the bundle records on the
  // functions that need them, so a stage that calls none carries none.
  StageText::AppendUniformBlock(&out, dialect, blockName, inputs.stage, uniforms);
  for (const auto& sampler : samplers) {
    const auto slot = std::to_string(sampler.binding);
    StageText::AppendParts(
        &out, {"Texture2D<float4> ", sampler.name, " : register(t", slot, ");\nSamplerState ",
               sampler.name, "_sampler : register(s", slot, ");\n"});
  }
  if (!samplers.empty()) {
    out.append("\n");
    // HLSL reads a texture's size through out parameters: the helper the body calls for a
    // textureSize query is declared here, once per stage, whenever a sampler is present.
    StageText::AppendParts(
        &out, {"int2 tgfxTextureSize(Texture2D<float4> t, uint l) {\n", dialect.indent,
               "uint w = 0;\n", dialect.indent, "uint h = 0;\n", dialect.indent,
               "t.GetDimensions(l, w, h);\n", dialect.indent, "return int2(w, h);\n}\n\n"});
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
