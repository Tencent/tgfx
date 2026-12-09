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

#include <string_view>
#include <vector>
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

// The build knows which sections it asked the tool for, and CMakeLists passes the list down as a
// define: the closure below demands every requested section instead of blessing whatever happens
// to be embedded. The request and the bundle come from the same tool run, so "requested but not
// carried" is exactly the accident this file exists to catch -- a section dropped by a broken
// generation step would otherwise surface only as a driver-side undefined function.
#ifndef TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES
#define TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES "glsl"
#endif

ShaderLibraryLanguage LanguageOfName(std::string_view name) {
  if (name == "glsl") {
    return ShaderLibraryLanguage::GLSL;
  }
  if (name == "msl") {
    return ShaderLibraryLanguage::MSL;
  }
  if (name == "wgsl") {
    return ShaderLibraryLanguage::WGSL;
  }
  if (name == "hlsl") {
    return ShaderLibraryLanguage::HLSL;
  }
  return ShaderLibraryLanguage::SPIRV;
}

std::vector<ShaderLibraryLanguage> RequestedLanguages() {
  std::vector<ShaderLibraryLanguage> languages = {};
  const std::string_view requested = TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES;
  size_t begin = 0;
  while (begin <= requested.size()) {
    const auto end = requested.find(',', begin);
    const auto name = requested.substr(
        begin, end == std::string_view::npos ? requested.size() - begin : end - begin);
    EXPECT_TRUE(name == "glsl" || name == "msl" || name == "wgsl" || name == "hlsl" ||
                name == "spirv")
        << "TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES carries an unknown language: " << name;
    languages.push_back(LanguageOfName(name));
    if (end == std::string_view::npos) {
      break;
    }
    begin = end + 1;
  }
  return languages;
}

bool RequestsLanguage(const std::vector<ShaderLibraryLanguage>& requested,
                      ShaderLibraryLanguage language) {
  for (const auto entry : requested) {
    if (entry == language) {
      return true;
    }
  }
  return false;
}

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

// Every section this build asked the tool for must arrive, and must carry something: a section
// skipped by the tool or dropped by a broken generation step stops the draw pipeline with an
// undefined function, so its absence or emptiness is a failure this test reports rather than a
// gap it tolerates. Before the request list reached the tests, a section missing by accident was
// indistinguishable from one absent by configuration, and both passed silently.
TEST(ShaderLibraryClosureTest, CarriesEverySectionTheBuildRequests) {
  const auto& bundle = ShaderLibraryBundle::Get();
  ASSERT_TRUE(bundle.valid());
  for (const auto language : RequestedLanguages()) {
    EXPECT_TRUE(bundle.hasLanguage(language))
        << "the build requested a section the bundle does not carry (language "
        << static_cast<unsigned>(language) << ")";
    EXPECT_GT(bundle.functionCount(language), 0u)
        << "the requested section is present but empty (language "
        << static_cast<unsigned>(language) << ")";
  }
}

// The closure gate: every symbol the manifest declares must resolve in every language section
// this build embeds — the exact lookup ProgramAssembler performs when a draw pulls an operator.
// The bundle bytes and the generated manifest come from the same tool run, but a stale artifact,
// a skipped section, or a broken dependency chain would otherwise surface only as a driver-side
// undefined function. This test walks the real embedded bytes against the real manifest, so the
// two can never drift apart silently.
TEST(ShaderLibraryClosureTest, EveryOperatorSymbolResolvesInEveryRequestedSection) {
  const auto& bundle = ShaderLibraryBundle::Get();
  ASSERT_TRUE(bundle.valid());
  for (const auto language : RequestedLanguages()) {
    // A missing requested section already failed CarriesEverySectionTheBuildRequests; the
    // closure only has an opinion on sections that exist, and the SPIR-V section carries
    // linked modules rather than text, which EveryOperatorCarriesASpirvModule covers.
    if (language == ShaderLibraryLanguage::SPIRV) {
      continue;
    }
    ExpectSectionResolvesSymbols(language);
  }
}

// The precheck reports what the bundle carries and never terminates the process: a backend whose
// section is absent skips its draws, and the process keeps running so the failure can be observed.
// The backend names and the language each one assembles from are pinned here, and the expectation
// comes from the build's request list, so the answer is checked against what the build asked for
// rather than read back from the bundle's own bookkeeping.
TEST(ShaderLibraryClosureTest, BackendValidationAnswersForEveryBackendsLanguage) {
  const auto& bundle = ShaderLibraryBundle::Get();
  ASSERT_TRUE(bundle.valid());
  const auto requested = RequestedLanguages();
  struct BackendLanguage {
    const char* backend;
    ShaderLibraryLanguage language;
  };
  const BackendLanguage mappings[] = {
      {"opengl", ShaderLibraryLanguage::GLSL},  {"metal", ShaderLibraryLanguage::MSL},
      {"vulkan", ShaderLibraryLanguage::SPIRV}, {"d3d12", ShaderLibraryLanguage::HLSL},
      {"webgpu", ShaderLibraryLanguage::WGSL},
  };
  for (const auto& entry : mappings) {
    EXPECT_EQ(ShaderLibraryBundle::ValidateForBackend(entry.language, entry.backend),
              RequestsLanguage(requested, entry.language))
        << "backend " << entry.backend;
  }
}

// The SPIR-V section is the Vulkan route's lifeline: one linkable module per operator. A build
// that requested it must carry every module; a build that did not has no Vulkan stitching and
// nothing to check, which the skip spells out instead of a silent pass.
TEST(ShaderLibraryClosureTest, EveryOperatorCarriesASpirvModule) {
  const auto& bundle = ShaderLibraryBundle::Get();
  const auto requested = RequestedLanguages();
  if (!RequestsLanguage(requested, ShaderLibraryLanguage::SPIRV)) {
    GTEST_SKIP() << "this build did not request a SPIR-V section";
  }
  ASSERT_TRUE(bundle.hasLanguage(ShaderLibraryLanguage::SPIRV))
      << "the build requested a SPIR-V section the bundle does not carry";
  for (size_t index = 0; index < OperatorCount(); ++index) {
    const auto* desc = OperatorAt(index);
    ASSERT_NE(desc, nullptr);
    if (desc->glslSymbol == nullptr || desc->includes.empty()) {
      // The assembling path skips exactly this shape: an operator with no includes calls a
      // language builtin directly (Clamp over clamp()) and never pulls a bundle module.
      continue;
    }
    if (TakesOpenGLOnlySampler(*desc)) {
      // The SPIR-V section skips exactly these too: an OpenGL-only sampler has no SPIR-V type
      // Vulkan accepts, so the bundle carries no module for them.
      continue;
    }
    const auto module = bundle.findOperatorModule(desc->id);
    EXPECT_NE(module.data, nullptr)
        << "operator '" << (desc->debugName != nullptr ? desc->debugName : "?")
        << "' has no SPIR-V module in the bundle";
  }
}

}  // namespace tgfx
