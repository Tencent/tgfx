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
TEST(OperatorManifestTest, DenseTableHasValidSourcesAndSlices) {
  for (size_t i = 0; i < OperatorCount(); ++i) {
    const auto* op = OperatorAt(i);
    ASSERT_NE(op, nullptr);
    EXPECT_EQ(FindOperator(op->id), op);
    ASSERT_NE(op->sourcePath, nullptr);
    EXPECT_NE(*op->sourcePath, '\0');
    EXPECT_GT(op->sourceLine, 0u);
    ASSERT_GT(op->params.size(), 0u);
    if (i) EXPECT_EQ(OperatorAt(i - 1)->params.end(), op->params.begin());
  }
  EXPECT_EQ(OperatorAt(OperatorCount()), nullptr);
  EXPECT_EQ(FindOperator(INVALID_OPERATOR_ID), nullptr);
}

TEST(OperatorManifestTest, ExposesLumaSignature) {
  const auto* desc = FindOperator(OperatorID::Luma);
  ASSERT_NE(desc, nullptr);
  EXPECT_STREQ(desc->debugName, "Luma");
  EXPECT_STREQ(desc->linkSymbol, "tgfxApplyLuma");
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
  // followed by the offset and the slot count (no array crosses the module boundary).
  ASSERT_EQ(desc->params.size(), 19u);
  EXPECT_EQ(desc->params[0].type, SLType::Float4);
  EXPECT_EQ(desc->params[16].type, SLType::Float4);
  EXPECT_EQ(desc->params[17].type, SLType::Float);
  EXPECT_EQ(desc->params[18].type, SLType::Int);
}

TEST(OperatorManifestTest, ExposesSixSlotKernelWeightSignature) {
  const auto* desc = FindOperator(OperatorID::KernelWeight6);
  ASSERT_NE(desc, nullptr);
  EXPECT_EQ(desc->returnType, SLType::Float);
  // Six named slots and the offset, with no slot-count parameter: the six-slot form is the whole
  // table for maxSigma 10, so the generic operator's guard has nothing left to fold.
  ASSERT_EQ(desc->params.size(), 7u);
  for (size_t index = 0; index < 6; ++index) {
    EXPECT_EQ(desc->params[index].type, SLType::Float4);
  }
  EXPECT_EQ(desc->params[6].type, SLType::Float);
}

TEST(OperatorManifestTest, ExposesTiledStepSignatures) {
  // The tiled read is a chain of small operators: the coordinate steps carry no sampler, so one
  // body serves every sampler type, and the seam blend is the only step that takes one.
  // The axis transform is one operator per coordinate step: the pass-through step (the modes whose
  // clamp or border pass owns the arithmetic) takes the coordinate alone, the three wrapping steps
  // also take the subset bounds.
  for (const auto op : {OperatorID::TiledAxisCoordPassThrough}) {
    const auto* desc = FindOperator(op);
    ASSERT_NE(desc, nullptr);
    EXPECT_EQ(desc->returnType, SLType::Float4);
    ASSERT_EQ(desc->params.size(), 1u);
    EXPECT_EQ(desc->params[0].type, SLType::Float);
  }
  for (const auto op :
       {OperatorID::TiledAxisCoordRepeatNone, OperatorID::TiledAxisCoordRepeatMipmap,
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
  // The seam blend with both axes wrapping takes the color, the three taps its caller read and
  // the two errors. It carries no sampler, so one body serves a 2D, a rectangle and an external
  // texture; a single wrapping axis needs only the two-tap blend.
  const auto* blendBoth = FindOperator(OperatorID::TiledRepeatBlendBoth);
  ASSERT_NE(blendBoth, nullptr);
  EXPECT_EQ(blendBoth->returnType, SLType::Float4);
  ASSERT_EQ(blendBoth->params.size(), 6u);
  for (const auto& param : blendBoth->params) {
    EXPECT_NE(param.type, SLType::Texture2DSampler);
    EXPECT_NE(param.type, SLType::Texture2DRectSampler);
    EXPECT_NE(param.type, SLType::TextureExternalSampler);
  }
  EXPECT_EQ(blendBoth->params[0].type, SLType::Float4);
  EXPECT_EQ(blendBoth->params[4].type, SLType::Float);
}

TEST(OperatorManifestTest, RejectsUnknownOperators) {
  EXPECT_EQ(FindOperator(static_cast<OperatorID>(999)), nullptr);
}

}  // namespace tgfx
