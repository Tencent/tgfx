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
#include "gpu/UniformLayout.h"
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

// MSL's own footprint for a block member. A float3 or an int3 takes 16 bytes inside a struct while
// std140 gives it 12; the packed spelling takes 12 with the scalar's alignment, which is what lets
// an emitted struct land on a std140 offset. Every other type the shell spells already agrees.
struct MslFootprint {
  uint32_t size = 0;
  uint32_t align = 1;
};

bool IsPackable(SLType type) {
  return type == SLType::Float3 || type == SLType::Int3;
}

MslFootprint NaturalFootprint(SLType type) {
  switch (type) {
    case SLType::Float:
    case SLType::Int:
      return {4, 4};
    case SLType::Float2:
    case SLType::Int2:
      return {8, 8};
    case SLType::Float3:
    case SLType::Int3:
      return {16, 16};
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
      return {0, 1};
  }
}

const char* PackedTypeName(SLType type) {
  return type == SLType::Int3 ? "packed_int3" : "packed_float3";
}

// One member's place in the emitted struct: the spelling it takes and the inert padding that has
// to precede it so MSL's own layout reaches the std140 offset the CPU upload wrote.
struct MslBlockMember {
  const UniformIR* uniform = nullptr;
  bool packed = false;
  bool widened = false;
  uint32_t padBefore = 0;
};

// Solves the emitted struct. A member MSL would carry past the next declared offset is packed, and
// a member whose declared offset sits farther than MSL's own packing reaches gets a char[] pad in
// front of it. An array whose std140 stride exceeds the element's natural size is declared with a
// four-component element, which strides at the same 16 bytes. A block this cannot represent falls
// back to the plain spelling, which is what the interface validation still refuses to let through.
bool SolveMslBlockLayout(const std::vector<UniformIR>& uniforms,
                         std::vector<MslBlockMember>* members) {
  members->clear();
  members->reserve(uniforms.size());
  uint32_t cursor = 0;
  for (size_t index = 0; index < uniforms.size(); ++index) {
    const auto& uniform = uniforms[index];
    if (uniform.size == 0) {
      // A hand-built interface carries no layout, so there is nothing to reproduce.
      return false;
    }
    auto footprint = NaturalFootprint(uniform.type);
    if (footprint.size == 0) {
      return false;
    }
    MslBlockMember member{&uniform};
    if (uniform.count > 1) {
      if (Std140ArrayNeedsWidening(uniform.type, uniform.count)) {
        if (uniform.arrayStride != 16) {
          // A stride no shell spells by widening; the validator refuses these today.
          return false;
        }
        member.widened = true;
        footprint = {16 * uniform.count, 16};
      } else if (uniform.arrayStride != 0 && uniform.arrayStride != footprint.size) {
        // An array whose std140 stride MSL cannot spell; the validator refuses these today.
        return false;
      } else {
        footprint.size *= uniform.count;
      }
    }
    const uint32_t nextOffset =
        index + 1 < uniforms.size() ? uniforms[index + 1].offset : uniform.offset + uniform.size;
    if (footprint.size > nextOffset - uniform.offset && uniform.count == 1 &&
        IsPackable(uniform.type)) {
      member.packed = true;
      footprint.size = 12;
      footprint.align = 4;
    }
    const uint32_t aligned = Std140AlignUp(cursor, footprint.align);
    if (uniform.offset > aligned) {
      member.padBefore = uniform.offset - aligned;
    } else if (uniform.offset < aligned) {
      // MSL would place the member past the offset the upload wrote.
      return false;
    }
    cursor = uniform.offset + footprint.size;
    members->push_back(member);
  }
  return true;
}

void AppendUniformBlockMembers(std::string* out, const std::vector<UniformIR>& uniforms,
                               const TextDialect& dialect) {
  std::vector<MslBlockMember> members = {};
  if (!SolveMslBlockLayout(uniforms, &members)) {
    for (const auto& uniform : uniforms) {
      AppendUniformMember(out, uniform, dialect);
    }
    return;
  }
  for (size_t index = 0; index < members.size(); ++index) {
    const auto& member = members[index];
    if (member.padBefore > 0) {
      StageText::AppendParts(out, {dialect.indent, "char _m", std::to_string(index), "_pad[",
                                   std::to_string(member.padBefore), "];\n"});
    }
    out->append(dialect.indent);
    if (member.packed) {
      StageText::AppendParts(
          out, {PackedTypeName(member.uniform->type), " ", member.uniform->name, ";\n"});
      continue;
    }
    if (member.widened) {
      StageText::AppendArrayType(out, dialect, Std140WidenedElement(member.uniform->type),
                                 member.uniform->count);
      StageText::AppendParts(out, {" ", member.uniform->name, ";\n"});
      continue;
    }
    StageText::AppendArrayType(out, dialect, member.uniform->type, member.uniform->count);
    StageText::AppendParts(out, {" ", member.uniform->name, ";\n"});
  }
}

void AppendUniformLocals(std::string* out, const std::vector<UniformIR>& uniforms,
                         const char* source, const TextDialect& dialect) {
  std::vector<MslBlockMember> members = {};
  const bool solved = SolveMslBlockLayout(uniforms, &members);
  for (size_t index = 0; index < uniforms.size(); ++index) {
    const auto& uniform = uniforms[index];
    StageText::AppendLocalHead(out, dialect, uniform.name.c_str(), uniform.type, uniform.count);
    if (solved && members[index].packed) {
      // A packed member widens back to the type the body reads.
      StageText::AppendParts(out,
                             {" = ", TypeName(uniform.type), "(", source, uniform.name, ");\n"});
      continue;
    }
    if (solved && members[index].widened) {
      // The member carries four-component elements; the local keeps the logical type and copies
      // the components it reads out of each one.
      StageText::AppendParts(
          out, {";\n", dialect.indent, "for (uint i = 0; i < ", std::to_string(uniform.count),
                "; ++i) {\n", dialect.indent, dialect.indent, uniform.name, "[i] = ", source,
                uniform.name, "[i].", Std140WidenedComponents(uniform.type), ";\n", dialect.indent,
                "}\n"});
      continue;
    }
    StageText::AppendParts(out, {" = ", source, uniform.name, ";\n"});
  }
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
  dialect.appendUniformBlockMembers = AppendUniformBlockMembers;
  dialect.appendUniformLocals = AppendUniformLocals;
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
