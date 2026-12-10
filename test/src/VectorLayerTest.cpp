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

#include <limits>
#include "core/ScalerContext.h"
#include "core/utils/UniqueID.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/PathMeasure.h"
#include "tgfx/core/RSXform.h"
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

  void recordForTesting(LayerRecorder* recorder) {
    onUpdateContent(recorder);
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

  // Row 3: Rectangle with per-corner roundness

  // Group 7: Rectangle with four different corner radii (complex RRect path)
  auto group7 = VectorGroup::Make();
  auto perCornerRect = Rectangle::Make();
  perCornerRect->setPosition({130, 530});
  perCornerRect->setSize({200, 160});
  perCornerRect->setRoundness({60, 30, 10, 40});
  auto tealFill = MakeFillStyle(Color::FromRGBA(0, 160, 160, 255));
  group7->setElements({perCornerRect, tealFill});

  vectorLayer->setContents({group1, group2, group3, group4, group5, group6, group7});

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

static int CountNonWhitePixels(Surface* surface, int width, int height) {
  std::vector<uint32_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height));
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  if (!surface->readPixels(info, pixels.data())) {
    return -1;
  }
  int count = 0;
  for (auto pixel : pixels) {
    if ((pixel & 0x00FFFFFF) != 0x00FFFFFF) {
      count++;
    }
  }
  return count;
}

/**
 * Clearing must remove drawn glyphs and anchors while keeping the Text valid for its parent; the
 * opaque white background exposes glyphs that partial redraws fail to clear.
 */
TGFX_TEST(VectorLayerTest, TextClearTextBlob) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int Width = 291;
  constexpr int Height = 120;
  auto surface = Surface::Make(context, Width, Height);
  ASSERT_TRUE(surface != nullptr);

  auto displayList = std::make_unique<DisplayList>();
  displayList->setBackgroundColor(Color::White());
  auto vectorLayer = VectorLayer::Make();

  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 36.0f);

  auto blob = TextBlob::MakeFrom("Hello", font);
  ASSERT_TRUE(blob != nullptr);
  size_t glyphCount = 0;
  for (auto run : *blob) {
    glyphCount += run.glyphCount;
  }
  ASSERT_GT(glyphCount, 0u);
  std::vector<Point> anchors(glyphCount, Point::Zero());
  anchors[0] = {0, -6};

  auto textSpan = Text::Make(blob, anchors);
  ASSERT_TRUE(textSpan != nullptr);
  EXPECT_FALSE(textSpan->anchors().empty());
  textSpan->setPosition({50, 80});
  auto fill = MakeFillStyle(Color::Black());
  vectorLayer->setContents({textSpan, fill});
  displayList->root()->addChild(vectorLayer);

  displayList->render(surface.get());
  auto textPixelCount = CountNonWhitePixels(surface.get(), Width, Height);
  EXPECT_GT(textPixelCount, 0);
  EXPECT_LT(textPixelCount, Width * Height);

  textSpan->clearTextBlob();
  ASSERT_EQ(textSpan->textBlob(), nullptr);
  EXPECT_TRUE(textSpan->anchors().empty());
  EXPECT_EQ(textSpan->position(), Point(50, 80));

  displayList->render(surface.get());
  EXPECT_EQ(CountNonWhitePixels(surface.get(), Width, Height), 0);

  textSpan->clearTextBlob();
  EXPECT_EQ(textSpan->textBlob(), nullptr);
}

class CollectingVectorDrawSink : public VectorDrawSink {
 public:
  void drawShape(const VectorDrawOp& op) override {
    shapes.push_back(op);
    draws.push_back(op);
  }

  void drawGlyphRun(const VectorDrawOp& op) override {
    glyphRuns.push_back(op);
    draws.push_back(op);
  }

  void drawOwnGeometry(const VectorDrawOp& op) override {
    ownGeometries.push_back(op);
    draws.push_back(op);
  }

  std::vector<VectorDrawOp> draws = {};
  std::vector<VectorDrawOp> shapes = {};
  std::vector<VectorDrawOp> glyphRuns = {};
  std::vector<VectorDrawOp> ownGeometries = {};
};

/**
 * Replays prepared vector draws as ordinary layer content, so a DisplayList renders them through
 * the same public Layer path as any other layer.
 */
class PreparedReplayLayer final : public Layer {
 public:
  static std::shared_ptr<PreparedReplayLayer> Make() {
    return std::shared_ptr<PreparedReplayLayer>(new PreparedReplayLayer());
  }

  void setDraws(std::vector<VectorDrawOp> value) {
    draws = std::move(value);
    invalidateContent();
  }

 protected:
  void onUpdateContent(LayerRecorder* recorder) override {
    for (const auto& op : draws) {
      recorder->setMatrix(op.matrix);
      if (op.paints.empty() && op.shape != nullptr) {
        recorder->addShape(op.shape, nullptr);
      }
      for (const auto& paint : op.paints) {
        if (op.shape != nullptr) {
          recorder->addShape(op.shape, &paint);
        } else {
          recorder->addTextBlob(op.textBlob, &paint);
        }
      }
      recorder->resetMatrix();
    }
  }

 private:
  PreparedReplayLayer() = default;

  std::vector<VectorDrawOp> draws = {};
};

/**
 * Test VectorLayer::prepareDraws: the shared painter traversal must expose the same prepared draws
 * the renderer consumes, including own geometries that no painter captured.
 */
TGFX_TEST(VectorLayerTest, PrepareDraws) {
  auto filledLayer = VectorLayer::Make();
  auto filledRectangle = MakeRoundedRectangle();
  auto filledStyle = MakeFillStyle(Color::White());
  filledStyle->setSourceTag(filledStyle.get());
  filledLayer->setContents({filledRectangle, filledStyle});
  CollectingVectorDrawSink filledSink = {};
  ASSERT_TRUE(filledLayer->prepareDraws(&filledSink, VectorPrepareLimits{}));
  ASSERT_EQ(filledSink.shapes.size(), 1u);
  EXPECT_EQ(filledSink.glyphRuns.size(), 0u);
  EXPECT_EQ(filledSink.ownGeometries.size(), 0u);
  EXPECT_TRUE(filledSink.shapes[0].shape != nullptr);
  EXPECT_TRUE(filledSink.shapes[0].geometry != nullptr);
  EXPECT_TRUE(filledSink.shapes[0].colorSource != nullptr);
  EXPECT_EQ(filledSink.shapes[0].sourceTag, nullptr);
  EXPECT_EQ(filledSink.shapes[0].painterTag, filledStyle.get());
  ASSERT_EQ(filledSink.shapes[0].paints.size(), 1u);
  EXPECT_EQ(filledSink.shapes[0].paints[0].color, Color::White());

  filledRectangle->setSourceTag(filledRectangle.get());
  ASSERT_TRUE(filledLayer->prepareDraws(&filledSink, VectorPrepareLimits{}));
  ASSERT_EQ(filledSink.shapes.size(), 2u);
  EXPECT_EQ(filledSink.shapes[1].sourceTag, filledRectangle.get());

  auto ownLayer = VectorLayer::Make();
  ownLayer->setContents({MakeRoundedRectangle()});
  CollectingVectorDrawSink ownSink = {};
  ASSERT_TRUE(ownLayer->prepareDraws(&ownSink, VectorPrepareLimits{}));
  EXPECT_EQ(ownSink.shapes.size(), 0u);
  ASSERT_EQ(ownSink.ownGeometries.size(), 1u);
  EXPECT_TRUE(ownSink.ownGeometries[0].shape != nullptr);

  auto typeface = GetTestTypeface();
  if (typeface == nullptr) {
    return;
  }
  auto textLayer = VectorLayer::Make();
  Font font(typeface, 36.0f);
  auto textSpan = Text::Make(TextBlob::MakeFrom("Hello", font));
  textSpan->setPosition({20, 40});
  textLayer->setContents({textSpan, MakeFillStyle(Color::Black())});
  CollectingVectorDrawSink textSink = {};
  ASSERT_TRUE(textLayer->prepareDraws(&textSink, VectorPrepareLimits{}));
  ASSERT_EQ(textSink.glyphRuns.size(), 1u);
  EXPECT_TRUE(textSink.glyphRuns[0].textBlob != nullptr);
  ASSERT_EQ(textSink.glyphRuns[0].paints.size(), 1u);
  EXPECT_EQ(textSink.glyphRuns[0].matrix, Matrix::MakeTrans(20, 40));
  EXPECT_TRUE(textSink.glyphRuns[0].colorSource != nullptr);
}

class ColorMutatingVectorDrawSink : public CollectingVectorDrawSink {
 public:
  explicit ColorMutatingVectorDrawSink(std::shared_ptr<LinearGradient> source)
      : source(std::move(source)) {
  }

  void drawShape(const VectorDrawOp& op) override {
    CollectingVectorDrawSink::drawShape(op);
    source->setColors({Color::Green(), Color::White()});
    source->setStartPoint({8, 9});
    source->setMatrix(Matrix::MakeTrans(40, 50));
    source->setFitsToGeometry(false);
  }

 private:
  std::shared_ptr<LinearGradient> source = nullptr;
};

TGFX_TEST(VectorLayerTest, OwnedPreparedColorSnapshots) {
  auto solid = SolidColor::Make(Color::Red());
  auto solidSnapshot = VectorColorSnapshot::Capture(solid.get());
  solid->setColor(Color::Green());
  EXPECT_EQ(solidSnapshot.kind, VectorColorSnapshot::Kind::Solid);
  EXPECT_EQ(solidSnapshot.color, Color::Red());
  EXPECT_FALSE(solidSnapshot.fitsToGeometry);

  auto linear = Gradient::MakeLinear({0, 0}, {1, 0}, {Color::Red(), Color::Blue()}, {0, 1});
  linear->setMatrix(Matrix::MakeTrans(2, 3));
  auto layer = VectorLayer::Make();
  auto first = MakeRoundedRectangle();
  auto second = MakeRoundedRectangle();
  second->setPosition({250, 100});
  layer->setContents({first, second, FillStyle::Make(linear)});
  ColorMutatingVectorDrawSink sink(linear);
  ASSERT_TRUE(layer->prepareDraws(&sink, VectorPrepareLimits{}));
  ASSERT_EQ(sink.shapes.size(), 2u);
  for (const auto& op : sink.shapes) {
    ASSERT_EQ(op.paintSnapshots.size(), op.paints.size());
    const auto& paint = op.paintSnapshots[0];
    EXPECT_EQ(paint.role, VectorPaintSnapshot::Role::Base);
    EXPECT_EQ(paint.colorSource.kind, VectorColorSnapshot::Kind::Linear);
    EXPECT_EQ(paint.colorSource.colors, (std::vector<Color>{Color::Red(), Color::Blue()}));
    EXPECT_EQ(paint.colorSource.positions, (std::vector<float>{0, 1}));
    EXPECT_EQ(paint.colorSource.start, Point::Zero());
    EXPECT_EQ(paint.colorSource.end, Point(1, 0));
    EXPECT_EQ(paint.colorSource.matrix, Matrix::MakeTrans(2, 3));
    EXPECT_TRUE(paint.colorSource.fitsToGeometry);
    auto fit = Matrix::MakeScale(paint.fitBounds.width(), paint.fitBounds.height());
    fit.postTranslate(paint.fitBounds.left, paint.fitBounds.top);
    EXPECT_EQ(paint.fitMatrix, fit);
  }
  EXPECT_EQ(sink.shapes[0].paintSnapshots[0].fitBounds, Rect::MakeXYWH(50, 50, 100, 100));
  EXPECT_EQ(sink.shapes[1].paintSnapshots[0].fitBounds, Rect::MakeXYWH(200, 50, 100, 100));

  auto radial = Gradient::MakeRadial({3, 4}, 5, {Color::Red(), Color::Blue()}, {0, 1});
  radial->setFitsToGeometry(false);
  auto radialSnapshot = VectorColorSnapshot::Capture(radial.get());
  radial->setCenter({8, 9});
  radial->setRadius(10);
  EXPECT_EQ(radialSnapshot.kind, VectorColorSnapshot::Kind::Radial);
  EXPECT_EQ(radialSnapshot.center, Point(3, 4));
  EXPECT_EQ(radialSnapshot.radius, 5);
  EXPECT_FALSE(radialSnapshot.fitsToGeometry);

  auto conic = Gradient::MakeConic({3, 4}, 30, 300, {Color::Red(), Color::Blue()}, {0, 1});
  auto conicSnapshot = VectorColorSnapshot::Capture(conic.get());
  conic->setStartAngle(60);
  conic->setEndAngle(180);
  EXPECT_EQ(conicSnapshot.kind, VectorColorSnapshot::Kind::Conic);
  EXPECT_EQ(conicSnapshot.center, Point(3, 4));
  EXPECT_EQ(conicSnapshot.startAngle, 30);
  EXPECT_EQ(conicSnapshot.endAngle, 300);

  auto diamond = Gradient::MakeDiamond({3, 4}, 5, {Color::Red(), Color::Blue()}, {0, 1});
  auto diamondSnapshot = VectorColorSnapshot::Capture(diamond.get());
  diamond->setRadius(10);
  EXPECT_EQ(diamondSnapshot.kind, VectorColorSnapshot::Kind::Diamond);
  EXPECT_EQ(diamondSnapshot.center, Point(3, 4));
  EXPECT_EQ(diamondSnapshot.radius, 5);

  auto image = MakeImage("resources/apitest/checker_128.png");
  ASSERT_TRUE(image != nullptr);
  SamplingOptions sampling(FilterMode::Nearest, MipmapMode::None);
  auto pattern = ImagePattern::Make(image, TileMode::Repeat, TileMode::Mirror, sampling);
  pattern->setScaleMode(ScaleMode::Stretch);
  pattern->setMatrix(Matrix::MakeTrans(2, 3));
  layer->setContents({first, FillStyle::Make(pattern)});
  CollectingVectorDrawSink patternSink = {};
  auto expectedFit = pattern->getFitMatrix(Rect::MakeXYWH(50, 50, 100, 100));
  ASSERT_TRUE(layer->prepareDraws(&patternSink, VectorPrepareLimits{}));
  ASSERT_EQ(patternSink.shapes.size(), 1u);
  ASSERT_EQ(patternSink.shapes[0].paintSnapshots.size(), 1u);
  const auto& patternPaint = patternSink.shapes[0].paintSnapshots[0];
  pattern->setImage(nullptr);
  pattern->setScaleMode(ScaleMode::None);
  pattern->setTileModeX(TileMode::Clamp);
  pattern->setSamplingOptions({});
  EXPECT_EQ(patternPaint.colorSource.kind, VectorColorSnapshot::Kind::ImagePattern);
  EXPECT_FALSE(patternPaint.shaderIsSolid);
  EXPECT_EQ(patternPaint.shaderSolidColor, Color::Transparent());
  EXPECT_EQ(patternPaint.colorSource.image, image);
  EXPECT_EQ(patternPaint.colorSource.tileModeX, TileMode::Repeat);
  EXPECT_EQ(patternPaint.colorSource.tileModeY, TileMode::Mirror);
  EXPECT_EQ(patternPaint.colorSource.sampling, sampling);
  EXPECT_EQ(patternPaint.colorSource.scaleMode, ScaleMode::Stretch);
  EXPECT_EQ(patternPaint.colorSource.matrix, Matrix::MakeTrans(2, 3));
  EXPECT_TRUE(patternPaint.colorSource.fitsToGeometry);
  EXPECT_EQ(patternPaint.fitMatrix, expectedFit);
}

TGFX_TEST(VectorLayerTest, PreparedBaseOverlayRunSnapshots) {
  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 36);
  auto text = Text::Make(TextBlob::MakeFrom("ABC", font));
  text->setPosition({20, 40});
  text->setSourceTag(text.get());
  auto selector = std::make_shared<RangeSelector>();
  selector->setUnit(SelectorUnit::Index);
  selector->setStart(0);
  selector->setEnd(1);
  auto modifier = TextModifier::Make();
  modifier->setSelectors({selector});
  modifier->setFillColor(Color(1, 0, 0, 0.5f));
  modifier->setStrokeColor(Color(0, 1, 0, 0.5f));
  modifier->setAlpha(0.5f);
  auto gradient = Gradient::MakeLinear({0, 0}, {1, 0}, {Color::Blue(), Color::White()}, {0, 1});
  auto fill = FillStyle::Make(gradient);
  fill->setAlpha(0.5f);
  fill->setSourceTag(fill.get());
  auto stroke = StrokeStyle::Make(gradient);
  stroke->setStrokeWidth(4);
  stroke->setStrokeAlign(StrokeAlign::Inside);
  stroke->setDashes({4, 4});
  stroke->setAlpha(0.5f);
  stroke->setSourceTag(stroke.get());
  auto group = VectorGroup::Make();
  group->setAlpha(0.5f);
  group->setPosition({50, 60});
  group->setElements({text, modifier, fill, stroke});
  auto layer = VectorLayer::Make();
  layer->setContents({group});
  CollectingVectorDrawSink sink = {};
  ASSERT_TRUE(layer->prepareDraws(&sink, VectorPrepareLimits{}));
  ASSERT_EQ(sink.glyphRuns.size(), 4u);
  for (size_t i = 0; i < sink.glyphRuns.size(); i++) {
    const auto& op = sink.glyphRuns[i];
    EXPECT_EQ(op.drawOrdinal, i);
    EXPECT_EQ(op.geometryOrdinal, 0u);
    EXPECT_EQ(op.runOrdinal, i % 2);
    EXPECT_EQ(op.sourceTag, text.get());
    EXPECT_EQ(op.capturedInnerMatrix, Matrix::MakeTrans(20, 40));
    EXPECT_EQ(op.finalMatrix, Matrix::MakeTrans(70, 100));
    EXPECT_EQ(op.paintSnapshots.size(), op.paints.size());
    const auto& base = op.paintSnapshots[0];
    EXPECT_EQ(base.role, VectorPaintSnapshot::Role::Base);
    EXPECT_EQ(base.colorSource.kind, VectorColorSnapshot::Kind::Linear);
    EXPECT_FALSE(base.shaderIsSolid);
    EXPECT_EQ(base.shaderSolidColor, Color::Transparent());
    EXPECT_EQ(base.colorSource.colors, (std::vector<Color>{Color::Blue(), Color::White()}));
    EXPECT_FLOAT_EQ(base.scopePainterAlpha, 0.25f);
    EXPECT_FLOAT_EQ(base.glyphAlpha, i % 2 == 0 ? 0.5f : 1);
    EXPECT_FLOAT_EQ(op.paints[0].color.alpha, base.scopePainterAlpha * base.glyphAlpha);
    EXPECT_FLOAT_EQ(base.overrideWeight, 0);
    if (i % 2 == 0) {
      ASSERT_EQ(op.paintSnapshots.size(), 2u);
      const auto& overlay = op.paintSnapshots[1];
      EXPECT_EQ(overlay.role, VectorPaintSnapshot::Role::Overlay);
      EXPECT_EQ(overlay.colorSource.kind, VectorColorSnapshot::Kind::Solid);
      EXPECT_TRUE(overlay.shaderIsSolid);
      EXPECT_EQ(overlay.shaderSolidColor, overlay.colorSource.color);
      EXPECT_EQ(overlay.colorSource.color, i == 0 ? Color(1, 0, 0, 0.5f) : Color(0, 1, 0, 0.5f));
      EXPECT_FLOAT_EQ(overlay.overrideWeight, 0.5f);
      EXPECT_FLOAT_EQ(overlay.scopePainterAlpha, 0.25f);
      EXPECT_FLOAT_EQ(overlay.glyphAlpha, 0.5f);
      EXPECT_FLOAT_EQ(op.paints[1].color.alpha, 0.125f);
      EXPECT_EQ(overlay.fitBounds, base.fitBounds);
      EXPECT_EQ(overlay.fitMatrix, Matrix::I());
      EXPECT_FALSE(overlay.colorSource.fitsToGeometry);
    } else {
      ASSERT_EQ(op.paintSnapshots.size(), 1u);
    }
  }
  EXPECT_EQ(sink.glyphRuns[0].paintSnapshots[0].fitBounds,
            sink.glyphRuns[2].paintSnapshots[0].fitBounds);
  EXPECT_EQ(sink.glyphRuns[0].paintSnapshots[0].fitMatrix,
            sink.glyphRuns[2].paintSnapshots[0].fitMatrix);
  EXPECT_TRUE(sink.glyphRuns[0].textBlob != nullptr);
  EXPECT_TRUE(sink.glyphRuns[2].shape != nullptr);

  gradient->setColors({Color::Green(), Color::Red()});
  modifier->setFillColor(Color::Red());
  modifier->setStrokeColor(Color::Green());
  CollectingVectorDrawSink fullSink = {};
  ASSERT_TRUE(layer->prepareDraws(&fullSink, VectorPrepareLimits{}));
  ASSERT_EQ(fullSink.glyphRuns.size(), 4u);
  for (size_t i = 0; i < fullSink.glyphRuns.size(); i += 2) {
    const auto& op = fullSink.glyphRuns[i];
    ASSERT_EQ(op.paintSnapshots.size(), 1u);
    EXPECT_EQ(op.paintSnapshots[0].role, VectorPaintSnapshot::Role::Overlay);
    EXPECT_FLOAT_EQ(op.paintSnapshots[0].overrideWeight, 1);
    EXPECT_TRUE(op.paintSnapshots[0].shaderIsSolid);
    EXPECT_EQ(op.paintSnapshots[0].shaderSolidColor, op.paintSnapshots[0].colorSource.color);
    EXPECT_EQ(op.paintSnapshots[0].colorSource.color, i == 0 ? Color::Red() : Color::Green());
  }
  EXPECT_EQ(sink.glyphRuns[0].paintSnapshots[0].colorSource.colors,
            (std::vector<Color>{Color::Blue(), Color::White()}));
  EXPECT_EQ(sink.glyphRuns[0].paintSnapshots[1].colorSource.color, Color(1, 0, 0, 0.5f));

  auto repeater = Repeater::Make();
  repeater->setCopies(2);
  repeater->setOrder(RepeaterOrder::AboveOriginal);
  repeater->setPosition({100, 0});
  repeater->setStartAlpha(0.5f);
  repeater->setEndAlpha(0.5f);
  group->setElements({text, modifier, fill, stroke, repeater});
  CollectingVectorDrawSink copySink = {};
  ASSERT_TRUE(layer->prepareDraws(&copySink, VectorPrepareLimits{}));
  ASSERT_EQ(copySink.glyphRuns.size(), 8u);
  for (size_t i = 0; i < copySink.glyphRuns.size(); i++) {
    const auto& op = copySink.glyphRuns[i];
    EXPECT_EQ(op.drawOrdinal, i);
    EXPECT_EQ(op.geometryOrdinal, i / 4);
    EXPECT_EQ(op.runOrdinal, i % 2);
    ASSERT_EQ(op.copyProvenance.size(), 1u);
    EXPECT_EQ(op.copyProvenance[0].copyIndex, i / 4);
    EXPECT_FLOAT_EQ(op.paintSnapshots[0].scopePainterAlpha, 0.125f);
  }
}

TGFX_TEST(VectorLayerTest, PreparedDrawCopyAndMergeIdentity) {
  auto first = MakeRoundedRectangle();
  auto second = MakeRoundedRectangle();
  second->setPosition({250, 100});
  first->setSourceTag(first.get());
  second->setSourceTag(second.get());
  auto fill = MakeFillStyle(Color::Red());
  auto stroke = MakeStrokeStyle(Color::Blue(), 4);
  auto repeater = Repeater::Make();
  repeater->setCopies(2);
  repeater->setOrder(RepeaterOrder::AboveOriginal);
  repeater->setPosition({0, 100});
  repeater->setStartAlpha(0.5f);
  repeater->setEndAlpha(0.5f);
  repeater->setSourceTag(repeater.get());
  auto layer = VectorLayer::Make();
  layer->setContents({first, second, fill, stroke, repeater});
  CollectingVectorDrawSink sink = {};
  CollectingVectorDrawSink repeatedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&sink, VectorPrepareLimits{}));
  ASSERT_TRUE(layer->prepareDraws(&repeatedSink, VectorPrepareLimits{}));
  ASSERT_EQ(sink.shapes.size(), 8u);
  ASSERT_EQ(repeatedSink.shapes.size(), 8u);
  for (size_t i = 0; i < sink.shapes.size(); i++) {
    const auto& op = sink.shapes[i];
    EXPECT_EQ(op.drawOrdinal, i);
    EXPECT_EQ(op.geometryOrdinal, i / 4 * 2 + i % 2);
    EXPECT_EQ(op.geometryOrdinal, repeatedSink.shapes[i].geometryOrdinal);
    EXPECT_EQ(op.sourceTag, i % 2 == 0 ? first.get() : second.get());
    ASSERT_EQ(op.copyProvenance.size(), 1u);
    EXPECT_EQ(op.copyProvenance[0].sourceTag, repeater.get());
    EXPECT_EQ(op.copyProvenance[0].copyIndex, i / 4);
    EXPECT_EQ(op.copyProvenance[0].progress, static_cast<float>(i / 4));
    EXPECT_EQ(op.copyProvenance[0].matrix, Matrix::MakeTrans(0, i / 4 * 100));
    EXPECT_FLOAT_EQ(op.copyProvenance[0].alpha, 0.5f);
    EXPECT_FLOAT_EQ(op.paintSnapshots[0].scopePainterAlpha, 0.5f);
    ASSERT_EQ(op.sourceProvenance.size(), 1u);
    EXPECT_EQ(op.sourceProvenance[0].sourceTag, op.sourceTag);
    ASSERT_EQ(op.sourceProvenance[0].copyProvenance.size(), 1u);
  }
  EXPECT_NE(sink.shapes[0].drawOrdinal, sink.shapes[2].drawOrdinal);
  EXPECT_EQ(sink.shapes[0].geometryOrdinal, sink.shapes[2].geometryOrdinal);
  EXPECT_NE(sink.shapes[0].geometryOrdinal, sink.shapes[4].geometryOrdinal);

  auto outerRepeater = Repeater::Make();
  outerRepeater->setCopies(2);
  outerRepeater->setOrder(RepeaterOrder::AboveOriginal);
  outerRepeater->setPosition({200, 0});
  outerRepeater->setSourceTag(outerRepeater.get());
  layer->setContents({first, second, fill, stroke, repeater, outerRepeater});
  CollectingVectorDrawSink nestedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&nestedSink, VectorPrepareLimits{}));
  ASSERT_EQ(nestedSink.shapes.size(), 16u);
  for (size_t i = 0; i < nestedSink.shapes.size(); i++) {
    const auto& op = nestedSink.shapes[i];
    ASSERT_EQ(op.copyProvenance.size(), 2u);
    EXPECT_EQ(op.copyProvenance[0].sourceTag, repeater.get());
    EXPECT_EQ(op.copyProvenance[0].copyIndex, i % 8 / 4);
    EXPECT_EQ(op.copyProvenance[1].sourceTag, outerRepeater.get());
    EXPECT_EQ(op.copyProvenance[1].copyIndex, i / 8);
    ASSERT_EQ(op.sourceProvenance.size(), 1u);
    ASSERT_EQ(op.sourceProvenance[0].copyProvenance.size(), 2u);
  }

  auto merge = MergePath::Make();
  merge->setSourceTag(merge.get());
  layer->setContents({first, second, repeater, merge, fill});
  CollectingVectorDrawSink mergedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&mergedSink, VectorPrepareLimits{}));
  ASSERT_EQ(mergedSink.shapes.size(), 1u);
  const auto& merged = mergedSink.shapes[0];
  EXPECT_EQ(merged.sourceTag, merge.get());
  EXPECT_EQ(merged.sourceEndpoint, merge.get());
  EXPECT_EQ(merged.painterEndpoint, fill.get());
  ASSERT_EQ(merged.sourceProvenance.size(), 4u);
  for (size_t i = 0; i < merged.sourceProvenance.size(); i++) {
    EXPECT_EQ(merged.sourceProvenance[i].sourceTag, i % 2 == 0 ? first.get() : second.get());
    EXPECT_EQ(merged.sourceProvenance[i].runtimeEndpoint, i % 2 == 0 ? first.get() : second.get());
    ASSERT_EQ(merged.sourceProvenance[i].copyProvenance.size(), 1u);
    EXPECT_EQ(merged.sourceProvenance[i].copyProvenance[0].copyIndex, i / 2);
  }

  layer->setContents({first});
  CollectingVectorDrawSink ownSink = {};
  ASSERT_TRUE(layer->prepareDraws(&ownSink, VectorPrepareLimits{}));
  ASSERT_EQ(ownSink.ownGeometries.size(), 1u);
  EXPECT_EQ(ownSink.ownGeometries[0].sourceTag, first.get());
  EXPECT_EQ(ownSink.ownGeometries[0].geometryOrdinal, 0u);
  EXPECT_TRUE(ownSink.ownGeometries[0].paints.empty());
  EXPECT_TRUE(ownSink.ownGeometries[0].paintSnapshots.empty());
  EXPECT_EQ(ownSink.ownGeometries[0].colorSource, nullptr);
}

struct SurfacePixels {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba = {};
};

// Byte-wise RGBA_8888 sampling keeps results independent of the host byte order.
static std::optional<SurfacePixels> ReadSurfacePixels(Surface* surface) {
  SurfacePixels pixels = {};
  pixels.width = surface->width();
  pixels.height = surface->height();
  auto info =
      ImageInfo::Make(pixels.width, pixels.height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  pixels.rgba.resize(static_cast<size_t>(pixels.width) * static_cast<size_t>(pixels.height) * 4);
  if (!surface->readPixels(info, pixels.rgba.data())) {
    return std::nullopt;
  }
  return pixels;
}

static PMColor SamplePixelColor(const SurfacePixels& pixels, int x, int y) {
  auto offset =
      (static_cast<size_t>(y) * static_cast<size_t>(pixels.width) + static_cast<size_t>(x)) * 4;
  return {static_cast<float>(pixels.rgba[offset]) / 255.0f,
          static_cast<float>(pixels.rgba[offset + 1]) / 255.0f,
          static_cast<float>(pixels.rgba[offset + 2]) / 255.0f,
          static_cast<float>(pixels.rgba[offset + 3]) / 255.0f};
}

static int CountNonWhitePixels(const SurfacePixels& pixels) {
  int count = 0;
  for (size_t offset = 0; offset < pixels.rgba.size(); offset += 4) {
    if (pixels.rgba[offset] != 255 || pixels.rgba[offset + 1] != 255 ||
        pixels.rgba[offset + 2] != 255) {
      count++;
    }
  }
  return count;
}

/**
 * Replaying prepared draws through a plain Layer must match the VectorLayer's bounds, hit testing,
 * and pixels, including fill, stroke, repeater copies, text overlay, and unpainted geometry.
 */
TGFX_TEST(VectorLayerTest, PreparedRecorderOutputEquivalent) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 36);
  auto layer = VectorLayer::Make();
  auto gradient = Gradient::MakeLinear({0, 0}, {1, 1}, {Color::Red(), Color::Blue()}, {0, 1});
  auto shapeGroup = VectorGroup::Make();
  auto repeater = Repeater::Make();
  repeater->setCopies(2);
  repeater->setPosition({150, 0});
  shapeGroup->setElements({MakeRoundedRectangle(), FillStyle::Make(gradient),
                           MakeStrokeStyle(Color::Green(), 4), repeater});
  shapeGroup->setAlpha(0.5f);
  auto text = Text::Make(TextBlob::MakeFrom("ABC", font));
  text->setPosition({50, 240});
  auto modifier = TextModifier::Make();
  modifier->setFillColor(Color(1, 0, 0, 0.5f));
  auto selector = std::make_shared<RangeSelector>();
  selector->setUnit(SelectorUnit::Index);
  selector->setStart(0);
  selector->setEnd(1);
  modifier->setSelectors({selector});
  auto textGroup = VectorGroup::Make();
  textGroup->setElements({text, modifier, MakeFillStyle(Color::Blue())});
  auto own = MakeRoundedRectangle();
  own->setPosition({350, 240});
  layer->setContents({shapeGroup, textGroup, own});

  CollectingVectorDrawSink preparedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&preparedSink, VectorPrepareLimits{}));
  ASSERT_FALSE(preparedSink.shapes.empty());
  ASSERT_FALSE(preparedSink.glyphRuns.empty());
  ASSERT_EQ(preparedSink.ownGeometries.size(), 1u);
  size_t repeatedShapes = 0;
  size_t overlayPaints = 0;
  for (const auto& op : preparedSink.shapes) {
    if (!op.copyProvenance.empty()) {
      repeatedShapes++;
    }
  }
  for (const auto& op : preparedSink.glyphRuns) {
    for (const auto& paint : op.paintSnapshots) {
      if (paint.role == VectorPaintSnapshot::Role::Overlay) {
        overlayPaints++;
      }
    }
  }
  EXPECT_GT(repeatedShapes, 0u);
  EXPECT_GT(overlayPaints, 0u);

  auto replayLayer = PreparedReplayLayer::Make();
  replayLayer->setDraws(std::move(preparedSink.draws));

  constexpr int Width = 450;
  constexpr int Height = 350;
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(layer);
  auto replayDisplayList = std::make_unique<DisplayList>();
  replayDisplayList->setRenderMode(RenderMode::Direct);
  replayDisplayList->setBackgroundColor(Color::White());
  replayDisplayList->root()->addChild(replayLayer);

  auto actualBounds = layer->getBounds();
  EXPECT_FALSE(actualBounds.isEmpty());
  EXPECT_EQ(actualBounds, replayLayer->getBounds());
  EXPECT_EQ(layer->getBounds(nullptr, true), replayLayer->getBounds(nullptr, true));
  EXPECT_TRUE(actualBounds.contains(75, 75));
  EXPECT_FALSE(actualBounds.contains(350, 240));
  EXPECT_TRUE(layer->hitTestPoint(75, 75, true));
  EXPECT_TRUE(replayLayer->hitTestPoint(75, 75, true));
  EXPECT_FALSE(layer->hitTestPoint(350, 240, true));
  EXPECT_FALSE(replayLayer->hitTestPoint(350, 240, true));

  auto actualSurface = Surface::Make(context, Width, Height);
  auto replaySurface = Surface::Make(context, Width, Height);
  ASSERT_TRUE(actualSurface != nullptr);
  ASSERT_TRUE(replaySurface != nullptr);
  displayList->render(actualSurface.get());
  replayDisplayList->render(replaySurface.get());

  // One full-surface readback feeds every sample and the exact pixel comparison.
  auto actualPixels = ReadSurfacePixels(actualSurface.get());
  auto replayPixels = ReadSurfacePixels(replaySurface.get());
  ASSERT_TRUE(actualPixels.has_value());
  ASSERT_TRUE(replayPixels.has_value());

  auto actualDrawnPixels = CountNonWhitePixels(*actualPixels);
  EXPECT_GT(actualDrawnPixels, 1000);
  EXPECT_EQ(actualDrawnPixels, CountNonWhitePixels(*replayPixels));

  auto firstCopy = SamplePixelColor(*actualPixels, 75, 75);
  EXPECT_GT(firstCopy.red, firstCopy.green + 0.1f);
  EXPECT_GT(firstCopy.red, firstCopy.blue + 0.1f);
  EXPECT_GT(firstCopy.green, 0.25f);
  EXPECT_LT(firstCopy.green, 0.9f);
  auto secondCopy = SamplePixelColor(*actualPixels, 225, 75);
  EXPECT_GT(secondCopy.red, secondCopy.green + 0.1f);
  auto strokePixel = SamplePixelColor(*actualPixels, 100, 51);
  EXPECT_GT(strokePixel.green, 0.4f);
  EXPECT_GT(strokePixel.green, strokePixel.red + 0.15f);
  EXPECT_GT(strokePixel.green, strokePixel.blue + 0.15f);
  EXPECT_EQ(SamplePixelColor(*actualPixels, 175, 100), PMColor::White());
  EXPECT_EQ(SamplePixelColor(*actualPixels, 350, 240), PMColor::White());

  int textOverlayPixels = 0;
  int textBasePixels = 0;
  // The modifier paints glyph 0 red over the blue fill; glyphs 1-2 keep the blue fill.
  for (int y = 200; y < 250; y++) {
    for (int x = 45; x < 150; x++) {
      auto color = SamplePixelColor(*actualPixels, x, y);
      if (color.red > 0.3f && color.blue > 0.3f && color.green < 0.2f) {
        textOverlayPixels++;
      }
      if (color.red < 0.2f && color.blue > 0.7f && color.green < 0.2f) {
        textBasePixels++;
      }
    }
  }
  EXPECT_GT(textOverlayPixels, 0);
  EXPECT_GT(textBasePixels, 0);

  EXPECT_EQ(actualPixels->rgba, replayPixels->rgba);
}

TGFX_TEST(VectorLayerTest, PreparedDrawBudgetExhaustion) {
  auto layer = VectorLayer::Make();
  auto rectangle = MakeRoundedRectangle();
  auto fill = MakeFillStyle(Color::Red());
  layer->setContents({rectangle, fill});
  VectorPrepareLimits limits = {};
  limits.maxDraws = 0;
  CollectingVectorDrawSink zeroDrawSink = {};
  EXPECT_FALSE(layer->prepareDraws(&zeroDrawSink, limits));
  EXPECT_TRUE(zeroDrawSink.draws.empty());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rectangle->_cachedShape, nullptr));

  auto polystar = Polystar::Make();
  polystar->setPointCount(100);
  layer->setContents({polystar, fill});
  limits = {};
  limits.maxGeometryPoints = 10;
  CollectingVectorDrawSink pointSink = {};
  EXPECT_FALSE(layer->prepareDraws(&pointSink, limits));
  EXPECT_TRUE(pointSink.draws.empty());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(polystar->_cachedShape, nullptr));
  polystar->setPointCount(std::numeric_limits<float>::infinity());
  limits = {};
  CollectingVectorDrawSink infinitePointSink = {};
  EXPECT_FALSE(layer->prepareDraws(&infinitePointSink, limits));
  EXPECT_TRUE(infinitePointSink.draws.empty());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(polystar->_cachedShape, nullptr));

  auto child = VectorGroup::Make();
  child->setElements({rectangle, fill});
  auto parent = VectorGroup::Make();
  parent->setElements({child});
  layer->setContents({parent});
  limits = {};
  limits.maxDepth = 1;
  CollectingVectorDrawSink depthSink = {};
  EXPECT_FALSE(layer->prepareDraws(&depthSink, limits));
  EXPECT_TRUE(depthSink.draws.empty());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rectangle->_cachedShape, nullptr));

  auto repeater = Repeater::Make();
  repeater->setCopies(2);
  layer->setContents({rectangle, fill, repeater});
  limits = {};
  limits.maxDraws = 2;
  CollectingVectorDrawSink copyAllocationSink = {};
  EXPECT_FALSE(layer->prepareDraws(&copyAllocationSink, limits));
  EXPECT_TRUE(copyAllocationSink.draws.empty());
  limits.maxDraws = 3;
  limits.maxCopies = 2;
  CollectingVectorDrawSink exactCopySink = {};
  ASSERT_TRUE(layer->prepareDraws(&exactCopySink, limits));
  EXPECT_EQ(exactCopySink.shapes.size(), 2u);
  repeater->setCopies(std::numeric_limits<float>::quiet_NaN());
  CollectingVectorDrawSink nanCopySink = {};
  EXPECT_FALSE(layer->prepareDraws(&nanCopySink, limits));
  EXPECT_TRUE(nanCopySink.draws.empty());
  repeater->setCopies(std::numeric_limits<float>::infinity());
  CollectingVectorDrawSink infiniteCopySink = {};
  EXPECT_FALSE(layer->prepareDraws(&infiniteCopySink, limits));
  EXPECT_TRUE(infiniteCopySink.draws.empty());
  repeater->setCopies(100);
  CollectingVectorDrawSink copyCountSink = {};
  EXPECT_FALSE(layer->prepareDraws(&copyCountSink, limits));
  EXPECT_TRUE(copyCountSink.draws.empty());

  repeater->setCopies(2);
  auto firstGroup = VectorGroup::Make();
  auto secondGroup = VectorGroup::Make();
  firstGroup->setElements({rectangle, fill, repeater});
  secondGroup->setElements({rectangle, fill, repeater});
  layer->setContents({firstGroup, secondGroup});
  limits = {};
  limits.maxCopies = 2;
  CollectingVectorDrawSink sharedCopySink = {};
  EXPECT_FALSE(layer->prepareDraws(&sharedCopySink, limits));
  EXPECT_TRUE(sharedCopySink.draws.empty());

  auto gradient = Gradient::MakeLinear({0, 0}, {1, 0}, {Color::Red(), Color::Blue()}, {0, 1});
  layer->setContents({rectangle, FillStyle::Make(gradient)});
  limits = {};
  limits.maxGeometryPoints = 20;
  CollectingVectorDrawSink stopSink = {};
  EXPECT_FALSE(layer->prepareDraws(&stopSink, limits));
  EXPECT_TRUE(stopSink.draws.empty());

  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 36);
  auto text = Text::Make(TextBlob::MakeFrom("ABC", font));
  layer->setContents({text, fill});
  limits = {};
  limits.maxGlyphs = 2;
  CollectingVectorDrawSink glyphSink = {};
  EXPECT_FALSE(layer->prepareDraws(&glyphSink, limits));
  EXPECT_TRUE(glyphSink.draws.empty());
  limits.maxGlyphs = 3;
  CollectingVectorDrawSink exactGlyphSink = {};
  ASSERT_TRUE(layer->prepareDraws(&exactGlyphSink, limits));
  EXPECT_EQ(exactGlyphSink.glyphRuns.size(), 1u);
  auto modifier = TextModifier::Make();
  modifier->setFillColor(Color::Blue());
  layer->setContents({text, modifier, fill});
  CollectingVectorDrawSink expandedGlyphSink = {};
  EXPECT_FALSE(layer->prepareDraws(&expandedGlyphSink, limits));
  EXPECT_TRUE(expandedGlyphSink.draws.empty());
}

// A non-finite repeater offset skips only that element while recording, so the rectangle and fill
// still draw; the same scene fails as an all-or-nothing export.
static void VerifyNonFiniteRepeaterOffsetOnlySkipsElement(Context* context) {
  auto layer = VectorLayer::Make();
  auto repeater = Repeater::Make();
  repeater->setCopies(2);
  repeater->setOffset(std::numeric_limits<float>::infinity());
  layer->setContents({MakeRoundedRectangle(), MakeFillStyle(Color::Red()), repeater});

  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(layer);
  EXPECT_EQ(layer->getBounds(), Rect::MakeXYWH(50, 50, 100, 100));

  constexpr int Size = 200;
  auto surface = Surface::Make(context, Size, Size);
  ASSERT_TRUE(surface != nullptr);
  displayList->render(surface.get());
  EXPECT_EQ(surface->getColor(100, 100), PMColor::Red());
  EXPECT_EQ(surface->getColor(25, 25), PMColor::White());

  VectorPrepareLimits limits = {};
  CollectingVectorDrawSink sink = {};
  EXPECT_FALSE(layer->prepareDraws(&sink, limits));
  EXPECT_TRUE(sink.draws.empty());
}

TGFX_TEST(VectorLayerTest, PreparedDefaultDepthBudgetRejectsNestedGroup) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  // One group deeper than the default maxDepth of 256; only the innermost group paints.
  constexpr size_t GroupCount = 257;
  auto innermost = VectorGroup::Make();
  innermost->setElements({MakeRoundedRectangle(), MakeFillStyle(Color::Red())});
  std::shared_ptr<VectorGroup> root = innermost;
  for (size_t i = 1; i < GroupCount; i++) {
    auto parent = VectorGroup::Make();
    parent->setElements({root});
    root = std::move(parent);
  }
  auto layer = VectorLayer::Make();
  layer->setContents({root});

  // Pass the default budget explicitly so the rejection is attributable to the 256 depth ceiling.
  VectorPrepareLimits limits = {};
  ASSERT_EQ(limits.maxDepth, 256u);
  CollectingVectorDrawSink rejectedSink = {};
  VectorPrepareUsage usage = {};
  EXPECT_FALSE(layer->prepareDraws(&rejectedSink, limits, &usage));
  EXPECT_TRUE(rejectedSink.shapes.empty());
  EXPECT_TRUE(rejectedSink.glyphRuns.empty());
  EXPECT_TRUE(rejectedSink.ownGeometries.empty());
  EXPECT_TRUE(rejectedSink.draws.empty());
  EXPECT_EQ(usage.limit, VectorPrepareUsage::Limit::Depth);
  EXPECT_EQ(usage.peakDepth, limits.maxDepth);
  EXPECT_EQ(usage.draws, 0u);
  EXPECT_EQ(usage.geometries, 0u);
  EXPECT_EQ(usage.painters, 0u);
  EXPECT_EQ(usage.captures, 0u);
  EXPECT_EQ(usage.geometryPoints, 0u);
  EXPECT_EQ(usage.glyphs, 0u);
  EXPECT_EQ(usage.copies, 0u);
  EXPECT_EQ(usage.metadataEntries, 0u);

  // Recording has no export budget, so the same layer still bounds, hits, and renders.
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(layer);
  auto bounds = layer->getBounds();
  EXPECT_EQ(bounds, Rect::MakeXYWH(50, 50, 100, 100));
  EXPECT_FLOAT_EQ(bounds.width() * bounds.height(), 10000.0f);
  EXPECT_TRUE(layer->hitTestPoint(100, 100, true));
  EXPECT_FALSE(layer->hitTestPoint(25, 25, true));

  constexpr int SurfaceSize = 200;
  auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
  ASSERT_TRUE(surface != nullptr);
  displayList->render(surface.get());
  auto drawnPixels = CountNonWhitePixels(surface.get(), SurfaceSize, SurfaceSize);
  EXPECT_GT(drawnPixels, 9000);
  EXPECT_LT(drawnPixels, 10000);
  EXPECT_EQ(surface->getColor(100, 100), PMColor::Red());
  EXPECT_EQ(surface->getColor(25, 25), PMColor::White());

  VerifyNonFiniteRepeaterOffsetOnlySkipsElement(context);
}

TGFX_TEST(VectorLayerTest, PreparedAlphaFactorScopeAndZeroRecovery) {
  auto rectangle = MakeRoundedRectangle();
  auto innerFill = MakeFillStyle(Color::Red());
  innerFill->setAlpha(0.5f);
  innerFill->setSourceTag(innerFill.get());
  auto group = VectorGroup::Make();
  group->setSourceTag(group.get());
  group->setAlpha(0);
  group->setElements({rectangle, innerFill});
  auto outerFill = MakeFillStyle(Color::Blue());
  outerFill->setAlpha(0.25f);
  outerFill->setSourceTag(outerFill.get());
  auto layer = VectorLayer::Make();
  layer->setContents({group, outerFill});
  CollectingVectorDrawSink zeroSink = {};
  ASSERT_TRUE(layer->prepareDraws(&zeroSink, VectorPrepareLimits{}));
  ASSERT_EQ(zeroSink.shapes.size(), 2u);
  const auto& inner = zeroSink.shapes[0].paintSnapshots[0];
  const auto& outer = zeroSink.shapes[1].paintSnapshots[0];
  ASSERT_EQ(inner.alphaFactors.size(), 2u);
  EXPECT_EQ(inner.alphaFactors[0].kind, VectorAlphaFactor::Kind::Painter);
  EXPECT_EQ(inner.alphaFactors[0].sourceTag, innerFill.get());
  EXPECT_FLOAT_EQ(inner.alphaFactors[0].alpha, 0.5f);
  EXPECT_EQ(inner.alphaFactors[1].kind, VectorAlphaFactor::Kind::Group);
  EXPECT_EQ(inner.alphaFactors[1].sourceTag, group.get());
  EXPECT_FLOAT_EQ(inner.alphaFactors[1].alpha, 0);
  EXPECT_FLOAT_EQ(inner.scopePainterAlpha, 0);
  ASSERT_EQ(outer.alphaFactors.size(), 1u);
  EXPECT_EQ(outer.alphaFactors[0].kind, VectorAlphaFactor::Kind::Painter);
  EXPECT_EQ(outer.alphaFactors[0].sourceTag, outerFill.get());
  EXPECT_FLOAT_EQ(outer.scopePainterAlpha, 0.25f);

  group->setAlpha(0.5f);
  CollectingVectorDrawSink recoveredSink = {};
  ASSERT_TRUE(layer->prepareDraws(&recoveredSink, VectorPrepareLimits{}));
  ASSERT_EQ(recoveredSink.shapes.size(), 2u);
  EXPECT_FLOAT_EQ(recoveredSink.shapes[0].paintSnapshots[0].scopePainterAlpha, 0.25f);
  EXPECT_FLOAT_EQ(recoveredSink.shapes[1].paintSnapshots[0].scopePainterAlpha, 0.25f);
  EXPECT_FLOAT_EQ(inner.scopePainterAlpha, 0);
  EXPECT_FLOAT_EQ(inner.alphaFactors[1].alpha, 0);
}

TGFX_TEST(VectorLayerTest, PreparedPostCaptureModifierDependencies) {
  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 36);
  auto text = Text::Make(TextBlob::MakeFrom("AB", font));
  text->setPosition({0, 40});
  auto fill = MakeFillStyle(Color::Blue());
  auto selector = std::make_shared<RangeSelector>();
  selector->setSourceTag(selector.get());
  selector->setUnit(SelectorUnit::Index);
  selector->setStart(0);
  selector->setEnd(1);
  auto modifier = TextModifier::Make();
  modifier->setSourceTag(modifier.get());
  modifier->setSelectors({selector});
  modifier->setAlpha(0);
  auto textPath = TextPath::Make();
  textPath->setSourceTag(textPath.get());
  Path path = {};
  path.moveTo(0, 0);
  path.lineTo(200, 0);
  textPath->setPath(path);
  auto group = VectorGroup::Make();
  group->setSourceTag(group.get());
  group->setPosition({50, 50});
  group->setElements({text, fill, modifier, textPath});
  auto layer = VectorLayer::Make();
  layer->setContents({group});
  CollectingVectorDrawSink sink = {};
  ASSERT_TRUE(layer->prepareDraws(&sink, VectorPrepareLimits{}));
  ASSERT_EQ(sink.glyphRuns.size(), 2u);
  EXPECT_FLOAT_EQ(sink.glyphRuns[0].paintSnapshots[0].glyphAlpha, 0);
  EXPECT_FLOAT_EQ(sink.glyphRuns[1].paintSnapshots[0].glyphAlpha, 1);
  for (const auto& op : sink.glyphRuns) {
    ASSERT_EQ(op.dependencies.size(), 4u);
    EXPECT_EQ(op.dependencies[0].kind, VectorGeometryDependency::Kind::TextModifier);
    EXPECT_EQ(op.dependencies[0].sourceTag, modifier.get());
    EXPECT_EQ(op.dependencies[1].kind, VectorGeometryDependency::Kind::TextSelector);
    EXPECT_EQ(op.dependencies[1].sourceTag, selector.get());
    EXPECT_EQ(op.dependencies[2].kind, VectorGeometryDependency::Kind::TextPath);
    EXPECT_EQ(op.dependencies[2].sourceTag, textPath.get());
    EXPECT_EQ(op.dependencies[3].kind, VectorGeometryDependency::Kind::GroupTransform);
    EXPECT_EQ(op.dependencies[3].sourceTag, group.get());
  }
  modifier->setAlpha(1);
  CollectingVectorDrawSink recoveredSink = {};
  ASSERT_TRUE(layer->prepareDraws(&recoveredSink, VectorPrepareLimits{}));
  ASSERT_EQ(recoveredSink.glyphRuns.size(), 1u);
  EXPECT_FLOAT_EQ(recoveredSink.glyphRuns[0].paintSnapshots[0].glyphAlpha, 1);
  EXPECT_FLOAT_EQ(sink.glyphRuns[0].paintSnapshots[0].glyphAlpha, 0);
}

TGFX_TEST(VectorLayerTest, PreparedZeroLimitsAndSourceNoops) {
  auto layer = VectorLayer::Make();
  auto repeater = Repeater::Make();
  repeater->setCopies(2);
  repeater->setSourceTag(repeater.get());
  layer->setContents({repeater});
  VectorPrepareLimits limits = {};
  limits.maxDraws = 0;
  limits.maxGeometryPoints = 0;
  limits.maxGlyphs = 0;
  limits.maxCopies = 0;
  limits.maxDepth = 0;
  CollectingVectorDrawSink emptySink = {};
  ASSERT_TRUE(layer->prepareDraws(&emptySink, limits));
  EXPECT_TRUE(emptySink.draws.empty());
  repeater->setCopies(-2);
  CollectingVectorDrawSink emptyNegativeSink = {};
  ASSERT_TRUE(layer->prepareDraws(&emptyNegativeSink, limits));
  EXPECT_TRUE(emptyNegativeSink.draws.empty());
  layer->setContents({ShapePath::Make(), MakeFillStyle(Color::Red())});
  CollectingVectorDrawSink emptyPathSink = {};
  ASSERT_TRUE(layer->prepareDraws(&emptyPathSink, limits));
  EXPECT_TRUE(emptyPathSink.draws.empty());

  auto rectangle = MakeRoundedRectangle();
  auto fill = MakeFillStyle(Color::Red());
  layer->setContents({rectangle, fill, repeater});
  limits = {};
  limits.maxCopies = 0;
  CollectingVectorDrawSink negativeSink = {};
  ASSERT_TRUE(layer->prepareDraws(&negativeSink, limits));
  ASSERT_EQ(negativeSink.shapes.size(), 1u);
  EXPECT_TRUE(negativeSink.shapes[0].copyProvenance.empty());
  ASSERT_EQ(negativeSink.shapes[0].dependencies.size(), 1u);
  EXPECT_EQ(negativeSink.shapes[0].dependencies[0].kind, VectorGeometryDependency::Kind::Repeater);
  EXPECT_EQ(negativeSink.shapes[0].dependencies[0].sourceTag, repeater.get());
  repeater->setCopies(0);
  CollectingVectorDrawSink zeroCopySink = {};
  ASSERT_TRUE(layer->prepareDraws(&zeroCopySink, limits));
  EXPECT_TRUE(zeroCopySink.draws.empty());

  auto polystar = Polystar::Make();
  polystar->setPointCount(-2);
  layer->setContents({polystar, fill});
  limits.maxDraws = 3;
  limits.maxGeometryPoints = 0;
  limits.maxGlyphs = 0;
  limits.maxDepth = 0;
  CollectingVectorDrawSink negativePointSink = {};
  ASSERT_TRUE(layer->prepareDraws(&negativePointSink, limits));
  EXPECT_TRUE(negativePointSink.draws.empty());

  layer->setContents({});
  limits.maxDraws = std::numeric_limits<size_t>::max();
  CollectingVectorDrawSink overflowSink = {};
  EXPECT_FALSE(layer->prepareDraws(&overflowSink, limits));
  EXPECT_TRUE(overflowSink.draws.empty());
}

TGFX_TEST(VectorLayerTest, PreparedKnownGlyphPointAndWrapperBudgets) {
  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 36);
  auto blob = TextBlob::MakeFrom("ABC", font);
  ASSERT_TRUE(blob != nullptr);
  size_t points = 0;
  for (const auto& run : *blob) {
    for (size_t i = 0; i < run.glyphCount; i++) {
      Path path = {};
      if (run.font.getPath(run.glyphs[i], &path)) {
        points += static_cast<size_t>(path.countPoints());
      }
    }
  }
  ASSERT_GT(points, 0u);
  auto text = Text::Make(blob);
  auto layer = VectorLayer::Make();
  layer->setContents({text, MakeFillStyle(Color::Red())});
  VectorPrepareLimits limits = {};
  limits.maxGeometryPoints = points - 1;
  CollectingVectorDrawSink sourcePointSink = {};
  EXPECT_FALSE(layer->prepareDraws(&sourcePointSink, limits));
  EXPECT_TRUE(sourcePointSink.draws.empty());
  limits.maxGeometryPoints = points * 2;
  limits.maxGlyphs = 3;
  CollectingVectorDrawSink exactPointSink = {};
  ASSERT_TRUE(layer->prepareDraws(&exactPointSink, limits));
  EXPECT_EQ(exactPointSink.glyphRuns.size(), 1u);

  auto stroke = MakeStrokeStyle(Color::Blue(), 4);
  stroke->setStrokeAlign(StrokeAlign::Inside);
  layer->setContents({text, stroke});
  CollectingVectorDrawSink wrapperSink = {};
  EXPECT_FALSE(layer->prepareDraws(&wrapperSink, limits));
  EXPECT_TRUE(wrapperSink.draws.empty());
  limits.maxGlyphs = 6;
  CollectingVectorDrawSink exactWrapperSink = {};
  ASSERT_TRUE(layer->prepareDraws(&exactWrapperSink, limits));
  ASSERT_EQ(exactWrapperSink.glyphRuns.size(), 1u);
  EXPECT_TRUE(exactWrapperSink.glyphRuns[0].shape != nullptr);
}

class AdvanceCountingScalerContext final : public ScalerContext {
 public:
  AdvanceCountingScalerContext(std::shared_ptr<Typeface> typeface, float size,
                               std::shared_ptr<size_t> advanceCounter)
      : ScalerContext(std::move(typeface), size), advanceCount(std::move(advanceCounter)) {
  }

  Rect getBounds(GlyphID, bool, bool) const override {
    return Rect::MakeWH(10, 10);
  }

  float getAdvance(GlyphID, bool) const override {
    ++(*advanceCount);
    return 10.0f;
  }

  Point getVerticalOffset(GlyphID) const override {
    return {};
  }

  bool generatePath(GlyphID, bool, bool, Path* path) const override {
    if (path == nullptr) {
      return false;
    }
    path->reset();
    path->addRect(Rect::MakeWH(10, 10));
    return true;
  }

  Rect getImageTransform(GlyphID, bool, const Stroke*, Matrix*) const override {
    return {};
  }

  bool readPixels(GlyphID, bool, const Stroke*, const ImageInfo&, void*,
                  const Point&) const override {
    return false;
  }

 protected:
  FontMetrics onComputeFontMetrics() const override {
    return {};
  }

 private:
  std::shared_ptr<size_t> advanceCount = nullptr;
};

// Its scaler contexts count getAdvance calls so tests can observe advances.
class AdvanceCountingTypeface final : public Typeface {
 public:
  static std::shared_ptr<AdvanceCountingTypeface> Make() {
    auto typeface = std::shared_ptr<AdvanceCountingTypeface>(new AdvanceCountingTypeface());
    typeface->weakThis = typeface;
    return typeface;
  }

  void resetAdvanceCount() const {
    *advanceCount = 0;
  }

  size_t getAdvanceCount() const {
    return *advanceCount;
  }

  uint32_t uniqueID() const override {
    return _uniqueID;
  }

  std::string fontFamily() const override {
    return "AdvanceCounting";
  }

  std::string fontStyle() const override {
    return "Regular";
  }

  size_t glyphsCount() const override {
    return 26;
  }

  int unitsPerEm() const override {
    return 1000;
  }

  bool hasColor() const override {
    return false;
  }

  bool hasOutlines() const override {
    return true;
  }

  GlyphID getGlyphID(Unichar unichar) const override {
    if (unichar < 'A' || unichar > 'Z') {
      return 0;
    }
    return static_cast<GlyphID>(unichar - 'A' + 1);
  }

  std::unique_ptr<Stream> openStream() const override {
    return nullptr;
  }

  std::shared_ptr<Data> copyTableData(FontTableTag) const override {
    return nullptr;
  }

 private:
  AdvanceCountingTypeface() = default;

  std::shared_ptr<ScalerContext> onCreateScalerContext(float size) const override {
    return std::make_shared<AdvanceCountingScalerContext>(weakThis.lock(), size, advanceCount);
  }

  std::shared_ptr<size_t> advanceCount = std::make_shared<size_t>(0);
  uint32_t _uniqueID = UniqueID::Next();
};

TGFX_TEST(VectorLayerTest, PreparedTextGlyphBudgetRejectsBeforeAdvances) {
  auto typeface = AdvanceCountingTypeface::Make();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 36);
  auto blob = TextBlob::MakeFrom("ABC", font);
  ASSERT_TRUE(blob != nullptr);
  auto text = Text::Make(blob);
  ASSERT_TRUE(text != nullptr);
  // Text::Make() iterates the blob to validate anchors, so clear construction-time advances.
  typeface->resetAdvanceCount();

  auto layer = VectorLayer::Make();
  layer->setContents({text, MakeFillStyle(Color::Red())});
  VectorPrepareLimits limits = {};
  limits.maxGlyphs = 2;
  CollectingVectorDrawSink rejectedSink = {};
  EXPECT_FALSE(layer->prepareDraws(&rejectedSink, limits));
  EXPECT_TRUE(rejectedSink.draws.empty());
  EXPECT_EQ(typeface->getAdvanceCount(), 0u);

  limits.maxGlyphs = 3;
  CollectingVectorDrawSink acceptedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&acceptedSink, limits));
  ASSERT_EQ(acceptedSink.glyphRuns.size(), 1u);
  EXPECT_GT(typeface->getAdvanceCount(), 0u);

  TextBlobBuilder builder;
  auto firstRun = builder.allocRun(font, 2, 0, 0);
  firstRun.glyphs[0] = 1;
  firstRun.glyphs[1] = 2;
  auto secondRun = builder.allocRun(font, 1, 120, 0);
  secondRun.glyphs[0] = 3;
  auto multiRunBlob = builder.build();
  ASSERT_TRUE(multiRunBlob != nullptr);
  auto multiRunText = Text::Make(multiRunBlob);
  ASSERT_TRUE(multiRunText != nullptr);
  typeface->resetAdvanceCount();

  layer->setContents({multiRunText, MakeFillStyle(Color::Red())});
  limits = {};
  limits.maxGlyphs = 2;
  CollectingVectorDrawSink cumulativeSink = {};
  EXPECT_FALSE(layer->prepareDraws(&cumulativeSink, limits));
  EXPECT_TRUE(cumulativeSink.draws.empty());
  EXPECT_EQ(typeface->getAdvanceCount(), 0u);

  limits.maxGlyphs = 3;
  CollectingVectorDrawSink exactSink = {};
  ASSERT_TRUE(layer->prepareDraws(&exactSink, limits));
  ASSERT_EQ(exactSink.glyphRuns.size(), 1u);

  layer->setContents({multiRunText, MakeFillStyle(Color::Red())});
  typeface->resetAdvanceCount();
  limits = {};
  limits.maxGlyphs = 3;
  limits.maxGeometryPoints = 1;
  CollectingVectorDrawSink pointSink = {};
  EXPECT_FALSE(layer->prepareDraws(&pointSink, limits));
  EXPECT_TRUE(pointSink.draws.empty());
  EXPECT_EQ(typeface->getAdvanceCount(), 0u);

  limits = {};
  limits.maxGlyphs = 3;
  layer->setContents({multiRunText});
  typeface->resetAdvanceCount();
  CollectingVectorDrawSink wrapperSink = {};
  EXPECT_FALSE(layer->prepareDraws(&wrapperSink, limits));
  EXPECT_TRUE(wrapperSink.draws.empty());
  EXPECT_EQ(typeface->getAdvanceCount(), 0u);

  auto modifier = TextModifier::Make();
  modifier->setFillColor(Color::Blue());
  layer->setContents({multiRunText, modifier});
  typeface->resetAdvanceCount();
  CollectingVectorDrawSink expandSink = {};
  EXPECT_FALSE(layer->prepareDraws(&expandSink, limits));
  EXPECT_TRUE(expandSink.draws.empty());
  EXPECT_EQ(typeface->getAdvanceCount(), 0u);
}

TGFX_TEST(VectorLayerTest, PreparedDashNormalizationBudget) {
  auto layer = VectorLayer::Make();
  auto stroke = MakeStrokeStyle(Color::Blue(), 4);
  stroke->setDashes({3, 4, 5});
  layer->setContents({MakeRoundedRectangle(), stroke});
  VectorPrepareLimits limits = {};
  limits.maxGeometryPoints = 37;
  CollectingVectorDrawSink rejectedSink = {};
  EXPECT_FALSE(layer->prepareDraws(&rejectedSink, limits));
  EXPECT_TRUE(rejectedSink.draws.empty());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(stroke->_cachedDashEffect, nullptr));
  limits.maxGeometryPoints = 55;
  CollectingVectorDrawSink acceptedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&acceptedSink, limits));
  ASSERT_EQ(acceptedSink.shapes.size(), 1u);
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(stroke->_cachedDashEffect != nullptr));
}

TGFX_TEST(VectorLayerTest, PreparedRuntimeEndpointsDistinguishAuthoredReuse) {
  int geometryTag = 0;
  int painterTag = 0;
  int groupTag = 0;
  int repeaterTag = 0;
  auto firstRectangle = MakeRoundedRectangle();
  auto lastRectangle = MakeRoundedRectangle();
  firstRectangle->setSourceTag(&geometryTag);
  lastRectangle->setSourceTag(&geometryTag);
  auto firstFill = MakeFillStyle(Color::Red());
  auto lastFill = MakeFillStyle(Color::Blue());
  firstFill->setSourceTag(&painterTag);
  lastFill->setSourceTag(&painterTag);
  firstFill->setAlpha(0.5f);
  lastFill->setAlpha(0.75f);
  auto firstGroup = VectorGroup::Make();
  auto lastGroup = VectorGroup::Make();
  firstGroup->setSourceTag(&groupTag);
  lastGroup->setSourceTag(&groupTag);
  firstGroup->setAlpha(0.25f);
  lastGroup->setAlpha(0.5f);
  firstGroup->setElements({firstRectangle, firstFill});
  lastGroup->setElements({lastRectangle, lastFill});
  auto layer = VectorLayer::Make();
  layer->setContents({firstGroup, lastGroup});
  CollectingVectorDrawSink sink = {};
  ASSERT_TRUE(layer->prepareDraws(&sink, VectorPrepareLimits{}));
  ASSERT_EQ(sink.shapes.size(), 2u);
  const auto& first = sink.shapes[0];
  const auto& last = sink.shapes[1];
  EXPECT_EQ(first.sourceTag, last.sourceTag);
  EXPECT_EQ(first.painterTag, last.painterTag);
  EXPECT_EQ(first.sourceEndpoint, firstRectangle.get());
  EXPECT_EQ(last.sourceEndpoint, lastRectangle.get());
  EXPECT_EQ(first.painterEndpoint, firstFill.get());
  EXPECT_EQ(last.painterEndpoint, lastFill.get());
  EXPECT_NE(first.sourceEndpoint, last.sourceEndpoint);
  EXPECT_NE(first.painterEndpoint, last.painterEndpoint);
  ASSERT_EQ(first.sourceProvenance.size(), 1u);
  ASSERT_EQ(last.sourceProvenance.size(), 1u);
  EXPECT_EQ(first.sourceProvenance[0].runtimeEndpoint, firstRectangle.get());
  EXPECT_EQ(last.sourceProvenance[0].runtimeEndpoint, lastRectangle.get());
  ASSERT_EQ(first.dependencies.size(), 1u);
  ASSERT_EQ(last.dependencies.size(), 1u);
  EXPECT_EQ(first.dependencies[0].sourceTag, last.dependencies[0].sourceTag);
  EXPECT_NE(first.dependencies[0].runtimeEndpoint, lastGroup.get());
  EXPECT_EQ(last.dependencies[0].runtimeEndpoint, lastGroup.get());
  const auto& firstPaint = first.paintSnapshots[0];
  const auto& lastPaint = last.paintSnapshots[0];
  ASSERT_EQ(firstPaint.alphaFactors.size(), 2u);
  ASSERT_EQ(lastPaint.alphaFactors.size(), 2u);
  EXPECT_EQ(firstPaint.alphaFactors[0].runtimeEndpoint, firstFill.get());
  EXPECT_EQ(lastPaint.alphaFactors[0].runtimeEndpoint, lastFill.get());
  EXPECT_NE(firstPaint.alphaFactors[1].runtimeEndpoint, lastGroup.get());
  EXPECT_EQ(lastPaint.alphaFactors[1].runtimeEndpoint, lastGroup.get());
  EXPECT_FLOAT_EQ(firstPaint.scopePainterAlpha, 0.125f);
  EXPECT_FLOAT_EQ(lastPaint.scopePainterAlpha, 0.375f);

  lastGroup->setAlpha(0.75f);
  lastFill->setAlpha(1);
  lastRectangle->setSize({80, 80});
  CollectingVectorDrawSink updatedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&updatedSink, VectorPrepareLimits{}));
  ASSERT_EQ(updatedSink.shapes.size(), 2u);
  EXPECT_FLOAT_EQ(updatedSink.shapes[0].paintSnapshots[0].scopePainterAlpha, 0.125f);
  EXPECT_FLOAT_EQ(updatedSink.shapes[1].paintSnapshots[0].scopePainterAlpha, 0.75f);
  EXPECT_EQ(updatedSink.shapes[0].shape->getPath().getBounds(), first.shape->getPath().getBounds());
  EXPECT_NE(updatedSink.shapes[1].shape->getPath().getBounds(), last.shape->getPath().getBounds());
  EXPECT_FLOAT_EQ(lastPaint.scopePainterAlpha, 0.375f);

  auto firstRepeater = Repeater::Make();
  auto lastRepeater = Repeater::Make();
  firstRepeater->setSourceTag(&repeaterTag);
  lastRepeater->setSourceTag(&repeaterTag);
  firstRepeater->setCopies(2);
  lastRepeater->setCopies(2);
  firstRepeater->setOrder(RepeaterOrder::AboveOriginal);
  lastRepeater->setOrder(RepeaterOrder::AboveOriginal);
  firstRepeater->setStartAlpha(0.5f);
  firstRepeater->setEndAlpha(0.5f);
  lastRepeater->setStartAlpha(0.75f);
  lastRepeater->setEndAlpha(0.75f);
  lastGroup->setElements({lastRectangle, lastFill, firstRepeater, lastRepeater});
  CollectingVectorDrawSink repeatedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&repeatedSink, VectorPrepareLimits{}));
  ASSERT_EQ(repeatedSink.shapes.size(), 5u);
  for (size_t i = 1; i < repeatedSink.shapes.size(); i++) {
    const auto& op = repeatedSink.shapes[i];
    EXPECT_EQ(op.sourceEndpoint, lastRectangle.get());
    EXPECT_EQ(op.painterEndpoint, lastFill.get());
    EXPECT_EQ(op.sourceProvenance[0].runtimeEndpoint, lastRectangle.get());
    ASSERT_EQ(op.copyProvenance.size(), 2u);
    EXPECT_EQ(op.copyProvenance[0].sourceTag, op.copyProvenance[1].sourceTag);
    EXPECT_EQ(op.copyProvenance[0].runtimeEndpoint, firstRepeater.get());
    EXPECT_EQ(op.copyProvenance[1].runtimeEndpoint, lastRepeater.get());
    ASSERT_EQ(op.paintSnapshots[0].alphaFactors.size(), 4u);
    EXPECT_EQ(op.paintSnapshots[0].alphaFactors[0].runtimeEndpoint, lastFill.get());
    EXPECT_EQ(op.paintSnapshots[0].alphaFactors[1].runtimeEndpoint, firstRepeater.get());
    EXPECT_EQ(op.paintSnapshots[0].alphaFactors[2].runtimeEndpoint, lastRepeater.get());
    EXPECT_EQ(op.paintSnapshots[0].alphaFactors[3].runtimeEndpoint, lastGroup.get());
    EXPECT_FLOAT_EQ(op.paintSnapshots[0].scopePainterAlpha, 0.28125f);
  }
  firstRepeater->setCopies(-2);
  CollectingVectorDrawSink negativeSink = {};
  ASSERT_TRUE(layer->prepareDraws(&negativeSink, VectorPrepareLimits{}));
  ASSERT_EQ(negativeSink.shapes.size(), 3u);
  for (size_t i = 1; i < negativeSink.shapes.size(); i++) {
    const auto& op = negativeSink.shapes[i];
    ASSERT_EQ(op.copyProvenance.size(), 1u);
    EXPECT_EQ(op.copyProvenance[0].runtimeEndpoint, lastRepeater.get());
    ASSERT_EQ(op.dependencies.size(), 3u);
    EXPECT_EQ(op.dependencies[0].runtimeEndpoint, firstRepeater.get());
    EXPECT_EQ(op.dependencies[1].runtimeEndpoint, lastRepeater.get());
    EXPECT_EQ(op.dependencies[2].runtimeEndpoint, lastGroup.get());
    EXPECT_FLOAT_EQ(op.paintSnapshots[0].scopePainterAlpha, 0.5625f);
  }
}

TGFX_TEST(VectorLayerTest, PreparedRuntimeModifierAndSelectorEndpoints) {
  auto typeface = GetTestTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 36);
  int textTag = 0;
  int modifierTag = 0;
  int selectorTag = 0;
  auto firstText = Text::Make(TextBlob::MakeFrom("AB", font));
  auto lastText = Text::Make(TextBlob::MakeFrom("AB", font));
  firstText->setSourceTag(&textTag);
  lastText->setSourceTag(&textTag);
  auto firstSelector = std::make_shared<RangeSelector>();
  auto lastSelector = std::make_shared<RangeSelector>();
  firstSelector->setSourceTag(&selectorTag);
  lastSelector->setSourceTag(&selectorTag);
  firstSelector->setUnit(SelectorUnit::Index);
  lastSelector->setUnit(SelectorUnit::Index);
  firstSelector->setStart(0);
  lastSelector->setStart(0);
  firstSelector->setEnd(1);
  lastSelector->setEnd(1);
  auto firstModifier = TextModifier::Make();
  auto lastModifier = TextModifier::Make();
  firstModifier->setSourceTag(&modifierTag);
  lastModifier->setSourceTag(&modifierTag);
  firstModifier->setSelectors({firstSelector});
  lastModifier->setSelectors({lastSelector});
  firstModifier->setAlpha(0.5f);
  lastModifier->setAlpha(0.75f);
  auto firstGroup = VectorGroup::Make();
  auto lastGroup = VectorGroup::Make();
  firstGroup->setElements({firstText, firstModifier, MakeFillStyle(Color::Red())});
  lastGroup->setElements({lastText, lastModifier, MakeFillStyle(Color::Blue())});
  auto layer = VectorLayer::Make();
  layer->setContents({firstGroup, lastGroup});
  CollectingVectorDrawSink sink = {};
  ASSERT_TRUE(layer->prepareDraws(&sink, VectorPrepareLimits{}));
  ASSERT_EQ(sink.glyphRuns.size(), 4u);
  for (size_t i = 0; i < sink.glyphRuns.size(); i++) {
    const auto& op = sink.glyphRuns[i];
    const bool isFirst = i < 2;
    EXPECT_EQ(op.sourceTag, &textTag);
    EXPECT_EQ(op.sourceEndpoint, isFirst ? firstText.get() : lastText.get());
    ASSERT_EQ(op.dependencies.size(), 3u);
    EXPECT_EQ(op.dependencies[0].sourceTag, &modifierTag);
    EXPECT_EQ(op.dependencies[0].runtimeEndpoint,
              isFirst ? firstModifier.get() : lastModifier.get());
    EXPECT_EQ(op.dependencies[1].sourceTag, &selectorTag);
    EXPECT_EQ(op.dependencies[1].runtimeEndpoint,
              isFirst ? firstSelector.get() : lastSelector.get());
  }
  EXPECT_FLOAT_EQ(sink.glyphRuns[0].paintSnapshots[0].glyphAlpha, 0.5f);
  EXPECT_FLOAT_EQ(sink.glyphRuns[2].paintSnapshots[0].glyphAlpha, 0.75f);
  lastModifier->setAlpha(1);
  CollectingVectorDrawSink updatedSink = {};
  ASSERT_TRUE(layer->prepareDraws(&updatedSink, VectorPrepareLimits{}));
  ASSERT_EQ(updatedSink.glyphRuns.size(), 3u);
  EXPECT_FLOAT_EQ(updatedSink.glyphRuns[0].paintSnapshots[0].glyphAlpha, 0.5f);
  EXPECT_FLOAT_EQ(updatedSink.glyphRuns[2].paintSnapshots[0].glyphAlpha, 1);
  EXPECT_EQ(updatedSink.glyphRuns[2].dependencies[0].runtimeEndpoint, lastModifier.get());
  EXPECT_FLOAT_EQ(sink.glyphRuns[2].paintSnapshots[0].glyphAlpha, 0.75f);
}

class UsageObservingVectorDrawSink : public CollectingVectorDrawSink {
 public:
  explicit UsageObservingVectorDrawSink(const VectorPrepareUsage* usage) : usage(usage) {
  }

  void drawShape(const VectorDrawOp& op) override {
    observed = *usage;
    CollectingVectorDrawSink::drawShape(op);
  }

  VectorPrepareUsage observed = {};

 private:
  const VectorPrepareUsage* usage = nullptr;
};

TGFX_TEST(VectorLayerTest, PreparedUsageTracksCumulativeWorkAndFailures) {
  auto rectangle = MakeRoundedRectangle();
  auto fill = MakeFillStyle(Color::Red());
  auto repeater = Repeater::Make();
  repeater->setCopies(2);
  auto group = VectorGroup::Make();
  group->setElements({rectangle, fill, repeater});
  auto layer = VectorLayer::Make();
  layer->setContents({group});
  VectorPrepareUsage usage = {};
  UsageObservingVectorDrawSink sink(&usage);
  VectorPrepareLimits limits = {};
  ASSERT_TRUE(layer->prepareDraws(&sink, limits, &usage));
  ASSERT_EQ(sink.shapes.size(), 2u);
  EXPECT_EQ(usage.draws, 2u);
  EXPECT_EQ(usage.geometries, 3u);
  EXPECT_EQ(usage.painters, 3u);
  EXPECT_EQ(usage.captures, 3u);
  EXPECT_EQ(usage.geometryPoints, 85u);
  EXPECT_EQ(usage.glyphs, 0u);
  EXPECT_EQ(usage.copies, 2u);
  EXPECT_GT(usage.metadataEntries, usage.draws);
  EXPECT_EQ(usage.peakDepth, 1u);
  EXPECT_EQ(sink.observed.geometryPoints, usage.geometryPoints);
  EXPECT_EQ(sink.observed.metadataEntries, usage.metadataEntries);
  EXPECT_EQ(sink.observed.geometries, usage.geometries);

  limits.maxDraws = 2;
  CollectingVectorDrawSink failureSink = {};
  EXPECT_FALSE(layer->prepareDraws(&failureSink, limits, &usage));
  EXPECT_TRUE(failureSink.draws.empty());
  EXPECT_EQ(usage.draws, 0u);
  EXPECT_EQ(usage.geometries, 1u);
  EXPECT_EQ(usage.painters, 1u);
  EXPECT_EQ(usage.captures, 1u);
  EXPECT_EQ(usage.geometryPoints, 17u);
  EXPECT_EQ(usage.copies, 2u);
  EXPECT_GT(usage.metadataEntries, 0u);
  EXPECT_EQ(usage.peakDepth, 1u);

  auto second = MakeRoundedRectangle();
  auto merge = MergePath::Make();
  merge->setMode(MergePathOp::Union);
  layer->setContents({rectangle, second, merge, fill});
  CollectingVectorDrawSink mergeSink = {};
  ASSERT_TRUE(layer->prepareDraws(&mergeSink, VectorPrepareLimits{}, &usage));
  ASSERT_EQ(mergeSink.shapes.size(), 1u);
  EXPECT_EQ(usage.geometries, 3u);
  EXPECT_EQ(usage.draws, 1u);
  EXPECT_EQ(usage.painters, 1u);
  EXPECT_EQ(usage.captures, 1u);
  EXPECT_EQ(usage.geometryPoints, 102u);
  EXPECT_GT(usage.geometryPoints,
            static_cast<size_t>(mergeSink.shapes[0].shape->getPath().countPoints()));
  EXPECT_EQ(usage.copies, 0u);
  EXPECT_EQ(usage.peakDepth, 0u);

  EXPECT_FALSE(layer->prepareDraws(nullptr, VectorPrepareLimits{}, &usage));
  EXPECT_EQ(usage.draws, 0u);
  EXPECT_EQ(usage.geometries, 0u);
  EXPECT_EQ(usage.painters, 0u);
  EXPECT_EQ(usage.captures, 0u);
  EXPECT_EQ(usage.geometryPoints, 0u);
  EXPECT_EQ(usage.glyphs, 0u);
  EXPECT_EQ(usage.copies, 0u);
  EXPECT_EQ(usage.metadataEntries, 0u);
  EXPECT_EQ(usage.peakDepth, 0u);

  layer->setContents({repeater});
  limits = {};
  limits.maxDraws = 0;
  limits.maxGeometryPoints = 0;
  limits.maxGlyphs = 0;
  limits.maxCopies = 0;
  limits.maxDepth = 0;
  CollectingVectorDrawSink emptySink = {};
  ASSERT_TRUE(layer->prepareDraws(&emptySink, limits, &usage));
  EXPECT_TRUE(emptySink.draws.empty());
  EXPECT_EQ(usage.draws, 0u);
  EXPECT_EQ(usage.geometries, 0u);
  EXPECT_EQ(usage.geometryPoints, 0u);
  EXPECT_EQ(usage.copies, 0u);
  EXPECT_EQ(usage.metadataEntries, 0u);
  EXPECT_EQ(usage.peakDepth, 0u);
}

TGFX_TEST(VectorLayerTest, PreparedShaderSolidFoldSnapshots) {
  const Color red(1, 0, 0, 0.5f);
  const Color blue(0, 0, 1, 0.75f);
  auto rectangle = MakeRoundedRectangle();
  auto solid = SolidColor::Make(red);
  auto fill = FillStyle::Make(solid);
  fill->setAlpha(0.25f);
  auto group = VectorGroup::Make();
  group->setAlpha(0.5f);
  group->setElements({rectangle, fill});
  auto layer = VectorLayer::Make();
  layer->setContents({group});
  CollectingVectorDrawSink solidSink = {};
  ASSERT_TRUE(layer->prepareDraws(&solidSink, VectorPrepareLimits{}));
  ASSERT_EQ(solidSink.shapes.size(), 1u);
  const auto& solidSnapshot = solidSink.shapes[0].paintSnapshots[0];
  EXPECT_TRUE(solidSnapshot.shaderIsSolid);
  EXPECT_EQ(solidSnapshot.shaderSolidColor, red);
  EXPECT_FLOAT_EQ(solidSnapshot.scopePainterAlpha, 0.125f);
  EXPECT_FLOAT_EQ(solidSnapshot.shaderSolidColor.alpha, 0.5f);
  solid->setColor(Color::Green());
  EXPECT_EQ(solidSnapshot.shaderSolidColor, red);

  auto linear = Gradient::MakeLinear({0, 0}, {0, 0}, {red, blue}, {0, 1});
  linear->setMatrix(Matrix::MakeRotate(90));
  layer->setContents({rectangle, FillStyle::Make(linear)});
  CollectingVectorDrawSink linearSink = {};
  ASSERT_TRUE(layer->prepareDraws(&linearSink, VectorPrepareLimits{}));
  ASSERT_EQ(linearSink.shapes.size(), 1u);
  const auto& linearSnapshot = linearSink.shapes[0].paintSnapshots[0];
  EXPECT_EQ(linearSnapshot.colorSource.kind, VectorColorSnapshot::Kind::Linear);
  EXPECT_TRUE(linearSnapshot.shaderIsSolid);
  EXPECT_EQ(linearSnapshot.shaderSolidColor, red);
  EXPECT_FALSE(linearSnapshot.fitMatrix.isIdentity());
  linear->setEndPoint({1, 0});
  CollectingVectorDrawSink nonSolidSink = {};
  ASSERT_TRUE(layer->prepareDraws(&nonSolidSink, VectorPrepareLimits{}));
  ASSERT_EQ(nonSolidSink.shapes.size(), 1u);
  EXPECT_FALSE(nonSolidSink.shapes[0].paintSnapshots[0].shaderIsSolid);
  EXPECT_EQ(nonSolidSink.shapes[0].paintSnapshots[0].shaderSolidColor, Color::Transparent());
  EXPECT_TRUE(linearSnapshot.shaderIsSolid);
  EXPECT_EQ(linearSnapshot.shaderSolidColor, red);

  auto radial = Gradient::MakeRadial({0, 0}, 0, {red, blue}, {0, 1});
  layer->setContents({rectangle, FillStyle::Make(radial)});
  CollectingVectorDrawSink radialSink = {};
  ASSERT_TRUE(layer->prepareDraws(&radialSink, VectorPrepareLimits{}));
  ASSERT_EQ(radialSink.shapes.size(), 1u);
  EXPECT_EQ(radialSink.shapes[0].paintSnapshots[0].colorSource.kind,
            VectorColorSnapshot::Kind::Radial);
  EXPECT_TRUE(radialSink.shapes[0].paintSnapshots[0].shaderIsSolid);
  EXPECT_EQ(radialSink.shapes[0].paintSnapshots[0].shaderSolidColor, blue);

  auto conic = Gradient::MakeConic({0, 0}, 30, 30, {red, blue}, {0, 1});
  layer->setContents({rectangle, FillStyle::Make(conic)});
  CollectingVectorDrawSink conicSink = {};
  ASSERT_TRUE(layer->prepareDraws(&conicSink, VectorPrepareLimits{}));
  ASSERT_EQ(conicSink.shapes.size(), 1u);
  EXPECT_EQ(conicSink.shapes[0].paintSnapshots[0].colorSource.kind,
            VectorColorSnapshot::Kind::Conic);
  EXPECT_TRUE(conicSink.shapes[0].paintSnapshots[0].shaderIsSolid);
  EXPECT_EQ(conicSink.shapes[0].paintSnapshots[0].shaderSolidColor, red);

  auto diamond = Gradient::MakeDiamond({0, 0}, 0, {red, blue}, {0, 1});
  layer->setContents({rectangle, FillStyle::Make(diamond)});
  CollectingVectorDrawSink diamondSink = {};
  ASSERT_TRUE(layer->prepareDraws(&diamondSink, VectorPrepareLimits{}));
  ASSERT_EQ(diamondSink.shapes.size(), 1u);
  EXPECT_TRUE(diamondSink.shapes[0].paintSnapshots[0].shaderIsSolid);
  EXPECT_EQ(diamondSink.shapes[0].paintSnapshots[0].shaderSolidColor, blue);

  auto singleStop = Gradient::MakeLinear({0, 0}, {1, 0}, {Color::Green()});
  layer->setContents({rectangle, FillStyle::Make(singleStop)});
  CollectingVectorDrawSink singleStopSink = {};
  ASSERT_TRUE(layer->prepareDraws(&singleStopSink, VectorPrepareLimits{}));
  ASSERT_EQ(singleStopSink.shapes.size(), 1u);
  EXPECT_TRUE(singleStopSink.shapes[0].paintSnapshots[0].shaderIsSolid);
  EXPECT_EQ(singleStopSink.shapes[0].paintSnapshots[0].shaderSolidColor, Color::Green());

  auto equalStops = Gradient::MakeLinear({0, 0}, {1, 0}, {red, red}, {0, 1});
  layer->setContents({rectangle, FillStyle::Make(equalStops)});
  CollectingVectorDrawSink equalStopSink = {};
  ASSERT_TRUE(layer->prepareDraws(&equalStopSink, VectorPrepareLimits{}));
  ASSERT_EQ(equalStopSink.shapes.size(), 1u);
  EXPECT_FALSE(equalStopSink.shapes[0].paintSnapshots[0].shaderIsSolid);
  EXPECT_EQ(equalStopSink.shapes[0].paintSnapshots[0].shaderSolidColor, Color::Transparent());
}

TGFX_TEST(VectorLayerTest, PreparedDashSnapshotMatchesAuthored) {
  auto stroke = MakeStrokeStyle(Color::Black(), 6.0f);
  stroke->setDashes({4.0f, 2.0f});
  stroke->setDashOffset(1.0f);
  auto strokeLayer = VectorLayer::Make();
  strokeLayer->setContents({MakeRoundedRectangle(), stroke});
  CollectingVectorDrawSink strokeSink = {};
  ASSERT_TRUE(strokeLayer->prepareDraws(&strokeSink, VectorPrepareLimits{}));
  ASSERT_EQ(strokeSink.shapes.size(), 1u);
  ASSERT_EQ(strokeSink.shapes[0].paintSnapshots.size(), 1u);
  const auto& strokeSnapshot = strokeSink.shapes[0].paintSnapshots[0];
  EXPECT_EQ(strokeSnapshot.dashArray, (std::vector<float>{4.0f, 2.0f}));
  EXPECT_FLOAT_EQ(strokeSnapshot.dashOffset, 1.0f);

  auto fillLayer = VectorLayer::Make();
  fillLayer->setContents({MakeRoundedRectangle(), MakeFillStyle(Color::Red())});
  CollectingVectorDrawSink fillSink = {};
  ASSERT_TRUE(fillLayer->prepareDraws(&fillSink, VectorPrepareLimits{}));
  ASSERT_EQ(fillSink.shapes.size(), 1u);
  ASSERT_EQ(fillSink.shapes[0].paintSnapshots.size(), 1u);
  EXPECT_TRUE(fillSink.shapes[0].paintSnapshots[0].dashArray.empty());
}

TGFX_TEST(VectorLayerTest, GradientColorSpacesFollowStopCount) {
  auto gradient =
      Gradient::MakeLinear({0, 0}, {1, 0}, {Color::Red(), Color::Green(), Color::Blue()});
  gradient->setColorSpaces({VectorColorSpace::SRGB, VectorColorSpace::DisplayP3});
  // A short per-stop list is padded with the source-level color space.
  ASSERT_EQ(gradient->colorSpaces().size(), 3u);
  EXPECT_EQ(gradient->colorSpaces()[0], VectorColorSpace::SRGB);
  EXPECT_EQ(gradient->colorSpaces()[1], VectorColorSpace::DisplayP3);
  EXPECT_EQ(gradient->colorSpaces()[2], VectorColorSpace::SRGB);

  gradient->setColorSpaces({VectorColorSpace::DisplayP3, VectorColorSpace::DisplayP3,
                            VectorColorSpace::DisplayP3, VectorColorSpace::SRGB});
  // A long per-stop list is truncated to the stop count.
  EXPECT_EQ(gradient->colorSpaces().size(), 3u);

  gradient->setColors({Color::Red(), Color::Blue()});
  // A stop-count change drops stale per-stop spaces.
  EXPECT_TRUE(gradient->colorSpaces().empty());
}

TGFX_TEST(VectorLayerTest, PreparedNegativeRepeaterMarksDependencyNotApplied) {
  auto repeater = Repeater::Make();
  repeater->setCopies(-1);
  auto layer = VectorLayer::Make();
  layer->setContents({MakeRoundedRectangle(), MakeFillStyle(Color::Red()), repeater});
  CollectingVectorDrawSink sink = {};
  ASSERT_TRUE(layer->prepareDraws(&sink, VectorPrepareLimits{}));
  ASSERT_EQ(sink.shapes.size(), 1u);
  bool foundRepeater = false;
  for (const auto& dependency : sink.shapes[0].dependencies) {
    if (dependency.kind == VectorGeometryDependency::Kind::Repeater) {
      foundRepeater = true;
      EXPECT_FALSE(dependency.applied);
    }
  }
  EXPECT_TRUE(foundRepeater);
}

TGFX_TEST(VectorLayerTest, PreparedAppendMergeKeepsEveryOperand) {
  auto second = MakeRoundedRectangle();
  second->setPosition({250, 100});
  auto merge = MergePath::Make();
  merge->setMode(MergePathOp::Append);
  auto layer = VectorLayer::Make();
  layer->setContents({MakeRoundedRectangle(), second, merge, MakeFillStyle(Color::Red())});
  CollectingVectorDrawSink sink = {};
  ASSERT_TRUE(layer->prepareDraws(&sink, VectorPrepareLimits{}));
  ASSERT_EQ(sink.shapes.size(), 1u);
  const auto& op = sink.shapes[0];
  ASSERT_TRUE(op.shape != nullptr);
  EXPECT_FALSE(op.shape->getPath().isEmpty());
  ASSERT_EQ(op.paintSnapshots.size(), 1u);
  bool foundMerge = false;
  for (const auto& dependency : op.dependencies) {
    if (dependency.kind == VectorGeometryDependency::Kind::Merge) {
      foundMerge = true;
    }
  }
  EXPECT_TRUE(foundMerge);
}

}  // namespace tgfx
