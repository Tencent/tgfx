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
#include "gpu/ir/ProgramIR.h"
#include "gpu/ir/ProgramIRBuilder.h"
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
StageShellInputs MakeInputs(InterfaceIR* interface, ShaderCaps* facts, std::string_view body) {
  interface->varyings.push_back({"uvCoord", SLType::Float2, Precision::High, 0, false, 1});
  interface->uniforms.push_back(
      {"Color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  interface->samplers.push_back({"TextureSampler", SLType::Texture2DSampler, 0, 0});
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = interface;
  inputs.body = body;
  inputs.caps = facts;
  return inputs;
}

}  // namespace

TEST(GLSLShellTest, DerivesExtensionsFromResourcesAndDestinationReads) {
  InterfaceIR interface;
  ShaderCaps caps;
  caps.frameBufferFetchSupport = true;
  caps.frameBufferFetchExtensionString = "GL_EXT_shader_framebuffer_fetch";
  auto inputs = MakeInputs(&interface, &caps, "");
  interface.samplers.push_back({"imageA", SLType::TextureExternalSampler, 1, 0});
  interface.samplers.push_back({"imageB", SLType::TextureExternalSampler, 2, 0});
  interface.samplers.push_back({"rect", SLType::Texture2DRectSampler, 3, 0});
  inputs.readsDestinationColor = true;
  const auto& dialect = GLSLPrinter::Dialect(caps);
  auto text = GLSLPrinter::PrintStage(dialect, inputs);
  const auto oes = text.find("GL_OES_EGL_image_external_essl3");
  ASSERT_NE(oes, std::string::npos);
  EXPECT_EQ(text.find("GL_OES_EGL_image_external_essl3", oes + 1), std::string::npos);
  EXPECT_NE(text.find("sampler2DRect rect"), std::string::npos);
  EXPECT_NE(text.find("inout vec4 tgfx_FragColor"), std::string::npos);
  EXPECT_NE(text.find(caps.frameBufferFetchExtensionString), std::string::npos);
  caps.frameBufferFetchUsesSubpassInput = true;
  text = GLSLPrinter::PrintStage(dialect, inputs);
  EXPECT_EQ(text.find("inout"), std::string::npos);
  EXPECT_EQ(text.find(caps.frameBufferFetchExtensionString), std::string::npos);
  inputs.stage = ShaderStage::Vertex;
  EXPECT_EQ(GLSLPrinter::PrintStage(dialect, inputs).find("#extension"), std::string::npos);
}

TEST(GLSLShellTest, PrintsTheDesktopShellWithoutPrecisionQualifiers) {
  InterfaceIR interface = {};
  ShaderCaps facts = {};
  facts.versionDeclString = "#version 150";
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
  ShaderCaps facts = {};
  facts.versionDeclString = "#version 300 es";
  facts.usesPrecisionModifiers = true;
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

// The uniform block prints its members in the order the IR laid them out, so a GLSL compiler's own
// std140 placement (the language has no per-member offset to pin) matches the offsets the CPU
// uploads.
TEST(GLSLShellTest, PrintsUniformMembersInLayoutOrder) {
  ProgramIRBuilder builder = {};
  ASSERT_NE(
      builder.AddUniform({"alpha", SLType::Float4, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(builder.AddUniform({"beta", SLType::Float3, Precision::High, ShaderStage::Fragment, 1}),
            INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"gamma", SLType::Float4, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"delta", SLType::Float4, Precision::High, ShaderStage::Fragment, 2}),
      INVALID_VALUE_ID);
  const auto& uniforms = builder.IR().interface.uniforms;
  ASSERT_EQ(uniforms.size(), 4u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[1].offset, 16u);
  EXPECT_EQ(uniforms[2].offset, 32u);
  EXPECT_EQ(uniforms[3].offset, 48u);
  EXPECT_EQ(uniforms[3].arrayStride, 16u);

  ShaderCaps facts = {};
  facts.versionDeclString = "#version 150";
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.Interface();
  inputs.body = "  tgfx_FragColor = vec4(1.0);\n";
  inputs.caps = &facts;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  const auto alphaPos = text.find("alpha");
  const auto betaPos = text.find("beta");
  const auto gammaPos = text.find("gamma");
  const auto deltaPos = text.find("delta");
  ASSERT_NE(alphaPos, std::string::npos);
  ASSERT_NE(betaPos, std::string::npos);
  ASSERT_NE(gammaPos, std::string::npos);
  ASSERT_NE(deltaPos, std::string::npos);
  EXPECT_LT(alphaPos, betaPos);
  EXPECT_LT(betaPos, gammaPos);
  EXPECT_LT(gammaPos, deltaPos);
}

// The hand-written test shaders take their prologue from ShaderCaps the way the generated stages
// do, so a desktop device prints no precision line and an ES device prints the same default the
// stages carry.
TEST(GLSLShellTest, TheTestPrologueFollowsTheDevicePrecisionAuthority) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  if (context->backend() != Backend::OpenGL) {
    GTEST_SKIP() << "the prologue is GLSL only; another backend builds no hand-written GLSL body";
  }
  const auto* caps = context->shaderCaps();
  ASSERT_NE(caps, nullptr);
  const auto prologue = GLSLPrologue(context->gpu());
  EXPECT_NE(prologue.find(caps->versionDeclString), std::string::npos);
  if (caps->usesPrecisionModifiers) {
    EXPECT_NE(prologue.find("precision mediump float;"), std::string::npos);
  } else {
    EXPECT_EQ(prologue.find("precision "), std::string::npos);
  }
}

// The NV and ARM extensions read a built-in input, which cannot be declared inout: the shell writes
// a plain output and seeds the color name the body reads from that input.
TEST(GLSLShellTest, SeedsTheColorNameFromTheNVFetchInput) {
  InterfaceIR interface;
  ShaderCaps caps;
  caps.frameBufferFetchSupport = true;
  caps.frameBufferFetchExtensionString = "GL_NV_shader_framebuffer_fetch";
  caps.frameBufferFetchInputName = "gl_LastFragData[0]";
  auto inputs = MakeInputs(&interface, &caps, "  tgfx_FragColor = tgfx_FragColor * 0.5;\n");
  inputs.readsDestinationColor = true;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(caps), inputs);
  EXPECT_NE(text.find("#extension GL_NV_shader_framebuffer_fetch: require"), std::string::npos);
  EXPECT_NE(text.find("out vec4 tgfx_FetchColorOutput;"), std::string::npos);
  EXPECT_EQ(text.find("inout"), std::string::npos);
  EXPECT_NE(text.find("vec4 tgfx_FragColor = gl_LastFragData[0];"), std::string::npos);
  EXPECT_NE(text.find("tgfx_FetchColorOutput = tgfx_FragColor;"), std::string::npos);
  const auto seed = text.find("vec4 tgfx_FragColor = gl_LastFragData[0];");
  const auto body = text.find("tgfx_FragColor = tgfx_FragColor * 0.5;");
  const auto write = text.find("tgfx_FetchColorOutput = tgfx_FragColor;");
  ASSERT_NE(seed, std::string::npos);
  ASSERT_NE(body, std::string::npos);
  ASSERT_NE(write, std::string::npos);
  EXPECT_LT(seed, body);
  EXPECT_LT(body, write);
}

TEST(GLSLShellTest, SeedsTheColorNameFromTheARMFetchInput) {
  InterfaceIR interface;
  ShaderCaps caps;
  caps.frameBufferFetchSupport = true;
  caps.frameBufferFetchExtensionString = "GL_ARM_shader_framebuffer_fetch";
  caps.frameBufferFetchInputName = "gl_LastFragColorARM";
  auto inputs = MakeInputs(&interface, &caps, "  tgfx_FragColor = tgfx_FragColor * 0.5;\n");
  inputs.readsDestinationColor = true;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(caps), inputs);
  EXPECT_NE(text.find("#extension GL_ARM_shader_framebuffer_fetch: require"), std::string::npos);
  EXPECT_NE(text.find("out vec4 tgfx_FetchColorOutput;"), std::string::npos);
  EXPECT_EQ(text.find("inout"), std::string::npos);
  EXPECT_NE(text.find("vec4 tgfx_FragColor = gl_LastFragColorARM;"), std::string::npos);
  EXPECT_NE(text.find("tgfx_FetchColorOutput = tgfx_FragColor;"), std::string::npos);
}

// A stage that never reads the destination keeps the plain output and no seed, whatever the
// extension spells.
TEST(GLSLShellTest, KeepsThePlainOutputWhenTheDestinationIsNeverRead) {
  InterfaceIR interface;
  ShaderCaps caps;
  caps.frameBufferFetchSupport = true;
  caps.frameBufferFetchExtensionString = "GL_NV_shader_framebuffer_fetch";
  caps.frameBufferFetchInputName = "gl_LastFragData[0]";
  auto inputs = MakeInputs(&interface, &caps, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(caps), inputs);
  EXPECT_NE(text.find("out vec4 tgfx_FragColor;"), std::string::npos);
  EXPECT_EQ(text.find("tgfx_FetchColorOutput"), std::string::npos);
  EXPECT_EQ(text.find("gl_LastFragData"), std::string::npos);
  EXPECT_EQ(text.find("#extension"), std::string::npos);
}

}  // namespace tgfx
