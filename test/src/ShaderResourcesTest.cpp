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
#include "gpu/processors/FragmentProcessor.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {
class TestProcessor final : public FragmentProcessor {
 public:
  explicit TestProcessor(PlacementPtr<FragmentProcessor> child = nullptr) : FragmentProcessor(0) {
    if (child) {
      registerChildProcessor(std::move(child));
    }
  }
  std::string name() const override {
    return "TestProcessor";
  }
  Value<Float4> emitCode(ShaderCtx& ctx) const override {
    return ctx.input();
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
  resources.registerProcessor(&first, 0, 0);
  resources.registerProcessor(&empty, 1, 1);
  ASSERT_TRUE(add("second").isValid());
  ASSERT_TRUE(add("third").isValid());
  resources.registerProcessor(&last, 1, 2);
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
TEST(ShaderResourcesTest, ReadsNormalizedAttributesAndNarrowsCoordinates) {
  ProgramIRBuilder ir;
  ir.SetStage(ShaderStage::Vertex);
  ShaderCtx ctx(ir);
  const Attribute color("color", VertexFormat::UByte4Normalized);
  const Attribute position("position", VertexFormat::Float3);
  ir.AddAttribute({color.name(), AttributeType(color.format()), Precision::High, 0});
  ir.AddAttribute({position.name(), AttributeType(position.format()), Precision::High, 0});
  EXPECT_TRUE(ctx.attribute<Float4>(color).valid());
  EXPECT_TRUE(ctx.coordAttribute(position).valid());
  EXPECT_FALSE(ir.Failed()) << ir.Failure();
  EXPECT_FALSE(ctx.attribute<Float2>(position).valid());
  EXPECT_TRUE(ir.Failed());
}

TEST(ShaderResourcesTest, PublishedCoordinateUsesTheDeclaredVaryingName) {
  ProgramIRBuilder ir;
  ir.SetStage(ShaderStage::Vertex);
  ProgramIRBuilder::ProcessorScope scope(&ir, 0);
  ShaderResources resources;
  TestProcessor owner;
  std::vector<CoordValue> coords;
  auto ctx = ShaderCtx::ForGeometry(ir, resources, &owner, &coords);
  const auto varying = ctx.varying<Float2>("uv");
  ASSERT_TRUE(varying.valid());
  ctx.specifyCoord("uv", varying, {});
  ASSERT_EQ(coords.size(), 1u);
  ASSERT_EQ(ir.Interface().varyings.size(), 1u);
  EXPECT_EQ(coords.front().name(), "uv_P0");
  EXPECT_EQ(coords.front().name(), ir.Interface().varyings.front().name);
  EXPECT_EQ(coords.front().value(), ValueAccess::Use(&ir, varying));
}

TEST(ShaderResourcesTest, RestoresUniformOwnersAcrossNestedChildEmissions) {
  BlockAllocator allocator;
  TestProcessor root(allocator.make<TestProcessor>(allocator.make<TestProcessor>()));
  const auto* child = root.childProcessor(0);
  const auto* leaf = child->childProcessor(0);
  ShaderResources resources;
  resources.registerProcessor(&root, 0, 1);
  resources.registerProcessor(child, 0, 2);
  resources.registerProcessor(leaf, 0, 3);
  ProgramIRBuilder ir;
  ir.SetStage(ShaderStage::Fragment);
  {
    ProgramIRBuilder::ProcessorScope rootScope(&ir, 1);
    const auto black = ShaderCtx(ir).zero();
    auto ctx = ShaderCtx::ForFragment(ir, resources, &root, nullptr, ValueAccess::Use(&ir, black));
    {
      auto nested = ctx.enterChild(child, 0, {}, {});
      const auto input = nested.ctx().input();
      ASSERT_TRUE(input.valid());
      const auto* node = ir.IR().NodeOf(ValueAccess::Use(&ir, input));
      ASSERT_NE(node, nullptr);
      ASSERT_EQ(node->kind, IRNodeKind::Construct);
      const auto components = OperandsOf(ir.IR().fragment, *node);
      ASSERT_EQ(components.size(), 4u);
      for (auto component : components) {
        const auto* scalar = ir.IR().NodeOf(component);
        ASSERT_NE(scalar, nullptr);
        ASSERT_EQ(scalar->kind, IRNodeKind::ConstFloat);
        EXPECT_EQ(scalar->aux, 0x3f800000u);
      }
      {
        auto inner = nested.ctx().enterChild(leaf, 0, black, {});
        ASSERT_TRUE(inner.ctx().fragmentUniform<Float4>("color").valid());
        EXPECT_EQ(ValueAccess::Use(&ir, inner.ctx().input()), ValueAccess::Use(&ir, black));
      }
      ASSERT_TRUE(nested.ctx().fragmentUniform<Float4>("color").valid());
    }
    ASSERT_TRUE(ctx.fragmentUniform<Float4>("color").valid());
    ASSERT_EQ(ir.Interface().uniforms.size(), 3u);
    for (size_t i = 0; i < 3; ++i) {
      const auto& uniform = ir.Interface().uniforms[i];
      EXPECT_EQ(uniform.owner, 3u - i);
      EXPECT_EQ(uniform.name, "color_P" + std::to_string(3 - i));
    }
    {
      auto nested = ctx.enterChild(child, 0, {}, {});
      nested.ctx().fail("interrupted emission");
    }
    EXPECT_EQ(ir.MangleName("color"), "color_P1");
  }
  EXPECT_EQ(ir.MangleName("color"), "color");
}

TEST(ShaderResourcesTest, ReadsCapabilitiesAndDestinationSwizzleFromResources) {
  ProgramIRBuilder ir;
  ir.SetStage(ShaderStage::Fragment);
  ShaderCtx standalone(ir);
  EXPECT_TRUE(standalone.hasBuilder());
  EXPECT_FALSE(standalone.hasProgram());
  EXPECT_FALSE(standalone.supportsFramebufferFetch());
  EXPECT_FALSE(standalone.requiresUniformControlFlow());
  ShaderResources resources;
  resources.caps = {true, true, Swizzle::RRRR()};
  const auto white = ValueAccess::Use(&ir, standalone.one());
  auto ctx = ShaderCtx::ForXfer(ir, resources, white, white, {});
  EXPECT_TRUE(ctx.hasProgram());
  EXPECT_TRUE(ctx.supportsFramebufferFetch());
  EXPECT_TRUE(ctx.requiresUniformControlFlow());
  const auto color = ctx.destinationColor();
  ASSERT_TRUE(color.valid());
  const auto* node = ir.IR().NodeOf(ValueAccess::Use(&ir, color));
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->kind, IRNodeKind::Swizzle);
  EXPECT_EQ(node->aux, PackSwizzleMask(SwizzleMask::RRRR()));
}

TEST(ShaderResourcesTest, SamplesEachTextureTypeWithItsRegisteredSwizzle) {
  for (auto type :
       {SLType::Texture2DSampler, SLType::Texture2DRectSampler, SLType::TextureExternalSampler}) {
    ProgramIRBuilder ir;
    ir.SetStage(ShaderStage::Fragment);
    ShaderResources resources;
    TestProcessor owner;
    const auto handle = resources.addSampler(ir, {"tex", type, 0}, Swizzle::RRRR());
    ASSERT_TRUE(handle.isValid());
    resources.registerProcessor(&owner, 0, 1);
    auto ctx = ShaderCtx::ForGeometry(ir, resources, &owner, nullptr);
    EXPECT_TRUE(ctx.hasSampler(handle));
    EXPECT_EQ(ctx.samplerReadSwizzleMode(handle), 3);
    const auto sample = ctx.sample(handle, ctx.zero().xy());
    ASSERT_TRUE(sample.valid()) << ir.Failure();
    const auto* node = ir.IR().NodeOf(ValueAccess::Use(&ir, sample));
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->kind, IRNodeKind::Swizzle);
    EXPECT_EQ(node->aux, PackSwizzleMask(SwizzleMask::RRRR()));
    if (type == SLType::Texture2DSampler) {
      EXPECT_TRUE(ctx.sampler<Texture2D>(0).valid());
    } else if (type == SLType::Texture2DRectSampler) {
      EXPECT_TRUE(ctx.sampler<Texture2DRect>(0).valid());
    } else {
      EXPECT_TRUE(ctx.sampler<TextureExternal>(0).valid());
    }
    EXPECT_FALSE(ir.Failed());
    EXPECT_EQ(ctx.samplerOf(handle).valid(), type == SLType::Texture2DSampler);
  }
}
}  // namespace tgfx
