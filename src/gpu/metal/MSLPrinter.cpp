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

void AppendUniformBlockOpen(std::string* out, const char* blockName) {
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

void AppendSampleLod(std::string* out, const std::string& sampler, const std::string& coord,
                     const std::string& level) {
  StageText::AppendParts(out,
                         {sampler, "_t.sample(", sampler, "_s, ", coord, ", level(", level, "))"});
}

void AppendFetch(std::string* out, const std::string& sampler, const std::string& coord,
                 const std::string& level) {
  StageText::AppendParts(out, {sampler, "_t.read(uint2(", coord, "), uint(", level, "))"});
}

void AppendSampleGrad(std::string* out, const std::string& sampler, const std::string& coord,
                      const std::string& dPdx, const std::string& dPdy) {
  StageText::AppendParts(out, {sampler, "_t.sample(", sampler, "_s, ", coord, ", gradient2d(", dPdx,
                               ", ", dPdy, "))"});
}

void AppendTextureSize(std::string* out, const std::string& sampler, const std::string& level) {
  StageText::AppendParts(out, {"int2(", sampler, "_t.get_width(uint(", level, ")), ", sampler,
                               "_t.get_height(uint(", level, ")))"});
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
  dialect.appendSampleLod = AppendSampleLod;
  dialect.appendFetch = AppendFetch;
  dialect.appendSampleGrad = AppendSampleGrad;
  dialect.appendTextureSize = AppendTextureSize;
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

/// MSL lays a struct out by its own rules, so a block whose std140 offsets MSL cannot reproduce on
/// its own is planned here: a vec3 the next member follows at +12 is spelled packed, and a member
/// MSL would start early gets explicit padding ahead of it.
struct MslMemberPlan {
  bool packed = false;
  uint32_t padBefore = 0;
};

struct MslLayout {
  uint32_t size = 0;
  uint32_t alignment = 0;
};

/// MSL's natural size and alignment. A packed vector takes 12 bytes and aligns to 4, which is what
/// lets the next member follow a vec3 at +12 the way std140 does.
MslLayout NaturalLayout(SLType type, bool packed) {
  switch (type) {
    case SLType::Float:
    case SLType::Int:
      return {4, 4};
    case SLType::Float2:
    case SLType::Int2:
      return {8, 8};
    case SLType::Float3:
    case SLType::Int3:
      return packed ? MslLayout{12, 4} : MslLayout{16, 16};
    case SLType::Float4:
    case SLType::Int4:
      return {16, 16};
    case SLType::Float2x2:
      return {16, 8};
    case SLType::Float3x3:
      return {48, 16};
    case SLType::Float4x4:
      return {64, 16};
    default:
      return {};
  }
}

uint32_t RoundUpTo(uint32_t value, uint32_t alignment) {
  return alignment == 0 ? value : (value + alignment - 1) / alignment * alignment;
}

/// Walks the members with the IR offsets in hand and picks the spelling that keeps every member
/// where the IR put it. Returns false when no spelling places a member at its offset: the shell
/// then fails instead of emitting a struct whose members read from the wrong bytes.
bool PlanMslUniforms(const std::vector<UniformIR>& uniforms, std::vector<MslMemberPlan>* plan,
                     std::string* error) {
  plan->assign(uniforms.size(), MslMemberPlan{});
  uint32_t cursor = 0;
  for (size_t index = 0; index < uniforms.size(); ++index) {
    const auto& uniform = uniforms[index];
    const bool packable =
        uniform.count < 2 && (uniform.type == SLType::Float3 || uniform.type == SLType::Int3);
    bool placed = false;
    for (const bool packed : {false, true}) {
      if (packed && !packable) {
        break;
      }
      const auto layout = NaturalLayout(uniform.type, packed);
      if (layout.size == 0) {
        break;
      }
      const auto natural = RoundUpTo(cursor, layout.alignment);
      if (natural > uniform.offset) {
        continue;
      }
      // A vec3 MSL would give 16 bytes overlaps the member std140 packs right behind it, so the
      // packed spelling is the one that keeps the block on the IR offsets. Looking ahead here is
      // what the greedy choice misses: the vec3 itself always fits, its follower does not.
      if (!packed && packable && index + 1 < uniforms.size() &&
          uniforms[index + 1].offset < uniform.offset + layout.size) {
        continue;
      }
      (*plan)[index].packed = packed;
      (*plan)[index].padBefore = uniform.offset - natural;
      const auto element =
          uniform.count < 2 ? layout.size : RoundUpTo(layout.size, layout.alignment);
      cursor = uniform.offset + element * (uniform.count < 2 ? 1 : uniform.count);
      placed = true;
      break;
    }
    if (!placed) {
      if (error != nullptr) {
        *error = "Metal cannot place the uniform '" + uniform.name + "' at offset " +
                 std::to_string(uniform.offset);
      }
      return false;
    }
  }
  return true;
}

/// The uniform block struct, with the packed spellings and the padding the plan asks for.
void AppendMslUniformBlock(std::string* out, const TextDialect& dialect, const char* blockName,
                           const std::vector<UniformIR>& uniforms,
                           const std::vector<MslMemberPlan>& plan) {
  StageText::AppendParts(out, {"struct ", blockName, " {\n"});
  for (size_t index = 0; index < uniforms.size(); ++index) {
    const auto& uniform = uniforms[index];
    if (plan[index].padBefore > 0) {
      StageText::AppendParts(out, {dialect.indent, "char _m", std::to_string(index), "_pad[",
                                   std::to_string(plan[index].padBefore), "];\n"});
    }
    out->append(dialect.indent);
    if (plan[index].packed) {
      StageText::AppendParts(out, {uniform.type == SLType::Int3 ? "packed_int3" : "packed_float3",
                                   " ", uniform.name, ";\n"});
      continue;
    }
    StageText::AppendArrayType(out, dialect, uniform.type, uniform.count);
    StageText::AppendParts(out, {" ", uniform.name, ";\n"});
  }
  out->append(dialect.uniformBlockClose);
}

/// The locals that copy the block members into plain values. A packed member is converted here,
/// once, so the body reads an ordinary vector.
void AppendMslUniformLocals(std::string* out, const TextDialect& dialect,
                            const std::vector<UniformIR>& uniforms, const char* source,
                            const std::vector<MslMemberPlan>& plan) {
  if (source == nullptr) {
    return;
  }
  for (size_t index = 0; index < uniforms.size(); ++index) {
    const auto& uniform = uniforms[index];
    out->append(dialect.indent);
    StageText::AppendArrayType(out, dialect, uniform.type, uniform.count);
    StageText::AppendParts(out, {" ", uniform.name, " = "});
    if (plan[index].packed) {
      StageText::AppendParts(out, {TypeName(uniform.type), "("});
    }
    StageText::AppendParts(out, {source, uniform.name});
    if (plan[index].packed) {
      out->append(")");
    }
    out->append(";\n");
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
  const char* blockName = StageText::UniformBlockNameOf(*inputs.interface, inputs.stage);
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
  // The plan only changes the text when Metal's own layout cannot reproduce the IR offsets; a
  // block it reproduces keeps the shared spelling, so nothing else in the shell moves.
  std::vector<MslMemberPlan> plan = {};
  std::string planError = {};
  if (!PlanMslUniforms(uniforms, &plan, &planError)) {
    return {};
  }
  bool planned = false;
  for (const auto& member : plan) {
    planned = planned || member.packed || member.padBefore > 0;
  }
  if (planned) {
    AppendMslUniformBlock(&out, dialect, blockName, uniforms, plan);
  } else {
    StageText::AppendUniformBlock(&out, dialect, blockName, inputs.stage, uniforms);
  }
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
    if (planned) {
      AppendMslUniformLocals(&out, dialect, uniforms, uniformSource, plan);
    } else {
      StageText::AppendUniformLocals(&out, dialect, uniforms, uniformSource);
    }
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
  if (planned) {
    AppendMslUniformLocals(&out, dialect, uniforms, uniformSource, plan);
  } else {
    StageText::AppendUniformLocals(&out, dialect, uniforms, uniformSource);
  }
  out.append(inputs.body);
  StageText::AppendParts(
      &out,
      {dialect.indent, "out.", CUSTOM_COLOR_OUTPUT_NAME, " = ", CUSTOM_COLOR_OUTPUT_NAME, ";\n",
       dialect.indent, "out.sample_mask = tgfxSampleMask;\n", dialect.indent, "return out;\n"});
  out.append("}\n");
  return out;
}

}  // namespace tgfx
