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

#include "gpu/ir/OperatorManifest.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(OperatorManifestTest, ExposesLumaSignature) {
  const auto* desc = FindOperator(OperatorID::Luma);
  ASSERT_NE(desc, nullptr);
  EXPECT_STREQ(desc->debugName, "Luma");
  EXPECT_STREQ(desc->glslSymbol, "pmApplyLuma");
  EXPECT_EQ(desc->returnType, SLType::Float4);
  ASSERT_EQ(desc->params.size(), 4u);
  EXPECT_EQ(desc->params[0].type, SLType::Float4);
  EXPECT_EQ(desc->params[1].type, SLType::Float);
  EXPECT_EQ(desc->params[2].type, SLType::Float);
  EXPECT_EQ(desc->params[3].type, SLType::Float);
}

TEST(OperatorManifestTest, ExposesDeviceCoordSignature) {
  const auto* desc = FindOperator(OperatorID::DeviceCoord);
  ASSERT_NE(desc, nullptr);
  EXPECT_EQ(desc->returnType, SLType::Float2);
  ASSERT_EQ(desc->params.size(), 2u);
  EXPECT_EQ(desc->params[0].type, SLType::Float3x3);
  EXPECT_EQ(desc->params[1].type, SLType::Float2);
}

TEST(OperatorManifestTest, ExposesKernelWeightSignature) {
  const auto* desc = FindOperator(OperatorID::KernelWeight);
  ASSERT_NE(desc, nullptr);
  EXPECT_EQ(desc->returnType, SLType::Float);
  // The manifest spells the weight function's exact signature: the 17 named kernel slots
  // followed by the offset (no array crosses the module boundary).
  ASSERT_EQ(desc->params.size(), 18u);
  EXPECT_EQ(desc->params[0].type, SLType::Float4);
  EXPECT_FALSE(desc->params[0].isArray);
  EXPECT_EQ(desc->params[16].type, SLType::Float4);
  EXPECT_EQ(desc->params[17].type, SLType::Float);
}

TEST(OperatorManifestTest, ExposesTiledStepSignatures) {
  // The tiled read is a chain of small operators: the coordinate steps carry no sampler, so one
  // body serves every sampler type, and the seam blend is the only step that takes one.
  const auto* coord = FindOperator(OperatorID::TiledAxisCoord);
  ASSERT_NE(coord, nullptr);
  EXPECT_EQ(coord->returnType, SLType::Float4);
  ASSERT_EQ(coord->params.size(), 4u);
  EXPECT_EQ(coord->params[0].type, SLType::Float);
  EXPECT_EQ(coord->params[3].type, SLType::Int);
  for (const auto op :
       {OperatorID::TiledAxisClamp, OperatorID::TiledRepeatCoord, OperatorID::TiledBorderLinear,
        OperatorID::TiledBorderNearest, OperatorID::TiledBlend2, OperatorID::TiledBlend4}) {
    const auto* desc = FindOperator(op);
    ASSERT_NE(desc, nullptr);
    for (const auto& param : desc->params) {
      EXPECT_NE(param.type, SLType::Texture2DSampler);
      EXPECT_NE(param.type, SLType::Texture2DRectSampler);
      EXPECT_NE(param.type, SLType::TextureExternalSampler);
    }
  }
  const auto* blend = FindOperator(OperatorID::TiledRepeatBlend);
  ASSERT_NE(blend, nullptr);
  EXPECT_EQ(blend->returnType, SLType::Float4);
  ASSERT_EQ(blend->params.size(), 8u);
  EXPECT_EQ(blend->params[0].type, SLType::Texture2DSampler);
  EXPECT_EQ(blend->params[1].type, SLType::Float4);
  EXPECT_EQ(blend->params[7].type, SLType::Int);
  // The seam blend is the one tiled step with a body per sampler type: OpenGL ES reads an
  // external (camera or video) texture through its own variant.
  const auto* external = FindOperator(OperatorID::TiledRepeatBlendExternal);
  ASSERT_NE(external, nullptr);
  ASSERT_EQ(external->params.size(), 8u);
  EXPECT_EQ(external->params[0].type, SLType::TextureExternalSampler);
  EXPECT_EQ(external->returnType, SLType::Float4);

  // The uniform-control-flow variants carry the same signature as the branch-local forms; only the
  // body moves a single-axis read ahead of its per-pixel branch.
  for (const auto op :
       {OperatorID::TiledRepeatBlendUniform, OperatorID::TiledRepeatBlendRectUniform,
        OperatorID::TiledRepeatBlendExternalUniform}) {
    const auto* desc = FindOperator(op);
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->returnType, SLType::Float4);
    ASSERT_EQ(desc->params.size(), 8u);
  }
  EXPECT_EQ(FindOperator(OperatorID::TiledRepeatBlendUniform)->params[0].type,
            SLType::Texture2DSampler);
  EXPECT_EQ(FindOperator(OperatorID::TiledRepeatBlendRectUniform)->params[0].type,
            SLType::Texture2DRectSampler);
  EXPECT_EQ(FindOperator(OperatorID::TiledRepeatBlendExternalUniform)->params[0].type,
            SLType::TextureExternalSampler);

  const auto* uniformTent = FindOperator(OperatorID::GlassUDFTentBlurUniform);
  ASSERT_NE(uniformTent, nullptr);
  EXPECT_EQ(uniformTent->returnType, SLType::Float4);
  ASSERT_EQ(uniformTent->params.size(), 16u);
  EXPECT_EQ(uniformTent->params[0].type, SLType::Texture2DSampler);
  EXPECT_EQ(uniformTent->params[4].type, SLType::Int);
}

TEST(OperatorManifestTest, RejectsUnknownOperators) {
  EXPECT_EQ(FindOperator(static_cast<OperatorID>(999)), nullptr);
}

}  // namespace tgfx
