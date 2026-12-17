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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ShaderCaps.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/glsl/GLSLShellFacts.h"
#include "gpu/ir/ProgramIR.h"
#include "gtest/gtest.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/GPU.h"
#include "utils/ContextScope.h"
#include "utils/NativeShader.h"

namespace tgfx {
namespace {

// One stage's interface: a varying, a uniform, a sampler and the color output, enough to exercise
// every shared piece the GLSL shell spells. The interface and the facts the caller owns outlive
// the inputs that point into them.
StageShellInputs MakeInputs(InterfaceIR* interface, GLSLShellFacts* facts, std::string_view body) {
  interface->varyings.push_back({"uvCoord", SLType::Float2, Precision::High, 0, false, 1});
  interface->uniforms.push_back(
      {"Color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  interface->samplers.push_back({"TextureSampler", SLType::Texture2DSampler, 0, 0});
  facts->declareColorOutput(false);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = interface;
  inputs.body = body;
  inputs.glslFacts = facts;
  return inputs;
}

}  // namespace

TEST(GLSLShellTest, PrintsTheDesktopShellWithoutPrecisionQualifiers) {
  InterfaceIR interface = {};
  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 150";
  const auto inputs = MakeInputs(&interface, &facts, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("#version 150"), std::string::npos);
  EXPECT_EQ(text.find("precision "), std::string::npos)
      << "a desktop device carries no precision qualifier";
  EXPECT_EQ(text.find("highp"), std::string::npos);
  EXPECT_NE(text.find("layout(std140) uniform FragmentUniformBlock {"), std::string::npos);
  EXPECT_NE(text.find("    vec4 Color;"), std::string::npos);
  EXPECT_NE(text.find("uniform sampler2D TextureSampler;"), std::string::npos);
  EXPECT_NE(text.find("in vec2 uvCoord;"), std::string::npos);
  EXPECT_NE(text.find("out vec4 tgfx_FragColor;"), std::string::npos);
  EXPECT_NE(text.find("void main() {"), std::string::npos);
}

TEST(GLSLShellTest, PrintsThePrecisionPrologueOnAnESDevice) {
  InterfaceIR interface = {};
  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 300 es";
  facts.precisionQualifier = "precision mediump float;";
  const auto inputs = MakeInputs(&interface, &facts, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(true), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("#version 300 es"), std::string::npos);
  EXPECT_NE(text.find("precision mediump float;"), std::string::npos);
  EXPECT_NE(text.find("layout(std140) uniform FragmentUniformBlock {"), std::string::npos);
  EXPECT_NE(text.find("    highp vec4 Color;"), std::string::npos);
  EXPECT_NE(text.find("uniform sampler2D TextureSampler;"), std::string::npos);
  EXPECT_NE(text.find("in highp vec2 uvCoord;"), std::string::npos);
  EXPECT_NE(text.find("out highp vec4 tgfx_FragColor;"), std::string::npos);
}

// Both device classes, on any machine: the desktop form carries no precision line and the ES form
// carries the shared default, and an ES device ignores the desktop override.
TEST(GLSLShellTest, BuildsBothPrologueFormsWithoutADevice) {
  EXPECT_EQ(GLSLPrologueText("#version 300 es", true, "precision mediump float;", nullptr),
            "#version 300 es\nprecision mediump float;\n\n");
  EXPECT_EQ(GLSLPrologueText("#version 300 es", true, "precision mediump float;", "#version 330"),
            "#version 300 es\nprecision mediump float;\n\n");
  EXPECT_EQ(GLSLPrologueText("#version 150", false, "", nullptr), "#version 150\n\n");
  EXPECT_EQ(GLSLPrologueText("#version 150", false, "", "#version 330"), "#version 330\n\n");
}

// The hand-written test shaders take their prologue from ShaderCaps the way the generated stages
// do, so a desktop device prints no precision line and an ES device prints the same default the
// stages carry.
TEST(GLSLShellTest, TheTestPrologueFollowsTheDevicePrecisionAuthority) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto* caps = context->shaderCaps();
  ASSERT_NE(caps, nullptr);
  const auto prologue = GLSLPrologue(context->gpu());
  if (context->backend() != Backend::OpenGL) {
    EXPECT_TRUE(prologue.empty());
    return;
  }
  EXPECT_NE(prologue.find(caps->versionDeclString), std::string::npos);
  if (caps->usesPrecisionModifiers) {
    EXPECT_NE(prologue.find("precision mediump float;"), std::string::npos);
  } else {
    EXPECT_EQ(prologue.find("precision "), std::string::npos);
  }
}

}  // namespace tgfx
