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

TEST(OperatorBundleTest, FindsModuleArtifactsByOperator) {
  static const uint32_t moduleWords[] = {0x07230203u, 0x00010000u};
  OperatorArtifact luma = {};
  luma.id = OperatorID::Luma;
  luma.spirv = moduleWords;
  luma.spirvCount = 2;

  OperatorBundle bundle({luma});
  const auto* lumaArtifact = bundle.Find(OperatorID::Luma);
  ASSERT_NE(lumaArtifact, nullptr);
  EXPECT_EQ(lumaArtifact->spirv, moduleWords);
  EXPECT_EQ(lumaArtifact->spirvCount, 2u);

  EXPECT_EQ(bundle.Find(OperatorID::MulAlpha), nullptr);
}

}  // namespace tgfx
