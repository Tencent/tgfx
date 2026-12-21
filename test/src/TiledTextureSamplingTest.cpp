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
