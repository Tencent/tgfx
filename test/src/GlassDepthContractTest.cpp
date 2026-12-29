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

// Depth is layer-pixel thickness clamped to half of the shorter shape bound, dispersion maps 100
// percent to a 0.2 spectral fraction, and extreme finite inputs stay bounded.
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
    EXPECT_NEAR(deep, 180.0f, 0.001f);
    EXPECT_GT(deep, middle);
    style->setRefraction(50.0f);
    EXPECT_NEAR(style->getRefractionMaxDisplacement(180.0f), 90.0f, 0.001f);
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
    EXPECT_FLOAT_EQ(extreme->getGlassThickness(90.0f), 90.0f);
    EXPECT_FLOAT_EQ(extreme->getRefractionMaxDisplacement(90.0f), 90.0f);
    EXPECT_FLOAT_EQ(extreme->getGlassThickness(20.0f), 20.0f);
    EXPECT_FLOAT_EQ(extreme->getGlassThickness(1500.0f), 1500.0f);
    EXPECT_FLOAT_EQ(extreme->getGlassThickness(5000.0f), 4096.0f);
    EXPECT_FLOAT_EQ(extreme->getRefractionMaxDisplacement(5000.0f), 4096.0f);
  })
  auto moderate = GlassStyle::Make(100.0f, 150.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
  TGFX_PRIVATE_ACCESS({
    EXPECT_FLOAT_EQ(moderate->getGlassThickness(20.0f), 20.0f);
    EXPECT_FLOAT_EQ(moderate->getGlassThickness(30.0f), 30.0f);
    EXPECT_FLOAT_EQ(moderate->getGlassThickness(10.0f), 10.0f);
    EXPECT_FLOAT_EQ(moderate->getGlassThickness(5000.0f), 150.0f);
    EXPECT_FLOAT_EQ(moderate->getRefractionMaxDisplacement(5000.0f), 150.0f);
  })
  auto infinite = GlassStyle::Make(100.0f, std::numeric_limits<float>::infinity(), 0.0f, 0.0f, 0.0f,
                                   0.0f, 0.0f);
  TGFX_PRIVATE_ACCESS({
    EXPECT_FLOAT_EQ(infinite->getGlassThickness(90.0f), 90.0f);
    EXPECT_FLOAT_EQ(infinite->getGlassThickness(5000.0f), 4096.0f);
  })
}

// Non-finite or out-of-range inputs must be sanitized at the style boundary and never reach a
// shader uniform; the raw depth stays stored unchanged while derived thickness handles non-finite
// input and clamps finite depth to the shape's half extent.
TGFX_TEST_PRIVATE(GlassDepthTest, GlassStyleParameterSanitization) {
  auto nan = std::numeric_limits<float>::quiet_NaN();
  auto inf = std::numeric_limits<float>::infinity();
  auto style = GlassStyle::Make(nan, 20.0f, inf, nan, inf, nan, nan);
  EXPECT_FLOAT_EQ(style->refraction(), 0.0f);
  EXPECT_FLOAT_EQ(style->frost(), 100.0f);
  EXPECT_FLOAT_EQ(style->dispersion(), 0.0f);
  EXPECT_FLOAT_EQ(style->splay(), 100.0f);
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
  style->setLightAngle(270.0f);
  EXPECT_FLOAT_EQ(style->lightAngle(), -90.0f);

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

TGFX_TEST(GlassDepthTest, UDFRequestValidatesRadiusAndSource) {
  auto image = MakeImage("resources/apitest/checker_128.png");
  ASSERT_NE(image, nullptr);
  GlassUDFRequest request = {};
  EXPECT_FALSE(request.isValid());
  request.source = image;
  request.coreWidth = 16;
  request.coreHeight = 16;
  request.textureRect = Rect::MakeWH(16.0f, 16.0f);
  request.radius = {4.0f, 4.0f};
  EXPECT_TRUE(request.isValid());
  request.radius = {static_cast<float>(GlassUDFMaxTentRadius) + 1.0f, 4.0f};
  EXPECT_FALSE(request.isValid());
  request.radius = {std::numeric_limits<float>::quiet_NaN(), 4.0f};
  EXPECT_FALSE(request.isValid());
  request.radius = {4.0f, std::numeric_limits<float>::infinity()};
  EXPECT_FALSE(request.isValid());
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
