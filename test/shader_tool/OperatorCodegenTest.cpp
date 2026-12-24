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
// generated glue is a thin typed function plus the id and description tables. The
// generated sources are only asserted for content here; the runtime links them once the
// migration's first processor batch adopts the glue.

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include "ScratchDir.h"
#include "cli/BuildCommand.h"
#include "cli/catalog/CatalogScan.h"
#include "compile/StageCompiler.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

class OperatorCodegenTest : public testing::Test {
 protected:
  void SetUp() override {
    root = scratch.dir();
    std::filesystem::create_directories(root / "fn");
  }

  void WriteInc(const std::string& name, const std::string& text) {
    std::ofstream file(root / "fn" / name, std::ios::binary);
    file << text;
  }

  bool CollectSignatures(std::vector<OperatorSignature>* signatures, std::string* error) {
    std::vector<CatalogEntry> entries = {};
    return CollectCatalogEntries(root.string(), &entries, error, nullptr) &&
           CollectOperatorSignatures(entries, signatures, error);
  }

  // The scratch directory removes itself with the fixture, so the test needs no teardown.
  ScratchDir scratch{"opcodegen"};
  std::filesystem::path root = {};
};

TEST_F(OperatorCodegenTest, ParsesEveryParameterAsAPlainArgument) {
  WriteInc("op_all.inc",
           "//@op\n"
           "vec4 AllKinds(vec4 color, int radius, highp float scale, sampler2D tex) "
           "{ return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  const auto& signature = signatures[0];
  EXPECT_EQ(signature.opName, "AllKinds");
  EXPECT_EQ(signature.functionName, "tgfxAllKinds");
  EXPECT_EQ(signature.stage, "fragment");
  ASSERT_EQ(signature.params.size(), 4u);
  EXPECT_EQ(signature.params[0].type, "vec4");
  EXPECT_EQ(signature.params[0].name, "color");
  EXPECT_EQ(signature.params[1].type, "int");
  EXPECT_EQ(signature.params[2].type, "float");
  EXPECT_EQ(signature.params[3].type, "sampler2D");
  EXPECT_EQ(signature.params[3].name, "tex");
}

TEST_F(OperatorCodegenTest, PreservesSourceLinesAndTokenBoundaries) {
  WriteInc("op.inc",
           "/*\r\n//@bad\r\n#include\r\n*/\r\n//@op\r\nfloat\npmStray (float/*sep*/a) { // "
           "x\nreturn a; }");
  std::vector<OperatorSignature> signatures;
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  EXPECT_EQ(signatures[0].opLine, 5u);
  EXPECT_EQ(signatures[0].params.at(0).name, "a");
}

TEST_F(OperatorCodegenTest, RejectsUnknownAndMisplacedDirectives) {
  for (auto bad : {"//@vertx", "//@function pmA", "//@frag", "/*@in*/", "#pragma tgfx_x", "/*",
                   "float x() { //@op X"}) {
    WriteInc("bad.inc", std::string("//@op\n") + bad + "\nfloat A(float v){return v;}\n");
    std::vector<OperatorSignature> signatures;
    std::string error;
    EXPECT_FALSE(CollectSignatures(&signatures, &error));
    EXPECT_NE(error.find("bad.inc: 2:"), std::string::npos) << error;
  }
}

TEST_F(OperatorCodegenTest, ReadsTheStageLineAndSkipsUnannotatedFunctions) {
  WriteInc("op_vert.inc",
           "//@op\n"
           "//@vert\n"
           "float VertOp(float value) { return value; }\n");
  WriteInc("helper.inc", "float Helper(float v) { return v; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  EXPECT_EQ(signatures[0].stage, "vertex");
  EXPECT_EQ(signatures[0].functionName, "tgfxVertOp");
}

TEST_F(OperatorCodegenTest, DefaultsAnOperatorWithoutAStageLineToFragment) {
  WriteInc("op_default.inc",
           "//@op\n"
           "vec4 Defaulted(vec4 color) { return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);
  EXPECT_EQ(signatures[0].stage, "fragment");
  EXPECT_EQ(signatures[0].functionName, "tgfxDefaulted");
}

TEST_F(OperatorCodegenTest, RejectsAStageOutsideTheTwoStages) {
  // The generated table turns the stage into an enum and the glue header quotes it verbatim, so a
  // value outside the two stages must fail here instead of silently becoming a fragment operator.
  WriteInc("op_stage.inc",
           "//@op\n"
           "vec4 Staged(vec4 color) { return color; }\n");
  std::vector<CatalogEntry> entries = {};
  std::string error = {};
  ASSERT_TRUE(CollectCatalogEntries(root.string(), &entries, &error, nullptr)) << error;
  ASSERT_EQ(entries.size(), 1u);
  entries[0].opStage = "compute";
  std::vector<OperatorSignature> signatures = {};
  EXPECT_FALSE(CollectOperatorSignatures(entries, &signatures, &error));
  EXPECT_NE(error.find("must be 'vertex' or 'fragment'"), std::string::npos) << error;
}

TEST_F(OperatorCodegenTest, RejectsTheAmbiguousForms) {
  const std::string cases[] = {
      "//@op\nvec4 A(float k[4]) { return vec4(0.0); }\n",
      "//@op\nvec4 A(Foo bar) { return vec4(0.0); }\n",
      "//@op\nvec4 A(float m[3]) { return vec4(0.0); }\n",
      "//@op\nvec4 A(float v) { return vec4(v); }\n"
      "//@op\nvec4 A(float v) { return vec4(v); }\n",
      "float main(float x){return x;}",
      "//@export\nfloat tgfxA(float x){return x;}\n//@op\nfloat A(float x){return x;}",
      "//@op Old\nfloat A(float x){return x;}",
      "//@export\n//@op\nfloat A(float x){return x;}",
      "//@op A fragment\nfloat A(float v) { return v; }\n",
      "//@vert\nfloat A(float v) { return v; }\n",
      "//@op\n//@vert\n//@vert\nfloat A(float v) { return v; }\n",
  };
  for (const auto& text : cases) {
    std::filesystem::remove_all(root / "fn");
    std::filesystem::create_directories(root / "fn");
    WriteInc("case.inc", text);
    std::vector<OperatorSignature> signatures = {};
    std::string error;
    EXPECT_FALSE(CollectSignatures(&signatures, &error)) << "expected a rejection for: " << text;
    EXPECT_FALSE(error.empty());
  }
}

TEST_F(OperatorCodegenTest, RejectsUnresolvedCallsCyclesAndDuplicates) {
  WriteInc("b.inc", "//@export\nfloat b(float x){return a(x);}");
  for (auto name : {"missing", "a", "b"}) {
    WriteInc("a.inc",
             std::string("//@export\nfloat a(float x){\nreturn ") + name + " /* call */ (x);}");
    std::vector<OperatorSignature> signatures;
    std::string error;
    EXPECT_FALSE(CollectSignatures(&signatures, &error));
    EXPECT_NE(error.find(name == std::string("missing") ? "a.inc:3"
                         : name == std::string("a")     ? "a -> a"
                                                        : "a -> b -> a"),
              std::string::npos)
        << error;
  }
  WriteInc("a.inc", "//@export\nfloat b(float x){return x;}");
  std::vector<OperatorSignature> signatures;
  std::string error;
  EXPECT_FALSE(CollectSignatures(&signatures, &error));
  EXPECT_NE(error.find("a.inc"), std::string::npos);
  EXPECT_NE(error.find("b.inc"), std::string::npos);
}

TEST_F(OperatorCodegenTest, CompilesGlslOnlyRootsInTheDeclaredStage) {
  StageCompiler compiler;
  const auto glsl = ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL);
  for (auto source :
       {"//@vert\nfloat Stage(float x){return dFdx(x);}", "float Stage(float x){return vec4(x);}",
        "float Stage(float x){return missing(x);}"}) {
    WriteInc("stage.inc", std::string("//@op\n") + source);
    std::string error;
    EXPECT_FALSE(WriteShaderLibraryBundle(root.string(), (root / "test.bundle").string(), &compiler,
                                          glsl, &error, nullptr, ShaderLibraryCompression::None,
                                          true));
    EXPECT_NE(error.find("stage.inc:"), std::string::npos) << error;
  }
}

TEST_F(OperatorCodegenTest, BindsEffectsThroughActualCalls) {
  WriteInc("helper.inc", "//@export\nfloat helper(float a){return dFdx /*gap*/ (a);}");
  struct Case {
    const char* expr;
    bool uniformExecution;
    bool varying;
  };
  for (auto [expr, uniformExecution, varying] :
       {Case{"samplerWeight", false, false}, Case{"helper(samplerWeight)", true, true},
        Case{"textureLod(tex,vec2(0.),0.).x", false, true},
        Case{"texture (tex,vec2(0.)).x", true, true}}) {
    WriteInc(
        "root.inc",
        std::string("//@op\nfloat Root(sampler2D tex,float samplerWeight){return ") + expr + ";}");
    std::vector<OperatorSignature> ops;
    std::string error;
    ASSERT_TRUE(CollectSignatures(&ops, &error)) << error;
    ASSERT_EQ(ops.size(), 1u);
    EXPECT_EQ(ops[0].requiresUniformExecution, uniformExecution);
    EXPECT_EQ(ops[0].resultMayVary, varying);
  }
  for (auto body :
       {"return gl_FrontFacing ? x : 0.;", "return gl_FragCoord.x;", "discard; return x;",
        "if(x>0.)return helper(x);return x;", "return x>0.?dFdx(x):0.;"}) {
    WriteInc("root.inc", std::string("//@op\nfloat Root(float x){") + body + "}");
    std::vector<OperatorSignature> ops;
    std::string error;
    EXPECT_FALSE(CollectSignatures(&ops, &error));
    EXPECT_NE(error.find("root.inc:2"), std::string::npos) << error;
  }
}

TEST_F(OperatorCodegenTest, ResolvesPrivateFunctionsWithinTheirFile) {
  WriteInc("a.inc",
           "float local(float x){return x;}\n//@op\nfloat First(float x){return local(x);}");
  WriteInc("b.inc",
           "float local(float x){return -x;}\n//@op\nfloat Second(float x){return local(x);}");
  std::string error;
  std::vector<CatalogEntry> entries;
  ASSERT_TRUE(CollectCatalogEntries(root.string(), &entries, &error, nullptr)) << error;
  ASSERT_EQ(entries.size(), 4u);
  for (const auto& entry : entries) {
    if (entry.visibility != CatalogEntry::Visibility::Operator) continue;
    ASSERT_EQ(entry.dependencies.size(), 1u);
    const auto& helper = entries[entry.dependencies.front()];
    EXPECT_EQ(entry.path, helper.path);
    EXPECT_NE(entry.source.find(helper.name + "(x)"), std::string::npos);
  }
  WriteInc("b.inc", "//@op\nfloat Second(float x){return local(x);}");
  EXPECT_FALSE(CollectCatalogEntries(root.string(), &entries, &error, nullptr));
  EXPECT_NE(error.find("private"), std::string::npos) << error;
  WriteInc("b.inc",
           "//@op\n//@vert\nfloat Second(float x){return middle(x);}\nfloat middle(float x){return "
           "First(x);}");
  EXPECT_FALSE(CollectCatalogEntries(root.string(), &entries, &error, nullptr));
}

TEST_F(OperatorCodegenTest, RenamesOnlyBoundIdentifiers) {
  WriteInc("a.inc",
           "float local(float x){return x;}\n//@op\nfloat First(float x){return local(x);}\n"
           "//@op\nfloat Second(float local){return First(local);}");
  std::string error;
  std::vector<CatalogEntry> entries;
  ASSERT_TRUE(CollectCatalogEntries(root.string(), &entries, &error, nullptr)) << error;
  for (const auto& entry : entries) {
    if (entry.sourceName() == "Second") {
      EXPECT_NE(entry.source.find("tgfxSecond(float local){return tgfxFirst(local);}"),
                std::string::npos);
      return;
    }
  }
  FAIL() << "missing Second";
}

TEST_F(OperatorCodegenTest, SplitsDefinitionsAndBindsOnlyReachableCalls) {
  WriteInc("ignored.txt", "not a shader");
  WriteInc("multi.inc",
           "//@op\nfloat One(float x){return late(x);}\n"
           "float late(float x){return x;} float unused(float y){return y;}\n"
           "//@op\nfloat Two(float x){return One(x);}");
  std::string error;
  std::vector<std::string> warnings;
  std::vector<CatalogEntry> entries;
  ASSERT_TRUE(CollectCatalogEntries(root.string(), &entries, &error, &warnings)) << error;
  ASSERT_EQ(entries.size(), 3u);
  ASSERT_EQ(warnings.size(), 1u);
  EXPECT_NE(warnings.front().find("unused helper unused"), std::string::npos) << warnings.front();
  EXPECT_EQ(entries[1].opLine, 1u);
  EXPECT_EQ(entries[2].opLine, 4u);
  EXPECT_EQ(entries[1].dependencies, std::vector<size_t>{0});
  EXPECT_EQ(entries[2].dependencies, std::vector<size_t>{1});
  EXPECT_EQ(entries[0].source.find("unused"), std::string::npos);
  WriteInc("multi.inc", "float late(float x){return x;}\n//@op\n");
  EXPECT_FALSE(CollectCatalogEntries(root.string(), &entries, &error, nullptr));
  EXPECT_NE(error.find("multi.inc: 2:"), std::string::npos) << error;
}

TEST_F(OperatorCodegenTest, RejectsADuplicateOpAnnotation) {
  WriteInc("op_twice.inc", "//@op\n//@op\nfloat Twice(float v) { return v; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  EXPECT_FALSE(CollectSignatures(&signatures, &error));
  EXPECT_FALSE(error.empty());
}

TEST_F(OperatorCodegenTest, GeneratesTheEnumTableAndTheManifest) {
  WriteInc("op_luma.inc",
           "//@op\n"
           "vec4 GlueLuma(vec4 color, float kr, float kg, float kb) { return color; }\n");
  WriteInc("op_const_color.inc",
           "//@op\n"
           "vec4 GlueConstColor(vec4 constColor, vec4 inputColor, int inputMode) "
           "{ return constColor; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 2u);

  GeneratedOperators generated;
  ASSERT_TRUE(GenerateOperators(signatures, &generated, &error)) << error;
  const auto& source = generated.source;
  EXPECT_NE(source.find("OperatorID::GlueConstColor,"), std::string::npos);
  EXPECT_NE(source.find("OperatorID::GlueLuma,"), std::string::npos);
  EXPECT_NE(source.find("\"tgfxGlueLuma\""), std::string::npos);
  EXPECT_NE(source.find("\"tgfxGlueConstColor\""), std::string::npos);
  EXPECT_NE(
      generated.manifest.find("extern const std::array<OperatorDesc, 2> GENERATED_OPERATOR_DESCS;"),
      std::string::npos);
  EXPECT_NE(source.find("constexpr std::array<OperatorDesc, 2> DESCS ="), std::string::npos);
  EXPECT_NE(source.find("const std::array<OperatorDesc, 2> GENERATED_OPERATOR_DESCS = DESCS;"),
            std::string::npos);
  EXPECT_EQ(source.find("ctx.op<"), std::string::npos);
  EXPECT_EQ(source.find("AddOpUniform"), std::string::npos);
  EXPECT_EQ(source.find("setData"), std::string::npos);
}

TEST_F(OperatorCodegenTest, GeneratesNoCallGlue) {
  // The manifest pair carries the descriptions and the tables only: the typed API lives in
  // GeneratedOps.gen.h, so no call glue is duplicated into these two files.
  WriteInc("op_luma.inc",
           "//@op\n"
           "vec4 Luma(vec4 color, float kr, float kg, float kb) { return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);

  GeneratedOperators generated;
  ASSERT_TRUE(GenerateOperators(signatures, &generated, &error)) << error;
  const auto& source = generated.source;
  EXPECT_EQ(source.find("ops::Luma"), std::string::npos);
  // The manifest still carries the operator: the glue calls CreateCall with it.
  EXPECT_NE(source.find("OperatorID::Luma,"), std::string::npos);
}

TEST_F(OperatorCodegenTest, GeneratesTheTypedGlueHeader) {
  WriteInc("op_glue.inc",
           "//@op\n"
           "vec4 Glue(vec4 ctx, int ID, sampler2D tex) { return ctx; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  ASSERT_EQ(signatures.size(), 1u);

  GeneratedOperators generated;
  ASSERT_TRUE(GenerateOperators(signatures, &generated, &error)) << error;
  const auto& ops = generated.ops;
  EXPECT_NE(ops.find("/// Source: fn/op_glue.inc\n"), std::string::npos);
  EXPECT_NE(ops.find("namespace tgfx::ops"), std::string::npos);
  EXPECT_EQ(ops.find("ctx.constant("), std::string::npos);
  // The header carries no parameter-name table: a processor spells a uniform through its
  // TGFX_UNIFORM_STRUCT table, and nothing reads per-operator names.
  EXPECT_EQ(ops.find("static constexpr char color[]"), std::string::npos);
  EXPECT_EQ(ops.find("PARAMS"), std::string::npos);
  EXPECT_EQ(ops.find("op_glue.inc:"), std::string::npos);
  EXPECT_NE(generated.source.find("\"fn/op_glue.inc\", 1"), std::string::npos);
  EXPECT_NE(
      ops.find(
          "inline Value<Float4> Glue(const ShaderCtx& ctx, Value<Float4> arg0, Value<Int1> arg1, "
          "Value<Texture2D> arg2)"),
      std::string::npos);
  EXPECT_NE(ops.find(">(OperatorID::Glue, arg0, arg1, arg2)"), std::string::npos);
}

TEST_F(OperatorCodegenTest, RefusesAParameterWithoutATypedTag) {
  WriteInc("op_untagged.inc",
           "//@op\n"
           "vec4 Untagged(ivec2 index) { return vec4(0.0); }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  GeneratedOperators generated;
  EXPECT_FALSE(GenerateOperators(signatures, &generated, &error));
  EXPECT_NE(error.find("no typed tag"), std::string::npos) << error;
}

TEST_F(OperatorCodegenTest, RejectsAnUnexpandedIncludeDirective) {
  WriteInc("op_include.inc",
           "//@op\n"
           "#include \"../outside.inc\"\n"
           "vec4 Included(vec4 color) { return color; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  EXPECT_FALSE(CollectSignatures(&signatures, &error));
  EXPECT_NE(error.find("do not support #include"), std::string::npos) << error;
}

TEST_F(OperatorCodegenTest, GeneratesAnEmptyTableWithoutAnnotations) {
  WriteInc("helper.inc", "float Helper(float v) { return v; }\n");
  std::vector<OperatorSignature> signatures = {};
  std::string error;
  ASSERT_TRUE(CollectSignatures(&signatures, &error)) << error;
  EXPECT_TRUE(signatures.empty());

  GeneratedOperators generated;
  ASSERT_TRUE(GenerateOperators(signatures, &generated, &error)) << error;
  const auto& source = generated.source;
  EXPECT_NE(source.find("constexpr std::array<OperatorDesc, 0>"), std::string::npos);
}

}  // namespace
}  // namespace tgfx
