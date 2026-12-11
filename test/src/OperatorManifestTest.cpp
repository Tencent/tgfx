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
  EXPECT_STREQ(desc->glslSymbol, "tgfxApplyLuma");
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
  // The axis transform is one operator per ShaderMode: the four pass-through modes take the
  // coordinate alone, the five wrapping modes also take the subset bounds.
  for (const auto op : {OperatorID::TiledAxisCoordNone, OperatorID::TiledAxisCoordClamp,
                        OperatorID::TiledAxisCoordClampToBorderNearest,
                        OperatorID::TiledAxisCoordClampToBorderLinear}) {
    const auto* desc = FindOperator(op);
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->returnType, SLType::Float4);
    ASSERT_EQ(desc->params.size(), 1u);
    EXPECT_EQ(desc->params[0].type, SLType::Float);
  }
  for (const auto op :
       {OperatorID::TiledAxisCoordRepeatNearestNone, OperatorID::TiledAxisCoordRepeatLinearNone,
        OperatorID::TiledAxisCoordRepeatNearestMipmap, OperatorID::TiledAxisCoordRepeatLinearMipmap,
        OperatorID::TiledAxisCoordMirrorRepeat}) {
    const auto* desc = FindOperator(op);
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->returnType, SLType::Float4);
    ASSERT_EQ(desc->params.size(), 3u);
    EXPECT_EQ(desc->params[0].type, SLType::Float);
  }
  for (const auto op :
       {OperatorID::TiledAxisClamp, OperatorID::TiledRepeatCoord, OperatorID::TiledBorderLinearX,
        OperatorID::TiledBorderLinearY, OperatorID::TiledBorderLinearBoth,
        OperatorID::TiledBorderNearestX, OperatorID::TiledBorderNearestY,
        OperatorID::TiledBorderNearestBoth, OperatorID::TiledBlend2, OperatorID::TiledBlend4}) {
    const auto* desc = FindOperator(op);
    ASSERT_NE(desc, nullptr);
    for (const auto& param : desc->params) {
      EXPECT_NE(param.type, SLType::Texture2DSampler);
      EXPECT_NE(param.type, SLType::Texture2DRectSampler);
      EXPECT_NE(param.type, SLType::TextureExternalSampler);
    }
  }
  // The seam blend is one operator per axis combination: both axes take the two errors, a single
  // axis takes only its own.
  const auto* blendBoth = FindOperator(OperatorID::TiledRepeatBlendBoth);
  ASSERT_NE(blendBoth, nullptr);
  EXPECT_EQ(blendBoth->returnType, SLType::Float4);
  ASSERT_EQ(blendBoth->params.size(), 6u);
  EXPECT_EQ(blendBoth->params[0].type, SLType::Texture2DSampler);
  EXPECT_EQ(blendBoth->params[1].type, SLType::Float4);
  const auto* blendX = FindOperator(OperatorID::TiledRepeatBlendX);
  ASSERT_NE(blendX, nullptr);
  ASSERT_EQ(blendX->params.size(), 5u);
  EXPECT_EQ(blendX->params[0].type, SLType::Texture2DSampler);
  const auto* blendY = FindOperator(OperatorID::TiledRepeatBlendY);
  ASSERT_NE(blendY, nullptr);
  ASSERT_EQ(blendY->params.size(), 5u);
  EXPECT_EQ(blendY->params[0].type, SLType::Texture2DSampler);
  // The seam blend is the one tiled step with a body per sampler type: OpenGL ES reads an
  // external (camera or video) texture through its own variant.
  const auto* external = FindOperator(OperatorID::TiledRepeatBlendExternalBoth);
  ASSERT_NE(external, nullptr);
  ASSERT_EQ(external->params.size(), 6u);
  EXPECT_EQ(external->params[0].type, SLType::TextureExternalSampler);
  EXPECT_EQ(external->returnType, SLType::Float4);
  const auto* rect = FindOperator(OperatorID::TiledRepeatBlendRectBoth);
  ASSERT_NE(rect, nullptr);
  ASSERT_EQ(rect->params.size(), 6u);
  EXPECT_EQ(rect->params[0].type, SLType::Texture2DRectSampler);
  EXPECT_EQ(rect->returnType, SLType::Float4);
}

TEST(OperatorManifestTest, RejectsUnknownOperators) {
  EXPECT_EQ(FindOperator(static_cast<OperatorID>(999)), nullptr);
}

}  // namespace tgfx
