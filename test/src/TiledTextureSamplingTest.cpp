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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/SamplerState.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gtest/gtest.h"
#include "tgfx/gpu/GPUFeatures.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(TiledTextureSamplingTest, ResolvesEveryAxisPair) {
  using Mode = TiledTextureEffect::ShaderMode;
  using Transform = TiledTextureEffect::Axis::Transform;
  using Edge = TiledTextureEffect::Axis::Edge;
  struct Expected {
    Mode mode;
    Transform transform;
    Edge edge;
    bool subset;
    bool clamp;
    bool pixels;
  };
  // The per-axis contract is independent of hardware wrap support.
  const Expected cases[] = {
      {Mode::None, Transform::PassThrough, Edge::None, false, false, false},
      {Mode::Clamp, Transform::PassThrough, Edge::Clamp, false, true, false},
      {Mode::ClampToBorderNearest, Transform::PassThrough, Edge::BorderNearest, true, false, true},
      {Mode::ClampToBorderLinear, Transform::PassThrough, Edge::BorderLinear, false, true, true},
      {Mode::RepeatNearestNone, Transform::Repeat, Edge::Clamp, true, true, false},
      {Mode::RepeatLinearNone, Transform::Repeat, Edge::RepeatLinear, true, true, true},
      {Mode::RepeatNearestMipmap, Transform::RepeatMipmap, Edge::Clamp, true, true, true},
      {Mode::RepeatLinearMipmap, Transform::RepeatMipmap, Edge::RepeatLinear, true, true, true},
      {Mode::MirrorRepeat, Transform::Mirror, Edge::Clamp, true, true, false},
  };
  for (const auto& x : cases) {
    for (const auto& y : cases) {
      SCOPED_TRACE(static_cast<int>(x.mode));
      SCOPED_TRACE(static_cast<int>(y.mode));
      for (auto type : {TextureType::TwoD, TextureType::Rectangle}) {
        const TiledTextureEffect::ShaderPlan plan(x.mode, y.mode, type);
        EXPECT_EQ(plan.x.transform, x.transform);
        EXPECT_EQ(plan.y.transform, y.transform);
        EXPECT_EQ(plan.x.edge, x.edge);
        EXPECT_EQ(plan.y.edge, y.edge);
        EXPECT_EQ(plan.subset(), x.subset || y.subset);
        EXPECT_EQ(plan.clamp(), x.clamp || y.clamp);
        EXPECT_EQ(plan.dimension, type != TextureType::Rectangle && (x.pixels || y.pixels));
      }
    }
  }
}

namespace {

/// The sampling source a draw resolves its tile modes against. The caller owns the features so one
/// case can flip clampToBorder without leaking the setting into the next one.
TiledTextureEffect::SamplingSource MakeSource(const GPUFeatures* features) {
  TiledTextureEffect::SamplingSource source = {};
  source.width = 64;
  source.height = 64;
  source.type = TextureType::TwoD;
  source.hasMipmaps = false;
  source.origin = ImageOrigin::TopLeft;
  source.features = features;
  return source;
}

}  // namespace

TGFX_TEST_PRIVATE(TiledTextureSamplingTest, PreservesAxisAndStrictKeyBits){TGFX_PRIVATE_ACCESS({
  GPUFeatures features = {};
  TiledTextureEffect::Sampling sampling(MakeSource(&features), SamplerState(),
                                        Rect::MakeWH(64, 64));
  using Mode = TiledTextureEffect::ShaderMode;
  constexpr auto last = static_cast<uint32_t>(Mode::ClampToBorderLinear);
  static_assert(last < 16);
  for (uint32_t x = 0; x <= last; ++x) {
    for (uint32_t y = 0; y <= last; ++y) {
      sampling.shaderModeX = static_cast<Mode>(x);
      sampling.shaderModeY = static_cast<Mode>(y);
      EXPECT_EQ(sampling.shaderKey(SrcRectConstraint::Fast), x + 16 * y);
      EXPECT_EQ(sampling.shaderKey(SrcRectConstraint::Strict), x + 16 * y + 256);
    }
  }
})}

// A Decal tile mode whose device has no clamp-to-border sampling has to run the border operators
// in the shader, and the hardware sampler keeps its Clamp fallback: this is the selection that
// picks the TiledBorder* operators, which no desktop OpenGL or Vulkan device reaches.
// The selection struct is protected, so the case only exists where the test target disables access
// control: MSVC has no equivalent switch and the case compiles to a disabled stub there.
TGFX_TEST_PRIVATE(TiledTextureSamplingTest,
                  DecalResolvesToTheBorderOperatorsWithoutHardwareClampToBorder){
    TGFX_PRIVATE_ACCESS({
      GPUFeatures features = {};
      features.clampToBorder = false;
      const auto source = MakeSource(&features);
      const SamplerState sampler(TileMode::Decal, TileMode::Decal, FilterMode::Linear);
      const TiledTextureEffect::Sampling sampling(source, sampler, Rect::MakeWH(64, 64));
      EXPECT_EQ(sampling.shaderModeX, TiledTextureEffect::ShaderMode::ClampToBorderLinear);
      EXPECT_EQ(sampling.shaderModeY, TiledTextureEffect::ShaderMode::ClampToBorderLinear);
      EXPECT_EQ(sampling.hardwareSampler.tileModeX, TileMode::Clamp);
      EXPECT_EQ(sampling.hardwareSampler.tileModeY, TileMode::Clamp);
    })}

// The same declaration on a device that can sample the border keeps the wrap in hardware and the
// shader mode is None, so the border operators are never pulled in there.
TGFX_TEST_PRIVATE(TiledTextureSamplingTest,
                  DecalStaysInHardwareWhenClampToBorderIsSupported){TGFX_PRIVATE_ACCESS({
  GPUFeatures features = {};
  features.clampToBorder = true;
  const auto source = MakeSource(&features);
  const SamplerState sampler(TileMode::Decal, TileMode::Decal, FilterMode::Linear);
  const TiledTextureEffect::Sampling sampling(source, sampler, Rect::MakeWH(64, 64));
  EXPECT_EQ(sampling.shaderModeX, TiledTextureEffect::ShaderMode::None);
  EXPECT_EQ(sampling.shaderModeY, TiledTextureEffect::ShaderMode::None);
  EXPECT_EQ(sampling.hardwareSampler.tileModeX, TileMode::Decal);
  EXPECT_EQ(sampling.hardwareSampler.tileModeY, TileMode::Decal);
})}

// The two axes resolve independently: a nearest Decal axis picks the nearest border operator while
// a Clamp axis stays in hardware.
TGFX_TEST_PRIVATE(TiledTextureSamplingTest, NearestDecalPicksTheNearestBorderOperatorOnOneAxis) {
  TGFX_PRIVATE_ACCESS({
    GPUFeatures features = {};
    features.clampToBorder = false;
    const auto source = MakeSource(&features);
    const SamplerState sampler(TileMode::Decal, TileMode::Clamp, FilterMode::Nearest);
    const TiledTextureEffect::Sampling sampling(source, sampler, Rect::MakeWH(64, 64));
    EXPECT_EQ(sampling.shaderModeX, TiledTextureEffect::ShaderMode::ClampToBorderNearest);
    EXPECT_EQ(sampling.shaderModeY, TiledTextureEffect::ShaderMode::None);
    EXPECT_EQ(sampling.hardwareSampler.tileModeX, TileMode::Clamp);
    EXPECT_EQ(sampling.hardwareSampler.tileModeY, TileMode::Clamp);
  })
}

}  // namespace tgfx
