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

#ifdef __APPLE__
#include <xlocale.h>
#endif
#include <algorithm>
#include <memory>
#include "ProgramIRTestUtils.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/OpValue.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageNames.h"
#include "gpu/printers/StageText.h"
#include "gpu/webgpu/WGSLDialect.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

// The name the declaration of `initializer` takes, or an empty string when the body declares no
// such value. Reading the declaration line keeps a test off the temporary numbers the printer
// hands out, which shift whenever an earlier declaration appears.
std::string DeclaredName(const std::string& body, const std::string& initializer) {
  const auto at = body.find(initializer);
  if (at == std::string::npos) {
    return {};
  }
  const auto lineStart = body.rfind('\n', at);
  const auto lineBegin = lineStart == std::string::npos ? size_t{0} : lineStart + 1;
  const auto assign = body.rfind(" = ", at);
  if (assign == std::string::npos || assign < lineBegin) {
    return {};
  }
  const auto nameEnd = body.find_last_not_of(' ', assign - 1);
  const auto nameStart = body.find_last_of(' ', nameEnd);
  return body.substr(nameStart + 1, nameEnd - nameStart);
}

void AppendRectSample(std::string* out, const SamplerNames& names, const std::string& uvText) {
  out->append("sampleRect(" + names.texture + ", " + uvText + ")");
}

}  // namespace

TEST(ProgramBodyPrinterTest, RejectsOutOfRangeInterfaceValuesBeforePrinting) {
  ProgramIR ir = {};
  const auto check = [&](auto& entries) {
    auto& entry = entries.emplace_back();
    entry.name = "missingValue";
    entry.type = SLType::Float4;
    entry.value = static_cast<ValueID>(ir.values.size());
    std::string vs = "vertex", fs = "fragment", error;
    EXPECT_FALSE(ProgramBodyPrinter::Print(ir, WGSLDialect(), &vs, &fs, &error));
    EXPECT_EQ(error, "invalid interface value for missingValue");
    EXPECT_EQ(vs, "vertex");
    EXPECT_EQ(fs, "fragment");
    entries.clear();
  };
  check(ir.interface.attributes);
  check(ir.interface.varyings);
  check(ir.interface.uniforms);
}

TEST(ProgramBodyPrinterTest, StagePreparationBorrowsNamesAndChecksDeclarations) {
  const auto& dialect = WGSLDialect();
  StageNames fallback, supplied;
  StageShellInputs inputs = {};
  InterfaceIR interface;
  interface.attributes.push_back({"aPosition", SLType::Float2});
  inputs.interface = &interface;
  const auto standalone = StageText::Prepare(dialect, inputs, fallback);
  ASSERT_TRUE(standalone);
  EXPECT_EQ(&standalone->names, &fallback);
  std::string error;
  ASSERT_TRUE(supplied.build(interface, inputs.stage, dialect, &error)) << error;
  inputs.names = &supplied;
  const auto assembled = StageText::Prepare(dialect, inputs, fallback);
  ASSERT_TRUE(assembled);
  EXPECT_EQ(&assembled->names, &supplied);
  interface.attributes.front().type = SLType::Void;
  EXPECT_FALSE(StageText::Prepare(dialect, inputs, fallback));
  inputs.interface = nullptr;
  EXPECT_FALSE(StageText::Prepare(dialect, inputs, fallback));
}

TEST(ProgramBodyPrinterTest, GeneratedNamesRespectDialectReservations) {
  auto dialect = WGSLDialect();
  dialect.isReserved = [](std::string_view name) {
    return name == "v0" || name == "temp1" || name.substr(0, 2) == "__";
  };
  StageNames names;
  InterfaceIR interface = {};
  ASSERT_TRUE(names.build(interface, ShaderStage::Fragment, dialect, nullptr));
  EXPECT_EQ(names.keepOrGenerate(nullptr), "v1");
  EXPECT_EQ(names.claim("temp"), "temp");
  EXPECT_NE(names.claim("temp"), "temp1");
  EXPECT_NE(names.claim("__private").substr(0, 2), "__");
}

TEST(ProgramBodyPrinterTest, WGSLReservesInterfaceAndLocalNames) {
  const auto& dialect = WGSLDialect();
  StageNames names;
  std::string error;
  InterfaceIR declarations;
  declarations.attributes.push_back({"class", SLType::Float2});
  EXPECT_FALSE(names.build(declarations, ShaderStage::Vertex, dialect, &error));
  declarations.attributes.clear();
  declarations.varyings.push_back({"filter", SLType::Float2});
  EXPECT_FALSE(names.build(declarations, ShaderStage::Fragment, dialect, &error));
  declarations.varyings.clear();
  for (const auto* word : {"target", "async", "binding_array", "let", "_", "__name"}) {
    declarations.uniforms = {{word, SLType::Float}};
    EXPECT_FALSE(names.build(declarations, ShaderStage::Fragment, dialect, &error)) << word;
  }
  declarations.uniforms = {{"weights", SLType::Float}};
  ASSERT_TRUE(names.build(declarations, ShaderStage::Fragment, dialect, &error)) << error;
  const std::string hint = "namespace";
  EXPECT_NE(names.keepOrGenerate(&hint), hint);
}

// A target reusing a text grammar can supply its own sampling syntax, reserved
// names and resource limits without changing the processor or the IR.
TEST(ProgramBodyPrinterTest, TargetControlsSamplerCapabilitiesAndSpelling) {
  ProgramIRBuilder p;
  auto tex = p.AddSampler({"image", SLType::Texture2DRectSampler, 0});
  auto uv = p.CreateConstruct(SLType::Float2, {p.CreateConstant(1.f)});
  p.StoreColorOutput(p.CreateTextureSample(tex, uv, "reserved"));
  ASSERT_FALSE(p.Failed()) << p.Failure();
  auto dialect = WGSLDialect();
  dialect.fragmentNames[0] = "reserved";
  dialect.appendSample = AppendRectSample;
  std::string vs, fs, error;
  EXPECT_FALSE(ProgramBodyPrinter::Print(p.IR(), dialect, &vs, &fs, &error));
  dialect.supportsRectangle = true;
  EXPECT_FALSE(dialect.supportsSampler(SLType::TextureExternalSampler));
  ASSERT_TRUE(ProgramBodyPrinter::Print(p.IR(), dialect, &vs, &fs, &error)) << error;
  EXPECT_NE(fs.find("sampleRect(image, "), std::string::npos) << fs;
  EXPECT_EQ(fs.find("reserved"), std::string::npos) << fs;
  dialect.language = ShaderLibraryLanguage::SPIRV;
  EXPECT_EQ(ShellTypeName(dialect.language, SLType::Texture2DSampler), nullptr);
  EXPECT_FALSE(ProgramBodyPrinter::Print(p.IR(), dialect, &vs, &fs, &error));
}

TEST(ProgramBodyPrinterTest, KeepsADebugNameOnceAndGeneratesTheNext) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto two = builder.CreateConstant(2.0f);
  // The nameless expression is declared first and mints a name; the second asks for that same name,
  // so it has to generate one of its own.
  const auto nameless = builder.CreateBinary(IRBinaryOp::Add, one, one);
  const auto second = builder.CreateBinary(IRBinaryOp::Add, two, two, "v0");
  // Each operand is read twice, so both are declared.
  builder.StoreColorOutput(
      builder.CreateConstruct(SLType::Float4, {nameless, second, nameless, second}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // Both are declared, each once, and the name the second asked for is already taken.
  const auto first = DeclaredName(body, "(1.0 + 1.0);");
  const auto other = DeclaredName(body, "(2.0 + 2.0);");
  ASSERT_FALSE(first.empty()) << body;
  ASSERT_FALSE(other.empty()) << body;
  EXPECT_NE(first, other) << body;
  EXPECT_EQ(body.find("(1.0 + 1.0);"), body.rfind("(1.0 + 1.0);")) << body;
  EXPECT_EQ(body.find("(2.0 + 2.0);"), body.rfind("(2.0 + 2.0);")) << body;
}

TEST(ProgramBodyPrinterTest, ComponentWritesPrintAsOneConstructor) {
  const auto builder = MakeComponentWriteProgram();
  ASSERT_FALSE(builder->Failed()) << builder->Failure();
  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder->IR(), &error)) << error;

  // The three components form one vector in every language.
  const auto glsl = PrintFragmentBody(builder->IR());
  ASSERT_FALSE(glsl.empty());
  EXPECT_NE(glsl.find("vec3(0.0, 1.0, 2.0)"), std::string::npos) << glsl;
  EXPECT_EQ(glsl.find("yuv."), std::string::npos) << glsl;

  // The production dialect, not a copy: a WGSLPrinter change to the body spelling has to reach
  // this assertion.
  const auto wgsl = PrintFragmentBody(builder->IR(), WGSLDialect());
  ASSERT_FALSE(wgsl.empty());
  EXPECT_NE(wgsl.find("vec3<f32>(0.0, 1.0, 2.0)"), std::string::npos) << wgsl;
}

TEST(ProgramBodyPrinterTest, PrintsAStepOfOneAsTheShorthand) {
  ProgramIRBuilder builder = {};
  const auto color = Black(&builder);
  {
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(4), "index",
                                  builder.CreateIntConstant(0));
    loop.finish(loop.argument());
  }
  builder.StoreColorOutput(color);

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("++index"), std::string::npos) << body;
  EXPECT_EQ(body.find("index += 1"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, PrintsTheCounterNameTheLoopOwns) {
  ProgramIRBuilder builder = {};
  const auto color = Black(&builder);
  {
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(2), "row",
                                  builder.CreateIntConstant(0));
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    loop.finish(loop.argument());
  }
  builder.StoreColorOutput(color);

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("for (int row = 0; row <= 2; ++row) {"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, RecordsAndPrintsAConditionalDiscard) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto test = builder.CreateConstant(1.0f);
  builder.CreateDiscardWhen(test);
  const auto zero = builder.CreateConstant(0.0f);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("if (1.0 > 0.0) {\n"), std::string::npos) << body;
  EXPECT_NE(body.find("discard;"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, DeclaresAHalfLocalTheBodyCanSpell) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.f);
  const auto half = builder.CreateConstruct(SLType::Half2, {zero, zero});
  ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                builder.CreateIntConstant(2), "index", half);
  loop.finish(loop.argument());
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // GLSL has no half type, so the local keeps its declaration under the precision prefix; the
  // other languages spell the half type directly.
  EXPECT_NE(body.find("highp vec2 v0 = vec2(0.0);\n"), std::string::npos) << body;
}

// A branch prints as an if statement around its body, with the test spelled as the comparison the
// node carries. The branch result is declared ahead of the branch with the value it
// holds outside it, and assigned inside it.
TEST(ProgramBodyPrinterTest, PrintsABranchOnANotEqualTest) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  ProgramIRBuilder::Region branch(&builder, IRConditionOp::NotEqual, one, zero, White(&builder));
  ASSERT_TRUE(branch.opened());
  builder.StoreColorOutput(branch.finish(Black(&builder)));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("if (1.0 != 0.0) {\n"), std::string::npos) << body;
  EXPECT_NE(body.find("highp vec4 v0 = vec4(1.0);\n"), std::string::npos) << body;
  EXPECT_NE(body.find("v0 = vec4(0.0);\n  }\n"), std::string::npos) << body;
}

// A branch body keeps the one indentation every statement of the body carries, the way a loop
// body and a conditional discard do, so a branch adds no level of its own.
TEST(ProgramBodyPrinterTest, KeepsTheBodyIndentationInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto err = zero;
  {
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::NotEqual, err, zero, err);
    ASSERT_TRUE(branch.opened());
    builder.CreateDiscardWhen(zero);
    branch.finish(builder.CreateConstant(1.0f));
  }
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(
      body.find("if (0.0 != 0.0) {\n  if (0.0 > 0.0) {\n    discard;\n  }\n  v0 = 1.0;\n  }\n"),
      std::string::npos)
      << body;
}

#ifdef __APPLE__
TEST(ProgramBodyPrinterTest, NormalizesMultibyteDecimalSeparators) {
  auto locale = newlocale(LC_NUMERIC_MASK, "fa_IR.UTF-8", nullptr);
  if (!locale) {
    GTEST_SKIP() << "Persian numeric locale unavailable";
  }
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  auto half = builder.CreateConstant(0.5f);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {half, half, half, half}));
  auto previous = uselocale(locale);
  const auto body = PrintFragmentBody(builder.IR());
  uselocale(previous);
  freelocale(locale);
  EXPECT_NE(body.find("0.5"), std::string::npos) << body;
  EXPECT_EQ(body.find(".."), std::string::npos) << body;
}
#endif

TEST(ProgramBodyPrinterTest, PrintsAScalarMinAndMax) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto left = builder.CreateConstant(0.25f);
  const auto right = builder.CreateConstant(0.75f);
  const auto smaller = builder.CreateBinary(IRBinaryOp::Min, left, right);
  const auto larger = builder.CreateBinary(IRBinaryOp::Max, left, right);
  ASSERT_NE(smaller, INVALID_VALUE_ID);
  ASSERT_NE(larger, INVALID_VALUE_ID);
  const auto one = builder.CreateConstant(1.0f);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {smaller, larger, one, one}));

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("min(0.25, 0.75)"), std::string::npos) << body;
  EXPECT_NE(body.find("max(0.25, 0.75)"), std::string::npos) << body;
}

// Every two-operand test spells its own comparison, so the printed test names both operands. The
// value the loop carries prints as the loop argument the body reads.
TEST(ProgramBodyPrinterTest, PrintsTheTwoOperandConditionalTests) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                builder.CreateIntConstant(4), "index", zero);
  auto current = loop.argument();
  for (auto op : {IRConditionOp::LessEqual, IRConditionOp::Equal, IRConditionOp::NotEqual}) {
    ProgramIRBuilder::Region branch(&builder, op, current, zero, zero);
    branch.finish(current);
  }
  loop.finish(current);
  builder.StoreColorOutput(Black(&builder));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("v0 <= 0.0"), std::string::npos) << body;
  EXPECT_NE(body.find("v0 == 0.0"), std::string::npos) << body;
  EXPECT_NE(body.find("v0 != 0.0"), std::string::npos) << body;
}

// A value is declared where its node stands, so the statement that reads it first can be the
// right operand of a conditional: the declaration comes before the test, never after it.
TEST(ProgramBodyPrinterTest, DeclaresAValueBeforeTheStatementThatReadsItFirst) {
  ProgramIRBuilder builder = {};
  const auto two = builder.CreateConstant(2.0f);
  const auto x = two;
  const auto squared = builder.CreateBinary(IRBinaryOp::Mul, x, x);
  const auto y = two;
  // The first reader of the expression is a conditional discard's right operand.
  builder.CreateDiscardWhen(IRConditionOp::NotEqual, y, squared);
  builder.StoreColorOutput(
      builder.CreateConstruct(SLType::Float4, {squared, squared, squared, squared}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  const auto declaration = body.find("= (2.0 * 2.0);");
  ASSERT_NE(declaration, std::string::npos) << body;
  EXPECT_LT(declaration, body.find("if (")) << body;
}

// An expression keeps the value its operands had when it was created: a later assignment to the
// value it read cannot reach it.
TEST(ProgramBodyPrinterTest, AnExpressionKeepsTheValueItWasCreatedWith) {
  ProgramIRBuilder builder = {};
  auto value = builder.CreateConstant(1.0f);
  const auto doubled = builder.CreateBinary(IRBinaryOp::Mul, value, builder.CreateConstant(2.0f));
  value = builder.CreateConstant(5.0f);
  EXPECT_NE(value, doubled);
  builder.StoreColorOutput(
      builder.CreateConstruct(SLType::Float4, {doubled, doubled, doubled, doubled}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("(1.0 * 2.0)"), std::string::npos) << body;
  EXPECT_EQ(body.find("(5.0 * 2.0)"), std::string::npos) << body;
}

// Two discards pin their source in two different locals, so no body declares one name twice.
TEST(ProgramBodyPrinterTest, TwoDiscardsDoNotShareOneLocalName) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto source = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.CreateDiscard(source);
  builder.CreateDiscard(source);
  builder.StoreColorOutput(source);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("discardSource ="), std::string::npos) << body;
  EXPECT_NE(body.find("discardSource1 ="), std::string::npos) << body;
  EXPECT_EQ(body.find("discardSource ="), body.rfind("discardSource =")) << body;
}

// A debug name must not collide with a discard temporary.
TEST(ProgramBodyPrinterTest, APinnedNameYieldsToALocalThatCarriesIt) {
  ProgramIRBuilder builder;
  auto white = White(&builder);
  auto source = builder.CreateBinary(IRBinaryOp::Add, white, white, "discardSource");
  builder.CreateDiscard(source);
  builder.StoreColorOutput(source);
  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("discardSource1 ="), std::string::npos) << body;
  EXPECT_EQ(body.find("discardSource ="), body.rfind("discardSource =")) << body;
  EXPECT_EQ(body.find("discardSource1 ="), body.rfind("discardSource1 =")) << body;
}

TEST(ProgramBodyPrinterTest, AvoidsDerivedSamplerNames) {
  ProgramIRBuilder builder;
  builder.EnterProcessor(0);
  auto sampler = builder.AddSampler({builder.MangleName("X"), SLType::Texture2DSampler, 0});
  auto color = builder.AddOpUniform("X_Sampler", SLType::Float4, ShaderStage::Fragment);
  auto local = builder.CreateBinary(IRBinaryOp::Add, color, color, "X_P0_Sampler");
  auto uv = builder.CreateConstruct(SLType::Float2, {builder.CreateConstant(0.5f)});
  auto texel = builder.CreateTextureSample(sampler, uv);
  auto sum = builder.CreateBinary(IRBinaryOp::Add, local, local);
  builder.StoreColorOutput(builder.CreateBinary(IRBinaryOp::Add, sum, texel));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string vs, fs, error;
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  ASSERT_TRUE(ProgramBodyPrinter::Print(builder.IR(), WGSLDialect(), &vs, &fs, &error)) << error;
  const auto localName = DeclaredName(fs, "X_Sampler_P0 + X_Sampler_P0");
  ASSERT_FALSE(localName.empty()) << fs;
  EXPECT_NE(localName, "X_P0_Sampler") << fs;
  EXPECT_NE(fs.find("textureSample(X_P0, X_P0_Sampler,"), std::string::npos) << fs;
}

TEST(ProgramBodyPrinterTest, RejectsConflictingTextureAndSamplerDeclarations) {
  for (const auto* conflict : {"X", "X_Sampler", "FragmentIn"}) {
    ProgramIRBuilder builder;
    auto sampler = builder.AddSampler({"X", SLType::Texture2DSampler, 0});
    builder.AddOpUniform(conflict, SLType::Float4, ShaderStage::Fragment);
    auto uv = builder.CreateConstruct(SLType::Float2, {builder.CreateConstant(0.5f)});
    builder.StoreColorOutput(builder.CreateTextureSample(sampler, uv));
    ASSERT_FALSE(builder.Failed()) << builder.Failure();

    std::string vs, fs, error;
    EXPECT_FALSE(ProgramBodyPrinter::Print(builder.IR(), WGSLDialect(), &vs, &fs, &error));
    EXPECT_NE(error.find(conflict), std::string::npos) << error;
    EXPECT_NE(error.find("fragment"), std::string::npos) << error;
    EXPECT_TRUE(fs.empty());
  }
}

TEST(ProgramBodyPrinterTest, RejectsSamplerNameClaimedByAnotherBinding) {
  ProgramIRBuilder builder;
  auto sampler = builder.AddSampler({"X", SLType::Texture2DSampler, 0});
  builder.AddSampler({"X_Sampler", SLType::Texture2DSampler, 0});
  auto uv = builder.CreateConstruct(SLType::Float2, {builder.CreateConstant(0.5f)});
  builder.StoreColorOutput(builder.CreateTextureSample(sampler, uv));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string vs, fs, error;
  EXPECT_FALSE(ProgramBodyPrinter::Print(builder.IR(), WGSLDialect(), &vs, &fs, &error));
  EXPECT_NE(error.find("X_Sampler"), std::string::npos) << error;
  ASSERT_TRUE(
      ProgramBodyPrinter::Print(builder.IR(), GLSLPrinter::Dialect(false), &vs, &fs, &error))
      << error;
}

TEST(ProgramBodyPrinterTest, ReservesPositionOnlyInTheVaryingStruct) {
  ProgramIRBuilder builder;
  builder.SetStage(ShaderStage::Vertex);
  auto position = builder.AddAttribute({"position", SLType::Float4, Precision::High});
  builder.StorePosition(position);
  builder.SetStage(ShaderStage::Fragment);
  auto color = builder.AddOpUniform("VertexOut", SLType::Float4, ShaderStage::Fragment);
  builder.StoreColorOutput(color);
  std::string vs, fs, error;
  ASSERT_TRUE(ProgramBodyPrinter::Print(builder.IR(), WGSLDialect(), &vs, &fs, &error)) << error;

  ProgramIRBuilder invalid;
  invalid.AddVarying({"position", SLType::Float4, Precision::High});
  EXPECT_FALSE(ProgramBodyPrinter::Print(invalid.IR(), WGSLDialect(), &vs, &fs, &error));
  EXPECT_NE(error.find("varying"), std::string::npos) << error;
  EXPECT_NE(error.find("position"), std::string::npos) << error;
}

}  // namespace tgfx
