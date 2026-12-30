/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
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

#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gpu/spirv/OperatorBundle.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(OperatorBundleTest, ResolvesEmbeddedLumaByOperatorID) {
  const auto* module = ShaderLibraryBundle::Get().operatorModules().Find(OperatorID::Luma);
  ASSERT_NE(module, nullptr);
  ASSERT_GT(module->spirvCount, 5u);
  EXPECT_EQ(module->spirv[0], 0x07230203u);
}

TEST(OperatorBundleTest, FindsModuleArtifactsByOperator) {
  static const uint32_t moduleWords[] = {0x07230203u, 0x00010000u};
  OperatorArtifact luma = {};
  luma.spirv = moduleWords;
  luma.spirvCount = 2;

  OperatorBundle bundle;
  EXPECT_FALSE(bundle.Add(INVALID_OPERATOR_ID, luma));
  EXPECT_FALSE(bundle.Add(OperatorID::Luma, {}));
  ASSERT_TRUE(bundle.Add(OperatorID::Luma, luma));
  EXPECT_FALSE(bundle.Add(OperatorID::Luma, luma));
  EXPECT_EQ(bundle.Find(INVALID_OPERATOR_ID), nullptr);
  const auto* lumaArtifact = bundle.Find(OperatorID::Luma);
  ASSERT_NE(lumaArtifact, nullptr);
  EXPECT_EQ(lumaArtifact->spirv, moduleWords);
  EXPECT_EQ(lumaArtifact->spirvCount, 2u);

  EXPECT_EQ(bundle.Find(OperatorID::MulAlpha), nullptr);
}

}  // namespace tgfx
