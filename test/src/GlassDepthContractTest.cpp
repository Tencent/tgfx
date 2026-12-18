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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <cmath>
#include <limits>
#include "layers/layerstyles/GlassUDF.h"
#include "tgfx/layers/layerstyles/GlassStyle.h"
#include "utils/TestUtils.h"

namespace tgfx {

// Depth is raw layer-pixel thickness, dispersion maps 100 percent to a 0.2 spectral fraction, and
// extreme finite inputs stay bounded.
TGFX_TEST_PRIVATE(GlassDepthTest, GlassStyleDepthAndDispersionContract) {
  auto style = GlassStyle::Make(100.0f, 100.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
  TGFX_PRIVATE_ACCESS({
    auto shallow = style->getRefractionMaxDisplacement(180.0f);
    EXPECT_NEAR(shallow, 100.0f, 0.001f);
    style->setDepth(150.0f);
    auto middle = style->getRefractionMaxDisplacement(180.0f);
    EXPECT_NEAR(middle, 150.0f, 0.001f);
    EXPECT_GT(middle, shallow);
    style->setDepth(250.0f);
    auto deep = style->getRefractionMaxDisplacement(180.0f);
    EXPECT_NEAR(deep, 250.0f, 0.001f);
    EXPECT_GT(deep, middle);
    style->setRefraction(50.0f);
    EXPECT_NEAR(style->getRefractionMaxDisplacement(180.0f), deep * 0.5f, 0.001f);
    style->setDepth(-30.0f);
    EXPECT_FLOAT_EQ(style->getRefractionMaxDisplacement(180.0f), 0.0f);
    EXPECT_TRUE(std::isfinite(style->getRefractionMaxDisplacement(180.0f)));
  })

  auto dispersion = GlassStyle::Make(80.0f, 20.0f, 0.0f, 100.0f, 0.0f, 0.0f, 0.0f);
  TGFX_PRIVATE_ACCESS({
    EXPECT_NEAR(dispersion->getDispersionFactor(), 0.2f, 0.0001f);
    dispersion->setDispersion(50.0f);
    EXPECT_NEAR(dispersion->getDispersionFactor(), 0.1f, 0.0001f);
    dispersion->setDispersion(0.0f);
    EXPECT_FLOAT_EQ(dispersion->getDispersionFactor(), 0.0f);
    dispersion->setDispersion(250.0f);
    EXPECT_NEAR(dispersion->getDispersionFactor(), 0.2f, 0.0001f);
    dispersion->setDispersion(-20.0f);
    EXPECT_FLOAT_EQ(dispersion->getDispersionFactor(), 0.0f);
  })

  auto extreme =
      GlassStyle::Make(100.0f, std::numeric_limits<float>::max(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
  TGFX_PRIVATE_ACCESS({
    auto thickness = extreme->getGlassThickness(90.0f);
    EXPECT_TRUE(std::isfinite(thickness));
    EXPECT_GT(thickness, 0.0f);
    EXPECT_LE(thickness, 1440.0f);
    auto displacement = extreme->getRefractionMaxDisplacement(90.0f);
    EXPECT_TRUE(std::isfinite(displacement));
    EXPECT_LE(displacement, 1440.0f);
  })
}

// Non-finite or out-of-range inputs must be sanitized at the style boundary and never reach a
// shader uniform; depth itself stays a raw pass-through while derived thickness rejects non-finite.
TGFX_TEST_PRIVATE(GlassDepthTest, GlassStyleParameterSanitization) {
  auto nan = std::numeric_limits<float>::quiet_NaN();
  auto inf = std::numeric_limits<float>::infinity();
  auto style = GlassStyle::Make(nan, 20.0f, inf, nan, inf, nan, nan);
  EXPECT_FLOAT_EQ(style->refraction(), 0.0f);
  EXPECT_FLOAT_EQ(style->frost(), 0.0f);
  EXPECT_FLOAT_EQ(style->dispersion(), 0.0f);
  EXPECT_FLOAT_EQ(style->splay(), 0.0f);
  EXPECT_FLOAT_EQ(style->lightAngle(), 0.0f);
  EXPECT_FLOAT_EQ(style->lightIntensity(), 0.0f);
  style->setRefraction(-20.0f);
  style->setFrost(150.0f);
  style->setDispersion(nan);
  style->setSplay(-inf);
  style->setLightAngle(inf);
  style->setLightIntensity(250.0f);
  EXPECT_FLOAT_EQ(style->refraction(), 0.0f);
  EXPECT_FLOAT_EQ(style->frost(), 100.0f);
  EXPECT_FLOAT_EQ(style->dispersion(), 0.0f);
  EXPECT_FLOAT_EQ(style->splay(), 0.0f);
  EXPECT_FLOAT_EQ(style->lightAngle(), 0.0f);
  EXPECT_FLOAT_EQ(style->lightIntensity(), 100.0f);

  style = GlassStyle::Make(100.0f, nan, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
  TGFX_PRIVATE_ACCESS({
    EXPECT_TRUE(std::isnan(style->depth()));
    EXPECT_FLOAT_EQ(style->getGlassThickness(90.0f), 0.0f);
    EXPECT_FLOAT_EQ(style->getRefractionMaxDisplacement(90.0f), 0.0f);
  })
  style->setDepth(inf);
  TGFX_PRIVATE_ACCESS({
    EXPECT_TRUE(std::isinf(style->depth()));
    EXPECT_FLOAT_EQ(style->getGlassThickness(90.0f), 90.0f);
    EXPECT_FLOAT_EQ(style->getRefractionMaxDisplacement(90.0f), 90.0f);
  })
  style->setDepth(-inf);
  TGFX_PRIVATE_ACCESS({
    EXPECT_FLOAT_EQ(style->getGlassThickness(90.0f), 0.0f);
    EXPECT_FLOAT_EQ(style->getRefractionMaxDisplacement(90.0f), 0.0f);
  })
  style->setDepth(60.0f);
  TGFX_PRIVATE_ACCESS({
    EXPECT_FLOAT_EQ(style->getGlassThickness(inf), 0.0f);
    EXPECT_FLOAT_EQ(style->getRefractionMaxDisplacement(nan), 0.0f);
  })
}

TGFX_TEST(GlassDepthTest, UDFScaleRespectsTextureLimit) {
  constexpr float MaxAllowedDimension = 1908.0f;
  constexpr float MinShortSideTexels = 256.0f;

  auto small = CalculateGlassUDFScale(100.0f, 100.0f, MaxAllowedDimension, MinShortSideTexels);
  EXPECT_FLOAT_EQ(small, 2.56f);
  EXPECT_FLOAT_EQ(100.0f * small, MinShortSideTexels);

  auto narrow = CalculateGlassUDFScale(600.0f, 20.0f, MaxAllowedDimension, MinShortSideTexels);
  EXPECT_NEAR(600.0f * narrow, MaxAllowedDimension, 0.001f);
  EXPECT_LT(20.0f * narrow, MinShortSideTexels);

  auto extreme = CalculateGlassUDFScale(9000.0f, 20.0f, MaxAllowedDimension, MinShortSideTexels);
  EXPECT_NEAR(9000.0f * extreme, MaxAllowedDimension, 0.001f);
  EXPECT_LE(9000.0f * extreme, MaxAllowedDimension);

  EXPECT_FLOAT_EQ(CalculateGlassUDFScale(0.0f, 20.0f, MaxAllowedDimension, MinShortSideTexels),
                  0.0f);
  EXPECT_FLOAT_EQ(CalculateGlassUDFScale(600.0f, 20.0f, 0.0f, MinShortSideTexels), 0.0f);
}

}  // namespace tgfx
