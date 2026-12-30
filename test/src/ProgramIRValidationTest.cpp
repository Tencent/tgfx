///////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <limits>
#include <memory>
#include "ProgramIRTestUtils.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/dump/ProgramIRDump.h"
#include "gpu/emit/OpValue.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/OperatorManifest.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/webgpu/WGSLDialect.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

// Stores a black color, so a program whose subject is the interface has a complete fragment stage.
void StoreBlack(ProgramIRBuilder* builder) {
  const auto zero = builder->CreateConstant(0.0f);
  builder->StoreColorOutput(builder->CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
}

// Replaces the first operand of the last node, the way a hand-built program would carry a dangling
// id. The tests compile without access control, so the builder's own table can be reached. MSVC
// has no equivalent of clang's -fno-access-control, so this helper and its callers only exist
// where the test target enables private access.
#ifdef TGFX_TEST_ACCESS_PRIVATE
void CorruptLastOperand(ProgramIRBuilder* builder, ShaderStage stage, ValueID operand) {
  auto& list = stage == ShaderStage::Vertex ? builder->state.ir.vertex : builder->state.ir.fragment;
  const auto& node = list.nodes.back();
  list.operandPool[node.operandOffset] = operand;
}

// Points one operand of the last node of the kind at another value, the way a hand-built program
// would carry a reference the builder never makes.
void CorruptLastOperandOfKind(ProgramIRBuilder* builder, ShaderStage stage, IRNodeKind kind,
                              size_t position, ValueID operand) {
  auto& list = stage == ShaderStage::Vertex ? builder->state.ir.vertex : builder->state.ir.fragment;
  for (size_t index = list.nodes.size(); index > 0; --index) {
    const auto& node = list.nodes[index - 1];
    if (node.kind == kind) {
      list.operandPool[node.operandOffset + position] = operand;
      return;
    }
  }
  ADD_FAILURE() << "the program carries no node of that kind";
}
#endif

}  // namespace

#ifdef TGFX_TEST_ACCESS_PRIVATE
TEST(ProgramIRValidationTest, ValidatesUniformArrayOperandsIndependently) {
  ProgramIRBuilder builder;
  auto array =
      builder.AddUniform({"table", SLType::Float4, Precision::High, ShaderStage::Fragment, 2});
  auto scalar =
      builder.AddUniform({"item", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  auto outside = builder.CreateIntConstant(2);
  auto element = builder.Index(array, builder.CreateIntConstant(1));
  builder.StoreColorOutput(element);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  auto& ir = builder.state.ir;
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  auto& stage = ir.fragment;
  auto& operands = stage.operandPool;
  const auto start = ir.NodeOf(element)->operandOffset;
  operands[start] = scalar;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  operands[start] = array;
  const auto validIndex = operands[start + 1];
  operands[start + 1] = outside;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  operands[start + 1] = validIndex;
  ir.fragment.operandPool[ir.fragment.nodes.back().operandOffset] = array;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
}
#endif

TEST(ProgramIRValidationTest, StageDeclarationsBorrowInterleavedUniformsInOrder) {
  InterfaceIR interface = {};
  interface.uniforms = {{"a", SLType::Float3, Precision::High, ShaderStage::Vertex},
                        {"b", SLType::Float2, Precision::High, ShaderStage::Fragment},
                        {"c", SLType::Float, Precision::High, ShaderStage::Vertex}};
  const auto vertex = CollectStageDeclarations(interface, ShaderStage::Vertex);
  const auto fragment = CollectStageDeclarations(interface, ShaderStage::Fragment);
  ASSERT_EQ(vertex.uniforms.size(), 2u);
  ASSERT_EQ(fragment.uniforms.size(), 1u);
  EXPECT_EQ(vertex.uniforms[0], &interface.uniforms[0]);
  EXPECT_EQ(vertex.uniforms[1], &interface.uniforms[2]);
  EXPECT_EQ(fragment.uniforms[0], &interface.uniforms[1]);
}

TEST(ProgramIRValidationTest, SamplerRegistrationDoesNotChangeVisibility) {
  ProgramIRBuilder builder;
  builder.SetStage(ShaderStage::Vertex);
  const auto id = builder.AddSampler({"image", SLType::Texture2DSampler, 0});
  ASSERT_NE(id, INVALID_VALUE_ID);
  builder.SetStage(ShaderStage::Fragment);
  const auto& declarations = builder.IR().interface;
  EXPECT_TRUE(CollectStageDeclarations(declarations, ShaderStage::Vertex).samplers.empty());
  const auto fragment = CollectStageDeclarations(declarations, ShaderStage::Fragment);
  ASSERT_EQ(fragment.samplers.size(), 1u);
  EXPECT_EQ(fragment.samplers.front().value, id);
}

TEST(ProgramIRValidationTest, LayoutFollowsTheIRSlots) {
  InterfaceIR interface = {};
  interface.attributes.push_back({"position", SLType::Float2, Precision::High, 0, 0});
  interface.attributes.push_back({"uv", SLType::Float2, Precision::High, 1, 1});
  interface.samplers.push_back({"a", SLType::Texture2DSampler, 0, 2});
  interface.samplers.push_back({"b", SLType::Texture2DSampler, 3, 3});

  interface.uniformBlocks.push_back({ShaderStage::Fragment, 5, 16, "fs"});
  interface.uniformBlocks.push_back({ShaderStage::Vertex, 2, 16, "vs"});
  const auto layout = MakeBindingLayout(interface);
  ASSERT_EQ(layout.uniformBlocks.size(), 2u);
  EXPECT_EQ(layout.uniformBlocks[0].binding, 2u);
  EXPECT_EQ(layout.uniformBlocks[0].visibility, ShaderVisibility::Vertex);
  EXPECT_EQ(layout.uniformBlocks[1].binding, 5u);
  EXPECT_EQ(layout.uniformBlocks[1].visibility, ShaderVisibility::Fragment);
  ASSERT_EQ(layout.textureSamplers.size(), 2u);
  EXPECT_EQ(layout.textureSamplers[1].binding, 3u);
}

TEST(ProgramIRValidationTest, AcceptsProductionExpressionShapes) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto zero = builder.CreateConstant(0.0f);
  const auto vector2 = builder.CreateConstruct(SLType::Float2, {zero, one});
  const auto vector3 = builder.CreateConstruct(SLType::Float3, {zero, one, one});
  const auto matrix =
      builder.CreateConstruct(SLType::Float3x3, {one, one, one, one, one, one, one, one, one});
  const auto integer0 = builder.CreateIntConstant(0);
  const auto integer1 = builder.CreateIntConstant(1);
  builder.CreateBinary(IRBinaryOp::Mul, matrix, vector3);
  builder.CreateBinary(IRBinaryOp::Mul, vector3, one);
  builder.CreateBinary(IRBinaryOp::Add, vector2, vector2);
  builder.CreateBinary(IRBinaryOp::Add, integer0, integer1);
  builder.CreateBinary(IRBinaryOp::Min, vector3, vector3);
  builder.CreateConstruct(SLType::Float4, {vector3, one});
  builder.CreateSwizzle(vector3, "xy");
  builder.CreateConvert(integer0, SLType::Float);
  StoreBlack(&builder);

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRValidationTest, RejectsInterfaceTypesTheBackendsDoNotShare) {
  {
    ProgramIRBuilder builder = {};
    builder.AddAttribute({"matrix", SLType::Float3x3, Precision::High, 0});
    StoreBlack(&builder);
    std::string error = {};
    EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
    EXPECT_NE(error.find("cannot carry a matrix"), std::string::npos) << error;
  }
  {
    ProgramIRBuilder builder = {};
    builder.AddVarying({"matrix", SLType::Float3x3, Precision::High, 0, false});
    StoreBlack(&builder);
    std::string error = {};
    EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
    EXPECT_NE(error.find("cannot carry a matrix"), std::string::npos) << error;
  }
  {
    ProgramIRBuilder builder = {};
    builder.AddVarying({"index", SLType::Int, Precision::High, 0, false});
    StoreBlack(&builder);
    std::string error = {};
    EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
    EXPECT_NE(error.find("must be flat"), std::string::npos) << error;
  }
  {
    ProgramIRBuilder builder = {};
    builder.AddUniform({"matrix", SLType::Float2x2, Precision::High, ShaderStage::Fragment, 1});
    StoreBlack(&builder);
    std::string error = {};
    EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
    EXPECT_NE(error.find("std140 layout differs"), std::string::npos) << error;
    EXPECT_NE(error.find("declare it as a mat4"), std::string::npos) << error;
  }
}

TEST(ProgramIRValidationTest, RejectsValueTypesTheBackendsDoNotAllLower) {
  for (const auto type : {SLType::Half2, SLType::Int2, SLType::Int3, SLType::Int4}) {
    ProgramIRBuilder builder = {};
    const auto source =
        type == SLType::Half2 ? builder.CreateConstant(0.0f) : builder.CreateIntConstant(0);
    const auto width = SLTypeComponentCount(type);
    builder.CreateConstruct(type, std::vector<ValueID>(width, source));
    ASSERT_FALSE(builder.Failed()) << builder.Failure();
    StoreBlack(&builder);
    std::string error = {};
    EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error)) << SLTypeName(type);
    EXPECT_NE(error.find("backends do not all lower"), std::string::npos) << error;
  }
}

TEST(ProgramIRValidationTest, RejectsNonFiniteConstants) {
  const auto infinity = std::numeric_limits<float>::infinity();
  for (float number : {infinity, -infinity, std::numeric_limits<float>::quiet_NaN()}) {
    ProgramIRBuilder builder = {};
    EXPECT_EQ(builder.CreateConstant(number), INVALID_VALUE_ID);
    EXPECT_TRUE(builder.Failed());
#ifdef TGFX_TEST_ACCESS_PRIVATE
    ProgramIRBuilder altered = {};
    StoreBlack(&altered);
    altered.state.ir.fragment.nodes.front().aux = FloatBits(number);
    std::string error = {};
    EXPECT_FALSE(ValidateProgramIR(altered.IR(), &error));
    EXPECT_NE(error.find("finite"), std::string::npos) << error;
#endif
  }
}

TEST(ProgramIRValidationTest, PrintsFiniteFloatExtremesWithinRange) {
  ProgramIRBuilder builder = {};
  const auto max = builder.CreateConstant(std::numeric_limits<float>::max());
  const auto min = builder.CreateConstant(std::numeric_limits<float>::lowest());
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {max, min, max, min}));
  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  const auto body = PrintFragmentBody(builder.IR(), WGSLDialect());
  EXPECT_NE(body.find("3.40282346e+38, -3.40282346e+38"), std::string::npos) << body;
}

TEST(ProgramIRValidationTest, StopsWritingAfterAFailure) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto narrow = builder.CreateConstruct(SLType::Float2, {one, one});
  ASSERT_NE(narrow, INVALID_VALUE_ID);
  builder.CreateDiscard(narrow);
  ASSERT_TRUE(builder.Failed());

  const auto valueCount = builder.IR().values.size();
  const auto nodeCount = builder.IR().fragment.nodes.size();
  EXPECT_EQ(builder.CreateConstant(2.0f), INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values.size(), valueCount);
  EXPECT_EQ(builder.IR().fragment.nodes.size(), nodeCount);
}

TEST(ProgramIRValidationTest, DescribesEverySLType) {
  for (size_t index = 0; index < SL_TYPE_COUNT; ++index) {
    const auto& info = SL_TYPE_INFOS[index];
    EXPECT_EQ(info.type, static_cast<SLType>(index));
    EXPECT_EQ(&SLTypeInfoOf(info.type), &info);
    EXPECT_EQ(SLTypeComponentCount(info.type), info.components);
  }
  // A body spells every numeric type, half included, once the precision prefix carries the
  // narrowing on GLSL; the shells spell every type but void.
  for (auto language : {ShaderLibraryLanguage::GLSL, ShaderLibraryLanguage::MSL,
                        ShaderLibraryLanguage::WGSL, ShaderLibraryLanguage::HLSL}) {
    SCOPED_TRACE(static_cast<int>(language));
    for (const auto& info : SL_TYPE_INFOS) {
      SCOPED_TRACE(SLTypeName(info.type));
      EXPECT_EQ(ValueTypeName(language, info.type) != nullptr, info.family != TypeFamily::None);
      EXPECT_EQ(ShellTypeName(language, info.type) != nullptr, info.type != SLType::Void);
    }
    EXPECT_EQ(ValueTypeName(language, SLType::Count), nullptr);
    EXPECT_EQ(ShellTypeName(language, SLType::Count), nullptr);
  }
}

TEST(ProgramIRValidationTest, RejectsTheTypeCountAsAnInterfaceType) {
  ProgramIRBuilder builder = {};
  builder.AddVarying({"invalid", SLType::Count, Precision::High, 0, false});
  StoreBlack(&builder);
  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("has no type"), std::string::npos) << error;
}

// std140 packs the member behind a vec3 at +12, while MSL gives a float3 16 bytes. The declaration
// keeps the std140 layout and the MSL shell reproduces it by packing the vec3 and padding the
// member after it, so the program validates.
TEST(ProgramIRValidationTest, AcceptsAVec3WhoseNextMemberPacksAtTwelve) {
  ProgramIRBuilder builder = {};
  ASSERT_NE(
      builder.AddUniform({"vector3", SLType::Float3, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"scalar", SLType::Float, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  const auto& uniforms = builder.IR().interface.uniforms;
  ASSERT_EQ(uniforms.size(), 2u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[1].offset, 12u);

  StoreBlack(&builder);

  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

// The shells widen a two-component array to the std140 stride as well, so the declaration is
// accepted now and keeps the std140 placement the upload writes.
TEST(ProgramIRValidationTest, AcceptsATwoComponentArrayAtTheStd140Stride) {
  ProgramIRBuilder builder = {};
  ASSERT_NE(
      builder.AddUniform({"vectors", SLType::Float2, Precision::High, ShaderStage::Fragment, 4}),
      INVALID_VALUE_ID);
  const auto& uniforms = builder.IR().interface.uniforms;
  ASSERT_EQ(uniforms.size(), 1u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[0].arrayStride, 16u);
  EXPECT_EQ(uniforms[0].size, 64u);

  StoreBlack(&builder);

  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRValidationTest, AcceptsAVec3WhoseNextMemberAlignsToSixteen) {
  ProgramIRBuilder builder = {};
  ASSERT_NE(
      builder.AddUniform({"vector3", SLType::Float3, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"vector4", SLType::Float4, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  const auto& uniforms = builder.IR().interface.uniforms;
  ASSERT_EQ(uniforms.size(), 2u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[1].offset, 16u);

  StoreBlack(&builder);

  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
TEST(ProgramIRValidationTest, ChecksInterfaceValueReferencesBeforeReadingFlags) {
  ProgramIRBuilder builder;
  const auto attribute = builder.AddAttribute({"position", SLType::Float2});
  const auto varying = builder.AddVarying({"uv", SLType::Float2});
  builder.AddSampler({"texture", SLType::Texture2DSampler});
  builder.AddUniform({"scale", SLType::Float});
  auto& ir = builder.state.ir;
  auto& inputs = ir.interface;
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  for (auto* id : {&inputs.attributes[0].value, &inputs.varyings[0].value,
                   &inputs.samplers[0].value, &inputs.uniforms[0].value}) {
    const auto saved = *id;
    *id = INVALID_VALUE_ID;
    EXPECT_FALSE(ValidateProgramIR(ir, &error));
    EXPECT_NE(error.find("invalid interface value"), std::string::npos) << error;
    if (saved == varying) {
      EXPECT_NE(DumpProgramIR(ir).find("uv invalid value"), std::string::npos);
    }
    *id = saved;
  }
  inputs.varyings[0].value = attribute;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  inputs.varyings[0].value = varying;
  ir.values[varying].type = SLType::Float;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
}

TEST(ProgramIRValidationTest, RejectsInvalidBuiltinsAndDiscardOperands) {
  ProgramIRBuilder builder;
  builder.StoreColorOutput(builder.CreateBuiltin(IRBuiltin::FragCoord));
  const auto value = builder.CreateConstant(1.0f);
  builder.CreateDiscardWhen(value);
  auto& ir = builder.state.ir;
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  auto& builtin = ir.fragment.nodes.front();
  builtin.aux = 999;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  builtin.aux = static_cast<uint32_t>(IRBuiltin::FragCoord);
  ir.fragment.nodes.back().operandCount++;
  ir.fragment.operandPool.push_back(value);
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
}

TEST(ProgramIRValidationTest, RequiresUniqueAndTypedInterfaceValues) {
  ProgramIRBuilder builder;
  const auto sampler = builder.AddSampler({"s", SLType::Texture2DSampler});
  const auto value = builder.CreateConstant(1.0f);
  auto uv = builder.CreateConstruct(SLType::Float2, {value, value});
  builder.StoreColorOutput(builder.CreateTextureSample(sampler, uv));
  auto& ir = builder.state.ir;
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  auto& samplers = ir.interface.samplers;
  auto entry = samplers.front();
  samplers.clear();
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  samplers.push_back(entry);
  entry.name = "other";
  entry.binding++;
  samplers.push_back(entry);
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  samplers.pop_back();
  samplers.front().type = ir.values[sampler].type = SLType::Float4;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  samplers.front().type = ir.values[sampler].type = SLType::Texture2DSampler;
  ir.fragment.nodes.back().kind = IRNodeKind::StorePosition;
  std::swap(ir.vertex, ir.fragment);
  for (auto& v : ir.values) {
    if (v.kind == IRValueKind::Node) v.stage = ShaderStage::Vertex;
  }
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  EXPECT_NE(error.find("fragment stage"), std::string::npos) << error;
}

TEST(ProgramIRValidationTest, DeclarationLookupChecksKindIndexAndBackReference) {
  ProgramIRBuilder builder;
  const auto position = builder.AddAttribute({"position", SLType::Float2});
  const auto uv = builder.AddVarying({"uv", SLType::Float2});
  const auto first = builder.AddSampler({"first", SLType::Texture2DSampler});
  const auto second = builder.AddSampler({"second", SLType::Texture2DSampler});
  auto& ir = builder.state.ir;
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  EXPECT_EQ(ir.AttributeOf(position), &ir.interface.attributes[0]);
  EXPECT_EQ(ir.VaryingOf(uv), &ir.interface.varyings[0]);
  EXPECT_EQ(ir.SamplerOf(second), &ir.interface.samplers[1]);
  EXPECT_EQ(ir.SamplerOf(position), nullptr);
  EXPECT_EQ(ir.AttributeOf(INVALID_VALUE_ID), nullptr);
  for (auto index : {ir.values[first].definition, INVALID_NODE}) {
    ir.values[second].definition = index;
    EXPECT_EQ(ir.SamplerOf(second), nullptr);
    EXPECT_FALSE(ValidateProgramIR(ir, &error));
  }
}

TEST(ProgramIRValidationTest, ChecksSlotsWithinEachInterfaceNamespace) {
  ProgramIRBuilder builder;
  for (const auto* name : {"a", "b"}) {
    builder.AddAttribute({name, SLType::Float2});
    builder.AddVarying({name, SLType::Float2});
    builder.AddSampler({name, SLType::Texture2DSampler});
  }
  auto& ir = builder.state.ir;
  auto& inputs = ir.interface;
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  for (auto* slot : {&inputs.attributes[0].location, &inputs.varyings[0].location,
                     &inputs.samplers[0].binding}) {
    *slot = 1;
    EXPECT_FALSE(ValidateProgramIR(ir, &error));
    EXPECT_NE(error.find("duplicate interface slot"), std::string::npos) << error;
    *slot = 3;
    EXPECT_TRUE(ValidateProgramIR(ir, &error)) << error;
  }
}

TEST(ProgramIRValidationTest, ChecksUniformDefinitionAndBlock) {
  ProgramIRBuilder builder;
  auto id = builder.AddUniform({"scale", SLType::Float});
  auto& ir = builder.state.ir;
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  auto& value = ir.values[id];
  value.definition = INVALID_NODE;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  value.definition = 0;
  value.stage = ShaderStage::Vertex;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  value.stage = ShaderStage::Fragment;
  ir.interface.uniformBlocks.clear();
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  EXPECT_EQ(error, "missing uniform block");
}

TEST(ProgramIRValidationTest, ChecksConditionOperatorBeforeNarrowing) {
  ProgramIRBuilder builder;
  builder.SetStage(ShaderStage::Fragment);
  auto one = builder.CreateConstant(1.0f);
  builder.CreateDiscardWhen(IRConditionOp::Equal, one, one);
  auto& ir = builder.state.ir;
  ASSERT_FALSE(ir.fragment.nodes.empty());
  const auto index = ir.fragment.nodes.size() - 1;
  StoreBlack(&builder);
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  auto& condition = ir.fragment.nodes[index];
  ASSERT_EQ(condition.kind, IRNodeKind::DiscardWhen);
  for (auto op : {4u, 257u}) {
    condition.aux = op;
    EXPECT_FALSE(ValidateProgramIR(ir, &error));
    EXPECT_NE(error.find("unknown condition operator"), std::string::npos) << error;
  }
}

TEST(ProgramIRValidationTest, RejectsMismatchedBindingStrideAndBlockExtent) {
  ProgramIRBuilder p;
  p.AddUniform({"weights", SLType::Float2, Precision::High, ShaderStage::Fragment, 3});
  auto& interface = p.state.ir.interface;
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(p.IR(), &error)) << error;
  auto& member = interface.uniforms.front();
  member.arrayStride = 8;
  EXPECT_FALSE(ValidateProgramIR(p.IR(), &error));
  member.arrayStride = 16;
  ++member.binding;
  EXPECT_FALSE(ValidateProgramIR(p.IR(), &error));
  --member.binding;
  interface.uniformBlocks.front().size -= 16;
  EXPECT_FALSE(ValidateProgramIR(p.IR(), &error));
}

// Every operand of every node is checked, whatever the node's kind: a discard whose source names
// no value is refused, the way any other dangling operand is.
TEST(ProgramIRValidationTest, RejectsAnOperandTheProgramDoesNotCarry) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto zero = builder.CreateConstant(0.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  builder.StoreColorOutput(color);
  builder.CreateDiscard(color);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  CorruptLastOperand(&builder, ShaderStage::Fragment, 99);

  std::string error = {};
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("names a value the program does not carry"), std::string::npos) << error;
}

// A loop argument belongs to the loop: reading it after the loop closed names a value the body
// cannot see.
TEST(ProgramIRValidationTest, RejectsALoopArgumentReadAfterItsLoop) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto zero = builder.CreateConstant(0.0f);
  auto slot = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  ValueID argument = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(1), "index", slot);
    argument = loop.argument();
    slot = loop.finish(loop.argument());
  }
  builder.StoreColorOutput(slot);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  CorruptLastOperand(&builder, ShaderStage::Fragment, argument);

  std::string error = {};
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("outside the scope that defines it"), std::string::npos) << error;
}
#endif

TEST(ProgramIRValidationTest, OnlyFragmentOperandsReadVaryings) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.StoreVarying(varying, color);
  builder.StorePosition(color);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  EXPECT_EQ(builder.IR().values[varying].flags & VaryingRead, 0);
  builder.SetStage(ShaderStage::Fragment);
  builder.StoreColorOutput(varying);
  EXPECT_NE(builder.IR().values[varying].flags & VaryingRead, 0);
  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
#ifdef TGFX_TEST_ACCESS_PRIVATE
  CorruptLastOperand(&builder, ShaderStage::Vertex, varying);
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("reads a varying"), std::string::npos) << error;
#endif
}

TEST(ProgramIRValidationTest, RejectsAVaryingAsAVertexSource) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  builder.StoreVarying(varying, varying);
  EXPECT_TRUE(builder.Failed());
}

// A varying the fragment stage reads and the vertex stage never stores names an input the link
// stage has no producer for.
TEST(ProgramIRValidationTest, RejectsAVaryingThatIsReadButNeverStored) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  builder.StoreColorOutput(builder.CreateBinary(
      IRBinaryOp::Mul, varying, builder.CreateConstruct(SLType::Float4, {one, one, one, one})));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error = {};
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("is read but no vertex node stores it"), std::string::npos) << error;
}

TEST(ProgramIRValidationTest, RequiresUnconditionalStageOutputs) {
  for (auto stage : {ShaderStage::Vertex, ShaderStage::Fragment}) {
    ProgramIRBuilder builder;
    builder.SetStage(stage);
    const auto one = builder.CreateConstant(1.0f);
    const auto value = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
    auto store = [&] {
      if (stage == ShaderStage::Vertex) {
        builder.StorePosition(value);
      } else {
        builder.StoreColorOutput(value);
      }
    };
    std::string error;
    EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
    {
      ProgramIRBuilder::Region branch(&builder, IRConditionOp::GreaterThanZero, one,
                                      INVALID_VALUE_ID, one);
      ASSERT_TRUE(branch.opened());
      store();
      branch.finish(one);
    }
    ASSERT_FALSE(builder.Failed()) << builder.Failure();
    EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
    EXPECT_NE(error.find("unconditionally"), std::string::npos) << error;
    store();
    EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  }
}

TEST(ProgramIRValidationTest, LoopOnlyVaryingStoreDoesNotSupplyAFragmentInput) {
  ProgramIRBuilder builder;
  builder.SetStage(ShaderStage::Vertex);
  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.StorePosition(color);
  const auto zero = builder.CreateIntConstant(0);
  {
    ProgramIRBuilder::Region loop(&builder, zero, zero, "i", builder.CreateIntConstant(0));
    ASSERT_TRUE(loop.opened());
    builder.StoreVarying(varying, color);
    loop.finish(loop.argument());
  }
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  builder.SetStage(ShaderStage::Fragment);
  builder.StoreColorOutput(varying);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("vColor"), std::string::npos) << error;
  builder.SetStage(ShaderStage::Vertex);
  builder.StoreVarying(varying, color);
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

// WGSL refuses an implicit-lod read inside a divergent branch, so a program that builds on the other backends
// loses the draw on WebGPU.
TEST(ProgramIRValidationTest, RejectsATextureReadInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  const auto condition = builder.CreateSwizzle(builder.CreateBuiltin(IRBuiltin::FragCoord), "x");
  const auto zero = builder.CreateConstant(0.0f);
  const auto coord = builder.CreateConstruct(SLType::Float2, {zero, zero});
  {
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::GreaterThanZero, condition,
                                    INVALID_VALUE_ID, condition);
    ASSERT_TRUE(branch.opened());
    builder.CreateTextureSample(sampler, coord);
    branch.finish(condition);
  }
  StoreBlack(&builder);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  EXPECT_FALSE(ValidateUniformControlFlow(builder.IR(), &error));
  EXPECT_NE(error.find("inside a branch"), std::string::npos) << error;
}

// A read made before the branch and only used inside it is the shape the rule allows.
TEST(ProgramIRValidationTest, AcceptsAReadMadeBeforeTheBranch) {
  ProgramIRBuilder builder = {};
  const auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  const auto one = builder.CreateConstant(1.0f);
  const auto zero = builder.CreateConstant(0.0f);
  const auto coord = builder.CreateConstruct(SLType::Float2, {zero, zero});
  const auto read = builder.CreateTextureSample(sampler, coord);
  {
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::GreaterThanZero, one, INVALID_VALUE_ID,
                                    one);
    ASSERT_TRUE(branch.opened());
    builder.CreateBinary(IRBinaryOp::Mul, read, one);
    branch.finish(one);
  }
  StoreBlack(&builder);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  EXPECT_TRUE(ValidateUniformControlFlow(builder.IR(), &error)) << error;
}

TEST(ProgramIRValidationTest, ChecksTransitiveSamplingAndUniformLoopControl) {
  for (bool branchVarying : {false, true})
    for (bool countVarying : {false, true}) {
      ProgramIRBuilder builder;
      auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
      auto x = builder.CreateSwizzle(builder.CreateBuiltin(IRBuiltin::FragCoord), "x");
      auto one = builder.CreateConstant(1.f);
      auto pos = builder.CreateConstruct(SLType::Float2, {one, one});
      auto count =
          countVarying ? builder.CreateConvert(x, SLType::Int) : builder.CreateIntConstant(2);
      {
        ProgramIRBuilder::Region branch(&builder, IRConditionOp::GreaterThanZero,
                                        branchVarying ? x : one, INVALID_VALUE_ID,
                                        branchVarying ? x : one);
        ASSERT_TRUE(branch.opened());
        builder.CreateCall(OperatorID::TextureGrainFBM, {sampler, pos, pos, pos, pos});
        builder.CreateCall(OperatorID::PerlinNoiseFractal, {sampler, sampler, pos, pos, count});
        branch.finish(branchVarying ? x : one);
      }
      StoreBlack(&builder);
      ASSERT_FALSE(builder.Failed()) << builder.Failure();
      std::string error;
      ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
      EXPECT_EQ(ValidateUniformControlFlow(builder.IR(), &error), !branchVarying && !countVarying)
          << error;
    }
}

TEST(ProgramIRValidationTest, LoopStateUsesOnlyHeaderAndYieldOperands) {
  ProgramIRBuilder p;
  auto one = p.CreateConstant(1.f);
  auto zero = p.CreateIntConstant(0);
  auto start = p.CreateIntConstant(1);
  ProgramIRBuilder::Region loop(&p, start, zero, "i", one);
  ASSERT_NE(loop.finish(loop.argument()), INVALID_VALUE_ID);
  EXPECT_EQ(p.IR().fragment.operandPool.size(), 4u);
  StoreBlack(&p);
  std::string error;
  ASSERT_TRUE(ValidateProgramIR(p.IR(), &error)) << error;
  EXPECT_TRUE(ValidateUniformControlFlow(p.IR(), &error)) << error;
#ifdef TGFX_TEST_ACCESS_PRIVATE
  auto& ir = p.state.ir;
  auto& nodes = ir.fragment.nodes;
  auto& begin = nodes[3];
  ASSERT_EQ(begin.kind, IRNodeKind::ForBegin);
  auto& result = nodes[begin.link + 1];
  result.aux = 1;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  result.aux = 0;
  begin.operandCount = 2;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  begin.operandCount = 3;
  nodes[begin.link].operandCount = 0;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  nodes[begin.link].operandCount = 1;
  ++begin.link;
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
#endif
}

TEST(ProgramIRValidationTest, ChecksDerivativeControlAcrossLoopIterations) {
  for (bool varying : {false, true}) {
    ProgramIRBuilder builder = {};
    const auto coord = builder.CreateBuiltin(IRBuiltin::FragCoord);
    const auto one = builder.CreateConstant(1.f);
    const auto next = varying ? builder.CreateSwizzle(coord, "x") : builder.CreateConstant(2.f);
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(2), "index", one);
    ASSERT_TRUE(loop.opened());
    {
      ProgramIRBuilder::Region branch(&builder, IRConditionOp::GreaterThanZero, loop.argument(),
                                      INVALID_VALUE_ID, loop.argument());
      ASSERT_TRUE(branch.opened());
      builder.CreateCall(OperatorID::HairlineQuadCoverageAA, {coord, one});
      branch.finish(loop.argument());
    }
    loop.finish(next);
    StoreBlack(&builder);
    ASSERT_FALSE(builder.Failed()) << builder.Failure();
    std::string error;
    ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
    EXPECT_EQ(ValidateUniformControlFlow(builder.IR(), &error), !varying) << error;
  }
}

TEST(ProgramIRValidationTest, RejectsDivergentDiscardAcrossIterations) {
  for (bool nested : {false, true}) {
    ProgramIRBuilder p;
    auto tex = p.AddSampler({"tex", SLType::Texture2DSampler, 0});
    auto one = p.CreateConstant(1.f);
    auto xy = p.CreateConstruct(SLType::Float2, {one, one});
    auto x = p.CreateSwizzle(p.CreateBuiltin(IRBuiltin::FragCoord), "x");
    {
      ProgramIRBuilder::Region loop(&p, p.CreateIntConstant(0), p.CreateIntConstant(2), "i",
                                    p.CreateIntConstant(0));
      if (nested) {
        ProgramIRBuilder::Region branch(&p, IRConditionOp::GreaterThanZero, x, INVALID_VALUE_ID, x);
        p.CreateDiscardWhen(one);
        branch.finish(x);
      } else {
        p.CreateTextureSample(tex, xy);
        p.CreateDiscardWhen(x);
      }
      if (nested) {
        p.CreateTextureSample(tex, xy);
      }
      loop.finish(loop.argument());
    }
    StoreBlack(&p);
    std::string error;
    ASSERT_TRUE(ValidateProgramIR(p.IR(), &error)) << error;
    EXPECT_FALSE(ValidateUniformControlFlow(p.IR(), &error));
  }
}

// A loop whose bounds are constants or uniforms stays uniform, so a read inside it is legal.
TEST(ProgramIRValidationTest, AcceptsAReadInsideALoop) {
  ProgramIRBuilder builder = {};
  const auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  const auto zero = builder.CreateConstant(0.0f);
  const auto coord = builder.CreateConstruct(SLType::Float2, {zero, zero});
  {
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(2), "index",
                                  builder.CreateIntConstant(0));
    builder.CreateTextureSample(sampler, coord);
    loop.finish(loop.argument());
  }
  StoreBlack(&builder);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  EXPECT_TRUE(ValidateUniformControlFlow(builder.IR(), &error)) << error;
}

// A loop whose bound comes from a uniform is the same for every invocation, so a read inside it is
// legal.
TEST(ProgramIRValidationTest, AcceptsAReadInsideALoopWithAUniformBound) {
  ProgramIRBuilder builder = {};
  const auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  const auto zero = builder.CreateConstant(0.0f);
  const auto coord = builder.CreateConstruct(SLType::Float2, {zero, zero});
  const auto bound =
      builder.AddUniform({"radius", SLType::Int, Precision::High, ShaderStage::Fragment, 1});
  {
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0), bound, "index",
                                  builder.CreateIntConstant(0));
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.CreateTextureSample(sampler, coord);
    loop.finish(loop.argument());
  }
  StoreBlack(&builder);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  EXPECT_TRUE(ValidateUniformControlFlow(builder.IR(), &error)) << error;
}

// A bound that differs per fragment makes the loop body non-uniform control flow, so an implicit-lod
// read inside it is refused instead of failing on the device.
TEST(ProgramIRValidationTest, RejectsAReadInsideALoopWithANonUniformBound) {
  ProgramIRBuilder builder = {};
  const auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  const auto zero = builder.CreateConstant(0.0f);
  const auto coord = builder.CreateConstruct(SLType::Float2, {zero, zero});
  const auto fragCoord = builder.CreateBuiltin(IRBuiltin::FragCoord);
  const auto bound = builder.CreateConvert(builder.CreateSwizzle(fragCoord, "x"), SLType::Int);
  {
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0), bound, "index",
                                  builder.CreateIntConstant(0));
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.CreateTextureSample(sampler, coord);
    loop.finish(loop.argument());
  }
  StoreBlack(&builder);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  EXPECT_FALSE(ValidateUniformControlFlow(builder.IR(), &error));
  EXPECT_NE(error.find("loop whose bounds are not uniform"), std::string::npos) << error;
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
// A merge carries what its own branch left behind and nothing else: a value a sibling branch defined
// belongs to a region this merge does not close.
TEST(ProgramIRValidationTest, RejectsAMergeThatReadsAClosedSiblingBranch) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  auto initial = White(&builder);
  ValueID insideFirst = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::Region first(&builder, IRConditionOp::GreaterThanZero, one, INVALID_VALUE_ID,
                                   initial);
    ASSERT_TRUE(first.opened());
    const auto half = builder.CreateConstant(0.5f);
    insideFirst = builder.CreateConstruct(SLType::Float4, {half, half, half, half});
    initial = first.finish(insideFirst);
  }
  {
    ProgramIRBuilder::Region second(&builder, IRConditionOp::GreaterThanZero, one, INVALID_VALUE_ID,
                                    initial);
    ASSERT_TRUE(second.opened());
    const auto quarter = builder.CreateConstant(0.25f);
    second.finish(builder.CreateConstruct(SLType::Float4, {quarter, quarter, quarter, quarter}));
  }
  StoreBlack(&builder);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  CorruptLastOperandOfKind(&builder, ShaderStage::Fragment, IRNodeKind::IfEnd, 0, insideFirst);

  std::string error = {};
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("outside the scope that defines it"), std::string::npos) << error;
}

// A loop result may read the loop it closes and the regions the loop opened, and nothing else: a
// branch that closed before the loop is not one of them.
TEST(ProgramIRValidationTest, RejectsALoopResultThatReadsABranchClosedBeforeTheLoop) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  auto slot = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  ValueID insideBranch = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::GreaterThanZero, one, INVALID_VALUE_ID,
                                    one);
    ASSERT_TRUE(branch.opened());
    const auto half = builder.CreateConstant(0.5f);
    insideBranch = builder.CreateConstruct(SLType::Float4, {half, half, half, half});
    branch.finish(one);
  }
  {
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(3), "index", slot);
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    const auto next =
        builder.CreateBinary(IRBinaryOp::Add, loop.argument(),
                             builder.CreateConstruct(SLType::Float4, {one, one, one, one}));
    slot = loop.finish(next);
  }
  StoreBlack(&builder);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  CorruptLastOperandOfKind(&builder, ShaderStage::Fragment, IRNodeKind::ForEnd, 0, insideBranch);

  std::string error = {};
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("outside the scope that defines it"), std::string::npos) << error;
}
#endif

// The shells widen a scalar or two-component array to the std140 stride, so the declaration is
// accepted now and keeps the std140 placement the upload writes.
TEST(ProgramIRValidationTest, AcceptsAScalarArrayAtTheStd140Stride) {
  ProgramIRBuilder builder = {};
  ASSERT_NE(
      builder.AddUniform({"weights", SLType::Float, Precision::High, ShaderStage::Fragment, 4}),
      INVALID_VALUE_ID);
  const auto& uniforms = builder.IR().interface.uniforms;
  ASSERT_EQ(uniforms.size(), 1u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[0].arrayStride, 16u);
  EXPECT_EQ(uniforms[0].size, 64u);

  StoreBlack(&builder);

  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

}  // namespace tgfx
