/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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
#include <vector>
#include "layers/BackgroundSnapshotMap.h"
#include "layers/BackgroundSource.h"
#include "layers/CaptureCulling.h"
#include "layers/CrossPassCache.h"
#include "layers/RootLayer.h"
#include "layers/displaylist/render/BackgroundHelper.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ImageLayer.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/SolidLayer.h"
#include "tgfx/layers/VectorLayer.h"
#include "tgfx/layers/filters/BlurFilter.h"
#include "tgfx/layers/layerstyles/BackgroundBlurStyle.h"
#include "tgfx/layers/layerstyles/DropShadowStyle.h"
#include "tgfx/layers/layerstyles/GlassStyle.h"
#include "tgfx/layers/layerstyles/InnerShadowStyle.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/ShapePath.h"
#include "tgfx/layers/vectors/SolidColor.h"
#include "utils/DisplayListTestUtils.h"
#include "utils/TestUtils.h"
#include "utils/TiledTestUtils.h"

namespace tgfx {

// The cull rect a footprint becomes when one captured pixel is one world unit: one pixel wider on
// each side for the rounding of the style recording, then rounded out to whole pixels.
static Rect SampledBounds(Rect bounds) {
  bounds.outset(1.0f, 1.0f);
  bounds.roundOut();
  return bounds;
}

// Keeps an unculled reference available through the same render path: the capture cull is a
// process-wide test switch, so it has to be restored even when a check fails mid-case.
class CaptureCullScope {
 public:
  explicit CaptureCullScope(bool enabled) : previous(CaptureCullingEnabledForTests()) {
    SetCaptureCullingEnabledForTests(enabled);
  }

  ~CaptureCullScope() {
    SetCaptureCullingEnabledForTests(previous);
  }

 private:
  bool previous = true;
};

namespace {

Matrix3D FixtureTransform(float x, float y, float w, float h, Vec3 axis, float angle,
                          float perspective, float depth = 0.0f) {
  auto projection = Matrix3D::I();
  projection.setRowColumn(3, 2, -1.0f / perspective);
  return Matrix3D::MakeTranslate(x + w * 0.5f, y + h * 0.5f, depth) * projection *
         Matrix3D::MakeRotate(axis, angle) * Matrix3D::MakeTranslate(-w * 0.5f, -h * 0.5f, 0);
}

std::shared_ptr<Image> MakeCheckerboardImage(int width, int height) {
  std::vector<uint8_t> pixels(static_cast<size_t>(width * height * 4));
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      auto index = static_cast<size_t>((y * width + x) * 4);
      auto gray = static_cast<uint8_t>(((x / 24 + y / 24) % 2) ? 210 : 45);
      auto colored = x > width / 4 && x < width * 3 / 4;
      pixels[index] = colored ? static_cast<uint8_t>(y < height / 2 ? 15 : 240) : gray;
      pixels[index + 1] = colored ? static_cast<uint8_t>(y < height / 2 ? 220 : 25) : gray;
      pixels[index + 2] = colored ? static_cast<uint8_t>(230) : gray;
      pixels[index + 3] = 255;
    }
  }
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  return Image::MakeFrom(info, Data::MakeWithCopy(pixels.data(), pixels.size()));
}

Matrix3D MatrixFromRows(float m00, float m01, float m02, float m03, float m10, float m11, float m12,
                        float m13, float m20, float m21, float m22, float m23, float m30, float m31,
                        float m32, float m33) {
  Matrix3D matrix = {};
  matrix.setRow(0, {m00, m01, m02, m03});
  matrix.setRow(1, {m10, m11, m12, m13});
  matrix.setRow(2, {m20, m21, m22, m23});
  matrix.setRow(3, {m30, m31, m32, m33});
  return matrix;
}

Matrix3D RelativeToParent(const Matrix3D& parentInverse, const Matrix3D& absolute) {
  auto relative = parentInverse;
  relative.preConcat(absolute);
  return relative;
}

struct SplitFragmentBlurScene {
  std::shared_ptr<Layer> stage = nullptr;
  std::shared_ptr<Layer> panel = nullptr;
};

SplitFragmentBlurScene MakeSplitFragmentBlurScene(DisplayList* list) {
  // Perspective transforms from the I06 component: the stage, tilted background rectangle and
  // blurred panel intersect, so BSP splits the panel into several fragments.
  const auto stageAbsolute =
      MatrixFromRows(1.006935f, 0, 0.072476f, 12.848724f, 0.023350f, 1, -0.109853f, 82.123886f,
                     -0.207912f, 0, 0.978148f, 34.513344f, 0.000160f, 0, -0.000752f, 0.973451f);
  Matrix3D stageInverse = {};
  auto inverted = stageAbsolute.invert(&stageInverse);
  DEBUG_ASSERT(inverted);
  (void)inverted;

  Path stagePath;
  stagePath.addRoundRect(Rect::MakeWH(332, 120), 6, 6);
  auto stage = ShapeLayer::Make();
  stage->setPath(stagePath);
  stage->setFillStyle(ShapeStyle::Make(Color::FromRGBA(237, 242, 250, 255)));
  stage->setMatrix3D(stageAbsolute);
  stage->setPreserve3D(true);
  stage->setPassThroughBackground(true);

  auto contents = Layer::Make();
  contents->setPreserve3D(true);
  contents->setPassThroughBackground(true);
  stage->addChild(contents);

  Path rectanglePath;
  rectanglePath.addRoundRect(Rect::MakeWH(110, 70), 8, 8);
  const auto rectangleAbsolute =
      MatrixFromRows(0.752345f, 0, -0.710770f, 208.099548f, -0.123837f, 1, -0.261192f, 114.422188f,
                     0.317983f, 0, 0.966586f, -31.834984f, -0.000870f, 0, -0.001826f, 1.058863f);
  auto rectangle = ShapeLayer::Make();
  rectangle->setPath(rectanglePath);
  rectangle->setFillStyle(ShapeStyle::Make(Color::FromRGBA(236, 72, 153, 255)));
  rectangle->setMatrix3D(RelativeToParent(stageInverse, rectangleAbsolute));
  contents->addChild(rectangle);

  Path panelPath;
  panelPath.addRoundRect(Rect::MakeWH(200, 50), 8, 8);
  const auto panelAbsolute =
      MatrixFromRows(1.012616f, 0, 0.055877f, 72.696739f, 0.070214f, 1, -0.263734f, 113.838524f,
                     -0.374366f, 0, 0.925819f, 38.684063f, 0.000481f, 0, -0.001806f, 0.950949f);
  auto panel = ShapeLayer::Make();
  panel->setPath(panelPath);
  panel->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 51)));
  panel->setMatrix3D(RelativeToParent(stageInverse, panelAbsolute));
  panel->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
  contents->addChild(panel);

  list->root()->addChild(stage);
  return {std::move(stage), std::move(panel)};
}

void MakePerspectiveBlurScene(DisplayList* list, const std::shared_ptr<Image>& source) {
  list->setContentOffset(786, 463);
  list->setMaxTileCount(1024);
  list->setMaxTilesRefinedPerFrame(2);
  list->setZoomScale(2.81f);
  auto card = ShapeLayer::Make();
  Path cardPath;
  cardPath.addRoundRect(Rect::MakeXYWH(-14, -86, 360, 230), 12, 12);
  card->setPath(cardPath);
  card->setFillStyle(ShapeStyle::Make(Color::FromRGBA(26, 33, 48, 255)));
  card->setMatrix(Matrix::MakeTrans(-166, -29));
  auto cardMask = ShapeLayer::Make();
  cardMask->setPath(cardPath);
  cardMask->setFillStyle(ShapeStyle::Make(Color::Black()));
  card->addChild(cardMask);
  auto cardContents = Layer::Make();
  cardContents->setMask(cardMask);
  card->addChild(cardContents);
  list->root()->addChild(card);
  auto background = ImageLayer::Make();
  background->setImage(source);
  auto imageScale = Matrix3D::MakeScale(332.0f / static_cast<float>(source->width()),
                                        120.0f / static_cast<float>(source->height()), 1);
  background->setMatrix3D(FixtureTransform(0, 0, 332, 120, {1, 0, 0}, 8, 1200) * imageScale);
  cardContents->addChild(background);
  auto stage = VectorLayer::Make();
  Path stagePath;
  stagePath.addRoundRect(Rect::MakeWH(332, 120), 6, 6);
  auto stageShape = ShapePath::Make();
  stageShape->setPath(stagePath);
  stage->setContents(
      {stageShape, FillStyle::Make(SolidColor::Make(Color::FromRGBA(255, 255, 255, 64)))});
  stage->setMatrix3D(FixtureTransform(0, 0, 332, 120, {0, 1, 0}, 20, 1000));
  stage->setLayerStyles({BackgroundBlurStyle::Make(7, 7)});
  cardContents->addChild(stage);
  auto glass = VectorLayer::Make();
  Path glassPath;
  glassPath.addRoundRect(Rect::MakeWH(110, 60), 8, 8);
  auto glassShape = ShapePath::Make();
  glassShape->setPath(glassPath);
  glass->setContents(
      {glassShape, FillStyle::Make(SolidColor::Make(Color::FromRGBA(255, 255, 255, 51)))});
  glass->setMatrix3D(FixtureTransform(110, 30, 110, 60, {0, 1, 0}, -15, 700));
  glass->setLayerStyles({GlassStyle::Make(80, 100, 6, 80, 15, 45, 80)});
  auto mask = VectorLayer::Make();
  mask->setContents({stageShape, FillStyle::Make(SolidColor::Make(Color::Black()))});
  mask->setVisible(false);
  auto contents = Layer::Make();
  contents->setMask(mask);
  contents->addChild(glass);
  stage->addChild(mask);
  stage->addChild(contents);
}

}  // namespace

TGFX_TEST(BackgroundBlurTest, BackgroundBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 150, 150);
  auto canvas = surface->getCanvas();
  canvas->clipRect(Rect::MakeWH(150, 150));
  auto displayList = std::make_unique<DisplayList>();
  auto solidLayer = SolidLayer::Make();
  solidLayer->setColor(Color::Blue());
  solidLayer->setWidth(150);
  solidLayer->setHeight(150);
  displayList->root()->addChild(solidLayer);

  auto background = ImageLayer::Make();
  background->setImage(MakeImage("resources/apitest/imageReplacement.png"));
  displayList->root()->addChild(background);

  auto layer = ShapeLayer::Make();
  layer->setMatrix(Matrix::MakeTrans(30, 30));
  Path path;
  path.addRect(Rect::MakeWH(100, 100));
  layer->setPath(path);
  auto strokeStyle = ShapeStyle::Make(Color::FromRGBA(100, 0, 0, 100));
  layer->setStrokeStyle(strokeStyle);
  layer->setLineWidth(10);
  layer->setStrokeOnTop(true);
  auto filter = BackgroundBlurStyle::Make(2, 2);
  filter->setExcludeChildEffects(true);
  auto dropShadow = DropShadowStyle::Make(10, 10, 0, 0, Color::FromRGBA(0, 0, 0, 100));
  dropShadow->setShowBehindLayer(true);
  dropShadow->setExcludeChildEffects(true);
  layer->setLayerStyles({dropShadow, filter});

  auto blurFilter = BlurFilter::Make(1, 2);
  layer->setFilters({blurFilter});

  auto silbing = ShapeLayer::Make();
  Path rect;
  rect.addRect(Rect::MakeWH(50, 50));
  silbing->setPath(rect);
  silbing->setMatrix(Matrix::MakeTrans(-10, 0));
  auto newBackgroundBlur = BackgroundBlurStyle::Make(3, 3);
  auto silbingDropShadow = DropShadowStyle::Make(10, 10, 0, 0, Color::FromRGBA(0, 0, 0, 100));
  silbingDropShadow->setShowBehindLayer(true);
  silbing->setLayerStyles({silbingDropShadow, newBackgroundBlur});
  silbing->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 100, 100)));
  layer->addChild(silbing);

  auto clipLayer = Layer::Make();
  clipLayer->setMatrix(Matrix::MakeTrans(2, 40));
  clipLayer->setScrollRect(Rect::MakeXYWH(10, 10, 20, 20));
  layer->addChild(clipLayer);

  auto child = ShapeLayer::Make();

  child->setPath(rect);
  child->setMatrix(Matrix::MakeScale(0.5, 0.5));
  auto fillStyle2 = ShapeStyle::Make(Color::FromRGBA(0, 100, 0, 100));
  child->setFillStyle(fillStyle2);
  auto backgroundBlur = BackgroundBlurStyle::Make(5, 5);
  child->setLayerStyles({backgroundBlur});
  child->setBlendMode(BlendMode::Multiply);
  clipLayer->addChild(child);

  displayList->root()->addChild(layer);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/backgroundLayerBlur"));
}

TGFX_TEST(BackgroundBlurTest, BackgroundBlurStyleTest) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto oldGroupOpacity = Layer::DefaultAllowsGroupOpacity();
  Layer::SetDefaultAllowsGroupOpacity(true);
  auto displayList = std::make_unique<DisplayList>();
  displayList->showDirtyRegions(false);
  auto rootLayer = Layer::Make();
  displayList->root()->addChild(rootLayer);
  auto shapeLayer1 = ShapeLayer::Make();
  shapeLayer1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 2)));
  auto path1 = Path();
  path1.addRect(Rect::MakeXYWH(40.5f, 40.5f, 80.f, 80.f));
  shapeLayer1->setPath(path1);
  shapeLayer1->setMatrix(Matrix::MakeTrans(0.5f, 0.5f));
  shapeLayer1->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  auto imageLayer = ImageLayer::Make();
  imageLayer->setImage(image);
  rootLayer->addChildAt(imageLayer, 0);

  auto shapeLayer2 = ShapeLayer::Make();
  auto path2 = Path();
  path2.addRect(Rect::MakeXYWH(50, 20, 100, 100));
  shapeLayer2->setPath(path2);
  shapeLayer2->setFillStyle(ShapeStyle::Make(Shader::MakeLinearGradient(
      {50, 20}, {150, 120}, {{0.f, 0.f, 1.f, 1.f}, {0.f, 1.f, 0.f, 1.f}})));
  rootLayer->addChildAt(shapeLayer2, 0);

  auto layer2 = Layer::Make();
  layer2->addChild(shapeLayer1);
  rootLayer->addChild(layer2);
  displayList->setZoomScale(2.0f);
  displayList->setContentOffset(-50, -50);
  displayList->setRenderMode(RenderMode::Direct);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlurStyleTest1"));
  layer2->setBlendMode(BlendMode::Difference);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlurStyleTest2"));
  surface->getCanvas()->clear();
  surface->getCanvas()->resetMatrix();
  layer2->draw(surface->getCanvas());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlurStyleTest3"));
  auto maskLayer = ShapeLayer::Make();
  auto maskPath = Path();
  maskPath.addRect(Rect::MakeXYWH(80, 80, 200, 200));
  maskLayer->setPath(maskPath);
  maskLayer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 255)));
  imageLayer->setMask(maskLayer);
  rootLayer->addChild(maskLayer);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlurStyleTest4"));

  auto canvas = surface->getCanvas();
  canvas->clear();
  canvas->setMatrix(Matrix::MakeScale(2.0f, 2.0f));
  canvas->translate(-50, -50);
  layer2->draw(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlurStyleTest5"));
  Layer::SetDefaultAllowsGroupOpacity(oldGroupOpacity);
}

/**
 * Test case where the sub BackgroundSource is larger than the parent BackgroundSource.
 * The blurLayer's blur expansion area exceeds the parent's BackgroundSource bounds.
 */
TGFX_TEST(BackgroundBlurTest, SimpleBackgroundBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  DisplayList displayList;

  // solidLayer: (50,50) to (250,250)
  auto solidLayer = SolidLayer::Make();
  solidLayer->setColor(Color::FromRGBA(0, 100, 200, 255));
  solidLayer->setWidth(200);
  solidLayer->setHeight(200);
  solidLayer->setMatrix(Matrix::MakeTrans(50, 50));

  // blurLayer: (150,150) to (300,300), partially overlaps solidLayer
  auto blurLayer = SolidLayer::Make();
  blurLayer->setColor(Color::FromRGBA(255, 255, 255, 50));
  blurLayer->setWidth(150);
  blurLayer->setHeight(150);
  blurLayer->setMatrix(Matrix::MakeTrans(150, 150));
  blurLayer->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  blurLayer->setPassThroughBackground(false);

  auto rootLayer = displayList.root();
  rootLayer->addChild(solidLayer);
  rootLayer->addChild(blurLayer);

  displayList.setRenderMode(RenderMode::Tiled);
  displayList.render(surface.get());

  displayList.setZoomScale(1.5f);
  displayList.setContentOffset(-100, -100);
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/SimpleBackgroundBlur_tiled"));
}

/**
 * Exercises the shared style output path: an opaque background color plus multiple dirty tiles
 * make the consumer rasterize each style's output once and composite it back with SrcOver. The
 * top panel holds its content away from the layer origin (a non-zero content offset), and the
 * bottom panel's style excludes child effects (the second source group), so the offset math and
 * both source buckets of the cached path are covered. The first render primes the tile cache;
 * recoloring both markers then dirties several tiles at once, which is what turns sharing on.
 */
TGFX_TEST(BackgroundBlurTest, SharedStyleOutput) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Tiled);
  displayList.setTileSize(100);
  displayList.setBackgroundColor(Color::White());

  auto rootLayer = displayList.root();

  auto baseLayer = SolidLayer::Make();
  baseLayer->setColor(Color::FromRGBA(70, 130, 190, 255));
  baseLayer->setWidth(300);
  baseLayer->setHeight(300);
  rootLayer->addChild(baseLayer);

  auto marker1 = ShapeLayer::Make();
  auto marker1Path = Path();
  marker1Path.addRect(Rect::MakeXYWH(95, 95, 20, 20));
  marker1->setPath(marker1Path);
  marker1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(250, 60, 60, 255)));
  rootLayer->addChild(marker1);

  auto marker2 = ShapeLayer::Make();
  auto marker2Path = Path();
  marker2Path.addRect(Rect::MakeXYWH(95, 215, 20, 20));
  marker2->setPath(marker2Path);
  marker2->setFillStyle(ShapeStyle::Make(Color::FromRGBA(250, 60, 60, 255)));
  rootLayer->addChild(marker2);

  // Scaled panel with its child away from the layer origin: the content image gets a non-zero
  // offset, and the layer scale makes the content scale differ from 1.
  auto panel = Layer::Make();
  auto panelMatrix = Matrix::MakeScale(1.5f);
  panelMatrix.postTranslate(60, 60);
  panel->setMatrix(panelMatrix);
  panel->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  rootLayer->addChild(panel);

  auto panelChild = ShapeLayer::Make();
  auto childPath = Path();
  childPath.addRect(Rect::MakeXYWH(20, 15, 100, 110));
  panelChild->setPath(childPath);
  panelChild->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 90)));
  panel->addChild(panelChild);

  // Panel whose style excludes child effects, exercising the second source group.
  auto excludedPanel = Layer::Make();
  excludedPanel->setMatrix(Matrix::MakeTrans(60, 180));
  auto excludedBlur = BackgroundBlurStyle::Make(10, 10);
  excludedBlur->setExcludeChildEffects(true);
  excludedPanel->setLayerStyles({excludedBlur});
  rootLayer->addChild(excludedPanel);

  auto excludedChild = ShapeLayer::Make();
  auto excludedPath = Path();
  excludedPath.addRect(Rect::MakeXYWH(20, 15, 120, 50));
  excludedChild->setPath(excludedPath);
  excludedChild->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 200, 120, 160)));
  excludedPanel->addChild(excludedChild);

  displayList.render(surface.get());

  marker1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(60, 60, 250, 255)));
  marker2->setFillStyle(ShapeStyle::Make(Color::FromRGBA(60, 60, 250, 255)));
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/SharedStyleOutput"));
}

/**
 * Test PassThrough mode with BackgroundBlurStyle.
 * In pass-through mode, the image drawn to canvas contains the blended background,
 * while the image drawn to backgroundCanvas should be the layer content without background blending.
 */
TGFX_TEST(BackgroundBlurTest, PassThroughWithBackgroundBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto oldGroupOpacity = Layer::DefaultAllowsGroupOpacity();
  Layer::SetDefaultAllowsGroupOpacity(true);
  auto displayList = std::make_unique<DisplayList>();
  displayList->showDirtyRegions(false);

  // Create full screen blue background
  auto backgroundLayer = SolidLayer::Make();
  backgroundLayer->setColor(Color::FromRGBA(0, 100, 200, 255));
  backgroundLayer->setWidth(300);
  backgroundLayer->setHeight(300);

  // Create a container layer with alpha to trigger offscreen rendering
  auto containerLayer = Layer::Make();
  containerLayer->setAlpha(0.9f);

  // Create a child layer with blend mode that triggers pass-through
  auto childLayer = ShapeLayer::Make();
  Path childPath;
  childPath.addRect(Rect::MakeXYWH(75, 75, 150, 150));
  childLayer->setPath(childPath);
  childLayer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 200)));
  childLayer->setBlendMode(BlendMode::Exclusion);
  containerLayer->addChild(childLayer);

  // Create a layer with BackgroundBlurStyle, drawn after the container
  auto blurLayer = SolidLayer::Make();
  blurLayer->setColor(Color::FromRGBA(255, 255, 255, 50));
  blurLayer->setWidth(100);
  blurLayer->setHeight(100);
  blurLayer->setMatrix(Matrix::MakeTrans(150, 60));
  blurLayer->setLayerStyles({BackgroundBlurStyle::Make(5, 5)});

  auto rootLayer = displayList->root();
  rootLayer->addChild(backgroundLayer);
  rootLayer->addChild(containerLayer);
  rootLayer->addChild(blurLayer);

  displayList->setRenderMode(RenderMode::Tiled);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/PassThroughWithBackgroundBlur"));

  // Test with tiled render mode
  displayList->setZoomScale(1.5f);
  displayList->setContentOffset(-100, -100);
  displayList->render(surface.get());
  EXPECT_TRUE(
      Baseline::Compare(surface, "BackgroundBlurTest/PassThroughWithBackgroundBlur_clipped"));
  Layer::SetDefaultAllowsGroupOpacity(oldGroupOpacity);
}

TGFX_TEST(BackgroundBlurTest, PartialBackgroundBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  auto surface = Surface::Make(context, 300, 300);
  EXPECT_TRUE(context != nullptr);
  DisplayList displayList;
  auto rootLayer = Layer::Make();
  displayList.root()->addChild(rootLayer);
  auto background = ShapeLayer::Make();
  Path backgroundPath;
  backgroundPath.addRect(Rect::MakeXYWH(0, 0, 300, 300));
  background->setPath(backgroundPath);
  background->addFillStyle(
      ShapeStyle::Make(Shader::MakeRadialGradient({150, 150}, 360, {Color::Red(), Color::Blue()})));
  rootLayer->addChild(background);
  auto solidLayer = SolidLayer::Make();
  solidLayer->setColor(Color::FromRGBA(0, 0, 0, 50));
  solidLayer->setWidth(200);
  solidLayer->setHeight(200);
  solidLayer->setMatrix(Matrix::MakeTrans(50, 50));
  solidLayer->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  rootLayer->addChild(solidLayer);
  auto solidLayer2 = SolidLayer::Make();
  solidLayer2->setColor(Color::FromRGBA(0, 0, 0, 10));
  solidLayer2->setWidth(50);
  solidLayer2->setHeight(50);
  solidLayer2->setMatrix(Matrix::MakeTrans(100, 100));
  rootLayer->addChild(solidLayer2);
  displayList.setRenderMode(RenderMode::Partial);
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/PartialBackgroundBlur"));
  solidLayer2->removeFromParent();
  rootLayer->addChild(solidLayer2);
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(displayList.root()->bitFields.dirtyDescendents);)
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/PartialBackgroundBlur_partial"));
  solidLayer2->setMatrix(Matrix::MakeTrans(120, 120));
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/PartialBackgroundBlur_move"));
}

TGFX_TEST(BackgroundBlurTest, NotRectBackgroundBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->clear();
  auto backgroundLayer = ShapeLayer::Make();
  Path backgroundPath;
  backgroundPath.addRect(Rect::MakeXYWH(0, 0, 200, 200));
  backgroundLayer->setPath(backgroundPath);
  backgroundLayer->addFillStyle(
      ShapeStyle::Make(Shader::MakeRadialGradient({100, 100}, 100, {Color::Red(), Color::Blue()})));
  DisplayList displayList;
  displayList.root()->addChild(backgroundLayer);
  auto layer = ShapeLayer::Make();
  Path path;
  path.addOval(Rect::MakeXYWH(50, 50, 100, 100));
  layer->setPath(path);
  layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 10)));
  layer->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  displayList.root()->addChild(layer);
  layer->draw(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/NotRectBackgroundBlur"));
}

/**
 * Test background blur with group mask.
 * Structure:
 * Root
 * - background (image)
 * - group (with mask)
 *   - blur1 (larger than group, with background blur, fill alpha=128)
 *   - mask (same size and position as group, used as blur1's mask)
 * - blur2 (with background blur, fill alpha=128)
 */
TGFX_TEST(BackgroundBlurTest, BackgroundBlurWithMask) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto displayList = std::make_unique<DisplayList>();

  // Background image
  auto background = ImageLayer::Make();
  background->setName("background");
  background->setImage(MakeImage("resources/apitest/imageReplacement.png"));
  displayList->root()->addChild(background);

  // Group layer with mask
  auto group = Layer::Make();
  group->setName("group");
  group->setMatrix(Matrix::MakeTrans(30, 30));
  displayList->root()->addChild(group);

  // blur1: larger than group, with background blur
  auto blur1 = ShapeLayer::Make();
  blur1->setName("blur1");
  Path blur1Path;
  blur1Path.addRect(Rect::MakeXYWH(-20, -20, 140, 140));  // Larger than group
  blur1->setPath(blur1Path);
  auto blur1Fill = ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 128));  // Red with alpha=128
  blur1->setFillStyle(blur1Fill);
  auto blur1Style = BackgroundBlurStyle::Make(5, 5);
  blur1->setLayerStyles({blur1Style});
  blur1->setMatrix(Matrix::MakeTrans(20, 20));
  group->addChild(blur1);

  // mask: same size and position as group
  auto mask = ShapeLayer::Make();
  mask->setName("mask");
  Path maskPath;
  maskPath.addRect(Rect::MakeWH(100, 100));  // Same as group's logical size
  mask->setPath(maskPath);
  auto maskFill = ShapeStyle::Make(Color::White());
  mask->setFillStyle(maskFill);
  mask->setMatrix(Matrix::MakeTrans(60, 20));
  group->addChild(mask);

  // Set mask for group
  blur1->setMask(mask);

  // blur2: outside of group, with background blur
  auto blur2 = ShapeLayer::Make();
  blur2->setName("blur2");
  blur2->setMatrix(Matrix::MakeTrans(100, 100));
  Path blur2Path;
  blur2Path.addRect(Rect::MakeWH(80, 80));
  blur2->setPath(blur2Path);
  auto blur2Fill = ShapeStyle::Make(Color::FromRGBA(0, 0, 255, 10));  // Blue with alpha=128
  blur2->setFillStyle(blur2Fill);
  auto blur2Style = BackgroundBlurStyle::Make(5, 5);
  blur2->setLayerStyles({blur2Style});
  displayList->root()->addChild(blur2);
  displayList->render(surface.get());
  displayList->setZoomScale(0.8f);
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlurWithMask"));
}

TGFX_TEST(BackgroundBlurTest, BackgroundLayerIndexWithNestedHierarchy) {
  ContextScope scope;
  auto context = scope.getContext();
  auto surface = Surface::Make(context, 300, 300);
  auto displayList = std::make_unique<DisplayList>();

  // Structure:
  // root
  // ├─ p (parent)
  // │  ├─ rect1 (shape layer)
  // │  ├─ rect2 (shape layer)
  // │  ├─ rect3 (shape layer)
  // │  │  └─ rect4 (nested shape layer)
  // |- backblur (shape layer with background blur style)
  // └─ (other root children)

  auto p = Layer::Make();
  p->setName("p");
  displayList->root()->addChild(p);

  // Create rect1, rect2, rect3 as shape layers
  auto rect1 = ShapeLayer::Make();
  rect1->setName("rect1");
  Path path1;
  path1.addRect(Rect::MakeXYWH(10, 10, 40, 40));
  rect1->setPath(path1);
  rect1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 255)));  // Red
  p->addChild(rect1);

  auto rect2 = ShapeLayer::Make();
  rect2->setName("rect2");
  Path path2;
  path2.addRect(Rect::MakeXYWH(60, 10, 40, 40));
  rect2->setPath(path2);
  rect2->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 255, 0, 255)));  // Green
  p->addChild(rect2);

  auto rect3 = ShapeLayer::Make();
  rect3->setName("rect3");
  Path path3;
  path3.addRect(Rect::MakeXYWH(110, 10, 40, 40));
  rect3->setPath(path3);
  rect3->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 255, 255)));  // Blue
  p->addChild(rect3);

  // Create rect4 as child of rect3
  auto rect4 = ShapeLayer::Make();
  rect4->setName("rect4");
  Path path4;
  path4.addRect(Rect::MakeXYWH(5, 5, 20, 20));
  rect4->setPath(path4);
  rect4->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 0, 255)));  // Yellow
  rect3->addChild(rect4);

  // Create backblur as shape layer with background blur style
  auto backblur = ShapeLayer::Make();
  backblur->setName("backblur");
  Path blurPath;
  blurPath.addRect(Rect::MakeXYWH(10, 0, 140, 50));
  backblur->setPath(blurPath);
  backblur->setFillStyle(ShapeStyle::Make(Color::FromRGBA(200, 200, 200, 100)));
  auto blurStyle = BackgroundBlurStyle::Make(5, 5);
  backblur->setLayerStyles({blurStyle});
  displayList->root()->addChild(backblur);

  // Render and verify no crash
  displayList->render(surface.get());

  EXPECT_TRUE(
      Baseline::Compare(surface, "BackgroundBlurTest/BackgroundLayerIndexWithNestedHierarchy"));
}

TGFX_TEST(BackgroundBlurTest, ScaledInnerShadowWithBackgroundBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto displayList = std::make_unique<DisplayList>();

  // Background layer
  auto background = ShapeLayer::Make();
  Path backgroundPath;
  backgroundPath.addRect(Rect::MakeWH(300, 300));
  background->setPath(backgroundPath);
  background->setFillStyle(ShapeStyle::Make(
      Shader::MakeLinearGradient({0, 0}, {300, 300}, {Color::Red(), Color::Blue()})));
  displayList->root()->addChild(background);

  // Layer with InnerShadow and BackgroundBlur
  auto layer = ShapeLayer::Make();
  layer->setMatrix(Matrix::MakeTrans(50, 50));
  Path path;
  path.addRoundRect(Rect::MakeWH(100, 100), 10, 10);
  layer->setPath(path);
  layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 200)));
  auto innerShadow = InnerShadowStyle::Make(5, 5, 5, 5, Color::FromRGBA(0, 0, 0, 128));
  auto backgroundBlur = BackgroundBlurStyle::Make(5, 5);
  layer->setLayerStyles({backgroundBlur, innerShadow});
  displayList->root()->addChild(layer);

  // Render with 20x scale to test rasterization quality
  displayList->setZoomScale(20);
  displayList->setContentOffset(-1000, -1000);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/ScaledInnerShadowWithBackgroundBlur"));
}

/**
 * Test background blur with perspective transform (preserve3D = false).
 * When preserve3D is false, layers with perspective transforms should still be able to
 * apply background blur.
 */
TGFX_TEST(BackgroundBlurTest, NestedFlat3DLayer) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 250, 250);
  auto displayList = std::make_unique<DisplayList>();

  // Background image layer
  auto backImage = MakeImage("resources/assets/HappyNewYear.png");
  auto background = ImageLayer::Make();
  background->setImage(backImage);
  background->setMatrix(Matrix::MakeScale(250.f / 1024.f));
  displayList->root()->addChild(background);

  // Parent layer with preserve3D = false (default) and perspective transform
  auto parentLayer = SolidLayer::Make();
  parentLayer->setColor(Color::FromRGBA(200, 200, 200, 100));
  parentLayer->setWidth(150);
  parentLayer->setHeight(150);
  {
    auto size = Size::Make(150, 150);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({0, 1, 0}, 25);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 400.0f);
    auto origin = Matrix3D::MakeTranslate(50, 50, 0);
    parentLayer->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  parentLayer->setPreserve3D(false);
  parentLayer->setLayerStyles({BackgroundBlurStyle::Make(5, 5)});
  displayList->root()->addChild(parentLayer);

  // Child layer also with preserve3D = false and perspective transform + background blur
  auto childLayer = SolidLayer::Make();
  childLayer->setColor(Color::FromRGBA(255, 255, 255, 150));
  childLayer->setWidth(80);
  childLayer->setHeight(80);
  {
    auto size = Size::Make(80, 80);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({1, 0, 0}, 20);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 300.0f);
    auto origin = Matrix3D::MakeTranslate(35, 35, 0);
    childLayer->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  childLayer->setPreserve3D(false);
  childLayer->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
  parentLayer->addChild(childLayer);

  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/NestedFlat3DLayer"));
}

namespace {
bool DirtyRectLess(const Rect& a, const Rect& b) {
  if (a.top != b.top) return a.top < b.top;
  if (a.left != b.left) return a.left < b.left;
  if (a.bottom != b.bottom) return a.bottom < b.bottom;
  return a.right < b.right;
}

std::vector<Rect> SortedDirtyRects(RootLayer* root) {
  auto regions = root->updateDirtyRegions();
  std::sort(regions.begin(), regions.end(), DirtyRectLess);
  return regions;
}
}  // namespace

/**
 * Verify that moving a child inside a background-blur parent that has no content of its own
 * (a pure container) only dirties the child footprints. The child paints above the blur
 * result, so its movement must not trigger blur-radius expansion of the dirty rects.
 */
TGFX_TEST(BackgroundBlurTest, ContainerBlurChildMoveSkipsExpansion) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto displayList = std::make_unique<DisplayList>();
  auto root = static_cast<RootLayer*>(displayList->root());

  auto background = SolidLayer::Make();
  background->setColor(Color::FromRGBA(100, 100, 100, 255));
  background->setWidth(300);
  background->setHeight(300);
  root->addChild(background);

  // Pure container blur layer: no content of its own, just groups children. The blur parent's
  // renderBounds come entirely from the child subtree.
  auto blurContainer = Layer::Make();
  blurContainer->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  blurContainer->setMatrix(Matrix::MakeTrans(50, 50));
  root->addChild(blurContainer);

  auto child = SolidLayer::Make();
  child->setColor(Color::Red());
  child->setWidth(40);
  child->setHeight(40);
  child->setMatrix(Matrix::MakeTrans(50, 50));
  blurContainer->addChild(child);

  displayList->render(surface.get());

  // Move child within the blur container. The child's old and new footprints are the only
  // things that change; the blur background itself has not changed, so no blur-radius
  // expansion should occur.
  child->setMatrix(Matrix::MakeTrans(80, 80));
  auto dirty = SortedDirtyRects(root);
  // Old footprint (100,100)-(140,140) joined with new (130,130)-(170,170) gives a union whose
  // bounding box is (100,100)-(170,170). DecomposeRects may split the union into multiple
  // non-overlapping rects with a small amount of redundant coverage, but the bounding box must
  // match and the total area must stay well below what blur-radius expansion would produce.
  Rect unionRect = Rect::MakeEmpty();
  auto totalArea = 0.f;
  for (auto& r : dirty) {
    totalArea += r.width() * r.height();
    if (unionRect.isEmpty()) {
      unionRect = r;
    } else {
      unionRect.join(r);
    }
  }
  EXPECT_EQ(unionRect, Rect::MakeLTRB(100, 100, 170, 170));
  // Without expansion, total area is bounded by the union bounding box 70 * 70 = 4900. With
  // blur-radius 10 expansion, each 40x40 footprint would grow to roughly 60x60 and the union
  // bounding box would grow past 90x90 = 8100. We pick 5000 as a conservative upper bound.
  EXPECT_LE(totalArea, 5000.f);
}

/**
 * Verify that a dirty rect produced OUTSIDE the blur subtree (e.g. a sibling painted BEFORE
 * the blur layer) still triggers blur-radius expansion when it intersects the blur bounds,
 * because such a rect changes the blur sampling input.
 */
TGFX_TEST(BackgroundBlurTest, BackgroundSiblingChangeExpandsInsideBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto displayList = std::make_unique<DisplayList>();
  auto root = static_cast<RootLayer*>(displayList->root());

  // Background sibling painted first.
  auto backgroundSibling = SolidLayer::Make();
  backgroundSibling->setColor(Color::FromRGBA(100, 100, 100, 255));
  backgroundSibling->setWidth(80);
  backgroundSibling->setHeight(80);
  backgroundSibling->setMatrix(Matrix::MakeTrans(60, 60));
  root->addChild(backgroundSibling);

  // Pure container blur layer positioned so the sibling's dirty area lies well inside it.
  auto blurContainer = Layer::Make();
  blurContainer->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  root->addChild(blurContainer);

  auto blurChild = SolidLayer::Make();
  blurChild->setColor(Color::FromRGBA(0, 0, 0, 1));
  blurChild->setWidth(300);
  blurChild->setHeight(300);
  blurContainer->addChild(blurChild);

  displayList->render(surface.get());

  // Move the background sibling. This is a dirty rect that existed before the blur layer's
  // subtree ran (part of the snapshot), so blur expansion must apply on BOTH the old and new
  // footprints because both intersect the blur bounds.
  backgroundSibling->setMatrix(Matrix::MakeTrans(100, 100));
  auto dirty = SortedDirtyRects(root);
  // Expansion by blur radius 10 (which filterBackground expands by blur-dependent amount,
  // but at minimum one blur radius per side). Rather than hard-code the exact blur kernel
  // extent we verify the dirty area exceeds the raw footprint sum.
  auto rawArea = 80.f * 80.f * 2.f;  // two 80x80 footprints, the raw minimum
  auto totalArea = 0.f;
  for (auto& r : dirty) {
    totalArea += r.width() * r.height();
  }
  EXPECT_GT(totalArea, rawArea);
}

/**
 * Verify that changing the blur layer's OWN content bounds does not trigger blur-radius
 * expansion either. The layer's own content paints above the blur result, not into it.
 */
TGFX_TEST(BackgroundBlurTest, BlurOwnContentChangeSkipsExpansion) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto displayList = std::make_unique<DisplayList>();
  auto root = static_cast<RootLayer*>(displayList->root());

  auto backgroundFill = SolidLayer::Make();
  backgroundFill->setColor(Color::FromRGBA(200, 200, 200, 255));
  backgroundFill->setWidth(300);
  backgroundFill->setHeight(300);
  root->addChild(backgroundFill);

  // Blur layer WITH its own content.
  auto blurLayer = SolidLayer::Make();
  blurLayer->setColor(Color::Red());
  blurLayer->setWidth(100);
  blurLayer->setHeight(100);
  blurLayer->setMatrix(Matrix::MakeTrans(80, 80));
  blurLayer->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  root->addChild(blurLayer);

  displayList->render(surface.get());

  // Grow the blur layer's own content. Its old and new bounds go into the dirty list, but
  // because they appear AFTER the snapshot is taken, blur expansion must not apply.
  blurLayer->setWidth(160);
  auto dirty = SortedDirtyRects(root);
  ASSERT_EQ(dirty.size(), 1u);
  // Old content bounds (80,80)-(180,180) joined with new (80,80)-(240,180).
  EXPECT_EQ(dirty[0], Rect::MakeLTRB(80, 80, 240, 180));
}

/**
 * Verify the fast path: when the blur subtree itself has no pending dirtiness but an ancestor
 * or sibling upstream produced a dirty rect, checkBackgroundStyles() still applies blur
 * expansion to that rect, using the current dirty list directly. This reuses the existing
 * propagateLayerState-driven fast path and must keep working after the snapshot refactor.
 */
TGFX_TEST(BackgroundBlurTest, FastPathBackgroundChangeExpandsInsideBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto displayList = std::make_unique<DisplayList>();
  auto root = static_cast<RootLayer*>(displayList->root());

  auto backgroundSibling = SolidLayer::Make();
  backgroundSibling->setColor(Color::FromRGBA(100, 100, 100, 255));
  backgroundSibling->setWidth(60);
  backgroundSibling->setHeight(60);
  backgroundSibling->setMatrix(Matrix::MakeTrans(40, 40));
  root->addChild(backgroundSibling);

  // Grandparent container. Blur layer lives two levels down, so when only the sibling
  // changes, the grandparent enters updateRenderBounds via the fast path (dirtyDescendents
  // stays false within its subtree, but maxBackgroundOutset triggers checkBackgroundStyles).
  auto grandparent = Layer::Make();
  root->addChild(grandparent);
  auto parent = Layer::Make();
  grandparent->addChild(parent);

  auto blurLayer = Layer::Make();
  blurLayer->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  parent->addChild(blurLayer);

  auto blurContent = SolidLayer::Make();
  blurContent->setColor(Color::FromRGBA(0, 0, 0, 1));
  blurContent->setWidth(300);
  blurContent->setHeight(300);
  blurLayer->addChild(blurContent);

  displayList->render(surface.get());

  // The blur subtree stays entirely untouched. Only the background sibling moves.
  backgroundSibling->setMatrix(Matrix::MakeTrans(80, 80));
  auto dirty = SortedDirtyRects(root);
  auto rawArea = 60.f * 60.f * 2.f;
  auto totalArea = 0.f;
  for (auto& r : dirty) {
    totalArea += r.width() * r.height();
  }
  EXPECT_GT(totalArea, rawArea);
}

// Regression: when a container layer has alpha < 1 and allowsGroupOpacity = true, it creates an
// offscreen carrier whose pixel origin differs from the root surface. A BackgroundBlurStyle child
// nested inside that container must still produce the correct background image without a visible
// shift at the top-left corner.
TGFX_TEST(BackgroundBlurTest, GroupOpacityNestedBackgroundBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  auto oldGroupOpacity = Layer::DefaultAllowsGroupOpacity();
  Layer::SetDefaultAllowsGroupOpacity(true);
  DisplayList displayList;

  // Use an image background so any pixel offset is clearly visible in the blur result.
  auto background = ImageLayer::Make();
  background->setImage(MakeImage("resources/apitest/imageReplacement.png"));
  background->setMatrix(Matrix::MakeScale(2));

  // Container with alpha < 1 triggers offscreen carrier under groupOpacity.
  auto container = Layer::Make();
  container->setAlpha(0.8f);
  container->setMatrix(Matrix::MakeTrans(50, 50) * Matrix::MakeScale(1.5f));

  // The blur child sits inside the container. Its surface-to-world path exercises
  // createFromSurface with a non-zero carrier origin offset.
  auto blurChild = SolidLayer::Make();
  blurChild->setColor(Color::FromRGBA(255, 255, 255, 60));
  blurChild->setWidth(100);
  blurChild->setHeight(80);
  blurChild->setMatrix(Matrix::MakeTrans(15, 15));
  blurChild->setLayerStyles({BackgroundBlurStyle::Make(8, 8)});
  container->addChild(blurChild);

  auto rootLayer = displayList.root();
  rootLayer->addChild(background);
  rootLayer->addChild(container);

  displayList.setZoomScale(1.5);
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/GroupOpacityNestedBackgroundBlur"));

  Layer::SetDefaultAllowsGroupOpacity(oldGroupOpacity);
}
// Regression: when Layer::draw is invoked against a canvas that has no backing Surface (e.g. a
// PictureRecorder canvas used for PDF/SVG export), args.context is nullptr and the capture pass
// creates a Picture-backed top-level BackgroundSource. Nested group-opacity carriers inside the
// capture tree then walk RenderContentOnPicture(wantsSubBackground=true) — a path that must
// still stamp the sub's ownImage at the carrier's imageClip top-left, not at segment (0,0).
TGFX_TEST(BackgroundBlurTest, GroupOpacityNestedBackgroundBlurPicturePath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto oldGroupOpacity = Layer::DefaultAllowsGroupOpacity();
  Layer::SetDefaultAllowsGroupOpacity(true);

  // Same layer hierarchy as GroupOpacityNestedBackgroundBlur. Zoom is set on the recording canvas
  // rather than baked into layer matrices so that Layer::draw computes the correct backgroundMatrix.
  auto background = ImageLayer::Make();
  background->setImage(MakeImage("resources/apitest/imageReplacement.png"));
  background->setMatrix(Matrix::MakeScale(2));

  auto container = Layer::Make();
  container->setAlpha(0.8f);
  container->setMatrix(Matrix::MakeTrans(50, 50) * Matrix::MakeScale(1.5f));

  auto blurChild = SolidLayer::Make();
  blurChild->setColor(Color::FromRGBA(255, 255, 255, 60));
  blurChild->setWidth(100);
  blurChild->setHeight(80);
  blurChild->setMatrix(Matrix::MakeTrans(15, 15));
  blurChild->setLayerStyles({BackgroundBlurStyle::Make(8, 8)});
  container->addChild(blurChild);

  auto rootLayer = Layer::Make();
  rootLayer->addChild(background);
  rootLayer->addChild(container);

  // Recorder canvas has no backing Surface; Layer::draw will skip the capture pass because
  // context stays nullptr. Set the zoom scale on the canvas so Layer::draw sees the correct
  // viewMatrix for background source creation.
  PictureRecorder recorder;
  auto* recordingCanvas = recorder.beginRecording();
  recordingCanvas->scale(1.5f, 1.5f);
  rootLayer->draw(recordingCanvas);
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);

  // Replay the picture onto a real GPU surface for pixel comparison.
  auto surface = Surface::Make(context, 300, 300);
  ASSERT_TRUE(surface != nullptr);
  auto* canvas = surface->getCanvas();
  canvas->clear();
  canvas->drawPicture(picture);

  EXPECT_TRUE(
      Baseline::Compare(surface, "BackgroundBlurTest/GroupOpacityNestedBackgroundBlurPicturePath"));

  Layer::SetDefaultAllowsGroupOpacity(oldGroupOpacity);
}

/**
 * Background blur inside a 3D rendering context. Builds a layer tree where preserve3D parents,
 * 3D-transformed leaves, and BackgroundBlur layerStyles interact in three configurations:
 *   - Preserve3D: parent has preserve3D=true and no styles, so canPreserve3D()=true and the
 *     subtree truly enters the 3D context. BackgroundBlur on descendants is composed via the
 *     compositor's per-fragment backdrop.
 *   - Flat: same tree but parent.preserve3D=false, falling back to the standard 2D path.
 *   - Preserve3DFallback: parent.preserve3D=true but parent itself has a BackgroundBlur style,
 *     so canPreserve3D()=false and the subtree degrades to flat.
 */
TGFX_TEST(BackgroundBlurTest, BackgroundBlur3DLayer) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 250, 250);
  auto displayList = std::make_unique<DisplayList>();

  auto backImage = MakeImage("resources/assets/HappyNewYear.png");
  auto layerA = ImageLayer::Make();
  layerA->setName("layerA");
  layerA->setImage(backImage);
  layerA->setMatrix(Matrix::MakeScale(250.f / 1024.f));
  displayList->root()->addChild(layerA);

  auto layerB1Image = MakeImage("resources/assets/glyph3.png")->makeSubset(Rect::MakeWH(150, 150));
  auto layerB1 = ImageLayer::Make();
  layerB1->setName("layerB1");
  layerB1->setImage(layerB1Image);
  layerB1->setAlpha(0.8f);
  {
    auto size = Size::Make(150, 150);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({0, 1, 0}, 25);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 500.0f);
    auto origin = Matrix3D::MakeTranslate(50, 50, 0);
    layerB1->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  displayList->root()->addChild(layerB1);

  auto layerB2 = SolidLayer::Make();
  layerB2->setName("layerB2");
  layerB2->setColor(Color::Green());
  layerB2->setAlpha(0.3f);
  layerB2->setWidth(60);
  layerB2->setHeight(80);
  {
    auto size = Size::Make(60, 80);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({1, 0, 0}, 20);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 500.0f);
    auto origin = Matrix3D::MakeTranslate(80, 150, 0);
    layerB2->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  layerB2->setLayerStyles({BackgroundBlurStyle::Make(5, 5)});
  displayList->root()->addChild(layerB2);

  auto layerCImage = MakeImage("resources/assets/glyph2.png")->makeSubset(Rect::MakeWH(80, 80));
  auto layerC = ImageLayer::Make();
  layerC->setName("layerC");
  layerC->setImage(layerCImage);
  layerC->setAlpha(0.6f);
  {
    auto size = Size::Make(80, 80);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({1, 0, 0}, 20);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 500.0f);
    auto origin = Matrix3D::MakeTranslate(35, 35, 0);
    layerC->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  layerC->setLayerStyles({BackgroundBlurStyle::Make(5, 5)});
  layerB1->addChild(layerC);

  auto layerD = SolidLayer::Make();
  layerD->setName("layerD");
  layerD->setColor(Color::Red());
  layerD->setAlpha(0.6f);
  layerD->setWidth(80);
  layerD->setHeight(80);
  {
    auto size = Size::Make(80, 80);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({1, 0, 0}, 20);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 500.0f);
    auto origin = Matrix3D::MakeTranslate(40, 40, 0);
    layerD->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  layerD->setLayerStyles({BackgroundBlurStyle::Make(5, 5)});
  layerC->addChild(layerD);

  // Case 1: B1.preserve3D=true with no styles, B1 enters 3D context.
  layerB1->setPreserve3D(true);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlur3DLayer_Preserve3D"));

  // Case 2: B1.preserve3D=false. Standard 2D path.
  layerB1->setPreserve3D(false);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlur3DLayer_Flat"));

  // Case 3: B1.preserve3D=true but B1 has a BackgroundBlur style, so canPreserve3D()=false and
  // preserve3D falls back to flat.
  layerB1->setPreserve3D(true);
  layerB1->setLayerStyles({BackgroundBlurStyle::Make(5, 5)});
  displayList->render(surface.get());
  EXPECT_TRUE(
      Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlur3DLayer_Preserve3DFallback"));

  // Case 4: Direct Layer::draw() entry on a perspective-transformed inner subtree.
  layerD->setAlpha(0.2f);
  surface->getCanvas()->clear();
  layerC->draw(surface->getCanvas());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlur3DLayer_DirectDraw"));

  // Case 5: layerC carries a BlurFilter (forces drawOffscreen) on top of its BackgroundBlur
  // style, so the BackgroundBlur dispatches happen inside a nested offscreen sub-canvas. With
  // fragment-as-offscreen plumbing (Compositor3DBackgroundSource as parent + sub source on the
  // leaf surface), nested offscreens take the standard BackgroundCapturer::createSubHandler
  // path and resolve their backdrops through it, with no 3D-specific code.
  layerD->setAlpha(0.6f);
  layerB1->setLayerStyles({});
  layerB1->setPreserve3D(true);
  layerC->setFilters({BlurFilter::Make(2, 2)});
  displayList->render(surface.get());
  EXPECT_TRUE(
      Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlur3DLayer_NestedOffscreen"));

  // Case 6: nested 3D rendering context inside a non-preserve3D leaf. layerC is a leaf in the
  // outer 3D context (BackgroundBlur style breaks canPreserve3D). When layerC rasterizes, its
  // child layerE has preserve3D=true and starts a fresh inner 3D context whose own leaf layerF
  // dispatches another BackgroundBlur. Verifies that fragment-as-offscreen plumbing nests
  // recursively (each layer of 3D installs its own Compositor3DBackgroundSource).
  // Note: when BSP splits a BackgroundBlur layer's polygon into multiple fragments, each
  // fragment captures its own backdrop entry within its sub-rect, so adjacent fragments may
  // show a faint seam along the split line. This is an inherent BSP-vs-blur trade-off.
  layerC->setFilters({});
  layerC->removeChildren();

  auto layerE = Layer::Make();
  layerE->setName("layerE");
  layerE->setPreserve3D(true);
  {
    auto size = Size::Make(80, 80);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({0, 1, 0}, 20);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 500.0f);
    auto origin = Matrix3D::MakeTranslate(40, 40, 0);
    layerE->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  layerC->addChild(layerE);

  auto layerF = SolidLayer::Make();
  layerF->setName("layerF");
  layerF->setColor(Color::Blue());
  layerF->setAlpha(0.6f);
  layerF->setWidth(60);
  layerF->setHeight(60);
  {
    auto size = Size::Make(60, 60);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({1, 0, 0}, 15);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 500.0f);
    auto origin = Matrix3D::MakeTranslate(10, 10, 0);
    layerF->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  layerF->setLayerStyles({BackgroundBlurStyle::Make(5, 5)});
  layerE->addChild(layerF);

  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlur3DLayer_Nested3D"));
}

TGFX_TEST(BackgroundBlurTest, DirectPreserve3DBackdropCapture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 500, 400);
  ASSERT_NE(surface, nullptr);

  auto root = Layer::Make();
  root->setPreserve3D(true);

  auto background = SolidLayer::Make();
  background->setColor(Color::FromRGBA(59, 130, 246, 255));
  background->setWidth(300);
  background->setHeight(200);
  root->addChild(background);

  auto accent = SolidLayer::Make();
  accent->setColor(Color::FromRGBA(239, 68, 68, 255));
  accent->setWidth(60);
  accent->setHeight(60);
  accent->setMatrix3D(Matrix3D::MakeTranslate(120, 70, 5));
  root->addChild(accent);

  Path panelPath;
  panelPath.addRoundRect(Rect::MakeWH(150, 80), 10, 10);
  auto panel = ShapeLayer::Make();
  panel->setPath(panelPath);
  panel->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 51)));
  panel->setMatrix3D(Matrix3D::MakeTranslate(80, 60, 20));
  panel->setLayerStyles({BackgroundBlurStyle::Make(8, 8)});
  root->addChild(panel);

  DisplayList list;
  list.root()->addChild(root);

  auto* canvas = surface->getCanvas();
  canvas->clear(Color::FromRGBA(15, 20, 30, 255));
  canvas->scale(2.0f, 2.0f);
  root->draw(canvas, 1.0f);

  Bitmap bitmap(500, 400, false, false, surface->colorSpace());
  Pixmap pixmap(bitmap);
  ASSERT_TRUE(surface->readPixels(pixmap.info(), pixmap.writablePixels()));
  const auto* pixels = static_cast<const uint8_t*>(pixmap.pixels());
  auto sample = [&](int x, int y) {
    auto offset = static_cast<size_t>((y * 500 + x) * 4);
    return std::array<uint8_t, 4>{pixels[offset], pixels[offset + 1], pixels[offset + 2],
                                  pixels[offset + 3]};
  };

  // The panel crosses the accent's left edge. Direct 3D drawing must capture the backdrop, or
  // the panel samples nothing and leaves a hard red edge.
  const auto blendedEdge = sample(240, 200);
  EXPECT_GT(blendedEdge[2], 140);
  EXPECT_LT(blendedEdge[0], 225);

  const auto accentCenter = sample(300, 200);
  EXPECT_GT(accentCenter[0], 220);
  EXPECT_LT(accentCenter[1], 150);

  const auto backgroundFill = sample(480, 200);
  EXPECT_LT(backgroundFill[0], 100);
  EXPECT_GT(backgroundFill[2], 200);
}

TGFX_TEST(BackgroundBlurTest, BackgroundBlurWithDropShadow) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 250, 250);
  DisplayList displayList;

  auto background = SolidLayer::Make();
  background->setColor(Color::White());
  background->setWidth(150);
  background->setHeight(150);
  background->setMatrix(Matrix::MakeTrans(50, 50));
  displayList.root()->addChild(background);

  auto bottomRect = SolidLayer::Make();
  bottomRect->setColor(Color::FromRGBA(143, 0, 0));
  bottomRect->setWidth(100);
  bottomRect->setHeight(100);
  bottomRect->setMatrix(Matrix::MakeTrans(70, 70));
  displayList.root()->addChild(bottomRect);

  auto topRect = SolidLayer::Make();
  topRect->setColor(Color::FromRGBA(143, 0, 0, 26));
  topRect->setWidth(100);
  topRect->setHeight(100);
  topRect->setMatrix(Matrix::MakeTrans(70, 70));
  auto dropShadow = DropShadowStyle::Make(20, 20, 0, 0, Color::FromRGBA(0, 0, 0, 255));
  dropShadow->setShowBehindLayer(false);
  topRect->setLayerStyles({BackgroundBlurStyle::Make(50, 50), dropShadow});
  displayList.root()->addChild(topRect);

  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlurWithDropShadow"));
}

/**
 * Exercises the shared style output under a perspective transform: an opaque background color
 * plus multiple dirty tiles turn sharing on while the styled layer sits inside a 3D subtree,
 * so the canvas matrix carries perspective when the style output is recorded and blitted back.
 */
TGFX_TEST(BackgroundBlurTest, SharedStyleOutput3D) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 250, 250);
  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Tiled);
  displayList.setTileSize(100);
  displayList.setBackgroundColor(Color::White());

  auto backImage = MakeImage("resources/assets/HappyNewYear.png");
  auto layerA = ImageLayer::Make();
  layerA->setImage(backImage);
  layerA->setMatrix(Matrix::MakeScale(250.f / 1024.f));
  displayList.root()->addChild(layerA);

  auto marker1 = ShapeLayer::Make();
  auto marker1Path = Path();
  marker1Path.addRect(Rect::MakeXYWH(140, 140, 20, 20));
  marker1->setPath(marker1Path);
  marker1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(250, 60, 60, 255)));
  displayList.root()->addChild(marker1);

  auto marker2 = ShapeLayer::Make();
  auto marker2Path = Path();
  marker2Path.addRect(Rect::MakeXYWH(200, 140, 20, 20));
  marker2->setPath(marker2Path);
  marker2->setFillStyle(ShapeStyle::Make(Color::FromRGBA(250, 60, 60, 255)));
  displayList.root()->addChild(marker2);

  // Perspective-transformed layer with a background blur style: its flattened canvas matrix
  // carries perspective when the style draws. It covers the whole surface so every dirty tile's
  // pass draws it, which is what makes the shared output get reused across passes.
  auto styledLayer = SolidLayer::Make();
  styledLayer->setColor(Color::FromRGBA(255, 255, 255, 60));
  styledLayer->setWidth(250);
  styledLayer->setHeight(250);
  {
    auto size = Size::Make(250, 250);
    auto anchor = Point::Make(0.5f, 0.5f);
    auto offsetToAnchor =
        Matrix3D::MakeTranslate(-anchor.x * size.width, -anchor.y * size.height, 0);
    auto invOffsetToAnchor =
        Matrix3D::MakeTranslate(anchor.x * size.width, anchor.y * size.height, 0);
    auto rotate = Matrix3D::MakeRotate({0, 1, 0}, 25);
    auto perspective = Matrix3D::I();
    perspective.setRowColumn(3, 2, -1.0f / 500.0f);
    auto origin = Matrix3D::MakeTranslate(125, 125, 0);
    styledLayer->setMatrix3D(origin * invOffsetToAnchor * perspective * rotate * offsetToAnchor);
  }
  styledLayer->setLayerStyles({BackgroundBlurStyle::Make(6, 6)});
  displayList.root()->addChild(styledLayer);

  displayList.render(surface.get());

  marker1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(60, 60, 250, 255)));
  marker2->setFillStyle(ShapeStyle::Make(Color::FromRGBA(60, 60, 250, 255)));
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/SharedStyleOutput3D"));
}

/**
 * A background blur style must survive a large display list zoom, where the background source is
 * heavily downsampled and the layer's content extent is orders of magnitude larger than the
 * render target.
 *
 * Note: this is an end-to-end regression test for the direct path only. At zoom levels large
 * enough for the style-output bound to matter, the blur outset covers the whole screen, so the
 * dirty rects of any small change merge into a single region and the frame never renders through
 * multiple passes — the shared output path is structurally unreachable here. The bound itself is
 * covered by the shared-path tests above.
 */
TGFX_TEST(BackgroundBlurTest, BackgroundBlurUnderHighZoom) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Tiled);
  displayList.setTileSize(100);
  displayList.setBackgroundColor(Color::White());
  displayList.setZoomScale(512.0f);

  const float inverseZoom = 1.0f / 512.0f;
  auto back = SolidLayer::Make();
  back->setColor(Color::FromRGBA(70, 130, 190, 255));
  back->setWidth(200 * inverseZoom);
  back->setHeight(200 * inverseZoom);
  back->setMatrix(Matrix::MakeTrans(50 * inverseZoom, 50 * inverseZoom));
  displayList.root()->addChild(back);

  auto marker1 = ShapeLayer::Make();
  auto marker1Path = Path();
  marker1Path.addRect(
      Rect::MakeXYWH(60 * inverseZoom, 60 * inverseZoom, 20 * inverseZoom, 20 * inverseZoom));
  marker1->setPath(marker1Path);
  marker1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(250, 60, 60, 255)));
  displayList.root()->addChild(marker1);

  auto marker2 = ShapeLayer::Make();
  auto marker2Path = Path();
  marker2Path.addRect(
      Rect::MakeXYWH(230 * inverseZoom, 230 * inverseZoom, 20 * inverseZoom, 20 * inverseZoom));
  marker2->setPath(marker2Path);
  marker2->setFillStyle(ShapeStyle::Make(Color::FromRGBA(250, 60, 60, 255)));
  displayList.root()->addChild(marker2);

  // Blur panel covering both markers: at this zoom their dirty rects expand past the panel and
  // merge into a single pass, so the frame draws the style directly instead of caching it.
  auto styledLayer = SolidLayer::Make();
  styledLayer->setColor(Color::FromRGBA(255, 255, 255, 60));
  styledLayer->setWidth(200 * inverseZoom);
  styledLayer->setHeight(200 * inverseZoom);
  styledLayer->setMatrix(Matrix::MakeTrans(50 * inverseZoom, 50 * inverseZoom));
  styledLayer->setLayerStyles({BackgroundBlurStyle::Make(10, 10)});
  displayList.root()->addChild(styledLayer);

  displayList.render(surface.get());

  marker1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(60, 60, 250, 255)));
  marker2->setFillStyle(ShapeStyle::Make(Color::FromRGBA(60, 60, 250, 255)));
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "BackgroundBlurTest/BackgroundBlurUnderHighZoom"));
}

/**
 * The shared style output is rasterized over the union of the frame's render rects, so sharing only
 * pays off while that union stays close to the sum of the rects it covers: adjacent dirty rects
 * keep the union at their own size, while rects in opposite corners make it the whole surface and
 * measuring shows per-pass drawing is then several times faster. The gate is a pure function of the
 * render rects, so assert it directly instead of through a screenshot: sharing and direct drawing
 * produce the same pixels, which makes any screenshot unable to tell the two paths apart.
 */
TGFX_TEST_PRIVATE(BackgroundBlurTest, StyleShareCompactGate){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  DisplayList displayList;
  displayList.setBackgroundColor(Color::White());
  auto blurLayer = SolidLayer::Make();
  blurLayer->setColor(Color::FromRGBA(255, 255, 255, 60));
  blurLayer->setWidth(400);
  blurLayer->setHeight(400);
  blurLayer->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
  displayList.root()->addChild(blurLayer);
  // One frame so the tree is prepared and its background outset is known; captureBackgrounds
  // returns null before that.
  displayList.render(surface.get());

  // Two 100x100 rects across the diagonal of a 200x200 box: the union is exactly twice their sum,
  // which is the gate's boundary, and the boundary itself still shares.
  auto atBoundaryCache =
      CaptureBackgrounds(displayList, surface.get(),
                         {Rect::MakeXYWH(0, 0, 100, 100), Rect::MakeXYWH(100, 100, 100, 100)},
                         TestViewMatrix(displayList));
  ASSERT_TRUE(atBoundaryCache != nullptr);
  auto* atBoundary = atBoundaryCache->captures.front().snapshots.get();
  ASSERT_TRUE(atBoundary != nullptr);
  EXPECT_TRUE(atBoundary->styleShareCompact);

  // One pixel further apart and the union grows past the boundary.
  auto pastBoundaryCache =
      CaptureBackgrounds(displayList, surface.get(),
                         {Rect::MakeXYWH(0, 0, 100, 100), Rect::MakeXYWH(101, 100, 100, 100)},
                         TestViewMatrix(displayList));
  ASSERT_TRUE(pastBoundaryCache != nullptr);
  auto* pastBoundary = pastBoundaryCache->captures.front().snapshots.get();
  ASSERT_TRUE(pastBoundary != nullptr);
  EXPECT_FALSE(pastBoundary->styleShareCompact);

  // Opposite corners of the surface: the union is the whole surface.
  auto scatteredCache =
      CaptureBackgrounds(displayList, surface.get(),
                         {Rect::MakeXYWH(0, 0, 100, 100), Rect::MakeXYWH(300, 300, 100, 100)},
                         TestViewMatrix(displayList));
  ASSERT_TRUE(scatteredCache != nullptr);
  auto* scattered = scatteredCache->captures.front().snapshots.get();
  ASSERT_TRUE(scattered != nullptr);
  EXPECT_FALSE(scattered->styleShareCompact);

  // Submitting flushes the render tasks these captures queued, so they do not leak into the next
  // test through the shared drawing buffer.
  context->flushAndSubmit();
})}

/**
 * A style whose content extent is far larger than the render target (here a 20000-pixel-wide layer
 * under a 512x zoom, where the style-space bound is unavailable because the background surface is
 * downsampled) cannot have its output cached: no texture can hold it. The frame records that
 * decision so every pass draws the style directly instead of retrying the oversized rasterization,
 * which is what keeps the style on screen.
 */
TGFX_TEST_PRIVATE(BackgroundBlurTest, StyleOutputOversizeFallsBack){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  constexpr int TargetWidth = 2048;
  constexpr int TargetHeight = 256;
  auto surface = Surface::Make(context, TargetWidth, TargetHeight);
  DisplayList displayList;
  displayList.setBackgroundColor(Color::White());
  displayList.setZoomScale(512.0f);

  const float inverseZoom = 1.0f / 512.0f;
  auto back = SolidLayer::Make();
  back->setColor(Color::FromRGBA(70, 130, 190, 255));
  back->setWidth(2048 * inverseZoom);
  back->setHeight(256 * inverseZoom);
  displayList.root()->addChild(back);

  // Content 20000 device pixels wide: the cached output cannot fit in one texture.
  auto styledLayer = SolidLayer::Make();
  styledLayer->setColor(Color::FromRGBA(255, 255, 255, 60));
  styledLayer->setWidth(20000 * inverseZoom);
  styledLayer->setHeight(256 * inverseZoom);
  styledLayer->setLayerStyles({BackgroundBlurStyle::Make(1, 1)});
  displayList.root()->addChild(styledLayer);

  // One frame first: captureBackgrounds needs the tree's background outset, which is computed
  // while rendering.
  displayList.render(surface.get());

  // Two rects covering the target in halves turn multi-pass rendering on while staying compact,
  // which is what the shared style output requires.
  const auto halfWidth = static_cast<float>(TargetWidth) * 0.5f;
  const auto height = static_cast<float>(TargetHeight);
  auto capture = CaptureBackgrounds(
      displayList, surface.get(),
      {Rect::MakeWH(halfWidth, height), Rect::MakeXYWH(halfWidth, 0.f, halfWidth, height)},
      TestViewMatrix(displayList));
  ASSERT_TRUE(capture != nullptr);
  auto* snapshots = capture->captures.front().snapshots.get();
  ASSERT_TRUE(snapshots != nullptr);
  DrawRootLayer(displayList, surface.get(), Rect::MakeWH(static_cast<float>(TargetWidth), height),
                TestViewMatrix(displayList), true, capture.get());

  // Submitting flushes the render tasks this frame queued, so they do not leak into the next test
  // through the shared drawing buffer.
  context->flushAndSubmit();

  // The decision is remembered as a null entry, which is what sends the later passes down the
  // direct path.
  ASSERT_EQ(snapshots->styleOutputs.size(), 1u);
  EXPECT_TRUE(snapshots->styleOutputs.begin()->second.image == nullptr);
})}

// The capture pass draws only the layers a background style samples, so the footprints it culls
// against have to cover every style's blur reach and nothing else.
TGFX_TEST_PRIVATE(BackgroundBlurTest, CullFootprintsCoverTheSampledArea) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_TRUE(context != nullptr);
    auto surface = Surface::Make(context, 240, 240);
    ASSERT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(RenderMode::Tiled);

    auto blurred = ShapeLayer::Make();
    blurred->setMatrix(Matrix::MakeTrans(30, 40));
    Path rect;
    rect.addRect(Rect::MakeWH(40, 32));
    blurred->setPath(rect);
    blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 128)));
    blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
    displayList->root()->addChild(blurred);

    // A sibling without a background style contributes no footprint of its own.
    auto plain = ShapeLayer::Make();
    plain->setMatrix(Matrix::MakeTrans(120, 40));
    plain->setPath(rect);
    plain->setFillStyle(ShapeStyle::Make(Color::Red()));
    displayList->root()->addChild(plain);

    // renderBounds and the background outsets are computed while rendering.
    displayList->render(surface.get());

    auto footprints = CollectBackgroundFootprints(*displayList, Rect::MakeWH(240, 240));
    ASSERT_EQ(footprints.size(), 1u);
    EXPECT_EQ(footprints[0], blurred->renderBounds);

    // A perspective transform keeps its bounds: Matrix3D::mapRect projects the corners through the
    // perspective divide and clips them against the camera plane, so the box stays conservative.
    auto perspective = ShapeLayer::Make();
    auto projection = Matrix3D::I();
    projection.setRowColumn(3, 2, -1.0f / 400.0f);
    auto matrix3D =
        Matrix3D::MakeTranslate(120, 120, 0) * projection * Matrix3D::MakeRotate({0, 1, 0}, 30);
    ASSERT_TRUE(matrix3D.asMatrix().hasPerspective());
    perspective->setPath(rect);
    perspective->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 255, 128)));
    perspective->setMatrix3D(matrix3D);
    perspective->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
    displayList->root()->addChild(perspective);
    displayList->render(surface.get());

    auto perspectiveFootprints = CollectBackgroundFootprints(*displayList, Rect::MakeWH(240, 240));
    ASSERT_EQ(perspectiveFootprints.size(), 2u);
    EXPECT_EQ(perspectiveFootprints[1], perspective->renderBounds);

    // A layer that keeps its own 3D context composites through the BSP, but the styles inside it
    // still sample only their own bounds, so they are the footprints rather than the whole group.
    auto list3D = std::make_unique<DisplayList>();
    list3D->setRenderMode(RenderMode::Tiled);
    auto group = Layer::Make();
    group->setPreserve3D(true);
    auto blurred3D = ShapeLayer::Make();
    blurred3D->setPath(rect);
    blurred3D->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 128)));
    blurred3D->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
    group->addChild(blurred3D);
    auto plain3D = ShapeLayer::Make();
    plain3D->setPath(rect);
    plain3D->setFillStyle(ShapeStyle::Make(Color::Red()));
    plain3D->setMatrix(Matrix::MakeTrans(150, 150));
    group->addChild(plain3D);
    list3D->root()->addChild(group);
    list3D->render(surface.get());
    ASSERT_NE(group->renderBounds, blurred3D->renderBounds);

    auto footprints3D = CollectBackgroundFootprints(*list3D, Rect::MakeWH(240, 240));
    ASSERT_EQ(footprints3D.size(), 1u);
    EXPECT_EQ(footprints3D[0], blurred3D->renderBounds);

    // Submitting flushes the render tasks these frames queued, so they do not leak into the next
    // test through the shared drawing buffer.
    context->flushAndSubmit();
  })
}

static size_t CountPixelsDifferentFrom(const std::vector<uint8_t>& pixels, size_t index) {
  size_t varied = 0;
  for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
    if (pixels[i] != pixels[index] || pixels[i + 1] != pixels[index + 1] ||
        pixels[i + 2] != pixels[index + 2]) {
      ++varied;
    }
  }
  return varied;
}

static size_t CountDifferentPixels(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  if (a.size() != b.size()) {
    return a.size() + b.size();
  }
  size_t different = 0;
  for (size_t i = 0; i < a.size(); i += 4) {
    if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] || a[i + 3] != b[i + 3]) {
      ++different;
    }
  }
  return different;
}

// Counts the pixels whose channels differ by more than the given amount, so a rounding difference
// of one unit between two render paths does not read as content.
static size_t CountDifferentPixelsBeyond(const std::vector<uint8_t>& a,
                                         const std::vector<uint8_t>& b, int threshold) {
  if (a.size() != b.size()) {
    return a.size() + b.size();
  }
  size_t different = 0;
  for (size_t i = 0; i + 3 < a.size(); i += 4) {
    for (size_t channel = 0; channel < 4; ++channel) {
      auto delta = std::abs(static_cast<int>(a[i + channel]) - static_cast<int>(b[i + channel]));
      if (delta > threshold) {
        ++different;
        break;
      }
    }
  }
  return different;
}

static size_t CountDifferentPixelsInside(const std::vector<uint8_t>& a,
                                         const std::vector<uint8_t>& b, int width,
                                         const Rect& area) {
  if (a.size() != b.size()) {
    return a.size() + b.size();
  }
  size_t different = 0;
  for (auto y = static_cast<int>(area.top); y < static_cast<int>(area.bottom); ++y) {
    for (auto x = static_cast<int>(area.left); x < static_cast<int>(area.right); ++x) {
      auto i = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
      if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] || a[i + 3] != b[i + 3]) {
        ++different;
      }
    }
  }
  return different;
}

// A software rasterizer rounds the anti-aliased edges differently between the direct and tiled
// paths, so a small number of differing pixels is expected. Anything beyond that means the content
// moved, which is what every direct/tiled comparison here is looking for.
static void ExpectMatchingRenders(const std::vector<uint8_t>& direct,
                                  const std::vector<uint8_t>& tiled) {
  ASSERT_FALSE(direct.empty());
  ASSERT_EQ(direct.size(), tiled.size());
  const auto pixelCount = direct.size() / 4;
  EXPECT_LT(CountDifferentPixels(direct, tiled), pixelCount / 200);
}

static std::vector<uint8_t> ReadSurfacePixels(Surface* surface) {
  auto info = ImageInfo::Make(surface->width(), surface->height(), ColorType::RGBA_8888,
                              AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(static_cast<size_t>(surface->width() * surface->height() * 4));
  EXPECT_TRUE(surface->readPixels(info, pixels.data()));
  return pixels;
}

// The capture culls its draw calls to the footprints of the background styles, but the layer style
// sources it caches are reused for the whole tile: a child outside the footprint must still reach
// the shadow of the styled parent.
TGFX_TEST_PRIVATE(BackgroundBlurTest, CaptureCullKeepsStyleSourceComplete){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto makeChild = [](float x, float y) {
    auto child = ShapeLayer::Make();
    Path path;
    path.addRect(Rect::MakeXYWH(0, 0, 40, 40));
    child->setPath(path);
    child->setFillStyle(ShapeStyle::Make(Color::Red()));
    child->setMatrix(Matrix::MakeTrans(x, y));
    return child;
  };

  auto render = [&](RenderMode mode, bool cull) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);

    auto parent = Layer::Make();
    parent->setLayerStyles({DropShadowStyle::Make(0, 20, 0, 0, Color::Black())});
    parent->addChild(makeChild(10, 10));
    parent->addChild(makeChild(150, 10));
    displayList->root()->addChild(parent);

    // Only covers the first child, so the capture footprint stays small.
    auto blur = ShapeLayer::Make();
    Path blurPath;
    blurPath.addRect(Rect::MakeXYWH(0, 0, 60, 60));
    blur->setPath(blurPath);
    blur->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 40)));
    blur->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
    displayList->root()->addChild(blur);

    displayList->render(surface.get());
    return ReadSurfacePixels(surface.get());
  };

  // Both modes cull now, so the reference has to be an unculled render.
  auto direct = render(RenderMode::Direct, false);
  auto tiled = render(RenderMode::Tiled, true);
  ASSERT_FALSE(direct.empty());
  ASSERT_EQ(direct.size(), tiled.size());

  // The shadow under the far child, below its bottom edge and inside the shadow offset.
  const auto shadowOffset = static_cast<size_t>(((10 + 40 + 10) * SurfaceSize + 170) * 4);
  EXPECT_EQ(direct[shadowOffset + 3], 255);
  EXPECT_EQ(tiled[shadowOffset + 3], 255);
  ExpectMatchingRenders(direct, tiled);
  context->flushAndSubmit();
})}

// A 3D context rasters each leaf onto its own surface, and a filtered leaf under it runs one more
// capturer on top. Both inherit the range the capture records its layer style sources against, so a
// shadow whose content lies outside the culled footprint still reaches the output.
TGFX_TEST_PRIVATE(BackgroundBlurTest,
                  ThreeDOffscreenKeepsTheStyleSourceComplete){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto makeChild = [](float x, float y) {
    auto child = ShapeLayer::Make();
    Path path;
    path.addRect(Rect::MakeXYWH(0, 0, 40, 40));
    child->setPath(path);
    child->setFillStyle(ShapeStyle::Make(Color::Red()));
    child->setMatrix(Matrix::MakeTrans(x, y));
    return child;
  };

  auto render = [&](RenderMode mode, bool cull, bool withFarChild) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);

    auto group = Layer::Make();
    group->setPreserve3D(true);
    auto projection = Matrix3D::I();
    projection.setRowColumn(3, 2, -1.0f / 300.0f);
    group->setMatrix3D(Matrix3D::MakeTranslate(120, 120, 0) *
                       (projection * Matrix3D::MakeRotate({0, 1, 0}, 20)) *
                       Matrix3D::MakeTranslate(-120, -120, 0));

    auto filtered = Layer::Make();
    filtered->setFilters({BlurFilter::Make(1, 1)});

    auto shadowed = Layer::Make();
    shadowed->setLayerStyles({DropShadowStyle::Make(0, 20, 0, 0, Color::Black())});
    shadowed->addChild(makeChild(10, 10));
    if (withFarChild) {
      shadowed->addChild(makeChild(150, 10));
    }
    filtered->addChild(shadowed);

    // Covers only the near child, so the footprint stays small and the far shadow is only reachable
    // through the style source recording.
    auto blur = ShapeLayer::Make();
    Path blurPath;
    blurPath.addRect(Rect::MakeXYWH(0, 0, 60, 60));
    blur->setPath(blurPath);
    blur->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 40)));
    blur->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
    filtered->addChild(blur);

    group->addChild(filtered);
    displayList->root()->addChild(group);
    displayList->render(surface.get());
    return ReadSurfacePixels(surface.get());
  };

  auto reference = render(RenderMode::Tiled, false, true);
  auto culled = render(RenderMode::Tiled, true, true);
  auto withoutFarChild = render(RenderMode::Tiled, true, false);
  ASSERT_FALSE(reference.empty());
  ASSERT_GT(CountDifferentPixels(reference, withoutFarChild), 0u);
  ExpectMatchingRenders(reference, culled);
  context->flushAndSubmit();
})}

// The capture may only draw what it covers itself, so every footprint is clipped against each
// captured rect rather than against their union: a footprint stretched over the gap between two
// tiles must not pull in the layers under that gap.
TGFX_TEST_PRIVATE(BackgroundBlurTest, NarrowCullRectsToTheCaptureArea){TGFX_PRIVATE_ACCESS({
  std::vector<Rect> footprints = {Rect::MakeXYWH(0.0f, 0.0f, 100.0f, 100.0f)};
  std::vector<Rect> captureRects = {Rect::MakeXYWH(-20.0f, -20.0f, 40.0f, 40.0f),
                                    Rect::MakeXYWH(80.0f, 80.0f, 60.0f, 60.0f)};
  auto narrowed = BackgroundHelper::NarrowCullRects(footprints, captureRects);
  ASSERT_EQ(narrowed.size(), 2u);
  EXPECT_EQ(narrowed[0], Rect::MakeXYWH(0.0f, 0.0f, 20.0f, 20.0f));
  EXPECT_EQ(narrowed[1], Rect::MakeXYWH(80.0f, 80.0f, 20.0f, 20.0f));
  // The union of the captured rects would be (20, 20) to (80, 80), which the footprint itself
  // covers, so the gap between the two tiles must not survive as a cull rect.
  for (const auto& rect : narrowed) {
    EXPECT_TRUE(captureRects[0].contains(rect) || captureRects[1].contains(rect));
  }

  // A footprint outside every captured rect is dropped, which leaves the caller on its fallback
  // instead of widening the cull back to the union.
  auto outside = BackgroundHelper::NarrowCullRects({Rect::MakeXYWH(200.0f, 200.0f, 10.0f, 10.0f)},
                                                   captureRects);
  EXPECT_TRUE(outside.empty());
})}

// The capture only draws what its background styles sample: the cull rects stay inside both the
// captured area and the footprints, instead of covering the whole capture a large dirty region asks
// for.
TGFX_TEST_PRIVATE(BackgroundBlurTest, CaptureCullRectsStayInsideTheFootprints){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  ASSERT_TRUE(surface != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);

  auto blurred = ShapeLayer::Make();
  blurred->setMatrix(Matrix::MakeTrans(10, 10));
  Path path;
  path.addRect(Rect::MakeWH(20, 20));
  blurred->setPath(path);
  blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 128)));
  blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
  displayList->root()->addChild(blurred);

  // renderBounds and the background outsets are computed while rendering.
  displayList->render(surface.get());
  auto rootOutset = displayList->root()->maxBackgroundOutset;
  ASSERT_GT(rootOutset, 0.0f);

  // A 200x200 capture against a 20x20 blurred layer: the cull has to follow the footprint.
  auto captureRect = Rect::MakeWH(200.0f, 200.0f);
  auto footprints = CollectBackgroundFootprints(*displayList, captureRect);
  ASSERT_EQ(footprints.size(), 1u);
  auto captureWithOutset = captureRect;
  captureWithOutset.outset(rootOutset, rootOutset);
  auto cullRects = ComputeCaptureCullRects(*displayList, {captureWithOutset}, Matrix::I());
  ASSERT_EQ(cullRects.size(), 1u);
  for (const auto& rect : cullRects) {
    EXPECT_TRUE(captureWithOutset.contains(rect));
  }
  // The cull is the footprint rounded out to the captured pixels: a style samples nothing else, and
  // widening it further would draw layers no style can read.
  EXPECT_EQ(cullRects[0], SampledBounds(footprints[0]));
  EXPECT_LT(cullRects[0].width() * cullRects[0].height(),
            captureRect.width() * captureRect.height());

  context->flushAndSubmit();
})}

// Dense styles must not multiply the per-layer cull loop: the rects that touch or overlap are
// joined, while the ones separated by a real gap stay apart.
TGFX_TEST_PRIVATE(BackgroundBlurTest, MergeCullRectsJoinsDenseFootprints){TGFX_PRIVATE_ACCESS({
  std::vector<Rect> touching = {};
  for (int i = 0; i < 40; ++i) {
    touching.push_back(Rect::MakeXYWH(static_cast<float>(i * 10), 0.0f, 10.0f, 10.0f));
  }
  BackgroundHelper::MergeCullRects(&touching);
  ASSERT_EQ(touching.size(), 1u);
  EXPECT_EQ(touching[0], Rect::MakeXYWH(0.0f, 0.0f, 400.0f, 10.0f));

  std::vector<Rect> clustered = {};
  for (int i = 0; i < 20; ++i) {
    clustered.push_back(Rect::MakeXYWH(static_cast<float>(i * 10), 0.0f, 10.0f, 10.0f));
    clustered.push_back(Rect::MakeXYWH(static_cast<float>(i * 10), 100.0f, 10.0f, 10.0f));
  }
  BackgroundHelper::MergeCullRects(&clustered);
  ASSERT_EQ(clustered.size(), 2u);
  EXPECT_EQ(clustered[0], Rect::MakeXYWH(0.0f, 0.0f, 200.0f, 10.0f));
  EXPECT_EQ(clustered[1], Rect::MakeXYWH(0.0f, 100.0f, 200.0f, 10.0f));

  // Scattered rects cannot be joined, and merging leaves them alone: bounding them is the job of
  // buildCullRects, which keeps every rect inside the capture rect it came from.
  std::vector<Rect> scattered = {};
  for (int i = 0; i < 40; ++i) {
    scattered.push_back(
        Rect::MakeXYWH(static_cast<float>(i * 40), static_cast<float>(i * 40), 10.0f, 10.0f));
  }
  BackgroundHelper::MergeCullRects(&scattered);
  EXPECT_EQ(scattered.size(), 40u);
})}

// A list too long to merge is bounded per captured rect, so every cull rect stays inside its own
// rect: the capture never draws more than it would without culling, and the rects no style reaches
// are still dropped.
TGFX_TEST_PRIVATE(BackgroundBlurTest, BuildCullRectsBoundsEachCapture){TGFX_PRIVATE_ACCESS({
  std::vector<Rect> captureRects = {};
  for (int i = 0; i < 4; ++i) {
    captureRects.push_back(Rect::MakeXYWH(static_cast<float>(i) * 200.0f, 0.0f, 200.0f, 200.0f));
  }
  std::vector<Rect> footprints = {};
  for (int i = 0; i < 400; ++i) {
    // Two small islands per capture rect, never touching each other.
    auto column = static_cast<float>(i % 2) * 120.0f;
    auto row = static_cast<float>((i / 2) % 10) * 20.0f;
    auto capture = static_cast<float>((i / 20) % 4) * 200.0f;
    footprints.push_back(Rect::MakeXYWH(capture + 20.0f + column, 20.0f + row, 8.0f, 8.0f));
  }
  auto cullRects = BackgroundHelper::BuildCullRects(footprints, captureRects);
  ASSERT_EQ(cullRects.size(), 4u);
  for (const auto& cullRect : cullRects) {
    bool inside = false;
    for (const auto& captureRect : captureRects) {
      inside = inside || captureRect.contains(cullRect);
    }
    EXPECT_TRUE(inside);
  }

  // Dirty tiles overlap once they are widened by the blur reach. Tiles (0,0), (1,0) and (0,1) are
  // dirty and (1,1) is not; a footprint crossing each seam of (0,0) must not let its bounds reach
  // into the corner no captured rect covers.
  std::vector<Rect> overlapping = {};
  for (auto origin : {Point::Make(0, 0), Point::Make(100, 0), Point::Make(0, 100)}) {
    auto tile = Rect::MakeXYWH(origin.x, origin.y, 100.0f, 100.0f);
    tile.outset(10.0f, 10.0f);
    overlapping.push_back(tile);
  }
  std::vector<Rect> scattered = {Rect::MakeLTRB(80, 40, 120, 50), Rect::MakeLTRB(40, 80, 50, 120)};
  for (const auto& origin : {Point::Make(0, 0), Point::Make(100, 0), Point::Make(0, 100)}) {
    for (int i = 0; i < 20; ++i) {
      auto x = origin.x + 10.0f + static_cast<float>(i % 5) * 20.0f;
      auto y = origin.y + 10.0f + static_cast<float>(i / 5) * 20.0f;
      scattered.push_back(Rect::MakeXYWH(x, y, 2.0f, 2.0f));
    }
  }
  // More captured rects than the per-layer loop can afford: the union spans the gaps between
  // scattered rects, so it may cover more than the captured rects themselves. That is worse than
  // drawing what the capture would have drawn, so the list comes back empty and the caller keeps
  // its own rects.
  std::vector<Rect> spread = {};
  for (int i = 0; i < 40; ++i) {
    spread.push_back(Rect::MakeXYWH(static_cast<float>(i) * 200.0f, 0.0f, 100.0f, 100.0f));
  }
  std::vector<Rect> spreadFootprints = spread;
  EXPECT_TRUE(BackgroundHelper::BuildCullRects(spreadFootprints, spread).empty());

  // The same count without gaps keeps the union no larger than the captured rects, so it is used
  // even though bounding per captured rect would exceed the budget. The footprints sit apart, so
  // they survive the merge and the fallback is the one that answers.
  std::vector<Rect> row = {};
  std::vector<Rect> rowFootprints = {};
  auto rowArea = 0.0f;
  for (int i = 0; i < 40; ++i) {
    row.push_back(Rect::MakeXYWH(static_cast<float>(i) * 100.0f, 0.0f, 100.0f, 100.0f));
    rowFootprints.push_back(
        Rect::MakeXYWH(static_cast<float>(i) * 100.0f + 10.0f, 10.0f, 20.0f, 20.0f));
    rowArea += 100.0f * 100.0f;
  }
  auto rowCull = BackgroundHelper::BuildCullRects(rowFootprints, row);
  ASSERT_EQ(rowCull.size(), 1u);
  EXPECT_LE(rowCull[0].width() * rowCull[0].height(), rowArea);

  auto overlapCull = BackgroundHelper::BuildCullRects(scattered, overlapping);
  ASSERT_EQ(overlapCull.size(), overlapping.size());
  auto uncovered = Rect::MakeLTRB(110, 110, 210, 210);
  for (size_t i = 0; i < overlapCull.size(); ++i) {
    EXPECT_TRUE(overlapping[i].contains(overlapCull[i]));
    EXPECT_FALSE(Rect::Intersects(overlapCull[i], uncovered));
  }
})}

// A nested style adds no footprint of its own: the parent's bounds and outset already cover the
// child, so recursing into it would only push redundant rects toward the budget.
TGFX_TEST_PRIVATE(BackgroundBlurTest, NestedStylesShareTheParentFootprint){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  ASSERT_TRUE(surface != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);

  auto parent = ShapeLayer::Make();
  parent->setMatrix(Matrix::MakeTrans(40, 40));
  Path parentPath;
  parentPath.addRect(Rect::MakeWH(120, 120));
  parent->setPath(parentPath);
  parent->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 60)));
  parent->setLayerStyles({BackgroundBlurStyle::Make(6, 6)});

  auto child = ShapeLayer::Make();
  child->setMatrix(Matrix::MakeTrans(20, 20));
  Path childPath;
  childPath.addRect(Rect::MakeWH(40, 40));
  child->setPath(childPath);
  child->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 60)));
  child->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
  parent->addChild(child);
  displayList->root()->addChild(parent);

  displayList->render(surface.get());
  auto footprints = CollectBackgroundFootprints(*displayList, Rect::MakeWH(300.0f, 300.0f));
  ASSERT_EQ(footprints.size(), 1u);
  EXPECT_EQ(footprints[0], parent->renderBounds);
})}

// A background style nested inside another one samples pixels the parent's bounds already cover, so
// culling the capture to the parent footprint must not change the result.
TGFX_TEST_PRIVATE(BackgroundBlurTest, NestedBlursMatchDirectRendering){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto render = [&](RenderMode mode, bool cull) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);

    auto back = SolidLayer::Make();
    back->setColor(Color::FromRGBA(20, 90, 180, 255));
    back->setWidth(SurfaceSize);
    back->setHeight(SurfaceSize);
    displayList->root()->addChild(back);

    auto parent = ShapeLayer::Make();
    parent->setMatrix(Matrix::MakeTrans(60, 60));
    Path parentPath;
    parentPath.addRect(Rect::MakeWH(120, 120));
    parent->setPath(parentPath);
    parent->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 40)));
    parent->setLayerStyles({BackgroundBlurStyle::Make(6, 6)});

    auto child = ShapeLayer::Make();
    child->setMatrix(Matrix::MakeTrans(20, 20));
    Path childPath;
    childPath.addRect(Rect::MakeWH(40, 40));
    child->setPath(childPath);
    child->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 60)));
    child->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
    parent->addChild(child);

    displayList->root()->addChild(parent);
    displayList->render(surface.get());
    return ReadSurfacePixels(surface.get());
  };

  // Both modes cull now, so the reference has to be an unculled render.
  auto direct = render(RenderMode::Direct, false);
  auto tiled = render(RenderMode::Tiled, true);
  EXPECT_GT(CountPixelsDifferentFrom(direct, 0), 1000u);
  ExpectMatchingRenders(direct, tiled);
})}

// A footprint that crosses a tile boundary must not lose the layers on either side of the seam.
TGFX_TEST_PRIVATE(BackgroundBlurTest,
                  CullAcrossTileBoundaryMatchesDirectRendering){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 256;
  constexpr int TileSize = 128;

  auto render = [&](RenderMode mode, bool cull) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);
    displayList->setTileSize(TileSize);

    // Content on both sides of the seam at (128, 128).
    auto back = SolidLayer::Make();
    back->setColor(Color::FromRGBA(30, 60, 120, 255));
    back->setWidth(SurfaceSize);
    back->setHeight(SurfaceSize);
    displayList->root()->addChild(back);

    for (int i = 0; i < 4; ++i) {
      auto block = ShapeLayer::Make();
      Path path;
      path.addRect(Rect::MakeWH(40, 40));
      block->setPath(path);
      block->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 120, 0, 255)));
      block->setMatrix(Matrix::MakeTrans(100.0f + static_cast<float>(i % 2) * 30.0f,
                                         100.0f + static_cast<float>(i / 2) * 30.0f));
      displayList->root()->addChild(block);
    }

    auto blurred = ShapeLayer::Make();
    blurred->setMatrix(Matrix::MakeTrans(96, 96));
    Path blurPath;
    blurPath.addRect(Rect::MakeWH(64, 64));
    blurred->setPath(blurPath);
    blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 60)));
    blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
    displayList->root()->addChild(blurred);

    displayList->render(surface.get());
    return ReadSurfacePixels(surface.get());
  };

  // Both modes cull now, so the reference has to be an unculled render.
  auto direct = render(RenderMode::Direct, false);
  auto tiled = render(RenderMode::Tiled, true);
  EXPECT_GT(CountPixelsDifferentFrom(direct, 0), 1000u);
  ExpectMatchingRenders(direct, tiled);
})}

// A glass style samples the backdrop through the background handler too, so culling the capture has
// to keep the same pixels as direct rendering.
TGFX_TEST_PRIVATE(BackgroundBlurTest,
                  CullWithGlassStyleMatchesDirectRendering){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto render = [&](RenderMode mode, bool cull) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);

    auto back = SolidLayer::Make();
    back->setColor(Color::FromRGBA(20, 90, 180, 255));
    back->setWidth(SurfaceSize);
    back->setHeight(SurfaceSize);
    displayList->root()->addChild(back);

    auto pattern = ShapeLayer::Make();
    Path path;
    path.addRect(Rect::MakeWH(60, 60));
    pattern->setPath(path);
    pattern->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 200, 0, 255)));
    pattern->setMatrix(Matrix::MakeTrans(70, 70));
    displayList->root()->addChild(pattern);

    auto glass = ShapeLayer::Make();
    glass->setMatrix(Matrix::MakeTrans(50, 50));
    Path glassPath;
    glassPath.addRect(Rect::MakeWH(120, 120));
    glass->setPath(glassPath);
    glass->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 40)));
    glass->setLayerStyles({GlassStyle::Make(80.0f, 60.0f, 0.0f, 0.0f, 0.0f, 45.0f, 1.0f)});
    displayList->root()->addChild(glass);

    displayList->render(surface.get());
    return ReadSurfacePixels(surface.get());
  };

  // Both modes cull now, so the reference has to be an unculled render.
  auto direct = render(RenderMode::Direct, false);
  auto tiled = render(RenderMode::Tiled, true);
  EXPECT_GT(CountPixelsDifferentFrom(direct, 0), 1000u);
  ExpectMatchingRenders(direct, tiled);
})}

// A blur layer that covers far more than the dirty tile cannot widen the cull beyond the tile it is
// captured for, otherwise the whole frame's content would be replayed.
TGFX_TEST_PRIVATE(BackgroundBlurTest, CaptureCullStaysInsideTheDirtyTile){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_TRUE(surface != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);

  auto blurred = ShapeLayer::Make();
  Path path;
  path.addRect(Rect::MakeWH(600, 600));
  blurred->setPath(path);
  blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 60)));
  blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
  displayList->root()->addChild(blurred);

  displayList->render(surface.get());
  auto rootOutset = displayList->root()->maxBackgroundOutset;
  ASSERT_GT(rootOutset, 0.0f);

  auto tileRect = Rect::MakeXYWH(128.0f, 128.0f, 128.0f, 128.0f);
  auto footprints = CollectBackgroundFootprints(*displayList, tileRect);
  ASSERT_EQ(footprints.size(), 1u);
  // The capture takes the dirty tile widened by the blur reach.
  auto tileWithOutset = tileRect;
  tileWithOutset.outset(rootOutset, rootOutset);
  auto cullRects = ComputeCaptureCullRects(*displayList, {tileWithOutset}, Matrix::I());
  ASSERT_EQ(cullRects.size(), 1u);

  // The footprint covers the whole document, so the tile bounds the cull instead.
  EXPECT_EQ(cullRects[0], tileWithOutset);
  EXPECT_LT(cullRects[0].width(), footprints[0].width());
  context->flushAndSubmit();
})}

// A chain of nested styles adds no footprint beyond the outermost one: without the early stop every
// level would push its own rect and push the list over the budget.
TGFX_TEST_PRIVATE(BackgroundBlurTest, NestedStyleChainAddsOneFootprint){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  ASSERT_TRUE(surface != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);

  auto root = ShapeLayer::Make();
  Path path;
  path.addRect(Rect::MakeWH(140, 140));
  root->setPath(path);
  root->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 40)));
  root->setMatrix(Matrix::MakeTrans(70, 70));
  root->setLayerStyles({BackgroundBlurStyle::Make(6, 6)});

  auto current = root;
  for (int i = 0; i < 8; ++i) {
    auto child = ShapeLayer::Make();
    child->setPath(path);
    child->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 30)));
    child->setMatrix(Matrix::MakeTrans(6, 6));
    child->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
    current->addChild(child);
    current = child;
  }
  displayList->root()->addChild(root);

  displayList->render(surface.get());
  auto footprints = CollectBackgroundFootprints(*displayList, Rect::MakeWH(300.0f, 300.0f));
  ASSERT_EQ(footprints.size(), 1u);
  EXPECT_EQ(footprints[0], root->renderBounds);
})}

// More styles than the per-layer cull loop can afford must still cull: the rects are merged instead
// of dropping the cull altogether.
TGFX_TEST_PRIVATE(BackgroundBlurTest, ManyStylesStillCullTheCapture){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  ASSERT_TRUE(surface != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);

  for (int i = 0; i < 40; ++i) {
    auto layer = ShapeLayer::Make();
    Path path;
    path.addRect(Rect::MakeWH(8, 8));
    layer->setPath(path);
    layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 30)));
    layer->setMatrix(Matrix::MakeTrans(40.0f + static_cast<float>(i % 8) * 9.0f,
                                       40.0f + static_cast<float>(i / 8) * 9.0f));
    layer->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
    displayList->root()->addChild(layer);
  }

  displayList->render(surface.get());
  auto captureRect = Rect::MakeWH(400.0f, 400.0f);
  auto footprints = CollectBackgroundFootprints(*displayList, captureRect);
  // Well above MAX_CULL_RECTS, so the merge is what keeps the cull alive.
  ASSERT_GT(footprints.size(), 32u);

  auto cullRects = ComputeCaptureCullRects(*displayList, {captureRect}, Matrix::I());
  ASSERT_FALSE(cullRects.empty());
  // The per-layer cull loop only affords MAX_CULL_RECTS rects, so the build has to stay under it
  // instead of dropping the cull.
  EXPECT_LE(cullRects.size(), 32u);
  auto cullArea = 0.0f;
  for (const auto& rect : cullRects) {
    cullArea += rect.width() * rect.height();
  }
  EXPECT_LT(cullArea, captureRect.width() * captureRect.height() * 0.5f);
  context->flushAndSubmit();
})}

// A style reads a background image cropped to the recording it resolves, and that recording stays
// inside the layer bounds up to its pixel rounding, so a neighbour outside them cannot reach the
// blur. This is what lets the footprint of an unclipped layer stop at its bounds rounded out to the
// captured pixels: were the style to sample beyond them, the culled render would lose the bar.
TGFX_TEST_PRIVATE(BackgroundBlurTest, BlurDoesNotSampleOutsideItsBounds){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto render = [&](RenderMode mode, bool cull) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);
    displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));

    // 6px wide bar ending right where the rounded footprint starts: outside what the style samples,
    // inside the blur reach of sigma 4.
    auto bar = ShapeLayer::Make();
    Path barPath;
    barPath.addRect(Rect::MakeWH(6, 40));
    bar->setPath(barPath);
    bar->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
    bar->setMatrix(Matrix::MakeTrans(73, 80));
    displayList->root()->addChild(bar);

    auto blurred = ShapeLayer::Make();
    Path blurPath;
    blurPath.addRect(Rect::MakeWH(40, 40));
    blurred->setPath(blurPath);
    blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 40)));
    blurred->setMatrix(Matrix::MakeTrans(80, 80));
    blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
    displayList->root()->addChild(blurred);

    displayList->render(surface.get());
    if (cull) {
      auto cullRects =
          ComputeCaptureCullRects(*displayList, {Rect::MakeWH(240.0f, 240.0f)}, Matrix::I());
      EXPECT_EQ(cullRects.size(), 1u);
      for (const auto& rect : cullRects) {
        EXPECT_FALSE(Rect::Intersects(rect, bar->renderBounds));
      }
    }
    return ReadSurfacePixels(surface.get());
  };

  for (auto mode : {RenderMode::Direct, RenderMode::Tiled}) {
    auto expected = render(mode, false);
    auto actual = render(mode, true);
    EXPECT_GT(CountPixelsDifferentFrom(expected, 0), 1000u);
    EXPECT_EQ(CountDifferentPixels(expected, actual), 0u);
  }
  context->flushAndSubmit();
})}

// A blurred layer off the pixel grid reads more than its bounds: the recording its style resolves
// is rounded out to the layer's own pixels, and the captured background it copies is rounded out to
// the captured pixels. A bar ending a fraction of a pixel before the bounds still reaches the blur
// through either rounding and has to stay in the capture.
TGFX_TEST_PRIVATE(BackgroundBlurTest, FractionalBlurKeepsTheRoundedSample){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;
  struct Placement {
    float layerX;
    float contentX;
    float barRight;
  };
  // The first rounds only the captured background, the second also rounds the recording: its
  // content starts at 80.2 but the recording at 79.9.
  Placement placements[] = {{80.5f, 0.0f, 80.4f}, {79.9f, 0.3f, 79.95f}};

  auto render = [&](const Placement& placement, RenderMode mode, bool cull, bool withBar) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);
    displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));

    if (withBar) {
      auto bar = ShapeLayer::Make();
      Path barPath;
      barPath.addRect(Rect::MakeWH(6, 40));
      bar->setPath(barPath);
      bar->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
      bar->setMatrix(Matrix::MakeTrans(placement.barRight - 6.0f, 80));
      displayList->root()->addChild(bar);
    }

    auto blurred = ShapeLayer::Make();
    Path blurPath;
    blurPath.addRect(Rect::MakeXYWH(placement.contentX, 0.0f, 40.0f, 40.0f));
    blurred->setPath(blurPath);
    blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 40)));
    blurred->setMatrix(Matrix::MakeTrans(placement.layerX, 80));
    blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
    displayList->root()->addChild(blurred);

    displayList->render(surface.get());
    EXPECT_GT(blurred->renderBounds.left, placement.barRight);
    return ReadSurfacePixels(surface.get());
  };

  auto blurredArea = Rect::MakeXYWH(81, 80, 38, 40);
  for (const auto& placement : placements) {
    for (auto mode : {RenderMode::Direct, RenderMode::Tiled}) {
      auto expected = render(placement, mode, false, true);
      EXPECT_GT(CountDifferentPixelsInside(expected, render(placement, mode, false, false),
                                           SurfaceSize, blurredArea),
                0u);
      EXPECT_EQ(CountDifferentPixels(expected, render(placement, mode, true, true)), 0u);
    }
  }
  context->flushAndSubmit();
})}

// A stroked rounded rect or oval has no corner a miter could extend, so the recording its style
// resolves must stop half the stroke width past the path, where the layer bounds stop. Were the
// recording measured with the miter, the style would read a margin of backdrop the footprint
// misses.
TGFX_TEST_PRIVATE(BackgroundBlurTest, StrokedRoundShapeBlurStaysInsideItsBounds) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_TRUE(context != nullptr);
    constexpr int SurfaceSize = 240;

    auto render = [&](bool oval, RenderMode mode, bool cull, bool withBar) {
      auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
      EXPECT_TRUE(surface != nullptr);
      auto displayList = std::make_unique<DisplayList>();
      displayList->setRenderMode(mode);
      CaptureCullScope cullScope(cull);
      displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));

      if (withBar) {
        auto bar = ShapeLayer::Make();
        Path barPath;
        barPath.addRect(Rect::MakeWH(6, 40));
        bar->setPath(barPath);
        bar->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
        bar->setMatrix(Matrix::MakeTrans(oval ? 46 : 70, 100));
        displayList->root()->addChild(bar);
      }

      auto blurred = ShapeLayer::Make();
      Path path;
      if (oval) {
        path.addOval(Rect::MakeXYWH(60, 100, 120, 40));
      } else {
        RRect rRect = {};
        rRect.setRectXY(Rect::MakeXYWH(90, 90, 60, 60), 4, 4);
        path.addRRect(rRect);
      }
      blurred->setPath(path);
      blurred->setStrokeStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 60)));
      blurred->setLineWidth(oval ? 8 : 20);
      blurred->setLayerStyles({BackgroundBlurStyle::Make(6, 6)});
      displayList->root()->addChild(blurred);

      displayList->render(surface.get());
      EXPECT_FALSE(withBar && Rect::Intersects(displayList->root()->_children[0]->renderBounds,
                                               blurred->renderBounds));
      return ReadSurfacePixels(surface.get());
    };

    for (auto oval : {false, true}) {
      for (auto mode : {RenderMode::Direct, RenderMode::Tiled}) {
        auto expected = render(oval, mode, false, true);
        EXPECT_EQ(CountDifferentPixels(expected, render(oval, mode, true, true)), 0u);
      }
    }
    context->flushAndSubmit();
  })
}

enum class TransformedBlur { Rotated, Perspective, ThreeDContext };

struct TransformedBlurScene {
  TransformedBlur kind = TransformedBlur::Rotated;
  float angle = 0.0f;
  float dx = 0.0f;
  float dy = 0.0f;
  float scale = 1.0f;
};

static Matrix3D AroundCenter(const Matrix3D& transform, float x, float y, float scale) {
  return Matrix3D::MakeTranslate(x, y, 0) * transform * Matrix3D::MakeScale(scale, scale, 1) *
         Matrix3D::MakeTranslate(-30, -20, 0);
}

static Matrix3D PerspectiveRotation(const Vec3& axis, float angle) {
  auto projection = Matrix3D::I();
  projection.setRowColumn(3, 2, -1.0f / 300.0f);
  return projection * Matrix3D::MakeRotate(axis, angle);
}

static std::shared_ptr<ShapeLayer> MakeTransformedBlur(const TransformedBlurScene& scene) {
  auto blurred = ShapeLayer::Make();
  Path path;
  path.addRect(Rect::MakeWH(60, 40));
  blurred->setPath(path);
  blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 40)));
  blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
  auto x = 120.0f + scene.dx;
  auto y = 120.0f + scene.dy;
  if (scene.kind == TransformedBlur::Rotated) {
    auto matrix = Matrix::MakeTrans(x, y);
    matrix.preRotate(scene.angle);
    matrix.preScale(scene.scale, scene.scale);
    matrix.preTranslate(-30, -20);
    blurred->setMatrix(matrix);
  } else {
    blurred->setMatrix3D(
        AroundCenter(PerspectiveRotation({0, 1, 0}, scene.angle), x, y, scene.scale));
  }
  return blurred;
}

static void AddTransformedBlur(DisplayList* displayList, const TransformedBlurScene& scene) {
  auto blurred = MakeTransformedBlur(scene);
  if (scene.kind != TransformedBlur::ThreeDContext) {
    displayList->root()->addChild(blurred);
    return;
  }
  // The sibling crosses the blurred plane in depth, so the BSP has to split them.
  auto group = Layer::Make();
  group->setPreserve3D(true);
  auto sibling = SolidLayer::Make();
  sibling->setColor(Color::FromRGBA(255, 200, 0, 255));
  sibling->setWidth(60);
  sibling->setHeight(40);
  sibling->setMatrix3D(AroundCenter(PerspectiveRotation({1, 0, 0}, 50), 122, 120, scene.scale));
  group->addChild(sibling);
  group->addChild(blurred);
  displayList->root()->addChild(group);
}

// A rotated, perspective or 3D-composited blurred layer reads its backdrop through the same rounded
// recording, so a bar hugging any side of its cull rect from outside must leave the pixels as they
// are: were the style to read past the cull, dropping the bar would change the blur. The scaled
// down layers are the ones whose recording grid lands farthest from the captured one.
TGFX_TEST_PRIVATE(BackgroundBlurTest, TransformedBlurKeepsTheRoundedSample){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto render = [&](const TransformedBlurScene& scene, const std::vector<Rect>& bars, bool cull,
                    std::vector<Rect>* cullRects) {
    auto surface = Surface::Make(context, 240, 240);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(RenderMode::Tiled);
    displayList->setTileSize(64);
    CaptureCullScope cullScope(cull);
    displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));
    for (const auto& bar : bars) {
      auto layer = ShapeLayer::Make();
      Path path;
      path.addRect(bar);
      layer->setPath(path);
      layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
      displayList->root()->addChild(layer);
    }
    AddTransformedBlur(displayList.get(), scene);
    displayList->render(surface.get());
    if (cullRects != nullptr) {
      auto captureRect = Rect::MakeWH(240.0f, 240.0f);
      captureRect.outset(displayList->root()->maxBackgroundOutset,
                         displayList->root()->maxBackgroundOutset);
      *cullRects = ComputeCaptureCullRects(*displayList, {captureRect}, Matrix::I());
    }
    return ReadSurfacePixels(surface.get());
  };

  TransformedBlurScene scenes[] = {
      {TransformedBlur::Rotated, 7.0f, 0.0f, 0.0f, 0.37f},
      {TransformedBlur::Rotated, 30.0f, 0.5f, 0.0f, 0.37f},
      {TransformedBlur::Rotated, 45.0f, 0.13f, 0.62f, 0.37f},
      {TransformedBlur::Rotated, 45.0f, 0.77f, 0.62f, 1.0f},
      {TransformedBlur::Perspective, 35.0f, 0.13f, 0.31f, 1.0f},
      {TransformedBlur::Perspective, 35.0f, 0.13f, 0.31f, 0.37f},
      {TransformedBlur::ThreeDContext, 40.0f, 0.5f, 0.62f, 1.0f},
      {TransformedBlur::ThreeDContext, 40.0f, 0.5f, 0.62f, 0.37f},
  };
  for (const auto& scene : scenes) {
    if (scene.kind != TransformedBlur::Rotated) {
      ASSERT_TRUE(PerspectiveRotation({0, 1, 0}, scene.angle).asMatrix().hasPerspective());
    }
    std::vector<Rect> cullRects = {};
    render(scene, {}, true, &cullRects);
    ASSERT_EQ(cullRects.size(), 1u);
    auto cull = cullRects[0];
    auto cx = cull.centerX();
    auto cy = cull.centerY();
    std::vector<Rect> bars = {Rect::MakeLTRB(cull.left - 3, cy - 30, cull.left, cy + 30),
                              Rect::MakeLTRB(cull.right, cy - 30, cull.right + 3, cy + 30),
                              Rect::MakeLTRB(cx - 30, cull.top - 3, cx + 30, cull.top),
                              Rect::MakeLTRB(cx - 30, cull.bottom, cx + 30, cull.bottom + 3)};
    auto expected = render(scene, bars, false, nullptr);
    auto actual = render(scene, bars, true, nullptr);
    EXPECT_GT(CountPixelsDifferentFrom(expected, 0), 500u);
    EXPECT_EQ(CountDifferentPixels(expected, actual), 0u);
  }
  context->flushAndSubmit();
})}

// A scrollRect or a mask cuts the render bounds of a blurred layer, but the style still blurs the
// backdrop of its whole content, so a pixel next to the cut reads past it. A bar sitting just
// outside the cut has to stay in the capture, or the blur along that edge changes. The cut may sit
// on the blurred layer, on its parent, or below another blurred layer whose own footprint is not
// widened.
TGFX_TEST_PRIVATE(BackgroundBlurTest, ClippedBlurKeepsTheBackdropPastTheClip){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;
  enum class Cut { ParentScrollRect, OwnScrollRect, OwnMask, BelowAnotherBlur };
  auto visibleArea = Rect::MakeXYWH(80, 80, 80, 80);

  auto render = [&](Cut cut, RenderMode mode, bool cull, bool withBar) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);
    displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));

    if (withBar) {
      auto bar = ShapeLayer::Make();
      Path barPath;
      barPath.addRect(Rect::MakeWH(8, 60));
      bar->setPath(barPath);
      bar->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
      bar->setMatrix(Matrix::MakeTrans(66, 90));
      displayList->root()->addChild(bar);
    }

    auto blurred = ShapeLayer::Make();
    Path blurPath;
    blurPath.addRect(Rect::MakeWH(240, 240));
    blurred->setPath(blurPath);
    blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 40)));
    blurred->setLayerStyles({BackgroundBlurStyle::Make(6, 6)});
    if (cut == Cut::OwnMask) {
      auto mask = ShapeLayer::Make();
      Path maskPath;
      maskPath.addRect(visibleArea);
      mask->setPath(maskPath);
      mask->setFillStyle(ShapeStyle::Make(Color::White()));
      displayList->root()->addChild(mask);
      blurred->setMask(mask);
      displayList->root()->addChild(blurred);
    } else if (cut == Cut::OwnScrollRect) {
      blurred->setScrollRect(visibleArea);
      blurred->setMatrix(Matrix::MakeTrans(visibleArea.left, visibleArea.top));
      displayList->root()->addChild(blurred);
    } else {
      auto scroller = Layer::Make();
      scroller->setScrollRect(visibleArea);
      scroller->setMatrix(Matrix::MakeTrans(visibleArea.left, visibleArea.top));
      scroller->addChild(blurred);
      if (cut == Cut::BelowAnotherBlur) {
        auto outer = ShapeLayer::Make();
        Path outerPath;
        outerPath.addRect(Rect::MakeXYWH(180, 180, 20, 20));
        outer->setPath(outerPath);
        outer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 60)));
        outer->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
        outer->addChild(scroller);
        displayList->root()->addChild(outer);
      } else {
        displayList->root()->addChild(scroller);
      }
    }
    displayList->render(surface.get());
    EXPECT_EQ(blurred->renderBounds, visibleArea);
    return ReadSurfacePixels(surface.get());
  };

  for (auto cut :
       {Cut::ParentScrollRect, Cut::OwnScrollRect, Cut::OwnMask, Cut::BelowAnotherBlur}) {
    for (auto mode : {RenderMode::Direct, RenderMode::Tiled}) {
      auto expected = render(cut, mode, false, true);
      EXPECT_GT(CountDifferentPixelsInside(expected, render(cut, mode, false, false), SurfaceSize,
                                           visibleArea),
                0u);
      EXPECT_EQ(CountDifferentPixels(expected, render(cut, mode, true, true)), 0u);
    }
  }
  context->flushAndSubmit();
})}

// The cull only skips whole layers, so a scene built from a background color proves more than one
// built from a full-screen layer: the small squares below are the only content the blur can sample,
// and a cull that misses them changes the pixels instead of just the layer count.
TGFX_TEST_PRIVATE(BackgroundBlurTest, CulledCaptureKeepsTheSampledLayers){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto render = [&](RenderMode mode, bool cull) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(mode);
    CaptureCullScope cullScope(cull);
    displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));

    for (int i = 0; i < 4; ++i) {
      auto block = ShapeLayer::Make();
      Path path;
      path.addRect(Rect::MakeWH(16, 16));
      block->setPath(path);
      block->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
      block->setMatrix(Matrix::MakeTrans(66.0f + static_cast<float>(i % 2) * 60.0f,
                                         66.0f + static_cast<float>(i / 2) * 60.0f));
      displayList->root()->addChild(block);
    }

    auto blurred = ShapeLayer::Make();
    Path blurPath;
    blurPath.addRect(Rect::MakeWH(120, 120));
    blurred->setPath(blurPath);
    blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 40)));
    blurred->setMatrix(Matrix::MakeTrans(60, 60));
    blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
    displayList->root()->addChild(blurred);

    displayList->render(surface.get());
    return ReadSurfacePixels(surface.get());
  };

  // Both modes cull now, so the reference has to be an unculled render.
  auto direct = render(RenderMode::Direct, false);
  auto tiled = render(RenderMode::Tiled, true);
  EXPECT_GT(CountPixelsDifferentFrom(direct, 0), 1000u);
  ExpectMatchingRenders(direct, tiled);
})}

// A 3D subtree only gives up its own culling: the rest of the capture keeps narrowing to the styles
// that sample there.
TGFX_TEST_PRIVATE(BackgroundBlurTest, ThreeDLayerKeepsTheRestCulled){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 240, 240);
  ASSERT_TRUE(surface != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);

  auto group = Layer::Make();
  group->setPreserve3D(true);
  auto cube = ShapeLayer::Make();
  Path cubePath;
  cubePath.addRect(Rect::MakeWH(60, 60));
  cube->setPath(cubePath);
  cube->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 120, 0, 255)));
  group->addChild(cube);
  displayList->root()->addChild(group);

  auto blurred = ShapeLayer::Make();
  Path blurPath;
  blurPath.addRect(Rect::MakeWH(40, 40));
  blurred->setPath(blurPath);
  blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 80)));
  blurred->setMatrix(Matrix::MakeTrans(150, 150));
  blurred->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
  displayList->root()->addChild(blurred);

  displayList->render(surface.get());
  auto captureRect = Rect::MakeWH(240.0f, 240.0f);
  // The 3D subtree samples no backdrop of its own, so only the blurred layer's area is culled to.
  auto cullRects = ComputeCaptureCullRects(*displayList, {captureRect}, Matrix::I());
  ASSERT_EQ(cullRects.size(), 1u);
  EXPECT_EQ(cullRects[0], SampledBounds(blurred->renderBounds));
  auto cullArea = 0.0f;
  for (const auto& rect : cullRects) {
    cullArea += rect.width() * rect.height();
  }
  EXPECT_LT(cullArea, captureRect.width() * captureRect.height() * 0.5f);
  context->flushAndSubmit();
})}

// Moving a styled layer moves its footprint: the second frame culls at the new position.
TGFX_TEST_PRIVATE(BackgroundBlurTest, FootprintsFollowMovedLayers){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto addContent = [&](DisplayList* displayList) {
    displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));
    for (int i = 0; i < 4; ++i) {
      auto block = ShapeLayer::Make();
      Path path;
      path.addRect(Rect::MakeWH(16, 16));
      block->setPath(path);
      block->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
      block->setMatrix(Matrix::MakeTrans(30.0f + static_cast<float>(i) * 50.0f, 110.0f));
      displayList->root()->addChild(block);
    }
  };

  // Reference: the scene at the moved position, without culling.
  auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
  auto reference = std::make_unique<DisplayList>();
  reference->setRenderMode(RenderMode::Direct);
  addContent(reference.get());
  auto referenceBlur = ShapeLayer::Make();
  Path blurPath;
  blurPath.addRect(Rect::MakeWH(60, 60));
  referenceBlur->setPath(blurPath);
  referenceBlur->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 60)));
  referenceBlur->setMatrix(Matrix::MakeTrans(150, 90));
  referenceBlur->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
  reference->root()->addChild(referenceBlur);
  {
    CaptureCullScope cullScope(false);
    reference->render(surface.get());
  }
  auto expected = ReadSurfacePixels(surface.get());

  // Same list, rendered at the old position first, then moved over another block.
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  addContent(displayList.get());
  auto blurred = ShapeLayer::Make();
  blurred->setPath(blurPath);
  blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 60)));
  blurred->setMatrix(Matrix::MakeTrans(20, 90));
  blurred->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
  displayList->root()->addChild(blurred);
  displayList->render(surface.get());

  blurred->setMatrix(Matrix::MakeTrans(150, 90));
  displayList->render(surface.get());
  // The footprint follows the move: the next capture culls at the new bounds.
  auto movedFootprints = CollectBackgroundFootprints(*displayList, Rect::MakeWH(240.0f, 240.0f));
  ASSERT_EQ(movedFootprints.size(), 1u);
  EXPECT_EQ(movedFootprints[0], blurred->renderBounds);
  auto actual = ReadSurfacePixels(surface.get());
  ExpectMatchingRenders(expected, actual);
  context->flushAndSubmit();
})}

// Panning and zooming change no layer bounds, so the cull follows the styles and the pixels stay
// put.
TGFX_TEST_PRIVATE(BackgroundBlurTest, CulledCaptureSurvivesPanAndZoom){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto build = [&](std::unique_ptr<DisplayList>* out) {
    out->reset(new DisplayList());
    (*out)->setRenderMode(RenderMode::Tiled);
    (*out)->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));
    for (int i = 0; i < 4; ++i) {
      auto block = ShapeLayer::Make();
      Path path;
      path.addRect(Rect::MakeWH(16, 16));
      block->setPath(path);
      block->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
      block->setMatrix(Matrix::MakeTrans(30.0f + static_cast<float>(i) * 50.0f, 110.0f));
      (*out)->root()->addChild(block);
    }
    auto blurred = ShapeLayer::Make();
    Path blurPath;
    blurPath.addRect(Rect::MakeWH(60, 60));
    blurred->setPath(blurPath);
    blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 60)));
    blurred->setMatrix(Matrix::MakeTrans(80, 60));
    blurred->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
    (*out)->root()->addChild(blurred);
  };

  auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
  // Reference: the panned and zoomed view, without culling.
  auto reference = std::unique_ptr<DisplayList>();
  build(&reference);
  reference->setRenderMode(RenderMode::Direct);
  reference->setZoomScale(1.5f);
  reference->setContentOffset(-30.0f, -10.0f);
  {
    CaptureCullScope cullScope(false);
    reference->render(surface.get());
  }
  auto expected = ReadSurfacePixels(surface.get());

  // Same list: render once, then pan and zoom without touching any layer.
  auto displayList = std::unique_ptr<DisplayList>();
  build(&displayList);
  displayList->render(surface.get());
  displayList->setZoomScale(1.5f);
  displayList->setContentOffset(-30.0f, -10.0f);
  displayList->render(surface.get());
  auto actual = ReadSurfacePixels(surface.get());
  ExpectMatchingRenders(expected, actual);
  context->flushAndSubmit();
})}

// Hiding a layer, removing it, or adding and dropping a background style all have to reach the
// footprints that the next capture culls with.
TGFX_TEST_PRIVATE(BackgroundBlurTest, FootprintsFollowVisibilityAndStyles){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 240, 240);
  ASSERT_TRUE(surface != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));

  auto block = ShapeLayer::Make();
  Path blockPath;
  blockPath.addRect(Rect::MakeWH(16, 16));
  block->setPath(blockPath);
  block->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
  block->setMatrix(Matrix::MakeTrans(60, 60));
  displayList->root()->addChild(block);

  auto blurred = ShapeLayer::Make();
  Path blurPath;
  blurPath.addRect(Rect::MakeWH(60, 60));
  blurred->setPath(blurPath);
  blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 60)));
  blurred->setMatrix(Matrix::MakeTrans(50, 50));
  blurred->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
  displayList->root()->addChild(blurred);

  auto captureRect = Rect::MakeWH(240.0f, 240.0f);
  displayList->render(surface.get());
  auto footprints = CollectBackgroundFootprints(*displayList, captureRect);
  ASSERT_EQ(footprints.size(), 1u);
  EXPECT_EQ(footprints[0], blurred->renderBounds);

  blurred->setVisible(false);
  displayList->render(surface.get());
  EXPECT_TRUE(CollectBackgroundFootprints(*displayList, captureRect).empty());

  blurred->setVisible(true);
  displayList->render(surface.get());
  EXPECT_EQ(CollectBackgroundFootprints(*displayList, captureRect).size(), 1u);

  blurred->setLayerStyles({});
  displayList->render(surface.get());
  EXPECT_TRUE(CollectBackgroundFootprints(*displayList, captureRect).empty());

  blurred->setLayerStyles({BackgroundBlurStyle::Make(3, 3)});
  displayList->render(surface.get());
  displayList->root()->removeChildAt(1);
  displayList->render(surface.get());
  EXPECT_TRUE(CollectBackgroundFootprints(*displayList, captureRect).empty());
  context->flushAndSubmit();
})}

// A perspective layer that samples no backdrop must not turn the culling off for the whole
// document.
TGFX_TEST_PRIVATE(BackgroundBlurTest,
                  PerspectiveLayerWithoutStylesKeepsTheRestCulled){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 240, 240);
  ASSERT_TRUE(surface != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);

  auto perspective = ShapeLayer::Make();
  Path cubePath;
  cubePath.addRect(Rect::MakeWH(60, 60));
  perspective->setPath(cubePath);
  perspective->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 120, 0, 255)));
  auto projection = Matrix3D::I();
  projection.setRowColumn(3, 2, -1.0f / 400.0f);
  auto matrix3D =
      Matrix3D::MakeTranslate(30, 30, 0) * projection * Matrix3D::MakeRotate({0, 1, 0}, 30);
  ASSERT_TRUE(matrix3D.asMatrix().hasPerspective());
  perspective->setMatrix3D(matrix3D);
  displayList->root()->addChild(perspective);

  auto blurred = ShapeLayer::Make();
  Path blurPath;
  blurPath.addRect(Rect::MakeWH(40, 40));
  blurred->setPath(blurPath);
  blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 80)));
  blurred->setMatrix(Matrix::MakeTrans(150, 150));
  blurred->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
  displayList->root()->addChild(blurred);

  displayList->render(surface.get());
  auto cullRects =
      ComputeCaptureCullRects(*displayList, {Rect::MakeWH(240.0f, 240.0f)}, Matrix::I());
  ASSERT_EQ(cullRects.size(), 1u);
  EXPECT_EQ(cullRects[0], SampledBounds(blurred->renderBounds));
  context->flushAndSubmit();
})}

// A 3D subtree is composited through the BSP, but its styles still sample only their own bounds, so
// the capture culls to those bounds instead of covering everything the subtree draws.
TGFX_TEST_PRIVATE(BackgroundBlurTest, ThreeDSubtreeCullsToItsStyles){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int SurfaceSize = 240;

  auto render = [&](bool cull) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    EXPECT_TRUE(surface != nullptr);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(RenderMode::Tiled);
    CaptureCullScope cullScope(cull);
    displayList->setBackgroundColor(Color::FromRGBA(20, 90, 180, 255));

    Path blockPath;
    blockPath.addRect(Rect::MakeWH(20, 20));
    for (auto offset : {Point::Make(30, 30), Point::Make(160, 160)}) {
      auto block = ShapeLayer::Make();
      block->setPath(blockPath);
      block->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 40, 40, 255)));
      block->setMatrix(Matrix::MakeTrans(offset.x, offset.y));
      displayList->root()->addChild(block);
    }

    auto group = Layer::Make();
    group->setPreserve3D(true);
    auto cube = ShapeLayer::Make();
    Path cubePath;
    cubePath.addRect(Rect::MakeWH(40, 40));
    cube->setPath(cubePath);
    cube->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 120, 0, 255)));
    cube->setMatrix(Matrix::MakeTrans(150, 20));
    group->addChild(cube);

    auto blurred3D = ShapeLayer::Make();
    Path blurPath;
    blurPath.addRect(Rect::MakeWH(40, 40));
    blurred3D->setPath(blurPath);
    blurred3D->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 80)));
    blurred3D->setMatrix(Matrix::MakeTrans(20, 20));
    blurred3D->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
    group->addChild(blurred3D);
    displayList->root()->addChild(group);

    auto blurred = ShapeLayer::Make();
    blurred->setPath(blurPath);
    blurred->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 80)));
    blurred->setMatrix(Matrix::MakeTrans(150, 150));
    blurred->setLayerStyles({BackgroundBlurStyle::Make(4, 4)});
    displayList->root()->addChild(blurred);

    displayList->render(surface.get());
    return std::make_pair(std::move(displayList), ReadSurfacePixels(surface.get()));
  };

  auto culledResult = render(true);
  auto unculledResult = render(false);
  EXPECT_GT(CountPixelsDifferentFrom(unculledResult.second, 0), 1000u);
  ExpectMatchingRenders(unculledResult.second, culledResult.second);

  auto& displayList = culledResult.first;
  auto cullRects =
      ComputeCaptureCullRects(*displayList, {Rect::MakeWH(240.0f, 240.0f)}, Matrix::I());
  ASSERT_EQ(cullRects.size(), 2u);
  auto blurred3D = displayList->root()->_children[2]->_children[1].get();
  auto blurred = displayList->root()->_children[3].get();
  EXPECT_EQ(cullRects[0], SampledBounds(blurred3D->renderBounds));
  EXPECT_EQ(cullRects[1], SampledBounds(blurred->renderBounds));
  context->flushAndSubmit();
})}

// A background blur under fully opaque content, its own fill and its children, is hidden by that
// content, so the layer stops depending on the background altogether.
TGFX_TEST_PRIVATE(BackgroundBlurTest, OpaqueContentHidesBackgroundBlur) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_TRUE(context != nullptr);
    auto surface = Surface::Make(context, 240, 200);
    DisplayList displayList;
    displayList.setBackgroundColor(Color::White());
    // Direct rendering draws every frame, so the subtree cache gets built once the tree is static.
    displayList.setRenderMode(RenderMode::Direct);
    displayList.setSubtreeCacheMaxSize(2048);
    Path stripes;
    for (int x = 0; x < 240; x += 6) {
      stripes.addRect(Rect::MakeXYWH(static_cast<float>(x), 0.0f, 3.0f, 200.0f));
    }
    auto stripeLayer = ShapeLayer::Make();
    stripeLayer->setPath(stripes);
    stripeLayer->setFillStyle(ShapeStyle::Make(Color::Black()));
    displayList.root()->addChild(stripeLayer);

    auto container = Layer::Make();
    container->setMatrix(Matrix::MakeTrans(20, 20));
    displayList.root()->addChild(container);
    auto card = SolidLayer::Make();
    card->setColor(Color::FromRGBA(30, 120, 220, 255));
    card->setWidth(160);
    card->setHeight(120);
    auto blur = BackgroundBlurStyle::Make(6, 6);
    blur->setExcludeChildEffects(true);
    card->setLayerStyles({blur});
    container->addChild(card);
    Path childPath;
    childPath.addRect(Rect::MakeXYWH(20, 20, 60, 40));
    auto child = ShapeLayer::Make();
    child->setPath(childPath);
    child->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 220, 0, 255)));
    card->addChild(child);
    for (int i = 0; i < 3; ++i) {
      // Keep the root dynamic so the container builds its own cache.
      displayList.root()->invalidateDescendents();
      displayList.render(surface.get());
    }
    EXPECT_FALSE(card->needsBackgroundStyleOutput(blur.get(), 1.0f));
    EXPECT_FALSE(card->hasBackgroundStyle(1.0f));
    EXPECT_FALSE(container->hasBackgroundStyle(1.0f));
    // Nothing samples the background, so the container caches like any other static subtree.
    EXPECT_TRUE(container->subtreeCache != nullptr);
    auto inside = surface->getColor(130, 110);
    EXPECT_NEAR(inside.red, 30.0f / 255.0f, 2.0f / 255.0f);
    EXPECT_NEAR(inside.blue, 220.0f / 255.0f, 2.0f / 255.0f);

    // Nothing samples the background, so the frame skips the capture pass entirely.
    EXPECT_TRUE(CaptureBackgrounds(displayList, surface.get(), {Rect::MakeWH(240, 200)},
                                   TestViewMatrix(displayList)) == nullptr);

    // A child that lets the backdrop through brings the blur back.
    child->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 220, 0, 200)));
    displayList.render(surface.get());
    EXPECT_TRUE(card->needsBackgroundStyleOutput(blur.get(), 1.0f));
    EXPECT_TRUE(container->hasBackgroundStyle(1.0f));
    EXPECT_TRUE(CaptureBackgrounds(displayList, surface.get(), {Rect::MakeWH(240, 200)},
                                   TestViewMatrix(displayList)) != nullptr);

    // So does a fill that is not fully opaque.
    child->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 220, 0, 255)));
    card->setColor(Color::FromRGBA(30, 120, 220, 252));
    displayList.render(surface.get());
    EXPECT_TRUE(card->needsBackgroundStyleOutput(blur.get(), 1.0f));
    EXPECT_TRUE(CaptureBackgrounds(displayList, surface.get(), {Rect::MakeWH(240, 200)},
                                   TestViewMatrix(displayList)) != nullptr);

    // Whichever source bucket the blur samples, the opaque fill still covers it.
    card->setColor(Color::FromRGBA(30, 120, 220, 255));
    displayList.render(surface.get());
    EXPECT_FALSE(card->needsBackgroundStyleOutput(blur.get(), 1.0f));
    blur->setExcludeChildEffects(false);
    EXPECT_FALSE(card->needsBackgroundStyleOutput(blur.get(), 1.0f));

    // A child effect can paint past the opaque fill, and the blur mask follows it there.
    child->setLayerStyles({DropShadowStyle::Make(0, 20, 0, 0, Color::FromRGBA(0, 0, 0, 128))});
    displayList.render(surface.get());
    EXPECT_TRUE(card->needsBackgroundStyleOutput(blur.get(), 1.0f));
    context->flushAndSubmit();
  });
}

// The subtree cache records its image at full alpha. A fade lowers the alpha that reaches the
// subtree and brings back a background style that opaque content used to hide, so that frame has to
// ignore the cache and draw the blur again.
TGFX_TEST_PRIVATE(BackgroundBlurTest, FadedBlurMatchesAnUncachedRender) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_TRUE(context != nullptr);
    DisplayList displayList;
    displayList.setRenderMode(RenderMode::Direct);
    displayList.setSubtreeCacheMaxSize(2048);
    Path stripes;
    for (int x = 0; x < 240; x += 6) {
      stripes.addRect(Rect::MakeXYWH(static_cast<float>(x), 0.0f, 3.0f, 200.0f));
    }
    auto stripeLayer = ShapeLayer::Make();
    stripeLayer->setPath(stripes);
    stripeLayer->setFillStyle(ShapeStyle::Make(Color::Black()));
    displayList.root()->addChild(stripeLayer);
    auto container = Layer::Make();
    container->setMatrix(Matrix::MakeTrans(20, 20));
    displayList.root()->addChild(container);
    auto card = SolidLayer::Make();
    card->setColor(Color::FromRGBA(30, 120, 220, 255));
    card->setWidth(160);
    card->setHeight(120);
    auto blur = BackgroundBlurStyle::Make(6, 6);
    blur->setExcludeChildEffects(true);
    card->setLayerStyles({blur});
    container->addChild(card);

    auto surface = Surface::Make(context, 240, 200);
    ASSERT_TRUE(surface != nullptr);
    for (int i = 0; i < 3; ++i) {
      // Keep the root dynamic so the container builds its own cache.
      displayList.root()->invalidateDescendents();
      displayList.render(surface.get());
    }
    EXPECT_TRUE(container->subtreeCache != nullptr);
    EXPECT_FALSE(container->hasBackgroundStyle(1.0f));

    // The opacity animation lowers the alpha that reaches the card, so the blur is visible again
    // even though the cached image was recorded without it.
    container->setAlpha(0.5f);
    displayList.render(surface.get());
    auto faded = ReadSurfacePixels(surface.get());
    // The control swaps the blur for a zero-radius style, so the layer bounds and the capture stay
    // the same while the blur disappears.
    card->setLayerStyles({BackgroundBlurStyle::Make(0, 0)});
    displayList.render(surface.get());
    EXPECT_GT(CountDifferentPixelsBeyond(faded, ReadSurfacePixels(surface.get()), 2), 100u);
    context->flushAndSubmit();
  });
}

// Layer::draw() hands the same alpha to the bounds update and to the capture pass, so a blur that
// opaque content hides at full alpha still shows up in a faded draw.
TGFX_TEST_PRIVATE(BackgroundBlurTest, PartialAlphaDrawKeepsTheBlur) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_TRUE(context != nullptr);
    DisplayList displayList;
    Path stripes;
    for (int x = 0; x < 240; x += 6) {
      stripes.addRect(Rect::MakeXYWH(static_cast<float>(x), 0.0f, 3.0f, 200.0f));
    }
    auto stripeLayer = ShapeLayer::Make();
    stripeLayer->setPath(stripes);
    stripeLayer->setFillStyle(ShapeStyle::Make(Color::Black()));
    displayList.root()->addChild(stripeLayer);
    auto card = SolidLayer::Make();
    card->setMatrix(Matrix::MakeTrans(20, 20));
    card->setColor(Color::FromRGBA(30, 120, 220, 255));
    card->setWidth(160);
    card->setHeight(120);
    auto blur = BackgroundBlurStyle::Make(6, 6);
    blur->setExcludeChildEffects(true);
    card->setLayerStyles({blur});
    displayList.root()->addChild(card);

    auto withStyle = Surface::Make(context, 240, 200);
    ASSERT_TRUE(withStyle != nullptr);
    displayList.root()->draw(withStyle->getCanvas(), 0.5f);
    auto styled = ReadSurfacePixels(withStyle.get());

    // The zero-radius style leaves the layer bounds unchanged while adding no blur of its own.
    card->setLayerStyles({BackgroundBlurStyle::Make(0, 0)});
    auto withoutBlur = Surface::Make(context, 240, 200);
    ASSERT_TRUE(withoutBlur != nullptr);
    displayList.root()->draw(withoutBlur->getCanvas(), 0.5f);
    EXPECT_GT(CountDifferentPixelsBeyond(styled, ReadSurfacePixels(withoutBlur.get()), 2), 100u);
    context->flushAndSubmit();
  });
}

// A layer whose effects reach into the captured area while its content lies outside it still has
// its background style dispatched by the capture, which records an empty entry for it instead of
// holding on to the capture surface.
TGFX_TEST_PRIVATE(BackgroundBlurTest, CaptureSkipsStyleOutsideItsSurface) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_TRUE(context != nullptr);
    auto surface = Surface::Make(context, 240, 200);
    DisplayList displayList;
    displayList.setBackgroundColor(Color::White());
    auto backdrop = ShapeLayer::Make();
    Path backdropPath = {};
    backdropPath.addRect(Rect::MakeXYWH(0, 0, 240, 100));
    backdrop->setPath(backdropPath);
    backdrop->setFillStyle(ShapeStyle::Make(Color::Black()));
    displayList.root()->addChild(backdrop);
    auto card = SolidLayer::Make();
    card->setColor(Color::FromRGBA(30, 120, 220, 128));
    card->setWidth(64);
    card->setHeight(64);
    card->setMatrix(Matrix::MakeTrans(600, 40));
    auto blur = BackgroundBlurStyle::Make(4, 4);
    card->setLayerStyles(
        {blur, DropShadowStyle::Make(-560, 0, 0, 0, Color::FromRGBA(0, 0, 0, 255))});
    displayList.root()->addChild(card);
    displayList.render(surface.get());

    auto capture = CaptureBackgrounds(displayList, surface.get(), {Rect::MakeWH(240, 200)},
                                      TestViewMatrix(displayList));
    ASSERT_TRUE(capture != nullptr);
    auto* map = capture->captures.front().snapshots.get();
    ASSERT_TRUE(map != nullptr);
    auto entries = map->snapshots.find(BackgroundSnapshotKey{card.get(), blur.get()});
    ASSERT_TRUE(entries != map->snapshots.end());
    ASSERT_EQ(entries->second.size(), 1u);
    EXPECT_TRUE(entries->second[0].image == nullptr);
    // The drop shadow lands inside the surface while the blurred card stays out of it.
    auto shadow = surface->getColor(60, 60);
    EXPECT_NEAR(shadow.red, 0.0f, 2.0f / 255.0f);
    auto outside = surface->getColor(60, 150);
    EXPECT_NEAR(outside.red, 1.0f, 2.0f / 255.0f);
    context->flushAndSubmit();
  });
}

TGFX_TEST(BackgroundBlurTest, PerspectiveBlurTiles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 1500, 1000);
  ASSERT_NE(surface, nullptr);
  const auto visible = Rect::MakeLTRB(256, 48, 1180, 970);
  surface->getCanvas()->clipRect(visible, false);

  DisplayList list;
  list.setBackgroundColor(Color::White());
  MakePerspectiveBlurScene(&list, MakeCheckerboardImage(1344, 496));
  list.setTileSize(128);
  list.setRenderMode(RenderMode::Direct);
  list.render(surface.get());
  auto direct = ReadSurfacePixels(surface.get());
  EXPECT_GT(CountPixelsDifferentFrom(direct, 0), 1000u);

  list.setRenderMode(RenderMode::Tiled);
  list.setTileUpdateMode(TileUpdateMode::Smooth);
  list.setZoomScale(1.0f);
  list.render(surface.get());
  list.setZoomScale(2.81f);
  for (int frame = 0; frame < 128 && list.hasContentChanged(); ++frame) {
    list.render(surface.get());
  }
  ASSERT_FALSE(list.hasContentChanged());
  auto tiled = ReadSurfacePixels(surface.get());
  // Metal may cross a few antialiasing/quantization boundaries between tile passes. The broken
  // perspective-density path differed on more than 16000 visible pixels.
  EXPECT_LT(CountDifferentPixelsBeyond(direct, tiled, 2), 5000u);
}

struct FragmentBlurRender {
  std::vector<uint8_t> pixels = {};
  PMColor anchor = {};
};

static Point FragmentBlurOffset(float scale) {
  constexpr Point Anchor = {200, 180};
  return Point::Make(Anchor.x / scale - Anchor.x + 40.0f, Anchor.y / scale - Anchor.y + 40.0f);
}

static FragmentBlurRender RenderFragmentBlur(Surface* surface, float zoom, bool tiled,
                                             const std::vector<float>& zoomSteps) {
  DisplayList list;
  list.setBackgroundColor(Color::FromRGBA(15, 20, 30, 255));
  MakeSplitFragmentBlurScene(&list);
  list.setRenderMode(tiled ? RenderMode::Tiled : RenderMode::Direct);
  if (tiled) {
    list.setTileUpdateMode(TileUpdateMode::Smooth);
    list.setTileSize(256);
    list.setMaxTileCount(1024);
    list.setMaxTilesRefinedPerFrame(2);
    list.setZoomScale(1.0f);
    list.setContentOffset(40.0f, 40.0f);
    list.render(surface);
    list.render(surface);
    for (auto step : zoomSteps) {
      if (step <= 1.0f || step > zoom + 0.001f) {
        continue;
      }
      auto offset = FragmentBlurOffset(step);
      list.setZoomScale(step);
      list.setContentOffset(offset.x, offset.y);
      for (int frame = 0; frame < 128 && (frame < 2 || list.hasContentChanged()); ++frame) {
        list.render(surface);
      }
    }
  } else {
    auto offset = FragmentBlurOffset(zoom);
    list.setZoomScale(zoom);
    list.setContentOffset(offset.x, offset.y);
    list.render(surface);
  }
  return {ReadSurfacePixels(surface), surface->getColor(200, 180)};
}

TGFX_TEST(BackgroundBlurTest, PerspectiveBlurFragmentBackdrop) {
  // The blur panel and its 3D siblings split across several BSP fragments. Tiled rendering must
  // pair each tile's fragments with their own captured backdrop rather than a fragment from another
  // tile.
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 800, 500);
  ASSERT_NE(surface, nullptr);

  const std::vector<float> zoomSteps = {1.0f, 1.25f, 1.5f, 3.16f};
  for (auto zoom : zoomSteps) {
    auto direct = RenderFragmentBlur(surface.get(), zoom, false, zoomSteps);
    auto tiled = RenderFragmentBlur(surface.get(), zoom, true, zoomSteps);
    auto different = CountDifferentPixelsBeyond(direct.pixels, tiled.pixels, 2);
    // The broken fragment pairing differs by 8k-11k pixels at 1.25x and above. Tile AA stays far
    // below that boundary.
    EXPECT_LT(different, 6000u) << "zoom=" << zoom;
    if (zoom == 1.5f) {
      EXPECT_NEAR(tiled.anchor.red, direct.anchor.red, 4.0f / 255.0f);
      EXPECT_NEAR(tiled.anchor.green, direct.anchor.green, 4.0f / 255.0f);
      EXPECT_NEAR(tiled.anchor.blue, direct.anchor.blue, 4.0f / 255.0f);
      EXPECT_GT(tiled.anchor.red, 0.5f);
    }
  }
}

static SplitFragmentBlurScene ConfigureFragmentSequenceScene(DisplayList* list, RenderMode mode) {
  list->setBackgroundColor(Color::FromRGBA(15, 20, 30, 255));
  auto scene = MakeSplitFragmentBlurScene(list);
  list->setRenderMode(mode);
  list->setTileUpdateMode(TileUpdateMode::Smooth);
  list->setTileSize(64);
  list->setMaxTileCount(1024);
  list->setMaxTilesRefinedPerFrame(8);
  list->setZoomScale(1.5f);
  list->setContentOffset(-26.6667f, -20.0f);
  return scene;
}

TGFX_TEST_PRIVATE(BackgroundBlurTest, FragmentSequenceStoresOncePerCapture) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    auto surface = Surface::Make(context, 800, 500);
    ASSERT_NE(surface, nullptr);

    DisplayList tiled;
    ConfigureFragmentSequenceScene(&tiled, RenderMode::Tiled);
    tiled.render(surface.get());
    auto tiledCache =
        CaptureBackgrounds(tiled, surface.get(), {Rect::MakeWH(800, 500)}, TestViewMatrix(tiled));
    ASSERT_NE(tiledCache, nullptr);
    ASSERT_EQ(tiledCache->captures.size(), 1u);
    EXPECT_EQ(tiledCache->captures.front().fragmentSequences.storeCount(), 1u);
    DrawRootLayer(tiled, surface.get(), Rect::MakeWH(800, 500), TestViewMatrix(tiled), true,
                  tiledCache.get());
    EXPECT_EQ(tiledCache->captures.front().fragmentSequences.storeCount(), 1u);
    EXPECT_GT(TiledStorage(&tiled)->tileCapacity(), 1);

    DisplayList direct;
    ConfigureFragmentSequenceScene(&direct, RenderMode::Direct);
    direct.render(surface.get());
    auto directCache =
        CaptureBackgrounds(direct, surface.get(), {Rect::MakeWH(800, 500)}, TestViewMatrix(direct));
    ASSERT_NE(directCache, nullptr);
    ASSERT_EQ(directCache->captures.size(), 1u);
    EXPECT_EQ(directCache->captures.front().fragmentSequences.storeCount(), 1u);
    DrawRootLayer(direct, surface.get(), Rect::MakeWH(800, 500), TestViewMatrix(direct), true,
                  directCache.get());
    EXPECT_EQ(directCache->captures.front().fragmentSequences.storeCount(), 1u);
  });
}

TGFX_TEST_PRIVATE(BackgroundBlurTest, FragmentSequenceIsUsedByConsumePass) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    auto captureSurface = Surface::Make(context, 800, 500);
    auto referenceSurface = Surface::Make(context, 800, 500);
    auto poisonedSurface = Surface::Make(context, 800, 500);
    ASSERT_NE(captureSurface, nullptr);
    ASSERT_NE(referenceSurface, nullptr);
    ASSERT_NE(poisonedSurface, nullptr);

    DisplayList list;
    auto scene = ConfigureFragmentSequenceScene(&list, RenderMode::Tiled);
    ASSERT_NE(scene.stage, nullptr);
    list.render(captureSurface.get());
    auto drawRect = Rect::MakeWH(800, 500);
    auto viewMatrix = TestViewMatrix(list);
    auto cache = CaptureBackgrounds(list, captureSurface.get(), {drawRect}, viewMatrix);
    ASSERT_NE(cache, nullptr);
    ASSERT_EQ(cache->captures.size(), 1u);
    auto* scaleCapture = cache->captureForScale(viewMatrix.getMaxScale());
    ASSERT_NE(scaleCapture, nullptr);
    auto* sequence =
        const_cast<FragmentSequence*>(scaleCapture->fragmentSequences.find(scene.stage.get()));
    ASSERT_NE(sequence, nullptr);

    DrawRootLayer(list, referenceSurface.get(), drawRect, viewMatrix, true, cache.get());
    sequence->baseOrigin.x += 1000.0f;
    DrawRootLayer(list, poisonedSurface.get(), drawRect, viewMatrix, true, cache.get());

    auto reference = ReadSurfacePixels(referenceSurface.get());
    auto poisoned = ReadSurfacePixels(poisonedSurface.get());
    EXPECT_GT(CountDifferentPixelsBeyond(reference, poisoned, 2), 1000u);
  });
}

TGFX_TEST_PRIVATE(BackgroundBlurTest, FragmentSequenceSkipsWithoutCapture) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    auto surface = Surface::Make(context, 800, 500);
    ASSERT_NE(surface, nullptr);

    DisplayList fallback;
    auto fallbackScene = ConfigureFragmentSequenceScene(&fallback, RenderMode::Tiled);
    ASSERT_NE(fallbackScene.panel, nullptr);
    fallbackScene.panel->setLayerStyles({});
    fallback.render(surface.get());
    EXPECT_EQ(CaptureBackgrounds(fallback, surface.get(), {Rect::MakeWH(800, 500)},
                                 TestViewMatrix(fallback)),
              nullptr);
  });
}

TGFX_TEST(BackgroundBlurTest, CrossPassCacheScaleLookup) {
  CrossPassCache cache;
  CrossPassCache::ScaleCapture first = {};
  first.rasterScale = 1.0f;
  first.snapshots = std::make_unique<BackgroundSnapshotMap>();
  auto* snapshotsPtr = first.snapshots.get();
  cache.appendCapture(std::move(first));
  CrossPassCache::ScaleCapture second = {};
  second.rasterScale = 2.0f;
  second.snapshots = std::make_unique<BackgroundSnapshotMap>();
  auto* snapshotsPtr2 = second.snapshots.get();
  cache.appendCapture(std::move(second));
  auto* firstCapture = cache.captureForScale(1.0f);
  auto* secondCapture = cache.captureForScale(2.0f);
  ASSERT_NE(firstCapture, nullptr);
  ASSERT_NE(secondCapture, nullptr);
  EXPECT_EQ(firstCapture->snapshots.get(), snapshotsPtr);
  EXPECT_EQ(secondCapture->snapshots.get(), snapshotsPtr2);
  EXPECT_NE(&firstCapture->fragmentSequences, &secondCapture->fragmentSequences);
}

TGFX_TEST_PRIVATE(BackgroundBlurTest, FragmentSequencesBelongToTheirCaptureScale) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    auto surface = Surface::Make(context, 800, 500);
    ASSERT_NE(surface, nullptr);

    DisplayList list;
    ConfigureFragmentSequenceScene(&list, RenderMode::Tiled);
    list.render(surface.get());
    auto cache = std::make_unique<CrossPassCache>();
    auto captureRect = Rect::MakeWH(800, 500);
    ASSERT_EQ(CaptureBackgroundsInto(list, surface.get(), {captureRect}, Matrix::MakeScale(1.0f),
                                     cache.get()),
              BackgroundCaptureResult::Captured);
    ASSERT_EQ(CaptureBackgroundsInto(list, surface.get(), {captureRect}, Matrix::MakeScale(1.25f),
                                     cache.get()),
              BackgroundCaptureResult::Captured);
    ASSERT_EQ(cache->captures.size(), 2u);
    EXPECT_EQ(cache->captures[0].fragmentSequences.storeCount(), 1u);
    EXPECT_EQ(cache->captures[1].fragmentSequences.storeCount(), 1u);
  });
}

TGFX_TEST_PRIVATE(BackgroundBlurTest, ConsumeDoesNotStoreFragmentSequence) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    auto surface = Surface::Make(context, 800, 500);
    ASSERT_NE(surface, nullptr);

    DisplayList list;
    auto scene = ConfigureFragmentSequenceScene(&list, RenderMode::Direct);
    ASSERT_NE(scene.panel, nullptr);
    list.render(surface.get());
    scene.panel->setLayerStyles({});

    CrossPassCache cache;
    CrossPassCache::ScaleCapture scaleCapture = {};
    scaleCapture.rasterScale = 1.0f;
    scaleCapture.snapshots = std::make_unique<BackgroundSnapshotMap>();
    cache.appendCapture(std::move(scaleCapture));
    auto* capture = cache.captureForScale(1.0f);
    ASSERT_NE(capture, nullptr);
    ASSERT_EQ(capture->fragmentSequences.storeCount(), 0u);
    DrawRootLayer(list, surface.get(), Rect::MakeWH(200, 500), Matrix::I(), true, &cache);
    DrawRootLayer(list, surface.get(), Rect::MakeXYWH(200, 0, 200, 500), Matrix::I(), true, &cache);
    EXPECT_EQ(capture->fragmentSequences.storeCount(), 0u);
  });
}

TGFX_TEST_PRIVATE(BackgroundBlurTest, SnapshotKeyCountsFragmentsPerStyle) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    auto surface = Surface::Make(context, 800, 500);
    ASSERT_NE(surface, nullptr);

    DisplayList list;
    auto firstScene = ConfigureFragmentSequenceScene(&list, RenderMode::Tiled);
    auto secondScene = MakeSplitFragmentBlurScene(&list);
    list.render(surface.get());

    auto capture =
        CaptureBackgrounds(list, surface.get(), {Rect::MakeWH(800, 500)}, TestViewMatrix(list));
    ASSERT_NE(capture, nullptr);
    auto* map = capture->captures.front().snapshots.get();
    ASSERT_NE(map, nullptr);
    // The I06 stage, tilted rectangle and panel produce three BSP fragments.
    constexpr size_t ExpectedFragmentCount = 3;
    const SplitFragmentBlurScene* scenes[] = {&firstScene, &secondScene};
    for (auto* scene : scenes) {
      auto& panel = scene->panel;
      ASSERT_NE(panel, nullptr);
      ASSERT_FALSE(panel->layerStyles().empty());

      BackgroundSnapshotKey aggregateKey{panel.get(), panel->layerStyles().front().get()};
      ASSERT_TRUE(map->snapshotDispatchCounts.find(aggregateKey) !=
                  map->snapshotDispatchCounts.end());
      EXPECT_EQ(map->snapshotDispatchCounts[aggregateKey], ExpectedFragmentCount);
      size_t fragmentKeys = 0;
      for (const auto& snapshot : map->snapshots) {
        if (snapshot.first.layer == panel.get() &&
            snapshot.first.style == panel->layerStyles().front().get() &&
            snapshot.first.fragmentIndex != 0) {
          ++fragmentKeys;
        }
      }
      EXPECT_EQ(fragmentKeys, ExpectedFragmentCount);
    }
  });
}

TGFX_TEST(BackgroundBlurTest, FragmentSequenceSurvivesDownsampledCapture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 2048, 256);
  ASSERT_NE(surface, nullptr);

  auto source = BackgroundSource::Make(context, Rect::MakeWH(2048, 256), 0, 0, Matrix::I(),
                                       surface->colorSpace());
  ASSERT_NE(source, nullptr);
  EXPECT_LT(source->surfaceScale(), 1.0f);

  const std::vector<float> zoomSteps = {1.0f};
  auto direct = RenderFragmentBlur(surface.get(), 1.0f, false, zoomSteps);
  auto tiled = RenderFragmentBlur(surface.get(), 1.0f, true, zoomSteps);
  EXPECT_GT(CountPixelsDifferentFrom(direct.pixels, 0), 1000u);
  EXPECT_LT(CountDifferentPixelsBeyond(direct.pixels, tiled.pixels, 2), 6000u);
}

TGFX_TEST_PRIVATE(BackgroundBlurTest, FragmentSequenceReuseMatchesRebuild) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    auto referenceSurface = Surface::Make(context, 800, 500);
    auto cachedSurface = Surface::Make(context, 800, 500);
    ASSERT_NE(referenceSurface, nullptr);
    ASSERT_NE(cachedSurface, nullptr);

    DisplayList referenceList;
    auto referenceScene = ConfigureFragmentSequenceScene(&referenceList, RenderMode::Direct);
    auto drawRect = Rect::MakeXYWH(50, 30, 650, 420);
    auto drawView = Matrix::MakeScale(1.5f);
    drawView.postTranslate(-10.0f, 20.0f);
    referenceList.render(referenceSurface.get());
    ASSERT_NE(referenceScene.panel, nullptr);
    referenceScene.panel->setLayerStyles({});
    referenceList.render(referenceSurface.get());
    DrawRootLayer(referenceList, referenceSurface.get(), drawRect, drawView, true, nullptr);

    DisplayList cachedList;
    auto cachedScene = ConfigureFragmentSequenceScene(&cachedList, RenderMode::Direct);
    ASSERT_NE(cachedScene.panel, nullptr);
    auto captureRect = Rect::MakeWH(800, 500);
    auto captureView = Matrix::MakeScale(1.5f);
    captureView.postTranslate(30.0f, -20.0f);
    cachedList.render(cachedSurface.get());
    auto cache = CaptureBackgrounds(cachedList, cachedSurface.get(), {captureRect}, captureView);
    ASSERT_NE(cache, nullptr);
    auto* scaleCapture = cache->captureForScale(captureView.getMaxScale());
    ASSERT_NE(scaleCapture, nullptr);
    EXPECT_EQ(scaleCapture->fragmentSequences.storeCount(), 1u);
    cachedScene.panel->setLayerStyles({});
    DrawRootLayer(cachedList, cachedSurface.get(), drawRect, drawView, true, cache.get());
    EXPECT_EQ(scaleCapture->fragmentSequences.storeCount(), 1u);

    auto rebuilt = ReadSurfacePixels(referenceSurface.get());
    auto cached = ReadSurfacePixels(cachedSurface.get());
    EXPECT_GT(CountPixelsDifferentFrom(rebuilt, 0), 1000u);
    // SwiftShader rounds transformed AA edges by up to four levels. Keep the count limit so a
    // systematic content shift still fails.
    EXPECT_LT(CountDifferentPixelsBeyond(rebuilt, cached, 4), 100u);
  });
}

TGFX_TEST_PRIVATE(BackgroundBlurTest, LayerDrawUsesPassAlphaFor3DSubtree) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    auto surface = Surface::Make(context, 220, 180);
    ASSERT_NE(surface, nullptr);
    surface->getCanvas()->clear(Color::White());

    DisplayList list;
    auto parent = Layer::Make();
    parent->setAlpha(0.5f);
    list.root()->addChild(parent);

    auto stage = Layer::Make();
    stage->setPreserve3D(true);
    parent->addChild(stage);

    auto red = SolidLayer::Make();
    red->setColor(Color::Red());
    red->setWidth(100);
    red->setHeight(100);
    stage->addChild(red);

    auto blur = SolidLayer::Make();
    blur->setColor(Color::Transparent());
    blur->setWidth(20);
    blur->setHeight(20);
    blur->setMatrix(Matrix::MakeTrans(130, 30));
    blur->setLayerStyles({BackgroundBlurStyle::Make(2, 2)});
    stage->addChild(blur);

    stage->draw(surface->getCanvas(), 1.0f);
    auto center = surface->getColor(50, 50);
    EXPECT_NEAR(center.red, 1.0f, 2.0f / 255.0f);
    EXPECT_NEAR(center.green, 0.0f, 2.0f / 255.0f);
    EXPECT_NEAR(center.blue, 0.0f, 2.0f / 255.0f);
  });
}

TGFX_TEST(BackgroundBlurTest, LayerDrawUsesSplitFragmentCapture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto referenceSurface = Surface::Make(context, 800, 500);
  auto drawSurface = Surface::Make(context, 800, 500);
  ASSERT_NE(referenceSurface, nullptr);
  ASSERT_NE(drawSurface, nullptr);

  DisplayList referenceList;
  auto scene = MakeSplitFragmentBlurScene(&referenceList);
  ASSERT_NE(scene.stage, nullptr);
  referenceList.setRenderMode(RenderMode::Direct);
  referenceList.render(referenceSurface.get());

  drawSurface->getCanvas()->clear();
  scene.stage->draw(drawSurface->getCanvas(), 1.0f, BlendMode::SrcOver, referenceList.root());

  auto reference = ReadSurfacePixels(referenceSurface.get());
  auto drawn = ReadSurfacePixels(drawSurface.get());
  EXPECT_GT(CountPixelsDifferentFrom(reference, 0), 1000u);
  EXPECT_LT(CountDifferentPixelsBeyond(reference, drawn, 2), 100u);

  // Default-target drawing composites in the original 3D context, then maps the projected result
  // back to the stage's local space.
  Matrix3D stageInverse = {};
  ASSERT_TRUE(scene.stage->matrix3D().invert(&stageInverse));
  referenceSurface->getCanvas()->clear();
  referenceSurface->getCanvas()->setMatrix(stageInverse.asMatrix());
  referenceList.root()->draw(referenceSurface->getCanvas());
  drawSurface->getCanvas()->clear();
  scene.stage->draw(drawSurface->getCanvas(), 1.0f);

  reference = ReadSurfacePixels(referenceSurface.get());
  drawn = ReadSurfacePixels(drawSurface.get());
  EXPECT_GT(CountPixelsDifferentFrom(reference, 0), 1000u);
  EXPECT_LT(CountDifferentPixelsBeyond(reference, drawn, 2), 100u);
}

}  // namespace tgfx
