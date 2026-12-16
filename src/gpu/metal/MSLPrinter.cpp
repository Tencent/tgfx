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

#include "MSLPrinter.h"
#include <set>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "tgfx/gpu/RenderPipeline.h"

namespace tgfx {
namespace {

constexpr size_t STAGE_RESERVE = 4096;
constexpr ShaderLibraryLanguage LANGUAGE = ShaderLibraryLanguage::MSL;

const char* TypeName(SLType type) {
  const char* name = ShellTypeName(LANGUAGE, type);
  // The translator's array wrapper and the shell types cover the set a shell declares. The
  // interface validation rejects a type outside that set, so the fallback is unreachable.
  DEBUG_ASSERT(name != nullptr);
  return name != nullptr ? name : "float4";
}

void AppendUniformBlockOpen(std::string* out, const char* blockName, int) {
  StageText::AppendParts(out, {"struct ", blockName, " {\n"});
}

void AppendUniformMember(std::string* out, const UniformIR& uniform, const TextDialect& dialect) {
  out->append(dialect.indent);
  StageText::AppendArrayType(out, dialect, uniform.type, uniform.count);
  StageText::AppendParts(out, {" ", uniform.name, ";\n"});
}

std::string ArrayTypeName(SLType type, uint32_t count) {
  // The wrapper the translator emits beside the functions: a cbuffer member cannot be a plain
  // array when it travels through a constant buffer.
  return std::string("spvUnsafeArray<") + TypeName(type) + ", " + std::to_string(count) + ">";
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

// The texture and its sampler state reach an operator as two parameters, spelled the way the entry
// point's parameter list declares them.
std::string SamplerArguments(const std::string& name) {
  return name + "_t, " + name + "_s";
}

// The read is a method on the texture that takes the sampler state. The entry point's parameter
// list spells the pair as the name with _t and _s, so the call derives the same two names.
void AppendSample(std::string* out, const std::string& sampler, const std::string& coord) {
  StageText::AppendParts(out, {sampler, "_t.sample(", sampler, "_s, ", coord, ")"});
}

TextDialect MakeDialect() {
  TextDialect dialect = {};
  dialect.language = LANGUAGE;
  dialect.format = ShaderCodeFormat::MSL;
  dialect.uniformSlots[0] = 0;
  dialect.uniformSlots[1] = 0;
  dialect.attributeBinding = AttributeBinding::ByName;
  dialect.dumpName = "metal";
  dialect.dumpExtension = "metal";
  dialect.indent = "    ";
  dialect.positionTarget = "out.position";
  dialect.flipPositionY = true;
  dialect.shellLocals[0] = "in";
  dialect.shellLocals[1] = "out";
  dialect.shellLocals[2] = "vb";
  dialect.shellLocals[3] = "fb";
  dialect.shellLocals[4] = "tgfx_DstColor";
  dialect.shellLocalCount = 5;
  dialect.discardStatement = "discard_fragment();";
  dialect.loopCounterPrefix = "int ";
  dialect.typedLocals = true;
  dialect.zeroInitializer = "= {}";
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

/// Appends one varying member of a stage input or output struct.
void AppendVaryingMember(std::string* out, const TextDialect& dialect, const VaryingIR& varying) {
  StageText::AppendParts(out, {dialect.indent, TypeName(varying.type), " ", varying.name});
  if (varying.flat) {
    out->append(" [[flat]]");
  }
  out->append(";\n");
}

/// Appends the samplers of the entry point's parameter list: the texture and its sampler state
/// share one slot.
void AppendSamplerParameters(std::string* out, const std::vector<SamplerIR>& samplers) {
  for (size_t index = 0; index < samplers.size(); ++index) {
    const auto& sampler = samplers[index];
    if (index > 0) {
      out->append(", ");
    }
    const auto slot = std::to_string(sampler.binding);
    StageText::AppendParts(out, {"texture2d<float> ", sampler.name, "_t [[texture(", slot,
                                 ")]], sampler ", sampler.name, "_s [[sampler(", slot, ")]]"});
  }
}

/// Whether any uniform declares an array, which is the one place the translator's array wrapper
/// type is referenced: the wrapper is spelled for the uniform block's member, and a stage without
/// an array member never names it.
bool AnyUniformIsArray(const std::vector<UniformIR>& uniforms) {
  for (const auto& uniform : uniforms) {
    if (uniform.count > 1) {
      return true;
    }
  }
  return false;
}

}  // namespace

const TextDialect& MSLPrinter::Dialect() {
  static const TextDialect dialect = MakeDialect();
  return dialect;
}

std::string MSLPrinter::PrintStage(const TextDialect& dialect, const StageShellInputs& inputs) {
  const auto declarations = CollectStageDeclarations(*inputs.interface, inputs.stage);
  const auto& uniforms = declarations.uniforms;
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = isVertex ? VertexUniformBlockName : FragmentUniformBlockName;
  const char* uniformSource =
      isVertex ? dialect.vertexUniformSource : dialect.fragmentUniformSource;

  std::string out = {};
  out.reserve(STAGE_RESERVE + inputs.body.size() + inputs.functions.size());
  out.append("#include <metal_stdlib>\n#include <simd/simd.h>\n\nusing namespace metal;\n\n");
  // The array wrapper the translator emits for an array uniform has to precede the struct that
  // declares it, so this stage pulls it here and only when its uniform block declares one. The
  // per-function helpers the translator emitted (the GLSL mod() is the one that occurs) arrive
  // through the requires edge the bundle records on each function that needs one, which places
  // them ahead of that function rather than ahead of every struct.
  std::set<std::string> emitted = {};
  if (AnyUniformIsArray(uniforms)) {
    std::string arraySupport = {};
    if (!ShaderLibraryBundle::Get().appendFunction(LANGUAGE, "__msl_array_support__", &emitted,
                                                   &arraySupport)) {
      // The wrapper precedes every struct that declares an array uniform; a missing entry would
      // surface as a driver error inside the generated text.
      return {};
    }
    StageText::AppendSection(&out, arraySupport);
  }
  StageText::AppendUniformBlock(&out, dialect, blockName, inputs.stage, uniforms);
  if (isVertex) {
    if (!declarations.attributes.empty()) {
      StageText::AppendParts(&out, {"struct VertexAttributes {\n"});
      for (const auto& attribute : declarations.attributes) {
        StageText::AppendParts(
            &out, {dialect.indent, TypeName(attribute.type), " ", attribute.name, " [[attribute(",
                   std::to_string(attribute.location), ")]];\n"});
      }
      out.append("};\n\n");
    }
    out.append("struct VertexOut {\n");
    StageText::AppendParts(&out, {dialect.indent, "float4 position [[position]];\n"});
    for (const auto& varying : declarations.varyings) {
      AppendVaryingMember(&out, dialect, varying);
    }
    out.append("};\n\n");
  } else {
    out.append("struct FragmentIn {\n");
    StageText::AppendParts(&out, {dialect.indent, "float4 position [[position]];\n"});
    for (const auto& varying : declarations.varyings) {
      AppendVaryingMember(&out, dialect, varying);
    }
    out.append("};\n\n");
  }
  StageText::AppendSection(&out, inputs.functions);

  if (isVertex) {
    out.append("vertex VertexOut main0(");
    if (!declarations.attributes.empty()) {
      out.append("VertexAttributes in [[stage_in]]");
    }
    if (!uniforms.empty()) {
      StageText::AppendParts(&out,
                             {declarations.attributes.empty() ? "" : ", ", "constant ", blockName,
                              "& vb [[buffer(", std::to_string(dialect.uniformSlots[0]), ")]]"});
    }
    out.append(") {\n");
    StageText::AppendParts(&out, {dialect.indent, "VertexOut out = {};\n"});
    StageText::AppendAttributeLocals(&out, dialect, declarations.attributes, "in");
    StageText::AppendUniformLocals(&out, dialect, uniforms, uniformSource);
    StageText::AppendZeroVaryingLocals(&out, dialect, declarations.varyings);
    out.append(inputs.body);
    StageText::AppendVaryingStores(&out, dialect, declarations.varyings, "out");
    StageText::AppendParts(&out, {dialect.indent, "return out;\n", "}\n"});
    return out;
  }

  // Metal's programmable blending wants the color as an output struct member and the fetched
  // destination as a separate [[color(0)]] input (the shape SPIRV-Cross emits); a single inout
  // parameter compiles but its write never lands. The coverage member carries the pipeline's
  // sample mask: Metal has no fixed-function alternative, so every fragment shader writes it.
  StageText::AppendParts(&out, {"constant uint tgfxSampleMask [[function_constant(",
                                std::to_string(SampleMaskFunctionConstantIndex), ")]];\n\n"});
  StageText::AppendParts(
      &out, {"struct main0_out {\n", dialect.indent, "float4 ", CUSTOM_COLOR_OUTPUT_NAME,
             " [[color(0)]];\n", dialect.indent, "uint sample_mask [[sample_mask]];\n", "};\n\n"});
  out.append("fragment main0_out main0(");
  out.append("FragmentIn in [[stage_in]]");
  if (!uniforms.empty() || !declarations.samplers.empty()) {
    out.append(", ");
  }
  if (!uniforms.empty()) {
    StageText::AppendParts(&out, {"constant ", blockName, "& fb [[buffer(",
                                  std::to_string(dialect.uniformSlots[1]), ")]]"});
    if (!declarations.samplers.empty()) {
      out.append(", ");
    }
  }
  AppendSamplerParameters(&out, declarations.samplers);
  if (inputs.readsDestinationColor) {
    out.append(", float4 tgfx_DstColor [[color(0)]]");
  }
  out.append(") {\n");
  StageText::AppendParts(&out, {dialect.indent, "main0_out out = {};\n"});
  if (inputs.readsDestinationColor) {
    StageText::AppendParts(
        &out, {dialect.indent, "float4 ", CUSTOM_COLOR_OUTPUT_NAME, " = tgfx_DstColor;\n"});
  } else {
    StageText::AppendParts(
        &out, {dialect.indent, "float4 ", CUSTOM_COLOR_OUTPUT_NAME, " = float4(0.0);\n"});
  }
  StageText::AppendInputVaryingLocals(&out, dialect, declarations.varyings, "in");
  StageText::AppendUniformLocals(&out, dialect, uniforms, uniformSource);
  out.append(inputs.body);
  StageText::AppendParts(
      &out,
      {dialect.indent, "out.", CUSTOM_COLOR_OUTPUT_NAME, " = ", CUSTOM_COLOR_OUTPUT_NAME, ";\n",
       dialect.indent, "out.sample_mask = tgfxSampleMask;\n", dialect.indent, "return out;\n"});
  out.append("}\n");
  return out;
}

}  // namespace tgfx
