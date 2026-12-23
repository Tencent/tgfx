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
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>
#include "tgfx/core/Color.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Mesh.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/VectorLayer.h"
#include "tgfx/layers/filters/MeshDeformationFilter.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/Rectangle.h"
#include "tgfx/layers/vectors/SolidColor.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

std::shared_ptr<Mesh> MakeHeightStretchMesh(const Rect& bounds, float strength) {
  Point texCoords[] = {{bounds.left, bounds.top},
                       {bounds.right, bounds.top},
                       {bounds.right, bounds.bottom},
                       {bounds.left, bounds.bottom}};
  auto centerY = bounds.centerY();
  auto top = centerY + (bounds.top - centerY) * (1.0f + strength);
  auto bottom = centerY + (bounds.bottom - centerY) * (1.0f + strength);
  Point positions[] = {{bounds.left, top},
                       {bounds.right, top},
                       {bounds.right, bottom},
                       {bounds.left, bottom}};
  uint16_t indices[] = {0, 1, 2, 0, 2, 3};
  return Mesh::MakeCopy(MeshTopology::Triangles, 4, positions, texCoords, nullptr, 6, indices);
}

std::shared_ptr<VectorLayer> MakeRectangleLayer(const Rect& bounds, const Color& color) {
  auto rectangle = Rectangle::Make();
  rectangle->setPosition({bounds.centerX(), bounds.centerY()});
  rectangle->setSize({bounds.width(), bounds.height()});
  auto layer = VectorLayer::Make();
  layer->setContents({rectangle, FillStyle::Make(SolidColor::Make(color))});
  return layer;
}

enum class ReferenceColor { Left, Right };

bool MatchesColor(uint8_t red, uint8_t green, uint8_t blue, ReferenceColor color) {
  if (color == ReferenceColor::Left) {
    return red > 160 && red > green + 60 && red > blue + 60;
  }
  return blue > 160 && blue > red + 60 && blue > green + 60;
}

Rect MeasureColorBounds(const std::vector<uint8_t>& pixels, int width, int height, int xStart,
                        int xEnd, ReferenceColor color) {
  int left = width;
  int top = height;
  int right = -1;
  int bottom = -1;
  for (int y = 0; y < height; ++y) {
    for (int x = xStart; x < xEnd; ++x) {
      auto offset = static_cast<size_t>((y * width + x) * 4);
      if (!MatchesColor(pixels[offset], pixels[offset + 1], pixels[offset + 2], color)) {
        continue;
      }
      left = std::min(left, x);
      top = std::min(top, y);
      right = std::max(right, x);
      bottom = std::max(bottom, y);
    }
  }
  if (right < left || bottom < top) {
    return Rect::MakeEmpty();
  }
  return Rect::MakeLTRB(static_cast<float>(left), static_cast<float>(top),
                        static_cast<float>(right + 1), static_cast<float>(bottom + 1));
}

}  // namespace

TGFX_TEST(MeshDeformationContentBoundsTest, NegativeHeightStretchPreservesRenderedHeight) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int SurfaceWidth = 640;
  constexpr int SurfaceHeight = 280;
  constexpr float RectWidth = 200.0f;
  constexpr float RectHeight = 160.0f;
  constexpr float Top = 50.0f;
  constexpr float LeftX = 40.0f;
  constexpr float RightX = 360.0f;
  constexpr float Strength = -0.5f;

  auto surface = Surface::Make(context, SurfaceWidth, SurfaceHeight);
  ASSERT_TRUE(surface != nullptr);

  auto expectedHeight = RectHeight * (1.0f + Strength);
  auto expectedTop = Top + (RectHeight - expectedHeight) * 0.5f;

  // The left rectangle uses a negative height-stretch preset, so it should
  // shrink toward its vertical center. The right rectangle shows the height the
  // left design is expected to have after that preset, aligned with the same
  // vertical center.
  auto designBounds = Rect::MakeWH(RectWidth, RectHeight);
  auto expectedBounds = Rect::MakeWH(RectWidth, expectedHeight);
  auto rightLayer = MakeRectangleLayer(expectedBounds, Color::FromRGBA(40, 80, 220, 255));
  rightLayer->setMatrix(Matrix::MakeTrans(RightX, expectedTop));
  auto leftLayer = MakeRectangleLayer(designBounds, Color::FromRGBA(230, 50, 40, 255));
  leftLayer->setMatrix(Matrix::MakeTrans(LeftX, Top));
  auto filter = MeshDeformationFilter::Make(MakeHeightStretchMesh(designBounds, Strength));
  ASSERT_TRUE(filter != nullptr);
  leftLayer->setFilters({filter});

  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Direct);
  displayList.setBackgroundColor(Color::White());
  displayList.root()->addChild(leftLayer);
  displayList.root()->addChild(rightLayer);
  displayList.render(surface.get());

  auto info =
      ImageInfo::Make(SurfaceWidth, SurfaceHeight, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(static_cast<size_t>(info.byteSize()));
  ASSERT_TRUE(surface->readPixels(info, pixels.data()));

  auto renderedLeft = MeasureColorBounds(pixels, SurfaceWidth, SurfaceHeight, 0, SurfaceWidth / 2,
                                         ReferenceColor::Left);
  auto renderedRight = MeasureColorBounds(pixels, SurfaceWidth, SurfaceHeight, SurfaceWidth / 2,
                                          SurfaceWidth, ReferenceColor::Right);
  ASSERT_FALSE(renderedLeft.isEmpty());
  ASSERT_FALSE(renderedRight.isEmpty());

  constexpr float Tolerance = 1.0f;
  EXPECT_NEAR(renderedRight.top, expectedTop, Tolerance);
  EXPECT_NEAR(renderedRight.bottom, expectedTop + expectedHeight, Tolerance);
  EXPECT_NEAR(renderedLeft.height(), expectedHeight, Tolerance);
  EXPECT_NEAR(renderedLeft.top, expectedTop, Tolerance);
  EXPECT_NEAR(renderedLeft.bottom, expectedTop + expectedHeight, Tolerance);
  EXPECT_NEAR(renderedLeft.height(), renderedRight.height(), Tolerance);
  EXPECT_NEAR(renderedLeft.centerY(), renderedRight.centerY(), Tolerance);
  EXPECT_TRUE(Baseline::Compare(surface, "ArdotTest/MeshDeformationHeightStretch"));
}
}  // namespace tgfx
