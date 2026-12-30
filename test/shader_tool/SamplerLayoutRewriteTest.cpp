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
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#ifdef TGFX_SHADER_TOOL_HAS_TINT
#include <string>
#include "compile/SamplerLayoutRewrite.h"
#include "compile/WgslTranslator.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {
const std::string ImageDeclaration = "layout(set = 2, binding = 5) uniform sampler2D imageA;\n";
}

TEST(SamplerLayoutRewriteTest, AssignsSequentialBindings) {
  auto source = ImageDeclaration + "layout(set = 2, binding = 2) uniform sampler2D imageB;";
  EXPECT_EQ(RewriteSamplerLayoutForWGSL(source),
            "layout(set = 2, binding = 0) uniform texture2D imageA;\n"
            "layout(set = 2, binding = 1) uniform sampler imageA_Sampler;\n"
            "layout(set = 2, binding = 2) uniform texture2D imageB;\n"
            "layout(set = 2, binding = 3) uniform sampler imageB_Sampler;");
}

TEST(SamplerLayoutRewriteTest, PreservesExplicitBindings) {
  EXPECT_EQ(RewriteSamplerLayoutForWGSL(ImageDeclaration, true),
            "layout(set = 2, binding = 0 + 2 * (5)) uniform texture2D imageA;\n"
            "layout(set = 2, binding = 0 + 2 * (5) + 1) uniform sampler imageA_Sampler;\n");
}

TEST(SamplerLayoutRewriteTest, RewritesTextureLookups) {
  auto result = RewriteSamplerLayoutForWGSL(
      ImageDeclaration +
      "vec4 f(vec2 uv) { return texture(imageA, uv) + textureLod(imageA, uv, 0.0); }");
  EXPECT_NE(result.find("texture(sampler2D(imageA, imageA_Sampler), uv)"), std::string::npos);
  EXPECT_NE(result.find("textureLod(sampler2D(imageA, imageA_Sampler), uv, 0.0)"),
            std::string::npos);
}

TEST(SamplerLayoutRewriteTest, RewritesTextureQueries) {
  auto result = RewriteSamplerLayoutForWGSL(
      ImageDeclaration +
      "ivec2 size() { return textureSize(imageA, textureQueryLevels(imageA) - 1); }");
  EXPECT_NE(result.find("textureSize(sampler2D(imageA, imageA_Sampler), "
                        "textureQueryLevels(sampler2D(imageA, imageA_Sampler)) - 1)"),
            std::string::npos);
}

TEST(SamplerLayoutRewriteTest, SplitsSamplerParameters) {
  auto result = RewriteSamplerLayoutForWGSL(
      ImageDeclaration +
      "vec4 readColor(sampler2D tex) { return texture(tex, vec2(0.5)); }\n"
      "vec4 color() { return readColor(imageA); }");
  EXPECT_NE(result.find("readColor(texture2D tex, sampler tex_Sampler)"), std::string::npos);
  EXPECT_NE(result.find("texture(sampler2D(tex, tex_Sampler), vec2(0.5))"), std::string::npos);
  EXPECT_NE(result.find("readColor(imageA, imageA_Sampler)"), std::string::npos);
}

TEST(SamplerLayoutRewriteTest, PreservesNestedArguments) {
  auto result = RewriteSamplerLayoutForWGSL(
      ImageDeclaration +
      "vec4 readColor(vec2 uv, sampler2D tex) { return texture(tex, uv); }\n"
      "vec4 color() { return readColor(vec2(0.25, 0.75), imageA); }");
  EXPECT_NE(result.find("readColor(vec2(0.25, 0.75), imageA, imageA_Sampler)"), std::string::npos);
}

TEST(SamplerLayoutRewriteTest, AvoidsSamplerNameCollisions) {
  auto result = RewriteSamplerLayoutForWGSL(
      ImageDeclaration +
      "float imageA_Sampler;\nvec4 color() { return texture(imageA, vec2(0.5)); }");
  EXPECT_NE(result.find("uniform sampler imageA_Sampler0;"), std::string::npos);
  EXPECT_NE(result.find("float imageA_Sampler;"), std::string::npos);
  EXPECT_NE(result.find("sampler2D(imageA, imageA_Sampler0)"), std::string::npos);
}

TEST(SamplerLayoutRewriteTest, IgnoresCommentedBindingsInTemplateSources) {
  const auto source = "#version 450\n// " + ImageDeclaration + "/* " + ImageDeclaration + " */\n" +
                      ImageDeclaration + "void main() {}\n";
  std::string error;
  const auto result = PrepareWgslSource(source, ShaderStageType::Fragment, &error);
  ASSERT_TRUE(error.empty()) << error;
  EXPECT_NE(result.find("binding = 0) uniform texture2D imageA;"), std::string::npos) << result;
  EXPECT_EQ(result.find("binding = 2)"), std::string::npos) << result;
}

TEST(SamplerLayoutRewriteTest, LeavesIntegerSamplerTypesIntact) {
  const std::string source = "void f(isampler2D a, usampler2D b) {}";
  EXPECT_EQ(RewriteSamplerLayoutForWGSL(source), source);
}

TEST(SamplerLayoutRewriteTest, ExpandsSpacedCallsWithoutSplittingComparisons) {
  auto result = RewriteSamplerLayoutForWGSL(
      ImageDeclaration +
      "vec4 readColor(bool flip, sampler2D tex ) { return texture(tex, vec2(0)); }\n"
      "vec4 color(float x) { return readColor (x < 1.0, imageA); }");
  EXPECT_NE(result.find("readColor (x < 1.0, imageA, imageA_Sampler)"), std::string::npos)
      << result;
}

TEST(SamplerLayoutRewriteTest, RestoresGlobalNamesBetweenFunctionBodies) {
  auto result = RewriteSamplerLayoutForWGSL(ImageDeclaration +
                                            "void f(float imageA) {}\n"
                                            "vec4 initial = texture(imageA, vec2(0));\n"
                                            "void g() {}");
  EXPECT_NE(result.find("initial = texture(sampler2D(imageA, imageA_Sampler),"), std::string::npos)
      << result;
}

TEST(SamplerLayoutRewriteTest, ExpandsOverloadsUsingTheActualSamplerArguments) {
  auto result =
      RewriteSamplerLayoutForWGSL(ImageDeclaration +
                                  "void useTex(float x, sampler2D tex) {}\n"
                                  "void useTex(sampler2D tex, float x) {}\n"
                                  "void f() { useTex(1.0, imageA); useTex(imageA, 1.0); }");
  EXPECT_NE(result.find("useTex(1.0, imageA, imageA_Sampler)"), std::string::npos) << result;
  EXPECT_NE(result.find("useTex(imageA, imageA_Sampler,"), std::string::npos) << result;
}

TEST(SamplerLayoutRewriteTest, LeavesUnrelatedSourceUnchanged) {
  const std::string source =
      "vec4 color(texture2D tex, sampler s, vec2 uv) { "
      "return texture(sampler2D(tex, s), uv); }";
  EXPECT_EQ(RewriteSamplerLayoutForWGSL(source), source);
}

}  // namespace tgfx
#endif  // TGFX_SHADER_TOOL_HAS_TINT
