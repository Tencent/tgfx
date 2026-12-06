/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

// The //@op pipeline at the unit level: the annotation parses, every parameter is an ordinary
// function argument, every ambiguous form fails closed with the function named, and the
// generated glue is a thin value-only Emit wrapper plus the id and description tables. The
// generated sources are only asserted for content here; the runtime links them once the
// migration's first processor batch adopts the glue.

#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include "cli/BuildCommand.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

class OperatorCodegenTest : public testing::Test {
 protected:
  void SetUp() override {
    root =
        std::filesystem::temp_directory_path() / ("tgfx_opcodegen_" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "fn");
  }

  void TearDown() override {
    std::filesystem::remove_all(root);
  }

  void WriteInc(const std::string& name, const std::string& text) {
    std::ofstream file(root / "fn" / name, std::ios::binary);
    file << text;
  }

  std::filesystem::path root = {};
};

TEST_F(OperatorCodegenTest, ParsesEveryParameterAsAPlainArgument) {
  WriteInc("op_all.inc",
           "//@op AllKinds\n"
           "//@frag\n"
           "vec4 pmAllKinds(vec4 color, int radius, highp float scale, sampler2D tex) "
           "{ return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  const auto& signature = signatures[0];
  EXPECT_EQ(signature.opName, "AllKinds");
  EXPECT_EQ(signature.functionName, "pmAllKinds");
  EXPECT_EQ(signature.stage, "fragment");
  ASSERT_EQ(signature.params.size(), 4u);
  EXPECT_EQ(signature.params[0].type, "vec4");
  EXPECT_EQ(signature.params[0].name, "color");
  EXPECT_EQ(signature.params[1].type, "int");
  EXPECT_EQ(signature.params[2].type, "float");
  EXPECT_EQ(signature.params[3].type, "sampler2D");
  EXPECT_EQ(signature.params[3].name, "tex");
}

TEST_F(OperatorCodegenTest, DropsAStrayRoleAnnotation) {
  // A leftover marker from the retired role model is dropped, not read: the call site decides
  // every parameter's source, so the annotation cannot change the parsed parameter.
  WriteInc("op_stray.inc",
           "//@op Stray\n"
           "//@frag\n"
           "vec4 pmStray(vec4 color /*@in*/, float scale) { return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  ASSERT_EQ(signatures[0].params.size(), 2u);
  EXPECT_EQ(signatures[0].params[0].type, "vec4");
  EXPECT_EQ(signatures[0].params[0].name, "color");
  EXPECT_EQ(signatures[0].params[1].name, "scale");
}

TEST_F(OperatorCodegenTest, ReadsTheStageLineAndSkipsUnannotatedFunctions) {
  WriteInc("op_vert.inc",
           "//@op VertOp\n"
           "//@vert\n"
           "float pmVertOp(float value) { return value; }\n");
  WriteInc("helper.inc", "//@function pmHelper\nfloat pmHelper(float v) { return v; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  EXPECT_EQ(signatures[0].stage, "vertex");
  EXPECT_EQ(signatures[0].functionName, "pmVertOp");
}

TEST_F(OperatorCodegenTest, DefaultsAnOperatorWithoutAStageLineToFragment) {
  // The fragment stage is the common case, so a declared operator needs no //@frag line.
  WriteInc("op_default.inc",
           "//@op Defaulted\n"
           "vec4 pmDefaulted(vec4 color) { return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  EXPECT_EQ(signatures[0].stage, "fragment");
  EXPECT_EQ(signatures[0].functionName, "pmDefaulted");
}

TEST_F(OperatorCodegenTest, TheOptionalFunctionAnnotationCrossChecksTheSignature) {
  // A matching //@function name passes and keeps feeding the legacy prefix form.
  WriteInc("op_checked.inc",
           "//@function pmChecked Chain\n"
           "//@op Checked\n"
           "//@frag\n"
           "vec4 pmChecked(float v) { return vec4(v); }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  EXPECT_EQ(signatures[0].functionName, "pmChecked");

  // A mismatching one fails closed.
  std::filesystem::remove_all(root / "fn");
  std::filesystem::create_directories(root / "fn");
  WriteInc("op_mismatch.inc",
           "//@function pmWrong\n"
           "//@op Mismatch\n"
           "//@frag\n"
           "vec4 pmMismatch(float v) { return vec4(v); }\n");
  EXPECT_FALSE(CollectOperatorSignatures(root.string(), &signatures, &error));
  EXPECT_NE(error.find("does not match the signature"), std::string::npos) << error;
}

TEST_F(OperatorCodegenTest, RejectsTheAmbiguousForms) {
  const std::string cases[] = {
      "//@op A\n//@frag\nvec4 pmA(/*@in*/ float k[4]) { return vec4(0.0); }\n",
      "//@op A\n//@frag\nvec4 pmA(Foo bar) { return vec4(0.0); }\n",
      "//@op A\n//@frag\nvec4 pmA(float m[3]) { return vec4(0.0); }\n",
      "//@op A\n//@frag\nvec4 pmA(float v) { return vec4(v); }\n"
      "//@op A\n//@frag\nvec4 pmB(float v) { return vec4(v); }\n",
      "//@op A fragment\n//@frag\nfloat pmA(float v) { return v; }\n",
      "//@frag\nfloat pmA(float v) { return v; }\n",
      "//@op A\n//@frag\n//@vert\nfloat pmA(float v) { return v; }\n",
  };
  for (const auto& text : cases) {
    std::filesystem::remove_all(root / "fn");
    std::filesystem::create_directories(root / "fn");
    WriteInc("case.inc", text);
    std::vector<OperatorSignature> signatures = {};
    std::string error;
    EXPECT_FALSE(CollectOperatorSignatures(root.string(), &signatures, &error))
        << "expected a rejection for: " << text;
    EXPECT_FALSE(error.empty());
  }
}

TEST_F(OperatorCodegenTest, RejectsADuplicateOpAnnotation) {
  WriteInc("op_twice.inc",
           "//@op Twice\n//@op Twice\n//@frag\nfloat pmTwice(float v) { return v; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  EXPECT_FALSE(CollectOperatorSignatures(root.string(), &signatures, &error));
  EXPECT_FALSE(error.empty());
}

TEST_F(OperatorCodegenTest, GeneratesTheEnumTableAndTheManifest) {
  WriteInc("op_luma.inc",
           "//@op GlueLuma\n"
           "//@frag\n"
           "vec4 pmApplyLuma(vec4 color, float kr, float kg, float kb) { return color; }\n");
  WriteInc("op_const_color.inc",
           "//@op GlueConstColor\n"
           "//@frag\n"
           "vec4 pmApplyConstColor(vec4 constColor, vec4 inputColor, int inputMode) "
           "{ return constColor; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 2u);

  const auto headerPath = root / "GeneratedOperators.h";
  const auto sourcePath = root / "GeneratedOperators.cpp";
  const auto idsPath = root / "GeneratedOperatorIDs.h";
  const auto manifestPath = root / "GeneratedOperatorManifest.h";
  ASSERT_TRUE(WriteGeneratedOperators(signatures, headerPath.string(), sourcePath.string(),
                                      idsPath.string(), manifestPath.string(), &error))
      << error;

  std::ifstream headerFile(headerPath);
  std::string header((std::istreambuf_iterator<char>(headerFile)),
                     std::istreambuf_iterator<char>());
  // The call glue is hand-written per operator in src/gpu/ops; the generator emits only the
  // operator card, the id enum, the parameter tables and the manifest.
  EXPECT_EQ(header.find("struct GlueConstColorOp {"), std::string::npos);
  EXPECT_EQ(header.find("static ValueID Emit("), std::string::npos);
  EXPECT_NE(header.find("///   vec4 pmApplyLuma(vec4 color, float kr, float kg, float kb)"),
            std::string::npos);
  EXPECT_EQ(header.find("Uniforms"), std::string::npos);
  EXPECT_EQ(header.find("EnsureUniforms"), std::string::npos);

  std::ifstream sourceFile(sourcePath);
  std::string source((std::istreambuf_iterator<char>(sourceFile)),
                     std::istreambuf_iterator<char>());
  EXPECT_NE(source.find("kGeneratedOperators[]"), std::string::npos);
  EXPECT_NE(source.find("OperatorID::GlueConstColor,"), std::string::npos);
  EXPECT_NE(source.find("OperatorID::GlueLuma,"), std::string::npos);
  EXPECT_NE(source.find("\"pmApplyLuma\""), std::string::npos);
  EXPECT_NE(source.find("\"pmApplyConstColor\""), std::string::npos);
  EXPECT_NE(source.find("kGlueLumaParams[]"), std::string::npos);
  EXPECT_NE(source.find("const uint32_t kGeneratedOperatorCount = 2;"), std::string::npos);
  EXPECT_EQ(source.find("::Emit("), std::string::npos);
  EXPECT_EQ(source.find("AddOpUniform"), std::string::npos);
  EXPECT_EQ(source.find("setData"), std::string::npos);
}

TEST_F(OperatorCodegenTest, GeneratesNoCallGlue) {
  // The manifest pair carries the descriptions and the tables only: the typed Emit lives in
  // GeneratedOps.gen.h, so no call glue is duplicated into these two files.
  WriteInc("op_luma.inc",
           "//@op Luma\n"
           "//@frag\n"
           "vec4 pmApplyLuma(vec4 color, float kr, float kg, float kb) { return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);

  const auto headerPath = root / "GeneratedOperators.h";
  const auto sourcePath = root / "GeneratedOperators.cpp";
  const auto idsPath = root / "GeneratedOperatorIDs.h";
  const auto manifestPath = root / "GeneratedOperatorManifest.h";
  ASSERT_TRUE(WriteGeneratedOperators(signatures, headerPath.string(), sourcePath.string(),
                                      idsPath.string(), manifestPath.string(), &error))
      << error;

  std::ifstream headerFile(headerPath);
  std::string header((std::istreambuf_iterator<char>(headerFile)),
                     std::istreambuf_iterator<char>());
  EXPECT_EQ(header.find("struct LumaOp {"), std::string::npos);
  std::ifstream sourceFile(sourcePath);
  std::string source((std::istreambuf_iterator<char>(sourceFile)),
                     std::istreambuf_iterator<char>());
  EXPECT_EQ(source.find("LumaOp::Emit"), std::string::npos);
  // The manifest still carries the operator: the glue calls CreateCall with it.
  EXPECT_NE(source.find("OperatorID::Luma,"), std::string::npos);
}

TEST_F(OperatorCodegenTest, GeneratesTheTypedGlueHeader) {
  WriteInc("op_glue.inc",
           "//@op Glue\n"
           "vec4 pmGlue(vec4 color, int mode, sampler2D tex) { return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);

  const auto opsPath = root / "GeneratedOps.gen.h";
  ASSERT_TRUE(WriteGeneratedOpsHeader(signatures, opsPath.string(), &error)) << error;

  std::ifstream opsFile(opsPath);
  std::string ops((std::istreambuf_iterator<char>(opsFile)), std::istreambuf_iterator<char>());
  EXPECT_NE(ops.find("struct GlueOp {"), std::string::npos);
  EXPECT_NE(ops.find("static constexpr OperatorID kId = OperatorID::Glue;"), std::string::npos);
  EXPECT_NE(ops.find("static constexpr char color[] = \"color\";"), std::string::npos);
  EXPECT_NE(ops.find("static constexpr char mode[] = \"mode\";"), std::string::npos);
  EXPECT_NE(ops.find("{color, SLType::Float4}"), std::string::npos);
  EXPECT_NE(ops.find("{mode, SLType::Int}"), std::string::npos);
  EXPECT_NE(ops.find("static Value<Float4> Emit(ProgramIRBuilder* ir, Value<Float4> color, int mode, "
                     "Value<Texture2D> tex)"),
            std::string::npos);
  // The int parameter bakes into a shader constant; a typed value passes its id.
  EXPECT_NE(ops.find("ir->CreateIntConstant(mode)"), std::string::npos);
  EXPECT_NE(ops.find("color.id()"), std::string::npos);
}

TEST_F(OperatorCodegenTest, RefusesAParameterWithoutATypedTag) {
  WriteInc("op_untagged.inc",
           "//@op Untagged\n"
           "vec4 pmUntagged(ivec2 index) { return vec4(0.0); }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  const auto opsPath = root / "GeneratedOps.gen.h";
  EXPECT_FALSE(WriteGeneratedOpsHeader(signatures, opsPath.string(), &error));
  EXPECT_NE(error.find("no typed tag"), std::string::npos) << error;
}

TEST_F(OperatorCodegenTest, EmitsTheOperatorCard) {
  WriteInc("op_luma.inc",
           "//@op GlueLuma\n"
           "//@frag\n"
           "vec4 pmApplyLuma(vec4 color, float kr, float kg, float kb) { return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);

  const auto headerPath = root / "GeneratedOperators.h";
  const auto sourcePath = root / "GeneratedOperators.cpp";
  const auto idsPath = root / "GeneratedOperatorIDs.h";
  const auto manifestPath = root / "GeneratedOperatorManifest.h";
  ASSERT_TRUE(WriteGeneratedOperators(signatures, headerPath.string(), sourcePath.string(),
                                      idsPath.string(), manifestPath.string(), &error))
      << error;

  std::ifstream headerFile(headerPath);
  std::string header((std::istreambuf_iterator<char>(headerFile)),
                     std::istreambuf_iterator<char>());
  EXPECT_NE(header.find("/// Source: fn/op_luma.inc"), std::string::npos);
  EXPECT_NE(header.find("///   vec4 pmApplyLuma(vec4 color, float kr, float kg, float kb)"),
            std::string::npos);
  EXPECT_NE(header.find("/// Stage: fragment"), std::string::npos);
  EXPECT_EQ(header.find("/*@in*/"), std::string::npos);
  EXPECT_EQ(header.find("/// Uniforms"), std::string::npos);
  EXPECT_NE(header.find("all emit through these operators"), std::string::npos);
}

TEST_F(OperatorCodegenTest, GeneratesAnEmptyTableWithoutAnnotations) {
  WriteInc("helper.inc", "//@function pmHelper\nfloat pmHelper(float v) { return v; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectOperatorSignatures(root.string(), &signatures, &error)) << error;
  EXPECT_TRUE(signatures.empty());

  const auto headerPath = root / "GeneratedOperators.h";
  const auto sourcePath = root / "GeneratedOperators.cpp";
  const auto idsPath = root / "GeneratedOperatorIDs.h";
  const auto manifestPath = root / "GeneratedOperatorManifest.h";
  ASSERT_TRUE(WriteGeneratedOperators(signatures, headerPath.string(), sourcePath.string(),
                                      idsPath.string(), manifestPath.string(), &error))
      << error;

  std::ifstream sourceFile(sourcePath);
  std::string source((std::istreambuf_iterator<char>(sourceFile)),
                     std::istreambuf_iterator<char>());
  EXPECT_NE(source.find("const uint32_t kGeneratedOperatorCount = 0;"), std::string::npos);
  EXPECT_NE(source.find("return nullptr;"), std::string::npos);
}

}  // namespace
}  // namespace tgfx
