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

#include "gpu/emit/ShaderCtx.h"
#include "gpu/emit/ShaderResources.h"
#include "gpu/processors/Processor.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {
class TestProcessor final : public Processor {
 public:
  TestProcessor() : Processor(0) {
  }
  std::string name() const override {
    return "TestProcessor";
  }
  void computeProcessorKey(Context*, BytesKey*) const override {
  }
};
}  // namespace

TEST(ShaderResourcesTest, HandlesFollowBindingOrderAcrossProcessors) {
  ProgramIRBuilder ir;
  ShaderResources resources;
  TestProcessor first, empty, last;
  const auto add = [&](const char* name) {
    return resources.addSampler(ir, {name, SLType::Texture2DSampler, 0}, Swizzle::RRRR());
  };
  ASSERT_TRUE(add("first").isValid());
  resources.registerProcessor(&first, 0);
  resources.registerProcessor(&empty, 1);
  ASSERT_TRUE(add("second").isValid());
  ASSERT_TRUE(add("third").isValid());
  resources.registerProcessor(&last, 1);
  const auto destination = add("dst");
  ASSERT_EQ(ir.Interface().samplers.size(), 4u);
  EXPECT_EQ(destination.toIndex(), 3u);
  EXPECT_EQ(resources.samplerAt(&last, 1).toIndex(), 2u);
  EXPECT_EQ(resources.samplerAt(&first, 0).toIndex(), 0u);
  EXPECT_EQ(resources.samplerAt(&last, 0).toIndex(), 1u);
  EXPECT_FALSE(resources.samplerAt(&empty, 0).isValid());
  EXPECT_FALSE(resources.samplerAt(&last, 2).isValid());
  EXPECT_EQ(resources.samplerValue(resources.samplerAt(&last, 1)),
            ir.Interface().samplers[2].value);
  EXPECT_EQ(resources.samplerSwizzle(destination), Swizzle::RRRR());
}

TEST(ShaderResourcesTest, RejectsDuplicateBindingsWithoutAppendingASlot) {
  for (auto type : {SLType::Texture2DSampler, SLType::TextureExternalSampler}) {
    ProgramIRBuilder ir;
    ShaderResources resources;
    ASSERT_TRUE(resources.addSampler(ir, {"s", SLType::Texture2DSampler, 0}, {}).isValid());
    EXPECT_FALSE(resources.addSampler(ir, {"s", type, 0}, {}).isValid());
    EXPECT_TRUE(ir.Failed());
    EXPECT_EQ(resources.samplerCount(), 1u);
    EXPECT_EQ(ir.Interface().samplers.size(), 1u);
    if (type == SLType::TextureExternalSampler) {
      EXPECT_NE(ir.Failure().find("different types"), std::string::npos);
    }
  }
}
TEST(ShaderResourcesTest, OnlyRequiredSamplerReadsReportMissingValues) {
  ShaderCtx empty;
  EXPECT_FALSE(empty.samplerOf({}).valid());
  EXPECT_FALSE(empty.sampler<Texture2D>(0).valid());
  EXPECT_FALSE(empty.sample({}, {}).valid());

  const auto check = [](auto read) {
    ProgramIRBuilder ir;
    ShaderCtx ctx(ir);
    EXPECT_FALSE(ctx.hasSampler({}));
    EXPECT_FALSE(ir.Failed());
    EXPECT_FALSE(read(ctx).valid());
    EXPECT_NE(ir.Failure().find("sampler value"), std::string::npos);
  };
  check([](const ShaderCtx& ctx) { return ctx.samplerOf({}); });
  check([](const ShaderCtx& ctx) { return ctx.sampler<Texture2D>(0); });
  check([](const ShaderCtx& ctx) { return ctx.sample({}, {}); });
}
}  // namespace tgfx
