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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "tgfx/core/Mesh.h"
#include "tgfx/core/Path.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/VectorLayer.h"
#include "tgfx/layers/filters/MeshDeformationFilter.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/ShapePath.h"
#include "tgfx/layers/vectors/SolidColor.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

std::shared_ptr<Mesh> MakeTrapezoidMesh(const Rect& bounds) {
  Point texCoords[] = {{bounds.left, bounds.top},
                       {bounds.right, bounds.top},
                       {bounds.right, bounds.bottom},
                       {bounds.left, bounds.bottom}};
  Point positions[] = {{bounds.left + 80.0f, bounds.top},
                       {bounds.right - 80.0f, bounds.top},
                       {bounds.right, bounds.bottom},
                       {bounds.left, bounds.bottom}};
  uint16_t indices[] = {0, 1, 2, 0, 2, 3};
  return Mesh::MakeCopy(MeshTopology::Triangles, 4, positions, texCoords, nullptr, 6, indices);
}

}  // namespace

TGFX_TEST(LayerFilterTest, MeshDeformationTiledCoverage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int SurfaceWidth = 1096;
  constexpr int SurfaceHeight = 540;
  const auto bounds = Rect::MakeWH(498, 220);
  auto shapePath = ShapePath::Make();
  Path path;
  path.addRect(bounds);
  shapePath->setPath(path);
  auto fill = FillStyle::Make(SolidColor::Make(Color::FromRGBA(200, 80, 40, 255)));
  auto layer = VectorLayer::Make();
  layer->setContents({shapePath, fill});
  layer->setPassThroughBackground(false);
  layer->setMatrix(Matrix::MakeTrans(50.0f, 50.0f));

  auto surface = Surface::Make(context, SurfaceWidth, SurfaceHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Tiled);
  displayList.setTileSize(256);
  displayList.setTileUpdateMode(TileUpdateMode::Smooth);
  displayList.setMaxTilesRefinedPerFrame(2);
  displayList.setMaxTileCount(1024);
  displayList.setZoomScale(2.0f);
  displayList.setBackgroundColor(Color::White());
  displayList.root()->addChild(layer);
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerFilterTest/MeshDeformationTiledBefore"));
  layer->setFilters({MeshDeformationFilter::Make(MakeTrapezoidMesh(bounds))});
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerFilterTest/MeshDeformationTiledCoverage"));
}

}  // namespace tgfx
