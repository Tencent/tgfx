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
//  License is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Surface.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(WebGPUVaryingTest, ProjectiveGradientsBeyondLocationLimit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr int Width = 64;
  constexpr int Count = 18;
  auto surface = Surface::Make(context, Width, 1);
  ASSERT_NE(surface, nullptr);
  auto gradient =
      Shader::MakeLinearGradient({0, 0}, {Width, 0}, {Color::Black(), Color::FromRGBA(12, 0, 0)});
  ASSERT_NE(gradient, nullptr);
  // Every gradient contributes a distinct UV but consumes no texture sampler. Draw the same
  // processor tree twice with different matrix values to exercise cached uniform uploads.
  for (float shift : {0.0f, 7.0f}) {
    std::shared_ptr<Shader> shader;
    std::vector<Matrix> inverses;
    for (int i = 0; i < Count; ++i) {
      auto matrix = Matrix::MakeAll(1, 0, shift + static_cast<float>(i), 0, 1, 0, 0.015f, 0, 1);
      Matrix inverse;
      ASSERT_TRUE(matrix.invert(&inverse));
      inverses.push_back(inverse);
      auto child = gradient->makeWithMatrix(matrix);
      shader = shader ? Shader::MakeBlend(BlendMode::PlusLighter, shader, child) : child;
    }
    Paint paint;
    paint.setShader(shader);
    paint.setAntiAlias(false);
    surface->getCanvas()->drawRect(Rect::MakeWH(Width, 1), paint);
    uint8_t pixels[Width * 4] = {};
    ASSERT_TRUE(surface->readPixels(
        ImageInfo::Make(Width, 1, ColorType::RGBA_8888, AlphaType::Premultiplied), pixels));
    for (int x : {12, 26, 39}) {
      float red = 0;
      for (const auto& inverse : inverses) {
        auto local = inverse.mapXY(static_cast<float>(x) + 0.5f, 0.5f);
        red += 12 * std::clamp(local.x / Width, 0.0f, 1.0f);
      }
      EXPECT_NEAR(pixels[x * 4], red, 1.5f) << "x=" << x << ", shift=" << shift;
      EXPECT_EQ(pixels[x * 4 + 3], 255);
    }
  }
}

}  // namespace tgfx
