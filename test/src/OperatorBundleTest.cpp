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

#include "gpu/operators/OperatorBundle.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(OperatorBundleTest, FindsBackendArtifactsByOperatorAndBackend) {
  OperatorArtifact glsl = {};
  glsl.id = OperatorID::Luma;
  glsl.backend = OperatorBackend::GLSL;
  glsl.symbol = "pmApplyLuma";

  static const uint32_t kModuleWords[] = {0x07230203u, 0x00010000u};
  OperatorArtifact spirv = {};
  spirv.id = OperatorID::Luma;
  spirv.backend = OperatorBackend::SPIRV;
  spirv.symbol = "pmApplyLuma";
  spirv.spirv = kModuleWords;
  spirv.spirvCount = 2;

  OperatorBundle bundle({glsl, spirv});
  const auto* glslArtifact = bundle.Find(OperatorID::Luma, OperatorBackend::GLSL);
  ASSERT_NE(glslArtifact, nullptr);
  EXPECT_EQ(glslArtifact->symbol, "pmApplyLuma");
  EXPECT_EQ(glslArtifact->spirvCount, 0u);

  const auto* spirvArtifact = bundle.Find(OperatorID::Luma, OperatorBackend::SPIRV);
  ASSERT_NE(spirvArtifact, nullptr);
  EXPECT_EQ(spirvArtifact->symbol, "pmApplyLuma");
  EXPECT_EQ(spirvArtifact->spirvCount, 2u);

  EXPECT_EQ(bundle.Find(OperatorID::Luma, OperatorBackend::MSL), nullptr);
  EXPECT_EQ(bundle.Find(OperatorID::ConstColor, OperatorBackend::GLSL), nullptr);
}

TEST(OperatorBundleTest, KeepsLogicalArrayParameterInManifest) {
  const auto* desc = FindOperator(OperatorID::KernelWeight);
  ASSERT_NE(desc, nullptr);
  // The kernel slots arrive as 17 named vec4 parameters plus the offset: the manifest must match
  // the module's compiled signature, or the linked call's argument list no longer type-checks.
  ASSERT_EQ(desc->params.size(), 18u);
  EXPECT_FALSE(desc->params[0].isArray);
  EXPECT_EQ(desc->params[0].type, SLType::Float4);
  EXPECT_EQ(desc->params[16].type, SLType::Float4);
  EXPECT_EQ(desc->params[17].type, SLType::Float);
}

}  // namespace tgfx
