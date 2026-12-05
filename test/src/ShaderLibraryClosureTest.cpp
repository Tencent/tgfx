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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

// Whether an operator's signature names a sampler type only OpenGL provides. The sections of the
// other languages cannot carry such a function, so they leave it out instead of storing an empty
// entry, and no program of those backends can reach the symbol.
bool TakesOpenGLOnlySampler(const OperatorDesc& desc) {
  for (const auto& param : desc.params) {
    if (param.type == SLType::Texture2DRectSampler ||
        param.type == SLType::TextureExternalSampler) {
      return true;
    }
  }
  return false;
}

void ExpectSectionResolvesSymbols(ShaderLibraryLanguage language) {
  const auto& bundle = ShaderLibraryBundle::Get();
  if (!bundle.hasLanguage(language)) {
    return;
  }
  for (size_t index = 0; index < OperatorCount(); ++index) {
    const auto* desc = OperatorAt(index);
    ASSERT_NE(desc, nullptr);
    if (desc->glslSymbol == nullptr || desc->includes.empty()) {
      // The assembling path skips exactly this shape: an operator with no includes calls a
      // language builtin directly and never pulls from the bundle.
      continue;
    }
    if (language != ShaderLibraryLanguage::GLSL && TakesOpenGLOnlySampler(*desc)) {
      continue;
    }
    // The assembling path pulls every operator by its symbol: the section must resolve it, or
    // the draw fails at the driver with an undefined function.
    EXPECT_TRUE(bundle.containsFunction(language, desc->glslSymbol))
        << "operator '" << (desc->debugName != nullptr ? desc->debugName : "?") << "' symbol '"
        << desc->glslSymbol << "' is not carried by the section for language "
        << static_cast<unsigned>(language);
  }
}

}  // namespace

// The closure gate: every symbol the manifest declares must resolve in every language section
// this build embeds — the exact lookup ProgramAssembler performs when a draw pulls an operator.
// The bundle bytes and the generated manifest come from the same tool run, but a stale artifact,
// a skipped section, or a broken dependency chain would otherwise surface only as a driver-side
// undefined function. This test walks the real embedded bytes against the real manifest, so the
// two can never drift apart silently.
TEST(ShaderLibraryClosureTest, EveryOperatorSymbolResolvesInEveryPresentSection) {
  const auto& bundle = ShaderLibraryBundle::Get();
  ASSERT_TRUE(bundle.valid());
  EXPECT_TRUE(bundle.hasLanguage(ShaderLibraryLanguage::GLSL));
  ExpectSectionResolvesSymbols(ShaderLibraryLanguage::GLSL);
  ExpectSectionResolvesSymbols(ShaderLibraryLanguage::MSL);
  ExpectSectionResolvesSymbols(ShaderLibraryLanguage::WGSL);
}

// The precheck reports what the bundle carries and never terminates the process: a backend whose
// section is absent skips its draws, and the process keeps running so the failure can be observed.
TEST(ShaderLibraryClosureTest, BackendValidationReportsWhatTheBundleCarries) {
  const auto& bundle = ShaderLibraryBundle::Get();
  ASSERT_TRUE(bundle.valid());
  EXPECT_TRUE(ShaderLibraryBundle::ValidateForBackend(ShaderLibraryLanguage::GLSL, "OpenGL"));
  const ShaderLibraryLanguage languages[] = {
      ShaderLibraryLanguage::MSL, ShaderLibraryLanguage::WGSL, ShaderLibraryLanguage::HLSL,
      ShaderLibraryLanguage::SPIRV};
  for (const auto language : languages) {
    EXPECT_EQ(ShaderLibraryBundle::ValidateForBackend(language, "test"),
              bundle.hasLanguage(language));
  }
}

TEST(ShaderLibraryClosureTest, EveryOperatorCarriesASpirvModule) {
  const auto& bundle = ShaderLibraryBundle::Get();
  if (!bundle.hasLanguage(ShaderLibraryLanguage::SPIRV)) {
    return;
  }
  for (size_t index = 0; index < OperatorCount(); ++index) {
    const auto* desc = OperatorAt(index);
    ASSERT_NE(desc, nullptr);
    if (desc->glslSymbol == nullptr || desc->includes.empty()) {
      // The assembling path skips exactly this shape: an operator with no includes calls a
      // language builtin directly (Clamp over clamp()) and never pulls a bundle module.
      continue;
    }
    const auto module = bundle.findOperatorModule(desc->id);
    EXPECT_NE(module.data, nullptr)
        << "operator '" << (desc->debugName != nullptr ? desc->debugName : "?")
        << "' has no SPIR-V module in the bundle";
  }
}

}  // namespace tgfx
