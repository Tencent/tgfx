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

#include <set>
#include <string>
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(ShaderLibraryBundleTest, EmbeddedBundleCarriesGLSLFunctions) {
  const auto& bundle = ShaderLibraryBundle::Get();
  ASSERT_TRUE(bundle.valid());
  EXPECT_TRUE(bundle.hasLanguage(ShaderLibraryLanguage::GLSL));
  EXPECT_GT(bundle.functionCount(ShaderLibraryLanguage::GLSL), 0u);
  // A Metal build carries the translated section beside the GLSL one; a GL-only build does not.
  if (bundle.hasLanguage(ShaderLibraryLanguage::MSL)) {
    EXPECT_GT(bundle.functionCount(ShaderLibraryLanguage::MSL), 0u);
  }
}

TEST(ShaderLibraryBundleTest, AppendFunctionExpandsDependencies) {
  std::set<std::string> emitted = {};
  std::string text = {};
  ASSERT_TRUE(ShaderLibraryBundle::Get().appendFunction(ShaderLibraryLanguage::GLSL, "pmApplyLuma",
                                                        &emitted, &text));
  EXPECT_FALSE(text.empty());
  EXPECT_NE(text.find("pmApplyLuma"), std::string::npos);
}

// The bundle stores every function body with a trailing newline, and the sampler-name list is one
// such body. A name that keeps the newline never matches the call site it has to rename, so the
// lookup would silently miss the last entry.
TEST(ShaderLibraryBundleTest, MSLSamplerNamesCarryNoWhitespace) {
  const auto& names = MSLImplCallNames();
  if (!ShaderLibraryBundle::Get().hasLanguage(ShaderLibraryLanguage::MSL)) {
    EXPECT_TRUE(names.empty());
    return;
  }
  ASSERT_FALSE(names.empty());
  for (const auto& [name, impl] : names) {
    EXPECT_EQ(name.find_first_of(" \t\r\n"), std::string::npos) << "name: '" << name << "'";
    EXPECT_EQ(name.find_last_not_of(" \t\r\n"), name.size() - 1) << "name: '" << name << "'";
    EXPECT_EQ(impl, name + "Impl");
  }
}

TEST(ShaderLibraryBundleTest, UnknownFunctionIsReported) {
  std::set<std::string> emitted = {};
  std::string text = {};
  EXPECT_FALSE(ShaderLibraryBundle::Get().appendFunction(
      ShaderLibraryLanguage::GLSL, "thisFunctionDoesNotExist", &emitted, &text));
}

}  // namespace tgfx
