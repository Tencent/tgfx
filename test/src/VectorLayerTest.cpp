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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include "layers/contents/ShapeContent.h"
#include "layers/vectors/VectorContext.h"
#include "layers/vectors/VectorSharedAdapter.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/PathGeometry.h"
#include "tgfx/core/PathMeasure.h"
#include "tgfx/core/RSXform.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/TextBlobBuilder.h"
#include "tgfx/core/UTF.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ImageLayer.h"
#include "tgfx/layers/LayerRecorder.h"
#include "tgfx/layers/SolidLayer.h"
#include "tgfx/layers/VectorLayer.h"
#include "tgfx/layers/layerstyles/GlassStyle.h"
#include "tgfx/layers/vectors/Ellipse.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/Gradient.h"
#include "tgfx/layers/vectors/ImagePattern.h"
#include "tgfx/layers/vectors/MergePath.h"
#include "tgfx/layers/vectors/Polystar.h"
#include "tgfx/layers/vectors/Rectangle.h"
#include "tgfx/layers/vectors/Repeater.h"
#include "tgfx/layers/vectors/RoundCorner.h"
#include "tgfx/layers/vectors/ShapePath.h"
#include "tgfx/layers/vectors/SolidColor.h"
#include "tgfx/layers/vectors/StrokeStyle.h"
#include "tgfx/layers/vectors/Text.h"
#include "tgfx/layers/vectors/TextModifier.h"
#include "tgfx/layers/vectors/TextPath.h"
#include "tgfx/layers/vectors/TextSelector.h"
#include "tgfx/layers/vectors/TrimPath.h"
#include "tgfx/layers/vectors/VectorGroup.h"
#include "utils/TestUtils.h"

namespace tgfx {

static std::shared_ptr<FillStyle> MakeFillStyle(const Color& color) {
  return FillStyle::Make(SolidColor::Make(color));
}

static std::shared_ptr<StrokeStyle> MakeStrokeStyle(const Color& color, float width) {
  auto stroke = StrokeStyle::Make(SolidColor::Make(color));
  stroke->setStrokeWidth(width);
  return stroke;
}

class ContentShapeVectorLayer final : public VectorLayer {
 public:
  static std::shared_ptr<ContentShapeVectorLayer> Make() {
    return std::shared_ptr<ContentShapeVectorLayer>(new ContentShapeVectorLayer());
  }

  std::optional<StyledShape> getContentShapeForTesting() {
    return onGetContentShape();
  }
};

static std::shared_ptr<Rectangle> MakeRoundedRectangle() {
  auto rectangle = Rectangle::Make();
  rectangle->setPosition({100, 100});
  rectangle->setSize({100, 100});
  rectangle->setRoundness({20, 20, 20, 20});
  return rectangle;
}

static std::vector<std::shared_ptr<VectorElement>> MakeRoundedRectangleContents(bool twoStrokes) {
  auto fill = MakeFillStyle(Color::FromRGBA(255, 255, 255, 96));
  auto outerStroke = MakeStrokeStyle(Color::FromRGBA(20, 80, 220, 255), 10);
  std::vector<std::shared_ptr<VectorElement>> contents = {MakeRoundedRectangle(), fill,
                                                          outerStroke};
  if (twoStrokes) {
    contents.push_back(MakeStrokeStyle(Color::FromRGBA(255, 180, 20, 255), 4));
  }
  return contents;
}

static std::vector<std::shared_ptr<VectorElement>> MakeMultipleGeometryContents() {
  auto ellipse = Ellipse::Make();
  ellipse->setPosition({150, 100});
  ellipse->setSize({60, 60});
  return {MakeRoundedRectangle(), ellipse, MakeFillStyle(Color::FromRGBA(255, 255, 255, 96))};
}

static std::vector<std::shared_ptr<VectorElement>> MakeDifferentGeometryContents() {
  auto rectangleGroup = VectorGroup::Make();
  rectangleGroup->setElements(
      {MakeRoundedRectangle(), MakeFillStyle(Color::FromRGBA(255, 255, 255, 96))});
  auto ellipse = Ellipse::Make();
  ellipse->setPosition({150, 100});
  ellipse->setSize({60, 60});
  auto ellipseGroup = VectorGroup::Make();
  ellipseGroup->setElements({ellipse, MakeFillStyle(Color::FromRGBA(255, 255, 255, 96))});
  return {rectangleGroup, ellipseGroup};
}

static std::vector<std::shared_ptr<VectorElement>> MakeFillOnlyContents() {
  return {MakeRoundedRectangle(), MakeFillStyle(Color::FromRGBA(255, 255, 255, 96))};
}

static std::vector<std::shared_ptr<VectorElement>> MakeTransparentFillStrokeContents() {
  return {MakeRoundedRectangle(), MakeFillStyle(Color::FromRGBA(255, 255, 255, 0)),
          MakeStrokeStyle(Color::FromRGBA(20, 80, 220, 255), 10)};
}

struct GlassPixels {
  uint32_t outsideCorner = 0;
  uint32_t center = 0;
};

static std::optional<GlassPixels> RenderRoundedMultiStrokeGlass(
    Context* context, const std::shared_ptr<Image>& backgroundImage, bool withGlass) {
  auto surface = Surface::Make(context, 200, 200);
  if (surface == nullptr) {
    return std::nullopt;
  }
  auto displayList = std::make_unique<DisplayList>();
  auto background = ImageLayer::Make();
  background->setImage(backgroundImage);
  auto scale = 200.0f / static_cast<float>(backgroundImage->width());
  background->setMatrix(Matrix::MakeScale(scale, scale));
  displayList->root()->addChild(background);

  auto vectorLayer = VectorLayer::Make();
  vectorLayer->setContents(MakeRoundedRectangleContents(true));
  if (withGlass) {
    vectorLayer->setLayerStyles({GlassStyle::Make(80, 50, 0, 50, 0, 135, 50)});
  }
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  GlassPixels pixels = {};
  // The rectangle spans [50, 150] with 20px corners and a 10px centered stroke. The point
  // (50, 50) is outside the rendered corner but inside the content bounds, so it detects when
  // GlassStyle mistakes a non-exact footprint for the exact fill surface.
  if (!surface->readPixels(info, &pixels.outsideCorner, 50, 50) ||
      !surface->readPixels(info, &pixels.center, 100, 100)) {
    return std::nullopt;
  }
  return pixels;
}

TGFX_TEST(VectorLayerTest, MultiStrokeContentShapeExactness) {
  auto singleStrokeLayer = ContentShapeVectorLayer::Make();
  singleStrokeLayer->setContents(MakeRoundedRectangleContents(false));
  auto singleStrokeShape = singleStrokeLayer->getContentShapeForTesting();
  ASSERT_TRUE(singleStrokeShape.has_value());
  EXPECT_TRUE(singleStrokeShape->shape != nullptr);
  RRect fillRRect = {};
  EXPECT_TRUE(singleStrokeShape->shape->getPath().isRRect(&fillRRect));
  EXPECT_EQ(fillRRect.rect(), Rect::MakeXYWH(50, 50, 100, 100));

  auto multiStrokeLayer = ContentShapeVectorLayer::Make();
  multiStrokeLayer->setContents(MakeRoundedRectangleContents(true));
  auto multiStrokeShape = multiStrokeLayer->getContentShapeForTesting();
  // Stacked strokes with different widths have no single exact outline: nullopt. Consumers fall
  // back to non-vector paths (glass AlphaMask, spread content bounds).
  EXPECT_FALSE(multiStrokeShape.has_value());

  auto fillOnlyLayer = ContentShapeVectorLayer::Make();
  fillOnlyLayer->setContents(MakeFillOnlyContents());
  auto fillOnlyShape = fillOnlyLayer->getContentShapeForTesting();
  ASSERT_TRUE(fillOnlyShape.has_value());
  EXPECT_TRUE(fillOnlyShape->shape != nullptr);

  auto multipleGeometryLayer = ContentShapeVectorLayer::Make();
  multipleGeometryLayer->setContents(MakeMultipleGeometryContents());
  auto multipleGeometryShape = multipleGeometryLayer->getContentShapeForTesting();
  // No unique geometry means no exact outline and no fill surface: null shape.
  EXPECT_FALSE(multipleGeometryShape.has_value());

  auto differentGeometryLayer = ContentShapeVectorLayer::Make();
  differentGeometryLayer->setContents(MakeDifferentGeometryContents());
  auto differentGeometryShape = differentGeometryLayer->getContentShapeForTesting();
  EXPECT_FALSE(differentGeometryShape.has_value());

  auto transparentFillLayer = ContentShapeVectorLayer::Make();
  transparentFillLayer->setContents(MakeTransparentFillStrokeContents());
  auto transparentFillShape = transparentFillLayer->getContentShapeForTesting();
  ASSERT_TRUE(transparentFillShape.has_value());
}

TGFX_TEST(VectorLayerTest, GlassStyleMultiStrokeRoundedCorner) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto backgroundImage = MakeImage("resources/apitest/checker_128.png");
  ASSERT_TRUE(backgroundImage != nullptr);

  auto withoutGlass = RenderRoundedMultiStrokeGlass(context, backgroundImage, false);
  auto withGlass = RenderRoundedMultiStrokeGlass(context, backgroundImage, true);
  ASSERT_TRUE(withoutGlass.has_value());
  ASSERT_TRUE(withGlass.has_value());
  EXPECT_EQ(withGlass->outsideCorner, withoutGlass->outsideCorner);
  EXPECT_NE(withGlass->center, withoutGlass->center);
}

/**
 * Test basic shapes: Rectangle, Ellipse, ShapePath, Polystar with fill and stroke.
 * Each shape is wrapped in a VectorGroup to isolate its styles.
 */
TGFX_TEST(VectorLayerTest, BasicShapes) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 660, 660);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Row 1: Rectangle, Ellipse, Triangle

  // Group 1: Rectangle with red fill and roundness
  auto group1 = VectorGroup::Make();
  auto rect = Rectangle::Make();
  rect->setPosition({130, 130});
  rect->setSize({160, 160});
  rect->setRoundness({20, 20, 20, 20});
  auto redFill = MakeFillStyle(Color::Red());
  group1->setElements({rect, redFill});

  // Group 2: Ellipse with blue stroke
  auto group2 = VectorGroup::Make();
  auto ellipse = Ellipse::Make();
  ellipse->setPosition({330, 130});
  ellipse->setSize({160, 120});
  auto blueStroke = MakeStrokeStyle(Color::Blue(), 8.0f);
  group2->setElements({ellipse, blueStroke});

  // Group 3: Triangle with green fill
  auto group3 = VectorGroup::Make();
  Path trianglePath = {};
  trianglePath.moveTo(530, 50);
  trianglePath.lineTo(450, 210);
  trianglePath.lineTo(610, 210);
  trianglePath.close();
  auto shapePath = ShapePath::Make();
  shapePath->setPath(trianglePath);
  auto greenFill = MakeFillStyle(Color::Green());
  group3->setElements({shapePath, greenFill});

  // Row 2: Star with roundness, Polygon with roundness

  // Group 4: Star with yellow fill and roundness
  auto group4 = VectorGroup::Make();
  auto star = Polystar::Make();
  star->setPosition({130, 330});
  star->setPolystarType(PolystarType::Star);
  star->setPointCount(5);
  star->setOuterRadius(80);
  star->setInnerRadius(40);
  star->setOuterRoundness(0.5f);
  star->setInnerRoundness(0.3f);
  auto yellowFill = MakeFillStyle(Color::FromRGBA(255, 200, 0, 255));
  group4->setElements({star, yellowFill});

  // Group 5: Six-pointed star without roundness for comparison
  auto group5 = VectorGroup::Make();
  auto starSharp = Polystar::Make();
  starSharp->setPosition({310, 330});
  starSharp->setPolystarType(PolystarType::Star);
  starSharp->setPointCount(6);
  starSharp->setOuterRadius(80);
  starSharp->setInnerRadius(40);
  auto orangeFill = MakeFillStyle(Color::FromRGBA(255, 128, 0, 255));
  group5->setElements({starSharp, orangeFill});

  // Group 6: Hexagon with purple stroke and roundness
  auto group6 = VectorGroup::Make();
  auto polygon = Polystar::Make();
  polygon->setPosition({530, 330});
  polygon->setPolystarType(PolystarType::Polygon);
  polygon->setPointCount(6);
  polygon->setOuterRadius(80);
  polygon->setOuterRoundness(0.5f);
  auto purpleStroke = MakeStrokeStyle(Color::FromRGBA(128, 0, 128, 255), 6.0f);
  group6->setElements({polygon, purpleStroke});

  // Row 3: Rectangles with per-corner roundness and corner smoothness

  // Group 7: Rectangle with four different corner radii (complex RRect path)
  auto group7 = VectorGroup::Make();
  auto perCornerRect = Rectangle::Make();
  perCornerRect->setPosition({130, 530});
  perCornerRect->setSize({200, 160});
  perCornerRect->setRoundness({60, 30, 10, 40});
  auto tealFill = MakeFillStyle(Color::FromRGBA(0, 160, 160, 255));
  group7->setElements({perCornerRect, tealFill});

  // Group 8: Rectangle with uniform roundness at full corner smoothness over a red general
  // (smoothness 0) underlay
  auto generalGroup = VectorGroup::Make();
  auto generalRect = Rectangle::Make();
  generalRect->setPosition({330, 530});
  generalRect->setSize({160, 160});
  generalRect->setRoundness(40);
  generalGroup->setElements({generalRect, MakeFillStyle(Color::Red())});
  auto smoothGroup = VectorGroup::Make();
  auto smoothRect = Rectangle::Make();
  smoothRect->setPosition({330, 530});
  smoothRect->setSize({160, 160});
  smoothRect->setRoundness(40);
  smoothRect->setSmoothness(1.0f);
  smoothGroup->setElements({smoothRect, MakeFillStyle(Color::FromRGBA(50, 100, 220, 255))});
  auto group8 = VectorGroup::Make();
  group8->setElements({generalGroup, smoothGroup});

  vectorLayer->setContents({group1, group2, group3, group4, group5, group6, group7, group8});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/BasicShapes"));
}

/**
 * Test ShapePath with position set via setPosition().
 * Verifies that ShapePath::setPosition() correctly applies position as a translation
 * matrix in the rendered output, separate from the cached shape itself.
 */
TGFX_TEST(VectorLayerTest, ShapePathPosition) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 650, 300);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Circle at position (100, 100) using setPosition()
  auto group1 = VectorGroup::Make();
  Path circlePath1 = {};
  circlePath1.addOval(Rect::MakeXYWH(-50, -50, 100, 100));

  auto shapePath1 = ShapePath::Make();
  shapePath1->setPath(circlePath1);
  shapePath1->setPosition({100, 100});

  auto redFill = MakeFillStyle(Color::Red());
  group1->setElements({shapePath1, redFill});

  // Group 2: Circle at position (325, 100) using setPosition()
  auto group2 = VectorGroup::Make();
  Path circlePath2 = {};
  circlePath2.addOval(Rect::MakeXYWH(-50, -50, 100, 100));

  auto shapePath2 = ShapePath::Make();
  shapePath2->setPath(circlePath2);
  shapePath2->setPosition({325, 100});

  auto blueFill = MakeFillStyle(Color::Blue());
  group2->setElements({shapePath2, blueFill});

  // Group 3: Square at position (550, 100) using setPosition()
  auto group3 = VectorGroup::Make();
  Path squarePath = {};
  squarePath.addRect(Rect::MakeXYWH(-40, -40, 80, 80));

  auto shapePath3 = ShapePath::Make();
  shapePath3->setPath(squarePath);
  shapePath3->setPosition({550, 100});

  auto greenFill = MakeFillStyle(Color::Green());
  group3->setElements({shapePath3, greenFill});

  // Group 4: Multiple circles testing position offset effect
  // Center circle at (150, 200) - reference
  auto group4 = VectorGroup::Make();
  Path circlePath4 = {};
  circlePath4.addOval(Rect::MakeXYWH(-35, -35, 70, 70));

  auto shapePath4 = ShapePath::Make();
  shapePath4->setPath(circlePath4);
  shapePath4->setPosition({150, 200});

  auto yellowFill = MakeFillStyle(Color::FromRGBA(255, 200, 0, 255));
  group4->setElements({shapePath4, yellowFill});

  // Group 5: Same shape, different position (300, 200)
  auto group5 = VectorGroup::Make();
  Path circlePath5 = {};
  circlePath5.addOval(Rect::MakeXYWH(-35, -35, 70, 70));

  auto shapePath5 = ShapePath::Make();
  shapePath5->setPath(circlePath5);
  shapePath5->setPosition({300, 200});

  auto orangeFill = MakeFillStyle(Color::FromRGBA(255, 128, 0, 255));
  group5->setElements({shapePath5, orangeFill});

  // Group 6: Same shape, yet another position (450, 200)
  auto group6 = VectorGroup::Make();
  Path circlePath6 = {};
  circlePath6.addOval(Rect::MakeXYWH(-35, -35, 70, 70));

  auto shapePath6 = ShapePath::Make();
  shapePath6->setPath(circlePath6);
  shapePath6->setPosition({450, 200});

  auto purpleFill = MakeFillStyle(Color::FromRGBA(128, 0, 128, 255));
  group6->setElements({shapePath6, purpleFill});

  vectorLayer->setContents({group1, group2, group3, group4, group5, group6});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ShapePathPosition"));
}

/**
 * Test TrimPath: both Separate and Continuous modes.
 * TrimPath should affect the innermost shapes before styles are applied.
 */
TGFX_TEST(VectorLayerTest, TrimPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 574, 308);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: TrimPath Separate (each shape trimmed separately with same params)
  auto group1 = VectorGroup::Make();
  group1->setPosition({100, 154});

  auto rect1 = Rectangle::Make();
  rect1->setSize({100, 200});

  auto ellipse1 = Ellipse::Make();
  ellipse1->setPosition({110, 0});
  ellipse1->setSize({100, 200});

  auto trim1 = TrimPath::Make();
  trim1->setStart(0.0f);
  trim1->setEnd(0.5f);
  trim1->setTrimType(TrimPathType::Separate);

  auto stroke1 = MakeStrokeStyle(Color::Red(), 8.0f);
  group1->setElements({rect1, ellipse1, trim1, stroke1});

  // Group 2: TrimPath Continuous (all shapes combined into one path, trimmed as one)
  auto group2 = VectorGroup::Make();
  group2->setPosition({360, 154});

  auto rect2 = Rectangle::Make();
  rect2->setSize({100, 200});

  auto ellipse2 = Ellipse::Make();
  ellipse2->setPosition({110, 0});
  ellipse2->setSize({100, 200});

  auto trim2 = TrimPath::Make();
  trim2->setStart(0.25f);
  trim2->setEnd(0.75f);
  trim2->setTrimType(TrimPathType::Continuous);

  auto stroke2 = MakeStrokeStyle(Color::Blue(), 8.0f);
  group2->setElements({rect2, ellipse2, trim2, stroke2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TrimPath"));
}

/**
 * Test TrimPath with reversed direction (start > end).
 * When start > end, the path wraps around, showing the complement of normal trim.
 */
TGFX_TEST(VectorLayerTest, TrimPathReversed) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 548, 308);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Normal trim (start < end), shows 20%-70%
  auto group1 = VectorGroup::Make();
  group1->setPosition({154, 154});

  auto rect1 = Rectangle::Make();
  rect1->setSize({200, 200});

  auto trim1 = TrimPath::Make();
  trim1->setStart(0.2f);
  trim1->setEnd(0.7f);

  auto stroke1 = MakeStrokeStyle(Color::Red(), 8.0f);
  group1->setElements({rect1, trim1, stroke1});

  // Group 2: Reversed trim (start > end), shows 70%-100% and 0%-20% (complement)
  auto group2 = VectorGroup::Make();
  group2->setPosition({394, 154});

  auto rect2 = Rectangle::Make();
  rect2->setSize({200, 200});

  auto trim2 = TrimPath::Make();
  trim2->setStart(0.2f);
  trim2->setEnd(0.7f);
  trim2->setOffset(180);

  auto stroke2 = MakeStrokeStyle(Color::Blue(), 8.0f);
  group2->setElements({rect2, trim2, stroke2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TrimPathReversed"));
}

/**
 * Test RoundCorner: should affect innermost shapes.
 */
TGFX_TEST(VectorLayerTest, RoundCorner) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 540, 300);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Rectangle without RoundCorner
  auto group1 = VectorGroup::Make();
  group1->setPosition({150, 150});

  auto rect1 = Rectangle::Make();
  rect1->setSize({200, 200});

  auto fill1 = MakeFillStyle(Color::Red());
  group1->setElements({rect1, fill1});

  // Rectangle with RoundCorner
  auto group2 = VectorGroup::Make();
  group2->setPosition({390, 150});

  auto rect2 = Rectangle::Make();
  rect2->setSize({200, 200});

  auto roundCorner = RoundCorner::Make();
  roundCorner->setRadius(40.0f);

  auto fill2 = MakeFillStyle(Color::Blue());
  group2->setElements({rect2, roundCorner, fill2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/RoundCorner"));
}

/**
 * Test MergePath: should merge shapes and clear painters.
 */
TGFX_TEST(VectorLayerTest, MergePath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 600, 300);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Two overlapping rectangles without merge (overlap area is darker)
  auto group1 = VectorGroup::Make();
  group1->setPosition({130, 130});

  auto rect1a = Rectangle::Make();
  rect1a->setSize({160, 160});

  auto rect1b = Rectangle::Make();
  rect1b->setPosition({60, 40});
  rect1b->setSize({160, 160});

  auto fill1 = MakeFillStyle(Color::FromRGBA(255, 0, 0, 128));
  group1->setElements({rect1a, rect1b, fill1});

  // Group 2: Two rectangles with MergePath XOR (overlap area is hollow)
  auto group2 = VectorGroup::Make();
  group2->setPosition({410, 130});

  auto rect2a = Rectangle::Make();
  rect2a->setSize({160, 160});

  auto rect2b = Rectangle::Make();
  rect2b->setPosition({60, 40});
  rect2b->setSize({160, 160});

  auto merge = MergePath::Make();
  merge->setMode(MergePathOp::XOR);

  auto fill2 = MakeFillStyle(Color::FromRGBA(0, 0, 255, 128));
  group2->setElements({rect2a, rect2b, merge, fill2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/MergePath"));
}

/**
 * Test MergePath clears existing painters.
 * Fill before MergePath should not render.
 */
TGFX_TEST(VectorLayerTest, MergePathClearsPainters) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto rect = Rectangle::Make();
  rect->setPosition({150, 150});
  rect->setSize({200, 200});

  // This fill should be cleared by MergePath
  auto redFill = MakeFillStyle(Color::Red());

  auto merge = MergePath::Make();
  merge->setMode(MergePathOp::Append);

  // Only this fill should render
  auto blueFill = MakeFillStyle(Color::Blue());

  vectorLayer->setContents({rect, redFill, merge, blueFill});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/MergePathClearsPainters"));
}

/**
 * Test Repeater: BelowOriginal and AboveOriginal orders.
 * Using stroke to show the layer order difference.
 * BelowOriginal: copies are added to the end, so later copies (rightmost) are on top
 * AboveOriginal: copies are added to the front, so earlier copies (leftmost) are on top
 */
TGFX_TEST(VectorLayerTest, Repeater) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 834, 264);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Repeater BelowOriginal
  // Later copies are drawn on top, so the rightmost (faintest) rectangle is on top
  auto group1 = VectorGroup::Make();
  group1->setPosition({112, 132});

  auto rect1 = Rectangle::Make();
  rect1->setSize({120, 160});

  auto fill1 = MakeFillStyle(Color::Red());
  auto stroke1 = MakeStrokeStyle(Color::Black(), 3.0f);

  auto repeater1 = Repeater::Make();
  repeater1->setCopies(4);
  repeater1->setPosition({70, 0});
  repeater1->setOrder(RepeaterOrder::BelowOriginal);
  repeater1->setStartAlpha(1.0f);
  repeater1->setEndAlpha(0.25f);

  group1->setElements({rect1, fill1, stroke1, repeater1});

  // Group 2: Repeater AboveOriginal
  // Earlier copies are drawn on top, so the leftmost (most opaque) rectangle is on top
  auto group2 = VectorGroup::Make();
  group2->setPosition({512, 132});

  auto rect2 = Rectangle::Make();
  rect2->setSize({120, 160});

  auto fill2 = MakeFillStyle(Color::Blue());
  auto stroke2 = MakeStrokeStyle(Color::Black(), 3.0f);

  auto repeater2 = Repeater::Make();
  repeater2->setCopies(4);
  repeater2->setPosition({70, 0});
  repeater2->setOrder(RepeaterOrder::AboveOriginal);
  repeater2->setStartAlpha(1.0f);
  repeater2->setEndAlpha(0.25f);

  group2->setElements({rect2, fill2, stroke2, repeater2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/Repeater"));
}

/**
 * Test Repeater with rotation and scale.
 */
TGFX_TEST(VectorLayerTest, RepeaterTransform) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 260, 260);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto group = VectorGroup::Make();
  group->setPosition({130, 130});

  auto rect = Rectangle::Make();
  rect->setSize({160, 40});

  auto repeater = Repeater::Make();
  repeater->setCopies(8);
  repeater->setPosition(Point::Zero());
  repeater->setRotation(45.0f);
  repeater->setAnchor({0, 0});
  repeater->setStartAlpha(1.0f);
  repeater->setEndAlpha(1.0f);

  auto fill = MakeFillStyle(Color::FromRGBA(0, 128, 255, 128));
  group->setElements({rect, repeater, fill});

  vectorLayer->setContents({group});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/RepeaterTransform"));
}

/**
 * Test TrimPath and RoundCorner applied after FillStyle/StrokeStyle.
 * They should still affect the shapes because they modify innermost shapes.
 */
TGFX_TEST(VectorLayerTest, ModifiersAfterStyles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 540, 304);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: TrimPath after stroke - should still trim
  auto group1 = VectorGroup::Make();
  group1->setPosition({150, 152});

  auto rect1 = Rectangle::Make();
  rect1->setSize({200, 200});

  auto stroke1 = MakeStrokeStyle(Color::Red(), 8.0f);

  auto trim1 = TrimPath::Make();
  trim1->setStart(0.0f);
  trim1->setEnd(0.5f);

  group1->setElements({rect1, stroke1, trim1});

  // Group 2: RoundCorner after fill - should still round
  auto group2 = VectorGroup::Make();
  group2->setPosition({390, 152});

  auto rect2 = Rectangle::Make();
  rect2->setSize({200, 200});

  auto fill2 = MakeFillStyle(Color::Blue());

  auto roundCorner = RoundCorner::Make();
  roundCorner->setRadius(40.0f);

  group2->setElements({rect2, fill2, roundCorner});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ModifiersAfterStyles"));
}

/**
 * Test VectorGroup transform properties.
 */
TGFX_TEST(VectorLayerTest, VectorGroupTransform) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 776, 415);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group with rotation
  auto group1 = VectorGroup::Make();
  group1->setPosition({189, 269});
  group1->setRotation(30.0f);
  group1->setAnchor({80, 80});

  auto rect1 = Rectangle::Make();
  rect1->setSize({160, 160});

  auto fill1 = MakeFillStyle(Color::Red());
  group1->setElements({rect1, fill1});

  // Group with scale and alpha
  auto group2 = VectorGroup::Make();
  group2->setPosition({409, 269});
  group2->setScale({1.2f, 1.2f});
  group2->setAlpha(0.6f);

  auto rect2 = Rectangle::Make();
  rect2->setSize({160, 160});

  auto fill2 = MakeFillStyle(Color::Blue());
  group2->setElements({rect2, fill2});

  // Group with skew
  auto group3 = VectorGroup::Make();
  group3->setPosition({609, 269});
  group3->setSkew(25.0f);
  group3->setSkewAxis(0.0f);

  auto rect3 = Rectangle::Make();
  rect3->setSize({160, 160});

  auto fill3 = MakeFillStyle(Color::Green());
  group3->setElements({rect3, fill3});

  vectorLayer->setContents({group1, group2, group3});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/VectorGroupTransform"));
}

/**
 * Test nested VectorGroups.
 */
TGFX_TEST(VectorLayerTest, NestedGroups) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 437, 437);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Outer group
  auto outerGroup = VectorGroup::Make();
  outerGroup->setPosition({206, 206});
  outerGroup->setRotation(45.0f);

  // Inner group 1
  auto innerGroup1 = VectorGroup::Make();
  innerGroup1->setPosition({-100, 0});

  auto rect1 = Rectangle::Make();
  rect1->setSize({120, 120});

  auto fill1 = MakeFillStyle(Color::Red());
  innerGroup1->setElements({rect1, fill1});

  // Inner group 2
  auto innerGroup2 = VectorGroup::Make();
  innerGroup2->setPosition({100, 0});
  innerGroup2->setScale({1.3f, 1.3f});

  auto rect2 = Rectangle::Make();
  rect2->setSize({120, 120});

  auto fill2 = MakeFillStyle(Color::FromRGBA(0, 0, 255, 120));
  innerGroup2->setElements({rect2, fill2});

  outerGroup->setElements({innerGroup1, innerGroup2});

  vectorLayer->setContents({outerGroup});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/NestedGroups"));
}

/**
 * Test multiple fills and strokes on the same shape.
 */
TGFX_TEST(VectorLayerTest, MultipleFillsAndStrokes) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 360, 360);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto rect = Rectangle::Make();
  rect->setPosition({180, 180});
  rect->setSize({240, 240});

  // First fill (bottom)
  auto fill1 = MakeFillStyle(Color::Red());

  // First stroke
  auto stroke1 = MakeStrokeStyle(Color::Blue(), 20.0f);

  // Second stroke (on top)
  auto stroke2 = MakeStrokeStyle(Color(1.0f, 1.0f, 0.0f), 8.0f);

  vectorLayer->setContents({rect, fill1, stroke1, stroke2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/MultipleFillsAndStrokes"));
}

/**
 * Test FillStyle with different fill rules.
 * Uses concentric rectangles with opposite winding directions.
 * Winding: both rectangles filled (same direction counts add up)
 * EvenOdd: inner rectangle creates a hole (crossing count is even)
 */
TGFX_TEST(VectorLayerTest, FillRule) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 460, 260);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Create concentric rectangles path - outer CW, inner CW (same direction)
  // With Winding: both filled (winding number is non-zero everywhere)
  // With EvenOdd: inner has hole (even crossing count)
  Path concentricPath = {};
  // Outer rectangle (clockwise)
  concentricPath.moveTo(0, 0);
  concentricPath.lineTo(160, 0);
  concentricPath.lineTo(160, 160);
  concentricPath.lineTo(0, 160);
  concentricPath.close();
  // Inner rectangle (also clockwise - same direction)
  concentricPath.moveTo(40, 40);
  concentricPath.lineTo(120, 40);
  concentricPath.lineTo(120, 120);
  concentricPath.lineTo(40, 120);
  concentricPath.close();

  // Group 1: Winding fill rule - both rectangles filled solid
  auto group1 = VectorGroup::Make();
  group1->setPosition({50, 50});

  auto shape1 = ShapePath::Make();
  shape1->setPath(concentricPath);

  auto fill1 = FillStyle::Make(SolidColor::Make(Color::Red()));
  fill1->setFillRule(FillRule::Winding);

  group1->setElements({shape1, fill1});

  // Group 2: EvenOdd fill rule - inner rectangle creates a hole
  auto group2 = VectorGroup::Make();
  group2->setPosition({250, 50});

  auto shape2 = ShapePath::Make();
  shape2->setPath(concentricPath);

  auto fill2 = FillStyle::Make(SolidColor::Make(Color::Blue()));
  fill2->setFillRule(FillRule::EvenOdd);

  group2->setElements({shape2, fill2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/FillRule"));
}

/**
 * Test TrimPath with offset covering various edge cases:
 * - Normal trim (no wrap-around)
 * - Wrap-around trim (offset causes crossing the start point)
 * - Chained TrimPath (two consecutive trims to verify path order)
 */
TGFX_TEST(VectorLayerTest, TrimPathOffset) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 520, 160);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Normal trim (0% to 25%, offset 90 degrees = 0.25 to 0.5)
  auto group1 = VectorGroup::Make();
  group1->setPosition({28, 80});

  auto ellipse1 = Ellipse::Make();
  ellipse1->setSize({120, 120});

  auto trim1 = TrimPath::Make();
  trim1->setStart(0.0f);
  trim1->setEnd(0.25f);
  trim1->setOffset(90.0f);

  auto stroke1 = MakeStrokeStyle(Color::Red(), 12.0f);

  group1->setElements({ellipse1, trim1, stroke1});

  // Group 2: Wrap-around trim (0% to 25%, offset 315 degrees = 0.875 to 1.125, wraps to 0.125)
  auto group2 = VectorGroup::Make();
  group2->setPosition({168, 80});

  auto ellipse2 = Ellipse::Make();
  ellipse2->setSize({120, 120});

  auto trim2 = TrimPath::Make();
  trim2->setStart(0.0f);
  trim2->setEnd(0.25f);
  trim2->setOffset(315.0f);

  auto stroke2 = MakeStrokeStyle(Color::Blue(), 12.0f);

  group2->setElements({ellipse2, trim2, stroke2});

  // Group 3: Verify inverted trim segment order using an open polyline.
  // First trim with offset creates inverted mode (start > end after offset), producing two
  // disconnected segments. Second trim reduces from start, revealing which segment comes first.
  auto group3 = VectorGroup::Make();
  group3->setPosition({308, 80});

  // Open polyline: 4 segments forming an open rectangle shape
  Path polyline = {};
  polyline.moveTo(-60, -60);
  polyline.lineTo(60, -60);
  polyline.lineTo(60, 60);
  polyline.lineTo(-60, 60);
  auto shapePath3 = ShapePath::Make();
  shapePath3->setPath(polyline);

  // First trim: 75% length with 180 degree offset on open path triggers inverted mode,
  // producing [stopT, 1] + [0, startT] = two disconnected segments
  auto trim3a = TrimPath::Make();
  trim3a->setStart(0.0f);
  trim3a->setEnd(0.75f);
  trim3a->setOffset(180.0f);

  // Second trim: take last 80%, this will cut from the actual start of the result path,
  // showing which segment is truly first in the inverted output
  auto trim3b = TrimPath::Make();
  trim3b->setStart(0.2f);
  trim3b->setEnd(1.0f);
  trim3b->setTrimType(TrimPathType::Continuous);

  auto stroke3 = MakeStrokeStyle(Color::Green(), 12.0f);

  group3->setElements({shapePath3, trim3a, trim3b, stroke3});

  // Group 4: Rectangle wrap-around (to show seamless connection at corner)
  auto group4 = VectorGroup::Make();
  group4->setPosition({448, 80});

  auto rect4 = Rectangle::Make();
  rect4->setSize({120, 120});

  auto trim4 = TrimPath::Make();
  trim4->setStart(0.0f);
  trim4->setEnd(0.5f);
  trim4->setOffset(315.0f);  // Wrap around the starting corner

  auto stroke4 = MakeStrokeStyle(Color::FromRGBA(255, 128, 0, 255), 12.0f);

  group4->setElements({rect4, trim4, stroke4});

  vectorLayer->setContents({group1, group2, group3, group4});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TrimPathOffset"));
}

/**
 * Test TrimPath reversed direction (end < start) with wrap-around.
 * This tests that reversed trim with wrap-around produces seamless connection.
 * When reversed and wrap-around occurs, the two segments should connect seamlessly.
 */
TGFX_TEST(VectorLayerTest, TrimPathReversedWrapAround) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 520, 160);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Normal reversed trim on ellipse (no wrap-around)
  // start=0.6, end=0.2 means reversed: shows path from 80% to 40% in reverse direction
  auto group1 = VectorGroup::Make();
  group1->setPosition({28, 80});

  auto ellipse1 = Ellipse::Make();
  ellipse1->setSize({120, 120});

  auto trim1 = TrimPath::Make();
  trim1->setStart(0.6f);
  trim1->setEnd(0.2f);

  auto stroke1 = MakeStrokeStyle(Color::Red(), 12.0f);

  group1->setElements({ellipse1, trim1, stroke1});

  // Group 2: Reversed trim with wrap-around on ellipse
  // start=0.3, end=0.7 with offset=-90 degrees (-0.25) becomes start=0.05, end=0.45
  // Then reversed: start=0.95, end=0.55, which wraps around
  auto group2 = VectorGroup::Make();
  group2->setPosition({168, 80});

  auto ellipse2 = Ellipse::Make();
  ellipse2->setSize({120, 120});

  auto trim2 = TrimPath::Make();
  trim2->setStart(0.7f);
  trim2->setEnd(0.3f);
  trim2->setOffset(-90.0f);

  auto stroke2 = MakeStrokeStyle(Color::Blue(), 12.0f);

  group2->setElements({ellipse2, trim2, stroke2});

  // Group 3: Reversed trim on rectangle with wrap-around (tests seamless corner connection)
  // The wrap-around should produce a seamless connection at the corner
  auto group3 = VectorGroup::Make();
  group3->setPosition({308, 80});

  auto rect3 = Rectangle::Make();
  rect3->setSize({120, 120});

  auto trim3 = TrimPath::Make();
  trim3->setStart(0.6f);
  trim3->setEnd(0.2f);
  trim3->setOffset(45.0f);  // Offset to make wrap-around cross a corner

  auto stroke3 = MakeStrokeStyle(Color::Green(), 12.0f);

  group3->setElements({rect3, trim3, stroke3});

  // Group 4: Reversed trim Continuous mode with multiple shapes
  // Tests that reversed trim works correctly when trimming multiple shapes as one
  auto group4 = VectorGroup::Make();
  group4->setPosition({448, 80});

  auto rect4a = Rectangle::Make();
  rect4a->setPosition({-30, 0});
  rect4a->setSize({60, 120});

  auto rect4b = Rectangle::Make();
  rect4b->setPosition({30, 0});
  rect4b->setSize({60, 120});

  auto trim4 = TrimPath::Make();
  trim4->setStart(0.7f);
  trim4->setEnd(0.3f);
  trim4->setTrimType(TrimPathType::Continuous);

  auto stroke4 = MakeStrokeStyle(Color::FromRGBA(255, 128, 0, 255), 8.0f);

  group4->setElements({rect4a, rect4b, trim4, stroke4});

  vectorLayer->setContents({group1, group2, group3, group4});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TrimPathReversedWrapAround"));
}

/**
 * Test complex composition: Repeater + TrimPath + RoundCorner.
 */
TGFX_TEST(VectorLayerTest, ComplexComposition) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 266, 266);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto group = VectorGroup::Make();
  group->setPosition({133, 133});

  auto rect = Rectangle::Make();
  rect->setSize({160, 32});

  auto roundCorner = RoundCorner::Make();
  roundCorner->setRadius(10.0f);

  auto repeater = Repeater::Make();
  repeater->setCopies(12);
  repeater->setPosition(Point::Zero());
  repeater->setRotation(30.0f);
  repeater->setAnchor({0, 0});

  auto trim = TrimPath::Make();
  trim->setStart(0.48f);
  trim->setEnd(0.83f);

  auto stroke = MakeStrokeStyle(Color::FromRGBA(0, 100, 200, 255), 6.0f);
  stroke->setLineCap(LineCap::Round);

  group->setElements({rect, roundCorner, repeater, trim, stroke});

  vectorLayer->setContents({group});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ComplexComposition"));
}

/**
 * Test RoundCorner with non-uniform scale.
 * RoundCorner operates in original shape coordinates, ignoring accumulated matrix.
 * Left: RoundCorner without MergePath - radius applied in original coords, then scale stretches
 * Right: Nested group with MergePath - inner group has scale, MergePath bakes it, then RoundCorner
 *        applies uniform radius on the already-stretched shape
 */
TGFX_TEST(VectorLayerTest, RoundCornerWithScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: RoundCorner without MergePath, with non-uniform scale
  // RoundCorner applies in original coords, then scale stretches the result
  // The radius appears stretched (wider horizontally)
  auto group1 = VectorGroup::Make();
  group1->setScale({2.0f, 1.0f});

  auto rect1 = Rectangle::Make();
  rect1->setSize({100, 100});

  auto roundCorner1 = RoundCorner::Make();
  roundCorner1->setRadius(30.0f);

  auto fill1 = MakeFillStyle(Color::Red());
  group1->setElements({rect1, roundCorner1, fill1});

  // Group 2: Nested structure to demonstrate MergePath baking matrix before RoundCorner
  // Inner group has scale, MergePath bakes it into the shape, then RoundCorner applies
  // The radius is uniform because it's applied after the scale is already baked in
  auto outerGroup2 = VectorGroup::Make();

  auto innerGroup2 = VectorGroup::Make();
  innerGroup2->setScale({2.0f, 1.0f});

  auto rect2 = Rectangle::Make();
  rect2->setSize({100, 100});
  innerGroup2->setElements({rect2});

  auto merge2 = MergePath::Make();
  merge2->setMode(MergePathOp::Append);

  auto roundCorner2 = RoundCorner::Make();
  roundCorner2->setRadius(30.0f);

  auto fill2 = MakeFillStyle(Color::Blue());
  outerGroup2->setElements({innerGroup2, merge2, roundCorner2, fill2});

  vectorLayer->setContents({group1, outerGroup2});

  // Calculate bounds and create surface
  displayList->root()->addChild(vectorLayer);
  auto bounds = vectorLayer->getBounds();
  group1->setPosition({-bounds.x() + 50, -bounds.y() + 50});
  outerGroup2->setPosition({-bounds.x() + 50 + 250, -bounds.y() + 50});
  bounds = vectorLayer->getBounds();
  auto surface = Surface::Make(context, static_cast<int>(bounds.width()) + 100,
                               static_cast<int>(bounds.height()) + 100);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/RoundCornerWithScale"));
}

/**
 * Test Stroke with non-uniform scale applied at different levels.
 * Stroke handles non-uniform scale by converting to fill first.
 * All three rectangles have similar final size for comparison.
 * Stroke is applied at outer group level to test accumulated matrix effect.
 */
TGFX_TEST(VectorLayerTest, StrokeNestedScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  std::vector<Color> gradientColors = {Color::Red(), Color::FromRGBA(255, 255, 0, 255),
                                       Color::Blue()};

  // Each group uses a fit-to-geometry gradient or image pattern stroke so the shader coordinate
  // system is visible: if the nested scales are not combined correctly, the fit region (and the
  // stroke width it implies) would differ between groups that should look identical.

  // Group 1: Non-uniform scale at inner group level. Stroke sees accumulated matrix (2,1).
  // Final size: 60*2 x 60*1 = 120x60
  auto outerGroup1 = VectorGroup::Make();

  auto innerGroup1 = VectorGroup::Make();
  innerGroup1->setScale({2.0f, 1.0f});

  auto rect1 = Rectangle::Make();
  rect1->setSize({60, 60});
  innerGroup1->setElements({rect1});

  auto gradient1 = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
  auto stroke1 = StrokeStyle::Make(gradient1);
  stroke1->setStrokeWidth(8.0f);
  outerGroup1->setElements({innerGroup1, stroke1});

  // Group 2: Non-uniform scale at outer group only. Stroke sees the same accumulated matrix as
  // group 1, so the fit region and the rendered stroke must match it visually.
  auto outerGroup2 = VectorGroup::Make();
  outerGroup2->setScale({2.0f, 1.0f});

  auto innerGroup2 = VectorGroup::Make();
  // No scale on inner group

  auto rect2 = Rectangle::Make();
  rect2->setSize({60, 60});
  innerGroup2->setElements({rect2});

  auto gradient2 = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
  auto stroke2 = StrokeStyle::Make(gradient2);
  stroke2->setStrokeWidth(8.0f);
  outerGroup2->setElements({innerGroup2, stroke2});

  // Group 3: Inner and outer scales cancel out to uniform. Uses an image pattern so the shader
  // coordinate layout (fit region and pattern orientation) is easy to compare visually.
  // Inner: (0.5, 2), Outer: (2, 0.5), Combined: (1, 1)
  // Final size: 60*0.5*2 x 60*2*0.5 = 60x60
  auto outerGroup3 = VectorGroup::Make();
  outerGroup3->setScale({2.0f, 0.5f});

  auto innerGroup3 = VectorGroup::Make();
  innerGroup3->setScale({0.5f, 2.0f});

  auto rect3 = Rectangle::Make();
  rect3->setSize({60, 60});
  innerGroup3->setElements({rect3});

  auto pattern3 = ImagePattern::Make(image);
  pattern3->setScaleMode(ScaleMode::Zoom);
  auto stroke3 = StrokeStyle::Make(pattern3);
  stroke3->setStrokeWidth(8.0f);
  outerGroup3->setElements({innerGroup3, stroke3});

  vectorLayer->setContents({outerGroup1, outerGroup2, outerGroup3});

  // Calculate bounds and create surface
  displayList->root()->addChild(vectorLayer);
  auto bounds = vectorLayer->getBounds();
  outerGroup1->setPosition({-bounds.x() + 50, -bounds.y() + 50});
  outerGroup2->setPosition({-bounds.x() + 50 + 180, -bounds.y() + 50});
  outerGroup3->setPosition({-bounds.x() + 50 + 360, -bounds.y() + 50});
  bounds = vectorLayer->getBounds();
  auto surface = Surface::Make(context, static_cast<int>(bounds.width()) + 100,
                               static_cast<int>(bounds.height()) + 100);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/StrokeNestedScale"));
}

/**
 * Test TrimPath with non-uniform scale.
 * TrimPath operates in original shape coordinates, similar to RoundCorner.
 * Left: TrimPath without MergePath - trim based on original path length
 * Right: Nested group with MergePath - inner group has scale, MergePath bakes it,
 *        then TrimPath applies to already-stretched path
 * Using 25% trim to show the difference more clearly.
 */
TGFX_TEST(VectorLayerTest, TrimPathWithScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: TrimPath without MergePath, with non-uniform scale
  // Original 80x80 rect perimeter = 320px, 25% = 80px
  // Rectangle starts from left edge middle (startIndex=2), goes: left-bottom -> bottom -> right
  // 80px = left-bottom(40) + bottom(40), stops at bottom edge
  // Then scale(2,1) stretches horizontally: bottom becomes 80px visually
  auto group1 = VectorGroup::Make();
  group1->setScale({2.0f, 1.0f});

  auto rect1 = Rectangle::Make();
  rect1->setSize({80, 80});

  auto trim1 = TrimPath::Make();
  trim1->setStart(0.0f);
  trim1->setEnd(0.25f);

  auto stroke1 = MakeStrokeStyle(Color::Red(), 6.0f);
  group1->setElements({rect1, trim1, stroke1});

  // Group 2: Nested structure - inner group has scale, MergePath bakes it
  // Stretched 160x80 rect perimeter = 480px, 25% = 120px
  // 120px = left-bottom(40) + bottom(80), stops further along bottom edge
  auto outerGroup2 = VectorGroup::Make();

  auto innerGroup2 = VectorGroup::Make();
  innerGroup2->setScale({2.0f, 1.0f});

  auto rect2 = Rectangle::Make();
  rect2->setSize({80, 80});
  innerGroup2->setElements({rect2});

  auto merge2 = MergePath::Make();
  merge2->setMode(MergePathOp::Append);

  auto trim2 = TrimPath::Make();
  trim2->setStart(0.0f);
  trim2->setEnd(0.25f);

  auto stroke2 = MakeStrokeStyle(Color::Blue(), 6.0f);
  outerGroup2->setElements({innerGroup2, merge2, trim2, stroke2});

  vectorLayer->setContents({group1, outerGroup2});

  // Calculate bounds and create surface
  displayList->root()->addChild(vectorLayer);
  auto bounds = vectorLayer->getBounds();
  group1->setPosition({-bounds.x() + 50, -bounds.y() + 50});
  outerGroup2->setPosition({-bounds.x() + 50 + 220, -bounds.y() + 50});
  bounds = vectorLayer->getBounds();
  auto surface = Surface::Make(context, static_cast<int>(bounds.width()) + 100,
                               static_cast<int>(bounds.height()) + 100);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TrimPathWithScale"));
}

/**
 * Test Repeater with non-uniform scale.
 * Repeater copies shapes and applies incremental transforms.
 * The scale accumulates with each copy.
 */
TGFX_TEST(VectorLayerTest, RepeaterWithScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Repeater with non-uniform scale per copy
  // Each copy gets progressively more stretched
  auto group1 = VectorGroup::Make();

  auto rect1 = Rectangle::Make();
  rect1->setSize({40, 40});

  auto repeater1 = Repeater::Make();
  repeater1->setCopies(4);
  repeater1->setPosition({100, 0});
  repeater1->setScale({1.3f, 1.0f});  // Non-uniform scale per copy
  repeater1->setAnchor({20, 20});

  auto stroke1 = MakeStrokeStyle(Color::Red(), 3.0f);
  auto fill1 = MakeFillStyle(Color::FromRGBA(255, 0, 0, 80));
  group1->setElements({rect1, fill1, stroke1, repeater1});

  // Group 2: Repeater inside a non-uniformly scaled group
  // The group scale affects all copies uniformly
  auto group2 = VectorGroup::Make();
  group2->setScale({1.5f, 1.0f});

  auto rect2 = Rectangle::Make();
  rect2->setSize({40, 40});

  auto repeater2 = Repeater::Make();
  repeater2->setCopies(5);
  repeater2->setPosition({50, 0});
  repeater2->setAnchor({20, 20});

  auto stroke2 = MakeStrokeStyle(Color::Blue(), 3.0f);
  auto fill2 = MakeFillStyle(Color::FromRGBA(0, 0, 255, 80));
  group2->setElements({rect2, fill2, stroke2, repeater2});

  vectorLayer->setContents({group1, group2});

  // Calculate bounds and create surface
  displayList->root()->addChild(vectorLayer);
  auto bounds = vectorLayer->getBounds();
  group1->setPosition({-bounds.x() + 50, -bounds.y() + 50});
  group2->setPosition({-bounds.x() + 50, -bounds.y() + 50 + 100});
  bounds = vectorLayer->getBounds();
  auto surface = Surface::Make(context, static_cast<int>(bounds.width()) + 100,
                               static_cast<int>(bounds.height()) + 100);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/RepeaterWithScale"));
}

/**
 * Test MergePath with different PathOps.
 * Verifies Union, Intersect, Difference, and XOR operations.
 */
TGFX_TEST(VectorLayerTest, MergePathOps) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 760, 200);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto createOverlappingShapes = [](float offsetX) {
    auto group = VectorGroup::Make();
    group->setPosition({offsetX, 100});

    auto rect = Rectangle::Make();
    rect->setSize({80, 80});

    auto ellipse = Ellipse::Make();
    ellipse->setPosition({40, 0});
    ellipse->setSize({80, 80});

    return std::make_tuple(group, rect, ellipse);
  };

  // Group 1: Union (combines both shapes)
  auto [group1, rect1, ellipse1] = createOverlappingShapes(90);
  auto merge1 = MergePath::Make();
  merge1->setMode(MergePathOp::Union);
  auto fill1 = MakeFillStyle(Color::Red());
  group1->setElements({rect1, ellipse1, merge1, fill1});

  // Group 2: Intersect (only overlapping area)
  auto [group2, rect2, ellipse2] = createOverlappingShapes(260);
  auto merge2 = MergePath::Make();
  merge2->setMode(MergePathOp::Intersect);
  auto fill2 = MakeFillStyle(Color::Green());
  group2->setElements({rect2, ellipse2, merge2, fill2});

  // Group 3: Difference (first minus second)
  auto [group3, rect3, ellipse3] = createOverlappingShapes(430);
  auto merge3 = MergePath::Make();
  merge3->setMode(MergePathOp::Difference);
  auto fill3 = MakeFillStyle(Color::Blue());
  group3->setElements({rect3, ellipse3, merge3, fill3});

  // Group 4: XOR (non-overlapping areas)
  auto [group4, rect4, ellipse4] = createOverlappingShapes(600);
  auto merge4 = MergePath::Make();
  merge4->setMode(MergePathOp::XOR);
  auto fill4 = MakeFillStyle(Color::FromRGBA(255, 128, 0, 255));
  group4->setElements({rect4, ellipse4, merge4, fill4});

  vectorLayer->setContents({group1, group2, group3, group4});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/MergePathOps"));
}

/**
 * Test Stroke dash pattern with TrimPath.
 * Verifies the interaction between dash effect and trim.
 */
TGFX_TEST(VectorLayerTest, StrokeDashWithTrim) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 540, 200);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Dash only (reference)
  auto group1 = VectorGroup::Make();
  group1->setPosition({130, 100});

  auto rect1 = Rectangle::Make();
  rect1->setSize({160, 100});

  auto stroke1 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  stroke1->setStrokeWidth(6.0f);
  stroke1->setDashes({20.0f, 10.0f});

  group1->setElements({rect1, stroke1});

  // Group 2: Trim then Dash (trim affects the path, then dash is applied)
  auto group2 = VectorGroup::Make();
  group2->setPosition({340, 100});

  auto rect2 = Rectangle::Make();
  rect2->setSize({160, 100});

  auto trim2 = TrimPath::Make();
  trim2->setStart(0.0f);
  trim2->setEnd(0.6f);

  auto stroke2 = StrokeStyle::Make(SolidColor::Make(Color::Blue()));
  stroke2->setStrokeWidth(6.0f);
  stroke2->setDashes({20.0f, 10.0f});

  group2->setElements({rect2, trim2, stroke2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/StrokeDashWithTrim"));
}

/**
 * Test Repeater with fractional copies and alpha gradient.
 * Fractional copies should partially render the last copy with reduced alpha.
 */
TGFX_TEST(VectorLayerTest, RepeaterEdgeCases) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 620, 200);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Fractional copies (2.5 copies)
  // Should show 2 full copies and 1 half-opacity copy
  auto group1 = VectorGroup::Make();
  group1->setPosition({90, 100});

  auto rect1 = Rectangle::Make();
  rect1->setSize({60, 80});

  auto fill1 = MakeFillStyle(Color::Red());

  auto repeater1 = Repeater::Make();
  repeater1->setCopies(2.5f);
  repeater1->setPosition({70, 0});

  group1->setElements({rect1, fill1, repeater1});

  // Group 2: Repeater with offset and alpha gradient
  // 4 copies with alpha from 1.0 to 0.3
  auto group2 = VectorGroup::Make();
  group2->setPosition({340, 100});

  auto rect2 = Rectangle::Make();
  rect2->setSize({60, 80});

  auto fill2 = MakeFillStyle(Color::Blue());

  auto repeater2 = Repeater::Make();
  repeater2->setCopies(4.0f);
  repeater2->setPosition({70, 0});
  repeater2->setStartAlpha(1.0f);
  repeater2->setEndAlpha(0.3f);

  group2->setElements({rect2, fill2, repeater2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/RepeaterEdgeCases"));
}

/**
 * Test multiple modifiers in sequence.
 * Verifies the order: RoundCorner -> TrimPath -> Stroke
 */
TGFX_TEST(VectorLayerTest, ChainedModifiers) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 740, 200);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Rectangle only (reference)
  auto group1 = VectorGroup::Make();
  group1->setPosition({100, 100});

  auto rect1 = Rectangle::Make();
  rect1->setSize({120, 100});

  auto stroke1 = MakeStrokeStyle(Color::Red(), 6.0f);
  group1->setElements({rect1, stroke1});

  // Group 2: RoundCorner then Stroke
  auto group2 = VectorGroup::Make();
  group2->setPosition({270, 100});

  auto rect2 = Rectangle::Make();
  rect2->setSize({120, 100});

  auto round2 = RoundCorner::Make();
  round2->setRadius(20.0f);

  auto stroke2 = MakeStrokeStyle(Color::Green(), 6.0f);
  group2->setElements({rect2, round2, stroke2});

  // Group 3: RoundCorner then TrimPath then Stroke
  auto group3 = VectorGroup::Make();
  group3->setPosition({440, 100});

  auto rect3 = Rectangle::Make();
  rect3->setSize({120, 100});

  auto round3 = RoundCorner::Make();
  round3->setRadius(20.0f);

  auto trim3 = TrimPath::Make();
  trim3->setStart(0.0f);
  trim3->setEnd(0.6f);

  auto stroke3 = MakeStrokeStyle(Color::Blue(), 6.0f);
  group3->setElements({rect3, round3, trim3, stroke3});

  // Group 4: TrimPath then RoundCorner then Stroke
  // Note: RoundCorner after TrimPath may have different effect
  auto group4 = VectorGroup::Make();
  group4->setPosition({610, 100});

  auto rect4 = Rectangle::Make();
  rect4->setSize({120, 100});

  auto trim4 = TrimPath::Make();
  trim4->setStart(0.0f);
  trim4->setEnd(0.6f);

  auto round4 = RoundCorner::Make();
  round4->setRadius(20.0f);

  auto stroke4 = MakeStrokeStyle(Color::FromRGBA(255, 128, 0, 255), 6.0f);
  group4->setElements({rect4, trim4, round4, stroke4});

  vectorLayer->setContents({group1, group2, group3, group4});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ChainedModifiers"));
}

/**
 * Test Polystar rotation property.
 * Verifies that star/polygon rotation works correctly.
 */
TGFX_TEST(VectorLayerTest, PolystarRotation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 460, 200);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Star without rotation
  auto group1 = VectorGroup::Make();
  group1->setPosition({100, 100});

  auto star1 = Polystar::Make();
  star1->setPolystarType(PolystarType::Star);
  star1->setPointCount(5);
  star1->setOuterRadius(60);
  star1->setInnerRadius(30);
  star1->setRotation(0.0f);

  auto fill1 = MakeFillStyle(Color::Red());
  group1->setElements({star1, fill1});

  // Group 2: Star with 36 degree rotation (one point up)
  auto group2 = VectorGroup::Make();
  group2->setPosition({240, 100});

  auto star2 = Polystar::Make();
  star2->setPolystarType(PolystarType::Star);
  star2->setPointCount(5);
  star2->setOuterRadius(60);
  star2->setInnerRadius(30);
  star2->setRotation(-90.0f);  // Rotate to point up

  auto fill2 = MakeFillStyle(Color::Green());
  group2->setElements({star2, fill2});

  // Group 3: Polygon with rotation
  auto group3 = VectorGroup::Make();
  group3->setPosition({380, 100});

  auto polygon3 = Polystar::Make();
  polygon3->setPolystarType(PolystarType::Polygon);
  polygon3->setPointCount(6);
  polygon3->setOuterRadius(60);
  polygon3->setRotation(30.0f);  // Rotate hexagon

  auto stroke3 = MakeStrokeStyle(Color::Blue(), 4.0f);
  group3->setElements({polygon3, stroke3});

  vectorLayer->setContents({group1, group2, group3});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/PolystarRotation"));
}

/**
 * Test Stroke line join and cap styles.
 */
TGFX_TEST(VectorLayerTest, StrokeJoinCap) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 660, 300);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Create an open path for testing caps
  Path openPath = {};
  openPath.moveTo(-50, 30);
  openPath.lineTo(0, -30);
  openPath.lineTo(50, 30);

  // Row 1: Different line caps
  // Group 1: Butt cap
  auto group1 = VectorGroup::Make();
  group1->setPosition({100, 80});

  auto shape1 = ShapePath::Make();
  shape1->setPath(openPath);

  auto stroke1 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  stroke1->setStrokeWidth(16.0f);
  stroke1->setLineCap(LineCap::Butt);
  stroke1->setLineJoin(LineJoin::Miter);

  group1->setElements({shape1, stroke1});

  // Group 2: Round cap
  auto group2 = VectorGroup::Make();
  group2->setPosition({250, 80});

  auto shape2 = ShapePath::Make();
  shape2->setPath(openPath);

  auto stroke2 = StrokeStyle::Make(SolidColor::Make(Color::Green()));
  stroke2->setStrokeWidth(16.0f);
  stroke2->setLineCap(LineCap::Round);
  stroke2->setLineJoin(LineJoin::Round);

  group2->setElements({shape2, stroke2});

  // Group 3: Square cap
  auto group3 = VectorGroup::Make();
  group3->setPosition({400, 80});

  auto shape3 = ShapePath::Make();
  shape3->setPath(openPath);

  auto stroke3 = StrokeStyle::Make(SolidColor::Make(Color::Blue()));
  stroke3->setStrokeWidth(16.0f);
  stroke3->setLineCap(LineCap::Square);
  stroke3->setLineJoin(LineJoin::Bevel);

  group3->setElements({shape3, stroke3});

  // Row 2: Different line joins on closed path
  // Group 4: Miter join
  auto group4 = VectorGroup::Make();
  group4->setPosition({100, 210});

  auto rect4 = Rectangle::Make();
  rect4->setSize({80, 80});

  auto stroke4 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  stroke4->setStrokeWidth(12.0f);
  stroke4->setLineJoin(LineJoin::Miter);
  stroke4->setMiterLimit(10.0f);

  group4->setElements({rect4, stroke4});

  // Group 5: Round join
  auto group5 = VectorGroup::Make();
  group5->setPosition({250, 210});

  auto rect5 = Rectangle::Make();
  rect5->setSize({80, 80});

  auto stroke5 = StrokeStyle::Make(SolidColor::Make(Color::Green()));
  stroke5->setStrokeWidth(12.0f);
  stroke5->setLineJoin(LineJoin::Round);

  group5->setElements({rect5, stroke5});

  // Group 6: Bevel join
  auto group6 = VectorGroup::Make();
  group6->setPosition({400, 210});

  auto rect6 = Rectangle::Make();
  rect6->setSize({80, 80});

  auto stroke6 = StrokeStyle::Make(SolidColor::Make(Color::Blue()));
  stroke6->setStrokeWidth(12.0f);
  stroke6->setLineJoin(LineJoin::Bevel);

  group6->setElements({rect6, stroke6});

  // Group 7: Sharp angle with miter limit
  auto group7 = VectorGroup::Make();
  group7->setPosition({550, 80});

  Path sharpPath = {};
  sharpPath.moveTo(-40, 30);
  sharpPath.lineTo(0, -40);
  sharpPath.lineTo(40, 30);

  auto shape7 = ShapePath::Make();
  shape7->setPath(sharpPath);

  auto stroke7 = StrokeStyle::Make(SolidColor::Make(Color::FromRGBA(255, 128, 0, 255)));
  stroke7->setStrokeWidth(12.0f);
  stroke7->setLineJoin(LineJoin::Miter);
  stroke7->setMiterLimit(2.0f);  // Low miter limit forces bevel on sharp angles

  group7->setElements({shape7, stroke7});

  vectorLayer->setContents({group1, group2, group3, group4, group5, group6, group7});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/StrokeJoinCap"));
}

// ==================== Text Rendering Tests ====================

static std::shared_ptr<Typeface> GetTestTypeface() {
  return MakeTypeface("resources/font/NotoSansSC-Regular.otf");
}

static std::shared_ptr<Typeface> GetEmojiTypeface() {
  return MakeTypeface("resources/font/NotoColorEmoji.ttf");
}

/**
 * Test basic Text rendering with different positions.
 */
TGFX_TEST(VectorLayerTest, TextBasic) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 291, 240);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 36.0f);

  // Text 1: Basic text at origin
  auto blob1 = TextBlob::MakeFrom("Hello TGFX", font);
  auto textSpan1 = Text::Make(blob1);
  textSpan1->setPosition({50, 80});

  // Text 2: Text at different position
  auto blob2 = TextBlob::MakeFrom("Vector Text", font);
  auto textSpan2 = Text::Make(blob2);
  textSpan2->setPosition({50, 140});

  // Text 3: Smaller font
  Font smallFont(typeface, 24.0f);
  auto blob3 = TextBlob::MakeFrom("Small Text", smallFont);
  auto textSpan3 = Text::Make(blob3);
  textSpan3->setPosition({50, 190});

  auto fill = MakeFillStyle(Color::Black());
  vectorLayer->setContents({textSpan1, textSpan2, textSpan3, fill});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextBasic"));
}

/**
 * Test Text with VectorGroup transformations.
 */
TGFX_TEST(VectorLayerTest, TextWithGroup) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 494, 226);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 32.0f);

  // Group 1: Rotated text
  auto group1 = VectorGroup::Make();
  group1->setPosition({50, 76});
  group1->setRotation(15.0f);

  auto blob1 = TextBlob::MakeFrom("Rotated", font);
  auto textSpan1 = Text::Make(blob1);

  auto fill1 = MakeFillStyle(Color::Red());
  group1->setElements({textSpan1, fill1});

  // Group 2: Scaled text
  auto group2 = VectorGroup::Make();
  group2->setPosition({250, 76});
  group2->setScale({2.0f, 1.0f});

  auto blob2 = TextBlob::MakeFrom("Scaled", font);
  auto textSpan2 = Text::Make(blob2);

  auto fill2 = MakeFillStyle(Color::Blue());
  group2->setElements({textSpan2, fill2});

  // Group 3: Skewed text with alpha
  auto group3 = VectorGroup::Make();
  group3->setPosition({50, 176});
  group3->setSkew(20.0f);
  group3->setAlpha(0.6f);

  auto blob3 = TextBlob::MakeFrom("Skewed", font);
  auto textSpan3 = Text::Make(blob3);

  auto fill3 = MakeFillStyle(Color::Green());
  group3->setElements({textSpan3, fill3});

  vectorLayer->setContents({group1, group2, group3});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextWithGroup"));
}

/**
 * Test Text with fill and stroke styles.
 */
TGFX_TEST(VectorLayerTest, TextStyles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 340, 210);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 48.0f);
  font.setFauxBold(true);

  // Group 1: Fill only
  auto group1 = VectorGroup::Make();
  group1->setPosition({46, 60});

  auto blob1 = TextBlob::MakeFrom("Fill", font);
  auto textSpan1 = Text::Make(blob1);

  auto fill1 = MakeFillStyle(Color::Red());
  group1->setElements({textSpan1, fill1});

  // Group 2: Stroke only
  auto group2 = VectorGroup::Make();
  group2->setPosition({141, 60});

  auto blob2 = TextBlob::MakeFrom("Stroke", font);
  auto textSpan2 = Text::Make(blob2);

  auto stroke2 = MakeStrokeStyle(Color::Blue(), 2.0f);
  group2->setElements({textSpan2, stroke2});

  // Group 3: Fill and stroke
  auto group3 = VectorGroup::Make();
  group3->setPosition({46, 120});

  auto blob3 = TextBlob::MakeFrom("Fill+Stroke", font);
  auto textSpan3 = Text::Make(blob3);

  auto fill3 = MakeFillStyle(Color::FromRGBA(255, 200, 0, 255));
  auto stroke3 = MakeStrokeStyle(Color::FromRGBA(200, 100, 0, 255), 2.0f);
  group3->setElements({textSpan3, fill3, stroke3});

  // Group 4: Dash stroke
  auto group4 = VectorGroup::Make();
  group4->setPosition({46, 180});

  auto blob4 = TextBlob::MakeFrom("Dash", font);
  auto textSpan4 = Text::Make(blob4);

  auto stroke4 = MakeStrokeStyle(Color::Green(), 2.0f);
  stroke4->setDashes({8.0f, 4.0f});
  group4->setElements({textSpan4, stroke4});

  vectorLayer->setContents({group1, group2, group3, group4});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextStyles"));
}

/**
 * Test Text with path modifiers (RoundCorner, MergePath).
 * Text is converted to shape when path modifiers are applied.
 */
TGFX_TEST(VectorLayerTest, TextWithPathModifiers) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 399, 222);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 48.0f);
  font.setFauxBold(true);

  // Group 1: Text with RoundCorner
  auto group1 = VectorGroup::Make();
  group1->setPosition({50, 91});

  auto blob1 = TextBlob::MakeFrom("Round", font);
  auto textSpan1 = Text::Make(blob1);

  auto roundCorner = RoundCorner::Make();
  roundCorner->setRadius(5.0f);

  auto fill1 = MakeFillStyle(Color::Blue());
  group1->setElements({textSpan1, roundCorner, fill1});

  // Group 2: Text with MergePath (text with emoji, emoji should be discarded after merge)
  auto group2 = VectorGroup::Make();
  group2->setPosition({50, 171});

  auto blob2a = TextBlob::MakeFrom("AB🐼", font);
  auto textSpan2a = Text::Make(blob2a);

  auto blob2b = TextBlob::MakeFrom("CD🎉", font);
  auto textSpan2b = Text::Make(blob2b);
  textSpan2b->setPosition({100, 0});

  auto mergePath = MergePath::Make();
  mergePath->setMode(MergePathOp::Union);

  auto fill2 = MakeFillStyle(Color::Red());
  group2->setElements({textSpan2a, textSpan2b, mergePath, fill2});

  // Group 3: Text with TrimPath
  auto group3 = VectorGroup::Make();
  group3->setPosition({250, 171});

  auto blob3 = TextBlob::MakeFrom("Trim", font);
  auto textSpan3 = Text::Make(blob3);

  auto trimPath = TrimPath::Make();
  trimPath->setStart(0.2f);
  trimPath->setEnd(0.8f);

  auto stroke3 = MakeStrokeStyle(Color::Black(), 2.0f);
  group3->setElements({textSpan3, trimPath, stroke3});

  vectorLayer->setContents({group1, group2, group3});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextWithPathModifiers"));
}

/**
 * Test Text edge cases: empty blob, disabled span, nested groups.
 */
TGFX_TEST(VectorLayerTest, TextEdgeCases) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 368, 204);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 32.0f);

  // Group 1: Null Text::Make (should return nullptr for null textBlob)
  auto group1 = VectorGroup::Make();
  group1->setPosition({47, 26});

  auto emptySpan = Text::Make(nullptr);  // Should return nullptr
  EXPECT_EQ(emptySpan, nullptr);

  auto fill1 = MakeFillStyle(Color::Red());
  group1->setElements({fill1});  // emptySpan is nullptr, don't add it

  // Group 2: Disabled Text (should not render)
  auto group2 = VectorGroup::Make();
  group2->setPosition({47, 76});

  auto blob2 = TextBlob::MakeFrom("Disabled", font);
  auto disabledSpan = Text::Make(blob2);
  disabledSpan->setEnabled(false);

  // This text should render (enabled by default)
  auto blob2b = TextBlob::MakeFrom("Enabled", font);
  auto enabledSpan = Text::Make(blob2b);
  enabledSpan->setPosition({150, 0});

  auto fill2 = MakeFillStyle(Color::Blue());
  group2->setElements({disabledSpan, enabledSpan, fill2});

  // Group 3: Nested groups with text (transform accumulation)
  auto outerGroup = VectorGroup::Make();
  outerGroup->setPosition({47, 136});
  outerGroup->setScale({1.0f, 1.0f});

  auto innerGroup = VectorGroup::Make();
  innerGroup->setRotation(10.0f);

  auto blob3 = TextBlob::MakeFrom("Nested", font);
  auto nestedSpan = Text::Make(blob3);

  auto fill3 = MakeFillStyle(Color::Green());
  innerGroup->setElements({nestedSpan, fill3});
  outerGroup->setElements({innerGroup});

  vectorLayer->setContents({group1, group2, outerGroup});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextEdgeCases"));
}

/**
 * Test Text with Repeater modifier.
 */
TGFX_TEST(VectorLayerTest, TextWithRepeater) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 386, 218);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 24.0f);

  // Text with Repeater
  auto group = VectorGroup::Make();
  group->setPosition({50, 68});

  auto blob = TextBlob::MakeFrom("ABC", font);
  auto textSpan = Text::Make(blob);

  auto repeater = Repeater::Make();
  repeater->setCopies(5);
  repeater->setPosition({60, 25});
  repeater->setStartAlpha(1.0f);
  repeater->setEndAlpha(0.3f);

  auto fill = MakeFillStyle(Color::Blue());
  group->setElements({textSpan, fill, repeater});

  vectorLayer->setContents({group});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextWithRepeater"));
}

/**
 * Test Text with emoji characters.
 * Emoji are rendered as images, not paths, so they should display correctly with fill.
 * When path modifiers (TrimPath, MergePath, RoundCorner) are applied, emoji will be lost
 * since they don't have path outlines.
 */
TGFX_TEST(VectorLayerTest, TextEmoji) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 372, 318);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto textTypeface = GetTestTypeface();
  auto emojiTypeface = GetEmojiTypeface();
  if (textTypeface == nullptr || emojiTypeface == nullptr) {
    return;
  }

  Font textFont(textTypeface, 32.0f);
  Font emojiFont(emojiTypeface, 32.0f);

  // Group 1: Mixed text and emoji with fill
  auto group1 = VectorGroup::Make();
  group1->setPosition({50, 80});

  auto blob1 = TextBlob::MakeFrom("Hello ", textFont);
  auto textSpan1 = Text::Make(blob1);

  auto emojiBlob1 = TextBlob::MakeFrom("🎨🌈", emojiFont);
  auto emojiSpan1 = Text::Make(emojiBlob1);
  emojiSpan1->setPosition({85, 0});

  auto blob1b = TextBlob::MakeFrom(" World", textFont);
  auto textSpan1b = Text::Make(blob1b);
  textSpan1b->setPosition({165, 0});

  auto fill1 = MakeFillStyle(Color::Black());
  group1->setElements({textSpan1, emojiSpan1, textSpan1b, fill1});

  // Group 2: Emoji with stroke (emoji won't show stroke, but text will)
  auto group2 = VectorGroup::Make();
  group2->setPosition({50, 150});

  auto blob2 = TextBlob::MakeFrom("Stroke: ", textFont);
  auto textSpan2 = Text::Make(blob2);

  auto emojiBlob2 = TextBlob::MakeFrom("🚀🎭", emojiFont);
  auto emojiSpan2 = Text::Make(emojiBlob2);
  emojiSpan2->setPosition({114, 0});

  auto stroke2 = MakeStrokeStyle(Color::Blue(), 1.0f);
  auto fill2 = MakeFillStyle(Color::Red());
  group2->setElements({textSpan2, emojiSpan2, fill2, stroke2});

  // Group 3: Emoji with TrimPath (emoji will be lost, only text path remains)
  auto group3 = VectorGroup::Make();
  group3->setPosition({50, 200});

  auto blob3 = TextBlob::MakeFrom("Trim: ", textFont);
  auto textSpan3 = Text::Make(blob3);

  auto emojiBlob3 = TextBlob::MakeFrom("🎪🎉", emojiFont);
  auto emojiSpan3 = Text::Make(emojiBlob3);
  emojiSpan3->setPosition({86, 0});

  auto trim3 = TrimPath::Make();
  trim3->setStart(0.0f);
  trim3->setEnd(0.6f);

  auto stroke3 = MakeStrokeStyle(Color::Green(), 2.0f);
  group3->setElements({textSpan3, emojiSpan3, trim3, stroke3});

  // Group 4: Pure emoji row
  auto group4 = VectorGroup::Make();
  group4->setPosition({50, 260});

  auto emojiBlob4 = TextBlob::MakeFrom("😀🤩🥳🎊🎁", emojiFont);
  auto emojiSpan4 = Text::Make(emojiBlob4);

  auto fill4 = MakeFillStyle(Color::Black());
  group4->setElements({emojiSpan4, fill4});

  vectorLayer->setContents({group1, group2, group3, group4});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextEmoji"));
}

/**
 * Test comprehensive rich text demonstrating various text styles in a coherent paragraph:
 * gradient title, bold/italic, subscript/superscript, strikethrough, underline, inline image.
 */
TGFX_TEST(VectorLayerTest, RichText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 842, 318);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  auto emojiTypeface = GetEmojiTypeface();
  if (typeface == nullptr) {
    return;
  }

  Font titleFont(typeface, 64);
  titleFont.setFauxBold(true);
  Font normalFont(typeface, 44);
  Font subscriptFont(typeface, 28);
  Font boldFont(typeface, 44);
  boldFont.setFauxBold(true);
  Font italicFont(typeface, 44);
  italicFont.setFauxItalic(true);

  auto inlineImage = MakeImage("resources/assets/tgfx.png");
  ASSERT_TRUE(inlineImage != nullptr);

  // === Row 1: [image] "TGFX Rich Text Demo" ===
  auto imageRect = Rectangle::Make();
  imageRect->setPosition({82, 82});
  imageRect->setSize({64, 64});

  SamplingOptions nearestSampling(FilterMode::Nearest, MipmapMode::None);
  auto imagePattern =
      ImagePattern::Make(inlineImage, TileMode::Clamp, TileMode::Clamp, nearestSampling);
  imagePattern->setScaleMode(ScaleMode::None);
  Matrix imageMatrix = Matrix::MakeScale(0.125f);
  imageMatrix.postTranslate(50, 50);
  imagePattern->setMatrix(imageMatrix);
  auto imageFill = FillStyle::Make(imagePattern);

  auto imageGroup = VectorGroup::Make();
  imageGroup->setElements({imageRect, imageFill});

  auto row1 = VectorGroup::Make();
  row1->setPosition({127, 107});

  auto tgfxSpan = Text::Make(TextBlob::MakeFrom("TGFX", titleFont));

  auto titleGradient = Gradient::MakeLinear(
      {0, 0}, {155, 0}, {Color::FromRGBA(255, 0, 0, 255), Color::FromRGBA(0, 0, 255, 255)});
  titleGradient->setFitsToGeometry(false);
  auto tgfxFill = FillStyle::Make(titleGradient);
  auto tgfxGroup = VectorGroup::Make();
  tgfxGroup->setElements({tgfxSpan, tgfxFill});

  auto demoSpan = Text::Make(TextBlob::MakeFrom(" Rich Text Demo", titleFont));
  demoSpan->setPosition({155, 0});
  auto blackFill = MakeFillStyle(Color::Black());
  auto demoGroup = VectorGroup::Make();
  demoGroup->setElements({demoSpan, blackFill});

  row1->setElements({tgfxGroup, demoGroup});

  // === Row 2: "Supports bold italic 描边 and E=mc²" ===
  auto row2 = VectorGroup::Make();
  row2->setPosition({50, 183});

  // "Supports " - black
  auto supportsSpan = Text::Make(TextBlob::MakeFrom("Supports ", normalFont));

  // "bold" - blue
  auto boldSpan = Text::Make(TextBlob::MakeFrom("bold", boldFont));
  boldSpan->setPosition({199, 0});

  auto blueFill = MakeFillStyle(Color::Blue());
  auto boldGroup = VectorGroup::Make();
  boldGroup->setElements({boldSpan, blueFill});

  // "italic" - red
  auto italicSpan = Text::Make(TextBlob::MakeFrom("italic", italicFont));
  italicSpan->setPosition({303, 0});

  auto redFill = MakeFillStyle(Color::Red());
  auto italicGroup = VectorGroup::Make();
  italicGroup->setElements({italicSpan, redFill});

  // "描边" - black fill + green stroke
  auto strokeSpan = Text::Make(TextBlob::MakeFrom("描边", normalFont));
  strokeSpan->setPosition({414, 0});

  auto greenStroke = MakeStrokeStyle(Color::Green(), 2.0f);
  auto strokeGroup = VectorGroup::Make();
  strokeGroup->setElements({strokeSpan, blackFill, greenStroke});

  // " and E=mc" - black
  auto andSpan = Text::Make(TextBlob::MakeFrom(" and E=mc", normalFont));
  andSpan->setPosition({502, 0});

  // "2" superscript - black
  auto superscriptSpan = Text::Make(TextBlob::MakeFrom("2", subscriptFont));
  superscriptSpan->setPosition({714, -16});

  row2->setElements(
      {supportsSpan, andSpan, superscriptSpan, blackFill, boldGroup, italicGroup, strokeGroup});

  // === Row 3: "Visit tgfx.org for more information ℹ️" ===
  auto row3 = VectorGroup::Make();
  row3->setPosition({50, 250});

  // "Visit " - black
  auto visitSpan = Text::Make(TextBlob::MakeFrom("Visit ", normalFont));

  // "tgfx.org" - blue link with underline
  auto linkSpan = Text::Make(TextBlob::MakeFrom("tgfx.org", normalFont));
  linkSpan->setPosition({97, 0});

  auto underline = Rectangle::Make();
  underline->setPosition({177, 16});
  underline->setSize({159, 3});

  auto linkGroup = VectorGroup::Make();
  linkGroup->setElements({linkSpan, underline, blueFill});

  // " for more information " - black
  auto infoSpan = Text::Make(TextBlob::MakeFrom(" for more information ", normalFont));
  infoSpan->setPosition({256, 0});

  // emoji
  std::shared_ptr<Text> emojiSpan = nullptr;
  if (emojiTypeface != nullptr) {
    Font emojiFont(emojiTypeface, 32);
    emojiSpan = Text::Make(TextBlob::MakeFrom("\u2139", emojiFont));
    emojiSpan->setPosition({702, -3});
  }

  if (emojiSpan) {
    row3->setElements({visitSpan, infoSpan, emojiSpan, blackFill, linkGroup});
  } else {
    row3->setElements({visitSpan, infoSpan, blackFill, linkGroup});
  }

  vectorLayer->setContents({imageGroup, row1, row2, row3});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/RichText"));
}

// ==================== ColorSource Tests ====================

/**
 * Test SolidColor: creation, color changes, and setColor.
 */
TGFX_TEST(VectorLayerTest, SolidColor) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 480, 200);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Test default color (black)
  auto solidDefault = SolidColor::Make();
  EXPECT_EQ(solidDefault->color(), Color::Black());

  // Test specific color
  auto solidRed = SolidColor::Make(Color::Red());
  EXPECT_EQ(solidRed->color(), Color::Red());

  // Test setColor
  solidRed->setColor(Color::Green());
  EXPECT_EQ(solidRed->color(), Color::Green());
  solidRed->setColor(Color::Red());

  // Group 1: Default SolidColor (black)
  auto group1 = VectorGroup::Make();
  auto rect1 = Rectangle::Make();
  rect1->setPosition({100, 100});
  rect1->setSize({100, 100});
  auto fill1 = FillStyle::Make(solidDefault);
  group1->setElements({rect1, fill1});

  // Group 2: SolidColor with specific color
  auto group2 = VectorGroup::Make();
  auto rect2 = Rectangle::Make();
  rect2->setPosition({240, 100});
  rect2->setSize({100, 100});
  auto fill2 = FillStyle::Make(solidRed);
  group2->setElements({rect2, fill2});

  // Group 3: SolidColor with alpha
  auto group3 = VectorGroup::Make();
  auto rect3 = Rectangle::Make();
  rect3->setPosition({380, 100});
  rect3->setSize({100, 100});
  auto fill3 = FillStyle::Make(SolidColor::Make(Color::FromRGBA(0, 0, 255, 128)));
  group3->setElements({rect3, fill3});

  vectorLayer->setContents({group1, group2, group3});
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/SolidColor"));
}

/**
 * Test all gradient types: Linear, Radial, Conic, Diamond with property setters.
 */
TGFX_TEST(VectorLayerTest, Gradient) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 670, 440);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  std::vector<Color> colors = {Color::Red(), Color::FromRGBA(255, 255, 0, 255), Color::Green(),
                               Color::Blue()};

  // Row 1 (fitsToGeometry default true): four gradient types each mapped to their own rect.
  // Linear gradient
  auto group1 = VectorGroup::Make();
  auto rect1 = Rectangle::Make();
  rect1->setPosition({110, 110});
  rect1->setSize({120, 120});
  auto linear = Gradient::MakeLinear({0, 0.5f}, {1, 0.5f}, colors);
  EXPECT_EQ(linear->type(), GradientType::Linear);
  EXPECT_EQ(linear->fitsToGeometry(), true);
  EXPECT_EQ(linear->startPoint(), Point::Make(0.0f, 0.5f));
  EXPECT_EQ(linear->endPoint(), Point::Make(1.0f, 0.5f));
  linear->setStartPoint({0, 0.5f});
  linear->setEndPoint({1, 0.5f});
  auto fill1 = FillStyle::Make(linear);
  group1->setElements({rect1, fill1});

  // Radial gradient
  auto group2 = VectorGroup::Make();
  auto rect2 = Rectangle::Make();
  rect2->setPosition({260, 110});
  rect2->setSize({120, 120});
  auto radial = Gradient::MakeRadial({0.5f, 0.5f}, 0.71f, colors);
  EXPECT_EQ(radial->type(), GradientType::Radial);
  EXPECT_EQ(radial->center(), Point::Make(0.5f, 0.5f));
  EXPECT_EQ(radial->radius(), 0.71f);
  radial->setCenter({0.5f, 0.5f});
  radial->setRadius(0.71f);
  auto fill2 = FillStyle::Make(radial);
  group2->setElements({rect2, fill2});

  // Conic gradient
  auto group3 = VectorGroup::Make();
  auto rect3 = Rectangle::Make();
  rect3->setPosition({410, 110});
  rect3->setSize({120, 120});
  auto conic = Gradient::MakeConic({0.5f, 0.5f}, 0, 360, colors);
  EXPECT_EQ(conic->type(), GradientType::Conic);
  EXPECT_EQ(conic->center(), Point::Make(0.5f, 0.5f));
  EXPECT_EQ(conic->startAngle(), 0.0f);
  EXPECT_EQ(conic->endAngle(), 360.0f);
  conic->setCenter({0.5f, 0.5f});
  conic->setStartAngle(0.0f);
  conic->setEndAngle(360.0f);
  auto fill3 = FillStyle::Make(conic);
  group3->setElements({rect3, fill3});

  // Diamond gradient
  auto group4 = VectorGroup::Make();
  auto rect4 = Rectangle::Make();
  rect4->setPosition({560, 110});
  rect4->setSize({120, 120});
  auto diamond = Gradient::MakeDiamond({0.5f, 0.5f}, 0.71f, colors);
  EXPECT_EQ(diamond->type(), GradientType::Diamond);
  EXPECT_EQ(diamond->center(), Point::Make(0.5f, 0.5f));
  EXPECT_EQ(diamond->radius(), 0.71f);
  diamond->setCenter({0.5f, 0.5f});
  diamond->setRadius(0.71f);
  auto fill4 = FillStyle::Make(diamond);
  group4->setElements({rect4, fill4});

  // Test colors and positions
  EXPECT_EQ(linear->colors().size(), 4u);
  linear->setColors(colors);
  linear->setPositions({0.0f, 0.33f, 0.66f, 1.0f});
  EXPECT_EQ(linear->positions().size(), 4u);

  std::vector<Color> compareColors = {Color::Red(), Color::FromRGBA(255, 255, 0, 255),
                                      Color::Blue()};
  const float rowRectSize = 80.0f;
  const float rowGap = 30.0f;
  const float rowTotalWidth = rowRectSize * 3.0f + rowGap * 2.0f;
  const float rowStartX = (670.0f - rowTotalWidth) * 0.5f;
  const std::array<float, 3> rowCenters = {rowStartX + rowRectSize * 0.5f,
                                           rowStartX + rowRectSize * 1.5f + rowGap,
                                           rowStartX + rowRectSize * 2.5f + rowGap * 2.0f};

  // Row 2 (fitsToGeometry=true): three contiguous rectangles share one gradient definition; each
  // rectangle maps the same 0-1 gradient independently, so all three rectangles look identical.
  auto relativeCompare = Gradient::MakeLinear({0, 0.5f}, {1, 0.5f}, compareColors);
  EXPECT_EQ(relativeCompare->fitsToGeometry(), true);
  auto group5 = VectorGroup::Make();
  auto rect5 = Rectangle::Make();
  rect5->setPosition({rowCenters[0], 240});
  rect5->setSize({rowRectSize, rowRectSize});
  group5->setElements({rect5, FillStyle::Make(relativeCompare)});

  auto group6 = VectorGroup::Make();
  auto rect6 = Rectangle::Make();
  rect6->setPosition({rowCenters[1], 240});
  rect6->setSize({rowRectSize, rowRectSize});
  group6->setElements({rect6, FillStyle::Make(relativeCompare)});

  auto group7 = VectorGroup::Make();
  auto rect7 = Rectangle::Make();
  rect7->setPosition({rowCenters[2], 240});
  rect7->setSize({rowRectSize, rowRectSize});
  group7->setElements({rect7, FillStyle::Make(relativeCompare)});

  // Row 3 (fitsToGeometry=false): three separated rectangles share one gradient anchored to the
  // layer origin; the gradient spans from the left edge of the first rectangle to the right edge
  // of the last rectangle, so the endpoints are pinned at the outer rectangles.
  auto absoluteCompare =
      Gradient::MakeLinear({rowCenters[0] - rowRectSize * 0.5f, 0},
                           {rowCenters[2] + rowRectSize * 0.5f, 0}, compareColors);
  absoluteCompare->setFitsToGeometry(false);
  EXPECT_EQ(absoluteCompare->fitsToGeometry(), false);
  auto group8 = VectorGroup::Make();
  auto rect8 = Rectangle::Make();
  rect8->setPosition({rowCenters[0], 350});
  rect8->setSize({rowRectSize, rowRectSize});
  group8->setElements({rect8, FillStyle::Make(absoluteCompare)});

  auto group9 = VectorGroup::Make();
  auto rect9 = Rectangle::Make();
  rect9->setPosition({rowCenters[1], 350});
  rect9->setSize({rowRectSize, rowRectSize});
  group9->setElements({rect9, FillStyle::Make(absoluteCompare)});

  auto group10 = VectorGroup::Make();
  auto rect10 = Rectangle::Make();
  rect10->setPosition({rowCenters[2], 350});
  rect10->setSize({rowRectSize, rowRectSize});
  group10->setElements({rect10, FillStyle::Make(absoluteCompare)});

  vectorLayer->setContents(
      {group1, group2, group3, group4, group5, group6, group7, group8, group9, group10});
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/Gradient"));
}

/**
 * Test Gradient edge cases: empty colors, single color, matrix transformation.
 */
TGFX_TEST(VectorLayerTest, GradientEdgeCases) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 481, 202);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Empty colors (invisible fill, with stroke to show rect bounds)
  auto group1 = VectorGroup::Make();
  auto rect1 = Rectangle::Make();
  rect1->setPosition({101, 101});
  rect1->setSize({100, 100});
  auto emptyGradient = Gradient::MakeLinear({0, 0.5f}, {1, 0.5f}, {});
  EXPECT_TRUE(emptyGradient->colors().empty());
  auto fill1 = FillStyle::Make(emptyGradient);
  auto stroke1 = MakeStrokeStyle(Color::FromRGBA(128, 128, 128, 255), 2.0f);
  group1->setElements({rect1, fill1, stroke1});

  // Group 2: Single color
  auto group2 = VectorGroup::Make();
  auto rect2 = Rectangle::Make();
  rect2->setPosition({241, 101});
  rect2->setSize({100, 100});
  auto singleGradient = Gradient::MakeLinear({0, 0.5f}, {1, 0.5f}, {Color::Red()});
  EXPECT_EQ(singleGradient->colors().size(), 1u);
  auto fill2 = FillStyle::Make(singleGradient);
  group2->setElements({rect2, fill2});

  // Group 3: With rotation matrix (gradient rotated 45 degrees around center)
  auto group3 = VectorGroup::Make();
  auto rect3 = Rectangle::Make();
  rect3->setPosition({381, 101});
  rect3->setSize({100, 100});
  // Create a gradient from top-left to bottom-right of the rect
  auto matrixGradient = Gradient::MakeLinear({0, 0}, {1, 1}, {Color::Red(), Color::Blue()});
  auto fill3 = FillStyle::Make(matrixGradient);
  group3->setElements({rect3, fill3});

  vectorLayer->setContents({group1, group2, group3});
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/GradientEdgeCases"));
}

/**
 * Test ImagePattern: tile modes, Relative/Absolute contiguous rows, and null image.
 */
TGFX_TEST(VectorLayerTest, ImagePattern) {
  // Test null image returns nullptr
  auto nullPattern = ImagePattern::Make(nullptr);
  EXPECT_EQ(nullPattern, nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 480, 440);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);
  auto image2 = MakeImage("resources/assets/tgfx.png");
  ASSERT_TRUE(image2 != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Row 1 (ScaleMode::None): three tile modes anchored to the layer origin.
  // Group 1: Clamp tile mode - rect larger than image to show edge clamping
  auto group1 = VectorGroup::Make();
  auto rect1 = Rectangle::Make();
  rect1->setPosition({100, 100});
  rect1->setSize({100, 100});  // Rect is 100x100, larger than 50x50 image
  auto pattern1 = ImagePattern::Make(image, TileMode::Clamp, TileMode::Clamp);
  pattern1->setScaleMode(ScaleMode::None);
  ASSERT_TRUE(pattern1 != nullptr);
  EXPECT_EQ(pattern1->image(), image);
  EXPECT_EQ(pattern1->tileModeX(), TileMode::Clamp);
  EXPECT_EQ(pattern1->tileModeY(), TileMode::Clamp);
  auto scale1 = 50.0f / static_cast<float>(image->width());
  Matrix matrix1 = Matrix::MakeScale(scale1);
  matrix1.postTranslate(75, 75);
  pattern1->setMatrix(matrix1);
  auto fill1 = FillStyle::Make(pattern1);
  group1->setElements({rect1, fill1});

  // Group 2: Repeat tile mode - small scale to show tiling
  auto group2 = VectorGroup::Make();
  auto rect2 = Rectangle::Make();
  rect2->setPosition({240, 100});
  rect2->setSize({100, 100});
  auto pattern2 = ImagePattern::Make(image2, TileMode::Repeat, TileMode::Repeat);
  pattern2->setScaleMode(ScaleMode::None);
  Matrix matrix2 = Matrix::MakeScale(0.05f);
  matrix2.postTranslate(190, 50);
  pattern2->setMatrix(matrix2);
  auto fill2 = FillStyle::Make(pattern2);
  group2->setElements({rect2, fill2});

  // Group 3: Mirror tile mode with rotation
  auto group3 = VectorGroup::Make();
  auto rect3 = Rectangle::Make();
  rect3->setPosition({380, 100});
  rect3->setSize({100, 100});
  auto pattern3 = ImagePattern::Make(image2, TileMode::Mirror, TileMode::Mirror);
  pattern3->setScaleMode(ScaleMode::None);
  Matrix matrix3 = Matrix::MakeScale(0.05f);
  matrix3.postRotate(30.0f, 12.8f, 12.8f);
  matrix3.postTranslate(330, 50);
  pattern3->setMatrix(matrix3);
  EXPECT_EQ(pattern3->matrix(), matrix3);
  auto fill3 = FillStyle::Make(pattern3);
  group3->setElements({rect3, fill3});

  const float rowRectSize = 80.0f;
  const float rowGap = 30.0f;
  const float rowTotalWidth = rowRectSize * 3.0f + rowGap * 2.0f;
  const float rowStartX = (480.0f - rowTotalWidth) * 0.5f;
  const std::array<float, 3> rowCenters = {rowStartX + rowRectSize * 0.5f,
                                           rowStartX + rowRectSize * 1.5f + rowGap,
                                           rowStartX + rowRectSize * 2.5f + rowGap * 2.0f};

  // Row 2 (default ScaleMode::LetterBox): three separated rectangles share one ImagePattern; each
  // rectangle maps the same image independently, so all three rectangles look identical.
  auto relativePattern = ImagePattern::Make(image);
  EXPECT_EQ(relativePattern->scaleMode(), ScaleMode::LetterBox);
  std::vector<std::shared_ptr<VectorElement>> contents = {group1, group2, group3};
  for (float cx : rowCenters) {
    auto rectGroup = VectorGroup::Make();
    auto rect = Rectangle::Make();
    rect->setPosition({cx, 240});
    rect->setSize({rowRectSize, rowRectSize});
    rectGroup->setElements({rect, FillStyle::Make(relativePattern)});
    contents.push_back(rectGroup);
  }

  // Row 3 (ScaleMode::None): three separated rectangles share one image pattern anchored to
  // the layer origin. The image is drawn at its native resolution, so each rectangle reveals a
  // different region of the same underlying image as if viewing one picture through three
  // windows. This mirrors how Gradient row 3 spans an absolute gradient across the layer.
  auto windowPattern = ImagePattern::Make(image);
  windowPattern->setScaleMode(ScaleMode::None);
  for (float cx : rowCenters) {
    auto rectGroup = VectorGroup::Make();
    auto rect = Rectangle::Make();
    rect->setPosition({cx, 350});
    rect->setSize({rowRectSize, rowRectSize});
    rectGroup->setElements({rect, FillStyle::Make(windowPattern)});
    contents.push_back(rectGroup);
  }

  vectorLayer->setContents(contents);
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ImagePattern"));
}

/**
 * Test ImagePattern runtime mutation: setImage, setTileModeX, setTileModeY, setSamplingOptions.
 * Renders the initial pattern, then mutates each property and re-renders to verify the changes
 * take effect on the next draw.
 */
TGFX_TEST(VectorLayerTest, ImagePatternMutation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 240, 120);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);
  auto image2 = MakeImage("resources/assets/tgfx.png");
  ASSERT_TRUE(image2 != nullptr);

  auto rect = Rectangle::Make();
  rect->setPosition({60, 60});
  rect->setSize({80, 80});
  auto pattern = ImagePattern::Make(image, TileMode::Clamp, TileMode::Clamp);
  ASSERT_TRUE(pattern != nullptr);
  pattern->setScaleMode(ScaleMode::None);
  auto scale = 80.0f / static_cast<float>(image->width());
  Matrix matrix = Matrix::MakeScale(scale);
  pattern->setMatrix(matrix);
  auto fill = FillStyle::Make(pattern);
  auto group = VectorGroup::Make();
  group->setElements({rect, fill});
  auto vectorLayer = VectorLayer::Make();
  vectorLayer->setContents({group});

  auto displayList = std::make_unique<DisplayList>();
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ImagePatternMutation_Initial"));

  // setImage swaps the image; the rendered pattern changes.
  pattern->setImage(image2);
  scale = 80.0f / static_cast<float>(image2->width());
  pattern->setMatrix(Matrix::MakeScale(scale));
  canvas->clear(Color::White());
  displayList->render(surface.get());
  EXPECT_EQ(pattern->image(), image2);
  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ImagePatternMutation_SetImage"));

  // setTileModeX / setTileModeY change tiling.
  pattern->setTileModeX(TileMode::Repeat);
  pattern->setTileModeY(TileMode::Mirror);
  canvas->clear(Color::White());
  displayList->render(surface.get());
  EXPECT_EQ(pattern->tileModeX(), TileMode::Repeat);
  EXPECT_EQ(pattern->tileModeY(), TileMode::Mirror);
  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ImagePatternMutation_SetTileMode"));

  // setSamplingOptions changes filtering.
  pattern->setSamplingOptions(SamplingOptions(FilterMode::Nearest));
  canvas->clear(Color::White());
  displayList->render(surface.get());
  EXPECT_EQ(pattern->samplingOptions().minFilterMode, FilterMode::Nearest);
  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ImagePatternMutation_SetSampling"));
}

/**
 * Test ImagePattern ScaleMode values (Stretch, LetterBox, Zoom, None) with visible borders and
 * labels. Each ScaleMode is rendered in its own rectangle. The trailing None rectangle also
 * carries a user matrix (rotate 30 degrees and scale 0.5x) to demonstrate that the pattern's
 * matrix only takes effect under ScaleMode::None.
 */
TGFX_TEST(VectorLayerTest, ImagePatternScaleMode) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 720, 490);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font labelFont(typeface, 20.0f);

  auto displayList = std::make_unique<DisplayList>();

  struct ModeEntry {
    ScaleMode mode;
    const char* label;
  };
  const ModeEntry entries[] = {
      {ScaleMode::Stretch, "Stretch"},
      {ScaleMode::LetterBox, "LetterBox"},
      {ScaleMode::Zoom, "Zoom"},
      {ScaleMode::None, "None"},
  };
  const float rectWidth = 160.0f;
  const float rectHeight = 120.0f;
  const float gap = 16.0f;
  const float totalWidth = rectWidth * 4.0f + gap * 3.0f;
  const float startX = (720.0f - totalWidth) * 0.5f;
  const float row1CenterY = 110.0f;
  const float row1LabelY = 205.0f;
  const float row2CenterY = 340.0f;
  const float row2LabelY = 435.0f;
  const Color borderColor = Color::FromRGBA(96, 96, 96, 255);
  const float borderWidth = 1.0f;

  // Row 1: image with each ScaleMode and no user matrix, showing how the default fit places the
  // original image into the rect. Each cell is an independent VectorLayer whose origin is aligned
  // with the cell's top-left corner.
  auto row1LabelLayer = VectorLayer::Make();
  std::vector<std::shared_ptr<VectorElement>> row1Labels;
  for (size_t i = 0; i < 4; ++i) {
    const float centerX = startX + rectWidth * 0.5f + (rectWidth + gap) * static_cast<float>(i);

    auto cellLayer = VectorLayer::Make();
    cellLayer->setMatrix(
        Matrix::MakeTrans(centerX - rectWidth * 0.5f, row1CenterY - rectHeight * 0.5f));
    auto cellGroup = VectorGroup::Make();
    auto rect = Rectangle::Make();
    rect->setPosition({rectWidth * 0.5f, rectHeight * 0.5f});
    rect->setSize({rectWidth, rectHeight});
    auto pattern = ImagePattern::Make(image);
    EXPECT_EQ(pattern->scaleMode(), ScaleMode::LetterBox);
    pattern->setScaleMode(entries[i].mode);
    EXPECT_EQ(pattern->scaleMode(), entries[i].mode);
    auto border = MakeStrokeStyle(borderColor, borderWidth);
    cellGroup->setElements({rect, FillStyle::Make(pattern), border});
    cellLayer->setContents({cellGroup});
    displayList->root()->addChild(cellLayer);

    auto labelGroup = VectorGroup::Make();
    auto blob = TextBlob::MakeFrom(entries[i].label, labelFont);
    auto text = Text::Make(blob);
    auto labelBounds = blob->getTightBounds();
    text->setPosition({centerX - labelBounds.width() * 0.5f - labelBounds.left, row1LabelY});
    labelGroup->setElements({text, MakeFillStyle(Color::Black())});
    row1Labels.push_back(labelGroup);
  }
  row1LabelLayer->setContents(row1Labels);
  displayList->root()->addChild(row1LabelLayer);

  // Row 2: apply the same user matrix (scale so the longest edge equals 1.5x the rect's longest
  // edge, then rotate 30 degrees around the image-local origin) to every cell, so only the
  // ScaleMode's fit behavior varies across the row. Each cell is an independent VectorLayer
  // whose origin is aligned with the cell's top-left corner.
  float imageMaxEdge =
      std::max(static_cast<float>(image->width()), static_cast<float>(image->height()));
  float rectMaxEdge = std::max(rectWidth, rectHeight);
  float userScale = rectMaxEdge * 1.5f / imageMaxEdge;
  Matrix userMatrix = Matrix::MakeScale(userScale, userScale);
  userMatrix.postRotate(30.0f);
  auto row2LabelLayer = VectorLayer::Make();
  std::vector<std::shared_ptr<VectorElement>> row2Labels;
  for (size_t i = 0; i < 4; ++i) {
    const float centerX = startX + rectWidth * 0.5f + (rectWidth + gap) * static_cast<float>(i);

    auto cellLayer = VectorLayer::Make();
    cellLayer->setMatrix(
        Matrix::MakeTrans(centerX - rectWidth * 0.5f, row2CenterY - rectHeight * 0.5f));
    auto cellGroup = VectorGroup::Make();
    auto rect = Rectangle::Make();
    rect->setPosition({rectWidth * 0.5f, rectHeight * 0.5f});
    rect->setSize({rectWidth, rectHeight});
    auto pattern = ImagePattern::Make(image);
    pattern->setMatrix(userMatrix);
    pattern->setScaleMode(entries[i].mode);
    auto border = MakeStrokeStyle(borderColor, borderWidth);
    cellGroup->setElements({rect, FillStyle::Make(pattern), border});
    cellLayer->setContents({cellGroup});
    displayList->root()->addChild(cellLayer);

    auto labelGroup = VectorGroup::Make();
    auto blob = TextBlob::MakeFrom(entries[i].label, labelFont);
    auto text = Text::Make(blob);
    auto labelBounds = blob->getTightBounds();
    text->setPosition({centerX - labelBounds.width() * 0.5f - labelBounds.left, row2LabelY});
    labelGroup->setElements({text, MakeFillStyle(Color::Black())});
    row2Labels.push_back(labelGroup);
  }
  row2LabelLayer->setContents(row2Labels);
  displayList->root()->addChild(row2LabelLayer);

  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ImagePatternScaleMode"));
}

/**
 * Test ColorSource with stroke style and shared ColorSource.
 */
TGFX_TEST(VectorLayerTest, ColorSourceAdvanced) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 484, 208);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: SolidColor stroke
  auto group1 = VectorGroup::Make();
  auto rect1 = Rectangle::Make();
  rect1->setPosition({104, 104});
  rect1->setSize({100, 100});
  auto stroke1 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  stroke1->setStrokeWidth(8.0f);
  group1->setElements({rect1, stroke1});

  // Group 2: Gradient stroke
  auto group2 = VectorGroup::Make();
  auto rect2 = Rectangle::Make();
  rect2->setPosition({244, 104});
  rect2->setSize({100, 100});
  auto strokeGradient = Gradient::MakeLinear({0, 0}, {1, 1}, {Color::Blue(), Color::Green()});
  auto stroke2 = StrokeStyle::Make(strokeGradient);
  stroke2->setStrokeWidth(8.0f);
  group2->setElements({rect2, stroke2});

  // Group 3: Shared ColorSource (two shapes share the same gradient)
  auto sharedGradient = Gradient::MakeRadial(
      {0.5f, 0.5f}, 0.7f, {Color::FromRGBA(255, 255, 0, 255), Color::FromRGBA(255, 0, 255, 255)});
  auto group3 = VectorGroup::Make();
  auto rect3 = Rectangle::Make();
  rect3->setPosition({384, 104});
  rect3->setSize({100, 100});
  auto fill3 = FillStyle::Make(sharedGradient);
  group3->setElements({rect3, fill3});

  vectorLayer->setContents({group1, group2, group3});
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  // Modify shared gradient and re-render
  sharedGradient->setColors({Color::Green(), Color::Blue()});
  canvas->clear(Color::White());
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ColorSourceAdvanced"));
}

/**
 * Test ImagePattern fill on bold text.
 */
TGFX_TEST(VectorLayerTest, ImagePatternText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 334, 177);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }

  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Create bold text filled with image pattern
  Font font(typeface, 96.0f);
  font.setFauxBold(true);
  auto textSpan = Text::Make(TextBlob::MakeFrom("TGFX", font));
  textSpan->setPosition({50, 126});

  auto pattern = ImagePattern::Make(image, TileMode::Clamp, TileMode::Clamp);
  pattern->setScaleMode(ScaleMode::None);
  Matrix matrix = Matrix::MakeScale(0.5f);
  matrix.postTranslate(-180, -80);
  pattern->setMatrix(matrix);
  auto fill = FillStyle::Make(pattern);

  vectorLayer->setContents({textSpan, fill});
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/ImagePatternText"));
}

/**
 * Test TextPath with various configurations:
 * Column 1 (left): Basic TextPath options
 * - Alignment: Left, Center, Right
 * - perpendicular: true and false
 * - reversed: true
 * - firstMargin/lastMargin with Justify
 *
 * Column 2 (right): TextPath matrix override behavior
 * - Two consecutive TextPaths (second overrides first)
 * - Group transform before TextPath (TextPath overrides group transform)
 * - Group transform after TextPath (group transform applies after TextPath)
 */
TGFX_TEST(VectorLayerTest, TextPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 1105, 961);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 24);

  // Create a curved path
  Path curvePath = {};
  curvePath.moveTo(0, 0);
  curvePath.cubicTo(100, -120, 300, 120, 400, 0);

  // ==================== Column 1: Basic TextPath options ====================

  // Group 1: Start alignment, perpendicular to path
  auto group1 = VectorGroup::Make();
  group1->setPosition({98, 143});

  auto textSpan1 = Text::Make(TextBlob::MakeFrom("Start Aligned", font));

  auto textPath1 = TextPath::Make();
  textPath1->setPath(curvePath);
  textPath1->setPerpendicular(true);

  auto fill1 = MakeFillStyle(Color::Blue());
  group1->setElements({textSpan1, textPath1, fill1});

  // Group 2: Center alignment using firstMargin
  auto group2 = VectorGroup::Make();
  group2->setPosition({98, 243});

  auto textBlob2 = TextBlob::MakeFrom("Center Aligned", font);
  auto textSpan2 = Text::Make(textBlob2);

  auto textPath2 = TextPath::Make();
  textPath2->setPath(curvePath);
  textPath2->setPerpendicular(true);
  // Center text on path using firstMargin
  auto textWidth2 = textBlob2->getTightBounds().width();
  auto pathLength2 = PathMeasure::MakeFrom(curvePath)->getLength();
  textPath2->setFirstMargin(std::round((pathLength2 - textWidth2) / 2));

  auto fill2 = MakeFillStyle(Color::Red());
  group2->setElements({textSpan2, textPath2, fill2});

  // Group 3: Not perpendicular to path (text stays upright)
  auto group3 = VectorGroup::Make();
  group3->setPosition({98, 343});

  auto textSpan3 = Text::Make(TextBlob::MakeFrom("Not Perpendicular", font));

  auto textPath3 = TextPath::Make();
  textPath3->setPath(curvePath);
  textPath3->setPerpendicular(false);

  auto fill3 = MakeFillStyle(Color{1.0f, 0.5f, 0.0f, 1.0f});  // Orange
  group3->setElements({textSpan3, textPath3, fill3});

  // Group 4: Reversed path direction
  auto group4 = VectorGroup::Make();
  group4->setPosition({98, 443});

  auto textSpan4 = Text::Make(TextBlob::MakeFrom("Reversed Path", font));

  auto textPath4 = TextPath::Make();
  textPath4->setPath(curvePath);
  textPath4->setPerpendicular(true);
  textPath4->setReversed(true);

  auto fill4 = MakeFillStyle(Color{0.5f, 0.0f, 0.5f, 1.0f});  // Purple
  group4->setElements({textSpan4, textPath4, fill4});

  // Group 5: Force alignment without margins
  auto group5 = VectorGroup::Make();
  group5->setPosition({98, 543});

  auto textSpan5 = Text::Make(TextBlob::MakeFrom("Force Alignment", font));

  auto textPath5 = TextPath::Make();
  textPath5->setPath(curvePath);
  textPath5->setForceAlignment(true);
  textPath5->setPerpendicular(true);

  auto fill5 = MakeFillStyle(Color{0.0f, 0.5f, 0.5f, 1.0f});  // Teal
  group5->setElements({textSpan5, textPath5, fill5});

  // Group 6: Force alignment with margins
  auto group6 = VectorGroup::Make();
  group6->setPosition({98, 643});

  auto textSpan6 = Text::Make(TextBlob::MakeFrom("Force+Margin", font));

  auto textPath6 = TextPath::Make();
  textPath6->setPath(curvePath);
  textPath6->setFirstMargin(60);
  textPath6->setLastMargin(-60);
  textPath6->setForceAlignment(true);
  textPath6->setPerpendicular(true);

  auto fill6 = MakeFillStyle(Color{0.8f, 0.2f, 0.2f, 1.0f});  // Dark red
  group6->setElements({textSpan6, textPath6, fill6});

  // ==================== Column 2: TextPath advanced tests ====================

  // Create a larger curved path for testing TextPath override
  Path largerCurvePath = {};
  largerCurvePath.moveTo(0, 0);
  largerCurvePath.cubicTo(100, -200, 300, 200, 400, 0);  // More extreme curve

  // Group 7: Two consecutive TextPaths - second applies on top of first
  auto group7 = VectorGroup::Make();
  group7->setPosition({588, 193});

  auto textSpan7 = Text::Make(TextBlob::MakeFrom("Second Override", font));

  auto textPathFirst = TextPath::Make();
  textPathFirst->setPath(curvePath);
  textPathFirst->setPerpendicular(true);

  auto textPathSecond = TextPath::Make();
  textPathSecond->setPath(largerCurvePath);
  textPathSecond->setPerpendicular(true);

  auto fill7 = MakeFillStyle(Color::Blue());
  group7->setElements({textSpan7, textPathFirst, textPathSecond, fill7});

  // Group 8: Inner group transform overridden by TextPath
  auto group8 = VectorGroup::Make();
  group8->setPosition({588, 293});

  auto innerGroup8 = VectorGroup::Make();
  innerGroup8->setScale({1.5f, 0.8f});

  auto textSpan8 = Text::Make(TextBlob::MakeFrom("Group Override", font));

  innerGroup8->setElements({textSpan8});

  auto textPath8 = TextPath::Make();
  textPath8->setPath(curvePath);
  textPath8->setPerpendicular(true);

  auto fill8 = MakeFillStyle(Color::Red());
  group8->setElements({innerGroup8, textPath8, fill8});

  // Group 9: Path extension - text extends beyond path boundaries
  // Uses short path with long text to test path extension at both ends
  Path shortPath = {};
  shortPath.moveTo(140, 0);
  shortPath.cubicTo(180, -60, 240, 60, 280, 0);

  auto group9 = VectorGroup::Make();
  group9->setPosition({588, 413});

  auto textSpan9 = Text::Make(TextBlob::MakeFrom("Path Extension Test", font));

  auto textPath9 = TextPath::Make();
  textPath9->setPath(shortPath);
  textPath9->setPerpendicular(true);

  auto fill9 = MakeFillStyle(Color::Green());
  group9->setElements({textSpan9, textPath9, fill9});

  // Group 10: Closed path with text wrapping around
  Path closedPath = {};
  closedPath.moveTo(200, -40);
  closedPath.cubicTo(300, -40, 300, 40, 200, 40);
  closedPath.cubicTo(100, 40, 100, -40, 200, -40);
  closedPath.close();

  auto group10 = VectorGroup::Make();
  group10->setPosition({588, 513});

  auto textSpan10 = Text::Make(TextBlob::MakeFrom("Closed Path Text Wrap", font));

  auto textPath10 = TextPath::Make();
  textPath10->setPath(closedPath);
  textPath10->setFirstMargin(-80.0f);  // Negative margin to wrap around the closed path
  textPath10->setPerpendicular(true);

  auto fill10 = MakeFillStyle(Color{0.5f, 0.0f, 0.5f, 1.0f});  // Purple
  group10->setElements({textSpan10, textPath10, fill10});

  // Group 11: Multiple Text elements with nested transforms
  auto group11 = VectorGroup::Make();
  group11->setPosition({448, 633});

  auto middleGroup11 = VectorGroup::Make();
  middleGroup11->setScale({1.3f, 1.3f});

  auto innerGroup11 = VectorGroup::Make();
  innerGroup11->setPosition({0, 8});
  innerGroup11->setSkew(-20.0f);

  // Multiple Text elements - should maintain relative positions along path
  auto textBlob11a = TextBlob::MakeFrom("Multi", font);
  auto textSpan11a = Text::Make(textBlob11a);

  auto textBlob11b = TextBlob::MakeFrom("Spans", font);
  auto textSpan11b = Text::Make(textBlob11b);
  auto spaceWidth = font.getAdvance(font.getGlyphID(' '), false);
  textSpan11b->setPosition({std::round(textBlob11a->getTightBounds().right + spaceWidth), 0});

  auto textPath11 = TextPath::Make();
  textPath11->setPath(curvePath);
  textPath11->setPerpendicular(true);
  auto textWidth11 = std::round(textBlob11a->getTightBounds().right + spaceWidth) +
                     textBlob11b->getTightBounds().width();
  auto pathLength11 = PathMeasure::MakeFrom(curvePath)->getLength();
  auto centerOffset11 = std::round((pathLength11 - textWidth11) / 2);
  textSpan11a->setPosition({centerOffset11 + 40, 5});
  textSpan11b->setPosition(
      {centerOffset11 + 40 + std::round(textBlob11a->getTightBounds().right + spaceWidth), 5});

  auto fill11 = MakeFillStyle(Color{0.0f, 0.5f, 0.5f, 1.0f});  // Teal
  innerGroup11->setElements({textSpan11a, textSpan11b, textPath11, fill11});
  middleGroup11->setElements({innerGroup11});

  auto rotationGroup11 = VectorGroup::Make();
  rotationGroup11->setAnchor({350, 104});
  rotationGroup11->setPosition({350, 104});
  rotationGroup11->setRotation(15.0f);

  rotationGroup11->setElements({middleGroup11});
  group11->setElements({rotationGroup11});

  // ==================== Row 6: Edge cases and special text layout ====================

  // Group 12: Negative spacing - firstMargin exceeds pathLength + lastMargin
  auto group12 = VectorGroup::Make();
  group12->setPosition({98, 743});

  auto textSpan12 = Text::Make(TextBlob::MakeFrom("Negative Spacing", font));

  auto textPath12 = TextPath::Make();
  textPath12->setPath(curvePath);
  textPath12->setFirstMargin(400);  // Exceeds path end
  textPath12->setLastMargin(-350);  // Path length ~380, so 400 > 380 + (-350) = 30
  textPath12->setForceAlignment(true);
  textPath12->setPerpendicular(true);

  auto fill12 = MakeFillStyle(Color{0.2f, 0.2f, 0.8f, 1.0f});  // Dark blue
  group12->setElements({textSpan12, textPath12, fill12});

  // Group 13: Multi-line text with line spacing preserved, centered on path
  auto group13 = VectorGroup::Make();
  group13->setPosition({98, 843});

  auto textBlob13a = TextBlob::MakeFrom("Multiple", font);
  auto textSpan13a = Text::Make(textBlob13a);
  auto textBlob13b = TextBlob::MakeFrom("Text Lines", font);
  auto textSpan13b = Text::Make(textBlob13b);
  float lineSpacing13 = 29;
  auto centerOffset13 = std::round(
      (textBlob13b->getTightBounds().width() - textBlob13a->getTightBounds().width()) / 2);
  textSpan13a->setPosition({centerOffset13, 0});
  textSpan13b->setPosition({0, lineSpacing13});

  auto innerGroup13 = VectorGroup::Make();
  innerGroup13->setElements({textSpan13a, textSpan13b});

  auto textPath13 = TextPath::Make();
  textPath13->setPath(curvePath);
  textPath13->setPerpendicular(true);
  auto textWidth13 =
      std::max(textBlob13a->getTightBounds().width(), textBlob13b->getTightBounds().width());
  auto pathLength13 = PathMeasure::MakeFrom(curvePath)->getLength();
  textPath13->setFirstMargin(std::round((pathLength13 - textWidth13) / 2));

  auto fill13 = MakeFillStyle(Color::Green());
  group13->setElements({innerGroup13, textPath13, fill13});

  // Group 14: Vertical text with 90° rotation (Latin rotated, CJK upright)
  auto group14 = VectorGroup::Make();
  group14->setPosition({588, 843});

  std::string verticalText = "Vertical 文本";
  std::vector<std::shared_ptr<Text>> textSpans14 = {};
  auto fontMetrics = font.getMetrics();
  auto centerOffset = std::round((fontMetrics.capHeight + fontMetrics.xHeight) / 4);
  float currentY = 0.0f;

  const char* textPtr = verticalText.c_str();
  const char* textEnd = textPtr + verticalText.size();
  while (textPtr < textEnd) {
    auto unichar = UTF::NextUTF8(&textPtr, textEnd);
    if (unichar < 0) {
      break;
    }
    auto glyphID = font.getGlyphID(unichar);
    bool isCJK = unichar >= 0x4E00 && unichar <= 0x9FFF;
    if (isCJK) {
      auto verticalOffset = font.getVerticalOffset(glyphID);
      auto verticalAdvance = font.getAdvance(glyphID, true);
      TextBlobBuilder builder;
      auto buffer = builder.allocRun(font, 1, verticalOffset.x, verticalOffset.y);
      buffer.glyphs[0] = glyphID;
      auto textBlob = builder.build();
      if (textBlob != nullptr) {
        auto span = Text::Make(textBlob);
        span->setPosition({centerOffset, currentY});
        textSpans14.push_back(span);
      }
      currentY += verticalAdvance;
    } else {
      float horizontalAdvance = font.getAdvance(glyphID, false);
      TextBlobBuilder builder;
      auto buffer = builder.allocRunRSXform(font, 1);
      buffer.glyphs[0] = glyphID;
      auto* xform = reinterpret_cast<RSXform*>(buffer.positions);
      xform[0] = RSXform::Make(0, 1, 0, 0);
      auto textBlob = builder.build();
      if (textBlob != nullptr) {
        auto span = Text::Make(textBlob, {{0, -centerOffset}});
        span->setPosition({0, currentY});
        textSpans14.push_back(span);
      }
      currentY += horizontalAdvance;
    }
  }

  std::vector<std::shared_ptr<VectorElement>> elements14 = {};
  for (const auto& span : textSpans14) {
    elements14.push_back(span);
  }
  auto innerGroup14 = VectorGroup::Make();
  innerGroup14->setElements(elements14);

  auto textPath14 = TextPath::Make();
  textPath14->setPath(curvePath);
  textPath14->setPerpendicular(true);
  textPath14->setBaselineAngle(90.0f);
  textPath14->setBaselineOrigin({9, 0});

  auto fill14 = MakeFillStyle(Color{0.5f, 0.0f, 0.5f, 1.0f});  // Purple
  group14->setElements({innerGroup14, textPath14, fill14});

  // Group 15: Reversed path with force alignment
  auto group15 = VectorGroup::Make();
  group15->setPosition({588, 743});

  auto textSpan15 = Text::Make(TextBlob::MakeFrom("Reversed+Force", font));

  auto textPath15 = TextPath::Make();
  textPath15->setPath(curvePath);
  textPath15->setReversed(true);
  textPath15->setForceAlignment(true);
  textPath15->setPerpendicular(true);

  auto fill15 = MakeFillStyle(Color{0.6f, 0.4f, 0.0f, 1.0f});  // Brown
  group15->setElements({textSpan15, textPath15, fill15});

  vectorLayer->setContents({group1, group2, group3, group4, group5, group6, group7, group8, group9,
                            group10, group11, group12, group13, group14, group15});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  // Draw helper paths after rendering
  Paint pathPaint = {};
  pathPaint.setStyle(PaintStyle::Stroke);
  pathPaint.setStrokeWidth(1);
  pathPaint.setAlpha(0.3f);

  // Column 1 helper paths
  std::vector<std::pair<float, Color>> pathPositions1 = {
      {143.f, Color::Blue()},
      {243.f, Color::Red()},
      {343.f, Color{1.0f, 0.5f, 0.0f, 1.0f}},  // Orange
      {443.f, Color{0.5f, 0.0f, 0.5f, 1.0f}},  // Purple
      {543.f, Color{0.0f, 0.5f, 0.5f, 1.0f}},  // Teal (Force Alignment)
      {643.f, Color{0.8f, 0.2f, 0.2f, 1.0f}},  // Dark red (Force+Margin)
      {743.f, Color{0.2f, 0.2f, 0.8f, 1.0f}},  // Dark blue (Negative Spacing)
      {843.f, Color::Green()},                 // Multi-line centered
  };

  for (const auto& [y, color] : pathPositions1) {
    canvas->save();
    canvas->translate(98, y);
    pathPaint.setColor(color);
    canvas->drawPath(curvePath, pathPaint);
    canvas->restore();
  }

  // Column 2 helper paths
  // Row 1 (group7): Two TextPaths
  canvas->save();
  canvas->translate(588, 193);
  pathPaint.setColor(Color{0.8f, 0.8f, 0.8f, 1.0f});  // Gray for first path
  canvas->drawPath(curvePath, pathPaint);
  canvas->restore();

  canvas->save();
  canvas->translate(588, 193);
  pathPaint.setColor(Color::Blue());
  canvas->drawPath(largerCurvePath, pathPaint);
  canvas->restore();

  // Row 2 (group8): Group Transform
  canvas->save();
  canvas->translate(588, 293);
  pathPaint.setColor(Color::Red());
  canvas->drawPath(curvePath, pathPaint);
  canvas->restore();

  // Row 3 (group9): Path Extension
  canvas->save();
  canvas->translate(588, 413);
  pathPaint.setColor(Color::Green());
  canvas->drawPath(shortPath, pathPaint);
  canvas->restore();

  // Row 4 (group10): Closed Path
  canvas->save();
  canvas->translate(588, 513);
  pathPaint.setColor(Color{0.5f, 0.0f, 0.5f, 1.0f});
  canvas->drawPath(closedPath, pathPaint);
  canvas->restore();

  // Row 5 (group11): Deep Nested
  canvas->save();
  canvas->translate(588, 653);
  pathPaint.setColor(Color{0.0f, 0.5f, 0.5f, 1.0f});
  canvas->drawPath(curvePath, pathPaint);
  canvas->restore();

  // Row 6 (group15): Reversed+Force
  canvas->save();
  canvas->translate(588, 743);
  pathPaint.setColor(Color{0.6f, 0.4f, 0.0f, 1.0f});
  canvas->drawPath(curvePath, pathPaint);
  canvas->restore();

  // Row 7 (group14): Vertical text
  canvas->save();
  canvas->translate(588, 843);
  pathPaint.setColor(Color{0.5f, 0.0f, 0.5f, 1.0f});
  canvas->drawPath(curvePath, pathPaint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextPath"));
}

/**
 * Test combinations of TextPath (text modifier) and TrimPath (path modifier):
 * - Row 1: TextPath then TrimPath - text is laid out along path first, then trimmed as shapes
 * - Row 2: TrimPath then TextPath - TrimPath converts text to shapes and trims them,
 *          TextPath finds no text to layout (already converted)
 */
TGFX_TEST(VectorLayerTest, TextPathWithTrimPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 518, 460);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 32);
  font.setFauxBold(true);

  Path curvePath = {};
  curvePath.moveTo(0, 0);
  curvePath.cubicTo(100, -120, 300, 120, 400, 0);

  // Group 1: TextPath then TrimPath
  // Text is first laid out along the path (glyphs positioned on curve),
  // then TrimPath trims each glyph shape (Separate mode)
  auto group1 = VectorGroup::Make();
  group1->setPosition({68, 170});

  auto textSpan1 = Text::Make(TextBlob::MakeFrom("TextPath+TrimPath", font));

  auto textPath1 = TextPath::Make();
  textPath1->setPath(curvePath);
  textPath1->setPerpendicular(true);

  auto trim1 = TrimPath::Make();
  trim1->setStart(0.0f);
  trim1->setEnd(0.95f);
  trim1->setTrimType(TrimPathType::Separate);

  auto fill1 = MakeFillStyle(Color::Blue());
  group1->setElements({textSpan1, textPath1, trim1, fill1});

  // Group 2: TrimPath then TextPath
  // TrimPath runs first, converts text to shapes (at original position) and trims from 5% to 100%.
  // TextPath then runs but finds no text to layout (already converted to shapes by TrimPath).
  // Result: text is trimmed at original position, not laid out along path.
  auto group2 = VectorGroup::Make();
  group2->setPosition({68, 290});

  auto textSpan2 = Text::Make(TextBlob::MakeFrom("TrimPath+TextPath", font));
  textSpan2->setPosition({110, -20});

  auto trim2 = TrimPath::Make();
  trim2->setStart(0.05f);
  trim2->setEnd(1.0f);
  trim2->setTrimType(TrimPathType::Separate);

  auto textPath2 = TextPath::Make();
  textPath2->setPath(curvePath);
  textPath2->setPerpendicular(true);

  auto fill2 = MakeFillStyle(Color::Red());
  group2->setElements({textSpan2, trim2, textPath2, fill2});

  vectorLayer->setContents({group1, group2});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  // Draw helper paths
  Paint pathPaint = {};
  pathPaint.setStyle(PaintStyle::Stroke);
  pathPaint.setStrokeWidth(1.0f);

  canvas->save();
  canvas->translate(68, 170);
  pathPaint.setColor(Color{0.7f, 0.7f, 1.0f, 1.0f});
  canvas->drawPath(curvePath, pathPaint);
  canvas->restore();

  canvas->save();
  canvas->translate(68, 290);
  pathPaint.setColor(Color{1.0f, 0.7f, 0.7f, 1.0f});
  canvas->drawPath(curvePath, pathPaint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextPathWithTrimPath"));
}

// ==================== TextModifier and TextSelector Tests ====================

/**
 * Test TextModifier and RangeSelector functionality in a grid layout:
 * Column 1: Transform properties (Position, Scale, Rotation, Alpha, Skew, AnchorPoint)
 * Column 2: Style overrides (FillColor, StrokeColor, StrokeWidth, Fill+Stroke, MultiSpan, MultiMod)
 * Column 3: Shape comparison (Square, RampUp, RampDown, Triangle, Round, Smooth)
 * Column 4: RangeSelector properties (EaseIn, EaseOut, EaseBoth, Unit, NegOffset, Reversed)
 * Column 5: Edge cases (Random, Empty, StartEnd, SubFirst)
 */
TGFX_TEST(VectorLayerTest, TextModifier) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 1100, 520);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 28);
  Font boldFont(typeface, 28);
  boldFont.setFauxBold(true);

  std::vector<std::shared_ptr<VectorGroup>> groups = {};

  // ==================== Column 1: Transform properties ====================
  float col1X = 50;
  float rowHeight = 75;

  // Row 1: Position
  auto group1 = VectorGroup::Make();
  group1->setPosition({col1X, 86});
  auto textSpan1 = Text::Make(TextBlob::MakeFrom("Position", font));
  auto selector1 = std::make_shared<RangeSelector>();
  selector1->setShape(SelectorShape::RampUp);
  auto modifier1 = TextModifier::Make();
  modifier1->setSelectors({selector1});
  modifier1->setPosition({0, -20});
  group1->setElements({textSpan1, modifier1, MakeFillStyle(Color::Blue())});
  groups.push_back(group1);

  // Row 2: Scale (non-uniform)
  auto group2 = VectorGroup::Make();
  group2->setPosition({col1X, 86 + rowHeight});
  auto textSpan2 = Text::Make(TextBlob::MakeFrom("Scale", font));
  auto selector2 = std::make_shared<RangeSelector>();
  selector2->setShape(SelectorShape::Triangle);
  auto modifier2 = TextModifier::Make();
  modifier2->setSelectors({selector2});
  modifier2->setScale({2.0f, 0.5f});
  group2->setElements({textSpan2, modifier2, MakeFillStyle(Color::Red())});
  groups.push_back(group2);

  // Row 3: Rotation
  auto group3 = VectorGroup::Make();
  group3->setPosition({col1X, 86 + rowHeight * 2});
  auto textSpan3 = Text::Make(TextBlob::MakeFrom("Rotation", font));
  auto selector3 = std::make_shared<RangeSelector>();
  selector3->setShape(SelectorShape::Square);
  auto modifier3 = TextModifier::Make();
  modifier3->setSelectors({selector3});
  modifier3->setRotation(45);
  group3->setElements({textSpan3, modifier3, MakeFillStyle(Color::Green())});
  groups.push_back(group3);

  // Row 4: Alpha (intermediate value 0.5)
  auto group4 = VectorGroup::Make();
  group4->setPosition({col1X, 86 + rowHeight * 3});
  auto textSpan4 = Text::Make(TextBlob::MakeFrom("Alpha", font));
  auto selector4 = std::make_shared<RangeSelector>();
  selector4->setShape(SelectorShape::RampDown);
  auto modifier4 = TextModifier::Make();
  modifier4->setSelectors({selector4});
  modifier4->setAlpha(0.5f);
  group4->setElements({textSpan4, modifier4, MakeFillStyle(Color::Black())});
  groups.push_back(group4);

  // Row 5: Skew
  auto group5 = VectorGroup::Make();
  group5->setPosition({col1X, 86 + rowHeight * 4});
  auto textSpan5 = Text::Make(TextBlob::MakeFrom("Skew", font));
  auto selector5 = std::make_shared<RangeSelector>();
  selector5->setShape(SelectorShape::Triangle);
  auto modifier5 = TextModifier::Make();
  modifier5->setSelectors({selector5});
  modifier5->setSkew(30);
  modifier5->setSkewAxis(45);
  group5->setElements({textSpan5, modifier5, MakeFillStyle(Color::FromRGBA(128, 0, 128, 255))});
  groups.push_back(group5);

  // Row 6: AnchorPoint
  auto group6 = VectorGroup::Make();
  group6->setPosition({col1X, 86 + rowHeight * 5});
  auto textSpan6 = Text::Make(TextBlob::MakeFrom("AnchorPoint", font));
  auto selector6 = std::make_shared<RangeSelector>();
  selector6->setShape(SelectorShape::RampUp);
  auto modifier6 = TextModifier::Make();
  modifier6->setSelectors({selector6});
  modifier6->setAnchor({0, 15});
  modifier6->setRotation(30);
  group6->setElements({textSpan6, modifier6, MakeFillStyle(Color::FromRGBA(255, 128, 0, 255))});
  groups.push_back(group6);

  // ==================== Column 2: Style overrides ====================
  float col2X = 244;

  // Row 1: FillColor
  auto group7 = VectorGroup::Make();
  group7->setPosition({col2X, 86});
  auto textSpan7 = Text::Make(TextBlob::MakeFrom("FillColor", boldFont));
  auto selector7 = std::make_shared<RangeSelector>();
  selector7->setShape(SelectorShape::RampDown);
  auto modifier7 = TextModifier::Make();
  modifier7->setSelectors({selector7});
  modifier7->setFillColor(Color::Red());
  group7->setElements({textSpan7, modifier7, MakeFillStyle(Color::Blue())});
  groups.push_back(group7);

  // Row 2: StrokeColor
  auto group8 = VectorGroup::Make();
  group8->setPosition({col2X, 86 + rowHeight});
  auto textSpan8 = Text::Make(TextBlob::MakeFrom("StrokeColor", boldFont));
  auto selector8 = std::make_shared<RangeSelector>();
  selector8->setShape(SelectorShape::Triangle);
  auto modifier8 = TextModifier::Make();
  modifier8->setSelectors({selector8});
  modifier8->setStrokeColor(Color::Red());
  group8->setElements({textSpan8, modifier8, MakeStrokeStyle(Color::Blue(), 2)});
  groups.push_back(group8);

  // Row 3: StrokeWidth
  auto group9 = VectorGroup::Make();
  group9->setPosition({col2X, 86 + rowHeight * 2});
  auto textSpan9 = Text::Make(TextBlob::MakeFrom("StrokeWidth", boldFont));
  auto selector9 = std::make_shared<RangeSelector>();
  selector9->setShape(SelectorShape::RampUp);
  auto modifier9 = TextModifier::Make();
  modifier9->setSelectors({selector9});
  modifier9->setStrokeWidth(6.f);
  group9->setElements({textSpan9, modifier9, MakeStrokeStyle(Color::Green(), 1)});
  groups.push_back(group9);

  // Row 4: Fill+Stroke
  auto group10 = VectorGroup::Make();
  group10->setPosition({col2X, 86 + rowHeight * 3});
  auto textSpan10 = Text::Make(TextBlob::MakeFrom("Fill+Stroke", boldFont));
  auto selector10 = std::make_shared<RangeSelector>();
  selector10->setShape(SelectorShape::RampUp);
  auto modifier10 = TextModifier::Make();
  modifier10->setSelectors({selector10});
  modifier10->setFillColor(Color::Red());
  modifier10->setStrokeColor(Color::Green());
  group10->setElements({textSpan10, modifier10, MakeFillStyle(Color::Blue()),
                        MakeStrokeStyle(Color(0.5f, 0.5f, 0.5f), 2)});
  groups.push_back(group10);

  // Row 5: MultiSpan
  auto group11 = VectorGroup::Make();
  group11->setPosition({col2X, 86 + rowHeight * 4});
  auto textSpanA = Text::Make(TextBlob::MakeFrom("AB", font));
  auto textSpanB = Text::Make(TextBlob::MakeFrom("CD", font));
  textSpanB->setPosition({55, 0});
  auto textSpanC = Text::Make(TextBlob::MakeFrom("EF", font));
  textSpanC->setPosition({110, 0});
  auto selector11 = std::make_shared<RangeSelector>();
  selector11->setShape(SelectorShape::RampUp);
  auto modifier11 = TextModifier::Make();
  modifier11->setSelectors({selector11});
  modifier11->setPosition({0, -20});
  modifier11->setFillColor(Color::Red());
  group11->setElements({textSpanA, textSpanB, textSpanC, modifier11, MakeFillStyle(Color::Blue())});
  groups.push_back(group11);

  // Row 6: Multiple Modifiers stacking
  auto group12 = VectorGroup::Make();
  group12->setPosition({col2X, 86 + rowHeight * 5});
  auto textSpan12 = Text::Make(TextBlob::MakeFrom("MultiMod", font));
  auto selectorA = std::make_shared<RangeSelector>();
  selectorA->setStart(0.0f);
  selectorA->setEnd(0.5f);
  auto modifierA = TextModifier::Make();
  modifierA->setSelectors({selectorA});
  modifierA->setPosition({0, -10});
  auto selectorB = std::make_shared<RangeSelector>();
  selectorB->setStart(0.5f);
  selectorB->setEnd(1.0f);
  auto modifierB = TextModifier::Make();
  modifierB->setSelectors({selectorB});
  modifierB->setRotation(15);
  group12->setElements(
      {textSpan12, modifierA, modifierB, MakeFillStyle(Color::FromRGBA(128, 0, 128, 255))});
  groups.push_back(group12);

  // ==================== Column 3: Shape comparison ====================
  float col3X = 470;
  std::vector<std::pair<SelectorShape, std::string>> shapes = {
      {SelectorShape::Square, "Square"},     {SelectorShape::RampUp, "RampUp"},
      {SelectorShape::RampDown, "RampDown"}, {SelectorShape::Triangle, "Triangle"},
      {SelectorShape::Round, "Round"},       {SelectorShape::Smooth, "Smooth"}};

  for (size_t i = 0; i < shapes.size(); i++) {
    auto group = VectorGroup::Make();
    group->setPosition({col3X, 86 + rowHeight * static_cast<float>(i)});
    auto textSpan = Text::Make(TextBlob::MakeFrom(shapes[i].second, font));
    auto selector = std::make_shared<RangeSelector>();
    selector->setShape(shapes[i].first);
    auto modifier = TextModifier::Make();
    modifier->setSelectors({selector});
    modifier->setPosition({0, -15});
    group->setElements({textSpan, modifier, MakeFillStyle(Color::Blue())});
    groups.push_back(group);
  }

  // ==================== Column 4: RangeSelector properties ====================
  float col4X = 680;

  // Row 1: EaseIn (Triangle + EaseIn)
  auto groupEL = VectorGroup::Make();
  groupEL->setPosition({col4X, 86});
  auto textSpanEL = Text::Make(TextBlob::MakeFrom("EaseIn", font));
  auto selectorEL = std::make_shared<RangeSelector>();
  selectorEL->setShape(SelectorShape::Triangle);
  selectorEL->setEaseIn(0.8f);
  auto modifierEL = TextModifier::Make();
  modifierEL->setSelectors({selectorEL});
  modifierEL->setPosition({0, -15});
  groupEL->setElements({textSpanEL, modifierEL, MakeFillStyle(Color::Blue())});
  groups.push_back(groupEL);

  // Row 2: EaseOut (Triangle + EaseOut)
  auto groupEH = VectorGroup::Make();
  groupEH->setPosition({col4X, 86 + rowHeight});
  auto textSpanEH = Text::Make(TextBlob::MakeFrom("EaseOut", font));
  auto selectorEH = std::make_shared<RangeSelector>();
  selectorEH->setShape(SelectorShape::Triangle);
  selectorEH->setEaseOut(0.8f);
  auto modifierEH = TextModifier::Make();
  modifierEH->setSelectors({selectorEH});
  modifierEH->setPosition({0, -15});
  groupEH->setElements({textSpanEH, modifierEH, MakeFillStyle(Color::Red())});
  groups.push_back(groupEH);

  // Row 3: EaseBoth (Triangle + EaseOut + EaseIn)
  auto groupEB = VectorGroup::Make();
  groupEB->setPosition({col4X, 86 + rowHeight * 2});
  auto textSpanEB = Text::Make(TextBlob::MakeFrom("EaseBoth", font));
  auto selectorEB = std::make_shared<RangeSelector>();
  selectorEB->setShape(SelectorShape::Triangle);
  selectorEB->setEaseOut(0.6f);
  selectorEB->setEaseIn(0.6f);
  auto modifierEB = TextModifier::Make();
  modifierEB->setSelectors({selectorEB});
  modifierEB->setPosition({0, -15});
  groupEB->setElements({textSpanEB, modifierEB, MakeFillStyle(Color::Green())});
  groups.push_back(groupEB);

  // Row 4: Unit (Index)
  auto groupUnit = VectorGroup::Make();
  groupUnit->setPosition({col4X, 86 + rowHeight * 3});
  auto textSpanUnit = Text::Make(TextBlob::MakeFrom("ABCDEFGH", font));
  auto selectorUnit = std::make_shared<RangeSelector>();
  selectorUnit->setUnit(SelectorUnit::Index);
  selectorUnit->setStart(2);
  selectorUnit->setEnd(6);
  auto modifierUnit = TextModifier::Make();
  modifierUnit->setSelectors({selectorUnit});
  modifierUnit->setFillColor(Color::Red());
  groupUnit->setElements({textSpanUnit, modifierUnit, MakeFillStyle(Color::Blue())});
  groups.push_back(groupUnit);

  // Row 5: Negative Offset
  auto groupOff = VectorGroup::Make();
  groupOff->setPosition({col4X, 86 + rowHeight * 4});
  auto textSpanOff = Text::Make(TextBlob::MakeFrom("NegOffset", font));
  auto selectorOff = std::make_shared<RangeSelector>();
  selectorOff->setStart(0.5f);
  selectorOff->setEnd(1.0f);
  selectorOff->setOffset(-0.3f);
  auto modifierOff = TextModifier::Make();
  modifierOff->setSelectors({selectorOff});
  modifierOff->setFillColor(Color::Green());
  groupOff->setElements({textSpanOff, modifierOff, MakeFillStyle(Color::Blue())});
  groups.push_back(groupOff);

  // Row 6: Reversed (Start > End)
  auto groupRev = VectorGroup::Make();
  groupRev->setPosition({col4X, 86 + rowHeight * 5});
  auto textSpanRev = Text::Make(TextBlob::MakeFrom("Reversed", font));
  auto selectorRev = std::make_shared<RangeSelector>();
  selectorRev->setStart(0.7f);
  selectorRev->setEnd(0.3f);
  auto modifierRev = TextModifier::Make();
  modifierRev->setSelectors({selectorRev});
  modifierRev->setFillColor(Color::FromRGBA(255, 128, 0, 255));
  groupRev->setElements({textSpanRev, modifierRev, MakeFillStyle(Color::Blue())});
  groups.push_back(groupRev);

  // ==================== Column 5: Edge cases ====================
  float col5X = 910;

  // Row 1: Random
  auto groupRnd = VectorGroup::Make();
  groupRnd->setPosition({col5X, 86});
  auto textSpanRnd = Text::Make(TextBlob::MakeFrom("Random", font));
  auto selectorRnd = std::make_shared<RangeSelector>();
  selectorRnd->setShape(SelectorShape::RampUp);
  selectorRnd->setRandomOrder(true);
  selectorRnd->setRandomSeed(12345);
  auto modifierRnd = TextModifier::Make();
  modifierRnd->setSelectors({selectorRnd});
  modifierRnd->setPosition({0, -12});
  groupRnd->setElements(
      {textSpanRnd, modifierRnd, MakeFillStyle(Color::FromRGBA(128, 0, 128, 255))});
  groups.push_back(groupRnd);

  // Row 2: Empty selector
  auto groupEmpty = VectorGroup::Make();
  groupEmpty->setPosition({col5X, 86 + rowHeight});
  auto textSpanEmpty = Text::Make(TextBlob::MakeFrom("Empty", font));
  auto modifierEmpty = TextModifier::Make();
  modifierEmpty->setPosition({0, -10});
  groupEmpty->setElements({textSpanEmpty, modifierEmpty, MakeFillStyle(Color::Black())});
  groups.push_back(groupEmpty);

  // Row 3: Start == End boundary
  auto groupSE = VectorGroup::Make();
  groupSE->setPosition({col5X, 86 + rowHeight * 2});
  auto textSpanSE = Text::Make(TextBlob::MakeFrom("StartEnd", font));
  auto selectorSE = std::make_shared<RangeSelector>();
  selectorSE->setStart(0.5f);
  selectorSE->setEnd(0.5f);
  auto modifierSE = TextModifier::Make();
  modifierSE->setSelectors({selectorSE});
  modifierSE->setFillColor(Color::Red());
  groupSE->setElements({textSpanSE, modifierSE, MakeFillStyle(Color::Black())});
  groups.push_back(groupSE);

  // Row 4: First selector uses Subtract mode
  auto groupSub = VectorGroup::Make();
  groupSub->setPosition({col5X, 86 + rowHeight * 3});
  auto textSpanSub = Text::Make(TextBlob::MakeFrom("SubFirst", font));
  auto selectorSub = std::make_shared<RangeSelector>();
  selectorSub->setMode(SelectorMode::Subtract);
  selectorSub->setShape(SelectorShape::Triangle);
  auto modifierSub = TextModifier::Make();
  modifierSub->setSelectors({selectorSub});
  modifierSub->setPosition({0, -15});
  groupSub->setElements(
      {textSpanSub, modifierSub, MakeFillStyle(Color::FromRGBA(255, 128, 0, 255))});
  groups.push_back(groupSub);

  std::vector<std::shared_ptr<VectorElement>> contents = {};
  for (const auto& group : groups) {
    contents.push_back(group);
  }
  vectorLayer->setContents(contents);

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextModifier"));
}

/**
 * Test TextSelector base class properties:
 * Column 1: SelectorMode (Add, Subtract, Intersect, Min, Max, Difference)
 * Column 2: Weight variations (1.0, 0.5, 0.0, -0.5, 1.5) + Edge cases (ThreeSels)
 */
TGFX_TEST(VectorLayerTest, TextSelector) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 435, 460);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 22);

  std::vector<std::shared_ptr<VectorGroup>> groups = {};
  float rowHeight = 65;
  float col1X = 50;
  float col2X = 270;

  // Helper to create a baseline indicator line
  auto makeBaseline = [](float width) {
    auto group = VectorGroup::Make();
    Path linePath = {};
    linePath.moveTo(0, 0);
    linePath.lineTo(width, 0);
    auto shapePath = ShapePath::Make();
    shapePath->setPath(linePath);
    auto stroke = StrokeStyle::Make(SolidColor::Make(Color{0.8f, 0.8f, 0.8f}));
    group->setElements({shapePath, stroke});
    return group;
  };

  // ==================== Column 1: Modes with two overlapping selectors ====================
  std::vector<std::pair<SelectorMode, std::string>> modes = {
      {SelectorMode::Add, "Add-Mode"},        {SelectorMode::Subtract, "Subtract"},
      {SelectorMode::Intersect, "Intersect"}, {SelectorMode::Min, "Min-Mode"},
      {SelectorMode::Max, "Max-Mode"},        {SelectorMode::Difference, "Difference"}};

  for (size_t i = 0; i < modes.size(); i++) {
    float y = 84 + rowHeight * static_cast<float>(i);

    // Baseline reference line
    auto baseline = makeBaseline(105);
    baseline->setPosition({col1X, y});
    groups.push_back(baseline);

    auto group = VectorGroup::Make();
    group->setPosition({col1X, y});
    auto textSpan = Text::Make(TextBlob::MakeFrom(modes[i].second, font));

    // Each string has 8-10 chars
    // Selector1: first 60% with Square shape, weight=0.6
    auto selector1 = std::make_shared<RangeSelector>();
    selector1->setShape(SelectorShape::Square);
    selector1->setStart(0.0f);
    selector1->setEnd(0.6f);
    selector1->setWeight(0.6f);

    // Selector2: last 60% with Square shape, weight=0.4, overlapping 20% in middle
    auto selector2 = std::make_shared<RangeSelector>();
    selector2->setShape(SelectorShape::Square);
    selector2->setStart(0.4f);
    selector2->setEnd(1.0f);
    selector2->setWeight(0.4f);
    selector2->setMode(modes[i].first);

    auto modifier = TextModifier::Make();
    modifier->setSelectors({selector1, selector2});
    modifier->setPosition({0, -20});

    group->setElements({textSpan, modifier, MakeFillStyle(Color::Blue())});
    groups.push_back(group);
  }

  // ==================== Column 2: Weight variations ====================
  std::vector<std::pair<float, std::string>> weights = {{1.0f, "Weight 1.0"},
                                                        {0.5f, "Weight 0.5"},
                                                        {0.0f, "Weight 0.0"},
                                                        {-0.5f, "Weight -0.5"},
                                                        {1.5f, "Weight 1.5"}};

  for (size_t i = 0; i < weights.size(); i++) {
    float y = 84 + rowHeight * static_cast<float>(i);

    // Baseline reference line
    auto baseline = makeBaseline(130);
    baseline->setPosition({col2X, y});
    groups.push_back(baseline);

    auto group = VectorGroup::Make();
    group->setPosition({col2X, y});
    auto textSpan = Text::Make(TextBlob::MakeFrom(weights[i].second, font));

    auto selector = std::make_shared<RangeSelector>();
    selector->setShape(SelectorShape::Triangle);
    selector->setWeight(weights[i].first);

    auto modifier = TextModifier::Make();
    modifier->setSelectors({selector});
    modifier->setPosition({0, -20});

    group->setElements({textSpan, modifier, MakeFillStyle(Color::Red())});
    groups.push_back(group);
  }

  // ==================== Column 2 Row 6: Edge cases ====================
  // Row 6: Three selectors combination
  {
    float y = 84 + rowHeight * 5;
    auto baseline = makeBaseline(130);
    baseline->setPosition({col2X, y});
    groups.push_back(baseline);

    auto group = VectorGroup::Make();
    group->setPosition({col2X, y});
    auto textSpan = Text::Make(TextBlob::MakeFrom("ThreeSels", font));

    // Selector1: [0, 0.4], weight=0.5
    auto selector1 = std::make_shared<RangeSelector>();
    selector1->setShape(SelectorShape::Square);
    selector1->setStart(0.0f);
    selector1->setEnd(0.4f);
    selector1->setWeight(0.5f);

    // Selector2: [0.3, 0.7], weight=0.5, Add
    auto selector2 = std::make_shared<RangeSelector>();
    selector2->setShape(SelectorShape::Square);
    selector2->setStart(0.3f);
    selector2->setEnd(0.7f);
    selector2->setWeight(0.5f);
    selector2->setMode(SelectorMode::Add);

    // Selector3: [0.6, 1.0], weight=0.5, Add
    auto selector3 = std::make_shared<RangeSelector>();
    selector3->setShape(SelectorShape::Square);
    selector3->setStart(0.6f);
    selector3->setEnd(1.0f);
    selector3->setWeight(0.5f);
    selector3->setMode(SelectorMode::Add);

    auto modifier = TextModifier::Make();
    modifier->setSelectors({selector1, selector2, selector3});
    modifier->setPosition({0, -20});

    group->setElements({textSpan, modifier, MakeFillStyle(Color::Green())});
    groups.push_back(group);
  }

  std::vector<std::shared_ptr<VectorElement>> contents = {};
  for (const auto& group : groups) {
    contents.push_back(group);
  }
  vectorLayer->setContents(contents);

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextSelector"));
}

/**
 * Test StrokeStyle with strokeAlign property for inside and outside stroke alignment.
 * Tests rectangle, ellipse, text, and dash pattern combinations.
 */
TGFX_TEST(VectorLayerTest, StrokeAlign) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = MakeTypeface("resources/font/NotoSansSC-Regular.otf");
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 60);

  // Reference stroke for comparison (1px black center stroke)
  auto refStroke = StrokeStyle::Make(SolidColor::Make(Color::Black()));

  // Row 1: Rectangle with Center/Inside/Outside stroke
  auto rectGroup1 = VectorGroup::Make();
  auto rect1 = Rectangle::Make();
  rect1->setSize({100, 100});
  auto rectFill1 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto rectStroke1 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  rectStroke1->setStrokeWidth(16);
  rectStroke1->setStrokeAlign(StrokeAlign::Center);
  rectGroup1->setElements({rect1, rectFill1, rectStroke1, refStroke});

  auto rectGroup2 = VectorGroup::Make();
  rectGroup2->setPosition({150, 0});
  auto rect2 = Rectangle::Make();
  rect2->setSize({100, 100});
  auto rectFill2 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto rectStroke2 = StrokeStyle::Make(SolidColor::Make(Color::Green()));
  rectStroke2->setStrokeWidth(16);
  rectStroke2->setStrokeAlign(StrokeAlign::Inside);
  rectGroup2->setElements({rect2, rectFill2, rectStroke2, refStroke});

  auto rectGroup3 = VectorGroup::Make();
  rectGroup3->setPosition({300, 0});
  auto rect3 = Rectangle::Make();
  rect3->setSize({100, 100});
  auto rectFill3 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto rectStroke3 = StrokeStyle::Make(SolidColor::Make(Color::Blue()));
  rectStroke3->setStrokeWidth(16);
  rectStroke3->setStrokeAlign(StrokeAlign::Outside);
  rectGroup3->setElements({rect3, rectFill3, rectStroke3, refStroke});

  // Row 2: Ellipse with Center/Inside/Outside stroke
  auto ellipseGroup1 = VectorGroup::Make();
  ellipseGroup1->setPosition({0, 130});
  auto ellipse1 = Ellipse::Make();
  ellipse1->setSize({100, 70});
  auto ellipseFill1 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto ellipseStroke1 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  ellipseStroke1->setStrokeWidth(12);
  ellipseStroke1->setStrokeAlign(StrokeAlign::Center);
  ellipseGroup1->setElements({ellipse1, ellipseFill1, ellipseStroke1, refStroke});

  auto ellipseGroup2 = VectorGroup::Make();
  ellipseGroup2->setPosition({150, 130});
  auto ellipse2 = Ellipse::Make();
  ellipse2->setSize({100, 70});
  auto ellipseFill2 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto ellipseStroke2 = StrokeStyle::Make(SolidColor::Make(Color::Green()));
  ellipseStroke2->setStrokeWidth(12);
  ellipseStroke2->setStrokeAlign(StrokeAlign::Inside);
  ellipseGroup2->setElements({ellipse2, ellipseFill2, ellipseStroke2, refStroke});

  auto ellipseGroup3 = VectorGroup::Make();
  ellipseGroup3->setPosition({300, 130});
  auto ellipse3 = Ellipse::Make();
  ellipse3->setSize({100, 70});
  auto ellipseFill3 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto ellipseStroke3 = StrokeStyle::Make(SolidColor::Make(Color::Blue()));
  ellipseStroke3->setStrokeWidth(12);
  ellipseStroke3->setStrokeAlign(StrokeAlign::Outside);
  ellipseGroup3->setElements({ellipse3, ellipseFill3, ellipseStroke3, refStroke});

  // Row 3: Text with Center/Inside/Outside stroke
  auto textGroup1 = VectorGroup::Make();
  textGroup1->setPosition({-20, 230});
  auto textSpan1 = Text::Make(TextBlob::MakeFrom("Aa", font));
  auto textFill1 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto textStroke1 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  textStroke1->setStrokeWidth(4);
  textStroke1->setStrokeAlign(StrokeAlign::Center);
  textGroup1->setElements({textSpan1, textFill1, textStroke1, refStroke});

  auto textGroup2 = VectorGroup::Make();
  textGroup2->setPosition({130, 230});
  auto textSpan2 = Text::Make(TextBlob::MakeFrom("Aa", font));
  auto textFill2 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto textStroke2 = StrokeStyle::Make(SolidColor::Make(Color::Green()));
  textStroke2->setStrokeWidth(4);
  textStroke2->setStrokeAlign(StrokeAlign::Inside);
  textGroup2->setElements({textSpan2, textFill2, textStroke2, refStroke});

  auto textGroup3 = VectorGroup::Make();
  textGroup3->setPosition({280, 230});
  auto textSpan3 = Text::Make(TextBlob::MakeFrom("Aa", font));
  auto textFill3 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto textStroke3 = StrokeStyle::Make(SolidColor::Make(Color::Blue()));
  textStroke3->setStrokeWidth(4);
  textStroke3->setStrokeAlign(StrokeAlign::Outside);
  textGroup3->setElements({textSpan3, textFill3, textStroke3, refStroke});

  // Row 4: Rectangle with dash and Center/Inside/Outside stroke
  auto dashGroup1 = VectorGroup::Make();
  dashGroup1->setPosition({0, 310});
  auto dashRect1 = Rectangle::Make();
  dashRect1->setSize({100, 100});
  auto dashFill1 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto dashStroke1 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  dashStroke1->setStrokeWidth(12);
  dashStroke1->setDashes({16, 8});
  dashStroke1->setStrokeAlign(StrokeAlign::Center);
  dashGroup1->setElements({dashRect1, dashFill1, dashStroke1, refStroke});

  auto dashGroup2 = VectorGroup::Make();
  dashGroup2->setPosition({150, 310});
  auto dashRect2 = Rectangle::Make();
  dashRect2->setSize({100, 100});
  auto dashFill2 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto dashStroke2 = StrokeStyle::Make(SolidColor::Make(Color::Green()));
  dashStroke2->setStrokeWidth(12);
  dashStroke2->setDashes({16, 8});
  dashStroke2->setStrokeAlign(StrokeAlign::Inside);
  dashGroup2->setElements({dashRect2, dashFill2, dashStroke2, refStroke});

  auto dashGroup3 = VectorGroup::Make();
  dashGroup3->setPosition({300, 310});
  auto dashRect3 = Rectangle::Make();
  dashRect3->setSize({100, 100});
  auto dashFill3 = MakeFillStyle(Color::FromRGBA(200, 200, 200, 255));
  auto dashStroke3 = StrokeStyle::Make(SolidColor::Make(Color::Blue()));
  dashStroke3->setStrokeWidth(12);
  dashStroke3->setDashes({16, 8});
  dashStroke3->setStrokeAlign(StrokeAlign::Outside);
  dashGroup3->setElements({dashRect3, dashFill3, dashStroke3, refStroke});

  vectorLayer->setContents({rectGroup1, rectGroup2, rectGroup3, ellipseGroup1, ellipseGroup2,
                            ellipseGroup3, textGroup1, textGroup2, textGroup3, dashGroup1,
                            dashGroup2, dashGroup3});

  displayList->root()->addChild(vectorLayer);

  // Get tight bounds and create surface with 50px padding on all sides
  auto bounds = vectorLayer->getBounds(nullptr, true);
  vectorLayer->setMatrix(Matrix::MakeTrans(50 - bounds.left, 50 - bounds.top));
  auto width = static_cast<int>(std::ceil(bounds.width() + 100));
  auto height = static_cast<int>(std::ceil(bounds.height() + 100));

  auto surface = Surface::Make(context, width, height);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/StrokeAlign"));
}

/**
 * Test LayerPlacement: FillStyle and StrokeStyle can be placed in front of or behind children.
 */
TGFX_TEST(VectorLayerTest, LayerPlacement) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  auto container = Layer::Make();

  // Test 1: Fill with Background (default) - child layer should be on top
  auto vectorLayer1 = VectorLayer::Make();
  auto rect1 = Rectangle::Make();
  rect1->setSize({80, 80});
  rect1->setPosition({40, 40});
  auto fill1 = MakeFillStyle(Color::Red());
  // fill1->placement() is Background by default
  vectorLayer1->setContents({rect1, fill1});

  // Add a child layer on top
  auto childLayer1 = SolidLayer::Make();
  childLayer1->setColor(Color::Blue());
  childLayer1->setWidth(40);
  childLayer1->setHeight(40);
  childLayer1->setPosition({20, 20});
  vectorLayer1->addChild(childLayer1);

  // Test 2: Fill with Foreground - fill should be on top of child layer
  auto vectorLayer2 = VectorLayer::Make();
  vectorLayer2->setPosition({120, 0});
  auto rect2 = Rectangle::Make();
  rect2->setSize({80, 80});
  rect2->setPosition({40, 40});
  auto fill2 = MakeFillStyle(Color::Red());
  fill2->setPlacement(LayerPlacement::Foreground);
  vectorLayer2->setContents({rect2, fill2});

  auto childLayer2 = SolidLayer::Make();
  childLayer2->setColor(Color::Blue());
  childLayer2->setWidth(40);
  childLayer2->setHeight(40);
  childLayer2->setPosition({20, 20});
  vectorLayer2->addChild(childLayer2);

  // Test 3: Stroke with Background (default)
  auto vectorLayer3 = VectorLayer::Make();
  vectorLayer3->setPosition({240, 0});
  auto rect3 = Rectangle::Make();
  rect3->setSize({60, 60});
  rect3->setPosition({40, 40});
  auto stroke3 = MakeStrokeStyle(Color::Green(), 20);
  // stroke3->placement() is Background by default
  vectorLayer3->setContents({rect3, stroke3});

  auto childLayer3 = SolidLayer::Make();
  childLayer3->setColor(Color::Blue());
  childLayer3->setWidth(50);
  childLayer3->setHeight(50);
  childLayer3->setPosition({15, 15});
  vectorLayer3->addChild(childLayer3);

  // Test 4: Stroke with Foreground - stroke should be on top of child layer
  auto vectorLayer4 = VectorLayer::Make();
  vectorLayer4->setPosition({360, 0});
  auto rect4 = Rectangle::Make();
  rect4->setSize({60, 60});
  rect4->setPosition({40, 40});
  auto stroke4 = MakeStrokeStyle(Color::Green(), 20);
  stroke4->setPlacement(LayerPlacement::Foreground);
  vectorLayer4->setContents({rect4, stroke4});

  auto childLayer4 = SolidLayer::Make();
  childLayer4->setColor(Color::Blue());
  childLayer4->setWidth(50);
  childLayer4->setHeight(50);
  childLayer4->setPosition({15, 15});
  vectorLayer4->addChild(childLayer4);

  container->setChildren({vectorLayer1, vectorLayer2, vectorLayer3, vectorLayer4});
  displayList->root()->addChild(container);

  // Get tight bounds and create surface with 50px padding on all sides
  auto bounds = container->getBounds(nullptr, true);
  container->setMatrix(Matrix::MakeTrans(50 - bounds.left, 50 - bounds.top));
  auto width = static_cast<int>(std::ceil(bounds.width() + 100));
  auto height = static_cast<int>(std::ceil(bounds.height() + 100));

  auto surface = Surface::Make(context, width, height);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/LayerPlacement"));
}

/**
 * Test Text anchors property which allows custom anchor offset for each glyph.
 * Anchors affect the pivot point for rotation/scale and path alignment position.
 *
 * Row 1: TextModifier - rotate one character in the middle
 *   - Left (blue): No anchor - rotation around default center (advance*0.5, 0)
 *   - Right (red): Initial anchor (0, -20) + TextModifier anchor (0, 6) = pivot (0, -14)
 *                  Tests that TextModifier anchor adds to glyph anchor
 *
 * Row 2: TextPath - curved path alignment
 *   - Left (green): No anchor - align to path at default position
 *   - Right (purple): With anchor (0, -14) - characters shift perpendicular to path
 */
TGFX_TEST(VectorLayerTest, TextAnchors) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 280);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 36);

  std::vector<std::shared_ptr<VectorGroup>> groups = {};

  // ==================== Row 1: TextModifier - rotate one character ====================
  auto textBlob = TextBlob::MakeFrom("TGFX", font);
  size_t glyphCount = 0;
  for (auto run : *textBlob) {
    glyphCount += run.glyphCount;
  }

  // Left: No anchor - rotate 2nd character around default center
  auto group1 = VectorGroup::Make();
  group1->setPosition({50, 80});
  auto textSpan1 = Text::Make(textBlob);
  auto selector1 = std::make_shared<RangeSelector>();
  selector1->setStart(0.25f);  // Select only 2nd character (G)
  selector1->setEnd(0.5f);
  auto modifier1 = TextModifier::Make();
  modifier1->setSelectors({selector1});
  modifier1->setRotation(45);
  group1->setElements({textSpan1, modifier1, MakeFillStyle(Color::Blue())});
  groups.push_back(group1);

  // Right: Initial anchor y=-20, TextModifier anchor y=6, total pivot offset = -20+6 = -14
  // This tests that TextModifier anchor adds to glyph anchor
  std::vector<Point> modifierAnchorOffsets(glyphCount, Point::Zero());
  modifierAnchorOffsets[1] = {0, -20};  // Initial anchor offset on 'G'
  auto group2 = VectorGroup::Make();
  group2->setPosition({220, 80});
  auto textSpan2 = Text::Make(textBlob, modifierAnchorOffsets);
  auto selector2 = std::make_shared<RangeSelector>();
  selector2->setStart(0.25f);
  selector2->setEnd(0.5f);
  auto modifier2 = TextModifier::Make();
  modifier2->setSelectors({selector2});
  modifier2->setAnchor({0, 6});  // This adds to glyph.anchor, so pivot.y = -20 + 6 = -14
  modifier2->setRotation(45);
  group2->setElements({textSpan2, modifier2, MakeFillStyle(Color::Red())});
  groups.push_back(group2);

  // ==================== Row 2: TextPath - curved path ====================
  Path curvePath = {};
  curvePath.moveTo(0, 30);
  curvePath.quadTo(75, -30, 150, 30);

  // Center text on curve using firstMargin
  auto textWidth = textBlob->getTightBounds().width();
  auto curveLength = PathMeasure::MakeFrom(curvePath)->getLength();
  float centerMargin = std::round((curveLength - textWidth) / 2);

  // Left: No anchor offset, centered on curve
  auto group3 = VectorGroup::Make();
  group3->setPosition({50, 200});
  auto textSpan3 = Text::Make(textBlob);
  auto textPath3 = TextPath::Make();
  textPath3->setPath(curvePath);
  textPath3->setPerpendicular(true);
  textPath3->setFirstMargin(centerMargin);
  group3->setElements({textSpan3, textPath3, MakeFillStyle(Color::FromRGBA(0, 128, 0, 255))});
  groups.push_back(group3);

  // Right: Create a separate TextBlob positioned at y=14 (aligned to anchor y=-14)
  // This tests that different initial positions with matching anchor offsets produce the same result
  auto group4 = VectorGroup::Make();
  group4->setPosition({220, 200});
  std::vector<Point> pathAnchorOffsets(glyphCount, {0, -14});  // Anchor is 14px above glyph origin
  auto textSpan4WithAnchor = Text::Make(textBlob, pathAnchorOffsets);
  textSpan4WithAnchor->setPosition({0, 14});
  auto textPath4 = TextPath::Make();
  textPath4->setPath(curvePath);
  textPath4->setPerpendicular(true);
  textPath4->setFirstMargin(centerMargin);
  group4->setElements(
      {textSpan4WithAnchor, textPath4, MakeFillStyle(Color::FromRGBA(128, 0, 128, 255))});
  groups.push_back(group4);

  vectorLayer->setContents(
      std::vector<std::shared_ptr<VectorElement>>(groups.begin(), groups.end()));
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  // Draw reference lines
  Paint linePaint = {};
  linePaint.setStyle(PaintStyle::Stroke);
  linePaint.setStrokeWidth(1.0f);
  linePaint.setColor(Color{0.7f, 0.7f, 0.7f, 1.0f});

  // Row 1: baseline
  canvas->drawLine(50, 80, 180, 80, linePaint);
  canvas->drawLine(220, 80, 350, 80, linePaint);

  // Row 2: draw curve path
  canvas->save();
  canvas->translate(50, 200);
  canvas->drawPath(curvePath, linePaint);
  canvas->restore();

  canvas->save();
  canvas->translate(220, 200);
  canvas->drawPath(curvePath, linePaint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextAnchors"));
}

TGFX_TEST(VectorLayerTest, StrokeDashAdaptive) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 500);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  // Group 1: Normal dash (not adaptive) on a rectangle
  auto group1 = VectorGroup::Make();
  group1->setPosition({200, 75});
  auto rect1 = Rectangle::Make();
  rect1->setSize({300, 100});
  auto stroke1 = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  stroke1->setStrokeWidth(4.0f);
  stroke1->setDashes({20.0f, 10.0f});
  stroke1->setDashOffset(5.0f);
  group1->setElements({rect1, stroke1});

  // Group 2: Adaptive dash on the same rectangle
  auto group2 = VectorGroup::Make();
  group2->setPosition({200, 200});
  auto rect2 = Rectangle::Make();
  rect2->setSize({300, 100});
  auto stroke2 = StrokeStyle::Make(SolidColor::Make(Color::Blue()));
  stroke2->setStrokeWidth(4.0f);
  stroke2->setDashes({20.0f, 10.0f});
  stroke2->setDashOffset(5.0f);
  stroke2->setDashAdaptive(true);
  group2->setElements({rect2, stroke2});

  // Group 3: Adaptive dash on an ellipse
  auto group3 = VectorGroup::Make();
  group3->setPosition({200, 375});
  auto ellipse3 = Ellipse::Make();
  ellipse3->setSize({300, 100});
  auto stroke3 = StrokeStyle::Make(SolidColor::Make(Color::Green()));
  stroke3->setStrokeWidth(4.0f);
  stroke3->setDashes({15.0f, 8.0f});
  stroke3->setDashAdaptive(true);
  group3->setElements({ellipse3, stroke3});

  vectorLayer->setContents({group1, group2, group3});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/StrokeDashAdaptive"));
}

/**
 * Test Rectangle collapsing to a sub-pixel band when one side is zero.
 */
TGFX_TEST(VectorLayerTest, RectangleAsLine) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 600, 600);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto rect1 = Rectangle::Make();
  rect1->setPosition({300, 54});
  rect1->setSize({500, 0});
  auto stroke1 = MakeStrokeStyle(Color::Red(), 8.0f);
  auto group1 = VectorGroup::Make();
  group1->setElements({rect1, stroke1});

  auto rect2 = Rectangle::Make();
  rect2->setPosition({300, 150});
  rect2->setSize({500, 0});
  auto trim2 = TrimPath::Make();
  trim2->setStart(0.0f);
  trim2->setEnd(0.5f);
  auto stroke2 = MakeStrokeStyle(Color::Green(), 8.0f);
  stroke2->setDashes({20.0f, 20.0f});
  auto group2 = VectorGroup::Make();
  group2->setElements({rect2, trim2, stroke2});

  auto rect4 = Rectangle::Make();
  rect4->setPosition({300, 258});
  rect4->setSize({500, 0});
  auto gradient4 = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, {Color::Red(), Color::Blue()});
  auto stroke4 = StrokeStyle::Make(gradient4);
  stroke4->setStrokeWidth(24.0f);
  stroke4->setStrokeAlign(StrokeAlign::Center);
  auto group4 = VectorGroup::Make();
  group4->setElements({rect4, stroke4});

  auto rect5 = Rectangle::Make();
  rect5->setPosition({300, 354});
  rect5->setSize({476, 0});
  auto gradient5 = Gradient::MakeLinear({0.5f, 0.0f}, {0.5f, 1.0f}, {Color::Red(), Color::Blue()});
  auto stroke5 = StrokeStyle::Make(gradient5);
  stroke5->setStrokeWidth(24.0f);
  stroke5->setStrokeAlign(StrokeAlign::Outside);
  auto group5 = VectorGroup::Make();
  group5->setElements({rect5, stroke5});

  struct DotConfig {
    float cx;
    LineCap cap;
    Size size;
    Point gradEnd;
    StrokeAlign align;
  };
  const std::array<DotConfig, 4> dotConfigs = {{
      {76.0f, LineCap::Round, {0.0f, 0.0f}, {1.0f, 1.0f}, StrokeAlign::Center},
      {224.0f, LineCap::Square, {0.0f, 0.0f}, {0.0f, 1.0f}, StrokeAlign::Outside},
      {373.0f, LineCap::Butt, {50.0f, 0.0f}, {0.0f, 1.0f}, StrokeAlign::Center},
      {523.0f, LineCap::Butt, {50.0f, 10.0f}, {0.0f, 1.0f}, StrokeAlign::Center},
  }};
  std::vector<std::shared_ptr<VectorGroup>> dotGroups;
  dotGroups.reserve(dotConfigs.size());
  for (const auto& config : dotConfigs) {
    auto dotRect = Rectangle::Make();
    dotRect->setPosition({config.cx, 498});
    dotRect->setSize(config.size);
    auto dotGradient =
        Gradient::MakeLinear({0.0f, 0.0f}, config.gradEnd, {Color::Red(), Color::Blue()});
    auto dotStroke = StrokeStyle::Make(dotGradient);
    dotStroke->setStrokeWidth(48.0f);
    dotStroke->setLineCap(config.cap);
    dotStroke->setStrokeAlign(config.align);
    auto dotGroup = VectorGroup::Make();
    dotGroup->setElements({dotRect, dotStroke});
    dotGroups.push_back(dotGroup);
  }

  vectorLayer->setContents(
      {group1, group2, group4, group5, dotGroups[0], dotGroups[1], dotGroups[2], dotGroups[3]});

  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/RectangleAsLine"));
}

/**
 * Test switching fitsToGeometry on Gradient and ScaleMode on ImagePattern at runtime, verifying
 * that setters/getters work correctly.
 */
TGFX_TEST(VectorLayerTest, FitsToGeometrySwitch) {
  // Default fitsToGeometry for Gradient is true
  auto gradient = Gradient::MakeLinear({0, 0}, {1, 1}, {Color::Red(), Color::Blue()});
  EXPECT_EQ(gradient->fitsToGeometry(), true);

  // Switch to layer coordinate space
  gradient->setFitsToGeometry(false);
  EXPECT_EQ(gradient->fitsToGeometry(), false);

  // Switch back to fitting each geometry
  gradient->setFitsToGeometry(true);
  EXPECT_EQ(gradient->fitsToGeometry(), true);

  // Default scaleMode for ImagePattern is LetterBox, with Decal tile modes
  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);
  auto pattern = ImagePattern::Make(image);
  EXPECT_EQ(pattern->scaleMode(), ScaleMode::LetterBox);
  EXPECT_EQ(pattern->fitsToGeometry(), true);
  EXPECT_EQ(pattern->tileModeX(), TileMode::Decal);
  EXPECT_EQ(pattern->tileModeY(), TileMode::Decal);

  // Switch scaleMode
  pattern->setScaleMode(ScaleMode::Zoom);
  EXPECT_EQ(pattern->scaleMode(), ScaleMode::Zoom);
  EXPECT_EQ(pattern->fitsToGeometry(), true);

  // Switch to None (layer coordinate space)
  pattern->setScaleMode(ScaleMode::None);
  EXPECT_EQ(pattern->scaleMode(), ScaleMode::None);
  EXPECT_EQ(pattern->fitsToGeometry(), false);
}

static std::shared_ptr<VectorGroup> WrapInOuterGroup(std::shared_ptr<VectorGroup> inner,
                                                     const Point& center, float rotation,
                                                     const Point& scale) {
  auto outer = VectorGroup::Make();
  outer->setAnchor(center);
  outer->setPosition(center);
  outer->setRotation(rotation);
  outer->setScale(scale);
  outer->setElements({std::move(inner)});
  return outer;
}

static std::vector<std::shared_ptr<VectorElement>> MakeRectFitCellContents(
    float cx, float cy, int column, float cellSize, const std::vector<Color>& gradientColors,
    const std::shared_ptr<Image>& image) {
  auto rect = Rectangle::Make();
  rect->setPosition({cx, cy});
  rect->setSize({cellSize * 0.7f, cellSize * 0.7f});
  std::vector<std::shared_ptr<VectorElement>> elements = {rect};
  if (column == 0) {
    auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    elements.push_back(FillStyle::Make(gradient));
  } else if (column == 1) {
    auto pattern = ImagePattern::Make(image);
    pattern->setScaleMode(ScaleMode::LetterBox);
    elements.push_back(FillStyle::Make(pattern));
  } else {
    auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    auto stroke = StrokeStyle::Make(gradient);
    stroke->setStrokeWidth(10.0f);
    elements.push_back(stroke);
  }
  return elements;
}

// Polystar produces non-simple paths, forcing the ShapeContent rendering branch rather than the
// rect/rrect optimization so both code paths in LayerRecorder get exercised.
static std::vector<std::shared_ptr<VectorElement>> MakeComplexFitCellContents(
    float cx, float cy, int column, float cellSize, const std::vector<Color>& gradientColors,
    const std::shared_ptr<Image>& image) {
  auto star = Polystar::Make();
  star->setPolystarType(PolystarType::Star);
  star->setPosition({cx, cy});
  star->setOuterRadius(cellSize * 0.4f);
  std::vector<std::shared_ptr<VectorElement>> elements = {};
  if (column == 0) {
    star->setPointCount(5);
    star->setInnerRadius(cellSize * 0.18f);
    elements.push_back(star);
    auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    elements.push_back(FillStyle::Make(gradient));
  } else if (column == 1) {
    star->setPointCount(6);
    star->setInnerRadius(cellSize * 0.2f);
    elements.push_back(star);
    auto pattern = ImagePattern::Make(image);
    pattern->setScaleMode(ScaleMode::LetterBox);
    elements.push_back(FillStyle::Make(pattern));
  } else {
    star->setPointCount(5);
    star->setInnerRadius(cellSize * 0.2f);
    elements.push_back(star);
    auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    auto stroke = StrokeStyle::Make(gradient);
    stroke->setStrokeWidth(8.0f);
    elements.push_back(stroke);
  }
  return elements;
}

// Non-linear gradient variants: radial, conic, diamond.
static std::vector<std::shared_ptr<VectorElement>> MakeRadialCellContents(
    float cx, float cy, int column, float cellSize, const std::vector<Color>& gradientColors) {
  auto rect = Rectangle::Make();
  rect->setPosition({cx, cy});
  rect->setSize({cellSize * 0.7f, cellSize * 0.7f});
  std::shared_ptr<ColorSource> colorSource = nullptr;
  if (column == 0) {
    colorSource = Gradient::MakeRadial({0.5f, 0.5f}, 0.5f, gradientColors);
  } else if (column == 1) {
    colorSource = Gradient::MakeConic({0.5f, 0.5f}, 0.0f, 360.0f, gradientColors);
  } else {
    colorSource = Gradient::MakeDiamond({0.5f, 0.5f}, 0.5f, gradientColors);
  }
  return {rect, FillStyle::Make(colorSource)};
}

// Every ImagePattern ScaleMode under the same outer transform. The rectangle is deliberately
// non-square so the three ScaleMode variants produce visually distinct cells (the source image
// is square). A light-gray backdrop rect is painted first in its own subgroup so the LetterBox
// letterbox bars show up against a non-white color.
static std::vector<std::shared_ptr<VectorElement>> MakePatternScaleCellContents(
    float cx, float cy, int column, float cellSize, const std::shared_ptr<Image>& image) {
  auto backdropRect = Rectangle::Make();
  backdropRect->setPosition({cx, cy});
  backdropRect->setSize({cellSize * 0.85f, cellSize * 0.5f});
  auto backdropGroup = VectorGroup::Make();
  backdropGroup->setElements({backdropRect, MakeFillStyle(Color::FromRGBA(220, 220, 220, 255))});

  auto patternRect = Rectangle::Make();
  patternRect->setPosition({cx, cy});
  patternRect->setSize({cellSize * 0.85f, cellSize * 0.5f});
  auto pattern = ImagePattern::Make(image);
  if (column == 0) {
    pattern->setScaleMode(ScaleMode::LetterBox);
  } else if (column == 1) {
    pattern->setScaleMode(ScaleMode::Stretch);
  } else {
    pattern->setScaleMode(ScaleMode::Zoom);
  }
  auto patternGroup = VectorGroup::Make();
  patternGroup->setElements({patternRect, FillStyle::Make(pattern)});

  return {backdropGroup, patternGroup};
}

// Absolute-space color sources (fit disabled); shader should still ride with the outer CTM.
static std::vector<std::shared_ptr<VectorElement>> MakeAbsoluteCellContents(
    float cx, float cy, int column, float cellSize, const std::vector<Color>& gradientColors,
    const std::shared_ptr<Image>& image) {
  auto rect = Rectangle::Make();
  rect->setPosition({cx, cy});
  rect->setSize({cellSize * 0.7f, cellSize * 0.7f});
  std::vector<std::shared_ptr<VectorElement>> elements = {rect};
  if (column == 0) {
    auto gradient = Gradient::MakeLinear({cx - cellSize * 0.35f, cy}, {cx + cellSize * 0.35f, cy},
                                         gradientColors);
    gradient->setFitsToGeometry(false);
    elements.push_back(FillStyle::Make(gradient));
  } else if (column == 1) {
    auto pattern = ImagePattern::Make(image);
    pattern->setScaleMode(ScaleMode::None);
    Matrix patternMatrix = Matrix::I();
    patternMatrix.postScale(cellSize * 0.7f / static_cast<float>(image->width()),
                            cellSize * 0.7f / static_cast<float>(image->height()));
    patternMatrix.postTranslate(cx - cellSize * 0.35f, cy - cellSize * 0.35f);
    pattern->setMatrix(patternMatrix);
    elements.push_back(FillStyle::Make(pattern));
  } else {
    auto gradient = Gradient::MakeLinear({cx - cellSize * 0.35f, cy}, {cx + cellSize * 0.35f, cy},
                                         gradientColors);
    gradient->setFitsToGeometry(false);
    auto stroke = StrokeStyle::Make(gradient);
    stroke->setStrokeWidth(10.0f);
    elements.push_back(stroke);
  }
  return elements;
}

// Non-center stroke alignment with fit color sources exercises the clip-mask alignment
// path of StrokeStyle::prepareShape combined with an outer transform.
static std::vector<std::shared_ptr<VectorElement>> MakeStrokeAlignCellContents(
    float cx, float cy, int column, float cellSize, const std::vector<Color>& gradientColors,
    const std::shared_ptr<Image>& image) {
  auto rect = Rectangle::Make();
  rect->setPosition({cx, cy});
  rect->setSize({cellSize * 0.7f, cellSize * 0.7f});
  std::shared_ptr<ColorSource> source = nullptr;
  StrokeAlign align = StrokeAlign::Inside;
  if (column == 0) {
    source = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    align = StrokeAlign::Inside;
  } else if (column == 1) {
    auto pattern = ImagePattern::Make(image, TileMode::Mirror, TileMode::Mirror);
    pattern->setScaleMode(ScaleMode::LetterBox);
    source = pattern;
    align = StrokeAlign::Center;
  } else {
    source = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    align = StrokeAlign::Outside;
  }
  auto fill = MakeFillStyle(Color::FromRGBA(230, 230, 230, 255));
  auto stroke = StrokeStyle::Make(source);
  stroke->setStrokeWidth(18.0f);
  stroke->setStrokeAlign(align);
  return {rect, fill, stroke};
}

// Glyph-run fill / (pattern fill + Inside stroke) / Outside stroke under an outer rotation.
static std::vector<std::shared_ptr<VectorElement>> MakeTextCellContents(
    int column, const Font& textFont, const std::vector<Color>& gradientColors,
    const std::shared_ptr<Image>& image) {
  auto blob = TextBlob::MakeFrom("Aa", textFont);
  auto textSpan = Text::Make(blob);
  std::vector<std::shared_ptr<VectorElement>> elements = {textSpan};
  if (column == 0) {
    auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    elements.push_back(FillStyle::Make(gradient));
  } else if (column == 1) {
    auto pattern = ImagePattern::Make(image);
    pattern->setScaleMode(ScaleMode::LetterBox);
    elements.push_back(FillStyle::Make(pattern));
    auto strokeGradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    auto stroke = StrokeStyle::Make(strokeGradient);
    stroke->setStrokeWidth(3.0f);
    stroke->setStrokeAlign(StrokeAlign::Inside);
    elements.push_back(stroke);
  } else {
    auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
    auto stroke = StrokeStyle::Make(gradient);
    stroke->setStrokeWidth(3.0f);
    stroke->setStrokeAlign(StrokeAlign::Outside);
    elements.push_back(stroke);
  }
  return elements;
}

TGFX_TEST(VectorLayerTest, FillInTransformedGroup) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  const float cellSize = 90.0f;
  const float columnGap = 30.0f;
  const float rowGap = 30.0f;
  const float margin = 50.0f;
  const int columns = 6;
  const int rows = 4;
  const auto cellCenterX = [&](int col) {
    return margin + cellSize * 0.5f + static_cast<float>(col) * (cellSize + columnGap);
  };
  const auto cellCenterY = [&](int row) {
    return margin + cellSize * 0.5f + static_cast<float>(row) * (cellSize + rowGap);
  };
  const int width = static_cast<int>(margin * 2 + cellSize * columns + columnGap * (columns - 1));
  const int height = static_cast<int>(margin * 2 + cellSize * rows + rowGap * (rows - 1));
  auto surface = Surface::Make(context, width, height);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);
  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font textFont(typeface, 36.0f);

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  std::vector<Color> gradientColors = {Color::Red(), Color::FromRGBA(255, 255, 0, 255),
                                       Color::Blue()};

  std::vector<std::shared_ptr<VectorElement>> contents = {};

  // Row 1, cols 0-2: Baseline rectangle + fit color sources without any outer group transform.
  for (int col = 0; col < 3; col++) {
    float cx = cellCenterX(col);
    float cy = cellCenterY(0);
    auto cellGroup = VectorGroup::Make();
    cellGroup->setElements(MakeRectFitCellContents(cx, cy, col, cellSize, gradientColors, image));
    contents.push_back(cellGroup);
  }
  // Row 1, cols 3-5: same rectangle content nested inside two transformed VectorGroups so the
  // painter's captured innerMatrix travels through more than one layer before the fit stage.
  struct NestedTransform {
    float outerRotation;
    Point outerScale;
    float middleRotation;
    Point middleScale;
  };
  const std::array<NestedTransform, 3> rectNested = {
      NestedTransform{30.0f, {1.0f, 1.0f}, 15.0f, {1.0f, 1.0f}},
      NestedTransform{0.0f, {1.3f, 0.7f}, 0.0f, {1.0f, 1.0f}},
      NestedTransform{25.0f, {1.0f, 1.0f}, 10.0f, {1.2f, 1.0f}},
  };
  for (int col = 0; col < 3; col++) {
    float cx = cellCenterX(col + 3);
    float cy = cellCenterY(0);
    const auto& config = rectNested[static_cast<size_t>(col)];
    auto innerGroup = VectorGroup::Make();
    innerGroup->setElements(MakeRectFitCellContents(cx, cy, col, cellSize, gradientColors, image));
    auto middleGroup = VectorGroup::Make();
    middleGroup->setAnchor({cx, cy});
    middleGroup->setPosition({cx, cy});
    middleGroup->setRotation(config.middleRotation);
    middleGroup->setScale(config.middleScale);
    middleGroup->setElements({innerGroup});
    contents.push_back(
        WrapInOuterGroup(middleGroup, {cx, cy}, config.outerRotation, config.outerScale));
  }

  // Row 2, cols 0-2: Polystar fit color sources with nested outer transforms (complex-path branch).
  const std::array<NestedTransform, 3> starNested = {
      NestedTransform{20.0f, {1.0f, 1.0f}, 10.0f, {1.0f, 1.0f}},
      NestedTransform{15.0f, {1.0f, 1.0f}, 0.0f, {1.3f, 0.8f}},
      NestedTransform{25.0f, {1.0f, 1.0f}, 15.0f, {1.0f, 1.0f}},
  };
  for (int col = 0; col < 3; col++) {
    float cx = cellCenterX(col);
    float cy = cellCenterY(1);
    const auto& config = starNested[static_cast<size_t>(col)];
    auto innerGroup = VectorGroup::Make();
    innerGroup->setElements(
        MakeComplexFitCellContents(cx, cy, col, cellSize, gradientColors, image));
    auto middleGroup = VectorGroup::Make();
    middleGroup->setAnchor({cx, cy});
    middleGroup->setPosition({cx, cy});
    middleGroup->setRotation(config.middleRotation);
    middleGroup->setScale(config.middleScale);
    middleGroup->setElements({innerGroup});
    contents.push_back(
        WrapInOuterGroup(middleGroup, {cx, cy}, config.outerRotation, config.outerScale));
  }
  // Row 2, cols 3-5: Non-linear gradient variants (radial/conic/diamond) under outer rotation.
  for (int col = 0; col < 3; col++) {
    float cx = cellCenterX(col + 3);
    float cy = cellCenterY(1);
    auto innerGroup = VectorGroup::Make();
    innerGroup->setElements(MakeRadialCellContents(cx, cy, col, cellSize, gradientColors));
    contents.push_back(WrapInOuterGroup(innerGroup, {cx, cy}, 30.0f, {1.0f, 1.0f}));
  }

  // Row 3, cols 0-2: Every ImagePattern ScaleMode under a non-uniform outer scale.
  for (int col = 0; col < 3; col++) {
    float cx = cellCenterX(col);
    float cy = cellCenterY(2);
    auto innerGroup = VectorGroup::Make();
    innerGroup->setElements(MakePatternScaleCellContents(cx, cy, col, cellSize, image));
    contents.push_back(WrapInOuterGroup(innerGroup, {cx, cy}, 20.0f, {1.0f, 1.0f}));
  }
  // Row 3, cols 3-5: Absolute-space color sources (fit disabled) under outer rotation.
  for (int col = 0; col < 3; col++) {
    float cx = cellCenterX(col + 3);
    float cy = cellCenterY(2);
    auto innerGroup = VectorGroup::Make();
    innerGroup->setElements(MakeAbsoluteCellContents(cx, cy, col, cellSize, gradientColors, image));
    contents.push_back(WrapInOuterGroup(innerGroup, {cx, cy}, 30.0f, {1.0f, 1.0f}));
  }

  // Row 4, cols 0-2: StrokeAlign Inside/Center/Outside with fit color sources under outer rotation.
  for (int col = 0; col < 3; col++) {
    float cx = cellCenterX(col);
    float cy = cellCenterY(3);
    auto innerGroup = VectorGroup::Make();
    innerGroup->setElements(
        MakeStrokeAlignCellContents(cx, cy, col, cellSize, gradientColors, image));
    contents.push_back(WrapInOuterGroup(innerGroup, {cx, cy}, 25.0f, {1.0f, 1.0f}));
  }
  // Row 4, cols 3-5: Glyph-run styles under outer rotation.
  for (int col = 0; col < 3; col++) {
    float cx = cellCenterX(col + 3);
    float cy = cellCenterY(3);
    auto innerGroup = VectorGroup::Make();
    innerGroup->setPosition({cx - 22.0f, cy + 12.0f});
    innerGroup->setElements(MakeTextCellContents(col, textFont, gradientColors, image));
    contents.push_back(WrapInOuterGroup(innerGroup, {cx, cy}, 20.0f, {1.0f, 1.0f}));
  }

  vectorLayer->setContents(contents);
  displayList->root()->addChild(vectorLayer);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/FillInTransformedGroup"));
}

/**
 * Tests stroke rendering on degenerate geometry (point or line) for built-in vector
 * shapes in VectorLayer.
 */
TGFX_TEST(VectorLayerTest, DegenerateStroke) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr float CellSize = 190.0f;
  constexpr float ExtraColShift = 40.0f;
  constexpr int ColCount = 10;
  constexpr int RowCount = 6;
  constexpr float NonDegenerateSize = 100.0f;
  constexpr float MinExtent = 5e-3f;
  const Color FillColor = Color::FromRGBA(9, 0, 246, 255);
  const Color StrokeColor = Color::White();

  enum class SizeMode {
    Normal,
    DegeneratePoint,
    DegenerateLine,
  };

  struct ColumnConfig {
    SizeMode size;
    LineCap cap;
    LineJoin join;
    float strokeWidth;
    bool dashed;
    float dashLength;
    float dashGap;
  };

  const ColumnConfig columns[ColCount] = {
      {SizeMode::Normal, LineCap::Butt, LineJoin::Bevel, 20.0f, false, 0, 0},
      {SizeMode::Normal, LineCap::Round, LineJoin::Miter, 20.0f, true, 10.0f, 40.0f},
      {SizeMode::DegeneratePoint, LineCap::Butt, LineJoin::Miter, 40.0f, false, 0, 0},
      {SizeMode::DegeneratePoint, LineCap::Butt, LineJoin::Bevel, 50.0f, false, 0, 0},
      {SizeMode::DegeneratePoint, LineCap::Butt, LineJoin::Round, 50.0f, false, 0, 0},
      {SizeMode::DegeneratePoint, LineCap::Square, LineJoin::Miter, 40.0f, true, 10.0f, 80.0f},
      {SizeMode::DegeneratePoint, LineCap::Square, LineJoin::Bevel, 50.0f, true, 10.0f, 100.0f},
      {SizeMode::DegeneratePoint, LineCap::Round, LineJoin::Bevel, 50.0f, true, 10.0f, 100.0f},
      {SizeMode::DegenerateLine, LineCap::Square, LineJoin::Bevel, 20.0f, true, 10.0f, 100.0f},
      {SizeMode::DegeneratePoint, LineCap::Butt, LineJoin::Bevel, 50.0f, true, 10.0f, 100.0f},
  };

  auto makeShape = [&](int row, SizeMode mode) -> std::shared_ptr<VectorElement> {
    // row 0: Rectangle
    if (row == 0) {
      auto rect = Rectangle::Make();
      Size size = {NonDegenerateSize, NonDegenerateSize};
      if (mode == SizeMode::DegeneratePoint) {
        size = Size{0.0f, 0.0f};
      } else if (mode == SizeMode::DegenerateLine) {
        size = Size{0.0f, 60.0f};
      }
      rect->setSize(size);
      return rect;
    }
    // row 1: Rounded Rectangle (roundness = 10)
    if (row == 1) {
      auto rect = Rectangle::Make();
      Size size = {NonDegenerateSize, NonDegenerateSize};
      if (mode == SizeMode::DegeneratePoint) {
        size = Size{0.0f, 0.0f};
      } else if (mode == SizeMode::DegenerateLine) {
        size = Size{0.0f, 60.0f};
      }
      rect->setSize(size);
      rect->setRoundness(10.0f);
      return rect;
    }
    // row 2: Triangle (Polystar with 3 points)
    if (row == 2) {
      auto triangle = Polystar::Make();
      triangle->setPolystarType(PolystarType::Polygon);
      triangle->setPointCount(3);
      if (mode == SizeMode::DegenerateLine) {
        constexpr float OuterRadius = 30.0f;
        constexpr float TargetXExtent = 5e-3f;
        // cos(30 deg) = 0.866025404f
        auto triangleWidth = OuterRadius * 2.0f * 0.866025404f;
        auto xScale = TargetXExtent / triangleWidth;
        triangle->setOuterRadius(OuterRadius);
        auto innerGroup = VectorGroup::Make();
        innerGroup->setElements({triangle});
        // Polystar has no width/height, so x-axis degeneracy is simulated by squashing the
        // fully-sized polygon via an inner VectorGroup scale.
        innerGroup->setScale({xScale, 1.0f});
        return innerGroup;
      }
      triangle->setOuterRadius(mode == SizeMode::DegeneratePoint ? 0.0f : NonDegenerateSize * 0.5f);
      return triangle;
    }

    // row 3: Star with default r/R = 0.5
    if (row == 3) {
      constexpr float StarAOuterRadius = 50.0f;
      constexpr float StarAInnerRadius = 25.0f;

      auto star = Polystar::Make();
      star->setPolystarType(PolystarType::Star);
      star->setPointCount(5);
      if (mode == SizeMode::DegenerateLine) {
        // Mirror row 3: R = 30 (nominalSize / 2), default r/R = 0.5.
        constexpr float OuterRadius = 30.0f;
        constexpr float InnerRadius = OuterRadius * 0.5f;
        constexpr float TargetXExtent = 5e-3f;
        // cos(18 deg) = 0.951056516f
        auto starWidth = OuterRadius * 2.0f * 0.951056516f;
        auto xScale = TargetXExtent / starWidth;
        star->setOuterRadius(OuterRadius);
        star->setInnerRadius(InnerRadius);
        auto innerGroup = VectorGroup::Make();
        innerGroup->setElements({star});
        // Polystar has no width/height, so x-axis degeneracy is simulated by squashing the
        // fully-sized polygon via an inner VectorGroup scale.
        innerGroup->setScale({xScale, 1.0f});
        return innerGroup;
      }
      star->setOuterRadius(mode == SizeMode::DegeneratePoint ? 0.0f : StarAOuterRadius);
      star->setInnerRadius(mode == SizeMode::DegeneratePoint ? 0.0f : StarAInnerRadius);
      return star;
    }

    // row 4: Star with r/R = (3 - sqrt(5)) / 2 (horizontal upper edge)
    if (row == 4) {
      constexpr float StarBRatio = 0.381966011f;
      constexpr float StarBOuterRadius = 50.0f;
      constexpr float StarBInnerRadius = StarBOuterRadius * StarBRatio;
      const float StarBFallbackInnerRadius = MinExtent;
      const float StarBFallbackOuterRadius = MinExtent / StarBRatio;

      auto star = Polystar::Make();
      star->setPolystarType(PolystarType::Star);
      star->setPointCount(5);
      if (mode == SizeMode::DegenerateLine) {
        constexpr float OuterRadius = 30.0f;
        constexpr float InnerRadius = OuterRadius * StarBRatio;
        constexpr float TargetXExtent = 5e-3f;
        // cos(18 deg) = 0.951056516f
        auto starWidth = OuterRadius * 2.0f * 0.951056516f;
        auto xScale = TargetXExtent / starWidth;
        star->setOuterRadius(OuterRadius);
        star->setInnerRadius(InnerRadius);
        auto innerGroup = VectorGroup::Make();
        innerGroup->setElements({star});
        // Polystar has no width/height, so x-axis degeneracy is simulated by squashing the
        // fully-sized polygon via an inner VectorGroup scale.
        innerGroup->setScale({xScale, 1.0f});
        return innerGroup;
      }
      star->setOuterRadius(mode == SizeMode::DegeneratePoint ? StarBFallbackOuterRadius
                                                             : StarBOuterRadius);
      star->setInnerRadius(mode == SizeMode::DegeneratePoint ? StarBFallbackInnerRadius
                                                             : StarBInnerRadius);
      return star;
    }

    // row 5: Ellipse
    if (row == 5) {
      auto ellipse = Ellipse::Make();
      Size size = {NonDegenerateSize, NonDegenerateSize};
      if (mode == SizeMode::DegeneratePoint) {
        size = Size{0.0f, 0.0f};
      } else if (mode == SizeMode::DegenerateLine) {
        size = Size{0.0f, 60.0f};
      }
      ellipse->setSize(size);
      return ellipse;
    }
    return nullptr;
  };

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();
  std::vector<std::shared_ptr<VectorElement>> contents = {};

  for (int row = 0; row < RowCount; ++row) {
    for (int col = 0; col < ColCount; ++col) {
      const auto& config = columns[col];
      auto shape = makeShape(row, config.size);
      if (shape == nullptr) {
        continue;
      }
      auto fill = MakeFillStyle(FillColor);
      auto stroke = StrokeStyle::Make(SolidColor::Make(StrokeColor));
      stroke->setStrokeWidth(config.strokeWidth);
      stroke->setLineJoin(config.join);
      stroke->setLineCap(config.cap);
      stroke->setStrokeAlign(StrokeAlign::Outside);
      if (config.dashed) {
        stroke->setDashes({config.dashLength, config.dashGap});
        stroke->setDashOffset(config.dashLength * 0.5f);
        stroke->setDashAdaptive(true);
      }
      auto group = VectorGroup::Make();
      // Shift columns starting from the 3rd one rightward so the wide outside-stroke geometry
      // of column 2 (and the dense row-3 stars in subsequent cols) stays inside its own cell
      // band. Without this gap, large square-cap strokes from adjacent cells overlap visibly.
      auto extraShift = col >= 2 ? ExtraColShift : 0.0f;
      group->setPosition({static_cast<float>(col) * CellSize + CellSize * 0.5f + extraShift,
                          static_cast<float>(row) * CellSize + CellSize * 0.5f});
      group->setElements({shape, fill, stroke});
      contents.push_back(group);
    }
  }

  vectorLayer->setContents(contents);

  constexpr int Padding = 20;
  auto width = static_cast<int>(std::ceil(CellSize * ColCount + ExtraColShift + Padding * 2));
  auto height = static_cast<int>(std::ceil(CellSize * RowCount + Padding * 2));
  vectorLayer->setMatrix(Matrix::MakeTrans(Padding, Padding));

  auto background = SolidLayer::Make();
  background->setColor(Color::FromRGBA(46, 46, 46, 255));
  background->setWidth(static_cast<float>(width));
  background->setHeight(static_cast<float>(height));
  displayList->root()->addChild(background);
  displayList->root()->addChild(vectorLayer);

  auto surface = Surface::Make(context, width, height);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/DegenerateStroke"));
}

/**
 * Test Text::setTextBlob: replacing a Text's blob in place must update the rendered output on the
 * next draw, even though the parent VectorLayer keeps holding the same Text object. This verifies
 * the in-place blob swap (used by runtime text reshaping) invalidates the layer content correctly
 * without re-parenting or replacing the element.
 */
TGFX_TEST(VectorLayerTest, TextSetTextBlob) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 291, 120);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto displayList = std::make_unique<DisplayList>();
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 36.0f);

  auto blob = TextBlob::MakeFrom("Hello", font);
  auto textSpan = Text::Make(blob);
  textSpan->setPosition({50, 80});
  auto fill = MakeFillStyle(Color::Black());
  vectorLayer->setContents({textSpan, fill});
  displayList->root()->addChild(vectorLayer);

  // First render establishes the parent VectorLayer's hold on the Text object with "Hello".
  displayList->render(surface.get());

  // Swap the blob in place. The parent still holds the same textSpan object; only its blob changes.
  auto reshaped = TextBlob::MakeFrom("Reshaped", font);
  textSpan->setTextBlob(reshaped);
  ASSERT_EQ(textSpan->textBlob(), reshaped);

  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "VectorLayerTest/TextSetTextBlob"));
}

namespace {

constexpr float TestConicRootWeight = 0.70710678f;

struct TestPathSegment {
  PathVerb verb = PathVerb::Done;
  Point point = {};
  Point control = {};
  float conicWeight = 0.0f;
};

TestPathSegment MakeTestSegment(PathVerb verb, const Point& point,
                                const Point& control = Point::Zero(), float conicWeight = 0.0f) {
  TestPathSegment segment = {};
  segment.verb = verb;
  segment.point = point;
  segment.control = control;
  segment.conicWeight = conicWeight;
  return segment;
}

TestPathSegment SummarizeSegment(const Path::Segment& segment) {
  auto summary = TestPathSegment{};
  summary.verb = segment.verb;
  switch (segment.verb) {
    case PathVerb::Move:
      summary.point = segment.points[0];
      break;
    case PathVerb::Line:
      summary.point = segment.points[1];
      break;
    case PathVerb::Quad:
      summary.control = segment.points[1];
      summary.point = segment.points[2];
      break;
    case PathVerb::Conic:
      summary.control = segment.points[1];
      summary.point = segment.points[2];
      summary.conicWeight = segment.conicWeight;
      break;
    case PathVerb::Cubic:
      summary.control = segment.points[2];
      summary.point = segment.points[3];
      break;
    default:
      break;
  }
  return summary;
}

std::vector<TestPathSegment> SummarizePath(const Path& path) {
  auto summaries = std::vector<TestPathSegment>{};
  for (const auto& segment : path) {
    summaries.push_back(SummarizeSegment(segment));
  }
  return summaries;
}

void ExpectPathSummary(const Path& path, const std::vector<TestPathSegment>& expected) {
  auto actual = SummarizePath(path);
  ASSERT_EQ(actual.size(), expected.size());
  for (size_t index = 0; index < expected.size(); ++index) {
    EXPECT_EQ(actual[index].verb, expected[index].verb) << index;
    if (expected[index].verb == PathVerb::Close) {
      continue;
    }
    EXPECT_EQ(actual[index].point, expected[index].point) << index;
    if (expected[index].verb == PathVerb::Conic) {
      EXPECT_EQ(actual[index].control, expected[index].control) << index;
      EXPECT_NEAR(actual[index].conicWeight, expected[index].conicWeight, 1e-6f) << index;
    } else if (expected[index].verb == PathVerb::Quad || expected[index].verb == PathVerb::Cubic) {
      EXPECT_EQ(actual[index].control, expected[index].control) << index;
    }
  }
}

void ExpectPointNear(const Point& actual, const Point& expected, float tolerance = 0.02f) {
  EXPECT_NEAR(actual.x, expected.x, tolerance);
  EXPECT_NEAR(actual.y, expected.y, tolerance);
}

int CountMoveVerbs(const Path& path) {
  int count = 0;
  for (const auto& segment : path) {
    if (segment.verb == PathVerb::Move) {
      count++;
    }
  }
  return count;
}

Point LastPointOf(const Path& path) {
  Point point = {};
  EXPECT_TRUE(path.getLastPoint(&point));
  return point;
}

float MeasurePathLength(const Path& path) {
  auto measure = PathMeasure::MakeFrom(path);
  float length = 0.0f;
  do {
    length += measure->getLength();
  } while (measure->nextContour());
  return length;
}

void ExpectLineContour(const Path& path, const Point& start, const Point& end,
                       float tolerance = 0.02f) {
  auto summaries = SummarizePath(path);
  ASSERT_EQ(summaries.size(), 2U);
  EXPECT_EQ(summaries[0].verb, PathVerb::Move);
  EXPECT_EQ(summaries[1].verb, PathVerb::Line);
  ExpectPointNear(summaries[0].point, start, tolerance);
  ExpectPointNear(summaries[1].point, end, tolerance);
  EXPECT_FALSE(path.isLastContourClosed());
}

Path GetContentPath(const std::optional<StyledShape>& content) {
  EXPECT_TRUE(content.has_value());
  if (!content.has_value()) {
    return Path{};
  }
  EXPECT_TRUE(content->shape != nullptr);
  if (content->shape == nullptr) {
    return Path{};
  }
  return content->shape->getPath();
}

Path MakeOpenLinePath(const Point& start, const Point& end) {
  Path path = {};
  path.moveTo(start);
  path.lineTo(end);
  return path;
}

Path MakeMoveOnlyPath(const Point& point) {
  Path path = {};
  path.moveTo(point);
  return path;
}

Path MakeRectanglePath(const Rect& rect) {
  Path path = {};
  path.addRect(rect);
  return path;
}

std::shared_ptr<TrimPath> MakeTrimPath(TrimPathType type, float start, float end,
                                       float offset = 0.0f) {
  auto trim = TrimPath::Make();
  trim->setTrimType(type);
  trim->setStart(start);
  trim->setEnd(end);
  trim->setOffset(offset);
  return trim;
}

std::shared_ptr<ContentShapeVectorLayer> MakeStyledPathLayer(const Path& path,
                                                             const std::shared_ptr<TrimPath>& trim,
                                                             bool stroke) {
  auto shapePath = ShapePath::Make();
  shapePath->setPath(path);
  std::vector<std::shared_ptr<VectorElement>> contents = {shapePath};
  if (trim != nullptr) {
    contents.push_back(trim);
  }
  if (stroke) {
    contents.push_back(MakeStrokeStyle(Color::Black(), 6.0f));
  } else {
    contents.push_back(MakeFillStyle(Color::Black()));
  }
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents(std::move(contents));
  return layer;
}

std::shared_ptr<ContentShapeVectorLayer> MakeSlotLayer(
    const std::vector<Path>& paths, size_t opaqueIndex,
    const std::vector<std::shared_ptr<TrimPath>>& trims) {
  std::vector<std::shared_ptr<VectorElement>> contents = {};
  for (size_t index = 0; index < paths.size(); ++index) {
    auto shapePath = ShapePath::Make();
    shapePath->setPath(paths[index]);
    auto group = VectorGroup::Make();
    Color fillColor = index == opaqueIndex ? Color::Black() : Color::FromRGBA(0, 0, 0, 0);
    group->setElements({shapePath, MakeFillStyle(fillColor)});
    contents.push_back(group);
  }
  for (const auto& trim : trims) {
    contents.push_back(trim);
  }
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents(contents);
  return layer;
}

}  // namespace

TGFX_TEST(VectorLayerTest, RectangleContentShapeInvalidation) {
  auto rectangle = Rectangle::Make();
  rectangle->setPosition({100, 100});
  rectangle->setSize({80, 80});
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({rectangle, MakeFillStyle(Color::Black())});

  auto first = layer->getContentShapeForTesting();
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(first->shape != nullptr);
  const auto squarePath = first->shape->getPath();
  ExpectPathSummary(squarePath, {
                                    MakeTestSegment(PathVerb::Move, {140, 60}),
                                    MakeTestSegment(PathVerb::Line, {140, 140}),
                                    MakeTestSegment(PathVerb::Line, {60, 140}),
                                    MakeTestSegment(PathVerb::Line, {60, 60}),
                                    MakeTestSegment(PathVerb::Line, {140, 60}),
                                    MakeTestSegment(PathVerb::Close, Point::Zero()),
                                });
  EXPECT_EQ(squarePath.getBounds(), Rect::MakeLTRB(60, 60, 140, 140));
  EXPECT_EQ(first->getBounds(), Rect::MakeLTRB(60, 60, 140, 140));

  auto second = layer->getContentShapeForTesting();
  ASSERT_TRUE(second.has_value());
  ASSERT_TRUE(second->shape != nullptr);
  EXPECT_EQ(second->shape.get(), first->shape.get());
  EXPECT_EQ(second->shape->getPath(), squarePath);
  EXPECT_EQ(second->getBounds(), first->getBounds());

  rectangle->setRoundness({10, 20, 30, 40});
  auto rounded = layer->getContentShapeForTesting();
  ASSERT_TRUE(rounded.has_value());
  ASSERT_TRUE(rounded->shape != nullptr);
  const auto roundedPath = rounded->shape->getPath();
  ExpectPathSummary(
      roundedPath,
      {
          MakeTestSegment(PathVerb::Move, {140, 80}),
          MakeTestSegment(PathVerb::Line, {140, 110}),
          MakeTestSegment(PathVerb::Conic, {110, 140}, {140, 140}, TestConicRootWeight),
          MakeTestSegment(PathVerb::Line, {100, 140}),
          MakeTestSegment(PathVerb::Conic, {60, 100}, {60, 140}, TestConicRootWeight),
          MakeTestSegment(PathVerb::Line, {60, 70}),
          MakeTestSegment(PathVerb::Conic, {70, 60}, {60, 60}, TestConicRootWeight),
          MakeTestSegment(PathVerb::Line, {120, 60}),
          MakeTestSegment(PathVerb::Conic, {140, 80}, {140, 60}, TestConicRootWeight),
          MakeTestSegment(PathVerb::Close, Point::Zero()),
      });
  EXPECT_EQ(roundedPath.getBounds(), Rect::MakeLTRB(60, 60, 140, 140));
  EXPECT_NE(rounded->shape.get(), first->shape.get());

  rectangle->setRoundness(100.0f);
  auto oval = layer->getContentShapeForTesting();
  ASSERT_TRUE(oval.has_value());
  ASSERT_TRUE(oval->shape != nullptr);
  Rect ovalBounds = {};
  EXPECT_TRUE(oval->shape->getPath().isOval(&ovalBounds));
  EXPECT_EQ(ovalBounds, Rect::MakeLTRB(60, 60, 140, 140));
  EXPECT_EQ(oval->shape->getPath().getBounds(), Rect::MakeLTRB(60, 60, 140, 140));

  rectangle->setRoundness(0.0f);
  rectangle->setReversed(true);
  auto reversed = layer->getContentShapeForTesting();
  ASSERT_TRUE(reversed.has_value());
  ASSERT_TRUE(reversed->shape != nullptr);
  ExpectPathSummary(reversed->shape->getPath(), {
                                                    MakeTestSegment(PathVerb::Move, {140, 60}),
                                                    MakeTestSegment(PathVerb::Line, {60, 60}),
                                                    MakeTestSegment(PathVerb::Line, {60, 140}),
                                                    MakeTestSegment(PathVerb::Line, {140, 140}),
                                                    MakeTestSegment(PathVerb::Line, {140, 60}),
                                                    MakeTestSegment(PathVerb::Close, Point::Zero()),
                                                });

  rectangle->setReversed(false);
  rectangle->setSize({100, 40});
  auto resized = layer->getContentShapeForTesting();
  ASSERT_TRUE(resized.has_value());
  ASSERT_TRUE(resized->shape != nullptr);
  ExpectPathSummary(resized->shape->getPath(), {
                                                   MakeTestSegment(PathVerb::Move, {150, 80}),
                                                   MakeTestSegment(PathVerb::Line, {150, 120}),
                                                   MakeTestSegment(PathVerb::Line, {50, 120}),
                                                   MakeTestSegment(PathVerb::Line, {50, 80}),
                                                   MakeTestSegment(PathVerb::Line, {150, 80}),
                                                   MakeTestSegment(PathVerb::Close, Point::Zero()),
                                               });
  EXPECT_EQ(resized->shape->getPath().getBounds(), Rect::MakeLTRB(50, 80, 150, 120));

  rectangle->setPosition({0, 0});
  auto moved = layer->getContentShapeForTesting();
  ASSERT_TRUE(moved.has_value());
  ASSERT_TRUE(moved->shape != nullptr);
  ExpectPathSummary(moved->shape->getPath(), {
                                                 MakeTestSegment(PathVerb::Move, {50, -20}),
                                                 MakeTestSegment(PathVerb::Line, {50, 20}),
                                                 MakeTestSegment(PathVerb::Line, {-50, 20}),
                                                 MakeTestSegment(PathVerb::Line, {-50, -20}),
                                                 MakeTestSegment(PathVerb::Line, {50, -20}),
                                                 MakeTestSegment(PathVerb::Close, Point::Zero()),
                                             });
  EXPECT_EQ(moved->shape->getPath().getBounds(), Rect::MakeLTRB(-50, -20, 50, 20));

  rectangle->setPosition({100, 100});
  rectangle->setSize({100, std::numeric_limits<float>::quiet_NaN()});
  EXPECT_FALSE(layer->getContentShapeForTesting().has_value());
  rectangle->setSize({100, std::numeric_limits<float>::infinity()});
  EXPECT_FALSE(layer->getContentShapeForTesting().has_value());
  rectangle->setSize({100, 40});
  rectangle->setRoundness(std::numeric_limits<float>::quiet_NaN());
  EXPECT_FALSE(layer->getContentShapeForTesting().has_value());
  rectangle->setRoundness(0.0f);
  auto recovered = layer->getContentShapeForTesting();
  ASSERT_TRUE(recovered.has_value());
  ASSERT_TRUE(recovered->shape != nullptr);
  EXPECT_EQ(recovered->shape->getPath().getBounds(), Rect::MakeLTRB(50, 80, 150, 120));
}

TGFX_TEST(VectorLayerTest, FixedRectangleOutlineCacheWithTrim) {
  auto rectangle = Rectangle::Make();
  rectangle->setPosition({100, 100});
  rectangle->setSize({80, 80});
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({rectangle, MakeFillStyle(Color::Black())});
  auto base = layer->getContentShapeForTesting();
  ASSERT_TRUE(base.has_value());
  ASSERT_TRUE(base->shape != nullptr);
  const auto cachedShape = base->shape;
  const auto basePath = cachedShape->getPath();

  auto trim = MakeTrimPath(TrimPathType::Separate, 0.0f, 0.25f);
  layer->setContents({rectangle, trim, MakeFillStyle(Color::Black())});
  auto quarter = layer->getContentShapeForTesting();
  ASSERT_TRUE(quarter.has_value());
  ASSERT_TRUE(quarter->shape != nullptr);
  ExpectPathSummary(quarter->shape->getPath(), {
                                                   MakeTestSegment(PathVerb::Move, {140, 60}),
                                                   MakeTestSegment(PathVerb::Line, {140, 140}),
                                               });

  trim->setEnd(0.5f);
  auto half = layer->getContentShapeForTesting();
  ASSERT_TRUE(half.has_value());
  ASSERT_TRUE(half->shape != nullptr);
  ExpectPathSummary(half->shape->getPath(), {
                                                MakeTestSegment(PathVerb::Move, {140, 60}),
                                                MakeTestSegment(PathVerb::Line, {140, 140}),
                                                MakeTestSegment(PathVerb::Line, {60, 140}),
                                            });

  trim->setStart(0.0f);
  trim->setEnd(0.25f);
  trim->setOffset(90.0f);
  auto offset = layer->getContentShapeForTesting();
  ASSERT_TRUE(offset.has_value());
  ASSERT_TRUE(offset->shape != nullptr);
  const auto offsetPath = offset->shape->getPath();
  EXPECT_FALSE(offsetPath.isEmpty());
  EXPECT_FALSE(offsetPath.isLastContourClosed());
  EXPECT_EQ(CountMoveVerbs(offsetPath), 1);
  ExpectPointNear(LastPointOf(offsetPath), {60, 140});
  EXPECT_EQ(offsetPath.getBounds(), Rect::MakeLTRB(60, 140, 140, 140));

  trim->setTrimType(TrimPathType::Continuous);
  auto continuous = layer->getContentShapeForTesting();
  ASSERT_TRUE(continuous.has_value());
  ASSERT_TRUE(continuous->shape != nullptr);
  const auto continuousPath = continuous->shape->getPath();
  EXPECT_FALSE(continuousPath.isEmpty());
  EXPECT_FALSE(continuousPath.isLastContourClosed());
  EXPECT_EQ(CountMoveVerbs(continuousPath), 1);
  ExpectPointNear(LastPointOf(continuousPath), {60, 140});
  EXPECT_EQ(continuousPath.getBounds(), Rect::MakeLTRB(60, 140, 140, 140));

  layer->setContents({rectangle, MakeFillStyle(Color::Black())});
  auto restored = layer->getContentShapeForTesting();
  ASSERT_TRUE(restored.has_value());
  ASSERT_TRUE(restored->shape != nullptr);
  EXPECT_NE(restored->shape.get(), continuous->shape.get());
  EXPECT_EQ(restored->shape->getPath(), basePath);

  rectangle->setSize({100, 40});
  auto resized = layer->getContentShapeForTesting();
  ASSERT_TRUE(resized.has_value());
  ASSERT_TRUE(resized->shape != nullptr);
  EXPECT_NE(resized->shape.get(), cachedShape.get());
  EXPECT_EQ(resized->shape->getPath().getBounds(), Rect::MakeLTRB(50, 80, 150, 120));
}

TGFX_TEST(VectorLayerTest, TrimPathSeparateContentShapeUpdates) {
  const auto line = MakeOpenLinePath({0, 0}, {100, 0});
  auto shapePath = ShapePath::Make();
  shapePath->setPath(line);
  auto trim = MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f);
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({shapePath, trim, MakeFillStyle(Color::Black())});

  auto half = layer->getContentShapeForTesting();
  ASSERT_TRUE(half.has_value());
  ASSERT_TRUE(half->shape != nullptr);
  ExpectPathSummary(GetContentPath(half), {
                                              MakeTestSegment(PathVerb::Move, {0, 0}),
                                              MakeTestSegment(PathVerb::Line, {50, 0}),
                                          });
  EXPECT_EQ(half->shape->getPath().getBounds(), Rect::MakeLTRB(0, 0, 50, 0));

  trim->setStart(0.25f);
  trim->setEnd(0.75f);
  auto middle = layer->getContentShapeForTesting();
  ASSERT_TRUE(middle.has_value());
  ASSERT_TRUE(middle->shape != nullptr);
  ExpectPathSummary(middle->shape->getPath(), {
                                                  MakeTestSegment(PathVerb::Move, {25, 0}),
                                                  MakeTestSegment(PathVerb::Line, {75, 0}),
                                              });

  trim->setStart(0.5f);
  trim->setEnd(0.5f);
  auto empty = layer->getContentShapeForTesting();
  ASSERT_TRUE(empty.has_value());
  ASSERT_TRUE(empty->shape != nullptr);
  EXPECT_TRUE(empty->shape->getPath().isEmpty());

  trim->setEnd(1.0f);
  auto secondHalf = layer->getContentShapeForTesting();
  ASSERT_TRUE(secondHalf.has_value());
  ASSERT_TRUE(secondHalf->shape != nullptr);
  ExpectPathSummary(secondHalf->shape->getPath(), {
                                                      MakeTestSegment(PathVerb::Move, {50, 0}),
                                                      MakeTestSegment(PathVerb::Line, {100, 0}),
                                                  });

  trim->setStart(0.0f);
  trim->setEnd(1.0f);
  auto full = layer->getContentShapeForTesting();
  ASSERT_TRUE(full.has_value());
  ASSERT_TRUE(full->shape != nullptr);
  ExpectPathSummary(full->shape->getPath(), {
                                                MakeTestSegment(PathVerb::Move, {0, 0}),
                                                MakeTestSegment(PathVerb::Line, {100, 0}),
                                            });

  trim->setStart(1.0f);
  trim->setEnd(0.0f);
  auto reversedFull = layer->getContentShapeForTesting();
  ASSERT_TRUE(reversedFull.has_value());
  ASSERT_TRUE(reversedFull->shape != nullptr);
  ExpectPathSummary(reversedFull->shape->getPath(), {
                                                        MakeTestSegment(PathVerb::Move, {100, 0}),
                                                        MakeTestSegment(PathVerb::Line, {0, 0}),
                                                    });

  trim->setStart(0.0f);
  trim->setEnd(0.25f);
  trim->setOffset(90.0f);
  auto offset = layer->getContentShapeForTesting();
  ASSERT_TRUE(offset.has_value());
  ASSERT_TRUE(offset->shape != nullptr);
  ExpectPathSummary(offset->shape->getPath(), {
                                                  MakeTestSegment(PathVerb::Move, {25, 0}),
                                                  MakeTestSegment(PathVerb::Line, {50, 0}),
                                              });
  const auto separateOffsetPath = offset->shape->getPath();

  trim->setTrimType(TrimPathType::Continuous);
  auto continuousOffset = layer->getContentShapeForTesting();
  ASSERT_TRUE(continuousOffset.has_value());
  ASSERT_TRUE(continuousOffset->shape != nullptr);
  EXPECT_EQ(continuousOffset->shape->getPath(), separateOffsetPath);

  const std::vector<PathFillType> fillTypes = {PathFillType::Winding, PathFillType::EvenOdd,
                                               PathFillType::InverseWinding,
                                               PathFillType::InverseEvenOdd};
  for (const auto fillType : fillTypes) {
    auto filledPath = line;
    filledPath.setFillType(fillType);
    auto filledLayer =
        MakeStyledPathLayer(filledPath, MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f), false);
    auto filledContent = filledLayer->getContentShapeForTesting();
    ASSERT_TRUE(filledContent.has_value());
    ASSERT_TRUE(filledContent->shape != nullptr);
    const auto resultPath = filledContent->shape->getPath();
    EXPECT_EQ(resultPath.getFillType(), fillType);
    ExpectPathSummary(resultPath, {
                                      MakeTestSegment(PathVerb::Move, {0, 0}),
                                      MakeTestSegment(PathVerb::Line, {50, 0}),
                                  });
  }

  trim->setTrimType(TrimPathType::Separate);
  trim->setOffset(0.0f);
  trim->setStart(0.0f);
  trim->setEnd(0.5f);
  const auto nan = std::numeric_limits<float>::quiet_NaN();
  const auto inf = std::numeric_limits<float>::infinity();
  const auto maxValue = std::numeric_limits<float>::max();
  const std::vector<TestPathSegment> fullLine = {MakeTestSegment(PathVerb::Move, {0, 0}),
                                                 MakeTestSegment(PathVerb::Line, {100, 0})};

  trim->setStart(nan);
  auto invalidStart = layer->getContentShapeForTesting();
  ASSERT_TRUE(invalidStart.has_value());
  ASSERT_TRUE(invalidStart->shape != nullptr);
  ExpectPathSummary(invalidStart->shape->getPath(), fullLine);

  trim->setStart(0.0f);
  trim->setEnd(inf);
  auto invalidEnd = layer->getContentShapeForTesting();
  ASSERT_TRUE(invalidEnd.has_value());
  ASSERT_TRUE(invalidEnd->shape != nullptr);
  ExpectPathSummary(invalidEnd->shape->getPath(), fullLine);

  trim->setEnd(0.5f);
  trim->setOffset(inf);
  auto invalidOffset = layer->getContentShapeForTesting();
  ASSERT_TRUE(invalidOffset.has_value());
  ASSERT_TRUE(invalidOffset->shape != nullptr);
  ExpectPathSummary(invalidOffset->shape->getPath(), fullLine);

  trim->setOffset(maxValue);
  trim->setStart(maxValue);
  auto overflowStart = layer->getContentShapeForTesting();
  ASSERT_TRUE(overflowStart.has_value());
  ASSERT_TRUE(overflowStart->shape != nullptr);
  ExpectPathSummary(overflowStart->shape->getPath(), fullLine);

  trim->setOffset(0.0f);
  trim->setStart(-maxValue);
  trim->setEnd(maxValue);
  auto overflowRange = layer->getContentShapeForTesting();
  ASSERT_TRUE(overflowRange.has_value());
  ASSERT_TRUE(overflowRange->shape != nullptr);
  ExpectPathSummary(overflowRange->shape->getPath(), fullLine);

  trim->setStart(0.0f);
  trim->setEnd(0.5f);
  auto restoredSeparate = layer->getContentShapeForTesting();
  ASSERT_TRUE(restoredSeparate.has_value());
  ASSERT_TRUE(restoredSeparate->shape != nullptr);
  ExpectPathSummary(restoredSeparate->shape->getPath(),
                    {
                        MakeTestSegment(PathVerb::Move, {0, 0}),
                        MakeTestSegment(PathVerb::Line, {50, 0}),
                    });

  trim->setTrimType(TrimPathType::Continuous);
  trim->setStart(nan);
  auto continuousInvalidStart = layer->getContentShapeForTesting();
  ASSERT_TRUE(continuousInvalidStart.has_value());
  ASSERT_TRUE(continuousInvalidStart->shape != nullptr);
  ExpectPathSummary(continuousInvalidStart->shape->getPath(), fullLine);

  trim->setStart(0.0f);
  trim->setEnd(inf);
  auto continuousInvalidEnd = layer->getContentShapeForTesting();
  ASSERT_TRUE(continuousInvalidEnd.has_value());
  ASSERT_TRUE(continuousInvalidEnd->shape != nullptr);
  ExpectPathSummary(continuousInvalidEnd->shape->getPath(), fullLine);

  trim->setEnd(0.5f);
  trim->setOffset(inf);
  auto continuousInvalidOffset = layer->getContentShapeForTesting();
  ASSERT_TRUE(continuousInvalidOffset.has_value());
  ASSERT_TRUE(continuousInvalidOffset->shape != nullptr);
  ExpectPathSummary(continuousInvalidOffset->shape->getPath(), fullLine);

  trim->setOffset(maxValue);
  trim->setStart(maxValue);
  auto continuousOverflowStart = layer->getContentShapeForTesting();
  ASSERT_TRUE(continuousOverflowStart.has_value());
  ASSERT_TRUE(continuousOverflowStart->shape != nullptr);
  ExpectPathSummary(continuousOverflowStart->shape->getPath(), fullLine);

  trim->setOffset(0.0f);
  trim->setStart(-maxValue);
  trim->setEnd(maxValue);
  auto continuousOverflowRange = layer->getContentShapeForTesting();
  ASSERT_TRUE(continuousOverflowRange.has_value());
  ASSERT_TRUE(continuousOverflowRange->shape != nullptr);
  ExpectPathSummary(continuousOverflowRange->shape->getPath(), fullLine);

  trim->setStart(0.0f);
  trim->setEnd(0.5f);
  auto restoredContinuous = layer->getContentShapeForTesting();
  ASSERT_TRUE(restoredContinuous.has_value());
  ASSERT_TRUE(restoredContinuous->shape != nullptr);
  ExpectPathSummary(restoredContinuous->shape->getPath(),
                    {
                        MakeTestSegment(PathVerb::Move, {0, 0}),
                        MakeTestSegment(PathVerb::Line, {50, 0}),
                    });

  Path nonFinitePath = line;
  nonFinitePath.lineTo(nan, 0);
  auto nonFiniteShapePath = ShapePath::Make();
  nonFiniteShapePath->setPath(nonFinitePath);
  auto separateLayer = ContentShapeVectorLayer::Make();
  separateLayer->setContents({nonFiniteShapePath, MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f),
                              MakeFillStyle(Color::Black())});
  auto separateNonFinite = separateLayer->getContentShapeForTesting();
  ASSERT_TRUE(separateNonFinite.has_value());
  ASSERT_TRUE(separateNonFinite->shape != nullptr);
  EXPECT_TRUE(separateNonFinite->shape->getPath().isEmpty());
  EXPECT_TRUE(nonFiniteShapePath->path().isSame(nonFinitePath));
  EXPECT_FALSE(nonFiniteShapePath->path().isEmpty());

  auto nonFiniteContinuousShapePath = ShapePath::Make();
  nonFiniteContinuousShapePath->setPath(nonFinitePath);
  auto continuousLayer = ContentShapeVectorLayer::Make();
  continuousLayer->setContents({nonFiniteContinuousShapePath,
                                MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f),
                                MakeFillStyle(Color::Black())});
  EXPECT_FALSE(continuousLayer->getContentShapeForTesting().has_value());
  EXPECT_TRUE(nonFiniteContinuousShapePath->path().isSame(nonFinitePath));
  EXPECT_FALSE(nonFiniteContinuousShapePath->path().isEmpty());
}

TGFX_TEST(VectorLayerTest, TrimPathContinuousSlotMapping) {
  const auto pathA = MakeOpenLinePath({0, 0}, {100, 0});
  const auto pathB = MakeOpenLinePath({10, 50}, {310, 50});
  const std::vector<Path> paths = {pathA, pathB};

  auto halfSlot0 = MakeSlotLayer(paths, 0, {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  auto halfSlot0Content = halfSlot0->getContentShapeForTesting();
  ASSERT_TRUE(halfSlot0Content.has_value());
  ASSERT_TRUE(halfSlot0Content->shape != nullptr);
  ExpectLineContour(halfSlot0Content->shape->getPath(), {0, 0}, {100, 0}, 0.001f);

  auto halfSlot1 = MakeSlotLayer(paths, 1, {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  auto halfSlot1Content = halfSlot1->getContentShapeForTesting();
  ASSERT_TRUE(halfSlot1Content.has_value());
  ASSERT_TRUE(halfSlot1Content->shape != nullptr);
  ExpectLineContour(halfSlot1Content->shape->getPath(), {10, 50}, {110, 50});

  auto reverseSlot1 = MakeSlotLayer(paths, 1, {MakeTrimPath(TrimPathType::Continuous, 0.5f, 0.0f)});
  auto reverseContent = reverseSlot1->getContentShapeForTesting();
  ASSERT_TRUE(reverseContent.has_value());
  ASSERT_TRUE(reverseContent->shape != nullptr);
  const auto reversePath = reverseContent->shape->getPath();
  ExpectLineContour(reversePath, {110, 50}, {10, 50});
  auto reverseContentAgain = reverseSlot1->getContentShapeForTesting();
  ASSERT_TRUE(reverseContentAgain.has_value());
  ASSERT_TRUE(reverseContentAgain->shape != nullptr);
  EXPECT_EQ(reverseContentAgain->shape->getPath(), reversePath);
  EXPECT_EQ(reverseContentAgain->getBounds(), reverseContent->getBounds());

  auto reverseSlot0 = MakeSlotLayer(paths, 0, {MakeTrimPath(TrimPathType::Continuous, 0.5f, 0.0f)});
  auto reverseSlot0Content = reverseSlot0->getContentShapeForTesting();
  ASSERT_TRUE(reverseSlot0Content.has_value());
  ASSERT_TRUE(reverseSlot0Content->shape != nullptr);
  ExpectLineContour(reverseSlot0Content->shape->getPath(), {100, 0}, {0, 0}, 0.001f);

  auto reverseQuarterPath =
      MakeSlotLayer(paths, 1, {MakeTrimPath(TrimPathType::Continuous, 0.75f, 0.25f)});
  auto reverseQuarterContent = reverseQuarterPath->getContentShapeForTesting();
  ASSERT_TRUE(reverseQuarterContent.has_value());
  ASSERT_TRUE(reverseQuarterContent->shape != nullptr);
  ExpectLineContour(reverseQuarterContent->shape->getPath(), {210, 50}, {10, 50});
  auto droppedReverseSlot =
      MakeSlotLayer(paths, 0, {MakeTrimPath(TrimPathType::Continuous, 0.75f, 0.25f)});
  EXPECT_FALSE(droppedReverseSlot->getContentShapeForTesting().has_value());

  auto fullReverseSlot0 =
      MakeSlotLayer(paths, 0, {MakeTrimPath(TrimPathType::Continuous, 1.0f, 0.0f)});
  auto fullReverseSlot0Content = fullReverseSlot0->getContentShapeForTesting();
  ASSERT_TRUE(fullReverseSlot0Content.has_value());
  ASSERT_TRUE(fullReverseSlot0Content->shape != nullptr);
  ExpectLineContour(fullReverseSlot0Content->shape->getPath(), {100, 0}, {0, 0}, 0.001f);
  auto fullReverseSlot1 =
      MakeSlotLayer(paths, 1, {MakeTrimPath(TrimPathType::Continuous, 1.0f, 0.0f)});
  auto fullReverseSlot1Content = fullReverseSlot1->getContentShapeForTesting();
  ASSERT_TRUE(fullReverseSlot1Content.has_value());
  ASSERT_TRUE(fullReverseSlot1Content->shape != nullptr);
  ExpectLineContour(fullReverseSlot1Content->shape->getPath(), {310, 50}, {10, 50}, 0.001f);

  auto wrapSlot0 = MakeSlotLayer(paths, 0, {MakeTrimPath(TrimPathType::Continuous, 0.75f, 1.25f)});
  auto wrapSlot0Content = wrapSlot0->getContentShapeForTesting();
  ASSERT_TRUE(wrapSlot0Content.has_value());
  ASSERT_TRUE(wrapSlot0Content->shape != nullptr);
  ExpectLineContour(wrapSlot0Content->shape->getPath(), {0, 0}, {100, 0}, 0.001f);
  auto wrapSlot1 = MakeSlotLayer(paths, 1, {MakeTrimPath(TrimPathType::Continuous, 0.75f, 1.25f)});
  auto wrapSlot1Content = wrapSlot1->getContentShapeForTesting();
  ASSERT_TRUE(wrapSlot1Content.has_value());
  ASSERT_TRUE(wrapSlot1Content->shape != nullptr);
  ExpectLineContour(wrapSlot1Content->shape->getPath(), {210, 50}, {310, 50});

  const auto rectPath = MakeRectanglePath(Rect::MakeWH(100, 100));
  auto singleWrapLayer =
      MakeStyledPathLayer(rectPath, MakeTrimPath(TrimPathType::Continuous, 0.75f, 1.25f), false);
  auto singleWrapContent = singleWrapLayer->getContentShapeForTesting();
  ASSERT_TRUE(singleWrapContent.has_value());
  ASSERT_TRUE(singleWrapContent->shape != nullptr);
  const auto singleWrapPath = singleWrapContent->shape->getPath();
  ASSERT_FALSE(singleWrapPath.isEmpty());
  EXPECT_EQ(CountMoveVerbs(singleWrapPath), 1);
  EXPECT_FALSE(singleWrapPath.isLastContourClosed());
  EXPECT_EQ(singleWrapPath.getBounds(), Rect::MakeWH(100, 100));
  EXPECT_NEAR(MeasurePathLength(singleWrapPath), 200.0f, 0.05f);
  const auto singleWrapSummaries = SummarizePath(singleWrapPath);
  ASSERT_FALSE(singleWrapSummaries.empty());
  ExpectPointNear(singleWrapSummaries[0].point, {0, 100});
  ExpectPointNear(LastPointOf(singleWrapPath), {100, 0});

  const auto zeroPath = MakeMoveOnlyPath({5, 5});
  const std::vector<Path> zeroPaths = {zeroPath, pathA, pathB};
  auto zeroSlotLayer =
      MakeSlotLayer(zeroPaths, 0, {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  auto zeroContent = zeroSlotLayer->getContentShapeForTesting();
  ASSERT_TRUE(zeroContent.has_value());
  ASSERT_TRUE(zeroContent->shape != nullptr);
  const auto zeroResultPath = zeroContent->shape->getPath();
  EXPECT_FALSE(zeroResultPath.isEmpty());
  EXPECT_EQ(zeroResultPath.countPoints(), 1);
  EXPECT_EQ(zeroResultPath.countVerbs(), 1);
  EXPECT_EQ(LastPointOf(zeroResultPath), Point::Make(5, 5));
  auto zeroSlotNext =
      MakeSlotLayer(zeroPaths, 1, {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  auto zeroSlotNextContent = zeroSlotNext->getContentShapeForTesting();
  ASSERT_TRUE(zeroSlotNextContent.has_value());
  ASSERT_TRUE(zeroSlotNextContent->shape != nullptr);
  ExpectLineContour(zeroSlotNextContent->shape->getPath(), {0, 0}, {100, 0}, 0.001f);
  auto zeroSlotLast =
      MakeSlotLayer(zeroPaths, 2, {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  auto zeroSlotLastContent = zeroSlotLast->getContentShapeForTesting();
  ASSERT_TRUE(zeroSlotLastContent.has_value());
  ASSERT_TRUE(zeroSlotLastContent->shape != nullptr);
  ExpectLineContour(zeroSlotLastContent->shape->getPath(), {10, 50}, {110, 50});

  auto dropFirst = MakeSlotLayer(paths, 0, {MakeTrimPath(TrimPathType::Continuous, 0.5f, 1.0f)});
  EXPECT_FALSE(dropFirst->getContentShapeForTesting().has_value());
  auto keepSecond = MakeSlotLayer(paths, 1, {MakeTrimPath(TrimPathType::Continuous, 0.5f, 1.0f)});
  auto keepSecondContent = keepSecond->getContentShapeForTesting();
  ASSERT_TRUE(keepSecondContent.has_value());
  ASSERT_TRUE(keepSecondContent->shape != nullptr);
  ExpectLineContour(keepSecondContent->shape->getPath(), {110, 50}, {310, 50});

  const auto pathC = MakeOpenLinePath({0, 0}, {300, 0});
  const auto pathD = MakeOpenLinePath({0, 0}, {100, 0});
  const std::vector<Path> chainedPaths = {pathC, pathD};
  auto chainedSlot0 = MakeSlotLayer(chainedPaths, 0,
                                    {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.25f),
                                     MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  auto chainedSlot0Content = chainedSlot0->getContentShapeForTesting();
  ASSERT_TRUE(chainedSlot0Content.has_value());
  ASSERT_TRUE(chainedSlot0Content->shape != nullptr);
  ExpectLineContour(chainedSlot0Content->shape->getPath(), {0, 0}, {50, 0});
  auto chainedSlot1 = MakeSlotLayer(chainedPaths, 1,
                                    {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.25f),
                                     MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  EXPECT_FALSE(chainedSlot1->getContentShapeForTesting().has_value());

  const auto nan = std::numeric_limits<float>::quiet_NaN();
  auto invalidSlot0 = MakeSlotLayer(paths, 0, {MakeTrimPath(TrimPathType::Continuous, nan, 0.5f)});
  auto invalidSlot0Content = invalidSlot0->getContentShapeForTesting();
  ASSERT_TRUE(invalidSlot0Content.has_value());
  ASSERT_TRUE(invalidSlot0Content->shape != nullptr);
  ExpectLineContour(invalidSlot0Content->shape->getPath(), {0, 0}, {100, 0}, 0.001f);
  auto invalidSlot1 = MakeSlotLayer(paths, 1, {MakeTrimPath(TrimPathType::Continuous, nan, 0.5f)});
  auto invalidSlot1Content = invalidSlot1->getContentShapeForTesting();
  ASSERT_TRUE(invalidSlot1Content.has_value());
  ASSERT_TRUE(invalidSlot1Content->shape != nullptr);
  ExpectLineContour(invalidSlot1Content->shape->getPath(), {10, 50}, {310, 50}, 0.001f);
}

TGFX_TEST(VectorLayerTest, TrimPathContinuousContentShapeComparison) {
  const auto rectPath = MakeRectanglePath(Rect::MakeWH(100, 100));
  auto noTrimLayer = MakeStyledPathLayer(rectPath, nullptr, false);
  auto separateLayer =
      MakeStyledPathLayer(rectPath, MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f), false);
  auto continuousLayer =
      MakeStyledPathLayer(rectPath, MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f), false);

  auto noTrimContent = noTrimLayer->getContentShapeForTesting();
  ASSERT_TRUE(noTrimContent.has_value());
  ASSERT_TRUE(noTrimContent->shape != nullptr);
  const auto noTrimPath = noTrimContent->shape->getPath();
  EXPECT_EQ(CountMoveVerbs(noTrimPath), 1);
  EXPECT_TRUE(noTrimPath.isLastContourClosed());
  EXPECT_EQ(noTrimPath.getBounds(), Rect::MakeWH(100, 100));
  EXPECT_NEAR(MeasurePathLength(noTrimPath), 400.0f, 0.05f);
  EXPECT_EQ(noTrimContent->getBounds(), Rect::MakeWH(100, 100));

  auto separateContent = separateLayer->getContentShapeForTesting();
  ASSERT_TRUE(separateContent.has_value());
  ASSERT_TRUE(separateContent->shape != nullptr);
  const auto separatePath = separateContent->shape->getPath();
  EXPECT_EQ(CountMoveVerbs(separatePath), 1);
  EXPECT_FALSE(separatePath.isLastContourClosed());
  EXPECT_NEAR(MeasurePathLength(separatePath), 200.0f, 0.05f);
  ExpectPointNear(LastPointOf(separatePath), {100, 100});
  EXPECT_NE(separatePath, noTrimPath);

  auto continuousContent = continuousLayer->getContentShapeForTesting();
  ASSERT_TRUE(continuousContent.has_value());
  ASSERT_TRUE(continuousContent->shape != nullptr);
  const auto continuousPath = continuousContent->shape->getPath();
  EXPECT_EQ(continuousPath, separatePath);
  EXPECT_EQ(continuousContent->getBounds(), Rect::MakeWH(100, 100));
  auto repeatedContent = continuousLayer->getContentShapeForTesting();
  ASSERT_TRUE(repeatedContent.has_value());
  ASSERT_TRUE(repeatedContent->shape != nullptr);
  EXPECT_EQ(repeatedContent->shape->getPath(), continuousPath);
  EXPECT_EQ(repeatedContent->getBounds(), continuousContent->getBounds());

  auto strokeLayer =
      MakeStyledPathLayer(rectPath, MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f), true);
  auto strokeContent = strokeLayer->getContentShapeForTesting();
  ASSERT_TRUE(strokeContent.has_value());
  ASSERT_TRUE(strokeContent->shape != nullptr);
  EXPECT_EQ(strokeContent->type, StyledShapeType::Stroke);
  EXPECT_FLOAT_EQ(strokeContent->strokeWidth, 6.0f);
  EXPECT_EQ(strokeContent->strokeAlign, StrokeAlign::Center);
  EXPECT_EQ(strokeContent->shape->getPath(), continuousPath);
  EXPECT_EQ(strokeContent->getBounds(), Rect::MakeLTRB(-3, -3, 103, 103));

  const auto pathA = MakeOpenLinePath({0, 0}, {100, 0});
  const auto pathB = MakeOpenLinePath({10, 50}, {310, 50});
  const std::vector<Path> paths = {pathA, pathB};
  auto continuousSlot0 =
      MakeSlotLayer(paths, 0, {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  auto continuousSlot0Content = continuousSlot0->getContentShapeForTesting();
  ASSERT_TRUE(continuousSlot0Content.has_value());
  ASSERT_TRUE(continuousSlot0Content->shape != nullptr);
  const auto continuousSlot0Path = continuousSlot0Content->shape->getPath();
  ExpectLineContour(continuousSlot0Path, {0, 0}, {100, 0}, 0.001f);

  auto separateA =
      MakeStyledPathLayer(pathA, MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f), false);
  auto separateAContent = separateA->getContentShapeForTesting();
  ASSERT_TRUE(separateAContent.has_value());
  ASSERT_TRUE(separateAContent->shape != nullptr);
  const auto separateAPath = separateAContent->shape->getPath();
  ExpectLineContour(separateAPath, {0, 0}, {50, 0});
  EXPECT_NEAR(continuousSlot0Path.getBounds().width(), 100.0f, 0.01f);
  EXPECT_NEAR(separateAPath.getBounds().width(), 50.0f, 0.01f);

  auto continuousSlot1 =
      MakeSlotLayer(paths, 1, {MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f)});
  auto continuousSlot1Content = continuousSlot1->getContentShapeForTesting();
  ASSERT_TRUE(continuousSlot1Content.has_value());
  ASSERT_TRUE(continuousSlot1Content->shape != nullptr);
  const auto continuousSlot1Path = continuousSlot1Content->shape->getPath();
  ExpectLineContour(continuousSlot1Path, {10, 50}, {110, 50});

  auto separateB =
      MakeStyledPathLayer(pathB, MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f), false);
  auto separateBContent = separateB->getContentShapeForTesting();
  ASSERT_TRUE(separateBContent.has_value());
  ASSERT_TRUE(separateBContent->shape != nullptr);
  const auto separateBPath = separateBContent->shape->getPath();
  ExpectLineContour(separateBPath, {10, 50}, {160, 50});
  EXPECT_NEAR(continuousSlot1Path.getBounds().width(), 100.0f, 0.01f);
  EXPECT_NEAR(separateBPath.getBounds().width(), 150.0f, 0.01f);

  auto noTrimB = MakeStyledPathLayer(pathB, nullptr, false);
  auto noTrimBContent = noTrimB->getContentShapeForTesting();
  ASSERT_TRUE(noTrimBContent.has_value());
  ASSERT_TRUE(noTrimBContent->shape != nullptr);
  ExpectLineContour(noTrimBContent->shape->getPath(), {10, 50}, {310, 50}, 0.001f);
}

TGFX_TEST(VectorLayerTest, TrimPathDocumentOrder) {
  const auto line = MakeOpenLinePath({0, 0}, {100, 0});

  auto firstShape = ShapePath::Make();
  firstShape->setPath(line);
  auto firstLayer = ContentShapeVectorLayer::Make();
  firstLayer->setContents({firstShape, MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f),
                           MakeTrimPath(TrimPathType::Separate, 0.5f, 1.0f),
                           MakeFillStyle(Color::Black())});
  auto firstContent = firstLayer->getContentShapeForTesting();
  ASSERT_TRUE(firstContent.has_value());
  ASSERT_TRUE(firstContent->shape != nullptr);
  ExpectPathSummary(firstContent->shape->getPath(), {
                                                        MakeTestSegment(PathVerb::Move, {25, 0}),
                                                        MakeTestSegment(PathVerb::Line, {50, 0}),
                                                    });

  auto secondShape = ShapePath::Make();
  secondShape->setPath(line);
  auto secondLayer = ContentShapeVectorLayer::Make();
  secondLayer->setContents({secondShape, MakeTrimPath(TrimPathType::Separate, 0.5f, 1.0f),
                            MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f),
                            MakeFillStyle(Color::Black())});
  auto secondContent = secondLayer->getContentShapeForTesting();
  ASSERT_TRUE(secondContent.has_value());
  ASSERT_TRUE(secondContent->shape != nullptr);
  ExpectPathSummary(secondContent->shape->getPath(), {
                                                         MakeTestSegment(PathVerb::Move, {50, 0}),
                                                         MakeTestSegment(PathVerb::Line, {75, 0}),
                                                     });
}

namespace {

std::shared_ptr<Polystar> MakeSharedTestStar(const Point& position, float outerRadius,
                                             float innerRadius, float rotation, int pointCount) {
  auto star = Polystar::Make();
  star->setPosition(position);
  star->setPolystarType(PolystarType::Star);
  star->setPointCount(static_cast<float>(pointCount));
  star->setOuterRadius(outerRadius);
  star->setInnerRadius(innerRadius);
  star->setRotation(rotation);
  return star;
}

class FallbackOnlyElement final : public VectorElement {
 public:
  FallbackOnlyElement() = default;

  static std::shared_ptr<FallbackOnlyElement> Make() {
    return std::shared_ptr<FallbackOnlyElement>(new FallbackOnlyElement());
  }

 protected:
  Type type() const override {
    return static_cast<Type>(255);
  }

  void apply(VectorContext* /*context*/) override {
  }
};

// The shared adapter rejects unknown element types, so appending this no-op element forces a
// layer onto the VectorElement::apply path.
std::vector<std::shared_ptr<VectorElement>> ForceElementPathFallback(
    std::vector<std::shared_ptr<VectorElement>> contents) {
  contents.push_back(FallbackOnlyElement::Make());
  return contents;
}

std::shared_ptr<VectorSharedCache> GetSharedCacheForTesting(VectorLayer* layer) {
  std::shared_ptr<VectorSharedCache> cache = nullptr;
  TGFX_PRIVATE_ACCESS(cache = layer->sharedCache;)
  (void)layer;
  return cache;
}

std::optional<std::vector<uint8_t>> RenderDisplayListToPixels(Context* context,
                                                              DisplayList* displayList, int width,
                                                              int height) {
  auto surface = Surface::Make(context, width, height);
  if (surface == nullptr) {
    return std::nullopt;
  }
  surface->getCanvas()->clear(Color::White());
  displayList->render(surface.get(), false);
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0);
  if (!surface->readPixels(info, pixels.data())) {
    return std::nullopt;
  }
  return pixels;
}

std::optional<std::vector<uint8_t>> RenderVectorLayerToPixels(
    Context* context, const std::shared_ptr<VectorLayer>& layer, int width, int height) {
  auto displayList = std::make_unique<DisplayList>();
  displayList->root()->addChild(layer);
  return RenderDisplayListToPixels(context, displayList.get(), width, height);
}

std::optional<std::vector<uint8_t>> RenderVectorContentsToPixels(
    Context* context, const std::vector<std::shared_ptr<VectorElement>>& contents, int width,
    int height) {
  auto layer = VectorLayer::Make();
  layer->setContents(contents);
  return RenderVectorLayerToPixels(context, layer, width, height);
}

int CountNonWhitePixels(const std::vector<uint8_t>& pixels) {
  int count = 0;
  for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
    if (pixels[i] != 255 || pixels[i + 1] != 255 || pixels[i + 2] != 255 || pixels[i + 3] != 255) {
      ++count;
    }
  }
  return count;
}

void ExpectRenderedPixelsNear(const std::vector<uint8_t>& expected,
                              const std::vector<uint8_t>& actual, int tolerance) {
  ASSERT_EQ(expected.size(), actual.size());
  int maxDifference = 0;
  size_t differingPixels = 0;
  for (size_t i = 0; i + 3 < expected.size(); i += 4) {
    int pixelDifference = 0;
    for (size_t channel = 0; channel < 4; ++channel) {
      const int difference =
          std::abs(static_cast<int>(expected[i + channel]) - static_cast<int>(actual[i + channel]));
      pixelDifference = std::max(pixelDifference, difference);
    }
    maxDifference = std::max(maxDifference, pixelDifference);
    if (pixelDifference > tolerance) {
      ++differingPixels;
    }
  }
  EXPECT_EQ(differingPixels, 0U);
  EXPECT_LE(maxDifference, tolerance);
}

void RenderSharedAndExpectFallbackMatch(Context* context,
                                        const std::vector<std::shared_ptr<VectorElement>>& contents,
                                        int width, int height,
                                        std::shared_ptr<VectorSharedCache>* outCache,
                                        std::vector<uint8_t>* outPixels, int tolerance = 2) {
  auto sharedLayer = VectorLayer::Make();
  sharedLayer->setContents(contents);
  auto sharedPixels = RenderVectorLayerToPixels(context, sharedLayer, width, height);
  ASSERT_TRUE(sharedPixels.has_value());
  auto cache = GetSharedCacheForTesting(sharedLayer.get());
  EXPECT_NE(cache, nullptr);
  auto fallbackLayer = VectorLayer::Make();
  fallbackLayer->setContents(ForceElementPathFallback(contents));
  auto fallbackPixels = RenderVectorLayerToPixels(context, fallbackLayer, width, height);
  ASSERT_TRUE(fallbackPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(fallbackLayer.get()), nullptr);
  EXPECT_GT(CountNonWhitePixels(*sharedPixels), 0);
  ExpectRenderedPixelsNear(*fallbackPixels, *sharedPixels, tolerance);
  if (outCache != nullptr) {
    *outCache = cache;
  }
  if (outPixels != nullptr) {
    *outPixels = *sharedPixels;
  }
}

void ExpectSharedBranchMatchesFallback(Context* context,
                                       const std::vector<std::shared_ptr<VectorElement>>& contents,
                                       int width, int height, int tolerance = 2) {
  RenderSharedAndExpectFallbackMatch(context, contents, width, height, nullptr, nullptr, tolerance);
}

void RecordSharedSlotPointers(const VectorSharedCache& cache, std::vector<const Shape*>* shapes,
                              std::vector<const VectorSharedRecipe*>* recipes) {
  shapes->clear();
  recipes->clear();
  shapes->reserve(cache.slots.size());
  recipes->reserve(cache.slots.size());
  for (const auto& slot : cache.slots) {
    shapes->push_back(slot.shape.get());
    recipes->push_back(slot.recipe.get());
  }
}

void ExpectSharedReevaluationReusesSlots(ContentShapeVectorLayer* layer,
                                         const std::shared_ptr<VectorSharedCache>& baseline,
                                         const std::vector<const Shape*>& shapes,
                                         const std::vector<const VectorSharedRecipe*>& recipes) {
  ASSERT_NE(layer, nullptr);
  ASSERT_NE(baseline, nullptr);
  ASSERT_NE(baseline->counters, nullptr);
  const auto measureBefore = baseline->counters->geometryMeasureCount.load();
  const auto pathBuildBefore = baseline->counters->recipePathBuildCount.load();
  const auto missesBefore = baseline->shapeCacheMisses;
  (void)layer->getContentShapeForTesting();
  auto cache = GetSharedCacheForTesting(layer);
  ASSERT_NE(cache, nullptr);
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters.get(), baseline->counters.get());
  ASSERT_EQ(cache->slots.size(), shapes.size());
  ASSERT_EQ(cache->slots.size(), recipes.size());
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), measureBefore);
  EXPECT_EQ(cache->counters->recipePathBuildCount.load(), pathBuildBefore);
  EXPECT_EQ(cache->shapeCacheMisses, missesBefore);
  for (size_t index = 0; index < shapes.size(); ++index) {
    EXPECT_EQ(cache->slots[index].shape.get(), shapes[index]);
    EXPECT_EQ(cache->slots[index].recipe.get(), recipes[index]);
  }
}

std::shared_ptr<StrokeStyle> MakeMixedStrokeStyle() {
  auto stroke = MakeStrokeStyle(Color::FromRGBA(30, 90, 200, 255), 5.0f);
  stroke->setLineJoin(LineJoin::Round);
  return stroke;
}

std::shared_ptr<Repeater> MakeMixedRepeater() {
  auto repeater = Repeater::Make();
  repeater->setCopies(2.0f);
  repeater->setOffset(0.1f);
  repeater->setOrder(RepeaterOrder::AboveOriginal);
  repeater->setAnchor({20, 20});
  repeater->setPosition({14, 6});
  repeater->setRotation(12.0f);
  repeater->setScale({0.92f, 0.92f});
  repeater->setStartAlpha(1.0f);
  repeater->setEndAlpha(0.35f);
  return repeater;
}

std::vector<std::shared_ptr<VectorElement>> MakeMixedVectorContents(bool trimBeforeFill) {
  auto rectangle = Rectangle::Make();
  rectangle->setPosition({75, 75});
  rectangle->setSize({70, 52});
  rectangle->setRoundness({8, 4, 12, 6});
  auto ellipse = Ellipse::Make();
  ellipse->setPosition({150, 75});
  ellipse->setSize({56, 46});
  Path curve = {};
  curve.moveTo({20, 130});
  curve.cubicTo({45, 105}, {70, 155}, {105, 125});
  curve.lineTo({80, 160});
  curve.close();
  auto shapePath = ShapePath::Make();
  shapePath->setPath(curve);
  shapePath->setPosition({8, 6});
  auto star = MakeSharedTestStar({160, 150}, 38, 17, 15, 5);
  auto fill = MakeFillStyle(Color::FromRGBA(210, 60, 50, 255));
  fill->setAlpha(0.85f);
  auto stroke = MakeMixedStrokeStyle();
  auto trim = MakeTrimPath(TrimPathType::Separate, 0.08f, 0.82f);
  auto repeater = MakeMixedRepeater();
  std::vector<std::shared_ptr<VectorElement>> contents = {rectangle, ellipse, shapePath, star};
  if (trimBeforeFill) {
    contents.push_back(trim);
    contents.push_back(fill);
    contents.push_back(stroke);
  } else {
    contents.push_back(fill);
    contents.push_back(trim);
    contents.push_back(stroke);
  }
  contents.push_back(repeater);
  return contents;
}

std::vector<std::shared_ptr<VectorElement>> MakeNestedGroupMixedContents() {
  auto rectangle = Rectangle::Make();
  rectangle->setPosition({75, 75});
  rectangle->setSize({70, 52});
  rectangle->setRoundness(12.0f);
  auto ellipse = Ellipse::Make();
  ellipse->setPosition({150, 80});
  ellipse->setSize({56, 46});
  Path curve = {};
  curve.moveTo({20, 140});
  curve.quadTo({60, 100}, {105, 140});
  curve.lineTo({80, 170});
  curve.close();
  auto shapePath = ShapePath::Make();
  shapePath->setPath(curve);
  auto star = MakeSharedTestStar({160, 150}, 38, 17, 15, 5);
  auto fill = MakeFillStyle(Color::FromRGBA(50, 150, 90, 255));
  auto trim = MakeTrimPath(TrimPathType::Separate, 0.1f, 0.85f);
  auto group = VectorGroup::Make();
  group->setAnchor({90, 100});
  group->setPosition({90, 100});
  group->setRotation(12.0f);
  group->setScale({0.92f, 1.04f});
  group->setAlpha(0.9f);
  group->setElements({rectangle, ellipse, shapePath, star, fill, trim, MakeMixedStrokeStyle()});
  auto repeater = MakeMixedRepeater();
  return {group, repeater};
}

struct VectorVisitRecord {
  bool hasRepeat = false;
  uint64_t repeaterId = 0;
  size_t copyIndex = 0;
  float translateX = 0.0f;
  float translateY = 0.0f;
  float copyAlpha = 1.0f;
  float firstStyleOpacity = 0.0f;
  size_t geometryCount = 0;
  size_t styleCount = 0;
};

struct VectorVisitRecorder {
  std::vector<VectorVisitRecord> records = {};
  size_t stopAfter = 0;

  bool visitCopy(const vector::VectorVisitCopy& copy,
                 const std::vector<vector::VectorGeometryEntry>& geometries,
                 const std::vector<vector::VectorStyleEntry>& styles) {
    VectorVisitRecord record = {};
    record.hasRepeat = copy.hasRepeat;
    record.repeaterId = copy.repeaterId;
    record.copyIndex = copy.copyIndex;
    record.translateX = copy.copyMatrix.translateX;
    record.translateY = copy.copyMatrix.translateY;
    record.copyAlpha = copy.copyAlpha;
    if (!styles.empty()) {
      record.firstStyleOpacity = copy.mapOpacity(styles[0].opacity);
    }
    record.geometryCount = geometries.size();
    record.styleCount = styles.size();
    records.push_back(record);
    return stopAfter == 0 || records.size() < stopAfter;
  }
};

}  // namespace

TGFX_TEST(VectorLayerTest, SharedVectorRenderingMatchesElementPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  const int width = 260;
  const int height = 220;
  std::vector<std::shared_ptr<VectorElement>> blankContents = {};
  auto blankPixels = RenderVectorContentsToPixels(context, blankContents, width, height);
  ASSERT_TRUE(blankPixels.has_value());
  EXPECT_EQ(CountNonWhitePixels(*blankPixels), 0);

  std::vector<std::shared_ptr<VectorElement>> solidContents = {
      MakeSharedTestStar({130, 110}, 70, 32, 15, 5),
      MakeFillStyle(Color::FromRGBA(220, 48, 40, 255)),
      MakeTrimPath(TrimPathType::Separate, 0.1f, 0.65f),
  };
  auto sharedSolid = RenderVectorContentsToPixels(context, solidContents, width, height);
  auto fallbackSolid =
      RenderVectorContentsToPixels(context, ForceElementPathFallback(solidContents), width, height);
  ASSERT_TRUE(sharedSolid.has_value());
  ASSERT_TRUE(fallbackSolid.has_value());
  EXPECT_GT(CountNonWhitePixels(*sharedSolid), 0);
  ExpectRenderedPixelsNear(*fallbackSolid, *sharedSolid, 2);

  auto gradient = Gradient::MakeLinear(
      {0.0f, 0.5f}, {1.0f, 0.5f}, {Color::Red(), Color::FromRGBA(255, 220, 0, 255), Color::Blue()});
  ASSERT_NE(gradient, nullptr);
  EXPECT_TRUE(gradient->fitsToGeometry());
  auto gradientFill = FillStyle::Make(gradient);
  gradientFill->setAlpha(0.75f);
  gradientFill->setPlacement(LayerPlacement::Foreground);
  std::vector<std::shared_ptr<VectorElement>> gradientContents = {
      MakeSharedTestStar({130, 110}, 72, 34, -20, 6),
      gradientFill,
      MakeTrimPath(TrimPathType::Continuous, 0.05f, 0.7f),
  };
  auto sharedGradient = RenderVectorContentsToPixels(context, gradientContents, width, height);
  auto fallbackGradient = RenderVectorContentsToPixels(
      context, ForceElementPathFallback(gradientContents), width, height);
  ASSERT_TRUE(sharedGradient.has_value());
  ASSERT_TRUE(fallbackGradient.has_value());
  EXPECT_GT(CountNonWhitePixels(*sharedGradient), 0);
  ExpectRenderedPixelsNear(*fallbackGradient, *sharedGradient, 2);

  auto group = VectorGroup::Make();
  group->setAnchor({150, 110});
  group->setPosition({150, 110});
  group->setRotation(25.0f);
  group->setScale({0.9f, 1.1f});
  group->setAlpha(0.6f);
  auto groupFill = MakeFillStyle(Color::FromRGBA(30, 120, 220, 255));
  groupFill->setAlpha(0.8f);
  auto repeater = Repeater::Make();
  repeater->setCopies(3.5f);
  repeater->setOffset(0.1f);
  repeater->setOrder(RepeaterOrder::AboveOriginal);
  repeater->setPosition({20, 0});
  repeater->setRotation(15.0f);
  repeater->setScale({0.95f, 0.95f});
  repeater->setStartAlpha(1.0f);
  repeater->setEndAlpha(0.25f);
  group->setElements({MakeSharedTestStar({0, 0}, 55, 24, 0, 5), groupFill,
                      MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f), repeater});
  std::vector<std::shared_ptr<VectorElement>> groupContents = {group};
  auto sharedGroup = RenderVectorContentsToPixels(context, groupContents, width, height);
  auto fallbackGroup =
      RenderVectorContentsToPixels(context, ForceElementPathFallback(groupContents), width, height);
  ASSERT_TRUE(sharedGroup.has_value());
  ASSERT_TRUE(fallbackGroup.has_value());
  EXPECT_GT(CountNonWhitePixels(*sharedGroup), 0);
  ExpectRenderedPixelsNear(*fallbackGroup, *sharedGroup, 2);

  std::vector<std::shared_ptr<VectorElement>> reversedTrimContents = {
      MakeSharedTestStar({130, 110}, 68, 30, 10, 5),
      MakeFillStyle(Color::FromRGBA(20, 150, 90, 255)),
      MakeTrimPath(TrimPathType::Separate, 0.7f, 0.15f, 45.0f),
  };
  auto sharedReversed = RenderVectorContentsToPixels(context, reversedTrimContents, width, height);
  auto fallbackReversed = RenderVectorContentsToPixels(
      context, ForceElementPathFallback(reversedTrimContents), width, height);
  ASSERT_TRUE(sharedReversed.has_value());
  ASSERT_TRUE(fallbackReversed.has_value());
  EXPECT_GT(CountNonWhitePixels(*sharedReversed), 0);
  ExpectRenderedPixelsNear(*fallbackReversed, *sharedReversed, 2);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorRecorderReusesFinalTrimmedShape) {
  auto star = MakeSharedTestStar({100, 100}, 60, 28, 0, 5);
  std::vector<Color> gradientColors = {Color::FromRGBA(210, 40, 40, 255),
                                       Color::FromRGBA(255, 180, 40, 255)};
  auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
  auto fill = FillStyle::Make(gradient);
  auto trim = MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f);
  auto layer = VectorLayer::Make();
  layer->setContents({star, fill, trim});

  auto fullContentLayer = ContentShapeVectorLayer::Make();
  fullContentLayer->setContents(
      {MakeSharedTestStar({100, 100}, 60, 28, 0, 5), MakeFillStyle(Color::Black())});
  auto fullContent = fullContentLayer->getContentShapeForTesting();
  ASSERT_TRUE(fullContent.has_value());
  ASSERT_NE(fullContent->shape, nullptr);
  const float fullLength = MeasurePathLength(fullContent->shape->getPath());

  std::shared_ptr<Shape> firstShape = nullptr;
  std::shared_ptr<Shader> firstShader = nullptr;
  Path firstPath = {};
  {
    TGFX_PRIVATE_ACCESS(auto content = layer->getContent(); ASSERT_NE(content, nullptr);
                        ASSERT_EQ(content->type(), LayerContent::Type::Shape);
                        auto shapeContent = static_cast<const ShapeContent*>(content);
                        ASSERT_NE(shapeContent->shape, nullptr); firstShape = shapeContent->shape;
                        firstShader = shapeContent->getShader();
                        firstPath = shapeContent->shape->getPath();)
  }
  ASSERT_NE(firstShape, nullptr);
  ASSERT_NE(firstShader, nullptr);
  auto sharedCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(sharedCache, nullptr);
  const auto initialMisses = sharedCache->shapeCacheMisses;
  EXPECT_GT(initialMisses, 0U);
  const float trimmedLength = MeasurePathLength(firstPath);
  EXPECT_NEAR(trimmedLength, fullLength * 0.5f, 0.5f);
  EXPECT_FALSE(firstPath.isLastContourClosed());

  gradient->setColors({Color::FromRGBA(40, 90, 220, 255), Color::FromRGBA(90, 40, 220, 255)});
  std::shared_ptr<Shape> recoloredShape = nullptr;
  std::shared_ptr<Shader> recoloredShader = nullptr;
  Path recoloredPath = {};
  {
    TGFX_PRIVATE_ACCESS(auto content = layer->getContent(); ASSERT_NE(content, nullptr);
                        ASSERT_EQ(content->type(), LayerContent::Type::Shape);
                        auto shapeContent = static_cast<const ShapeContent*>(content);
                        ASSERT_NE(shapeContent->shape, nullptr);
                        recoloredShape = shapeContent->shape;
                        recoloredShader = shapeContent->getShader();
                        recoloredPath = shapeContent->shape->getPath();)
  }
  ASSERT_NE(recoloredShape, nullptr);
  ASSERT_NE(recoloredShader, nullptr);
  EXPECT_EQ(recoloredShape.get(), firstShape.get());
  EXPECT_EQ(recoloredPath, firstPath);
  EXPECT_NE(recoloredShader.get(), firstShader.get());
  auto recoloredCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(recoloredCache, nullptr);
  EXPECT_EQ(recoloredCache->shapeCacheMisses, initialMisses);

  fill->setAlpha(0.5f);
  fill->setBlendMode(BlendMode::Multiply);
  std::shared_ptr<Shape> paintChangedShape = nullptr;
  {
    TGFX_PRIVATE_ACCESS(auto content = layer->getContent(); ASSERT_NE(content, nullptr);
                        ASSERT_EQ(content->type(), LayerContent::Type::Shape);
                        auto shapeContent = static_cast<const ShapeContent*>(content);
                        ASSERT_NE(shapeContent->shape, nullptr);
                        paintChangedShape = shapeContent->shape;)
  }
  EXPECT_EQ(paintChangedShape.get(), firstShape.get());
  auto paintChangedCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(paintChangedCache, nullptr);
  EXPECT_EQ(paintChangedCache->shapeCacheMisses, initialMisses);

  trim->setEnd(0.75f);
  std::shared_ptr<Shape> trimChangedShape = nullptr;
  float trimChangedLength = 0.0f;
  {
    TGFX_PRIVATE_ACCESS(auto content = layer->getContent(); ASSERT_NE(content, nullptr);
                        ASSERT_EQ(content->type(), LayerContent::Type::Shape);
                        auto shapeContent = static_cast<const ShapeContent*>(content);
                        ASSERT_NE(shapeContent->shape, nullptr);
                        trimChangedShape = shapeContent->shape;
                        trimChangedLength = MeasurePathLength(shapeContent->shape->getPath());)
  }
  ASSERT_NE(trimChangedShape, nullptr);
  EXPECT_NE(trimChangedShape.get(), firstShape.get());
  EXPECT_GT(trimChangedLength, trimmedLength + 1.0f);
  auto trimChangedCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(trimChangedCache, nullptr);
  EXPECT_GT(trimChangedCache->shapeCacheMisses, initialMisses);
  const auto trimChangedMisses = trimChangedCache->shapeCacheMisses;

  star->setOuterRadius(80.0f);
  std::shared_ptr<Shape> radiusChangedShape = nullptr;
  {
    TGFX_PRIVATE_ACCESS(auto content = layer->getContent(); ASSERT_NE(content, nullptr);
                        ASSERT_EQ(content->type(), LayerContent::Type::Shape);
                        auto shapeContent = static_cast<const ShapeContent*>(content);
                        ASSERT_NE(shapeContent->shape, nullptr);
                        radiusChangedShape = shapeContent->shape;)
  }
  ASSERT_NE(radiusChangedShape, nullptr);
  EXPECT_NE(radiusChangedShape.get(), trimChangedShape.get());
  EXPECT_GT(radiusChangedShape->getBounds().width(), trimChangedShape->getBounds().width());
  auto radiusChangedCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(radiusChangedCache, nullptr);
  EXPECT_GT(radiusChangedCache->shapeCacheMisses, trimChangedMisses);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorRecorderKeepsUnboundAndTransparentGeometry) {
  auto trim = MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f);
  auto layer = VectorLayer::Make();
  layer->setContents({MakeSharedTestStar({80, 80}, 50, 24, 0, 5), trim});
  std::shared_ptr<Shape> unboundShape = nullptr;
  bool unboundHasPaint = true;
  {
    TGFX_PRIVATE_ACCESS(auto content = layer->getContent(); ASSERT_NE(content, nullptr);
                        ASSERT_EQ(content->type(), LayerContent::Type::Shape);
                        auto shapeContent = static_cast<const ShapeContent*>(content);
                        unboundShape = shapeContent->shape;
                        unboundHasPaint = shapeContent->hasPaint();)
  }
  ASSERT_NE(unboundShape, nullptr);
  EXPECT_FALSE(unboundHasPaint);
  EXPECT_FALSE(unboundShape->getPath().isEmpty());

  auto transparentLayer = VectorLayer::Make();
  transparentLayer->setContents({MakeSharedTestStar({80, 80}, 50, 24, 0, 5), trim,
                                 FillStyle::Make(SolidColor::Make(Color::FromRGBA(0, 0, 0, 0)))});
  std::shared_ptr<Shape> transparentShape = nullptr;
  bool transparentHasPaint = true;
  {
    TGFX_PRIVATE_ACCESS(auto content = transparentLayer->getContent(); ASSERT_NE(content, nullptr);
                        ASSERT_EQ(content->type(), LayerContent::Type::Shape);
                        auto shapeContent = static_cast<const ShapeContent*>(content);
                        transparentShape = shapeContent->shape;
                        transparentHasPaint = shapeContent->hasPaint();)
  }
  ASSERT_NE(transparentShape, nullptr);
  EXPECT_TRUE(transparentHasPaint);

  auto transparentContentLayer = ContentShapeVectorLayer::Make();
  transparentContentLayer->setContents(
      {MakeSharedTestStar({80, 80}, 50, 24, 0, 5), trim,
       FillStyle::Make(SolidColor::Make(Color::FromRGBA(0, 0, 0, 0)))});
  EXPECT_FALSE(transparentContentLayer->getContentShapeForTesting().has_value());

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  std::vector<std::shared_ptr<VectorElement>> transparentContents = {
      MakeSharedTestStar({80, 80}, 50, 24, 0, 5),
      trim,
      FillStyle::Make(SolidColor::Make(Color::FromRGBA(0, 0, 0, 0))),
  };
  auto pixels = RenderVectorContentsToPixels(context, transparentContents, 160, 160);
  ASSERT_TRUE(pixels.has_value());
  EXPECT_EQ(CountNonWhitePixels(*pixels), 0);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorStandalonePolystarKeepsElementBounds) {
  auto standaloneLayer = ContentShapeVectorLayer::Make();
  standaloneLayer->setContents(
      {MakeSharedTestStar({100, 100}, 60, 28, 15, 5), MakeFillStyle(Color::Red())});
  auto standalone = standaloneLayer->getContentShapeForTesting();
  ASSERT_TRUE(standalone.has_value());
  ASSERT_NE(standalone->shape, nullptr);
  EXPECT_FALSE(standalone->shape->getPath().isEmpty());
  EXPECT_EQ(standalone->shape->getBounds(), Rect::MakeXYWH(40, 40, 120, 120));

  auto trimmedLayer = ContentShapeVectorLayer::Make();
  trimmedLayer->setContents({MakeSharedTestStar({100, 100}, 60, 28, 15, 5),
                             MakeFillStyle(Color::Red()),
                             MakeTrimPath(TrimPathType::Separate, 0.0f, 0.5f)});
  auto trimmed = trimmedLayer->getContentShapeForTesting();
  ASSERT_TRUE(trimmed.has_value());
  ASSERT_NE(trimmed->shape, nullptr);
  EXPECT_FALSE(trimmed->shape->getPath().isEmpty());
}

TGFX_TEST(VectorLayerTest, SharedVectorGroupDepthFallsBackToElementPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto innerGroup = VectorGroup::Make();
  innerGroup->setElements({MakeSharedTestStar({80, 80}, 24, 12, 0, 5),
                           MakeFillStyle(Color::FromRGBA(200, 30, 30, 255)),
                           MakeTrimPath(TrimPathType::Separate, 0.0f, 0.75f)});
  std::shared_ptr<VectorGroup> current = innerGroup;
  // 257 nested groups exceed the shared scope depth limit of 256 groups.
  for (int i = 0; i < 256; ++i) {
    auto parent = VectorGroup::Make();
    parent->setElements({current});
    current = parent;
  }
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({current});
  std::vector<std::shared_ptr<VectorElement>> contents = {current};
  auto pixels = RenderVectorContentsToPixels(context, contents, 160, 160);
  ASSERT_TRUE(pixels.has_value());
  EXPECT_GT(CountNonWhitePixels(*pixels), 0);
  auto content = layer->getContentShapeForTesting();
  ASSERT_TRUE(content.has_value());
  ASSERT_NE(content->shape, nullptr);
  EXPECT_FALSE(content->shape->getPath().isEmpty());
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorBasicElementsUseSharedBranch) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  const int width = 180;
  const int height = 180;

  auto rectangle = Rectangle::Make();
  rectangle->setPosition({90, 90});
  rectangle->setSize({90, 70});
  rectangle->setRoundness({10, 6, 18, 4});
  ExpectSharedBranchMatchesFallback(
      context, {rectangle, MakeFillStyle(Color::FromRGBA(220, 60, 50, 255))}, width, height);

  auto ellipse = Ellipse::Make();
  ellipse->setPosition({90, 90});
  ellipse->setSize({100, 72});
  ExpectSharedBranchMatchesFallback(
      context, {ellipse, MakeFillStyle(Color::FromRGBA(40, 120, 220, 255))}, width, height);

  Path triangle = {};
  triangle.moveTo({90, 25});
  triangle.lineTo({25, 145});
  triangle.lineTo({155, 145});
  triangle.close();
  auto shapePath = ShapePath::Make();
  shapePath->setPath(triangle);
  shapePath->setPosition({0, 5});
  ExpectSharedBranchMatchesFallback(
      context, {shapePath, MakeFillStyle(Color::FromRGBA(40, 160, 90, 255))}, width, height);

  auto strokeRectangle = Rectangle::Make();
  strokeRectangle->setPosition({90, 90});
  strokeRectangle->setSize({90, 70});
  strokeRectangle->setRoundness(18.0f);
  auto stroke = MakeStrokeStyle(Color::FromRGBA(30, 70, 190, 255), 8.0f);
  stroke->setLineCap(LineCap::Round);
  stroke->setLineJoin(LineJoin::Round);
  ExpectSharedBranchMatchesFallback(
      context, {strokeRectangle, MakeFillStyle(Color::FromRGBA(255, 190, 60, 255)), stroke}, width,
      height);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorMixedElementsMatchElementPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  const int width = 300;
  const int height = 260;
  ExpectSharedBranchMatchesFallback(context, MakeMixedVectorContents(true), width, height);
  ExpectSharedBranchMatchesFallback(context, MakeMixedVectorContents(false), width, height);
  ExpectSharedBranchMatchesFallback(context, MakeNestedGroupMixedContents(), width, height);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorCacheKeyTracksGroupBoundaries) {
  const auto lineA = MakeOpenLinePath({10, 20}, {110, 20});
  const auto lineB = MakeOpenLinePath({10, 60}, {110, 60});
  auto shapeA = ShapePath::Make();
  shapeA->setPath(lineA);
  auto shapeB = ShapePath::Make();
  shapeB->setPath(lineB);
  auto trim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f);
  auto fill = MakeFillStyle(Color::Black());
  auto innerGroup = VectorGroup::Make();
  innerGroup->setElements({shapeB, trim});
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({shapeA, innerGroup, fill});
  (void)layer->getContentShapeForTesting();
  auto firstCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(firstCache, nullptr);
  ASSERT_EQ(firstCache->slots.size(), 2U);
  EXPECT_EQ(firstCache->slots[0].trims.size(), 0U);
  ASSERT_EQ(firstCache->slots[1].trims.size(), 1U);
  const auto firstKey = firstCache->key;
  const auto firstBShape = firstCache->slots[1].shape;
  const auto firstBRecipe = firstCache->slots[1].recipe;
  const auto firstBGeometryId = firstCache->slots[1].geometryId;
  ASSERT_NE(firstBShape, nullptr);
  ASSERT_NE(firstBRecipe.get(), nullptr);
  const float firstBLength = MeasurePathLength(firstBShape->getPath());
  EXPECT_NEAR(firstBLength, 50.0f, 0.05f);

  auto bareGroup = VectorGroup::Make();
  bareGroup->setElements({shapeB});
  layer->setContents({shapeA, bareGroup, trim, fill});
  (void)layer->getContentShapeForTesting();
  auto secondCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(secondCache, nullptr);
  ASSERT_EQ(secondCache->slots.size(), 2U);
  EXPECT_NE(secondCache->key, firstKey);
  EXPECT_NE(secondCache->slots[1].shape.get(), firstBShape.get());
  EXPECT_NE(secondCache->slots[1].recipe.get(), firstBRecipe.get());
  EXPECT_EQ(secondCache->slots[1].geometryId, firstBGeometryId);
  ASSERT_NE(secondCache->slots[1].shape, nullptr);
  const auto secondBPath = secondCache->slots[1].shape->getPath();
  EXPECT_LT(MeasurePathLength(secondBPath), firstBLength * 0.5f);

  auto freshShapeA = ShapePath::Make();
  freshShapeA->setPath(lineA);
  auto freshShapeB = ShapePath::Make();
  freshShapeB->setPath(lineB);
  auto freshGroup = VectorGroup::Make();
  freshGroup->setElements({freshShapeB});
  auto freshTrim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f);
  auto freshLayer = ContentShapeVectorLayer::Make();
  freshLayer->setContents({freshShapeA, freshGroup, freshTrim, MakeFillStyle(Color::Black())});
  (void)freshLayer->getContentShapeForTesting();
  auto freshCache = GetSharedCacheForTesting(freshLayer.get());
  ASSERT_NE(freshCache, nullptr);
  ASSERT_EQ(freshCache->slots.size(), 2U);
  ASSERT_NE(freshCache->slots[1].shape, nullptr);
  const auto freshBPath = freshCache->slots[1].shape->getPath();
  EXPECT_EQ(secondBPath, freshBPath);
  EXPECT_EQ(secondCache->key, freshCache->key);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorCacheReusesUnchangedNativeOutline) {
  auto shapeA = ShapePath::Make();
  shapeA->setPath(MakeOpenLinePath({0, 0}, {100, 0}));
  auto shapeB = ShapePath::Make();
  shapeB->setPath(MakeOpenLinePath({0, 10}, {100, 10}));
  auto trim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.75f);
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({shapeA, shapeB, trim, MakeFillStyle(Color::Black())});

  (void)layer->getContentShapeForTesting();
  auto first = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(first, nullptr);
  ASSERT_EQ(first->slots.size(), 2u);
  ASSERT_NE(first->counters, nullptr);
  ASSERT_NE(first->slots[1].shape, nullptr);
  EXPECT_NEAR(MeasurePathLength(first->slots[1].shape->getPath()), 50.0f, 0.05f);
  const auto measures = first->counters->geometryMeasureCount.load();

  // Same length: only the edited source is measured again; the other trim result is reusable.
  shapeA->setPath(MakeOpenLinePath({0, 5}, {100, 5}));
  (void)layer->getContentShapeForTesting();
  auto sameLength = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(sameLength, nullptr);
  ASSERT_EQ(sameLength->slots.size(), 2u);
  EXPECT_NE(sameLength->keyPaths, first->keyPaths);
  EXPECT_NE(sameLength->slots[0].recipe, first->slots[0].recipe);
  EXPECT_EQ(sameLength->slots[1].shape, first->slots[1].shape);
  EXPECT_EQ(sameLength->slots[1].recipe, first->slots[1].recipe);
  EXPECT_EQ(sameLength->counters->geometryMeasureCount.load(), measures + 1);

  // A changed length moves the continuous trim boundary on the unchanged source.
  shapeA->setPath(MakeOpenLinePath({0, 5}, {200, 5}));
  (void)layer->getContentShapeForTesting();
  auto changedLength = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(changedLength, nullptr);
  ASSERT_EQ(changedLength->slots.size(), 2u);
  ASSERT_NE(changedLength->slots[1].shape, nullptr);
  EXPECT_NE(changedLength->slots[1].recipe, sameLength->slots[1].recipe);
  EXPECT_NEAR(MeasurePathLength(changedLength->slots[1].shape->getPath()), 25.0f, 0.05f);
  EXPECT_EQ(changedLength->counters->geometryMeasureCount.load(), measures + 2);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorCacheReusesShapesAcrossRepeaterPose) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto star = MakeSharedTestStar({0, 0}, 32, 14, 0, 5);
  auto fill = MakeFillStyle(Color::FromRGBA(210, 70, 50, 255));
  auto group = VectorGroup::Make();
  group->setPosition({80, 85});
  group->setElements({star, fill});
  auto repeater = Repeater::Make();
  repeater->setCopies(2.0f);
  repeater->setOffset(0.1f);
  repeater->setPosition({16, 0});
  repeater->setRotation(0.0f);
  repeater->setScale({0.9f, 0.9f});
  repeater->setStartAlpha(1.0f);
  repeater->setEndAlpha(0.5f);
  auto layer = VectorLayer::Make();
  layer->setContents({group, repeater});
  auto displayList = std::make_unique<DisplayList>();
  displayList->root()->addChild(layer);
  auto pixels0 = RenderDisplayListToPixels(context, displayList.get(), 200, 200);
  ASSERT_TRUE(pixels0.has_value());
  EXPECT_GT(CountNonWhitePixels(*pixels0), 0);
  auto cache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 2U);
  const auto shape0 = cache->slots[0].shape;
  const auto shape1 = cache->slots[1].shape;
  const auto recipe0 = cache->slots[0].recipe;
  const auto misses0 = cache->shapeCacheMisses;
  ASSERT_NE(shape0, nullptr);
  ASSERT_NE(shape1, nullptr);
  ASSERT_NE(recipe0.get(), nullptr);
  EXPECT_NE(shape1.get(), shape0.get());
  EXPECT_EQ(cache->slots[1].recipe.get(), recipe0.get());
  EXPECT_GT(misses0, 0U);
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 0U);
  const auto pathBuilds0 = cache->counters->recipePathBuildCount.load();

  repeater->setRotation(25.0f);
  repeater->setPosition({26, 10});
  auto pixels1 = RenderDisplayListToPixels(context, displayList.get(), 200, 200);
  ASSERT_TRUE(pixels1.has_value());
  EXPECT_TRUE(*pixels1 != *pixels0);
  auto cache1 = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache1, nullptr);
  ASSERT_EQ(cache1->slots.size(), 2U);
  EXPECT_EQ(cache1->slots[0].shape.get(), shape0.get());
  EXPECT_EQ(cache1->slots[1].shape.get(), shape1.get());
  EXPECT_EQ(cache1->slots[0].recipe.get(), recipe0.get());
  EXPECT_EQ(cache1->slots[1].recipe.get(), recipe0.get());
  EXPECT_EQ(cache1->shapeCacheMisses, misses0);
  ASSERT_NE(cache1->counters, nullptr);
  EXPECT_EQ(cache1->counters->recipePathBuildCount.load(), pathBuilds0);
  EXPECT_EQ(cache1->counters->geometryMeasureCount.load(), 0U);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorCacheReusesShapesAcrossGroupMatrix) {
  auto star = MakeSharedTestStar({0, 0}, 30, 14, 0, 5);
  auto fill = MakeFillStyle(Color::Black());
  auto group = VectorGroup::Make();
  group->setPosition({90, 80});
  group->setAlpha(1.0f);
  group->setElements({star, fill});
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({group});
  auto content0 = layer->getContentShapeForTesting();
  ASSERT_TRUE(content0.has_value());
  ASSERT_NE(content0->shape, nullptr);
  const auto bounds0 = content0->getBounds();
  auto cache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 1U);
  const auto shape0 = cache->slots[0].shape;
  const auto recipe0 = cache->slots[0].recipe;
  const auto misses0 = cache->shapeCacheMisses;
  ASSERT_NE(shape0, nullptr);
  ASSERT_NE(recipe0.get(), nullptr);

  group->setPosition({120, 105});
  group->setAlpha(0.5f);
  auto content1 = layer->getContentShapeForTesting();
  ASSERT_TRUE(content1.has_value());
  ASSERT_NE(content1->shape, nullptr);
  const auto bounds1 = content1->getBounds();
  EXPECT_FLOAT_EQ(bounds1.left, bounds0.left + 30.0f);
  EXPECT_FLOAT_EQ(bounds1.top, bounds0.top + 25.0f);
  EXPECT_FLOAT_EQ(bounds1.right, bounds0.right + 30.0f);
  EXPECT_FLOAT_EQ(bounds1.bottom, bounds0.bottom + 25.0f);
  auto cache1 = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache1, nullptr);
  EXPECT_EQ(cache1->slots[0].shape.get(), shape0.get());
  EXPECT_EQ(cache1->slots[0].recipe.get(), recipe0.get());
  EXPECT_EQ(cache1->shapeCacheMisses, misses0);

  star->setOuterRadius(42.0f);
  auto content2 = layer->getContentShapeForTesting();
  ASSERT_TRUE(content2.has_value());
  ASSERT_NE(content2->shape, nullptr);
  const auto bounds2 = content2->getBounds();
  EXPECT_GT(bounds2.width(), bounds0.width());
  auto cache2 = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache2, nullptr);
  EXPECT_GT(cache2->shapeCacheMisses, misses0);
  EXPECT_NE(cache2->slots[0].shape.get(), shape0.get());
  EXPECT_NE(cache2->slots[0].recipe.get(), recipe0.get());
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorRecipeDefersMaterialization) {
  auto star = MakeSharedTestStar({90, 90}, 34, 15, 0, 5);
  auto repeater = Repeater::Make();
  repeater->setCopies(2.0f);
  repeater->setPosition({12, 4});
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({star, repeater});
  EXPECT_FALSE(layer->getContentShapeForTesting().has_value());
  auto cache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 2U);
  const auto recipe = cache->slots[0].recipe;
  ASSERT_NE(recipe.get(), nullptr);
  ASSERT_NE(cache->slots[0].shape, nullptr);
  ASSERT_NE(cache->slots[1].shape, nullptr);
  EXPECT_EQ(cache->slots[1].recipe.get(), recipe.get());
  EXPECT_NE(cache->slots[1].shape.get(), cache->slots[0].shape.get());
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_EQ(cache->counters->recipePathBuildCount.load(), 0U);

  const auto path0 = cache->slots[0].shape->getPath();
  EXPECT_FALSE(path0.isEmpty());
  EXPECT_EQ(cache->counters->recipePathBuildCount.load(), 1U);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 0U);
  const auto path1 = cache->slots[1].shape->getPath();
  EXPECT_FALSE(path1.isEmpty());
  EXPECT_EQ(path0, path1);
  EXPECT_EQ(cache->counters->recipePathBuildCount.load(), 1U);

  auto trimStar = MakeSharedTestStar({70, 70}, 28, 12, 0, 5);
  auto trim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f);
  auto trimLayer = ContentShapeVectorLayer::Make();
  trimLayer->setContents({trimStar, trim});
  EXPECT_FALSE(trimLayer->getContentShapeForTesting().has_value());
  auto trimCache = GetSharedCacheForTesting(trimLayer.get());
  ASSERT_NE(trimCache, nullptr);
  ASSERT_EQ(trimCache->slots.size(), 1U);
  ASSERT_NE(trimCache->counters, nullptr);
  const auto trimRecipe = trimCache->slots[0].recipe;
  ASSERT_NE(trimRecipe.get(), nullptr);
  ASSERT_NE(trimCache->slots[0].shape, nullptr);
  ASSERT_EQ(trimCache->slots[0].trims.size(), 1U);
  EXPECT_EQ(trimCache->slots[0].trims[0].action, evaluation::TrimSlotAction::Apply);
  EXPECT_EQ(trimCache->counters->geometryMeasureCount.load(), 1U);
  EXPECT_EQ(trimCache->counters->recipePathBuildCount.load(), 1U);
  const auto trimmedPath = trimCache->slots[0].shape->getPath();
  EXPECT_FALSE(trimmedPath.isEmpty());
  EXPECT_EQ(trimCache->counters->recipePathBuildCount.load(), 2U);
  EXPECT_EQ(trimCache->counters->geometryMeasureCount.load(), 1U);

  trimLayer->setContents({trimStar, trim, MakeFillStyle(Color::Black())});
  auto trimContent = trimLayer->getContentShapeForTesting();
  ASSERT_TRUE(trimContent.has_value());
  ASSERT_NE(trimContent->shape, nullptr);
  EXPECT_FALSE(trimContent->shape->getPath().isEmpty());
  auto trimCacheWithFill = GetSharedCacheForTesting(trimLayer.get());
  ASSERT_NE(trimCacheWithFill, nullptr);
  EXPECT_EQ(trimCacheWithFill->slots[0].shape.get(), trimCache->slots[0].shape.get());
  EXPECT_EQ(trimCacheWithFill->slots[0].recipe.get(), trimRecipe.get());

  auto combinedStar = MakeSharedTestStar({90, 90}, 30, 14, 0, 5);
  auto combinedTrim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f);
  auto combinedRepeater = Repeater::Make();
  combinedRepeater->setCopies(2.0f);
  combinedRepeater->setPosition({8, 0});
  auto combinedLayer = ContentShapeVectorLayer::Make();
  combinedLayer->setContents({combinedStar, combinedTrim, combinedRepeater});
  EXPECT_FALSE(combinedLayer->getContentShapeForTesting().has_value());
  auto combinedCache = GetSharedCacheForTesting(combinedLayer.get());
  ASSERT_NE(combinedCache, nullptr);
  ASSERT_EQ(combinedCache->slots.size(), 2U);
  ASSERT_NE(combinedCache->counters, nullptr);
  const auto combinedRecipe = combinedCache->slots[0].recipe;
  ASSERT_NE(combinedRecipe.get(), nullptr);
  ASSERT_NE(combinedCache->slots[0].shape, nullptr);
  ASSERT_NE(combinedCache->slots[1].shape, nullptr);
  EXPECT_EQ(combinedCache->slots[1].recipe.get(), combinedRecipe.get());
  EXPECT_NE(combinedCache->slots[1].shape.get(), combinedCache->slots[0].shape.get());
  EXPECT_EQ(combinedCache->counters->geometryMeasureCount.load(), 1U);
  EXPECT_EQ(combinedCache->counters->recipePathBuildCount.load(), 1U);

  auto fullStarLayer = ContentShapeVectorLayer::Make();
  fullStarLayer->setContents(
      {MakeSharedTestStar({90, 90}, 30, 14, 0, 5), MakeFillStyle(Color::Black())});
  auto fullStar = fullStarLayer->getContentShapeForTesting();
  ASSERT_TRUE(fullStar.has_value());
  ASSERT_NE(fullStar->shape, nullptr);
  const float fullLength = MeasurePathLength(fullStar->shape->getPath());

  const auto combinedPath0 = combinedCache->slots[0].shape->getPath();
  const auto combinedPath1 = combinedCache->slots[1].shape->getPath();
  EXPECT_FALSE(combinedPath0.isEmpty());
  EXPECT_FALSE(combinedPath1.isEmpty());
  EXPECT_EQ(combinedPath0, combinedPath1);
  EXPECT_NEAR(MeasurePathLength(combinedPath0), fullLength * 0.5f, 0.5f);
  EXPECT_EQ(combinedCache->counters->recipePathBuildCount.load(), 2U);
  EXPECT_EQ(combinedCache->counters->geometryMeasureCount.load(), 1U);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorRepeatedContinuousTrimMeasuresOnce) {
  auto star = MakeSharedTestStar({90, 90}, 40, 18, 0, 5);
  auto fill = MakeFillStyle(Color::Black());
  auto repeater = Repeater::Make();
  repeater->setCopies(100.0f);
  repeater->setPosition({0, 0});
  auto trim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f);
  auto layer = ContentShapeVectorLayer::Make();
  // Repeater precedes Continuous trim: layout expands 100 identical slots first, then plans
  // Apply/Drop per copy through one deduplicated source length measurement.
  layer->setContents({star, fill, repeater, trim});
  EXPECT_FALSE(layer->getContentShapeForTesting().has_value());
  auto cache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 100U);
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 1U);
  EXPECT_GE(cache->counters->recipePathBuildCount.load(), 1U);
  EXPECT_GE(cache->shapeCacheMisses, 100U);
  ASSERT_EQ(cache->slots.front().trims.size(), 1U);
  ASSERT_EQ(cache->slots.back().trims.size(), 1U);
  EXPECT_EQ(cache->slots.front().trims[0].action, evaluation::TrimSlotAction::Apply);
  EXPECT_EQ(cache->slots.back().trims[0].action, evaluation::TrimSlotAction::Drop);

  std::unordered_set<const Shape*> uniqueShapes = {};
  std::unordered_set<const VectorSharedRecipe*> uniqueRecipes = {};
  std::unordered_map<const VectorSharedRecipe*, size_t> recipeReuse = {};
  for (const auto& slot : cache->slots) {
    ASSERT_NE(slot.shape, nullptr);
    ASSERT_NE(slot.recipe.get(), nullptr);
    ASSERT_EQ(slot.trims.size(), 1U);
    uniqueShapes.insert(slot.shape.get());
    uniqueRecipes.insert(slot.recipe.get());
    recipeReuse[slot.recipe.get()] += 1;
  }
  EXPECT_EQ(uniqueShapes.size(), cache->slots.size());
  EXPECT_GE(uniqueRecipes.size(), 2U);
  size_t maxRecipeReuse = 0;
  for (const auto& entry : recipeReuse) {
    maxRecipeReuse = std::max(maxRecipeReuse, entry.second);
  }
  EXPECT_GE(maxRecipeReuse, 2U);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorRepeaterThenContinuousTrimMatchesElementPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto star = MakeSharedTestStar({60, 80}, 34, 16, 0, 5);
  auto fill = MakeFillStyle(Color::FromRGBA(210, 70, 50, 255));
  fill->setAlpha(0.85f);
  auto repeater = Repeater::Make();
  repeater->setCopies(4.0f);
  repeater->setPosition({26, 0});
  repeater->setOrder(RepeaterOrder::AboveOriginal);
  repeater->setStartAlpha(1.0f);
  repeater->setEndAlpha(0.5f);
  auto trim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.625f);
  // Repeater preceding Continuous trim expands the copies and distributes the trim range
  // over the expanded copy lengths.
  ExpectSharedBranchMatchesFallback(context, {star, fill, repeater, trim}, 200, 160);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorCacheReusesGeometryBeforeMeasureOnPaintChange) {
  auto star = MakeSharedTestStar({100, 100}, 60, 28, 0, 5);
  std::vector<Color> gradientColors = {Color::FromRGBA(210, 40, 40, 255),
                                       Color::FromRGBA(255, 180, 40, 255)};
  auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
  ASSERT_NE(gradient, nullptr);
  auto fill = FillStyle::Make(gradient);
  auto repeater = Repeater::Make();
  repeater->setCopies(8.0f);
  repeater->setPosition({6, 0});
  auto trim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f);
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({star, fill, repeater, trim});
  EXPECT_FALSE(layer->getContentShapeForTesting().has_value());
  auto cache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 8U);
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 1U);
  EXPECT_GE(cache->counters->recipePathBuildCount.load(), 1U);
  EXPECT_GT(cache->shapeCacheMisses, 0U);
  for (const auto& slot : cache->slots) {
    ASSERT_NE(slot.shape, nullptr);
    ASSERT_NE(slot.recipe.get(), nullptr);
  }
  std::vector<const Shape*> shapes = {};
  std::vector<const VectorSharedRecipe*> recipes = {};
  RecordSharedSlotPointers(*cache, &shapes, &recipes);

  gradient->setColors({Color::FromRGBA(40, 90, 220, 255), Color::FromRGBA(90, 40, 220, 255)});
  ExpectSharedReevaluationReusesSlots(layer.get(), cache, shapes, recipes);

  fill->setAlpha(0.5f);
  fill->setBlendMode(BlendMode::Multiply);
  ExpectSharedReevaluationReusesSlots(layer.get(), cache, shapes, recipes);

  repeater->setRotation(18.0f);
  repeater->setPosition({14, 6});
  ExpectSharedReevaluationReusesSlots(layer.get(), cache, shapes, recipes);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorTextKeepsDirectGlyphSlot) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 40.0f);
  auto text = Text::Make(TextBlob::MakeFrom("TGFX", font));
  ASSERT_NE(text, nullptr);
  text->setPosition({24, 76});
  auto fill = MakeFillStyle(Color::FromRGBA(210, 60, 50, 255));
  std::vector<std::shared_ptr<VectorElement>> contents = {text, fill};
  const int width = 220;
  const int height = 120;

  auto sharedLayer = VectorLayer::Make();
  sharedLayer->setContents(contents);
  auto sharedPixels = RenderVectorLayerToPixels(context, sharedLayer, width, height);
  ASSERT_TRUE(sharedPixels.has_value());
  EXPECT_GT(CountNonWhitePixels(*sharedPixels), 0);
  auto cache = GetSharedCacheForTesting(sharedLayer.get());
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 1U);
  const auto& slot = cache->slots[0];
  EXPECT_TRUE(slot.textSlot);
  EXPECT_EQ(slot.shape, nullptr);
  ASSERT_NE(slot.recipe.get(), nullptr);
  EXPECT_TRUE(slot.trims.empty());
  EXPECT_TRUE(slot.copies.empty());
  const auto initialMisses = cache->shapeCacheMisses;
  EXPECT_GE(initialMisses, 1U);
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_EQ(cache->counters->recipePathBuildCount.load(), 0U);
  const auto firstKey = cache->key;
  const auto firstRecipe = slot.recipe;

  auto fallbackLayer = VectorLayer::Make();
  fallbackLayer->setContents(ForceElementPathFallback(contents));
  auto fallbackPixels = RenderVectorLayerToPixels(context, fallbackLayer, width, height);
  ASSERT_TRUE(fallbackPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(fallbackLayer.get()), nullptr);
  ExpectRenderedPixelsNear(*fallbackPixels, *sharedPixels, 2);

  text->setPosition({70, 90});
  auto movedPixels = RenderVectorLayerToPixels(context, sharedLayer, width, height);
  ASSERT_TRUE(movedPixels.has_value());
  auto movedCache = GetSharedCacheForTesting(sharedLayer.get());
  ASSERT_NE(movedCache, nullptr);
  ASSERT_EQ(movedCache->slots.size(), 1U);
  EXPECT_TRUE(movedCache->slots[0].textSlot);
  EXPECT_EQ(movedCache->slots[0].shape, nullptr);
  EXPECT_EQ(movedCache->key, firstKey);
  EXPECT_EQ(movedCache->slots[0].recipe.get(), firstRecipe.get());
  EXPECT_EQ(movedCache->shapeCacheMisses, initialMisses);
  EXPECT_EQ(movedCache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_EQ(movedCache->counters->recipePathBuildCount.load(), 0U);
  auto movedFallbackPixels = RenderVectorLayerToPixels(context, fallbackLayer, width, height);
  ASSERT_TRUE(movedFallbackPixels.has_value());
  ExpectRenderedPixelsNear(*movedFallbackPixels, *movedPixels, 2);
  EXPECT_TRUE(*movedPixels != *sharedPixels);

  const auto movedRecipe = movedCache->slots[0].recipe;
  text->setTextBlob(TextBlob::MakeFrom("TG", font));
  auto blobPixels = RenderVectorLayerToPixels(context, sharedLayer, width, height);
  ASSERT_TRUE(blobPixels.has_value());
  auto blobCache = GetSharedCacheForTesting(sharedLayer.get());
  ASSERT_NE(blobCache, nullptr);
  ASSERT_EQ(blobCache->slots.size(), 1U);
  EXPECT_TRUE(blobCache->slots[0].textSlot);
  EXPECT_EQ(blobCache->slots[0].shape, nullptr);
  EXPECT_NE(blobCache->key, firstKey);
  EXPECT_NE(blobCache->slots[0].recipe.get(), movedRecipe.get());
  EXPECT_GT(blobCache->shapeCacheMisses, initialMisses);
  EXPECT_EQ(blobCache->counters->recipePathBuildCount.load(), 0U);
  auto blobFallbackPixels = RenderVectorLayerToPixels(context, fallbackLayer, width, height);
  ASSERT_TRUE(blobFallbackPixels.has_value());
  ExpectRenderedPixelsNear(*blobFallbackPixels, *blobPixels, 2);
  EXPECT_GT(CountNonWhitePixels(*blobPixels), 0);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorTextTrimAndConvertTextToShapeMatchElementPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 34.0f);

  auto text = Text::Make(TextBlob::MakeFrom("Trim", font));
  text->setPosition({40, 80});
  auto trim = MakeTrimPath(TrimPathType::Separate, 0.1f, 0.75f);
  auto fill = MakeFillStyle(Color::FromRGBA(30, 110, 200, 255));
  std::vector<std::shared_ptr<VectorElement>> trimmedContents = {text, trim, fill};
  std::shared_ptr<VectorSharedCache> trimmedCache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, trimmedContents, 220, 120, &trimmedCache, nullptr);
  ASSERT_NE(trimmedCache, nullptr);
  ASSERT_EQ(trimmedCache->slots.size(), 1U);
  EXPECT_FALSE(trimmedCache->slots[0].textSlot);
  ASSERT_NE(trimmedCache->slots[0].shape, nullptr);
  ASSERT_NE(trimmedCache->slots[0].recipe.get(), nullptr);
  ASSERT_EQ(trimmedCache->slots[0].trims.size(), 1U);
  ASSERT_NE(trimmedCache->counters, nullptr);
  EXPECT_EQ(trimmedCache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_EQ(trimmedCache->counters->recipePathBuildCount.load(), 1U);

  auto fullText = Text::Make(TextBlob::MakeFrom("Shape", font));
  fullText->setPosition({36, 80});
  auto fullTrim = MakeTrimPath(TrimPathType::Separate, 0.0f, 1.0f);
  auto fullFill = MakeFillStyle(Color::FromRGBA(210, 90, 40, 255));
  std::vector<std::shared_ptr<VectorElement>> convertedContents = {fullText, fullTrim, fullFill};
  std::shared_ptr<VectorSharedCache> convertedCache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, convertedContents, 220, 120, &convertedCache,
                                     nullptr);
  ASSERT_NE(convertedCache, nullptr);
  ASSERT_EQ(convertedCache->slots.size(), 1U);
  EXPECT_FALSE(convertedCache->slots[0].textSlot);
  ASSERT_NE(convertedCache->slots[0].shape, nullptr);
  ASSERT_NE(convertedCache->slots[0].recipe.get(), nullptr);
  EXPECT_TRUE(convertedCache->slots[0].trims.empty());
  ASSERT_NE(convertedCache->counters, nullptr);
  EXPECT_EQ(convertedCache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_EQ(convertedCache->counters->recipePathBuildCount.load(), 2U);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorTextPathAndTextModifierMatchElementPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 30.0f);

  auto noopText = Text::Make(TextBlob::MakeFrom("Noop", font));
  noopText->setPosition({28, 80});
  auto emptyTextPath = TextPath::Make();
  auto noopFill = MakeFillStyle(Color::FromRGBA(60, 140, 90, 255));
  std::shared_ptr<VectorSharedCache> noopCache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, {noopText, emptyTextPath, noopFill}, 220, 120,
                                     &noopCache, nullptr);
  ASSERT_NE(noopCache, nullptr);
  ASSERT_EQ(noopCache->slots.size(), 1U);
  EXPECT_TRUE(noopCache->slots[0].textSlot);
  EXPECT_EQ(noopCache->slots[0].shape, nullptr);
  ASSERT_NE(noopCache->slots[0].recipe.get(), nullptr);
  ASSERT_NE(noopCache->counters, nullptr);
  EXPECT_EQ(noopCache->counters->recipePathBuildCount.load(), 0U);

  Path curve = {};
  curve.moveTo({20, 110});
  curve.cubicTo({70, 70}, {150, 150}, {230, 110});
  auto pathText = Text::Make(TextBlob::MakeFrom("Path", font));
  pathText->setPosition({30, 100});
  auto textPath = TextPath::Make();
  textPath->setPath(curve);
  textPath->setBaselineOrigin({30, 100});
  textPath->setPerpendicular(true);
  auto pathFill = MakeFillStyle(Color::FromRGBA(40, 150, 90, 255));
  std::shared_ptr<VectorSharedCache> pathCache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, {pathText, textPath, pathFill}, 280, 200, &pathCache,
                                     nullptr);
  ASSERT_NE(pathCache, nullptr);
  ASSERT_EQ(pathCache->slots.size(), 1U);
  EXPECT_TRUE(pathCache->slots[0].textSlot);
  EXPECT_EQ(pathCache->slots[0].shape, nullptr);
  ASSERT_NE(pathCache->slots[0].recipe.get(), nullptr);
  ASSERT_NE(pathCache->counters, nullptr);
  EXPECT_EQ(pathCache->counters->recipePathBuildCount.load(), 0U);
  ASSERT_EQ(pathCache->keyPaths.size(), 1U);
  EXPECT_EQ(pathCache->keyPaths[0], curve);

  auto pathGroup = VectorGroup::Make();
  pathGroup->setElements({pathText, textPath, pathFill});
  auto pathLayer = ContentShapeVectorLayer::Make();
  pathLayer->setContents({pathGroup});
  (void)pathLayer->getContentShapeForTesting();
  auto pathGroupCache = GetSharedCacheForTesting(pathLayer.get());
  ASSERT_NE(pathGroupCache, nullptr);
  ASSERT_EQ(pathGroupCache->slots.size(), 1U);
  EXPECT_TRUE(pathGroupCache->slots[0].textSlot);
  EXPECT_EQ(pathGroupCache->slots[0].shape, nullptr);
  ASSERT_NE(pathGroupCache->slots[0].recipe.get(), nullptr);
  const auto pathGroupKey = pathGroupCache->key;
  const auto pathGroupRecipe = pathGroupCache->slots[0].recipe;
  const auto pathGroupMisses = pathGroupCache->shapeCacheMisses;
  ASSERT_NE(pathGroupCache->counters, nullptr);
  const auto pathGroupBuilds = pathGroupCache->counters->recipePathBuildCount.load();
  pathGroup->setPosition({18, 12});
  (void)pathLayer->getContentShapeForTesting();
  auto pathGroupMoved = GetSharedCacheForTesting(pathLayer.get());
  ASSERT_NE(pathGroupMoved, nullptr);
  EXPECT_EQ(pathGroupMoved->key, pathGroupKey);
  EXPECT_EQ(pathGroupMoved->slots[0].recipe.get(), pathGroupRecipe.get());
  EXPECT_EQ(pathGroupMoved->shapeCacheMisses, pathGroupMisses);
  EXPECT_EQ(pathGroupMoved->counters->recipePathBuildCount.load(), pathGroupBuilds);
  pathText->setPosition({44, 104});
  (void)pathLayer->getContentShapeForTesting();
  auto pathGroupTextMoved = GetSharedCacheForTesting(pathLayer.get());
  ASSERT_NE(pathGroupTextMoved, nullptr);
  EXPECT_NE(pathGroupTextMoved->key, pathGroupKey);
  EXPECT_NE(pathGroupTextMoved->slots[0].recipe.get(), pathGroupRecipe.get());
  EXPECT_GT(pathGroupTextMoved->shapeCacheMisses, pathGroupMisses);

  auto modText = Text::Make(TextBlob::MakeFrom("Motion", font));
  modText->setPosition({30, 88});
  auto selector = std::make_shared<RangeSelector>();
  selector->setStart(0.0f);
  selector->setEnd(0.5f);
  selector->setShape(SelectorShape::RampUp);
  auto modifier = TextModifier::Make();
  modifier->setSelectors({selector});
  modifier->setPosition({0, -12});
  modifier->setFillColor(Color::FromRGBA(120, 40, 190, 255));
  auto modFill = MakeFillStyle(Color::FromRGBA(40, 110, 200, 255));
  std::shared_ptr<VectorSharedCache> modifierCache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, {modText, modifier, modFill}, 240, 140,
                                     &modifierCache, nullptr);
  ASSERT_NE(modifierCache, nullptr);
  ASSERT_EQ(modifierCache->slots.size(), 1U);
  EXPECT_TRUE(modifierCache->slots[0].textSlot);
  EXPECT_EQ(modifierCache->slots[0].shape, nullptr);
  ASSERT_NE(modifierCache->slots[0].recipe.get(), nullptr);
  ASSERT_NE(modifierCache->counters, nullptr);
  EXPECT_EQ(modifierCache->counters->recipePathBuildCount.load(), 0U);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorTextShapeModifiersMatchElementPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 34.0f);

  auto roundText = Text::Make(TextBlob::MakeFrom("Round", font));
  roundText->setPosition({28, 80});
  auto roundCorner = RoundCorner::Make();
  roundCorner->setRadius(5.0f);
  auto roundFill = MakeFillStyle(Color::FromRGBA(30, 100, 200, 255));
  std::shared_ptr<VectorSharedCache> roundCache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, {roundText, roundCorner, roundFill}, 220, 120,
                                     &roundCache, nullptr);
  ASSERT_NE(roundCache, nullptr);
  ASSERT_EQ(roundCache->slots.size(), 1U);
  EXPECT_FALSE(roundCache->slots[0].textSlot);
  ASSERT_NE(roundCache->slots[0].shape, nullptr);
  ASSERT_NE(roundCache->slots[0].recipe.get(), nullptr);
  ASSERT_NE(roundCache->counters, nullptr);
  EXPECT_EQ(roundCache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_GE(roundCache->counters->recipePathBuildCount.load(), 1U);

  auto mergeRect = Rectangle::Make();
  mergeRect->setPosition({64, 70});
  mergeRect->setSize({70, 50});
  auto mergeText = Text::Make(TextBlob::MakeFrom("MG", font));
  mergeText->setPosition({96, 84});
  auto mergePath = MergePath::Make();
  mergePath->setMode(MergePathOp::Union);
  auto mergeFill = MakeFillStyle(Color::FromRGBA(200, 150, 40, 255));
  std::shared_ptr<VectorSharedCache> mergeCache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, {mergeRect, mergeText, mergePath, mergeFill}, 220,
                                     140, &mergeCache, nullptr);
  ASSERT_NE(mergeCache, nullptr);
  ASSERT_EQ(mergeCache->slots.size(), 1U);
  EXPECT_FALSE(mergeCache->slots[0].textSlot);
  ASSERT_NE(mergeCache->slots[0].shape, nullptr);
  ASSERT_NE(mergeCache->slots[0].recipe.get(), nullptr);
  ASSERT_NE(mergeCache->counters, nullptr);
  EXPECT_GE(mergeCache->counters->recipePathBuildCount.load(), 1U);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorMixedModifierScopesMatchElementPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 30.0f);

  auto roundGroup = VectorGroup::Make();
  roundGroup->setPosition({36, 38});
  roundGroup->setRotation(4.0f);
  auto roundRect = Rectangle::Make();
  roundRect->setPosition({40, 26});
  roundRect->setSize({64, 40});
  roundRect->setRoundness(6.0f);
  auto roundCorner = RoundCorner::Make();
  roundCorner->setRadius(8.0f);
  auto trimmedText = Text::Make(TextBlob::MakeFrom("Trim", font));
  trimmedText->setPosition({8, 82});
  auto trim = MakeTrimPath(TrimPathType::Separate, 0.08f, 0.72f);
  auto roundFill = MakeFillStyle(Color::FromRGBA(210, 70, 50, 255));
  auto roundStroke = MakeStrokeStyle(Color::FromRGBA(30, 80, 190, 255), 3.0f);
  roundGroup->setElements({roundRect, roundCorner, trimmedText, trim, roundFill, roundStroke});

  auto pathGroup = VectorGroup::Make();
  pathGroup->setPosition({196, 34});
  pathGroup->setAlpha(0.85f);
  auto pathText = Text::Make(TextBlob::MakeFrom("Path", font));
  pathText->setPosition({8, 64});
  Path curve = {};
  curve.moveTo({4, 78});
  curve.cubicTo({36, 48}, {86, 108}, {132, 78});
  auto textPath = TextPath::Make();
  textPath->setPath(curve);
  textPath->setPerpendicular(true);
  auto pathFill = MakeFillStyle(Color::FromRGBA(40, 150, 90, 255));
  auto pathRepeater = Repeater::Make();
  pathRepeater->setCopies(2.0f);
  pathRepeater->setOffset(0.1f);
  pathRepeater->setPosition({0, 6});
  pathRepeater->setStartAlpha(1.0f);
  pathRepeater->setEndAlpha(0.5f);
  pathGroup->setElements({pathText, textPath, pathFill, pathRepeater});

  auto textGroup = VectorGroup::Make();
  textGroup->setPosition({28, 152});
  auto modText = Text::Make(TextBlob::MakeFrom("Move", font));
  modText->setPosition({8, 48});
  auto selector = std::make_shared<RangeSelector>();
  selector->setStart(0.0f);
  selector->setEnd(0.55f);
  selector->setShape(SelectorShape::RampUp);
  auto modifier = TextModifier::Make();
  modifier->setSelectors({selector});
  modifier->setPosition({0, -8});
  modifier->setFillColor(Color::FromRGBA(120, 40, 190, 255));
  auto modFill = MakeFillStyle(Color::FromRGBA(40, 110, 200, 255));
  textGroup->setElements({modText, modifier, modFill});

  auto mergeGroup = VectorGroup::Make();
  mergeGroup->setPosition({190, 140});
  mergeGroup->setScale({1.05f, 0.95f});
  auto mergeRect = Rectangle::Make();
  mergeRect->setPosition({30, 28});
  mergeRect->setSize({52, 40});
  auto mergeText = Text::Make(TextBlob::MakeFrom("MG", font));
  mergeText->setPosition({52, 40});
  auto mergePath = MergePath::Make();
  mergePath->setMode(MergePathOp::Union);
  auto mergeFill = MakeFillStyle(Color::FromRGBA(220, 150, 30, 255));
  mergeGroup->setElements({mergeRect, mergeText, mergePath, mergeFill});

  std::vector<std::shared_ptr<VectorElement>> contents = {roundGroup, pathGroup, textGroup,
                                                          mergeGroup};
  std::shared_ptr<VectorSharedCache> cache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, contents, 360, 250, &cache, nullptr);
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 6U);
  size_t textSlots = 0;
  size_t shapeSlots = 0;
  for (const auto& slot : cache->slots) {
    ASSERT_NE(slot.recipe.get(), nullptr);
    if (slot.textSlot) {
      ++textSlots;
      EXPECT_EQ(slot.shape, nullptr);
    } else {
      ++shapeSlots;
      ASSERT_NE(slot.shape, nullptr);
    }
  }
  EXPECT_EQ(textSlots, 3U);
  EXPECT_EQ(shapeSlots, 3U);
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_GT(cache->counters->recipePathBuildCount.load(), 0U);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorBindingCaptureTimingAndMatrices) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto rectA = Rectangle::Make();
  rectA->setPosition({50, 60});
  rectA->setSize({60, 60});
  auto redFill = MakeFillStyle(Color::FromRGBA(220, 40, 40, 255));
  auto rectB = Rectangle::Make();
  rectB->setPosition({150, 60});
  rectB->setSize({60, 60});
  auto blueStroke = MakeStrokeStyle(Color::FromRGBA(30, 80, 200, 255), 4.0f);
  std::vector<std::shared_ptr<VectorElement>> captureContents = {rectA, redFill, rectB, blueStroke};
  {
    std::shared_ptr<VectorSharedCache> cache = nullptr;
    VectorContext evaluated = {};
    ASSERT_TRUE(TryEvaluateVectorShared(captureContents, &cache, &evaluated));
    ASSERT_NE(cache, nullptr);
    ASSERT_EQ(evaluated.geometries.size(), 2U);
    ASSERT_EQ(evaluated.painters.size(), 2U);
    ASSERT_EQ(evaluated.painters[0]->geometries.size(), 1U);
    EXPECT_EQ(evaluated.painters[0]->geometries[0], evaluated.geometries[0].get());
    ASSERT_EQ(evaluated.painters[1]->geometries.size(), 2U);
    EXPECT_EQ(evaluated.painters[1]->geometries[0], evaluated.geometries[0].get());
    EXPECT_EQ(evaluated.painters[1]->geometries[1], evaluated.geometries[1].get());
    EXPECT_EQ(evaluated.painters[0]->innerMatrices[0], Matrix::I());
    EXPECT_EQ(evaluated.painters[1]->innerMatrices[0], Matrix::I());
    EXPECT_EQ(evaluated.painters[1]->innerMatrices[1], Matrix::I());
  }

  auto roundRectA = Rectangle::Make();
  roundRectA->setPosition({50, 60});
  roundRectA->setSize({50, 40});
  auto fillA = MakeFillStyle(Color::FromRGBA(220, 60, 50, 255));
  auto roundRectB = Rectangle::Make();
  roundRectB->setPosition({150, 60});
  roundRectB->setSize({50, 40});
  auto corner = RoundCorner::Make();
  corner->setRadius(8.0f);
  auto strokeB = MakeStrokeStyle(Color::FromRGBA(30, 90, 200, 255), 4.0f);
  std::vector<std::shared_ptr<VectorElement>> roundedContents = {roundRectA, fillA, roundRectB,
                                                                 corner, strokeB};
  {
    std::shared_ptr<VectorSharedCache> cache = nullptr;
    VectorContext evaluated = {};
    ASSERT_TRUE(TryEvaluateVectorShared(roundedContents, &cache, &evaluated));
    ASSERT_NE(cache, nullptr);
    ASSERT_EQ(evaluated.geometries.size(), 2U);
    ASSERT_EQ(evaluated.painters.size(), 2U);
    ASSERT_EQ(evaluated.painters[0]->geometries.size(), 1U);
    EXPECT_EQ(evaluated.painters[0]->geometries[0], evaluated.geometries[0].get());
    ASSERT_EQ(evaluated.painters[1]->geometries.size(), 2U);
    EXPECT_EQ(evaluated.painters[1]->geometries[0], evaluated.geometries[0].get());
    EXPECT_EQ(evaluated.painters[1]->geometries[1], evaluated.geometries[1].get());
    for (const auto& geometry : evaluated.geometries) {
      ASSERT_NE(geometry->shape, nullptr);
      EXPECT_FALSE(geometry->shape->getPath().isEmpty());
    }
    EXPECT_EQ(evaluated.painters[0]->innerMatrices[0], Matrix::I());
    EXPECT_EQ(evaluated.painters[1]->innerMatrices[0], Matrix::I());
    EXPECT_EQ(evaluated.painters[1]->innerMatrices[1], Matrix::I());
  }
  ExpectSharedBranchMatchesFallback(context, roundedContents, 220, 140);

  auto group = VectorGroup::Make();
  group->setPosition({45, 25});
  group->setScale({1.6f, 1.25f});
  group->setAlpha(0.7f);
  auto groupRect = Rectangle::Make();
  groupRect->setPosition({30, 40});
  groupRect->setSize({50, 40});
  std::vector<Color> gradientColors = {Color::FromRGBA(220, 60, 50, 255),
                                       Color::FromRGBA(40, 90, 220, 255)};
  auto gradient = Gradient::MakeLinear({0.0f, 0.5f}, {1.0f, 0.5f}, gradientColors);
  ASSERT_NE(gradient, nullptr);
  EXPECT_TRUE(gradient->fitsToGeometry());
  auto gradientFill = FillStyle::Make(gradient);
  gradientFill->setAlpha(0.9f);
  auto innerStroke = MakeStrokeStyle(Color::FromRGBA(20, 90, 200, 255), 3.0f);
  auto groupCorner = RoundCorner::Make();
  groupCorner->setRadius(9.0f);
  auto groupTrim = MakeTrimPath(TrimPathType::Separate, 0.05f, 0.7f);
  group->setElements({groupRect, gradientFill, innerStroke, groupCorner, groupTrim});
  auto outerStroke = MakeStrokeStyle(Color::FromRGBA(200, 60, 30, 255), 2.5f);
  std::vector<std::shared_ptr<VectorElement>> groupedContents = {group, outerStroke};
  {
    std::shared_ptr<VectorSharedCache> cache = nullptr;
    VectorContext evaluated = {};
    ASSERT_TRUE(TryEvaluateVectorShared(groupedContents, &cache, &evaluated));
    ASSERT_NE(cache, nullptr);
    ASSERT_EQ(evaluated.geometries.size(), 1U);
    ASSERT_NE(evaluated.geometries[0]->shape, nullptr);
    const auto groupMatrix = group->getMatrix();
    EXPECT_EQ(evaluated.geometries[0]->matrix, groupMatrix);
    const auto geometryPath = evaluated.geometries[0]->shape->getPath();
    EXPECT_FALSE(geometryPath.isEmpty());
    EXPECT_FALSE(geometryPath.isLastContourClosed());
    ASSERT_EQ(evaluated.painters.size(), 3U);
    for (const auto& painter : evaluated.painters) {
      ASSERT_EQ(painter->geometries.size(), 1U);
      EXPECT_EQ(painter->geometries[0], evaluated.geometries[0].get());
    }
    EXPECT_EQ(evaluated.painters[0]->innerMatrices[0], Matrix::I());
    EXPECT_EQ(evaluated.painters[1]->innerMatrices[0], Matrix::I());
    EXPECT_EQ(evaluated.painters[2]->innerMatrices[0], groupMatrix);
    EXPECT_FLOAT_EQ(evaluated.painters[0]->alpha, 0.9f * 0.7f);
    EXPECT_FLOAT_EQ(evaluated.painters[1]->alpha, 0.7f);
    EXPECT_FLOAT_EQ(evaluated.painters[2]->alpha, 1.0f);
  }
  ExpectSharedBranchMatchesFallback(context, groupedContents, 200, 140);

  auto mergeGroup = VectorGroup::Make();
  mergeGroup->setPosition({30, 20});
  mergeGroup->setScale({1.5f, 1.2f});
  mergeGroup->setAlpha(0.8f);
  auto mergeRectA = Rectangle::Make();
  mergeRectA->setPosition({50, 60});
  mergeRectA->setSize({60, 60});
  auto mergeRed = MakeFillStyle(Color::FromRGBA(220, 40, 40, 255));
  auto mergeRectB = Rectangle::Make();
  mergeRectB->setPosition({170, 60});
  mergeRectB->setSize({60, 60});
  auto merge = MergePath::Make();
  merge->setMode(MergePathOp::Union);
  auto mergeBlue = MakeFillStyle(Color::FromRGBA(30, 80, 200, 255));
  mergeGroup->setElements({mergeRectA, mergeRed, mergeRectB, merge, mergeBlue});
  std::vector<std::shared_ptr<VectorElement>> mergeContents = {mergeGroup};
  {
    std::shared_ptr<VectorSharedCache> cache = nullptr;
    VectorContext evaluated = {};
    ASSERT_TRUE(TryEvaluateVectorShared(mergeContents, &cache, &evaluated));
    ASSERT_NE(cache, nullptr);
    ASSERT_EQ(evaluated.geometries.size(), 1U);
    ASSERT_NE(evaluated.geometries[0]->shape, nullptr);
    const auto mergedBounds = evaluated.geometries[0]->shape->getPath().getBounds();
    EXPECT_FLOAT_EQ(mergedBounds.left, 20.0f);
    EXPECT_FLOAT_EQ(mergedBounds.top, 30.0f);
    EXPECT_FLOAT_EQ(mergedBounds.right, 200.0f);
    EXPECT_FLOAT_EQ(mergedBounds.bottom, 90.0f);
    EXPECT_EQ(evaluated.geometries[0]->matrix, mergeGroup->getMatrix());
    ASSERT_EQ(evaluated.painters.size(), 1U);
    ASSERT_EQ(evaluated.painters[0]->geometries.size(), 1U);
    EXPECT_EQ(evaluated.painters[0]->geometries[0], evaluated.geometries[0].get());
    EXPECT_EQ(evaluated.painters[0]->innerMatrices[0], Matrix::I());
    EXPECT_FLOAT_EQ(evaluated.painters[0]->alpha, 0.8f);
  }
  ExpectSharedBranchMatchesFallback(context, mergeContents, 360, 200);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorTrailingRepeaterSharesRecipeAcrossCopies) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto star = MakeSharedTestStar({60, 70}, 26, 12, 0, 5);
  auto fill = MakeFillStyle(Color::FromRGBA(220, 70, 50, 255));
  auto repeater = Repeater::Make();
  repeater->setCopies(4.0f);
  repeater->setOffset(0.1f);
  repeater->setPosition({14, 0});
  repeater->setOrder(RepeaterOrder::AboveOriginal);
  repeater->setStartAlpha(1.0f);
  repeater->setEndAlpha(0.4f);
  std::vector<std::shared_ptr<VectorElement>> contents = {star, fill, repeater};
  auto layer = VectorLayer::Make();
  layer->setContents(contents);
  auto pixels = RenderVectorLayerToPixels(context, layer, 200, 140);
  ASSERT_TRUE(pixels.has_value());
  EXPECT_GT(CountNonWhitePixels(*pixels), 0);
  auto cache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 4U);
  ASSERT_EQ(cache->recipes.size(), 1U);
  for (size_t index = 0; index < cache->slots.size(); ++index) {
    const auto& slot = cache->slots[index];
    EXPECT_FALSE(slot.textSlot);
    ASSERT_NE(slot.shape, nullptr);
    ASSERT_NE(slot.recipe.get(), nullptr);
    EXPECT_EQ(slot.recipe.get(), cache->recipes[0].get());
    ASSERT_EQ(slot.copies.size(), 1U);
    EXPECT_EQ(slot.copies[0].copyIndex, index);
    EXPECT_NE(slot.copies[0].repeaterId, 0U);
    if (index > 0) {
      EXPECT_NE(slot.shape.get(), cache->slots[0].shape.get());
    }
  }
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_EQ(cache->counters->recipePathBuildCount.load(), 1U);
  ExpectSharedBranchMatchesFallback(context, contents, 200, 140);

  const auto misses = cache->shapeCacheMisses;
  EXPECT_GE(misses, 4U);
  std::vector<const Shape*> shapesBefore = {};
  std::vector<const VectorSharedRecipe*> recipesBefore = {};
  RecordSharedSlotPointers(*cache, &shapesBefore, &recipesBefore);
  fill->setAlpha(0.5f);
  auto paintPixels = RenderVectorLayerToPixels(context, layer, 200, 140);
  ASSERT_TRUE(paintPixels.has_value());
  EXPECT_TRUE(*paintPixels != *pixels);
  auto paintCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(paintCache, nullptr);
  EXPECT_EQ(paintCache->key, cache->key);
  EXPECT_EQ(paintCache->shapeCacheMisses, misses);
  EXPECT_EQ(paintCache->counters->recipePathBuildCount.load(), 1U);
  ASSERT_EQ(paintCache->slots.size(), shapesBefore.size());
  for (size_t index = 0; index < shapesBefore.size(); ++index) {
    EXPECT_EQ(paintCache->slots[index].shape.get(), shapesBefore[index]);
    EXPECT_EQ(paintCache->slots[index].recipe.get(), recipesBefore[index]);
  }

  repeater->setRotation(18.0f);
  repeater->setPosition({18, 6});
  auto posePixels = RenderVectorLayerToPixels(context, layer, 200, 140);
  ASSERT_TRUE(posePixels.has_value());
  EXPECT_TRUE(*posePixels != *paintPixels);
  auto poseCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(poseCache, nullptr);
  EXPECT_EQ(poseCache->key, cache->key);
  EXPECT_EQ(poseCache->shapeCacheMisses, misses);
  for (size_t index = 0; index < shapesBefore.size(); ++index) {
    EXPECT_EQ(poseCache->slots[index].shape.get(), shapesBefore[index]);
    EXPECT_EQ(poseCache->slots[index].recipe.get(), recipesBefore[index]);
  }

  repeater->setOrder(RepeaterOrder::BelowOriginal);
  auto belowPixels = RenderVectorLayerToPixels(context, layer, 200, 140);
  ASSERT_TRUE(belowPixels.has_value());
  auto belowCache = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(belowCache, nullptr);
  EXPECT_NE(belowCache->key, cache->key);
  ASSERT_EQ(belowCache->slots.size(), 4U);
  for (size_t index = 0; index < belowCache->slots.size(); ++index) {
    ASSERT_EQ(belowCache->slots[index].copies.size(), 1U);
    EXPECT_EQ(belowCache->slots[index].copies[0].copyIndex, 3U - index);
  }
  EXPECT_GT(belowCache->shapeCacheMisses, misses);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorContinuousTrimMeasuresEachRecipeOnce) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto starA = MakeSharedTestStar({60, 70}, 30, 14, 0, 5);
  auto starB = MakeSharedTestStar({60, 70}, 24, 10, 0, 6);
  auto fill = MakeFillStyle(Color::FromRGBA(200, 60, 60, 255));
  auto repeater = Repeater::Make();
  repeater->setCopies(3.0f);
  repeater->setPosition({40, 0});
  auto trim = MakeTrimPath(TrimPathType::Continuous, 0.0f, 0.5f);
  std::vector<std::shared_ptr<VectorElement>> contents = {starA, starB, fill, repeater, trim};
  std::shared_ptr<VectorSharedCache> cache = nullptr;
  RenderSharedAndExpectFallbackMatch(context, contents, 260, 150, &cache, nullptr);
  ASSERT_NE(cache, nullptr);
  ASSERT_EQ(cache->slots.size(), 6U);
  ASSERT_NE(cache->counters, nullptr);
  EXPECT_EQ(cache->counters->geometryMeasureCount.load(), 2U);
  EXPECT_GE(cache->counters->recipePathBuildCount.load(), 2U);
  std::unordered_set<const Shape*> uniqueShapes = {};
  for (const auto& slot : cache->slots) {
    ASSERT_NE(slot.shape, nullptr);
    uniqueShapes.insert(slot.shape.get());
  }
  EXPECT_EQ(uniqueShapes.size(), cache->slots.size());
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorZeroCopyAndEmptyTrimResultsStayShared) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  const int width = 180;
  const int height = 160;
  auto star = MakeSharedTestStar({90, 80}, 40, 18, 0, 5);
  auto fill = MakeFillStyle(Color::FromRGBA(210, 70, 50, 255));

  auto zeroRepeater = Repeater::Make();
  zeroRepeater->setCopies(0.0f);
  std::vector<std::shared_ptr<VectorElement>> zeroContents = {star, fill, zeroRepeater};
  auto zeroLayer = VectorLayer::Make();
  zeroLayer->setContents(zeroContents);
  auto zeroPixels = RenderVectorLayerToPixels(context, zeroLayer, width, height);
  ASSERT_TRUE(zeroPixels.has_value());
  EXPECT_EQ(CountNonWhitePixels(*zeroPixels), 0);
  auto zeroCache = GetSharedCacheForTesting(zeroLayer.get());
  ASSERT_NE(zeroCache, nullptr);
  EXPECT_TRUE(zeroCache->slots.empty());
  EXPECT_TRUE(zeroCache->recipes.empty());
  ASSERT_NE(zeroCache->counters, nullptr);
  EXPECT_EQ(zeroCache->counters->geometryMeasureCount.load(), 0U);
  EXPECT_EQ(zeroCache->counters->recipePathBuildCount.load(), 0U);
  auto zeroFallback = VectorLayer::Make();
  zeroFallback->setContents(ForceElementPathFallback(zeroContents));
  auto zeroFallbackPixels = RenderVectorLayerToPixels(context, zeroFallback, width, height);
  ASSERT_TRUE(zeroFallbackPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(zeroFallback.get()), nullptr);
  ExpectRenderedPixelsNear(*zeroFallbackPixels, *zeroPixels, 2);

  auto emptyTrim = MakeTrimPath(TrimPathType::Separate, 0.5f, 0.5f);
  std::vector<std::shared_ptr<VectorElement>> emptyContents = {star, emptyTrim, fill};
  auto emptyLayer = VectorLayer::Make();
  emptyLayer->setContents(emptyContents);
  auto emptyPixels = RenderVectorLayerToPixels(context, emptyLayer, width, height);
  ASSERT_TRUE(emptyPixels.has_value());
  EXPECT_EQ(CountNonWhitePixels(*emptyPixels), 0);
  auto emptyCache = GetSharedCacheForTesting(emptyLayer.get());
  ASSERT_NE(emptyCache, nullptr);
  ASSERT_EQ(emptyCache->slots.size(), 1U);
  EXPECT_FALSE(emptyCache->slots[0].textSlot);
  ASSERT_NE(emptyCache->slots[0].shape, nullptr);
  ASSERT_EQ(emptyCache->slots[0].trims.size(), 1U);
  EXPECT_TRUE(emptyCache->slots[0].shape->getPath().isEmpty());
  auto emptyFallback = VectorLayer::Make();
  emptyFallback->setContents(ForceElementPathFallback(emptyContents));
  auto emptyFallbackPixels = RenderVectorLayerToPixels(context, emptyFallback, width, height);
  ASSERT_TRUE(emptyFallbackPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(emptyFallback.get()), nullptr);
  ExpectRenderedPixelsNear(*emptyFallbackPixels, *emptyPixels, 2);

  auto negativeRepeater = Repeater::Make();
  negativeRepeater->setCopies(-2.0f);
  std::vector<std::shared_ptr<VectorElement>> negativeContents = {star, fill, negativeRepeater};
  ExpectSharedBranchMatchesFallback(context, negativeContents, width, height);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorUnsupportedAndFailedLayersFallBackWholeLayer) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  const int width = 200;
  const int height = 180;
  auto star = MakeSharedTestStar({100, 90}, 50, 24, 0, 5);
  auto fill = MakeFillStyle(Color::FromRGBA(210, 70, 50, 255));
  std::vector<std::shared_ptr<VectorElement>> control = {star, fill};
  auto controlPixels = RenderVectorContentsToPixels(context, control, width, height);
  ASSERT_TRUE(controlPixels.has_value());
  EXPECT_GT(CountNonWhitePixels(*controlPixels), 0);

  auto unknownLayer = VectorLayer::Make();
  unknownLayer->setContents(ForceElementPathFallback(control));
  auto unknownPixels = RenderVectorLayerToPixels(context, unknownLayer, width, height);
  ASSERT_TRUE(unknownPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(unknownLayer.get()), nullptr);
  ExpectRenderedPixelsNear(*controlPixels, *unknownPixels, 2);

  auto deepInner = VectorGroup::Make();
  deepInner->setElements({star, fill});
  std::shared_ptr<VectorGroup> deep = deepInner;
  for (int index = 0; index < 256; ++index) {
    auto parent = VectorGroup::Make();
    parent->setElements({deep});
    deep = parent;
  }
  auto deepLayer = VectorLayer::Make();
  deepLayer->setContents({deep});
  auto deepPixels = RenderVectorLayerToPixels(context, deepLayer, width, height);
  ASSERT_TRUE(deepPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(deepLayer.get()), nullptr);
  ExpectRenderedPixelsNear(*controlPixels, *deepPixels, 2);

  auto nanRepeater = Repeater::Make();
  nanRepeater->setCopies(std::numeric_limits<float>::quiet_NaN());
  auto nanLayer = VectorLayer::Make();
  nanLayer->setContents({star, fill, nanRepeater});
  auto nanPixels = RenderVectorLayerToPixels(context, nanLayer, width, height);
  ASSERT_TRUE(nanPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(nanLayer.get()), nullptr);
  ExpectRenderedPixelsNear(*controlPixels, *nanPixels, 2);

  auto overflowRepeater = Repeater::Make();
  overflowRepeater->setCopies(std::numeric_limits<float>::max());
  auto overflowLayer = VectorLayer::Make();
  overflowLayer->setContents({star, fill, overflowRepeater});
  auto overflowPixels = RenderVectorLayerToPixels(context, overflowLayer, width, height);
  ASSERT_TRUE(overflowPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(overflowLayer.get()), nullptr);
  ExpectRenderedPixelsNear(*controlPixels, *overflowPixels, 2);

  auto validRepeater = Repeater::Make();
  validRepeater->setCopies(2.0f);
  validRepeater->setPosition({18, 0});
  auto validLayer = VectorLayer::Make();
  validLayer->setContents({star, fill, validRepeater});
  auto validPixels = RenderVectorLayerToPixels(context, validLayer, width, height);
  ASSERT_TRUE(validPixels.has_value());
  auto validCache = GetSharedCacheForTesting(validLayer.get());
  ASSERT_NE(validCache, nullptr);
  ASSERT_EQ(validCache->slots.size(), 2U);
  const auto validMisses = validCache->shapeCacheMisses;
  validRepeater->setCopies(std::numeric_limits<float>::infinity());
  auto failedPixels = RenderVectorLayerToPixels(context, validLayer, width, height);
  ASSERT_TRUE(failedPixels.has_value());
  auto failedCache = GetSharedCacheForTesting(validLayer.get());
  EXPECT_EQ(failedCache.get(), validCache.get());
  EXPECT_EQ(failedCache->shapeCacheMisses, validMisses);
  ExpectRenderedPixelsNear(*controlPixels, *failedPixels, 2);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorModifierCacheTracksGeometryAndConsumedTransforms) {
  auto rect = Rectangle::Make();
  rect->setPosition({90, 70});
  rect->setSize({80, 60});
  auto fill = MakeFillStyle(Color::FromRGBA(40, 120, 210, 255));
  auto roundCorner = RoundCorner::Make();
  roundCorner->setRadius(8.0f);
  auto group = VectorGroup::Make();
  group->setPosition({20, 10});
  group->setElements({rect, fill, roundCorner});
  auto layer = ContentShapeVectorLayer::Make();
  layer->setContents({group});
  auto content0 = layer->getContentShapeForTesting();
  ASSERT_TRUE(content0.has_value());
  ASSERT_NE(content0->shape, nullptr);
  auto cache0 = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cache0, nullptr);
  ASSERT_EQ(cache0->slots.size(), 1U);
  const auto shape0 = cache0->slots[0].shape;
  const auto recipe0 = cache0->slots[0].recipe;
  const auto misses0 = cache0->shapeCacheMisses;
  ASSERT_NE(shape0, nullptr);
  ASSERT_NE(recipe0.get(), nullptr);

  group->setPosition({50, 30});
  auto contentMoved = layer->getContentShapeForTesting();
  ASSERT_TRUE(contentMoved.has_value());
  ASSERT_NE(contentMoved->shape, nullptr);
  EXPECT_FLOAT_EQ(contentMoved->getBounds().left, content0->getBounds().left + 30.0f);
  EXPECT_FLOAT_EQ(contentMoved->getBounds().top, content0->getBounds().top + 20.0f);
  auto cacheMoved = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cacheMoved, nullptr);
  EXPECT_EQ(cacheMoved->key, cache0->key);
  EXPECT_EQ(cacheMoved->slots[0].shape.get(), shape0.get());
  EXPECT_EQ(cacheMoved->slots[0].recipe.get(), recipe0.get());
  EXPECT_EQ(cacheMoved->shapeCacheMisses, misses0);

  fill->setAlpha(0.5f);
  auto contentPainted = layer->getContentShapeForTesting();
  ASSERT_TRUE(contentPainted.has_value());
  ASSERT_NE(contentPainted->shape, nullptr);
  const auto pathBeforeRadius = contentPainted->shape->getPath();
  auto cachePainted = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cachePainted, nullptr);
  EXPECT_EQ(cachePainted->key, cache0->key);
  EXPECT_EQ(cachePainted->slots[0].shape.get(), shape0.get());
  EXPECT_EQ(cachePainted->slots[0].recipe.get(), recipe0.get());
  EXPECT_EQ(cachePainted->shapeCacheMisses, misses0);

  roundCorner->setRadius(20.0f);
  auto contentRounded = layer->getContentShapeForTesting();
  ASSERT_TRUE(contentRounded.has_value());
  ASSERT_NE(contentRounded->shape, nullptr);
  auto cacheRounded = GetSharedCacheForTesting(layer.get());
  ASSERT_NE(cacheRounded, nullptr);
  EXPECT_NE(cacheRounded->key, cache0->key);
  EXPECT_NE(cacheRounded->slots[0].shape.get(), shape0.get());
  EXPECT_NE(cacheRounded->slots[0].recipe.get(), recipe0.get());
  EXPECT_GT(cacheRounded->shapeCacheMisses, misses0);
  EXPECT_NE(contentRounded->shape->getPath(), pathBeforeRadius);

  auto shapeA = ShapePath::Make();
  shapeA->setPath(MakeRectanglePath(Rect::MakeXYWH(40, 30, 50, 40)));
  auto shapeB = ShapePath::Make();
  shapeB->setPath(MakeRectanglePath(Rect::MakeXYWH(0, 0, 40, 30)));
  shapeB->setPosition({50, 10});
  auto merge = MergePath::Make();
  merge->setMode(MergePathOp::Union);
  auto mergeFill = MakeFillStyle(Color::Black());
  auto mergeGroup = VectorGroup::Make();
  mergeGroup->setElements({shapeA, shapeB, merge, mergeFill});
  auto mergeLayer = ContentShapeVectorLayer::Make();
  mergeLayer->setContents({mergeGroup});
  auto merged0 = mergeLayer->getContentShapeForTesting();
  ASSERT_TRUE(merged0.has_value());
  ASSERT_NE(merged0->shape, nullptr);
  EXPECT_FLOAT_EQ(merged0->getBounds().left, 40.0f);
  EXPECT_FLOAT_EQ(merged0->getBounds().top, 10.0f);
  EXPECT_FLOAT_EQ(merged0->getBounds().right, 90.0f);
  EXPECT_FLOAT_EQ(merged0->getBounds().bottom, 70.0f);
  auto mergedCache0 = GetSharedCacheForTesting(mergeLayer.get());
  ASSERT_NE(mergedCache0, nullptr);
  ASSERT_EQ(mergedCache0->slots.size(), 1U);
  const auto mergedShape0 = mergedCache0->slots[0].shape;
  const auto mergedRecipe0 = mergedCache0->slots[0].recipe;
  const auto mergedMisses0 = mergedCache0->shapeCacheMisses;
  const auto mergedKey0 = mergedCache0->key;
  ASSERT_NE(mergedShape0, nullptr);
  ASSERT_NE(mergedRecipe0.get(), nullptr);

  mergeGroup->setPosition({25, 15});
  auto mergedMoved = mergeLayer->getContentShapeForTesting();
  ASSERT_TRUE(mergedMoved.has_value());
  ASSERT_NE(mergedMoved->shape, nullptr);
  EXPECT_FLOAT_EQ(mergedMoved->getBounds().left, 65.0f);
  EXPECT_FLOAT_EQ(mergedMoved->getBounds().top, 25.0f);
  EXPECT_FLOAT_EQ(mergedMoved->getBounds().right, 115.0f);
  EXPECT_FLOAT_EQ(mergedMoved->getBounds().bottom, 85.0f);
  auto mergedCacheMoved = GetSharedCacheForTesting(mergeLayer.get());
  ASSERT_NE(mergedCacheMoved, nullptr);
  EXPECT_EQ(mergedCacheMoved->key, mergedKey0);
  EXPECT_EQ(mergedCacheMoved->slots[0].shape.get(), mergedShape0.get());
  EXPECT_EQ(mergedCacheMoved->slots[0].recipe.get(), mergedRecipe0.get());
  EXPECT_EQ(mergedCacheMoved->shapeCacheMisses, mergedMisses0);

  shapeB->setPosition({70, 20});
  auto mergedInputMoved = mergeLayer->getContentShapeForTesting();
  ASSERT_TRUE(mergedInputMoved.has_value());
  ASSERT_NE(mergedInputMoved->shape, nullptr);
  EXPECT_FLOAT_EQ(mergedInputMoved->getBounds().right, 135.0f);
  auto mergedCacheChanged = GetSharedCacheForTesting(mergeLayer.get());
  ASSERT_NE(mergedCacheChanged, nullptr);
  EXPECT_NE(mergedCacheChanged->key, mergedKey0);
  EXPECT_NE(mergedCacheChanged->slots[0].shape.get(), mergedShape0.get());
  EXPECT_NE(mergedCacheChanged->slots[0].recipe.get(), mergedRecipe0.get());
  EXPECT_GT(mergedCacheChanged->shapeCacheMisses, mergedMisses0);

  auto plainShape = ShapePath::Make();
  plainShape->setPath(MakeRectanglePath(Rect::MakeXYWH(0, 0, 30, 20)));
  plainShape->setPosition({40, 50});
  auto plainFill = MakeFillStyle(Color::Black());
  auto plainLayer = ContentShapeVectorLayer::Make();
  plainLayer->setContents({plainShape, plainFill});
  auto plainContent0 = plainLayer->getContentShapeForTesting();
  ASSERT_TRUE(plainContent0.has_value());
  ASSERT_NE(plainContent0->shape, nullptr);
  EXPECT_FLOAT_EQ(plainContent0->getBounds().left, 40.0f);
  EXPECT_FLOAT_EQ(plainContent0->getBounds().top, 50.0f);
  auto plainCache0 = GetSharedCacheForTesting(plainLayer.get());
  ASSERT_NE(plainCache0, nullptr);
  ASSERT_EQ(plainCache0->slots.size(), 1U);
  const auto plainShape0 = plainCache0->slots[0].shape;
  const auto plainRecipe0 = plainCache0->slots[0].recipe;
  const auto plainMisses0 = plainCache0->shapeCacheMisses;
  ASSERT_NE(plainShape0, nullptr);
  ASSERT_NE(plainRecipe0.get(), nullptr);
  plainShape->setPosition({60, 55});
  auto plainContent1 = plainLayer->getContentShapeForTesting();
  ASSERT_TRUE(plainContent1.has_value());
  ASSERT_NE(plainContent1->shape, nullptr);
  EXPECT_FLOAT_EQ(plainContent1->getBounds().left, 60.0f);
  EXPECT_FLOAT_EQ(plainContent1->getBounds().top, 55.0f);
  auto plainCache1 = GetSharedCacheForTesting(plainLayer.get());
  ASSERT_NE(plainCache1, nullptr);
  EXPECT_EQ(plainCache1->key, plainCache0->key);
  EXPECT_EQ(plainCache1->slots[0].shape.get(), plainShape0.get());
  EXPECT_EQ(plainCache1->slots[0].recipe.get(), plainRecipe0.get());
  EXPECT_EQ(plainCache1->shapeCacheMisses, plainMisses0);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorTextModifierSelectorKeysRebuildSlots) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  Font font(typeface, 30.0f);

  auto plainModifier = TextModifier::Make();
  plainModifier->setFillColor(Color::FromRGBA(220, 40, 150, 255));
  auto plainText = Text::Make(TextBlob::MakeFrom("Plain", font));
  plainText->setPosition({28, 80});
  auto plainFill = MakeFillStyle(Color::FromRGBA(40, 110, 200, 255));
  auto plainLayer = ContentShapeVectorLayer::Make();
  plainLayer->setContents({plainText, plainModifier, plainFill});
  (void)plainLayer->getContentShapeForTesting();
  auto plainCache0 = GetSharedCacheForTesting(plainLayer.get());
  ASSERT_NE(plainCache0, nullptr);
  ASSERT_EQ(plainCache0->slots.size(), 1U);
  EXPECT_TRUE(plainCache0->slots[0].textSlot);
  EXPECT_EQ(plainCache0->slots[0].shape, nullptr);
  ASSERT_NE(plainCache0->slots[0].recipe.get(), nullptr);
  const auto plainKey = plainCache0->key;
  const auto plainRecipe = plainCache0->slots[0].recipe;
  const auto plainMisses = plainCache0->shapeCacheMisses;
  (void)plainLayer->getContentShapeForTesting();
  auto plainCache1 = GetSharedCacheForTesting(plainLayer.get());
  ASSERT_NE(plainCache1, nullptr);
  EXPECT_EQ(plainCache1->key, plainKey);
  EXPECT_EQ(plainCache1->slots[0].recipe.get(), plainRecipe.get());
  EXPECT_EQ(plainCache1->shapeCacheMisses, plainMisses);

  auto selector = std::make_shared<RangeSelector>();
  selector->setStart(0.0f);
  selector->setEnd(0.5f);
  selector->setShape(SelectorShape::RampUp);
  auto modifier = TextModifier::Make();
  modifier->setSelectors({selector});
  modifier->setPosition({0, -12});
  auto text = Text::Make(TextBlob::MakeFrom("Select", font));
  text->setPosition({28, 84});
  auto fill = MakeFillStyle(Color::FromRGBA(40, 110, 200, 255));
  // TextSelector subclasses expose no RTTI-independent state query, so non-empty selector lists
  // append a per-evaluation nonce and rebuild slots on every evaluation.
  auto selectLayer = ContentShapeVectorLayer::Make();
  selectLayer->setContents({text, modifier, fill});
  (void)selectLayer->getContentShapeForTesting();
  auto selectCache0 = GetSharedCacheForTesting(selectLayer.get());
  ASSERT_NE(selectCache0, nullptr);
  ASSERT_EQ(selectCache0->slots.size(), 1U);
  EXPECT_TRUE(selectCache0->slots[0].textSlot);
  EXPECT_EQ(selectCache0->slots[0].shape, nullptr);
  const auto selectKey0 = selectCache0->key;
  const auto selectRecipe0 = selectCache0->slots[0].recipe;
  const auto selectMisses0 = selectCache0->shapeCacheMisses;
  (void)selectLayer->getContentShapeForTesting();
  auto selectCache1 = GetSharedCacheForTesting(selectLayer.get());
  ASSERT_NE(selectCache1, nullptr);
  EXPECT_NE(selectCache1->key, selectKey0);
  EXPECT_NE(selectCache1->slots[0].recipe.get(), selectRecipe0.get());
  EXPECT_GT(selectCache1->shapeCacheMisses, selectMisses0);

  auto pixelLayer = VectorLayer::Make();
  pixelLayer->setContents({text, modifier, fill});
  auto pixelsBefore = RenderVectorLayerToPixels(context, pixelLayer, 240, 140);
  ASSERT_TRUE(pixelsBefore.has_value());
  EXPECT_GT(CountNonWhitePixels(*pixelsBefore), 0);
  auto pixelCacheBefore = GetSharedCacheForTesting(pixelLayer.get());
  ASSERT_NE(pixelCacheBefore, nullptr);
  const auto pixelKeyBefore = pixelCacheBefore->key;
  const auto pixelMissesBefore = pixelCacheBefore->shapeCacheMisses;
  selector->setStart(0.5f);
  selector->setEnd(1.0f);
  auto pixelsAfter = RenderVectorLayerToPixels(context, pixelLayer, 240, 140);
  ASSERT_TRUE(pixelsAfter.has_value());
  EXPECT_TRUE(*pixelsAfter != *pixelsBefore);
  auto pixelCacheAfter = GetSharedCacheForTesting(pixelLayer.get());
  ASSERT_NE(pixelCacheAfter, nullptr);
  EXPECT_NE(pixelCacheAfter->key, pixelKeyBefore);
  EXPECT_GT(pixelCacheAfter->shapeCacheMisses, pixelMissesBefore);
  auto fallbackLayer = VectorLayer::Make();
  fallbackLayer->setContents(ForceElementPathFallback({text, modifier, fill}));
  auto fallbackPixels = RenderVectorLayerToPixels(context, fallbackLayer, 240, 140);
  ASSERT_TRUE(fallbackPixels.has_value());
  EXPECT_EQ(GetSharedCacheForTesting(fallbackLayer.get()), nullptr);
  ExpectRenderedPixelsNear(*fallbackPixels, *pixelsAfter, 2);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorRecordingRetainsOneTrailingCopyAtATime) {
  auto painted = Rectangle::Make();
  painted->setPosition({25, 45});
  painted->setSize({24, 16});
  auto unpainted = Rectangle::Make();
  unpainted->setPosition({35, 70});
  unpainted->setSize({24, 16});
  auto fill = MakeFillStyle(Color::FromRGBA(200, 70, 50, 255));
  auto stroke = MakeMixedStrokeStyle();
  auto repeater = Repeater::Make();
  repeater->setCopies(128.0f);
  repeater->setOrder(RepeaterOrder::BelowOriginal);
  repeater->setPosition({1, 0});
  repeater->setEndAlpha(0.1f);
  std::shared_ptr<VectorSharedCache> cache = nullptr;
  const std::vector<std::shared_ptr<VectorElement>> contents = {painted, fill, stroke, unpainted,
                                                                repeater};
  LayerRecorder staging = {};
  ASSERT_TRUE(TryRecordVectorShared(contents, &cache, &staging));
  ASSERT_NE(cache, nullptr);
  EXPECT_EQ(cache->slots.size(), 256U);
  EXPECT_EQ(cache->peakRecordingGeometries, 2U);
  EXPECT_EQ(cache->peakRecordingPainters, 2U);

  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "No render context for the pixel comparison; recording counts verified.";
  }
  RenderSharedAndExpectFallbackMatch(context, contents, 200, 100, nullptr, nullptr);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorRecordingDoesNotCommitCacheAfterLateFailure) {
  auto rect = MakeRoundedRectangle();
  auto group = VectorGroup::Make();
  group->setScale({2.0f, 1.0f});
  group->setElements({rect, MakeFillStyle(Color::Black())});
  auto repeater = Repeater::Make();
  repeater->setCopies(2.0f);
  const std::vector<std::shared_ptr<VectorElement>> contents = {group, repeater};
  std::shared_ptr<VectorSharedCache> cache = nullptr;
  LayerRecorder first = {};
  ASSERT_TRUE(TryRecordVectorShared(contents, &cache, &first));
  const auto previous = cache;
  ASSERT_NE(previous, nullptr);

  // The first copy is valid. The second copy's finite scale overflows when applied to the group.
  repeater->setScale({2.0e38f, 1.0f});
  LayerRecorder staging = {};
  EXPECT_FALSE(TryRecordVectorShared(contents, &cache, &staging));
  EXPECT_EQ(cache, previous);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorLayoutStreamsTrailingRepeaterCopies) {
  evaluation::RepeaterCopyValues values = {};
  values.copies = 100000.0f;
  values.positionX = 10.0f;
  values.positionY = 0.0f;
  values.startAlpha = 1.0f;
  values.endAlpha = 0.5f;
  vector::VectorLayout layout;
  ASSERT_EQ(layout.addGeometry(1, vector::Matrix{}), vector::VectorStatus::Ok);
  ASSERT_EQ(layout.addStyle(vector::StyleToken{7, 1.0f}), vector::VectorStatus::Ok);
  ASSERT_EQ(layout.repeat(values, evaluation::RepeaterOrder::AboveOriginal, 77),
            vector::VectorStatus::Ok);
  auto result = layout.finish();
  ASSERT_TRUE(result.ok());
  ASSERT_TRUE(result.hasTrailingRepeat);
  ASSERT_EQ(result.geometries.size(), 1U);
  ASSERT_EQ(result.styles.size(), 1U);
  EXPECT_EQ(result.geometries[0].copies.size(), 0U);
  EXPECT_EQ(result.trailingRepeat.repeaterId, 77U);
  EXPECT_EQ(result.trailingRepeat.values.copies, 100000.0f);
  ASSERT_EQ(result.styles[0].bindings.size(), 1U);

  VectorVisitRecorder stopRecorder = {};
  stopRecorder.stopAfter = 3;
  EXPECT_FALSE(vector::VisitVectorLayoutResult(result, &stopRecorder));
  ASSERT_EQ(stopRecorder.records.size(), 3U);
  EXPECT_EQ(result.geometries.size(), 1U);
  EXPECT_EQ(result.styles.size(), 1U);
  for (size_t index = 0; index < stopRecorder.records.size(); ++index) {
    const auto& record = stopRecorder.records[index];
    EXPECT_TRUE(record.hasRepeat);
    EXPECT_EQ(record.repeaterId, 77U);
    EXPECT_EQ(record.copyIndex, index);
    EXPECT_EQ(record.geometryCount, 1U);
    EXPECT_EQ(record.styleCount, 1U);
    EXPECT_FLOAT_EQ(record.translateX, 10.0f * static_cast<float>(index));
    EXPECT_FLOAT_EQ(record.translateY, 0.0f);
  }

  evaluation::RepeaterCopyValues smallValues = {};
  smallValues.copies = 3.0f;
  smallValues.positionX = 10.0f;
  smallValues.startAlpha = 1.0f;
  smallValues.endAlpha = 0.5f;
  vector::VectorLayout smallLayout;
  ASSERT_EQ(smallLayout.addGeometry(2, vector::Matrix{}), vector::VectorStatus::Ok);
  ASSERT_EQ(smallLayout.addStyle(vector::StyleToken{5, 0.8f}), vector::VectorStatus::Ok);
  ASSERT_EQ(smallLayout.repeat(smallValues, evaluation::RepeaterOrder::BelowOriginal, 9),
            vector::VectorStatus::Ok);
  auto smallResult = smallLayout.finish(vector::Matrix{}, 0.5f);
  ASSERT_TRUE(smallResult.ok());
  ASSERT_TRUE(smallResult.hasTrailingRepeat);
  ASSERT_EQ(smallResult.geometries.size(), 1U);
  ASSERT_EQ(smallResult.styles.size(), 1U);
  EXPECT_FLOAT_EQ(smallResult.styles[0].opacity, 0.8f);
  EXPECT_TRUE(smallResult.trailingRepeat.order == evaluation::RepeaterOrder::BelowOriginal);
  VectorVisitRecorder smallRecorder = {};
  EXPECT_TRUE(vector::VisitVectorLayoutResult(smallResult, &smallRecorder));
  ASSERT_EQ(smallRecorder.records.size(), 3U);
  for (size_t slot = 0; slot < smallRecorder.records.size(); ++slot) {
    const auto& record = smallRecorder.records[slot];
    const size_t copyIndex = 2U - slot;
    EXPECT_TRUE(record.hasRepeat);
    EXPECT_EQ(record.repeaterId, 9U);
    EXPECT_EQ(record.copyIndex, copyIndex);
    EXPECT_EQ(record.geometryCount, 1U);
    EXPECT_EQ(record.styleCount, 1U);
    EXPECT_FLOAT_EQ(record.translateX, 10.0f * static_cast<float>(copyIndex));
    const float expectedCopyAlpha = 1.0f - (0.5f / 3.0f) * static_cast<float>(copyIndex);
    EXPECT_NEAR(record.copyAlpha, expectedCopyAlpha, 1e-5f);
    EXPECT_NEAR(record.firstStyleOpacity, 0.4f * expectedCopyAlpha, 1e-5f);
  }

  vector::VectorLayout zeroLayout;
  ASSERT_EQ(zeroLayout.addGeometry(3, vector::Matrix{}), vector::VectorStatus::Ok);
  ASSERT_EQ(zeroLayout.addStyle(vector::StyleToken{6, 1.0f}), vector::VectorStatus::Ok);
  evaluation::RepeaterCopyValues zeroValues = {};
  zeroValues.copies = 0.0f;
  ASSERT_EQ(zeroLayout.repeat(zeroValues, evaluation::RepeaterOrder::AboveOriginal, 11),
            vector::VectorStatus::Ok);
  auto zeroResult = zeroLayout.finish();
  ASSERT_TRUE(zeroResult.ok());
  EXPECT_FALSE(zeroResult.hasTrailingRepeat);
  EXPECT_TRUE(zeroResult.geometries.empty());
  EXPECT_TRUE(zeroResult.styles.empty());
  VectorVisitRecorder zeroRecorder = {};
  EXPECT_TRUE(vector::VisitVectorLayoutResult(zeroResult, &zeroRecorder));
  ASSERT_EQ(zeroRecorder.records.size(), 1U);
  EXPECT_FALSE(zeroRecorder.records[0].hasRepeat);
  EXPECT_EQ(zeroRecorder.records[0].geometryCount, 0U);
  EXPECT_EQ(zeroRecorder.records[0].styleCount, 0U);
  EXPECT_FLOAT_EQ(zeroRecorder.records[0].copyAlpha, 1.0f);

  vector::VectorLayout negativeLayout;
  ASSERT_EQ(negativeLayout.addGeometry(4, vector::Matrix{}), vector::VectorStatus::Ok);
  ASSERT_EQ(negativeLayout.addStyle(vector::StyleToken{8, 1.0f}), vector::VectorStatus::Ok);
  evaluation::RepeaterCopyValues negativeValues = {};
  negativeValues.copies = -3.0f;
  ASSERT_EQ(negativeLayout.repeat(negativeValues, evaluation::RepeaterOrder::AboveOriginal, 12),
            vector::VectorStatus::Ok);
  auto negativeResult = negativeLayout.finish();
  ASSERT_TRUE(negativeResult.ok());
  EXPECT_FALSE(negativeResult.hasTrailingRepeat);
  ASSERT_EQ(negativeResult.geometries.size(), 1U);
  ASSERT_EQ(negativeResult.styles.size(), 1U);
  VectorVisitRecorder negativeRecorder = {};
  EXPECT_TRUE(vector::VisitVectorLayoutResult(negativeResult, &negativeRecorder));
  ASSERT_EQ(negativeRecorder.records.size(), 1U);
  EXPECT_FALSE(negativeRecorder.records[0].hasRepeat);
  EXPECT_EQ(negativeRecorder.records[0].geometryCount, 1U);
  EXPECT_EQ(negativeRecorder.records[0].styleCount, 1U);
}

TGFX_TEST_PRIVATE(VectorLayerTest, SharedVectorLayoutBudgetAndVisitRejections) {
  vector::VectorBudget slotBudget = {};
  slotBudget.maxSlotCount = 2;
  vector::VectorLayout slotLayout(slotBudget);
  ASSERT_EQ(slotLayout.addGeometry(1, vector::Matrix{}), vector::VectorStatus::Ok);
  ASSERT_EQ(slotLayout.addGeometry(2, vector::Matrix{}), vector::VectorStatus::Ok);
  EXPECT_TRUE(slotLayout.addGeometry(3, vector::Matrix{}) == vector::VectorStatus::BudgetExceeded);
  EXPECT_TRUE(slotLayout.status() == vector::VectorStatus::BudgetExceeded);
  EXPECT_TRUE(slotLayout.addGeometry(4, vector::Matrix{}) == vector::VectorStatus::BudgetExceeded);
  auto slotResult = slotLayout.finish();
  EXPECT_TRUE(slotResult.status == vector::VectorStatus::BudgetExceeded);
  EXPECT_TRUE(slotResult.geometries.empty());
  EXPECT_TRUE(slotResult.styles.empty());
  VectorVisitRecorder failedRecorder = {};
  EXPECT_FALSE(vector::VisitVectorLayoutResult(slotResult, &failedRecorder));
  EXPECT_TRUE(failedRecorder.records.empty());

  vector::VectorBudget styleBudget = {};
  styleBudget.maxStyleCount = 1;
  styleBudget.maxBindingCount = 4;
  vector::VectorLayout styleLayout(styleBudget);
  ASSERT_EQ(styleLayout.addGeometry(1, vector::Matrix{}), vector::VectorStatus::Ok);
  ASSERT_EQ(styleLayout.addStyle(vector::StyleToken{1, 1.0f}), vector::VectorStatus::Ok);
  EXPECT_TRUE(styleLayout.addStyle(vector::StyleToken{2, 1.0f}) ==
              vector::VectorStatus::BudgetExceeded);
  auto styleResult = styleLayout.finish();
  EXPECT_TRUE(styleResult.status == vector::VectorStatus::BudgetExceeded);
  EXPECT_TRUE(styleResult.geometries.empty());
  EXPECT_TRUE(styleResult.styles.empty());

  vector::VectorBudget pointBudget = {};
  pointBudget.maxGeometryPointCount = 4;
  vector::VectorLayout pointLayout(pointBudget);
  ASSERT_EQ(pointLayout.addGeometry(1, vector::Matrix{}, 4), vector::VectorStatus::Ok);
  EXPECT_TRUE(pointLayout.addGeometry(2, vector::Matrix{}, 1) ==
              vector::VectorStatus::BudgetExceeded);
  auto pointResult = pointLayout.finish();
  EXPECT_TRUE(pointResult.status == vector::VectorStatus::BudgetExceeded);
  EXPECT_TRUE(pointResult.geometries.empty());

  vector::VectorBudget repeatBudget = {};
  repeatBudget.maxSlotCount = 4;
  repeatBudget.maxStyleCount = 10;
  repeatBudget.maxBindingCount = 20;
  vector::VectorLayout repeatLayout(repeatBudget);
  ASSERT_EQ(repeatLayout.addGeometry(1, vector::Matrix{}), vector::VectorStatus::Ok);
  ASSERT_EQ(repeatLayout.addStyle(vector::StyleToken{1, 1.0f}), vector::VectorStatus::Ok);
  evaluation::RepeaterCopyValues repeatValues = {};
  repeatValues.copies = 5.0f;
  repeatValues.positionX = 8.0f;
  EXPECT_TRUE(repeatLayout.repeat(repeatValues, evaluation::RepeaterOrder::AboveOriginal, 3) ==
              vector::VectorStatus::BudgetExceeded);
  auto repeatResult = repeatLayout.finish();
  EXPECT_TRUE(repeatResult.status == vector::VectorStatus::BudgetExceeded);
  EXPECT_TRUE(repeatResult.geometries.empty());
  EXPECT_TRUE(repeatResult.styles.empty());

  VectorVisitRecorder okRecorder = {};
  vector::VectorLayoutResult baseResult = {};
  baseResult.status = vector::VectorStatus::Ok;
  baseResult.geometries.push_back(vector::VectorGeometryEntry{});
  baseResult.styles.push_back(vector::VectorStyleEntry{});
  EXPECT_TRUE(vector::VisitVectorLayoutResult(baseResult, &okRecorder));
  ASSERT_EQ(okRecorder.records.size(), 1U);
  EXPECT_FALSE(okRecorder.records[0].hasRepeat);
  EXPECT_EQ(okRecorder.records[0].geometryCount, 1U);
  EXPECT_EQ(okRecorder.records[0].styleCount, 1U);
  EXPECT_FALSE(vector::VisitVectorLayoutResult<VectorVisitRecorder>(baseResult, nullptr));

  vector::VectorLayoutResult badTrailing = {};
  badTrailing.status = vector::VectorStatus::Ok;
  badTrailing.hasTrailingRepeat = true;
  badTrailing.trailingRepeat.repeaterId = 1;
  badTrailing.trailingRepeat.values = evaluation::RepeaterCopyValues{};
  badTrailing.trailingRepeat.values.copies = std::numeric_limits<float>::quiet_NaN();
  VectorVisitRecorder nanRecorder = {};
  EXPECT_FALSE(vector::VisitVectorLayoutResult(badTrailing, &nanRecorder));
  EXPECT_TRUE(nanRecorder.records.empty());
  badTrailing.trailingRepeat.values.copies = std::numeric_limits<float>::infinity();
  VectorVisitRecorder infinityRecorder = {};
  EXPECT_FALSE(vector::VisitVectorLayoutResult(badTrailing, &infinityRecorder));
  EXPECT_TRUE(infinityRecorder.records.empty());
  badTrailing.trailingRepeat.values.copies = std::numeric_limits<float>::max();
  VectorVisitRecorder overflowRecorder = {};
  EXPECT_FALSE(vector::VisitVectorLayoutResult(badTrailing, &overflowRecorder));
  EXPECT_TRUE(overflowRecorder.records.empty());

  vector::VectorLayoutResult failedResult = {};
  failedResult.status = vector::VectorStatus::EvaluationFailed;
  VectorVisitRecorder statusRecorder = {};
  EXPECT_FALSE(vector::VisitVectorLayoutResult(failedResult, &statusRecorder));
  EXPECT_TRUE(statusRecorder.records.empty());
}

}  // namespace tgfx
