#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string>
#include <vector>
#include "core/HairlineTriangulator.h"
#include "core/shapes/PathShape.h"
#include "core/utils/BlockAllocator.h"
#include "core/utils/PathUtils.h"
#include "core/utils/StrokeUtils.h"
#include "gpu/AAType.h"
#include "gpu/GlobalCache.h"
#include "gpu/ProxyProvider.h"
#include "gpu/processors/HairlineLineGeometryProcessor.h"
#include "gpu/processors/HairlineQuadGeometryProcessor.h"
#include "gpu/resources/ResourceKey.h"
#include "gtest/gtest.h"
#include "tgfx/core/Bitmap.h"
#include "tgfx/core/BytesKey.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/CustomTypeface.h"
#include "tgfx/core/Font.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/RSXform.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/RenderFlags.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/core/TextBlob.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/ShapeStyle.h"
#include "tgfx/layers/VectorLayer.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/ShapePath.h"
#include "tgfx/layers/vectors/SolidColor.h"
#include "tgfx/layers/vectors/StrokeStyle.h"
#include "tgfx/layers/vectors/Text.h"
#include "tgfx/layers/vectors/VectorGroup.h"
#include "tgfx/svg/SVGPathParser.h"
#include "utils/TestUtils.h"

namespace tgfx {
TGFX_TEST(StrokeTest, DrawPathByHairlinePaint) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();

  Paint paint;
  paint.setAntiAlias(true);
  paint.setColor(Color::FromRGBA(255, 0, 0, 255));
  paint.setStyle(PaintStyle::Stroke);
  paint.setStroke(Stroke(0.0f));

  EXPECT_TRUE(IsHairlineStroke(*paint.getStroke()));

  auto path = Path();
  path.addRoundRect(Rect::MakeXYWH(-12.5f, -12.5f, 25.f, 25.f), 5, 5);
  canvas->translate(100, 100);
  canvas->drawPath(path, paint);
  canvas->scale(2.f, 2.f);
  canvas->drawPath(path, paint);
  canvas->scale(2.f, 2.f);
  canvas->drawPath(path, paint);
  canvas->scale(1.9f, 1.9f);
  canvas->drawPath(path, paint);

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/DrawPathByHairlinePaint"));
}

TGFX_TEST(StrokeTest, DrawShapeByHairlinePaint) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();

  Paint paint;
  paint.setAntiAlias(true);
  paint.setColor(Color::FromRGBA(255, 0, 0, 255));
  paint.setStyle(PaintStyle::Stroke);
  paint.setStroke(Stroke(0.0f));

  auto path = Path();
  path.addRoundRect(Rect::MakeXYWH(-12.5f, -12.5f, 25.f, 25.f), 5, 5);
  auto shape = Shape::MakeFrom(path);

  canvas->translate(100, 100);
  canvas->drawShape(shape, paint);
  canvas->scale(2.f, 2.f);
  canvas->drawShape(shape, paint);

  canvas->scale(3.f, 3.f);
  Stroke thickStroke(5.f);
  auto thickStrokeShape = Shape::ApplyStroke(shape, &thickStroke);
  canvas->drawShape(thickStrokeShape, paint);

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/DrawShapeByHairlinePaint"));
}

TGFX_TEST(StrokeTest, HairlineLayer) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->clear();

  Path path1 = {};
  path1.addRect(-10, -10, 10, 10);
  auto shapeLayer1 = ShapeLayer::Make();
  shapeLayer1->setPath(path1);
  auto strokeStyle = ShapeStyle::Make(Color::Red());
  shapeLayer1->setLineWidth(0.0f);
  shapeLayer1->setStrokeStyle(strokeStyle);
  shapeLayer1->setLineDashAdaptive(true);
  shapeLayer1->setLineDashPattern({2.f, 2.f});
  shapeLayer1->setLineDashPhase(2);
  auto matrix = Matrix::MakeTrans(100, 100);
  matrix.preScale(5, 5);
  shapeLayer1->setMatrix(matrix);

  Path path2 = {};
  path2.addRect(-80, -80, 80, 80);
  auto shapeLayer2 = ShapeLayer::Make();
  auto shape = Shape::MakeFrom(path2);
  shape = Shape::ApplyEffect(shape, PathEffect::MakeCorner(20));
  shapeLayer2->setShape(shape);
  shapeLayer2->setLineWidth(0.0f);
  shapeLayer2->setStrokeStyle(strokeStyle);
  shapeLayer2->setMatrix(Matrix::MakeTrans(100, 100));

  DisplayList displayList;
  displayList.root()->addChild(shapeLayer1);
  displayList.root()->addChild(shapeLayer2);
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineLayer"));
}

TGFX_TEST(StrokeTest, ZoomUpTinyStrokeShape) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 200);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();

  canvas->clear(Color::Black());
  Paint paint;
  paint.setColor(Color::FromRGBA(255, 255, 0));
  {
    Path path;
    path.addRoundRect(Rect::MakeXYWH(-2, -2, 4, 4), 2, 2);
    auto shape = Shape::MakeFrom(path);
    auto stroke = Stroke(1.f);
    shape = Shape::ApplyStroke(shape, &stroke);
    shape = Shape::ApplyMatrix(shape, Matrix::MakeScale(20, 20));

    canvas->translate(100, 100);
    canvas->drawShape(shape, paint);
  }
  {
    Path path;
    path.addRoundRect(Rect::MakeXYWH(-2, -2, 4, 4), 2, 2);
    auto shape = Shape::MakeFrom(path);
    shape = Shape::ApplyMatrix(shape, Matrix::MakeScale(20, 20));
    auto stroke = Stroke(20.f);
    shape = Shape::ApplyStroke(shape, &stroke);

    canvas->translate(200, 0);
    canvas->drawShape(shape, paint);
  }

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/ZoomUpTinyStrokeShape"));
}

TGFX_TEST(StrokeTest, ScaledRectStrokeWidth) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 395, 265);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  Paint paint;
  paint.setAntiAlias(true);
  paint.setColor(Color::Black());
  paint.setStyle(PaintStyle::Stroke);
  paint.setStrokeWidth(1.0f);
  // At 142% all four edges land on pixel boundaries. At 63% only the right edge lands
  // on a pixel center (250 * 0.63 = 157.5), so the same rect exposes the width difference.
  auto rect = Rect::MakeWH(250, 100);
  auto drawRect = [&](float scale, float y) {
    canvas->save();
    canvas->translate(20, y);
    canvas->scale(scale, scale);
    canvas->drawRect(rect, paint);
    auto bounds = canvas->getMatrix().mapRect(rect);
    canvas->restore();
    return bounds;
  };
  auto zoomedIn = drawRect(1.42f, 20);
  auto zoomedOut = drawRect(0.63f, 182);

  Bitmap bitmap(surface->width(), surface->height(), false, false);
  Pixmap pixels(bitmap);
  ASSERT_TRUE(surface->readPixels(pixels.info(), pixels.writablePixels()));
  // Count covered pixels across each edge at its midpoint, away from the corner joins.
  auto edgeWidth = [&](float x, float y, int dx, int dy) {
    int width = 0;
    for (int i = -2; i <= 2; ++i) {
      auto color = pixels.getColor(static_cast<int>(x) + i * dx, static_cast<int>(y) + i * dy);
      if (color.red < 0.99f) {
        ++width;
      }
    }
    return width;
  };
  for (const auto& bounds : {zoomedIn, zoomedOut}) {
    auto left = edgeWidth(bounds.left, bounds.centerY(), 1, 0);
    auto right = edgeWidth(bounds.right, bounds.centerY(), 1, 0);
    auto top = edgeWidth(bounds.centerX(), bounds.top, 0, 1);
    auto bottom = edgeWidth(bounds.centerX(), bounds.bottom, 0, 1);
    SCOPED_TRACE(::testing::Message()
                 << "scale=" << bounds.width() / rect.width() << ", left=" << left
                 << ", right=" << right << ", top=" << top << ", bottom=" << bottom);
    EXPECT_GT(left, 0);
    EXPECT_EQ(left, right);
    EXPECT_EQ(left, top);
    EXPECT_EQ(left, bottom);
  }
  if (::testing::Test::HasFailure()) {
    SaveImage(pixels, "StrokeTest/ScaledRectStrokeWidth");
  }
}

static std::shared_ptr<Shape> MakeStrokeTestShape(const Path& path, bool cached) {
  // An empty key propagates through the stroke and matrix wrappers. Both layers can still
  // share a Shape without sharing the GPU geometry or mask generated from it.
  class UncachedPathShape final : public PathShape {
   public:
    using PathShape::PathShape;

   protected:
    UniqueKey getUniqueKey() const override {
      return {};
    }
  };
  return cached ? Shape::MakeFrom(path) : std::make_shared<UncachedPathShape>(path);
}

static std::shared_ptr<ShapeLayer> AddStrokeFrame(DisplayList* displayList, Point position,
                                                  const Rect& bounds) {
  Path path;
  path.addRect(bounds);
  auto frame = ShapeLayer::Make();
  frame->setPath(path);
  frame->setPosition(position);
  frame->setFillStyle(ShapeStyle::Make(Color::White()));
  displayList->root()->addChild(frame);
  displayList->setBackgroundColor(Color::FromRGBA(30, 30, 30));
  return frame;
}

static std::shared_ptr<ShapeLayer> AddInsideStroke(const std::shared_ptr<ShapeLayer>& frame,
                                                   const std::shared_ptr<Shape>& shape,
                                                   Point position) {
  auto rect = ShapeLayer::Make();
  rect->setShape(shape);
  rect->setPosition(position);
  rect->setFillStyle(ShapeStyle::Make(Color::FromRGBA(228, 228, 228)));
  rect->setStrokeStyle(ShapeStyle::Make(Color::FromRGBA(255, 45, 45)));
  rect->setLineWidth(1.0f);
  rect->setStrokeAlign(StrokeAlign::Inside);
  frame->addChild(rect);
  return rect;
}

using StrokeWidths = std::array<float, 4>;
static constexpr int ScanRadius = 3;
static constexpr float StrokeContrast = 255 - 45;

static StrokeWidths MeasureInsideStroke(const Pixmap& pixels, const Rect& bounds,
                                        const std::string& key) {
  // Only the stroke contributes to R - G on neutral colors. Integrate across each edge
  // in device pixels and average three scans near its midpoint, including the curved ends.
  auto measure = [&](float x, float y, int dx, int dy) {
    float sum = 0;
    for (int j = -1; j <= 1; ++j) {
      for (int i = -ScanRadius; i <= ScanRadius; ++i) {
        auto color = pixels.getColor(static_cast<int>(x) + i * dx + j * dy,
                                     static_cast<int>(y) + i * dy + j * dx);
        sum += color.red - color.green;
      }
    }
    return sum / (3 * StrokeContrast / 255.f);
  };
  StrokeWidths widths = {
      measure(bounds.left, bounds.centerY(), 1, 0), measure(bounds.right, bounds.centerY(), 1, 0),
      measure(bounds.centerX(), bounds.top, 0, 1), measure(bounds.centerX(), bounds.bottom, 0, 1)};
  ::testing::Message values;
  values << "L/R/T/B=" << widths[0] << "/" << widths[1] << "/" << widths[2] << "/" << widths[3];
  ::testing::Test::RecordProperty(key, values.GetString());
  return widths;
}

static void CheckInsideStroke(const StrokeWidths& actual, const StrokeWidths& reference) {
  // Allow one 8-bit step per channel of R - G at each of the seven samples per scan.
  constexpr float Tolerance = (2 * ScanRadius + 1) * 2.f / StrokeContrast;
  float maxDifference = 0;
  for (size_t i = 0; i < reference.size(); ++i) {
    EXPECT_GT(reference[i], 0.f);
    maxDifference = std::max(maxDifference, std::abs(actual[i] - reference[i]));
  }
  EXPECT_LE(maxDifference, Tolerance)
      << "L/R/T/B in device pixels: actual " << ::testing::PrintToString(actual) << ", reference "
      << ::testing::PrintToString(reference);
}

TGFX_TEST(StrokeTest, SharedRoundRectInsideStroke) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr float Scale = 1.282f;
  const Point positions[] = {{20, 30}, {120, 90}};
  StrokeWidths reference[2] = {};
  for (bool moved : {false, true}) {
    for (bool cached : {false, true}) {
      auto surface = Surface::Make(context, 272, 208);
      ASSERT_NE(surface, nullptr);
      DisplayList displayList;
      displayList.setRenderMode(RenderMode::Tiled);
      displayList.setTileUpdateMode(TileUpdateMode::Smooth);
      displayList.setMaxTileCount(1024);
      displayList.setMaxTilesRefinedPerFrame(2);
      displayList.setSubtreeCacheMaxSize(0);
      displayList.setZoomScale(Scale);
      ASSERT_FLOAT_EQ(displayList.zoomScale(), Scale);
      // Keep the document coordinates and tile boundaries. Only crop the viewport.
      displayList.setContentOffset(8, -742);
      auto frame = AddStrokeFrame(&displayList, {0, 585}, Rect::MakeWH(200, 150));
      Path path;
      path.addRoundRect(Rect::MakeWH(66, 30), 30, 30);
      auto shape = MakeStrokeTestShape(path, cached);
      auto first = AddInsideStroke(frame, shape, moved ? Point::Make(34, 32) : positions[0]);
      auto render = [&]() {
        int passes = 0;
        do {
          displayList.render(surface.get());
          ASSERT_TRUE(context->flushAndSubmit());
          ASSERT_LT(++passes, 100);
        } while (displayList.hasContentChanged());
      };
      if (moved) {
        // A synthetic previous position changes the fractional device Y by 0.564 px.
        // Add the second layer only afterwards so it cannot reuse previously drawn pixels.
        ASSERT_NO_FATAL_FAILURE(render());
        first->setPosition(positions[0]);
      }
      AddInsideStroke(frame, shape, positions[1]);
      ASSERT_NO_FATAL_FAILURE(render());

      Bitmap bitmap(surface->width(), surface->height(), false, false);
      Pixmap pixels(bitmap);
      ASSERT_TRUE(surface->readPixels(pixels.info(), pixels.writablePixels()));
      auto key = std::string(moved ? "moved_" : "initial_") + (cached ? "cached" : "uncached");
      SCOPED_TRACE(key);
      SaveImage(pixels, "StrokeTest/SharedRoundRectInsideStroke_" + key);
      for (size_t i = 0; i < std::size(positions); ++i) {
        auto origin = frame->localToGlobal(positions[i]) * Scale + displayList.contentOffset();
        auto bounds = Rect::MakeXYWH(origin.x, origin.y, 66 * Scale, 30 * Scale);
        auto widths = MeasureInsideStroke(pixels, bounds, key + std::to_string(i));
        SCOPED_TRACE(::testing::Message() << "rect at " << positions[i].x << "," << positions[i].y);
        // Use the same uncached first draw as the reference for both histories.
        if (!moved && !cached) {
          reference[i] = widths;
        } else {
          CheckInsideStroke(widths, reference[i]);
        }
      }
    }
  }
}

TGFX_TEST(StrokeTest, TranslatedRectInsideStroke) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr int Size = 192;
  const Point target = {17, 35};
  auto render = [&](bool move, bool cached, const std::string& key, StrokeWidths* widths) {
    auto surface = Surface::Make(context, Size, Size);
    ASSERT_NE(surface, nullptr);
    DisplayList displayList;
    auto frame = AddStrokeFrame(&displayList, {-1269, 503}, Rect::MakeWH(100, 100));
    Path path;
    path.addRect(Rect::MakeWH(66, 30));
    auto shape = MakeStrokeTestShape(path, cached);
    auto rect = AddInsideStroke(frame, shape, move ? Point::Make(14, 45) : target);
    displayList.setZoomScale(0.44f * 2);
    auto scale = displayList.zoomScale();
    auto center = frame->localToGlobal({50, 50}) * scale;
    displayList.setContentOffset(Size / 2 - center.x, Size / 2 - center.y);
    if (move) {
      // Keep the same display list, layer and shape across the two frames.
      displayList.render(surface.get());
      ASSERT_TRUE(context->flushAndSubmit());
      rect->setPosition(target);
    }
    displayList.render(surface.get());
    Bitmap bitmap(Size, Size, false, false);
    Pixmap pixels(bitmap);
    ASSERT_TRUE(surface->readPixels(pixels.info(), pixels.writablePixels()));
    SaveImage(pixels, "StrokeTest/TranslatedRectInsideStroke_" + key);
    auto origin = frame->localToGlobal(target) * scale + displayList.contentOffset();
    auto bounds = Rect::MakeXYWH(origin.x, origin.y, 66 * scale, 30 * scale);
    *widths = MeasureInsideStroke(pixels, bounds, key);
  };
  StrokeWidths initial, moved, uncached;
  ASSERT_NO_FATAL_FAILURE(render(false, true, "initial", &initial));
  ASSERT_NO_FATAL_FAILURE(render(true, false, "moved_uncached", &uncached));
  ASSERT_NO_FATAL_FAILURE(render(true, true, "moved_cached", &moved));
  {
    SCOPED_TRACE("moved without shape cache");
    CheckInsideStroke(uncached, initial);
  }
  SCOPED_TRACE("moved with shape cache");
  CheckInsideStroke(moved, initial);
}

TGFX_TEST(StrokeTest, ExtremelyThinStrokePath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::Black());

  auto path = SVGPathParser::FromSVGString(
      "M1690.5,699.5C1690.5,1113.7136,1164.2136,1449.5,750,1449.5C335.78641,1449.5,0,1113.7136,0,"
      "699.5C0,285.28641,335.78641,0,750,0C1164.2136,0,1690.5,285.28641,1690."
      "5,699.5Z");
  Paint paint;
  paint.setStyle(PaintStyle::Stroke);
  paint.setStrokeWidth(1.f);
  paint.setColor(Color::FromRGBA(255, 255, 0, 255));

  canvas->scale(0.2f, 0.2f);
  canvas->drawPath(*path, paint);
  canvas->scale(0.5f, 0.5f);
  canvas->drawPath(*path, paint);
  canvas->scale(0.5f, 0.5f);
  canvas->drawPath(*path, paint);

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/ExtremelyThinStrokePath"));
}

TGFX_TEST(StrokeTest, ExtremelyThinStrokePathIdentityMatrix) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 800, 400);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::Black());

  Path path;
  path.addOval(Rect::MakeXYWH(50, 50, 300, 300));

  Paint paint;
  paint.setStyle(PaintStyle::Stroke);
  paint.setStrokeWidth(0.5f);
  paint.setColor(Color::FromRGBA(255, 255, 0, 255));

  canvas->drawPath(path, paint);
  canvas->translate(400, 0);
  canvas->drawPath(path, paint);

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/ExtremelyThinStrokePathIdentityMatrix"));
}

TGFX_TEST(StrokeTest, ExtremelyThinStrokeLayer) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->clear();

  Path path2 = {};
  path2.addRect(-200, -200, 200, 200);
  auto shapeLayer = ShapeLayer::Make();
  auto shape = Shape::MakeFrom(path2);
  shape = Shape::ApplyEffect(shape, PathEffect::MakeCorner(50));
  shapeLayer->setShape(shape);
  shapeLayer->setLineWidth(1.0f);
  auto strokeStyle = ShapeStyle::Make(Color::Red());
  shapeLayer->setStrokeStyle(strokeStyle);
  auto matrix = Matrix::MakeTrans(100, 100);
  matrix.preScale(0.4f, 0.4f);
  shapeLayer->setMatrix(matrix);

  DisplayList displayList;
  displayList.root()->addChild(shapeLayer);
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/ExtremelyThinStrokeLayer"));
}

TGFX_TEST_PRIVATE(StrokeTest, HairlineUniqueKey) {
  Stroke hairlineStroke1(0.f);
  hairlineStroke1.cap = LineCap::Round;
  hairlineStroke1.join = LineJoin::Miter;

  Stroke hairlineStroke2(0.f);
  hairlineStroke2.cap = LineCap::Butt;
  hairlineStroke2.join = LineJoin::Round;

  auto path = Path();
  path.addRoundRect(Rect::MakeXYWH(-12.5f, -12.5f, 25.f, 25.f), 5, 5);

  auto shape = Shape::MakeFrom(path);
  auto strokeShape1 = Shape::ApplyStroke(shape, &hairlineStroke1);
  auto strokeShape2 = Shape::ApplyStroke(shape, &hairlineStroke2);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(strokeShape1->getUniqueKey(), strokeShape2->getUniqueKey());)

  hairlineStroke1.width = 1.f;
  hairlineStroke2.width = 1.f;

  auto normalStrokeShape1 = Shape::ApplyStroke(shape, &hairlineStroke1);
  auto normalStrokeShape2 = Shape::ApplyStroke(shape, &hairlineStroke2);
  TGFX_PRIVATE_ACCESS(
      EXPECT_NE(normalStrokeShape1->getUniqueKey(), normalStrokeShape2->getUniqueKey());)
}

TGFX_TEST(StrokeTest, LineRenderAsHairline) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->clear();

  tgfx::Paint paint1;
  paint1.setColor(tgfx::Color::White());
  paint1.setStyle(tgfx::PaintStyle::Stroke);
  paint1.setStrokeWidth(0.0f);

  canvas->drawLine(50, 20, 150, 20, paint1);   // horizontal line
  canvas->drawLine(50, 40, 150, 140, paint1);  // 45 degree line
  canvas->drawLine(50, 60, 50, 160, paint1);   // vertical line

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/LineRenderAsHairline"));
}

TGFX_TEST(StrokeTest, SquareCapDashStrokeAsSolidStroke) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->clear();

  Path path1 = {};
  path1.addRect(-70, -70, 70, 70);
  auto shapeLayer1 = ShapeLayer::Make();
  shapeLayer1->setPath(path1);
  auto strokeStyle = ShapeStyle::Make(Color::Red());
  shapeLayer1->setLineWidth(2.0f);
  shapeLayer1->setStrokeStyle(strokeStyle);
  shapeLayer1->setLineDashAdaptive(true);
  shapeLayer1->setLineDashPattern({2.f, 2.f});
  shapeLayer1->setLineCap(LineCap::Square);
  auto matrix = Matrix::MakeTrans(100, 100);
  shapeLayer1->setMatrix(matrix);

  TGFX_PRIVATE_ACCESS(auto simplifiedDashes1 = SimplifyLineDashPattern(
                          shapeLayer1->_lineDashPattern, shapeLayer1->stroke);
                      EXPECT_EQ(simplifiedDashes1.size(), 0u));

  Path path2 = {};
  path2.addRect(-90, -90, 90, 90);
  auto shapeLayer2 = ShapeLayer::Make();
  auto shape = Shape::MakeFrom(path2);
  shape = Shape::ApplyEffect(shape, PathEffect::MakeCorner(20));
  shapeLayer2->setShape(shape);
  shapeLayer2->setLineWidth(2.0f);
  shapeLayer2->setStrokeStyle(strokeStyle);
  shapeLayer2->setLineDashAdaptive(true);
  shapeLayer2->setLineDashPattern({2.f, 2.f, 2.f, 4.f});
  shapeLayer2->setLineCap(LineCap::Square);
  shapeLayer2->setMatrix(Matrix::MakeTrans(100, 100));

  TGFX_PRIVATE_ACCESS(auto simplifiedDashes2 = SimplifyLineDashPattern(
                          shapeLayer2->_lineDashPattern, shapeLayer2->stroke);
                      EXPECT_EQ(simplifiedDashes2.size(), 2u); EXPECT_EQ(simplifiedDashes2[0], 6.f);
                      EXPECT_EQ(simplifiedDashes2[1], 4.f));

  DisplayList displayList;
  displayList.root()->addChild(shapeLayer1);
  displayList.root()->addChild(shapeLayer2);
  displayList.render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/DashStrokeAsSolidStroke"));
}

TGFX_TEST(StrokeTest, HairlineWithDropShadow) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);
  paint.setStrokeWidth(0.0f);

  // Add drop shadow effect
  Color shadowColor = {0.2f, 0.2f, 1.0f, 1.0f};
  auto shadowEffect = ImageFilter::DropShadow(0.0f, 0.0f, 2.0f, 3.0f, shadowColor);
  paint.setImageFilter(shadowEffect);

  // Draw horizontal and vertical hairlines with shadow
  canvas->drawLine(50, 100, 350, 100, paint);  // horizontal line
  canvas->drawLine(200, 50, 200, 350, paint);  // vertical line

  // Draw diagonal hairline for comparison
  canvas->drawLine(50, 50, 350, 350, paint);  // diagonal line

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineWithDropShadow"));
}

TGFX_TEST(StrokeTest, HairlineStrokeText) {
  auto device = DevicePool::Make();
  ASSERT_TRUE(device != nullptr);
  auto context = device->lockContext();
  ASSERT_TRUE(context != nullptr);

  // Create surface
  auto surface = Surface::Make(context, 150, 300);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();

  // Clear background
  canvas->clear(Color::White());

  // Create font
  auto typeface = MakeTypeface("resources/font/NotoSansSC-Regular.otf");
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 12);

  // Create stroke paint only
  Paint strokePaint;
  strokePaint.setStyle(PaintStyle::Stroke);
  strokePaint.setColor(Color::Red());

  Paint fillPaint;
  fillPaint.setStyle(PaintStyle::Fill);
  fillPaint.setColor(Color::Blue());

  // Draw text with stroke only
  strokePaint.setStrokeWidth(2.0f);
  canvas->drawSimpleText("Width 2.0", 50, 100, font, fillPaint);
  canvas->drawSimpleText("Width 2.0", 50, 100, font, strokePaint);

  // Test with different stroke widths
  strokePaint.setStrokeWidth(1.0f);
  canvas->drawSimpleText("Width 1.0", 50, 150, font, fillPaint);
  canvas->drawSimpleText("Width 1.0", 50, 150, font, strokePaint);

  strokePaint.setStrokeWidth(0.5f);
  canvas->drawSimpleText("Width 0.5", 50, 200, font, fillPaint);
  canvas->drawSimpleText("Width 0.5", 50, 200, font, strokePaint);

  // Test with very small stroke width
  strokePaint.setStrokeWidth(0.2f);
  canvas->drawSimpleText("Width 0.2", 50, 250, font, fillPaint);
  canvas->drawSimpleText("Width 0.2", 50, 250, font, strokePaint);

  context->flush();
  // Compare with baseline
  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineStrokeText"));
  device->unlock();
}

TGFX_TEST(StrokeTest, HairlineRectDrawOp) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  // Test hairline rect rendering with RectDrawOp at different scales and LineJoin types.
  // This test is created to verify the rendering behavior before fixing hairline issues.

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);

  // Row 1: Miter join (default)
  Stroke miterStroke(0.0f);
  miterStroke.join = LineJoin::Miter;
  paint.setStroke(miterStroke);

  canvas->save();
  canvas->translate(60, 60);
  canvas->drawRect(Rect::MakeXYWH(-40, -40, 80, 80), paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRect(Rect::MakeXYWH(-20, -20, 40, 40), paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRect(Rect::MakeXYWH(-10, -10, 20, 20), paint);
  canvas->restore();

  // Row 2: Bevel join
  paint.setColor(Color::Green());
  Stroke bevelStroke(0.0f);
  bevelStroke.join = LineJoin::Bevel;
  paint.setStroke(bevelStroke);

  canvas->save();
  canvas->translate(60, 180);
  canvas->drawRect(Rect::MakeXYWH(-40, -40, 80, 80), paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRect(Rect::MakeXYWH(-20, -20, 40, 40), paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRect(Rect::MakeXYWH(-10, -10, 20, 20), paint);
  canvas->restore();

  // Row 3: Round join
  paint.setColor(Color::Blue());
  Stroke roundStroke(0.0f);
  roundStroke.join = LineJoin::Round;
  paint.setStroke(roundStroke);

  canvas->save();
  canvas->translate(60, 300);
  canvas->drawRect(Rect::MakeXYWH(-40, -40, 80, 80), paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRect(Rect::MakeXYWH(-20, -20, 40, 40), paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRect(Rect::MakeXYWH(-10, -10, 20, 20), paint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineRectDrawOp"));
}

TGFX_TEST(StrokeTest, HairlineRectDrawOpWithAA) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 200);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  // Test hairline rect rendering with antialiasing enabled.

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);
  paint.setAntiAlias(true);

  Stroke hairlineStroke(0.0f);
  paint.setStroke(hairlineStroke);

  // Draw multiple hairline rects at different positions and scales
  canvas->save();
  canvas->translate(60, 60);
  canvas->drawRect(Rect::MakeXYWH(-40, -40, 80, 80), paint);

  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRect(Rect::MakeXYWH(-20, -20, 40, 40), paint);

  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRect(Rect::MakeXYWH(-10, -10, 20, 20), paint);
  canvas->restore();

  // Draw with rotation to test non-axis-aligned hairline
  paint.setColor(Color::Blue());
  canvas->save();
  canvas->translate(60, 140);
  canvas->rotate(15.0f);
  canvas->drawRect(Rect::MakeXYWH(-30, -30, 60, 60), paint);
  canvas->restore();

  canvas->save();
  canvas->translate(180, 140);
  canvas->rotate(30.0f);
  canvas->drawRect(Rect::MakeXYWH(-30, -30, 60, 60), paint);
  canvas->restore();

  canvas->save();
  canvas->translate(300, 140);
  canvas->rotate(45.0f);
  canvas->drawRect(Rect::MakeXYWH(-30, -30, 60, 60), paint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineRectDrawOpWithAA"));
}

TGFX_TEST(StrokeTest, HairlineRRectDrawOp) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  // Test hairline RRect/Oval/Circle rendering with RRectDrawOp (non-AA mode).
  // This includes drawRoundRect, drawOval, and drawCircle which all go through RRectDrawOp.

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);

  Stroke hairlineStroke(0.0f);
  paint.setStroke(hairlineStroke);

  // Row 1: RoundRect at different scales
  canvas->save();
  canvas->translate(60, 60);
  canvas->drawRoundRect(Rect::MakeXYWH(-40, -40, 80, 80), 10, 10, paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRoundRect(Rect::MakeXYWH(-20, -20, 40, 40), 5, 5, paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRoundRect(Rect::MakeXYWH(-10, -10, 20, 20), 2.5f, 2.5f, paint);
  canvas->restore();

  // Row 2: Oval at different scales
  paint.setColor(Color::Green());
  canvas->save();
  canvas->translate(60, 180);
  canvas->drawOval(Rect::MakeXYWH(-40, -30, 80, 60), paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawOval(Rect::MakeXYWH(-20, -15, 40, 30), paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawOval(Rect::MakeXYWH(-10.0f, -7.5f, 20.0f, 15.0f), paint);
  canvas->restore();

  // Row 3: Circle at different scales
  paint.setColor(Color::Blue());
  canvas->save();
  canvas->translate(60, 300);
  canvas->drawCircle(0, 0, 40, paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawCircle(0, 0, 20, paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawCircle(0, 0, 10, paint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineRRectDrawOp"));
}

TGFX_TEST(StrokeTest, HairlineRRectDrawOpWithAA) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  // Test hairline RRect/Oval/Circle rendering with RRectDrawOp (AA mode).

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);
  paint.setAntiAlias(true);

  Stroke hairlineStroke(0.0f);
  paint.setStroke(hairlineStroke);

  // Row 1: RoundRect at different scales
  canvas->save();
  canvas->translate(60, 60);
  canvas->drawRoundRect(Rect::MakeXYWH(-40, -40, 80, 80), 10, 10, paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRoundRect(Rect::MakeXYWH(-20, -20, 40, 40), 5, 5, paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawRoundRect(Rect::MakeXYWH(-10, -10, 20, 20), 2.5f, 2.5f, paint);
  canvas->restore();

  // Row 2: Oval at different scales
  paint.setColor(Color::Green());
  canvas->save();
  canvas->translate(60, 180);
  canvas->drawOval(Rect::MakeXYWH(-40, -30, 80, 60), paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawOval(Rect::MakeXYWH(-20, -15, 40, 30), paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawOval(Rect::MakeXYWH(-10.0f, -7.5f, 20.0f, 15.0f), paint);
  canvas->restore();

  // Row 3: Circle at different scales
  paint.setColor(Color::Blue());
  canvas->save();
  canvas->translate(60, 300);
  canvas->drawCircle(0, 0, 40, paint);
  canvas->translate(120, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawCircle(0, 0, 20, paint);
  canvas->translate(60, 0);
  canvas->scale(2.0f, 2.0f);
  canvas->drawCircle(0, 0, 10, paint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineRRectDrawOpWithAA"));
}

static void DrawCubicPath(tgfx::Canvas* canvas, const Point points[4]) {
  Paint cubicPaint;
  cubicPaint.setColor(Color::FromRGBA(255, 255, 0, 255));
  cubicPaint.setStyle(PaintStyle::Stroke);
  cubicPaint.setStrokeWidth(2.0f);

  tgfx::Path path;
  path.moveTo(points[0]);
  path.cubicTo(points[1], points[2], points[3]);
  canvas->drawPath(path, cubicPaint);
}

static void DrawQuadPath(tgfx::Canvas* canvas, const std::vector<Point>& quadPoints) {
  Paint quadPaint;
  quadPaint.setColor(Color::FromRGBA(255, 0, 0, 255));
  quadPaint.setStyle(PaintStyle::Stroke);
  quadPaint.setStrokeWidth(2.0f);

  Path path;
  path.moveTo(quadPoints[0]);
  for (size_t i = 0; i < quadPoints.size() / 3; ++i) {
    path.quadTo(quadPoints[(3 * i) + 1], quadPoints[(3 * i) + 2]);
  }
  canvas->drawPath(path, quadPaint);
}

TGFX_TEST(StrokeTest, ConvertCubicToQuads) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 600, 600);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::Black());

  {
    Point cubicPoints[4] = {Point(25, 50), Point(25, -17), Point(175, -2), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  canvas->translate(200.f, 0.f);
  {
    //alpha type cubic
    Point cubicPoints[4] = {Point(25, 50), Point(292, 90.5), Point(-68.5, 117.5), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  canvas->translate(200.f, 0.f);
  {
    // z type cubic
    Point cubicPoints[4] = {Point(25, 50), Point(310, 6), Point(-96, 111), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  canvas->translate(-400.f, 200.f);
  {
    Point cubicPoints[4] = {Point(25, 50), Point(126.5, 111), Point(64, -14), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  canvas->translate(200.f, 0.f);
  {
    // line type cubic
    Point cubicPoints[4] = {Point(25, 50), Point(175, 50), Point(25, 50), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  canvas->translate(200.f, 0.f);
  {
    Point cubicPoints[4] = {Point(25, 50), Point(94.5, 7), Point(147.5, -1.5), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  canvas->translate(-400.f, 200.f);
  {
    Point cubicPoints[4] = {Point(25, 50), Point(-69, 16.5), Point(269, 23), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  canvas->translate(200.f, 0.f);
  {
    Point cubicPoints[4] = {Point(25, 50), Point(52.5, -33.5), Point(94, 65), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  canvas->translate(200.f, 0.f);
  {
    Point cubicPoints[4] = {Point(25, 50), Point(157, 111), Point(41, 110), Point(175, 50)};
    float tolerance = 1.f;
    std::vector<Point> quads;
    PathUtils::ConvertCubicToQuads(cubicPoints, tolerance, &quads);
    DrawCubicPath(canvas, cubicPoints);
    canvas->save();
    canvas->translate(0, 100.f);
    DrawQuadPath(canvas, quads);
    canvas->restore();
  }

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/ConvertCubicToQuads"));
}

TGFX_TEST(StrokeTest, HairlineBasicRendering) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 500);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);

  Path path;
  path.moveTo(100, 100);
  path.quadTo(200, 50, 300, 100);
  // path.lineTo(100, 100);

  paint.setAntiAlias(true);
  paint.setStrokeWidth(0.0f);
  canvas->drawPath(path, paint);

  canvas->translate(0, 100);
  paint.setAntiAlias(true);
  paint.setStrokeWidth(0.5f);
  canvas->drawPath(path, paint);

  canvas->translate(0, 100);
  paint.setAntiAlias(false);
  paint.setStrokeWidth(0.0f);
  canvas->drawPath(path, paint);

  canvas->translate(0, 100);
  paint.setAntiAlias(false);
  paint.setStrokeWidth(0.5f);
  canvas->drawPath(path, paint);

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineBasicRendering"));
}

TGFX_TEST(StrokeTest, HairlineLineOnly) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);
  paint.setStrokeWidth(0.0f);

  // Path with only line segments (no curves)
  Path path;
  path.moveTo(50, 50);
  path.lineTo(250, 50);
  path.lineTo(250, 150);
  path.lineTo(150, 250);
  path.lineTo(50, 150);
  path.close();

  // Row 1: AA enabled
  paint.setAntiAlias(true);
  canvas->drawPath(path, paint);

  // Row 2: AA disabled
  canvas->save();
  canvas->translate(0, 50);
  paint.setAntiAlias(false);
  canvas->drawPath(path, paint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineLineOnly"));
}

TGFX_TEST(StrokeTest, HairlineQuadOnly) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 300, 300);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);
  paint.setStrokeWidth(0.0f);

  // Path with only quad curves (no line segments)
  Path path;
  path.moveTo(50, 150);
  path.quadTo(100, 50, 150, 150);
  path.quadTo(200, 250, 250, 150);

  // Row 1: AA enabled
  paint.setAntiAlias(true);
  canvas->drawPath(path, paint);

  // Row 2: AA disabled
  canvas->save();
  canvas->translate(0, 50);
  paint.setAntiAlias(false);
  canvas->drawPath(path, paint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineQuadOnly"));
}

TGFX_TEST_PRIVATE(StrokeTest, HairlineBufferCacheReuse) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  Path path;
  path.addRoundRect(Rect::MakeXYWH(-12.5f, -12.5f, 25.f, 25.f), 5, 5);
  auto shape = Shape::MakeFrom(path);

  auto proxyProvider = context->proxyProvider();
  auto areBuffersEqual = [](const std::shared_ptr<GPUHairlineProxy>& proxy1,
                            const std::shared_ptr<GPUHairlineProxy>& proxy2) {
    return proxy1->getLineVertexBufferProxy().get() == proxy2->getLineVertexBufferProxy().get() &&
           proxy1->getQuadVertexBufferProxy().get() == proxy2->getQuadVertexBufferProxy().get();
  };

  // Test 1: Verify proxyMap size changes
  TGFX_PRIVATE_ACCESS({
    auto& proxyMap = proxyProvider->proxyMap;
    proxyProvider->purgeExpiredProxies();
    size_t initialSize = proxyMap.size();
    {
      auto proxy1 = proxyProvider->createGPUHairlineProxy(shape, true, 0);
      ASSERT_TRUE(proxy1 != nullptr);

      size_t sizeAfterFirst = proxyMap.size();
      EXPECT_GT(sizeAfterFirst, initialSize);

      auto proxy2 = proxyProvider->createGPUHairlineProxy(shape, true, 0);
      ASSERT_TRUE(proxy2 != nullptr);

      size_t sizeAfterSecond = proxyMap.size();
      EXPECT_EQ(sizeAfterSecond, sizeAfterFirst);
    }

    proxyProvider->purgeExpiredProxies();
    size_t sizeAfterPurge = proxyMap.size();
    EXPECT_LE(sizeAfterPurge, initialSize + 4);
  })

  // Test 2: Same shape and hasCap should reuse buffer proxies
  {
    auto proxy1 = proxyProvider->createGPUHairlineProxy(shape, true, 0);
    auto proxy2 = proxyProvider->createGPUHairlineProxy(shape, true, 0);
    ASSERT_TRUE(proxy1 != nullptr);
    ASSERT_TRUE(proxy2 != nullptr);
    EXPECT_TRUE(areBuffersEqual(proxy1, proxy2));
  }

  // Test 3: Different hasCap should create new buffer proxies
  {
    auto proxy1 = proxyProvider->createGPUHairlineProxy(shape, true, 0);
    auto proxy2 = proxyProvider->createGPUHairlineProxy(shape, false, 0);
    ASSERT_TRUE(proxy1 != nullptr);
    ASSERT_TRUE(proxy2 != nullptr);
    EXPECT_FALSE(areBuffersEqual(proxy1, proxy2));
  }

  // Test 4: hasCap = false should share the same cache key (no cap flag in UniqueKey)
  {
    auto proxy1 = proxyProvider->createGPUHairlineProxy(shape, false, 0);
    auto proxy2 = proxyProvider->createGPUHairlineProxy(shape, false, 0);
    ASSERT_TRUE(proxy1 != nullptr);
    ASSERT_TRUE(proxy2 != nullptr);
    EXPECT_TRUE(areBuffersEqual(proxy1, proxy2));
  }

  // Test 5: Different shapes should not reuse buffer proxies
  {
    Path path2;
    path2.addOval(Rect::MakeXYWH(0, 0, 50, 50));
    auto shape2 = Shape::MakeFrom(path2);
    auto proxy1 = proxyProvider->createGPUHairlineProxy(shape, true, 0);
    auto proxy2 = proxyProvider->createGPUHairlineProxy(shape2, true, 0);
    ASSERT_TRUE(proxy1 != nullptr);
    ASSERT_TRUE(proxy2 != nullptr);
    EXPECT_FALSE(areBuffersEqual(proxy1, proxy2));
  }

  // Test 6: DisableCache flag behavior
  {
    auto proxy1 = proxyProvider->createGPUHairlineProxy(shape, true, RenderFlags::DisableCache);
    auto proxy2 = proxyProvider->createGPUHairlineProxy(shape, true, RenderFlags::DisableCache);
    ASSERT_TRUE(proxy1 != nullptr);
    ASSERT_TRUE(proxy2 != nullptr);
  }
}

TGFX_TEST_PRIVATE(StrokeTest, HairlineShaderProgramCacheReuse) {
  ContextScope scope;
  auto context = scope.getContext();
  auto surface = Surface::Make(context, 512, 512);
  auto canvas = surface->getCanvas();

  enum class DrawType { Line, Quad };

  struct TestCase {
    DrawType drawType = DrawType::Line;
    float strokeWidth = 0.0f;
    bool antiAlias = true;
    Color color = Color::White();
    std::string description;
    bool shouldReuseProgram = false;
  };

  std::vector<TestCase> testCases = {
      // Line Processor tests
      {DrawType::Line, 0.0f, true, Color::White(), "Line: AA hairline (width=0)", false},
      {DrawType::Line, 0.0f, true, Color::Red(), "Line: Same config, different color", true},
      {DrawType::Line, 0.5f, true, Color::Green(), "Line: Width 0.5 (also hairline)", true},
      {DrawType::Line, 0.0f, false, Color::Blue(), "Line: Different AAType (None)", false},
      {DrawType::Line, 0.0f, false, Color::Black(), "Line: AAType None reuse", true},
      {DrawType::Line, 2.0f, true, Color::FromRGBA(0, 255, 255),
       "Line: Width > 1 (not hairline path)", false},
      // Quad Processor tests
      {DrawType::Quad, 0.0f, true, Color::White(), "Quad: AA hairline (width=0)", false},
      {DrawType::Quad, 0.0f, true, Color::Red(), "Quad: Same config, different color", true},
      {DrawType::Quad, 0.5f, true, Color::Green(), "Quad: Width 0.5 (also hairline)", true},
      {DrawType::Quad, 0.0f, false, Color::Blue(), "Quad: Different AAType (None)", false},
      {DrawType::Quad, 0.0f, false, Color::Black(), "Quad: AAType None reuse", true},
      {DrawType::Quad, 2.0f, true, Color::FromRGBA(0, 255, 255),
       "Quad: Width > 1 (not hairline path)", false},
  };

  auto globalCache = context->globalCache();
  size_t initialCount = 0;
  TGFX_PRIVATE_ACCESS(initialCount = globalCache->programMap.size();)
  size_t lastProgramCount = initialCount;

  for (size_t i = 0; i < testCases.size(); ++i) {
    const auto& testCase = testCases[i];

    Paint paint;
    paint.setStrokeWidth(testCase.strokeWidth);
    paint.setAntiAlias(testCase.antiAlias);
    paint.setColor(testCase.color);
    paint.setStyle(PaintStyle::Stroke);

    if (testCase.drawType == DrawType::Line) {
      auto offset = static_cast<float>(i * 10);
      canvas->drawLine((10.0f + offset), (10.0f + offset), (100.0f + offset), (100.0f + offset),
                       paint);
    } else {
      auto offset = static_cast<float>(i * 10);
      auto halfOffset = static_cast<float>(i * 5);
      Path curvePath;
      curvePath.moveTo((50.0f + offset), (50.0f + offset));
      curvePath.quadTo((100.0f + halfOffset), (20.0f + halfOffset), (150.0f + offset),
                       (50.0f + offset));
      canvas->drawPath(curvePath, paint);
    }

    context->flushAndSubmit();

    size_t currentCount = 0;
    TGFX_PRIVATE_ACCESS(currentCount = globalCache->programMap.size();)

    if (testCase.shouldReuseProgram) {
      EXPECT_EQ(currentCount, lastProgramCount);
    }
  }
}

TGFX_TEST(StrokeTest, HairlineComplexPathRendering) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 600, 200);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto path = SVGPathParser::FromSVGString(
      "M264,7887 C264,7891.418 260.418,7895 256,7895 L254,7895 C250.686,7895 248,7892.314 248,7889 "
      "C248,7885.686 250.686,7883 254,7883 L256,7883 C258.209,7883 260,7884.791 260,7887 "
      "C260,7889.209 258.209,7891 256,7891 L254,7891 C252.896,7891 252,7890.105 252,7889 "
      "C252,7887.895 252.896,7887 254,7887 C255.105,7887 256,7887.895 256,7889 C257.105,7889 "
      "258,7888.105 258,7887 C258,7885.895 257.105,7885 256,7885 L254,7885 C251.791,7885 "
      "250,7886.791 250,7889 C250,7891.209 251.791,7893 254,7893 L256,7893 C259.314,7893 "
      "262,7890.314 262,7887 C262,7883.686 259.314,7881 256,7881 L254,7881 C249.582,7881 "
      "246,7884.582 246,7889 C246,7893.418 249.582,7897 254,7897 L255,7897 C255.552,7897 "
      "256,7897.448 256,7898 C256,7898.552 255.552,7899 255,7899 L254,7899 C248.477,7899 "
      "244,7894.523 244,7889 C244,7883.477 248.477,7879 254,7879 L256,7879 C260.418,7879 "
      "264,7882.582 264,7887");
  path->transform(Matrix::MakeTrans(-230.f, -7878.f));
  path->transform(Matrix::MakeScale(4.f, 4.f));

  struct TestCase {
    bool antiAlias = false;
    float strokeWidth = 0.0f;
  };

  std::vector<TestCase> testCases = {
      {true, 0.0f},
      {true, 0.5f},
      {false, 0.0f},
      {false, 0.5f},
  };

  Paint paint;
  paint.setStyle(PaintStyle::Stroke);
  paint.setColor(Color::Red());

  canvas->translate(50, 50);
  for (auto& testCase : testCases) {
    paint.setAntiAlias(testCase.antiAlias);
    paint.setStrokeWidth(testCase.strokeWidth);
    canvas->drawPath(*path, paint);

    canvas->translate(100, 0);
  }

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineComplexPathRendering"));
}

TGFX_TEST(StrokeTest, HairlineCanvasTransformations) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 1000, 800);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto path = SVGPathParser::FromSVGString(
      "M264,7887 C264,7891.418 260.418,7895 256,7895 L254,7895 C250.686,7895 248,7892.314 248,7889 "
      "C248,7885.686 250.686,7883 254,7883 L256,7883 C258.209,7883 260,7884.791 260,7887 "
      "C260,7889.209 258.209,7891 256,7891 L254,7891 C252.896,7891 252,7890.105 252,7889 "
      "C252,7887.895 252.896,7887 254,7887 C255.105,7887 256,7887.895 256,7889 C257.105,7889 "
      "258,7888.105 258,7887 C258,7885.895 257.105,7885 256,7885 L254,7885 C251.791,7885 "
      "250,7886.791 250,7889 C250,7891.209 251.791,7893 254,7893 L256,7893 C259.314,7893 "
      "262,7890.314 262,7887 C262,7883.686 259.314,7881 256,7881 L254,7881 C249.582,7881 "
      "246,7884.582 246,7889 C246,7893.418 249.582,7897 254,7897 L255,7897 C255.552,7897 "
      "256,7897.448 256,7898 C256,7898.552 255.552,7899 255,7899 L254,7899 C248.477,7899 "
      "244,7894.523 244,7889 C244,7883.477 248.477,7879 254,7879 L256,7879 C260.418,7879 "
      "264,7882.582 264,7887");
  path->transform(Matrix::MakeTrans(-230.f, -7878.f));
  path->transform(Matrix::MakeScale(4.f, 4.f));

  Paint paint;
  paint.setStyle(PaintStyle::Stroke);
  paint.setColor(Color::Black());
  paint.setAntiAlias(true);
  paint.setStrokeWidth(0.0f);

  struct TransformCase {
    std::string name;
    float translateX = 0.0f;
    float translateY = 0.0f;
    float rotation = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
  };

  std::vector<TransformCase> transformCases = {
      {"Original", 100.0f, 80.0f, 0.0f, 1.0f, 1.0f},
      {"Translate", 300.0f, 80.0f, 0.0f, 1.0f, 1.0f},
      {"Rotate45", 550.0f, 100.0f, 45.0f, 1.0f, 1.0f},
      {"ScaleUp", 750.0f, 80.0f, 0.0f, 2.0f, 2.0f},
      {"ScaleDown", 100.0f, 300.0f, 0.0f, 0.5f, 0.5f},
      {"RotateAndScale", 350.0f, 350.0f, 30.0f, 1.5f, 1.5f},
      {"ScaleNonUniform", 650.0f, 350.0f, 0.0f, 1.5f, 0.8f},
      {"ComplexTransform", 100.0f, 580.0f, -15.0f, 1.2f, 1.2f},
  };

  for (const auto& testCase : transformCases) {
    canvas->save();
    canvas->translate(testCase.translateX, testCase.translateY);
    if (testCase.rotation != 0.0f) {
      canvas->rotate(testCase.rotation);
    }
    if (testCase.scaleX != 1.0f || testCase.scaleY != 1.0f) {
      canvas->scale(testCase.scaleX, testCase.scaleY);
    }
    canvas->drawPath(*path, paint);
    canvas->restore();
  }

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineCanvasTransformations"));
}

TGFX_TEST(StrokeTest, HairlineClipping) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  Paint circlePaint;
  circlePaint.setStyle(PaintStyle::Stroke);
  circlePaint.setColor(Color::Red());
  circlePaint.setAntiAlias(true);
  circlePaint.setStrokeWidth(0.0f);

  Paint clipPaint;
  clipPaint.setStyle(PaintStyle::Stroke);
  clipPaint.setColor(Color::FromRGBA(128, 128, 128, 128));
  clipPaint.setAntiAlias(true);
  clipPaint.setStrokeWidth(1.0f);

  Path path;
  path.addOval(Rect::MakeXYWH(-50, -50, 100, 100));

  canvas->translate(100, 100);
  canvas->drawPath(path, circlePaint);

  canvas->translate(150, 0);
  Path clipPath1;
  clipPath1.addOval(Rect::MakeXYWH(0, 0, 100, 100));
  canvas->drawPath(clipPath1, clipPaint);
  canvas->save();
  canvas->clipPath(clipPath1);
  canvas->drawPath(path, circlePaint);
  canvas->restore();

  canvas->translate(-150, 150);
  Path clipPath2;
  clipPath2.addRect(-25, -25, 50, 50);
  canvas->drawPath(clipPath2, clipPaint);
  canvas->save();
  canvas->clipPath(clipPath2);
  canvas->drawPath(path, circlePaint);
  canvas->restore();

  canvas->translate(150, 0);
  Path clipPath3;
  clipPath3.addRect(-60, -20, 60, 20);
  canvas->drawPath(clipPath3, clipPaint);
  canvas->save();
  canvas->clipPath(clipPath3);
  canvas->drawPath(path, circlePaint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineClipping"));
}

TGFX_TEST(StrokeTest, HairlineStrokeTextAsPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 400);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  auto typeface = MakeTypeface("resources/font/NotoSansSC-Regular.otf");
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 40);

  auto glyphA = font.getGlyphID('A');
  auto glyphB = font.getGlyphID('B');
  auto glyphC = font.getGlyphID('C');
  ASSERT_TRUE(glyphA > 0 && glyphB > 0 && glyphC > 0);

  GlyphID glyphs[] = {glyphA, glyphB, glyphC};
  RSXform xforms[] = {
      RSXform::Make(1.0f, 0.0f, 0.0f, 0.0f),
      RSXform::Make(0.866f, 0.5f, 50.0f, 0.0f),
      RSXform::Make(0.5f, 0.866f, 100.0f, 30.0f),
  };
  auto textBlob = TextBlob::MakeFromRSXform(glyphs, xforms, 3, font);
  ASSERT_TRUE(textBlob != nullptr);

  Paint strokePaint;
  strokePaint.setStyle(PaintStyle::Stroke);
  strokePaint.setColor(Color::Red());
  strokePaint.setAntiAlias(true);

  canvas->translate(50, 80);
  strokePaint.setStrokeWidth(0.0f);
  canvas->drawTextBlob(textBlob, 0, 0, strokePaint);

  canvas->translate(0, 100);
  strokePaint.setStrokeWidth(0.5f);
  canvas->drawTextBlob(textBlob, 0, 0, strokePaint);

  canvas->translate(0, 100);
  strokePaint.setStrokeWidth(0.2f);
  canvas->drawTextBlob(textBlob, 0, 0, strokePaint);

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/HairlineStrokeTextAsPath"));
}

static std::shared_ptr<VectorLayer> MakeDashVectorLayer(const Path& path, float lineWidth,
                                                        LineCap cap,
                                                        const std::vector<float>& dashes) {
  auto vectorLayer = VectorLayer::Make();
  auto shapePath = ShapePath::Make();
  shapePath->setPath(path);
  auto strokeStyle = StrokeStyle::Make(SolidColor::Make(Color::Red()));
  strokeStyle->setStrokeWidth(lineWidth);
  strokeStyle->setLineCap(cap);
  strokeStyle->setDashes(dashes);
  vectorLayer->setContents({shapePath, strokeStyle});
  return vectorLayer;
}

static std::shared_ptr<ShapeLayer> MakeDashShapeLayer(const Path& path, float lineWidth,
                                                      LineCap cap,
                                                      const std::vector<float>& dashes) {
  auto shapeLayer = ShapeLayer::Make();
  shapeLayer->setPath(path);
  shapeLayer->setLineWidth(lineWidth);
  shapeLayer->setLineCap(cap);
  shapeLayer->setLineDashPattern(dashes);
  shapeLayer->setStrokeStyle(ShapeStyle::Make(Color::Red()));
  return shapeLayer;
}

// Compares dash behavior between VectorLayer and ShapeLayer to ensure consistency.
// Left column: VectorLayer, Right column: ShapeLayer.
// Row 1: Square cap + gap <= lineWidth (dash simplified to solid line)
// Row 2: Square cap + mixed gaps (partial simplification)
// Row 3: Butt cap + dash (no simplification)
TGFX_TEST(StrokeTest, DashConsistencyBetweenVectorAndShapeLayer) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 500);

  Path rectPath = {};
  rectPath.addRect(-60, -40, 60, 40);

  struct DashCase {
    std::vector<float> dashes;
    float lineWidth;
    LineCap cap;
    float offsetY;
  };

  std::vector<DashCase> cases = {
      {{2, 2}, 4, LineCap::Square, 80},
      {{2, 2, 2, 8}, 4, LineCap::Square, 220},
      {{10, 8}, 4, LineCap::Butt, 380},
  };

  float leftX = 110;
  float rightX = 290;

  DisplayList displayList;
  for (const auto& c : cases) {
    auto vectorLayer = MakeDashVectorLayer(rectPath, c.lineWidth, c.cap, c.dashes);
    vectorLayer->setMatrix(Matrix::MakeTrans(leftX, c.offsetY));
    displayList.root()->addChild(vectorLayer);

    auto shapeLayer = MakeDashShapeLayer(rectPath, c.lineWidth, c.cap, c.dashes);
    shapeLayer->setMatrix(Matrix::MakeTrans(rightX, c.offsetY));
    displayList.root()->addChild(shapeLayer);
  }
  displayList.render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/DashConsistencyBetweenVectorAndShapeLayer"));
}

// Wraps an SVG path as a glyph of a custom PathUserTypeface, then strokes it through the text
// rendering pipeline (TextBlob -> drawTextBlob) under different zoom scales and stroke widths.
// Guards against a regression where the stroke width was effectively scaled twice when the canvas
// had a non-identity zoom: ApplyStroke ran on the design-space path before the scaler's internal
// Matrix::MakeScale(textScale) transform, while the caller had already multiplied the stroke
// width by maxScale. The double scaling produced over-thick strokes that swallowed thin glyph
// details (or vanishingly thin strokes) and varied with the canvas scale.
TGFX_TEST(StrokeTest, StrokePathTypeface) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto path = SVGPathParser::FromSVGString(
      "M4.128 -9.636L6.156 -9.636L6.264 -9.66L6.804 -9.384Q6.624 -8.628 6.384 -7.728Q6.156 -6.84 "
      "5.904 -5.916Q6.396 -5.076 6.624 -4.44Q6.864 -3.804 6.864 -3.24Q6.864 -2.76 6.756 -2.34Q6.66 "
      "-1.932 6.432 -1.74Q6.228 -1.56 5.916 -1.536Q5.784 -1.512 5.604 -1.5Q5.436 -1.5 5.268 "
      "-1.512Q5.256 -1.668 5.208 -1.872Q5.16 -2.088 5.064 -2.244Q5.232 -2.232 5.376 -2.22Q5.52 "
      "-2.22 5.616 -2.22Q5.796 -2.22 5.916 -2.316Q6.036 -2.412 6.084 -2.688Q6.132 -2.964 6.132 "
      "-3.264Q6.132 -3.792 5.916 -4.38Q5.7 -4.98 5.208 -5.832Q5.412 -6.648 5.58 -7.416Q5.76 -8.184 "
      "5.892 -8.844L4.86 -8.844L4.86 0.948L4.128 0.948L4.128 -9.636ZM0.888 -9.132L3.42 -9.132L3.42 "
      "-2.244L1.608 -2.244L1.608 -1.068L0.888 -1.068L0.888 -9.132ZM1.608 -8.256L1.608 -3.108L2.7 "
      "-3.108L2.7 -8.256L1.608 -8.256ZM7.008 -9.516L11.52 -9.516L11.52 -8.664L10.932 -8.664L10.932 "
      "-0.228Q10.932 0.144 10.836 0.36Q10.752 0.588 10.5 0.696Q10.248 0.804 9.828 0.828Q9.408 "
      "0.864 "
      "8.784 0.864Q8.772 0.684 8.676 0.42Q8.592 0.168 8.496 -0.012Q9 0.012 9.396 0.012Q9.804 0.012 "
      "9.948 0Q10.188 0 10.188 -0.24L10.188 -8.664L7.008 -8.664L7.008 -9.516ZM7.836 -3.06L8.796 "
      "-3.06L8.796 -6.48L7.836 -6.48L7.836 -3.06ZM7.212 -7.296L9.444 -7.296L9.444 -2.244L7.836 "
      "-2.244L7.836 -1.416L7.212 -1.416L7.212 -7.296Z");
  ASSERT_TRUE(path != nullptr);

  // Use unitsPerEm == FontSize so the glyph is rendered 1:1 in glyph design space, matching the
  // raw path coordinates. Visual scaling is driven by per-cell layer matrices.
  constexpr int UnitsPerEm = 12;
  constexpr float FontSize = 12.0f;

  PathTypefaceBuilder builder(UnitsPerEm);
  auto glyphID = builder.addGlyph(*path, static_cast<float>(UnitsPerEm));
  ASSERT_TRUE(glyphID > 0);
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, FontSize);
  GlyphID glyphs[] = {glyphID};
  Point positions[] = {{0.0f, 0.0f}};
  auto textBlob = TextBlob::MakeFrom(glyphs, positions, 1, font);
  ASSERT_TRUE(textBlob != nullptr);
  auto glyphBounds = textBlob->getBounds();

  // Test matrix: rows are zoom scales, columns are stroke widths (in surface pixels).
  const std::vector<float> scales = {0.5f, 1.0f, 2.0f, 4.0f};
  const std::vector<float> strokeWidths = {0.5f, 1.0f, 2.0f, 4.0f};

  // Each cell is sized to fit the largest scale, leaving room around the glyph for thick strokes.
  constexpr float CellPadding = 12.0f;
  const float maxScale = scales.back();
  const float cellWidth = glyphBounds.width() * maxScale + CellPadding * 2.0f;
  const float cellHeight = glyphBounds.height() * maxScale + CellPadding * 2.0f;

  const auto columnCount = static_cast<int>(strokeWidths.size());
  const auto rowCount = static_cast<int>(scales.size());
  const auto surfaceWidth = static_cast<int>(cellWidth * static_cast<float>(columnCount) + 0.5f);
  const auto surfaceHeight = static_cast<int>(cellHeight * static_cast<float>(rowCount) + 0.5f);

  auto surface = Surface::Make(context, surfaceWidth, surfaceHeight);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear(Color::White());

  DisplayList displayList;
  for (int row = 0; row < rowCount; ++row) {
    const float scale = scales[static_cast<size_t>(row)];
    for (int col = 0; col < columnCount; ++col) {
      const float strokeWidth = strokeWidths[static_cast<size_t>(col)];

      auto text = Text::Make(textBlob);
      ASSERT_TRUE(text != nullptr);

      auto strokeStyle = StrokeStyle::Make(SolidColor::Make(Color::Red()));
      ASSERT_TRUE(strokeStyle != nullptr);
      strokeStyle->setStrokeWidth(strokeWidth);
      strokeStyle->setStrokeAlign(StrokeAlign::Center);

      auto group = VectorGroup::Make();
      group->setElements({text, strokeStyle});

      auto layer = VectorLayer::Make();
      layer->setContents({group});

      // Center the scaled glyph inside its cell. The layer matrix scales the glyph and translates
      // so the top-left of the scaled glyph bounds aligns to the cell's top-left + padding.
      const float scaledWidth = glyphBounds.width() * scale;
      const float scaledHeight = glyphBounds.height() * scale;
      const float cellOriginX = static_cast<float>(col) * cellWidth;
      const float cellOriginY = static_cast<float>(row) * cellHeight;
      const float offsetX =
          cellOriginX + (cellWidth - scaledWidth) * 0.5f - glyphBounds.left * scale;
      const float offsetY =
          cellOriginY + (cellHeight - scaledHeight) * 0.5f - glyphBounds.top * scale;

      auto matrix = Matrix::MakeScale(scale, scale);
      matrix.postTranslate(offsetX, offsetY);
      layer->setMatrix(matrix);

      displayList.root()->addChild(layer);
    }
  }
  displayList.render(surface.get());

  EXPECT_TRUE(Baseline::Compare(surface, "StrokeTest/StrokePathTypeface"));
}

}  // namespace tgfx
