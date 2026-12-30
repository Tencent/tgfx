/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-conversion"
#pragma clang diagnostic ignored "-Wimplicit-int-conversion"
#include <include/core/SkPath.h>
#pragma clang diagnostic pop
#include <include/pathops/SkPathOps.h>
#include "base/TGFXTest.h"
#include "core/NoConicsPathIterator.h"
#include "core/PathRasterizer.h"
#include "core/PathRef.h"
#include "core/PathTriangulator.h"
#include "core/ShapeRasterizer.h"
#include "gtest/gtest.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PathEffect.h"
#include "tgfx/core/PathGeometry.h"
#include "tgfx/core/PathMeasure.h"
#include "tgfx/core/RRect.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/core/Surface.h"
#include "tgfx/svg/SVGPathParser.h"
#include "utils/Baseline.h"
#include "utils/ContextScope.h"

namespace tgfx {

TGFX_TEST(PathTest, AvoidInfiniteLoop) {
  auto path = SVGPathParser::FromSVGString(
      "M3.1 1L5.1999 1L5.1999 3.1L4.6399 3.1L4.6399 1.956L1.956 4.6399L3.1 4.6399L3.1 5.1999L1 "
      "5.1999L1 3.1L1.56 3.1L1.56 4.244L4.244 1.56L3.1 1.56L3.1 1Z");

  {
    // infinite loop path: must return without hanging.
    // Return count may vary across platforms due to float precision.
    ASSERT_FALSE(PathTriangulator::ShouldTriangulatePath(*path));
    auto bounds = path->getBounds();
    std::vector<float> vertices = {};
    PathTriangulator::ToAATriangles(*path, bounds, &vertices);
  }

  {
    // scale up 100, succeed
    path->transform(Matrix::MakeScale(100, 100));
    ASSERT_TRUE(PathTriangulator::ShouldTriangulatePath(*path));
    auto bounds = path->getBounds();
    std::vector<float> vertices = {};
    PathTriangulator::ToAATriangles(*path, bounds, &vertices);
  }

  {
    // scale down to 0.5, succeed
    path->transform(Matrix::MakeScale(0.005f, 0.005f));
    ASSERT_FALSE(PathTriangulator::ShouldTriangulatePath(*path));
    auto bounds = path->getBounds();
    std::vector<float> vertices = {};
    PathTriangulator::ToAATriangles(*path, bounds, &vertices);
  }
}

TGFX_TEST(PathTest, DrawInfiniteLoopPath) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 16, 16);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::Black());

  {
    auto path = SVGPathParser::FromSVGString(
        "M3.1 1L5.1999 1L5.1999 3.1L4.6399 3.1L4.6399 1.956L1.956 4.6399L3.1 4.6399L3.1 5.1999L1 "
        "5.1999L1 3.1L1.56 3.1L1.56 4.244L4.244 1.56L3.1 1.56L3.1 1Z");

    Paint paint;
    paint.setColor(Color::FromRGBA(255, 255, 0, 255));
    canvas->drawPath(*path, paint);
  }

  EXPECT_TRUE(Baseline::Compare(surface, "PathTest/DrawInfiniteLoopPath"));
}

TGFX_TEST(PathTest, ZeroDimensionPathRasterization) {
  {
    //normal case
    Path path;
    path.moveTo(10.f, 10.f);
    path.lineTo(110.f, 110.f);
    auto bound = path.getBounds();
    ASSERT_EQ(bound.width(), 100.f);
    ASSERT_EQ(bound.height(), 100.f);
    ASSERT_FALSE(PathTriangulator::ShouldTriangulatePath(path));
    auto rasterizer = PathRasterizer::MakeFrom(static_cast<int>(bound.width()),
                                               static_cast<int>(bound.height()), path, true);
    ASSERT_TRUE(rasterizer != nullptr);
  }
  {
    // height is zero
    Path path;
    path.moveTo(10.f, 10.f);
    path.lineTo(110.f, 10.f);
    auto bound = path.getBounds();
    ASSERT_EQ(bound.width(), 100.f);
    ASSERT_EQ(bound.height(), 0.f);
    ASSERT_TRUE(PathTriangulator::ShouldTriangulatePath(path));
    auto rasterizer = PathRasterizer::MakeFrom(static_cast<int>(bound.width()),
                                               static_cast<int>(bound.height()), path, true);
    ASSERT_TRUE(rasterizer == nullptr);
  }

  {
    // width is zero
    Path path;
    path.moveTo(10.f, 10.f);
    path.lineTo(10.f, 110.f);
    auto bound = path.getBounds();
    ASSERT_EQ(bound.width(), 0.f);
    ASSERT_EQ(bound.height(), 100.f);
    ASSERT_TRUE(PathTriangulator::ShouldTriangulatePath(path));
    auto rasterizer = PathRasterizer::MakeFrom(static_cast<int>(bound.width()),
                                               static_cast<int>(bound.height()), path, true);
    ASSERT_TRUE(rasterizer == nullptr);
  }
}

// ===== PathRasterizer antialiasing contract =====

static constexpr int CoverageSize = 64;

// Rasterizes `path` into a coverage mask. PathRasterizer is where the antiAlias flag is honored, so
// these cases pin that contract directly instead of observing it through a layer style.
static std::vector<uint8_t> RasterizeCoverage(const Path& path, bool antiAlias) {
  auto rasterizer = PathRasterizer::MakeFrom(CoverageSize, CoverageSize, path, antiAlias);
  if (rasterizer == nullptr) {
    return {};
  }
  auto info =
      ImageInfo::Make(CoverageSize, CoverageSize, ColorType::ALPHA_8, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(static_cast<size_t>(CoverageSize) *
                              static_cast<size_t>(CoverageSize));
  if (!rasterizer->readPixels(info, pixels.data())) {
    return {};
  }
  return pixels;
}

static uint8_t CoverageAt(const std::vector<uint8_t>& pixels, int x, int y) {
  return pixels[static_cast<size_t>(y) * static_cast<size_t>(CoverageSize) +
                static_cast<size_t>(x)];
}

// A donut offset by half a pixel, so its edges cross pixel centers and carry fractional coverage
// while antialiasing is on.
static Path MakeHalfPixelDonut(bool evenOdd) {
  Path donut = {};
  donut.setFillType(evenOdd ? PathFillType::EvenOdd : PathFillType::Winding);
  donut.addRect(Rect::MakeXYWH(0.5f, 0.5f, 63.0f, 63.0f));
  donut.addRect(Rect::MakeXYWH(20.5f, 20.5f, 23.0f, 23.0f), !evenOdd);
  return donut;
}

static size_t FractionalCoverageCount(const std::vector<uint8_t>& pixels) {
  size_t count = 0;
  for (auto value : pixels) {
    if (value != 0 && value != 255) {
      count++;
    }
  }
  return count;
}

static bool IsBinaryCoverage(const std::vector<uint8_t>& pixels) {
  return FractionalCoverageCount(pixels) == 0;
}

// antiAlias == false has to produce a fully binary mask and still honor the fill rule: the mono
// rasterizer FreeType falls back to ignores even-odd, so both donut spellings are checked.
TGFX_TEST(PathTest, NonAntiAliasCoverageIsBinary) {
  Path circle = {};
  circle.addOval(Rect::MakeXYWH(0.5f, 0.5f, 63.0f, 63.0f));
  struct Arm {
    const char* label;
    Path path;
    bool hasHole;
  };
  const Arm arms[] = {
      {"circle", circle, false},
      {"even-odd donut", MakeHalfPixelDonut(true), true},
      {"winding donut", MakeHalfPixelDonut(false), true},
  };
  for (const auto& arm : arms) {
    auto antialiased = RasterizeCoverage(arm.path, true);
    auto hard = RasterizeCoverage(arm.path, false);
    ASSERT_EQ(hard.size(), static_cast<size_t>(CoverageSize) * CoverageSize) << arm.label;
    ASSERT_EQ(antialiased.size(), hard.size()) << arm.label;
    EXPECT_GT(FractionalCoverageCount(antialiased), 0U)
        << arm.label << ": the antialiased mask needs fractional coverage or this proves nothing";
    EXPECT_TRUE(IsBinaryCoverage(hard)) << arm.label << ": antiAlias == false must binarize";
    EXPECT_EQ(CoverageAt(hard, 32, 32), arm.hasHole ? 0 : 255) << arm.label;
    EXPECT_EQ(CoverageAt(hard, 32, 8), 255) << arm.label << ": the body stays covered";
  }
}

// Inverse fill types are downgraded to an even-odd intersection with the raster bounds, and separate
// contours of one path are rasterized together; both keep their meaning without antialiasing.
TGFX_TEST(PathTest, NonAntiAliasInverseFillAndMultipleContours) {
  Path inverse = {};
  inverse.addRect(Rect::MakeXYWH(16.5f, 16.5f, 31.0f, 31.0f));
  inverse.setFillType(PathFillType::InverseEvenOdd);
  auto inverted = RasterizeCoverage(inverse, false);
  ASSERT_EQ(inverted.size(), static_cast<size_t>(CoverageSize) * CoverageSize);
  EXPECT_EQ(CoverageAt(inverted, 2, 2), 255)
      << "the inverse fill covers everything outside the rect";
  EXPECT_EQ(CoverageAt(inverted, 32, 32), 0) << "the rect itself stays excluded";
  EXPECT_TRUE(IsBinaryCoverage(inverted)) << "antiAlias == false must binarize the coverage";

  Path inverseWinding = {};
  inverseWinding.addRect(Rect::MakeXYWH(16.5f, 16.5f, 31.0f, 31.0f));
  inverseWinding.setFillType(PathFillType::InverseWinding);
  auto invertedWinding = RasterizeCoverage(inverseWinding, false);
  ASSERT_EQ(invertedWinding.size(), static_cast<size_t>(CoverageSize) * CoverageSize);
  EXPECT_EQ(CoverageAt(invertedWinding, 2, 2), 255)
      << "the inverse winding fill covers the outside";
  EXPECT_EQ(CoverageAt(invertedWinding, 32, 32), 0) << "the rect itself stays excluded";
  EXPECT_TRUE(IsBinaryCoverage(invertedWinding)) << "antiAlias == false must binarize the coverage";

  Path pair = {};
  pair.addRect(Rect::MakeXYWH(0.5f, 0.5f, 20.0f, 20.0f));
  pair.addRect(Rect::MakeXYWH(40.5f, 40.5f, 20.0f, 20.0f));
  auto separate = RasterizeCoverage(pair, false);
  ASSERT_EQ(separate.size(), static_cast<size_t>(CoverageSize) * CoverageSize);
  EXPECT_EQ(CoverageAt(separate, 8, 8), 255) << "the first contour stays covered";
  EXPECT_EQ(CoverageAt(separate, 48, 48), 255) << "the second contour stays covered";
  EXPECT_EQ(CoverageAt(separate, 32, 32), 0) << "the gap between the contours stays uncovered";
  EXPECT_TRUE(IsBinaryCoverage(separate)) << "antiAlias == false must binarize the coverage";
}

TGFX_TEST(PathTest, ConicTo) {
  Path path;
  path.moveTo(0, 100);
  path.conicTo(100, 0, 200, 100, 0.707107f);

  std::vector<PathVerb> verbs = {};
  std::vector<Point> points = {};
  std::vector<float> weights = {};

  for (auto segment : path) {
    verbs.push_back(segment.verb);
    switch (segment.verb) {
      case PathVerb::Move:
        points.push_back(segment.points[0]);
        break;
      case PathVerb::Line:
        points.push_back(segment.points[1]);
        break;
      case PathVerb::Quad:
        points.push_back(segment.points[1]);
        points.push_back(segment.points[2]);
        break;
      case PathVerb::Conic:
        points.push_back(segment.points[1]);
        points.push_back(segment.points[2]);
        weights.push_back(segment.conicWeight);
        break;
      case PathVerb::Cubic:
        points.push_back(segment.points[1]);
        points.push_back(segment.points[2]);
        points.push_back(segment.points[3]);
        break;
      default:
        break;
    }
  }

  // Iterator returns original conic
  ASSERT_EQ(verbs.size(), 2u);
  ASSERT_EQ(verbs[0], PathVerb::Move);
  ASSERT_EQ(verbs[1], PathVerb::Conic);

  // 1 move point + 2 conic points (control + end) = 3 points
  ASSERT_EQ(points.size(), 3u);
  ASSERT_EQ(points[0].x, 0.0f);
  ASSERT_EQ(points[0].y, 100.0f);
  ASSERT_EQ(points[2].x, 200.0f);
  ASSERT_EQ(points[2].y, 100.0f);

  // Verify conic weight
  ASSERT_EQ(weights.size(), 1u);
  ASSERT_FLOAT_EQ(weights[0], 0.707107f);
}

TGFX_TEST(PathTest, ConicToQuads) {
  Point p0 = {0, 100};
  Point p1 = {100, 0};
  Point p2 = {200, 100};
  float weight = 0.707107f;

  auto quads = Path::ConvertConicToQuads(p0, p1, p2, weight);
  size_t numQuads = (quads.size() - 1) / 2;

  ASSERT_EQ(numQuads, 2u);
  ASSERT_EQ(quads[0].x, p0.x);
  ASSERT_EQ(quads[0].y, p0.y);
  ASSERT_EQ(quads[4].x, p2.x);
  ASSERT_EQ(quads[4].y, p2.y);

  ASSERT_NEAR(quads[1].x, 41.4214f, 0.001f);
  ASSERT_NEAR(quads[1].y, 58.5786f, 0.001f);
  ASSERT_NEAR(quads[2].x, 100.0f, 0.001f);
  ASSERT_NEAR(quads[2].y, 58.5786f, 0.001f);
  ASSERT_NEAR(quads[3].x, 158.5786f, 0.001f);
  ASSERT_NEAR(quads[3].y, 58.5786f, 0.001f);
}

TGFX_TEST(PathTest, Iterator) {
  // Test basic iterator functionality with various path types
  Path path;
  path.moveTo(10, 20);
  path.lineTo(30, 40);
  path.quadTo(50, 60, 70, 80);
  path.conicTo(90, 100, 110, 120, 0.707107f);
  path.cubicTo(130, 140, 150, 160, 170, 180);
  path.close();

  // Collect results using Iterator (range-for)
  std::vector<PathVerb> iteratorVerbs;
  std::vector<Point> iteratorPoints;
  std::vector<float> iteratorWeights;

  for (auto segment : path) {
    iteratorVerbs.push_back(segment.verb);

    switch (segment.verb) {
      case PathVerb::Move:
        iteratorPoints.push_back(segment.points[0]);
        break;
      case PathVerb::Line:
        iteratorPoints.push_back(segment.points[1]);
        break;
      case PathVerb::Quad:
        iteratorPoints.push_back(segment.points[1]);
        iteratorPoints.push_back(segment.points[2]);
        break;
      case PathVerb::Conic:
        iteratorPoints.push_back(segment.points[1]);
        iteratorPoints.push_back(segment.points[2]);
        iteratorWeights.push_back(segment.conicWeight);
        break;
      case PathVerb::Cubic:
        iteratorPoints.push_back(segment.points[1]);
        iteratorPoints.push_back(segment.points[2]);
        iteratorPoints.push_back(segment.points[3]);
        break;
      default:
        break;
    }
  }

  // Verify expected verb sequence (SkPath adds Line before Close for closed paths)
  ASSERT_EQ(iteratorVerbs.size(), 7u);
  ASSERT_EQ(iteratorVerbs[0], PathVerb::Move);
  ASSERT_EQ(iteratorVerbs[1], PathVerb::Line);
  ASSERT_EQ(iteratorVerbs[2], PathVerb::Quad);
  ASSERT_EQ(iteratorVerbs[3], PathVerb::Conic);
  ASSERT_EQ(iteratorVerbs[4], PathVerb::Cubic);
  ASSERT_EQ(iteratorVerbs[5], PathVerb::Line);  // Auto-added line back to start
  ASSERT_EQ(iteratorVerbs[6], PathVerb::Close);

  // Verify conic weight
  ASSERT_EQ(iteratorWeights.size(), 1u);
  ASSERT_FLOAT_EQ(iteratorWeights[0], 0.707107f);
}

TGFX_TEST(PathTest, IteratorEmptyPath) {
  // Test iterator with empty path
  Path emptyPath;

  int count = 0;
  for (auto segment : emptyPath) {
    (void)segment;
    count++;
  }

  // Empty path should have no segments
  ASSERT_EQ(count, 0);
}

TGFX_TEST(PathTest, IteratorCopy) {
  // Test iterator copy constructor and assignment
  Path path;
  path.moveTo(10, 20);
  path.lineTo(30, 40);
  path.lineTo(50, 60);

  auto iter1 = path.begin();
  ASSERT_EQ((*iter1).verb, PathVerb::Move);

  // Test copy constructor
  auto iter2 = iter1;
  ASSERT_EQ((*iter2).verb, PathVerb::Move);

  // Advance iter1, iter2 should remain at Move
  ++iter1;
  ASSERT_EQ((*iter1).verb, PathVerb::Line);
  ASSERT_EQ((*iter2).verb, PathVerb::Move);

  // Test assignment operator
  iter2 = iter1;
  ASSERT_EQ((*iter2).verb, PathVerb::Line);

  ++iter1;
  ASSERT_EQ((*iter1).verb, PathVerb::Line);
  ASSERT_EQ((*iter2).verb, PathVerb::Line);
}

TGFX_TEST(PathTest, IteratorNoConics) {
  // Test NoConicsPathIterator with conic conversion
  Path path;
  path.moveTo(0, 100);
  path.conicTo(100, 0, 200, 100, 0.707107f);

  std::vector<PathVerb> verbs;
  std::vector<Point> points;

  NoConicsPathIterator iterator(path);
  for (auto segment : iterator) {
    verbs.push_back(segment.verb);
    switch (segment.verb) {
      case PathVerb::Move:
        points.push_back(segment.points[0]);
        break;
      case PathVerb::Quad:
        points.push_back(segment.points[1]);
        points.push_back(segment.points[2]);
        break;
      default:
        break;
    }
  }

  // Conic should be converted to 2 quads (pow2=1)
  ASSERT_EQ(verbs.size(), 3u);
  ASSERT_EQ(verbs[0], PathVerb::Move);
  ASSERT_EQ(verbs[1], PathVerb::Quad);
  ASSERT_EQ(verbs[2], PathVerb::Quad);

  // 1 move point + 2*2 quad control/end points = 5 points
  ASSERT_EQ(points.size(), 5u);

  // First point is move-to
  ASSERT_EQ(points[0].x, 0.0f);
  ASSERT_EQ(points[0].y, 100.0f);

  // Last point should be the conic end point
  ASSERT_EQ(points[4].x, 200.0f);
  ASSERT_EQ(points[4].y, 100.0f);
}

static Path BuildTestPath(int numConics) {
  Path path;
  path.moveTo(0, 0);
  for (int i = 0; i < numConics; i++) {
    float x = static_cast<float>(i * 10);
    path.conicTo(x + 5, 10, x + 10, 0, 0.707107f);
  }
  return path;
}

TGFX_TEST(PathTest, IteratorPerformance) {
  // Build a path with many conics for performance testing

  const int iterations = 1000;
  std::vector<int> testSizes = {10, 50, 100, 500, 1000, 5000};

  printf("\n=== Path::Iterator vs SkPath::Iter Performance ===\n");
  printf("%-8s %-8s %-15s %-15s %-12s %-12s %-8s\n", "Conics", "Verbs", "Iterator(us)",
         "SkPath::Iter(us)", "ns/verb(I)", "ns/verb(S)", "Ratio");
  printf("-------------------------------------------------------------------------\n");

  for (int numConics : testSizes) {
    Path path = BuildTestPath(numConics);
    auto& skPath = PathRef::ReadAccess(path);
    int verbCount = skPath.countVerbs();

    // Benchmark Path::Iterator (range-for)
    auto startIterator = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < iterations; i++) {
      volatile int count = 0;
      for (const auto& segment : path) {
        if (segment.verb != PathVerb::Done) {
          count++;
        }
      }
    }
    auto endIterator = std::chrono::high_resolution_clock::now();
    double iteratorUs =
        std::chrono::duration<double, std::micro>(endIterator - startIterator).count() / iterations;

    // Benchmark SkPath::Iter directly
    auto startSkPath = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < iterations; i++) {
      volatile int count = 0;
      pk::SkPath::Iter iter(skPath, false);
      pk::SkPoint pts[4];
      while (iter.next(pts) != pk::SkPath::kDone_Verb) {
        count++;
      }
    }
    auto endSkPath = std::chrono::high_resolution_clock::now();
    double skPathUs =
        std::chrono::duration<double, std::micro>(endSkPath - startSkPath).count() / iterations;

    double nsPerVerbIterator = (iteratorUs * 1000.0) / verbCount;
    double nsPerVerbSkPath = (skPathUs * 1000.0) / verbCount;
    double ratio = iteratorUs / skPathUs;

    printf("%-8d %-8d %-15.2f %-15.2f %-12.2f %-12.2f %-8.1fx\n", numConics, verbCount, iteratorUs,
           skPathUs, nsPerVerbIterator, nsPerVerbSkPath, ratio);
  }
  printf("\n");
}

// Builds a square ring: an outer square with a same-direction inner square, which describes a
// counter through parity alone. addRect() emits every contour the same way round, so the result is
// only correct under the even-odd rule -- exactly the shape toWinding() exists to fix.
static Path MakeRing(const Rect& outer, const Rect& inner) {
  Path path = {};
  path.addRect(outer);
  path.addRect(inner);
  path.setFillType(PathFillType::EvenOdd);
  return path;
}

// Asserts the filled area survived the conversion, not merely that the fill type changed. A
// conversion that reported success without reorienting the contours would still pass a fill-type
// check, so the containment queries are what actually catch a silent failure.
static void ExpectRingFilledCorrectly(const Path& path, const Rect& outer, const Rect& inner,
                                      const std::string& context) {
  ASSERT_EQ(path.getFillType(), PathFillType::Winding) << context;
  auto center = Point::Make(outer.x() + outer.width() * 0.5f, outer.y() + outer.height() * 0.5f);
  auto inRing = Point::Make(outer.left + outer.width() * 0.05f, center.y);
  auto inCounter = Point::Make(inner.x() + inner.width() * 0.5f, inner.y() + inner.height() * 0.5f);
  if (outer.contains(center.x, center.y)) {
    EXPECT_FALSE(path.contains(center.x, center.y)) << context << ": counter filled in";
  }
  EXPECT_TRUE(path.contains(inRing.x, inRing.y)) << context << ": ring lost";
  EXPECT_FALSE(path.contains(inCounter.x, inCounter.y)) << context << ": counter filled in";
}

TGFX_TEST(PathTest, ToWindingReorientsSameDirectionCounters) {
  auto outer = Rect::MakeLTRB(0, 0, 1000, 1000);
  auto inner = Rect::MakeLTRB(200, 200, 800, 800);
  auto path = MakeRing(outer, inner);
  ASSERT_TRUE(path.toWinding());
  ExpectRingFilledCorrectly(path, outer, inner, "ring");
}

// 回: three levels of nesting -- filled, hole, filled. The winding directions have to alternate, so
// a conversion that only fixed the outermost hole would leave the island filled in.
static Path MakeNestedCounter() {
  Path path = {};
  path.addRect(Rect::MakeLTRB(0, 0, 1000, 1000));
  path.addRect(Rect::MakeLTRB(150, 150, 850, 850));
  path.addRect(Rect::MakeLTRB(300, 300, 700, 700));
  path.setFillType(PathFillType::EvenOdd);
  return path;
}

// 品: three rings side by side, each keeping its own counter, so the conversion has to run per
// contour rather than flipping everything at once. The rectangles come back with the path so a
// caller can probe each counter without rebuilding the geometry.
struct IslandsPath {
  Path path = {};
  std::vector<Rect> outers = {};
  std::vector<Rect> inners = {};
};

static IslandsPath MakeIslands() {
  IslandsPath islands = {};
  for (int index = 0; index < 3; index++) {
    auto left = static_cast<float>(index) * 400.0f;
    auto outer = Rect::MakeLTRB(left, 0.0f, left + 380.0f, 380.0f);
    auto inner = Rect::MakeLTRB(left + 80.0f, 80.0f, left + 300.0f, 300.0f);
    islands.outers.push_back(outer);
    islands.inners.push_back(inner);
    islands.path.addRect(outer);
    islands.path.addRect(inner);
  }
  islands.path.setFillType(PathFillType::EvenOdd);
  return islands;
}

TGFX_TEST(PathTest, ToWindingHandlesMultipleNestingLevels) {
  auto path = MakeNestedCounter();
  ASSERT_TRUE(path.toWinding());
  ASSERT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_TRUE(path.contains(75, 500)) << "outer ring lost";
  EXPECT_FALSE(path.contains(220, 500)) << "counter filled in";
  EXPECT_TRUE(path.contains(500, 500)) << "island lost";
}

TGFX_TEST(PathTest, ToWindingKeepsSeparateIslands) {
  auto islands = MakeIslands();
  auto path = islands.path;
  ASSERT_TRUE(path.toWinding());
  ASSERT_EQ(path.getFillType(), PathFillType::Winding);
  for (size_t index = 0; index < islands.outers.size(); index++) {
    ExpectRingFilledCorrectly(path, islands.outers[index], islands.inners[index],
                              "island " + std::to_string(index));
  }
}

TGFX_TEST(PathTest, ToWindingHandlesCurvedNesting) {
  auto outer = Rect::MakeLTRB(0, 0, 1000, 1000);
  auto inner = Rect::MakeLTRB(250, 250, 750, 750);
  Path path = {};
  path.addOval(outer);
  path.addOval(inner);
  path.setFillType(PathFillType::EvenOdd);
  ASSERT_TRUE(path.toWinding());
  ASSERT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_TRUE(path.contains(80, 500)) << "ring lost";
  EXPECT_FALSE(path.contains(500, 500)) << "counter filled in";
}

TGFX_TEST(PathTest, ToWindingLeavesWindingPathsUnchanged) {
  auto outer = Rect::MakeLTRB(0, 0, 1000, 1000);
  auto inner = Rect::MakeLTRB(200, 200, 800, 800);
  auto path = MakeRing(outer, inner);
  path.setFillType(PathFillType::Winding);
  auto before = path;
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_TRUE(path == before) << "a winding path must be left alone";
}

TGFX_TEST(PathTest, ToWindingMapsInverseFillType) {
  auto outer = Rect::MakeLTRB(0, 0, 1000, 1000);
  auto inner = Rect::MakeLTRB(200, 200, 800, 800);
  auto path = MakeRing(outer, inner);
  path.setFillType(PathFillType::InverseEvenOdd);
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::InverseWinding);
  // Everything outside the outer square is filled when the fill type is inverse.
  EXPECT_TRUE(path.contains(2000, 2000));
}

TGFX_TEST(PathTest, ToWindingAcceptsEmptyAndSingleContourPaths) {
  Path empty = {};
  empty.setFillType(PathFillType::EvenOdd);
  EXPECT_TRUE(empty.toWinding());
  EXPECT_TRUE(empty.isEmpty());
  EXPECT_EQ(empty.getFillType(), PathFillType::Winding);

  Path single = {};
  single.addRect(Rect::MakeLTRB(0, 0, 100, 100));
  single.setFillType(PathFillType::EvenOdd);
  EXPECT_TRUE(single.toWinding());
  EXPECT_EQ(single.getFillType(), PathFillType::Winding);
  EXPECT_TRUE(single.contains(50, 50));
}

// toWinding() leaves a path that already uses winding untouched, so whether the input actually
// exhibits the bug has to be measured on a copy. Without this check a conversion that did nothing
// and one that worked would look identical whenever the input stopped showing the bug.
static bool FilledUnderWinding(const Path& path, float x, float y) {
  auto probe = path;
  probe.setFillType(PathFillType::Winding);
  return probe.contains(x, y);
}

static void AddCubicCircle(Path& path, float cx, float cy, float r) {
  const float k = 0.5522847498f;
  path.moveTo(cx + r, cy);
  path.cubicTo(cx + r, cy + k * r, cx + k * r, cy + r, cx, cy + r);
  path.cubicTo(cx - k * r, cy + r, cx - r, cy + k * r, cx - r, cy);
  path.cubicTo(cx - r, cy - k * r, cx - k * r, cy - r, cx, cy - r);
  path.cubicTo(cx + k * r, cy - r, cx + r, cy - k * r, cx + r, cy);
  path.close();
}

TGFX_TEST(PathTest, ToWindingOrientsCurvedCounters) {
  // Counters bounded by curves: written the way a real font writes them (cubic) and the way tgfx
  // builds them (conic). Both run the same way as the outline around them, so only parity keeps
  // them open, and the flattened area still has to carry the right sign.
  {
    Path path = {};
    AddCubicCircle(path, 500.0f, 500.0f, 500.0f);
    AddCubicCircle(path, 500.0f, 500.0f, 250.0f);
    path.setFillType(PathFillType::EvenOdd);
    ASSERT_TRUE(FilledUnderWinding(path, 500.0f, 500.0f)) << "test input no longer shows the bug";
    ASSERT_TRUE(path.toWinding());
    EXPECT_EQ(path.getFillType(), PathFillType::Winding);
    EXPECT_TRUE(path.contains(500.0f, 20.0f)) << "ring lost";
    EXPECT_FALSE(path.contains(500.0f, 500.0f)) << "counter filled in";
  }
  {
    Path path = {};
    path.addOval(Rect::MakeLTRB(0.0f, 0.0f, 1000.0f, 1000.0f));
    path.addOval(Rect::MakeLTRB(250.0f, 250.0f, 750.0f, 750.0f));
    path.setFillType(PathFillType::EvenOdd);
    ASSERT_TRUE(FilledUnderWinding(path, 500.0f, 500.0f)) << "test input no longer shows the bug";
    ASSERT_TRUE(path.toWinding());
    EXPECT_EQ(path.getFillType(), PathFillType::Winding);
    EXPECT_TRUE(path.contains(500.0f, 20.0f)) << "ring lost";
    EXPECT_FALSE(path.contains(500.0f, 500.0f)) << "counter filled in";
  }
}

TGFX_TEST(PathTest, ToWindingKeepsOrientationFarFromOrigin) {
  // Coordinates far from the origin make the cross products feeding the area far larger than the
  // area itself, so in single precision the difference cancels out and the sign -- and with it the
  // direction every contour is turned -- becomes noise.
  const float origin = 1e7f;
  const float outer = 1000.0f;
  const float inner = 500.0f;
  Path path = {};
  path.addRect(Rect::MakeLTRB(origin - outer, origin - outer, origin + outer, origin + outer));
  path.addRect(Rect::MakeLTRB(origin - inner, origin - inner, origin + inner, origin + inner));
  path.setFillType(PathFillType::EvenOdd);
  ASSERT_TRUE(FilledUnderWinding(path, origin, origin)) << "test input no longer shows the bug";
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_TRUE(path.contains(origin, origin - outer + 10.0f)) << "ring lost";
  EXPECT_FALSE(path.contains(origin, origin)) << "counter filled in";
}

TGFX_TEST(PathTest, ToWindingNormalizesSameDirectionCrossingContours) {
  // Contours that share area are neither nested nor disjoint. Real glyphs do this: two strokes of
  // one character overlap where they meet. Both stay outermost and are normalized to clockwise, so
  // their winding numbers add up in the intersection and fill it, matching the union of the two.
  // The header contract excludes crossing contours because the even-odd area is not preserved;
  // callers that need that area must run a boolean operation before converting.
  Path path = {};
  path.addRect(Rect::MakeLTRB(0.0f, 0.0f, 600.0f, 600.0f));
  path.addRect(Rect::MakeLTRB(400.0f, 400.0f, 1000.0f, 1000.0f));
  path.setFillType(PathFillType::EvenOdd);
  ASSERT_FALSE(path.contains(500.0f, 500.0f)) << "input no longer shows the case";
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_TRUE(path.contains(100.0f, 100.0f)) << "first contour lost";
  EXPECT_TRUE(path.contains(900.0f, 900.0f)) << "second contour lost";
  EXPECT_TRUE(path.contains(500.0f, 500.0f)) << "intersection should match the union";
}

TGFX_TEST(PathTest, ToWindingNormalizesOppositeOverlappingContours) {
  // Two outermost contours that overlap while running opposite ways leave their intersection empty
  // under even-odd. Normalizing every outermost contour to clockwise makes them agree, so the
  // intersection fills in exactly as the union does. That agreement is what lets callers append
  // normalized glyph paths instead of merging the areas with a boolean operation.
  Path path = {};
  path.addRect(Rect::MakeLTRB(0.0f, 0.0f, 600.0f, 600.0f));
  path.addRect(Rect::MakeLTRB(400.0f, 400.0f, 1000.0f, 1000.0f), true);
  path.setFillType(PathFillType::EvenOdd);
  ASSERT_FALSE(path.contains(500.0f, 500.0f)) << "input no longer shows the case";
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_TRUE(path.contains(500.0f, 500.0f)) << "intersection should match the union";
  EXPECT_TRUE(path.contains(100.0f, 100.0f)) << "first contour lost";
  EXPECT_TRUE(path.contains(900.0f, 900.0f)) << "second contour lost";
}

namespace {

// The band between f(x) = 2x - x^2/512 and (4095/4096) * f(x): about a tenth of a unit thick at
// its widest while spanning 512 units. The two sides are deliberately split differently - one
// quadratic for the upper edge, two for the lower one - because with matching splits the sampling
// errors scale together and the sign never flips. With different splits the sampled area comes out
// with the opposite sign to the true area, which is what made the old implementation flip the
// counter and fill it in.
void AddThinCounter(Path* path) {
  path->moveTo(0.0f, 0.0f);
  path->quadTo(512.0f, 1024.0f, 1024.0f, 0.0f);
  path->quadTo(768.0f, 511.875f, 512.0f, 511.875f);
  path->quadTo(256.0f, 511.875f, 0.0f, 0.0f);
  path->close();
}

}  // namespace

TGFX_TEST(PathTest, ToWindingKeepsThinCurveCounter) {
  Path path = {};
  path.addRect(Rect::MakeLTRB(0.0f, 0.0f, 1100.0f, 1100.0f));
  AddThinCounter(&path);
  path.setFillType(PathFillType::EvenOdd);
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  // The middle of the band: the counter has to stay a counter.
  EXPECT_FALSE(path.contains(512.0f, 511.9375f)) << "thin counter filled in";
  // Well inside the outer rectangle, which the thin contour does not enclose.
  EXPECT_TRUE(path.contains(512.0f, 300.0f)) << "the outline was lost";
}

TGFX_TEST(PathTest, ToWindingKeepsConicCounter) {
  // Two nested ovals: addOval() emits conics, so this is the conic path through the conversion.
  // The geometry is an unambiguous ring rather than a thin band, which keeps the expected result
  // free of any sampling question: the inner oval has to stay a counter.
  Path path = {};
  path.addOval(Rect::MakeLTRB(0.0f, 0.0f, 1000.0f, 1000.0f));
  path.addOval(Rect::MakeLTRB(200.0f, 200.0f, 800.0f, 800.0f));
  path.setFillType(PathFillType::EvenOdd);
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_FALSE(path.contains(500.0f, 500.0f)) << "conic counter filled in";
  EXPECT_TRUE(path.contains(500.0f, 100.0f)) << "the outline was lost";
}

TGFX_TEST(PathTest, ToWindingKeepsThinMixedConicCounter) {
  // A counter about one unit thick whose two sides are not the same kind of curve: a conic along
  // the top, a quad along the bottom. Its area is a small difference between two nearly equal arcs,
  // which is exactly where a chord approximation that misses both arcs on the same side would flip
  // the contour and fill the sliver in.
  Path path = {};
  path.addRect(Rect::MakeLTRB(0.0f, 0.0f, 1000.0f, 1000.0f));
  path.moveTo(400.0f, 400.0f);
  // A weight of exactly 1 is rewritten as a quad by the underlying path, which would send this
  // outline down the quad branch and leave the conic bound untested. Keep the weight off 1.
  path.conicTo(500.0f, 401.0f, 600.0f, 400.0f, 2.0f);
  path.quadTo(500.0f, 398.5f, 400.0f, 400.0f);
  path.close();
  int conicCount = 0;
  for (const auto& segment : path) {
    if (segment.verb == PathVerb::Conic) {
      conicCount++;
    }
  }
  ASSERT_EQ(conicCount, 1) << "the outline has to really reach the conic branch";
  path.setFillType(PathFillType::EvenOdd);
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_FALSE(path.contains(500.0f, 400.0f)) << "thin mixed counter filled in";
  EXPECT_TRUE(path.contains(500.0f, 300.0f)) << "the outline was lost";
}

TGFX_TEST(PathTest, ToWindingRejectsUndecidableConicDirection) {
  // The same conic traced out and back, so the two arcs cancel. No amount of refinement can put the
  // error bound below an area of zero, so the direction has to be reported as undecidable rather
  // than guessed, and the path has to come back untouched - a silent failure would leave an outline
  // that still depends on the even-odd rule while claiming to be winding.
  Path path = {};
  path.moveTo(0.0f, 0.0f);
  path.conicTo(20.0f, 100.0f, 40.0f, 0.0f, 2.0f);
  path.conicTo(20.0f, 100.0f, 0.0f, 0.0f, 2.0f);
  path.setFillType(PathFillType::EvenOdd);
  auto before = path;
  EXPECT_FALSE(path.toWinding());
  EXPECT_TRUE(path == before) << "a failed conversion must leave the path unchanged";
  EXPECT_EQ(path.getFillType(), PathFillType::EvenOdd);
}

TGFX_TEST(PathTest, ToWindingCountsTheImplicitClosingEdge) {
  // An outline that never calls close() still fills as if it did, so the gap back to its start is
  // an edge and contributes to the area. Dropping it makes this counter look like it already runs
  // against the outline around it, so it is left alone and its interior turns solid.
  Path path = {};
  path.moveTo(0.0f, 0.0f);
  path.lineTo(10.0f, 0.0f);
  path.lineTo(0.0f, 10.0f);
  path.close();
  path.moveTo(2.0f, 6.0f);
  path.lineTo(2.0f, 2.0f);
  path.lineTo(6.0f, 2.0f);
  path.setFillType(PathFillType::EvenOdd);
  ASSERT_TRUE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_FALSE(path.contains(3.0f, 3.0f)) << "the unclosed counter was filled in";
  EXPECT_TRUE(path.contains(1.0f, 1.0f)) << "the outline was lost";
}

TGFX_TEST(PathTest, ToWindingRejectsNonFiniteCoordinates) {
  // Neither an area nor a containment test means anything here. Guessing a direction would hand
  // back a path that claims a winding rule its geometry does not follow, so this has to fail.
  Path path = {};
  path.moveTo(0.0f, 0.0f);
  path.cubicTo(std::numeric_limits<float>::infinity(), 0.0f, 100.0f, 100.0f, 0.0f, 100.0f);
  path.close();
  path.moveTo(200.0f, 200.0f);
  path.lineTo(400.0f, 200.0f);
  path.lineTo(400.0f, 400.0f);
  path.close();
  path.setFillType(PathFillType::EvenOdd);
  EXPECT_FALSE(path.toWinding());
  EXPECT_EQ(path.getFillType(), PathFillType::EvenOdd) << "a failure must leave the path alone";
}

struct ExpectedSegment {
  PathVerb verb = PathVerb::Move;
  std::vector<Point> points = {};
};

/**
 * Compares the leading segments of the path with the expected verbs and points.
 */
static void ExpectLeadingSegments(const Path& path, const std::vector<ExpectedSegment>& expected) {
  size_t index = 0;
  for (auto segment : path) {
    if (index == expected.size()) {
      break;
    }
    const auto& expectedSegment = expected[index++];
    ASSERT_EQ(segment.verb, expectedSegment.verb);
    const size_t firstPoint = segment.verb == PathVerb::Move ? 0 : 1;
    for (size_t i = 0; i < expectedSegment.points.size(); ++i) {
      EXPECT_NEAR(segment.points[firstPoint + i].x, expectedSegment.points[i].x, 1e-3f);
      EXPECT_NEAR(segment.points[firstPoint + i].y, expectedSegment.points[i].y, 1e-3f);
    }
  }
  EXPECT_EQ(index, expected.size());
}

TGFX_TEST(PathTest, SmoothRRect) {
  const auto rect = Rect::MakeWH(200, 100);
  const std::array<Point, 4> radii = {{{20, 20}, {30, 30}, {20, 10}, {0, 0}}};

  // Case 1: Two circular corners, an elliptical corner and a sharp corner at smoothness 0.5.
  const auto rRect = RRect::MakeRectRadii(rect, radii, 0.5f);
  EXPECT_FLOAT_EQ(rRect.smoothness(), 0.5f);
  Path path = {};
  path.addRRect(rRect);
  RRect identifiedRRect = {};
  ASSERT_TRUE(path.isRRect(&identifiedRRect));
  EXPECT_EQ(identifiedRRect, rRect);
  EXPECT_FALSE(path.isOval());
  const std::vector<ExpectedSegment> expected = {
      {PathVerb::Move, {{30, 0}}},
      {PathVerb::Line, {{155, 0}}},
      {PathVerb::Cubic, {{168.978f, 0}, {175.967f, 0}, {181.481f, 2.284f}}},
      {PathVerb::Cubic, {{188.831f, 5.328f}, {194.672f, 11.169f}, {197.716f, 18.519f}}},
      {PathVerb::Cubic, {{200, 24.033f}, {200, 31.022f}, {200, 45}}},
      {PathVerb::Line, {{200, 85}}},
      {PathVerb::Cubic, {{200, 89.659f}, {200, 91.989f}, {198.478f, 93.827f}}},
      {PathVerb::Cubic, {{196.448f, 96.277f}, {192.554f, 98.224f}, {187.654f, 99.239f}}},
      {PathVerb::Cubic, {{183.978f, 100}, {179.319f, 100}, {170, 100}}},
      {PathVerb::Line, {{0, 100}}},
      {PathVerb::Cubic, {{0, 100}, {0, 100}, {0, 100}}},
      {PathVerb::Cubic, {{0, 100}, {0, 100}, {0, 100}}},
      {PathVerb::Cubic, {{0, 100}, {0, 100}, {0, 100}}},
      {PathVerb::Line, {{0, 30}}},
      {PathVerb::Cubic, {{0, 20.681f}, {0, 16.022f}, {1.522f, 12.346f}}},
      {PathVerb::Cubic, {{3.552f, 7.446f}, {7.446f, 3.552f}, {12.346f, 1.522f}}},
      {PathVerb::Cubic, {{16.022f, 0}, {20.681f, 0}, {30, 0}}},
      {PathVerb::Close, {}},
  };
  EXPECT_EQ(path.countVerbs(), static_cast<int>(expected.size()));
  ExpectLeadingSegments(path, expected);

  // Case 2: The same corners at smoothness 1, where each corner drops its arc.
  const auto fullRRect = RRect::MakeRectRadii(rect, radii, 1.0f);
  EXPECT_FLOAT_EQ(fullRRect.smoothness(), 1.0f);
  Path fullPath = {};
  fullPath.addRRect(fullRRect);
  const std::vector<ExpectedSegment> fullExpected = {
      {PathVerb::Move, {{40, 0}}},
      {PathVerb::Line, {{140, 0}}},
      {PathVerb::Cubic, {{168.284f, 0}, {182.426f, 0}, {191.213f, 8.787f}}},
      {PathVerb::Cubic, {{200, 17.574f}, {200, 31.716f}, {200, 60}}},
      {PathVerb::Line, {{200, 80}}},
      {PathVerb::Cubic, {{200, 89.428f}, {200, 94.142f}, {194.142f, 97.071f}}},
      {PathVerb::Cubic, {{188.284f, 100}, {178.856f, 100}, {160, 100}}},
      {PathVerb::Line, {{0, 100}}},
      {PathVerb::Cubic, {{0, 100}, {0, 100}, {0, 100}}},
      {PathVerb::Cubic, {{0, 100}, {0, 100}, {0, 100}}},
      {PathVerb::Line, {{0, 40}}},
      {PathVerb::Cubic, {{0, 21.144f}, {0, 11.716f}, {5.858f, 5.858f}}},
      {PathVerb::Cubic, {{11.716f, 0}, {21.144f, 0}, {40, 0}}},
      {PathVerb::Close, {}},
  };
  EXPECT_EQ(fullPath.countVerbs(), static_cast<int>(fullExpected.size()));
  ExpectLeadingSegments(fullPath, fullExpected);
  RRect identifiedFullRRect = {};
  ASSERT_TRUE(fullPath.isRRect(&identifiedFullRRect));
  EXPECT_EQ(identifiedFullRRect, fullRRect);

  // Case 3: A forward contour from an odd startIndex.
  Path forwardPath = {};
  forwardPath.addRRect(rRect, false, 3);
  const std::vector<ExpectedSegment> forwardExpected = {
      {PathVerb::Move, {{200, 85}}},
      {PathVerb::Cubic, {{200, 89.659f}, {200, 91.989f}, {198.478f, 93.827f}}},
  };
  ExpectLeadingSegments(forwardPath, forwardExpected);
  RRect identifiedForwardRRect = {};
  ASSERT_TRUE(forwardPath.isRRect(&identifiedForwardRRect));
  EXPECT_EQ(identifiedForwardRRect, rRect);

  // Case 4: A reversed contour from an even startIndex.
  Path reversedPath = {};
  reversedPath.addRRect(rRect, true, 2);
  const std::vector<ExpectedSegment> reversedExpected = {
      {PathVerb::Move, {{200, 45}}},
      {PathVerb::Cubic, {{200, 31.022f}, {200, 24.033f}, {197.716f, 18.519f}}},
  };
  ExpectLeadingSegments(reversedPath, reversedExpected);
  RRect identifiedReversedRRect = {};
  ASSERT_TRUE(reversedPath.isRRect(&identifiedReversedRRect));
  EXPECT_EQ(identifiedReversedRRect, rRect);

  // Case 5: An axis-aligned transform preserves the smoothed RRect.
  auto transformedPath = path;
  transformedPath.transform(Matrix::MakeScale(2.0f, 3.0f));
  auto expectedRRect = rRect;
  expectedRRect.scale(2.0f, 3.0f);
  RRect transformedRRect = {};
  ASSERT_TRUE(transformedPath.isRRect(&transformedRRect));
  EXPECT_EQ(transformedRRect, expectedRRect);

  // Case 6: A non-axis-aligned transform clears the smoothed RRect metadata.
  auto rotatedPath = path;
  rotatedPath.transform(Matrix::MakeRotate(45.0f));
  EXPECT_FALSE(rotatedPath.isRRect(nullptr));

  // Case 7: Editing a copy clears its metadata without affecting the source path.
  auto editedPath = path;
  editedPath.moveTo(0, 0);
  EXPECT_FALSE(editedPath.isRRect(nullptr));
  ASSERT_TRUE(path.isRRect(&identifiedRRect));
  EXPECT_EQ(identifiedRRect, rRect);

  // Case 8: Leading move verbs prevent RRect metadata for each add method.
  Path leadingMovePath = {};
  leadingMovePath.moveTo(10, 10);
  leadingMovePath.addRoundRect(rect, 20, 10);
  EXPECT_FALSE(leadingMovePath.isRRect(nullptr));
  leadingMovePath = {};
  leadingMovePath.moveTo(10, 10);
  leadingMovePath.addRoundRect(rect, radii);
  EXPECT_FALSE(leadingMovePath.isRRect(nullptr));
  leadingMovePath = {};
  leadingMovePath.moveTo(10, 10);
  leadingMovePath.addRRect(rRect);
  EXPECT_FALSE(leadingMovePath.isRRect(nullptr));
  leadingMovePath = {};
  leadingMovePath.moveTo(10, 10);
  const auto leadingMoveGeneralRRect = RRect::MakeRectRadii(rect, radii);
  leadingMovePath.addRRect(leadingMoveGeneralRRect);
  EXPECT_FALSE(leadingMovePath.isRRect(nullptr));

  // Case 9: Appending to an empty path preserves the RRect type and smoothness.
  Path appendedPath = {};
  EXPECT_TRUE(appendedPath.addPath(path));
  RRect appendedRRect = {};
  ASSERT_TRUE(appendedPath.isRRect(&appendedRRect));
  EXPECT_EQ(appendedRRect, rRect);

  // Case 10: Appending or extending an empty path preserves RRect metadata.
  const auto generalRRect = RRect::MakeRectRadii(rect, radii);
  Path generalPath = {};
  generalPath.addRRect(generalRRect);
  for (auto op : {PathOp::Append, PathOp::Extend}) {
    auto generalResult = generalPath;
    auto smoothResult = path;
    ASSERT_TRUE(generalResult.addPath(Path{}, op));
    ASSERT_TRUE(smoothResult.addPath(Path{}, op));
    RRect result = {};
    ASSERT_TRUE(generalResult.isRRect(&result));
    EXPECT_EQ(result, generalRRect);
    ASSERT_TRUE(smoothResult.isRRect(&result));
    EXPECT_EQ(result, rRect);
  }

  // Case 11: Changing the fill type preserves the geometric identity.
  auto fillTypePath = path;
  fillTypePath.setFillType(PathFillType::EvenOdd);
  RRect fillTypeRRect = {};
  ASSERT_TRUE(fillTypePath.isRRect(&fillTypeRRect));
  EXPECT_EQ(fillTypeRRect, rRect);
}

TGFX_TEST(PathTest, RRectReconstructionTolerance) {
  const auto rect = Rect::MakeXYWH(1000.3f, 2000.7f, 180.3f, 120.7f);
  auto expectSimple = [](const Path& path, float expectedX, float expectedY) {
    RRect rRect = {};
    ASSERT_TRUE(path.isRRect(&rRect));
    EXPECT_EQ(rRect.type(), RRect::Type::Simple);
    const auto first = rRect.radii()[0];
    for (const auto& radius : rRect.radii()) {
      EXPECT_EQ(radius, first);
    }
    EXPECT_NEAR(first.x, expectedX, 0.05f);
    EXPECT_NEAR(first.y, expectedY, 0.05f);
  };

  Path circularPath = {};
  circularPath.addRRect(RRect::MakeRectXY(rect, 30.3f, 30.3f));
  expectSimple(circularPath, 30.3f, 30.3f);

  struct TransformCase {
    Matrix matrix;
    float scaleX;
    float scaleY;
  };
  const std::vector<TransformCase> transforms = {
      {Matrix::MakeTrans(12345.678f, -9876.543f), 1.0f, 1.0f},
      {Matrix::MakeScale(1.37f), 1.37f, 1.37f},
      {Matrix::MakeScale(-1.37f, 1.37f), 1.37f, 1.37f},
      {Matrix::MakeAll(0.0f, -1.37f, 0.0f, 1.37f, 0.0f, 0.0f), 1.37f, 1.37f},
      {Matrix::MakeScale(1.37f, 0.83f), 1.37f, 0.83f},
  };
  for (const auto& item : transforms) {
    auto transformed = circularPath;
    transformed.transform(item.matrix);
    expectSimple(transformed, 30.3f * item.scaleX, 30.3f * item.scaleY);
  }

  auto roundTripped = circularPath;
  roundTripped.transform(Matrix::MakeScale(1.37f));
  roundTripped.transform(Matrix::MakeScale(1.0f / 1.37f));
  expectSimple(roundTripped, 30.3f, 30.3f);

  const auto largeRect = Rect::MakeXYWH(1000.0f, 2000.0f, 180.0f, 120.0f);
  Path nearUniform = {};
  nearUniform.addRRect(RRect::MakeRectRadii(
      largeRect, {{{30.3f, 30.3f}, {30.3005f, 30.3f}, {30.3f, 30.3f}, {30.3f, 30.3f}}}));
  RRect normalized = {};
  ASSERT_TRUE(nearUniform.isRRect(&normalized));
  EXPECT_EQ(normalized.type(), RRect::Type::Simple);
  for (const auto& radius : normalized.radii()) {
    EXPECT_EQ(radius, normalized.radii()[0]);
  }

  Path nearOval = {};
  nearOval.addRRect(RRect::MakeRectXY(largeRect, 89.9995f, 59.9995f));
  // The path is not an exact oval, but isRRect() normalizes near-oval radii to Type::Oval.
  EXPECT_FALSE(nearOval.isOval(nullptr));
  RRect oval = {};
  ASSERT_TRUE(nearOval.isRRect(&oval));
  EXPECT_EQ(oval.type(), RRect::Type::Oval);
  EXPECT_EQ(oval.radii()[0], (Point{90.0f, 60.0f}));

  Path complexPath = {};
  complexPath.addRRect(RRect::MakeRectRadii(
      largeRect, {{{30.3f, 30.3f}, {30.31f, 30.31f}, {30.3f, 30.3f}, {30.3f, 30.3f}}}));
  RRect complex = {};
  ASSERT_TRUE(complexPath.isRRect(&complex));
  EXPECT_EQ(complex.type(), RRect::Type::Complex);
  EXPECT_NEAR(complex.radii()[1].x, 30.31f, 0.01f);

  Path smoothPath = {};
  smoothPath.addRRect(RRect::MakeRectXY(rect, 30.3f, 30.3f, 0.5f));
  RRect smooth = {};
  ASSERT_TRUE(smoothPath.isRRect(&smooth));
  EXPECT_EQ(smooth.type(), RRect::Type::Simple);
  EXPECT_NEAR(smooth.smoothness(), 0.5f, 1e-6f);
  const auto smoothRadius = smooth.radii()[0];
  for (const auto& radius : smooth.radii()) {
    EXPECT_EQ(radius, smoothRadius);
  }
  EXPECT_NEAR(smoothRadius.x, 30.3f, 0.05f);
  EXPECT_NEAR(smoothRadius.y, 30.3f, 0.05f);
}

namespace {

int CountMoveVerbs(const Path& path) {
  int count = 0;
  for (const auto& segment : path) {
    if (segment.verb == PathVerb::Move) {
      count++;
    }
  }
  return count;
}

void AddOverlappingRects(Path* path) {
  path->addRect(Rect::MakeLTRB(400.0f, 0.0f, 600.0f, 1000.0f));
  path->addRect(Rect::MakeLTRB(0.0f, 400.0f, 1000.0f, 600.0f));
}

Path MakeNonFinitePath() {
  Path path = {};
  path.addRect(Rect::MakeWH(10, 10));
  path.moveTo(20, 20);
  path.cubicTo(std::numeric_limits<float>::infinity(), 20, 30, 30, 20, 30);
  path.close();
  path.setFillType(PathFillType::EvenOdd);
  return path;
}

void ExpectOverlappingRectsMerged(const Path& path) {
  EXPECT_EQ(path.getBounds(), Rect::MakeLTRB(0.0f, 0.0f, 1000.0f, 1000.0f));
  EXPECT_EQ(CountMoveVerbs(path), 1) << "overlapping contours must be merged into one";
  Path evenOdd = path;
  evenOdd.setFillType(PathFillType::EvenOdd);
  EXPECT_TRUE(evenOdd.contains(500.0f, 500.0f)) << "intersection must be filled";
  EXPECT_TRUE(evenOdd.contains(500.0f, 100.0f)) << "first contour lost";
  EXPECT_TRUE(evenOdd.contains(100.0f, 500.0f)) << "second contour lost";
}

}  // namespace

TGFX_TEST(PathTest, UnionIntoEmptyPathMergesOverlappingContours) {
  // Union with an empty path is how callers normalize an outline: the empty operand adds no area,
  // so the remaining path still needs the boolean pass that merges overlapping contours. Copying
  // its outline instead leaves both contours in place, and an even-odd fill would punch a hole
  // through their intersection.
  Path source = {};
  AddOverlappingRects(&source);

  Path normalized = {};
  ASSERT_TRUE(normalized.addPath(source, PathOp::Union));
  ASSERT_FALSE(normalized.isEmpty());
  ExpectOverlappingRectsMerged(normalized);
}

TGFX_TEST(PathTest, UnionWithEmptySourceMergesOverlappingContours) {
  // The empty operand can sit on either side: Union(A, empty) is still an outline normalization,
  // not an append that leaves A's overlapping contours alone.
  Path path = {};
  AddOverlappingRects(&path);

  ASSERT_TRUE(path.addPath(Path{}, PathOp::Union));
  ExpectOverlappingRectsMerged(path);
}

TGFX_TEST(PathTest, AccumulatedUnionKeepsDisjointPathsConcatenating) {
  // Area-only accumulators take the first outline as the base. Starting with a boolean pass would
  // leave an even-odd result behind, and every later Winding operand would run the boolean path
  // even when its bounds are disjoint, turning a linear accumulation into a super-linear one.
  Path path = {};
  for (int i = 0; i < 4; i++) {
    Path rect = {};
    rect.addRect(Rect::MakeXYWH(static_cast<float>(i) * 100.0f, 0.0f, 10.0f, 10.0f));
    ASSERT_TRUE(PathRef::AccumulateUnion(path, rect));
  }
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_EQ(CountMoveVerbs(path), 4) << "disjoint outlines must be appended, not merged";
}

TGFX_TEST(PathTest, AccumulatedUnionSkipsEmptyOperands) {
  Path path = {};
  ASSERT_TRUE(PathRef::AccumulateUnion(path, Path{}));
  EXPECT_TRUE(path.isEmpty()) << "an empty operand must not start the accumulation";
  Path rect = {};
  rect.addRect(Rect::MakeLTRB(0.0f, 0.0f, 10.0f, 10.0f));
  ASSERT_TRUE(PathRef::AccumulateUnion(path, rect));
  ASSERT_TRUE(PathRef::AccumulateUnion(path, Path{}));
  EXPECT_EQ(path.getFillType(), PathFillType::Winding);
  EXPECT_EQ(CountMoveVerbs(path), 1);

  Path inverseEmpty = {};
  inverseEmpty.toggleInverseFillType();
  Path plane = {};
  ASSERT_TRUE(PathRef::AccumulateUnion(plane, inverseEmpty));
  EXPECT_TRUE(plane.isInverseFillType()) << "an empty inverse operand fills the whole plane";
}

TGFX_TEST(PathTest, AccumulatedUnionSkipsZeroAreaSources) {
  std::vector<Path> sources(5);
  sources[0].moveTo(40, 40);
  sources[1].moveTo(40, 40);
  sources[1].lineTo(60, 40);
  sources[2].moveTo(40, 40);
  sources[2].lineTo(40, 60);
  sources[3].addRect(Rect::MakeXYWH(40, 40, 0, 20));
  sources[4].addRect(Rect::MakeXYWH(40, 40, 20, 0));
  for (auto fillType : {PathFillType::Winding, PathFillType::EvenOdd}) {
    for (auto& source : sources) {
      source.setFillType(fillType);
      ASSERT_FALSE(source.isEmpty());
      ASSERT_TRUE(source.getBounds().isEmpty());
      auto sourceBefore = source;
      Path path = {};
      auto emptyBefore = path;
      ASSERT_TRUE(PathRef::AccumulateUnion(path, source));
      EXPECT_TRUE(path.isSame(emptyBefore));
      for (int index = 0; index < 4; ++index) {
        Path rect = {};
        rect.addRect(Rect::MakeXYWH(index * 100, 0, 10, 10));
        ASSERT_TRUE(PathRef::AccumulateUnion(path, rect));
        auto before = path;
        auto bounds = path.getBounds();
        auto key = PathRef::GetUniqueKey(path);
        ASSERT_TRUE(PathRef::AccumulateUnion(path, source));
        EXPECT_TRUE(path.isSame(before));
        EXPECT_EQ(path.getBounds(), bounds);
        EXPECT_EQ(PathRef::GetUniqueKey(path), key);
        EXPECT_EQ(path.getFillType(), PathFillType::Winding);
        EXPECT_EQ(CountMoveVerbs(path), index + 1);
        EXPECT_TRUE(path.contains(static_cast<float>(index * 100 + 5), 5.0f));
      }
      EXPECT_TRUE(source.isSame(sourceBefore));
      EXPECT_EQ(source, sourceBefore);
    }
  }
}

TGFX_TEST(PathTest, AccumulatedUnionReplacesZeroAreaDestinations) {
  std::vector<Path> destinations(5);
  destinations[0].moveTo(40, 40);
  destinations[1].moveTo(40, 40);
  destinations[1].lineTo(60, 40);
  destinations[2].moveTo(40, 40);
  destinations[2].lineTo(40, 60);
  destinations[3].addRect(Rect::MakeXYWH(40, 40, 0, 20));
  destinations[4].addRect(Rect::MakeXYWH(40, 40, 20, 0));
  for (auto destinationFillType : {PathFillType::Winding, PathFillType::EvenOdd}) {
    for (auto sourceFillType : {PathFillType::Winding, PathFillType::EvenOdd}) {
      for (const auto& destination : destinations) {
        auto path = destination;
        path.setFillType(destinationFillType);
        ASSERT_FALSE(path.isEmpty());
        ASSERT_TRUE(path.getBounds().isEmpty());
        auto before = path;
        auto key = PathRef::GetUniqueKey(path);
        Path source = {};
        source.addRect(Rect::MakeWH(10, 10));
        source.setFillType(sourceFillType);
        auto sourceBefore = source;
        ASSERT_TRUE(PathRef::AccumulateUnion(path, source));
        EXPECT_EQ(path, source);
        EXPECT_EQ(path.getBounds(), Rect::MakeWH(10, 10));
        EXPECT_EQ(path.getFillType(), sourceFillType);
        EXPECT_NE(PathRef::GetUniqueKey(path), key);
        EXPECT_EQ(before.getBounds(), destination.getBounds());
        EXPECT_EQ(CountMoveVerbs(before), CountMoveVerbs(destination));
        EXPECT_EQ(before.getFillType(), destinationFillType);
        for (int index = 1; index < 4; ++index) {
          Path rect = {};
          rect.addRect(Rect::MakeXYWH(index * 100, 0, 10, 10));
          rect.setFillType(sourceFillType);
          ASSERT_TRUE(PathRef::AccumulateUnion(path, rect));
          EXPECT_EQ(path.getFillType(), sourceFillType);
          EXPECT_EQ(CountMoveVerbs(path), index + 1);
          EXPECT_TRUE(path.contains(static_cast<float>(index * 100 + 5), 5.0f));
        }
        EXPECT_TRUE(source.isSame(sourceBefore));
        EXPECT_EQ(source, sourceBefore);
        EXPECT_EQ(path.getBounds(), Rect::MakeLTRB(0, 0, 310, 10));
      }
    }
  }
}

TGFX_TEST(PathTest, AccumulatedUnionPreservesZeroAreaInverseFills) {
  for (auto fillType : {PathFillType::InverseWinding, PathFillType::InverseEvenOdd}) {
    Path inverse = {};
    inverse.moveTo(40, 40);
    inverse.lineTo(60, 40);
    inverse.setFillType(fillType);
    ASSERT_FALSE(inverse.isEmpty());
    ASSERT_TRUE(inverse.getBounds().isEmpty());
    auto inverseBefore = inverse;
    Path rect = {};
    rect.addRect(Rect::MakeWH(10, 10));
    auto destination = rect;
    ASSERT_TRUE(PathRef::AccumulateUnion(destination, inverse));
    EXPECT_TRUE(destination.isInverseFillType());
    EXPECT_TRUE(destination.contains(-100, -100));
    EXPECT_TRUE(destination.contains(100, 100));
    destination = inverse;
    ASSERT_TRUE(PathRef::AccumulateUnion(destination, rect));
    EXPECT_TRUE(destination.isInverseFillType());
    EXPECT_TRUE(destination.contains(-100, -100));
    EXPECT_TRUE(destination.contains(100, 100));
    destination = {};
    destination.moveTo(0, 20);
    destination.lineTo(20, 20);
    destination.setFillType(PathFillType::EvenOdd);
    ASSERT_TRUE(PathRef::AccumulateUnion(destination, inverse));
    EXPECT_EQ(destination, inverse);
    EXPECT_TRUE(destination.contains(-100, -100));
    EXPECT_TRUE(inverse.isSame(inverseBefore));
    EXPECT_EQ(inverse, inverseBefore);
  }
}

TGFX_TEST(PathTest, AccumulatedUnionDoesNotComputeSharedSourceBounds) {
  Path source = {};
  source.moveTo(0, 0);
  source.cubicTo(0, 20, 20, 20, 20, 0);
  source.close();
  auto sourceBefore = source;
  // MSVC has no equivalent of clang's -fno-access-control, so the bounds-cache check only runs
  // where the test target enables private access.
#ifdef TGFX_TEST_ACCESS_PRIVATE
  ASSERT_FALSE(PathRef::ReadAccess(source).hasComputedBounds());
#endif
  Path first = {};
  Path second = {};
  ASSERT_TRUE(PathRef::AccumulateUnion(first, source));
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_FALSE(PathRef::ReadAccess(source).hasComputedBounds());
#endif
  ASSERT_TRUE(PathRef::AccumulateUnion(second, source));
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_FALSE(PathRef::ReadAccess(source).hasComputedBounds());
#endif
  EXPECT_TRUE(source.isSame(sourceBefore));
  EXPECT_EQ(first, source);
  EXPECT_EQ(second, source);
  EXPECT_EQ(first.getBounds(), Rect::MakeWH(20, 20));
  EXPECT_EQ(second.getBounds(), Rect::MakeWH(20, 20));
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_FALSE(PathRef::ReadAccess(source).hasComputedBounds());
#endif
}

TGFX_TEST(PathTest, AccumulatedUnionRejectsNonFiniteFirstOperand) {
  auto source = MakeNonFinitePath();
  auto sourceBefore = source;
#ifdef TGFX_TEST_ACCESS_PRIVATE
  ASSERT_FALSE(PathRef::ReadAccess(source).hasComputedBounds());
#endif
  Path path = {};
  auto before = path;
  auto key = PathRef::GetUniqueKey(path);
  EXPECT_FALSE(PathRef::AccumulateUnion(path, source));
  EXPECT_TRUE(path.isEmpty());
  EXPECT_TRUE(path.isSame(before));
  EXPECT_EQ(PathRef::GetUniqueKey(path), key);
  EXPECT_EQ(source, sourceBefore);
  EXPECT_TRUE(source.isSame(sourceBefore));
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_FALSE(PathRef::ReadAccess(source).hasComputedBounds());
#endif

  Path valid = {};
  valid.addRect(Rect::MakeXYWH(100, 0, 10, 10));
  valid.setFillType(PathFillType::EvenOdd);
  EXPECT_TRUE(PathRef::AccumulateUnion(path, valid));
  EXPECT_TRUE(PathRef::ReadAccess(path).isFinite());
  EXPECT_EQ(path.getBounds(), Rect::MakeXYWH(100, 0, 10, 10));
  EXPECT_TRUE(path.contains(105, 5));
  EXPECT_FALSE(path.contains(5, 5));
}

TGFX_TEST(PathTest, FailedBooleanOperationsPreserveOperands) {
  auto source = MakeNonFinitePath();
  auto sourceBefore = source;
  auto sourceKey = PathRef::GetUniqueKey(source);
  for (auto op : {PathOp::Union, PathOp::Intersect, PathOp::Difference, PathOp::XOR}) {
    for (bool shared : {false, true}) {
      Path path = {};
      path.addRect(Rect::MakeWH(10, 10));
      auto bounds = path.getBounds();
      auto key = PathRef::GetUniqueKey(path);
      pk::SkPath before = PathRef::ReadAccess(path);
      Path sharedPath = {};
      if (shared) {
        sharedPath = path;
      }
      EXPECT_FALSE(path.addPath(source, op));
      EXPECT_EQ(PathRef::ReadAccess(path), before);
      EXPECT_EQ(path.getBounds(), bounds);
      EXPECT_EQ(PathRef::GetUniqueKey(path), key);
      if (shared) {
        EXPECT_TRUE(path.isSame(sharedPath));
      }
      EXPECT_EQ(source, sourceBefore);
      EXPECT_TRUE(source.isSame(sourceBefore));
      EXPECT_EQ(PathRef::GetUniqueKey(source), sourceKey);
    }
  }
}

TGFX_TEST(PathTest, FailedEmptyUnionsPreserveOperands) {
  for (bool emptyFirst : {false, true}) {
    auto path = emptyFirst ? Path{} : MakeNonFinitePath();
    auto source = emptyFirst ? MakeNonFinitePath() : Path{};
    path.setFillType(PathFillType::EvenOdd);
    source.setFillType(PathFillType::EvenOdd);
    auto before = path;
    auto sourceBefore = source;
    auto key = PathRef::GetUniqueKey(path);
    EXPECT_FALSE(path.addPath(source, PathOp::Union));
    EXPECT_EQ(path, before);
    EXPECT_TRUE(path.isSame(before));
    EXPECT_EQ(PathRef::GetUniqueKey(path), key);
    EXPECT_EQ(source, sourceBefore);
    EXPECT_TRUE(source.isSame(sourceBefore));
  }
}

TGFX_TEST(PathTest, FailedSelfBooleanOperationsPreservePath) {
  for (auto op : {PathOp::Union, PathOp::Intersect, PathOp::Difference, PathOp::XOR}) {
    auto path = MakeNonFinitePath();
    pk::SkPath before = PathRef::ReadAccess(path);
    auto key = PathRef::GetUniqueKey(path);
    EXPECT_FALSE(path.addPath(path, op));
    EXPECT_EQ(PathRef::ReadAccess(path), before);
    EXPECT_EQ(PathRef::GetUniqueKey(path), key);
  }
}

TGFX_TEST(PathTest, SelfBooleanOperationsUseOriginalOperands) {
  for (auto op : {PathOp::Union, PathOp::Intersect, PathOp::Difference, PathOp::XOR}) {
    Path path = {};
    path.addRect(Rect::MakeWH(10, 10));
    auto before = path;
    auto bounds = path.getBounds();
    ASSERT_TRUE(path.addPath(path, op));
    EXPECT_EQ(path.getFillType(), PathFillType::EvenOdd);
    if (op == PathOp::Union || op == PathOp::Intersect) {
      EXPECT_EQ(path.getBounds(), bounds);
      EXPECT_TRUE(path.contains(5, 5));
    } else {
      EXPECT_TRUE(path.isEmpty());
    }
    EXPECT_EQ(before.getFillType(), PathFillType::Winding);
    EXPECT_EQ(before.getBounds(), bounds);
    EXPECT_TRUE(before.contains(5, 5));
  }
}

TGFX_TEST(PathTest, SuccessfulBooleanUnionUpdatesSharedDestination) {
  Path path = {};
  path.addRect(Rect::MakeWH(10, 10));
  auto before = path;
  auto bounds = path.getBounds();
  auto key = PathRef::GetUniqueKey(path);
  Path source = {};
  source.addRect(Rect::MakeXYWH(5, 0, 10, 10));
  ASSERT_TRUE(path.addPath(source, PathOp::Union));
  EXPECT_EQ(path.getBounds(), Rect::MakeWH(15, 10));
  EXPECT_EQ(path.getFillType(), PathFillType::EvenOdd);
  EXPECT_NE(PathRef::GetUniqueKey(path), key);
  EXPECT_FALSE(path.isSame(before));
  EXPECT_EQ(before.getBounds(), bounds);
  EXPECT_EQ(before.getFillType(), PathFillType::Winding);
  EXPECT_EQ(PathRef::GetUniqueKey(before), key);
  EXPECT_EQ(source.getBounds(), Rect::MakeXYWH(5, 0, 10, 10));
}

TGFX_TEST(PathTest, UnionOfDisjointPathsStillConcatenates) {
  // Bounds separated by a strict gap on at least one axis are still concatenated, which keeps the
  // sources' rule instead of the even-odd result a boolean pass writes. Empty operands and bounds
  // that merely touch still need the boolean pass.
  Path path = {};
  path.addRect(Rect::MakeLTRB(0.0f, 0.0f, 10.0f, 10.0f));
  Path far = {};
  far.addRect(Rect::MakeLTRB(100.0f, 0.0f, 110.0f, 10.0f));

  ASSERT_TRUE(path.addPath(far, PathOp::Union));
  EXPECT_EQ(path.getFillType(), PathFillType::Winding) << "a boolean pass would report EvenOdd";
  EXPECT_EQ(path.getBounds(), Rect::MakeLTRB(0.0f, 0.0f, 110.0f, 10.0f));
  EXPECT_EQ(CountMoveVerbs(path), 2) << "both disjoint outlines must survive";
}

TGFX_TEST(PathTest, UnionOfEdgeTouchingPathsMergesIntoOneContour) {
  // Bounds that merely touch still describe areas that meet along an edge. Appending them would
  // keep that shared edge as an internal contour, which a centered stroke then turns into a
  // visible seam, so the boolean pass has to merge them.
  Path path = {};
  path.addRect(Rect::MakeLTRB(0.0f, 0.0f, 100.0f, 100.0f));
  Path below = {};
  below.addRect(Rect::MakeLTRB(0.0f, 100.0f, 100.0f, 200.0f));
  ASSERT_EQ(path.getFillType(), PathFillType::Winding);
  ASSERT_EQ(below.getFillType(), PathFillType::Winding);

  ASSERT_TRUE(path.addPath(below, PathOp::Union));
  EXPECT_EQ(path.getBounds(), Rect::MakeLTRB(0.0f, 0.0f, 100.0f, 200.0f));
  EXPECT_EQ(CountMoveVerbs(path), 1) << "edge-touching outlines must be merged into one";
}

static Path MakeMergeRect(float x, float y, float width = 100, float height = 100) {
  Path path;
  path.addRect(Rect::MakeXYWH(x, y, width, height));
  return path;
}

TGFX_TEST(PathTest, MergeOfAdjacentRectsHasOneInnerStroke) {
  auto first = MakeMergeRect(0, 0);
  auto middle = MakeMergeRect(100, 0);
  auto last = MakeMergeRect(200, 0);
  for (auto fillType : {PathFillType::Winding, PathFillType::EvenOdd}) {
    first.setFillType(fillType);
    middle.setFillType(fillType);
    last.setFillType(fillType);
    auto merged = Path::Merge({last, first, middle});
    ASSERT_TRUE(merged.has_value());
    EXPECT_EQ(CountMoveVerbs(*merged), 1);
    const auto rect = MakeMergeRect(0, 0, 300, 100);
    auto expected = rect;
    auto actual = *merged;
    Stroke stroke(4);
    ASSERT_TRUE(stroke.applyToPath(&expected));
    ASSERT_TRUE(stroke.applyToPath(&actual));
    ASSERT_TRUE(expected.addPath(rect, PathOp::Intersect));
    ASSERT_TRUE(actual.addPath(*merged, PathOp::Intersect));
    ASSERT_TRUE(actual.addPath(expected, PathOp::XOR));
    EXPECT_TRUE(actual.isEmpty());
  }
}

TGFX_TEST(PathTest, MergeOfOverlappingAndTouchingBoundsUsesUnionOutline) {
  // The first pair overlaps. The third rectangle shares an edge on the non-sweep axis.
  auto merged =
      Path::Merge({MakeMergeRect(0, 0), MakeMergeRect(20, 0), MakeMergeRect(40, 100, 400, 50)});
  ASSERT_TRUE(merged.has_value());
  EXPECT_EQ(CountMoveVerbs(*merged), 1);
  EXPECT_TRUE(merged->contains(50, 50));
  EXPECT_TRUE(merged->contains(400, 125));

  auto corner = Path::Merge({MakeMergeRect(0, 0), MakeMergeRect(20, 0), MakeMergeRect(120, 100)});
  ASSERT_TRUE(corner.has_value());
  EXPECT_TRUE(corner->contains(50, 50));
  EXPECT_TRUE(corner->contains(170, 150));
  EXPECT_FALSE(corner->contains(170, 50));
  EXPECT_EQ(CountMoveVerbs(*corner), 2);
}

TGFX_TEST(PathTest, MergeOfTrianglesWithSharedDiagonalHasSquareStroke) {
  Path first;
  first.moveTo(0, 0);
  first.lineTo(100, 0);
  first.lineTo(0, 100);
  first.close();
  Path second;
  second.moveTo(100, 100);
  second.lineTo(0, 100);
  second.lineTo(100, 0);
  second.close();

  const Stroke stroke(4);
  auto squareStroke = MakeMergeRect(0, 0);
  ASSERT_TRUE(stroke.applyToPath(&squareStroke));
  for (auto fillType : {PathFillType::Winding, PathFillType::EvenOdd}) {
    SCOPED_TRACE(static_cast<int>(fillType));
    first.setFillType(fillType);
    second.setFillType(fillType);
    auto inside = MakeMergeRect(0, 0, 10, 10);
    inside.setFillType(fillType);
    for (const auto& paths : {std::vector<Path>{first, second}, {first, inside, second}}) {
      SCOPED_TRACE(paths.size());
      auto merged = Path::Merge(paths);
      ASSERT_TRUE(merged.has_value());
      EXPECT_EQ(CountMoveVerbs(*merged), 1);
      auto outlineStroke = *merged;
      ASSERT_TRUE(stroke.applyToPath(&outlineStroke));
      EXPECT_FALSE(outlineStroke.contains(50, 50));
      ASSERT_TRUE(outlineStroke.addPath(squareStroke, PathOp::XOR));
      EXPECT_TRUE(outlineStroke.isEmpty());
    }
  }
}

TGFX_TEST(PathTest, MergePreservesSourceContoursWhenAllowed) {
  auto first = MakeMergeRect(0, 0);
  for (auto offset : {50.0f, 101.0f}) {
    auto second = MakeMergeRect(offset, 0);
    auto expected = second;
    expected.addPath(first);
    auto merged = Path::Merge({second, first});
    ASSERT_TRUE(merged.has_value());
    EXPECT_EQ(*merged, expected);
  }
}

namespace {

constexpr float ConicRootWeight = 0.70710678f;

struct PathSegmentSummary {
  PathVerb verb = PathVerb::Done;
  Point point = {};
  Point control = {};
  float conicWeight = 0.0f;
};

PathSegmentSummary MakePathSegmentSummary(PathVerb verb, const Point& point,
                                          const Point& control = Point::Zero(),
                                          float conicWeight = 0.0f) {
  PathSegmentSummary summary = {};
  summary.verb = verb;
  summary.point = point;
  summary.control = control;
  summary.conicWeight = conicWeight;
  return summary;
}

PathSegmentSummary SummarizeSegment(const Path::Segment& segment) {
  auto summary = PathSegmentSummary{};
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

std::vector<PathSegmentSummary> SummarizePath(const Path& path) {
  auto summaries = std::vector<PathSegmentSummary>{};
  for (const auto& segment : path) {
    summaries.push_back(SummarizeSegment(segment));
  }
  return summaries;
}

void ExpectPathSummary(const Path& path, const std::vector<PathSegmentSummary>& expected) {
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

float PolygonArea2(const Path& path) {
  auto points = std::vector<Point>{};
  for (const auto& summary : SummarizePath(path)) {
    if (summary.verb != PathVerb::Close && summary.verb != PathVerb::Done) {
      points.push_back(summary.point);
    }
  }
  float area = 0.0f;
  for (size_t index = 0; index < points.size(); ++index) {
    const auto& current = points[index];
    const auto& next = points[(index + 1) % points.size()];
    area += current.x * next.y - next.x * current.y;
  }
  return area;
}

void ExpectRRectRadii(const Rect& rect, const std::array<Point, 4>& radii,
                      const std::array<Point, 4>& expected, RRect::Type type) {
  const auto rrect = RRect::MakeRectRadii(rect, radii);
  EXPECT_EQ(rrect.rect(), rect.makeSorted());
  EXPECT_EQ(rrect.type(), type);
  for (size_t index = 0; index < expected.size(); ++index) {
    EXPECT_NEAR(rrect.radii()[index].x, expected[index].x, 1e-3f) << index;
    EXPECT_NEAR(rrect.radii()[index].y, expected[index].y, 1e-3f) << index;
  }
  std::array<Point, 4> normalized = {};
  ASSERT_TRUE(NormalizeRRectRadii(rect.makeSorted(), radii, &normalized));
  for (size_t index = 0; index < expected.size(); ++index) {
    EXPECT_FLOAT_EQ(normalized[index].x, rrect.radii()[index].x) << index;
    EXPECT_FLOAT_EQ(normalized[index].y, rrect.radii()[index].y) << index;
  }
}

void ExpectRectangleOutlineFails(const Point& center, const Size& size,
                                 const std::array<float, 4>& roundness, bool reversed = false) {
  Path outPath = {};
  outPath.addRect(Rect::MakeWH(10, 10));
  auto before = outPath;
  EXPECT_FALSE(MakeRectangleOutline(center, size, roundness, reversed, &outPath));
  EXPECT_EQ(outPath, before);
  EXPECT_TRUE(outPath.isSame(before));
}

Path MakeBentCornerPath(float endY) {
  Path path = {};
  path.moveTo(0, 0);
  path.lineTo(100, 0);
  path.lineTo(100, endY);
  return path;
}

}  // namespace

TGFX_TEST(PathTest, RectangleOutlinePreciseGeometry) {
  const std::array<float, 4> sharp = {0, 0, 0, 0};
  Path clockwise = {};
  ASSERT_TRUE(
      MakeRectangleOutline(Point::Make(100, 100), Size::Make(80, 80), sharp, false, &clockwise));
  ExpectPathSummary(clockwise, {
                                   MakePathSegmentSummary(PathVerb::Move, {140, 60}),
                                   MakePathSegmentSummary(PathVerb::Line, {140, 140}),
                                   MakePathSegmentSummary(PathVerb::Line, {60, 140}),
                                   MakePathSegmentSummary(PathVerb::Line, {60, 60}),
                                   MakePathSegmentSummary(PathVerb::Line, {140, 60}),
                                   MakePathSegmentSummary(PathVerb::Close, Point::Zero()),
                               });
  EXPECT_EQ(clockwise.getBounds(), Rect::MakeLTRB(60, 60, 140, 140));
  Rect rect = {};
  bool closed = false;
  bool reversed = false;
  ASSERT_TRUE(clockwise.isRect(&rect, &closed, &reversed));
  EXPECT_EQ(rect, Rect::MakeLTRB(60, 60, 140, 140));
  EXPECT_TRUE(closed);
  EXPECT_FALSE(reversed);

  Path counterClockwise = {};
  ASSERT_TRUE(MakeRectangleOutline(Point::Make(100, 100), Size::Make(80, 80), sharp, true,
                                   &counterClockwise));
  ExpectPathSummary(counterClockwise, {
                                          MakePathSegmentSummary(PathVerb::Move, {140, 60}),
                                          MakePathSegmentSummary(PathVerb::Line, {60, 60}),
                                          MakePathSegmentSummary(PathVerb::Line, {60, 140}),
                                          MakePathSegmentSummary(PathVerb::Line, {140, 140}),
                                          MakePathSegmentSummary(PathVerb::Line, {140, 60}),
                                          MakePathSegmentSummary(PathVerb::Close, Point::Zero()),
                                      });
  EXPECT_EQ(counterClockwise.getBounds(), Rect::MakeLTRB(60, 60, 140, 140));
  ASSERT_TRUE(counterClockwise.isRect(&rect, &closed, &reversed));
  EXPECT_TRUE(closed);
  EXPECT_TRUE(reversed);

  Path wide = {};
  ASSERT_TRUE(MakeRectangleOutline(Point::Make(50, 30), Size::Make(100, 40), sharp, false, &wide));
  ExpectPathSummary(wide, {
                              MakePathSegmentSummary(PathVerb::Move, {100, 10}),
                              MakePathSegmentSummary(PathVerb::Line, {100, 50}),
                              MakePathSegmentSummary(PathVerb::Line, {0, 50}),
                              MakePathSegmentSummary(PathVerb::Line, {0, 10}),
                              MakePathSegmentSummary(PathVerb::Line, {100, 10}),
                              MakePathSegmentSummary(PathVerb::Close, Point::Zero()),
                          });
  EXPECT_EQ(wide.getBounds(), Rect::MakeLTRB(0, 10, 100, 50));

  const std::array<float, 4> roundness = {10, 20, 30, 40};
  Path rounded = {};
  ASSERT_TRUE(
      MakeRectangleOutline(Point::Make(100, 100), Size::Make(80, 80), roundness, false, &rounded));
  ExpectPathSummary(
      rounded, {
                   MakePathSegmentSummary(PathVerb::Move, {140, 80}),
                   MakePathSegmentSummary(PathVerb::Line, {140, 110}),
                   MakePathSegmentSummary(PathVerb::Conic, {110, 140}, {140, 140}, ConicRootWeight),
                   MakePathSegmentSummary(PathVerb::Line, {100, 140}),
                   MakePathSegmentSummary(PathVerb::Conic, {60, 100}, {60, 140}, ConicRootWeight),
                   MakePathSegmentSummary(PathVerb::Line, {60, 70}),
                   MakePathSegmentSummary(PathVerb::Conic, {70, 60}, {60, 60}, ConicRootWeight),
                   MakePathSegmentSummary(PathVerb::Line, {120, 60}),
                   MakePathSegmentSummary(PathVerb::Conic, {140, 80}, {140, 60}, ConicRootWeight),
                   MakePathSegmentSummary(PathVerb::Close, Point::Zero()),
               });
  EXPECT_EQ(rounded.getBounds(), Rect::MakeLTRB(60, 60, 140, 140));
  RRect roundedRRect = {};
  ASSERT_TRUE(rounded.isRRect(&roundedRRect));
  EXPECT_EQ(roundedRRect.rect(), Rect::MakeLTRB(60, 60, 140, 140));
  EXPECT_EQ(roundedRRect.type(), RRect::Type::Complex);
  for (size_t index = 0; index < roundness.size(); ++index) {
    EXPECT_EQ(roundedRRect.radii()[index], Point::Make(roundness[index], roundness[index]));
  }

  Path roundedReversed = {};
  ASSERT_TRUE(MakeRectangleOutline(Point::Make(100, 100), Size::Make(80, 80), roundness, true,
                                   &roundedReversed));
  ExpectPathSummary(
      roundedReversed,
      {
          MakePathSegmentSummary(PathVerb::Move, {140, 80}),
          MakePathSegmentSummary(PathVerb::Conic, {120, 60}, {140, 60}, ConicRootWeight),
          MakePathSegmentSummary(PathVerb::Line, {70, 60}),
          MakePathSegmentSummary(PathVerb::Conic, {60, 70}, {60, 60}, ConicRootWeight),
          MakePathSegmentSummary(PathVerb::Line, {60, 100}),
          MakePathSegmentSummary(PathVerb::Conic, {100, 140}, {60, 140}, ConicRootWeight),
          MakePathSegmentSummary(PathVerb::Line, {110, 140}),
          MakePathSegmentSummary(PathVerb::Conic, {140, 110}, {140, 140}, ConicRootWeight),
          MakePathSegmentSummary(PathVerb::Line, {140, 80}),
          MakePathSegmentSummary(PathVerb::Close, Point::Zero()),
      });
  EXPECT_GT(PolygonArea2(rounded), 0.0f);
  EXPECT_LT(PolygonArea2(roundedReversed), 0.0f);
}

TGFX_TEST(PathTest, RectangleOutlineNormalizedRadiiAndExtent) {
  Path oversized = {};
  ASSERT_TRUE(MakeRectangleOutline(Point::Make(100, 100), Size::Make(80, 80), {50, 50, 50, 50},
                                   false, &oversized));
  Rect ovalBounds = {};
  EXPECT_TRUE(oversized.isOval(&ovalBounds));
  EXPECT_EQ(ovalBounds, Rect::MakeLTRB(60, 60, 140, 140));

  Path overflowed = {};
  ASSERT_TRUE(MakeRectangleOutline(Point::Make(100, 100), Size::Make(80, 80), {20, 70, 30, 30},
                                   false, &overflowed));
  RRect overflowRRect = {};
  ASSERT_TRUE(overflowed.isRRect(&overflowRRect));
  EXPECT_EQ(overflowRRect.rect(), Rect::MakeLTRB(60, 60, 140, 140));
  EXPECT_EQ(overflowRRect.type(), RRect::Type::Complex);
  EXPECT_NEAR(overflowRRect.radii()[0].x, 16.0f, 1e-3f);
  EXPECT_NEAR(overflowRRect.radii()[1].x, 56.0f, 1e-3f);
  EXPECT_NEAR(overflowRRect.radii()[2].x, 24.0f, 1e-3f);
  EXPECT_NEAR(overflowRRect.radii()[3].x, 24.0f, 1e-3f);

  Path negativeRadius = {};
  ASSERT_TRUE(MakeRectangleOutline(Point::Make(100, 100), Size::Make(80, 80), {-10, 20, 0, -5},
                                   false, &negativeRadius));
  RRect negativeRRect = {};
  ASSERT_TRUE(negativeRadius.isRRect(&negativeRRect));
  EXPECT_EQ(negativeRRect.type(), RRect::Type::Complex);
  EXPECT_EQ(negativeRRect.radii()[0], Point::Zero());
  EXPECT_EQ(negativeRRect.radii()[1], Point::Make(20, 20));
  EXPECT_EQ(negativeRRect.radii()[2], Point::Zero());
  EXPECT_EQ(negativeRRect.radii()[3], Point::Zero());

  Path flushToZero = {};
  ASSERT_TRUE(MakeRectangleOutline(Point::Make(0, 0), Size::Make(40000000.0f, 40000000.0f),
                                   {16777216.0f, 1.0f, 50.0f, 50.0f}, false, &flushToZero));
  RRect flushRRect = {};
  ASSERT_TRUE(flushToZero.isRRect(&flushRRect));
  EXPECT_NEAR(flushRRect.radii()[0].x, 16777216.0f, 1.0f);
  EXPECT_EQ(flushRRect.radii()[1], Point::Zero());
  EXPECT_NEAR(flushRRect.radii()[2].x, 50.0f, 1e-3f);
  EXPECT_NEAR(flushRRect.radii()[3].x, 50.0f, 1e-3f);

  const std::vector<Size> clampedSizes = {Size::Make(0, 0), Size::Make(-10, -20),
                                          Size::Make(1e-4f, 2e-3f)};
  for (const auto& size : clampedSizes) {
    Path path = {};
    ASSERT_TRUE(MakeRectangleOutline(Point::Zero(), size, {0, 0, 0, 0}, false, &path));
    const auto bounds = path.getBounds();
    EXPECT_NEAR(bounds.width(), 0.005f, 1e-5f);
    EXPECT_NEAR(bounds.height(), 0.005f, 1e-5f);
    EXPECT_NEAR(bounds.left, -0.0025f, 1e-5f);
    EXPECT_NEAR(bounds.right, 0.0025f, 1e-5f);
    EXPECT_NEAR(bounds.top, -0.0025f, 1e-5f);
    EXPECT_NEAR(bounds.bottom, 0.0025f, 1e-5f);
    const auto summaries = SummarizePath(path);
    ASSERT_EQ(summaries.size(), 6U);
    EXPECT_EQ(summaries[0].verb, PathVerb::Move);
    ExpectPointNear(summaries[0].point, {0.0025f, -0.0025f}, 1e-5f);
    EXPECT_EQ(summaries[1].verb, PathVerb::Line);
    ExpectPointNear(summaries[1].point, {0.0025f, 0.0025f}, 1e-5f);
    ExpectPointNear(summaries[2].point, {-0.0025f, 0.0025f}, 1e-5f);
    ExpectPointNear(summaries[3].point, {-0.0025f, -0.0025f}, 1e-5f);
    ExpectPointNear(summaries[4].point, {0.0025f, -0.0025f}, 1e-5f);
    EXPECT_EQ(summaries[5].verb, PathVerb::Close);
  }

  {
    Path path = {};
    ASSERT_TRUE(MakeRectangleOutline(Point::Zero(), Size::Make(0, 80), {0, 0, 0, 0}, false, &path));
    const auto bounds = path.getBounds();
    EXPECT_NEAR(bounds.width(), 0.005f, 1e-5f);
    EXPECT_NEAR(bounds.height(), 80.0f, 1e-5f);
    EXPECT_NEAR(bounds.left, -0.0025f, 1e-5f);
    EXPECT_NEAR(bounds.right, 0.0025f, 1e-5f);
    EXPECT_NEAR(bounds.top, -40.0f, 1e-5f);
    EXPECT_NEAR(bounds.bottom, 40.0f, 1e-5f);
    const auto summaries = SummarizePath(path);
    ASSERT_EQ(summaries.size(), 6U);
    EXPECT_EQ(summaries[0].verb, PathVerb::Move);
    ExpectPointNear(summaries[0].point, {0.0025f, -40.0f}, 1e-5f);
    EXPECT_EQ(summaries[1].verb, PathVerb::Line);
    ExpectPointNear(summaries[1].point, {0.0025f, 40.0f}, 1e-5f);
    ExpectPointNear(summaries[2].point, {-0.0025f, 40.0f}, 1e-5f);
    ExpectPointNear(summaries[3].point, {-0.0025f, -40.0f}, 1e-5f);
    ExpectPointNear(summaries[4].point, {0.0025f, -40.0f}, 1e-5f);
    EXPECT_EQ(summaries[5].verb, PathVerb::Close);
  }

  Path finiteSize = {};
  ASSERT_TRUE(
      MakeRectangleOutline(Point::Zero(), Size::Make(20, 10), {0, 0, 0, 0}, false, &finiteSize));
  EXPECT_EQ(finiteSize.getBounds(), Rect::MakeLTRB(-10, -5, 10, 5));
}

TGFX_TEST(PathTest, RectangleOutlineRejectsInvalidInput) {
  const auto nan = std::numeric_limits<float>::quiet_NaN();
  const auto inf = std::numeric_limits<float>::infinity();
  const auto maxValue = std::numeric_limits<float>::max();
  const std::array<float, 4> sharp = {0, 0, 0, 0};
  const std::vector<Point> invalidCenters = {Point::Make(nan, 100.0f), Point::Make(100.0f, nan),
                                             Point::Make(inf, 100.0f), Point::Make(0.0f, -inf)};
  for (const auto& center : invalidCenters) {
    ExpectRectangleOutlineFails(center, Size::Make(80, 80), sharp);
    ExpectRectangleOutlineFails(center, Size::Make(80, 80), sharp, true);
  }
  const std::vector<Size> invalidSizes = {Size::Make(nan, 80), Size::Make(80, nan),
                                          Size::Make(inf, 80), Size::Make(80, -inf)};
  for (const auto& size : invalidSizes) {
    ExpectRectangleOutlineFails(Point::Make(100, 100), size, sharp);
  }
  for (size_t index = 0; index < sharp.size(); ++index) {
    auto nanRoundness = sharp;
    nanRoundness[index] = nan;
    ExpectRectangleOutlineFails(Point::Make(100, 100), Size::Make(80, 80), nanRoundness);
    auto infRoundness = sharp;
    infRoundness[index] = inf;
    ExpectRectangleOutlineFails(Point::Make(100, 100), Size::Make(80, 80), infRoundness);
  }
  ExpectRectangleOutlineFails(Point::Make(maxValue, 0.0f), Size::Make(maxValue, 10.0f), sharp);
  Path sentinel = {};
  sentinel.addRect(Rect::MakeWH(10, 10));
  auto before = sentinel;
  EXPECT_FALSE(
      MakeRectangleOutline(Point::Make(100, 100), Size::Make(80, 80), sharp, false, nullptr));
  EXPECT_EQ(sentinel, before);
}

TGFX_TEST(PathTest, RRectRadiiNormalizationAndTypes) {
  const Rect rect = Rect::MakeWH(100, 100);
  ExpectRRectRadii(rect, {{{0, 0}, {0, 0}, {0, 0}, {0, 0}}}, {{{0, 0}, {0, 0}, {0, 0}, {0, 0}}},
                   RRect::Type::Rect);
  ExpectRRectRadii(rect, {{{10, 10}, {10, 10}, {10, 10}, {10, 10}}},
                   {{{10, 10}, {10, 10}, {10, 10}, {10, 10}}}, RRect::Type::Simple);
  ExpectRRectRadii(rect, {{{10, 10}, {20, 20}, {30, 30}, {40, 40}}},
                   {{{10, 10}, {20, 20}, {30, 30}, {40, 40}}}, RRect::Type::Complex);
  ExpectRRectRadii(rect, {{{10, 30}, {20, 40}, {30, 10}, {40, 20}}},
                   {{{10, 30}, {20, 40}, {30, 10}, {40, 20}}}, RRect::Type::Complex);
  ExpectRRectRadii(rect, {{{60, 60}, {60, 60}, {60, 60}, {60, 60}}},
                   {{{50, 50}, {50, 50}, {50, 50}, {50, 50}}}, RRect::Type::Oval);
  const Rect wide = Rect::MakeWH(100, 50);
  ExpectRRectRadii(wide, {{{60, 40}, {60, 40}, {60, 40}, {60, 40}}},
                   {{{37.5f, 25}, {37.5f, 25}, {37.5f, 25}, {37.5f, 25}}}, RRect::Type::Simple);
  ExpectRRectRadii(rect, {{{-1, 20}, {20, 20}, {30, -5}, {40, 40}}},
                   {{{0, 0}, {20, 20}, {0, 0}, {40, 40}}}, RRect::Type::Complex);
  ExpectRRectRadii(rect, {{{10, -1}, {20, 10}, {30, 20}, {40, 30}}},
                   {{{0, 0}, {20, 10}, {30, 20}, {40, 30}}}, RRect::Type::Complex);
  ExpectRRectRadii(rect, {{{0, 10}, {20, 20}, {30, 30}, {40, 40}}},
                   {{{0, 0}, {20, 20}, {30, 30}, {40, 40}}}, RRect::Type::Complex);
  ExpectRRectRadii(Rect::MakeLTRB(10, 20, 0, 0), {{{5, 5}, {5, 5}, {5, 5}, {5, 5}}},
                   {{{5, 5}, {5, 5}, {5, 5}, {5, 5}}}, RRect::Type::Simple);

  const Rect huge = Rect::MakeWH(40000000.0f, 1000.0f);
  ExpectRRectRadii(huge, {{{16777216.0f, 10}, {1, 50}, {50, 50}, {50, 50}}},
                   {{{16777216.0f, 10}, {0, 0}, {50, 50}, {50, 50}}}, RRect::Type::Complex);
  ExpectRRectRadii(huge, {{{1, 10}, {16777216.0f, 50}, {50, 50}, {50, 50}}},
                   {{{0, 0}, {16777216.0f, 50}, {50, 50}, {50, 50}}}, RRect::Type::Complex);

  const auto nan = std::numeric_limits<float>::quiet_NaN();
  const auto maxValue = std::numeric_limits<float>::max();
  const auto invalidRRect = RRect::MakeRectRadii(rect, {{{nan, 10}, {10, 10}, {10, 10}, {10, 10}}});
  EXPECT_EQ(invalidRRect.rect(), rect);
  EXPECT_EQ(invalidRRect.type(), RRect::Type::Complex);
  EXPECT_EQ(invalidRRect.radii()[0], Point::Zero());
  for (size_t index = 1; index < 4; index++) {
    EXPECT_EQ(invalidRRect.radii()[index], Point::Make(10, 10));
  }

  const std::array<Point, 4> validRadii = {{{10, 10}, {10, 10}, {10, 10}, {10, 10}}};
  std::array<Point, 4> outRadii = {{{7, 7}, {7, 7}, {7, 7}, {7, 7}}};
  const auto outBefore = outRadii;
  EXPECT_FALSE(NormalizeRRectRadii(rect, validRadii, nullptr));
  EXPECT_FALSE(NormalizeRRectRadii(rect, {{{nan, 10}, {10, 10}, {10, 10}, {10, 10}}}, &outRadii));
  EXPECT_TRUE(outRadii == outBefore);
  EXPECT_FALSE(NormalizeRRectRadii(Rect::MakeLTRB(-maxValue, 0.0f, maxValue, 100.0f), validRadii,
                                   &outRadii));
  EXPECT_TRUE(outRadii == outBefore);

  auto oval = RRect::MakeOval(Rect::MakeWH(100, 50));
  ASSERT_EQ(oval.type(), RRect::Type::Oval);
  oval.scale(2.0f, 4.0f);
  EXPECT_EQ(oval.rect(), Rect::MakeWH(200, 200));
  EXPECT_EQ(oval.type(), RRect::Type::Oval);
  for (const auto& radius : oval.radii()) {
    EXPECT_EQ(radius, Point::Make(100, 100));
  }
  auto simple = RRect::MakeRectXY(Rect::MakeXYWH(10, 20, 100, 50), 10, 5);
  ASSERT_EQ(simple.type(), RRect::Type::Simple);
  simple.scale(0.5f, 2.0f);
  EXPECT_EQ(simple.rect(), Rect::MakeXYWH(5, 40, 50, 100));
  EXPECT_EQ(simple.type(), RRect::Type::Simple);
  for (const auto& radius : simple.radii()) {
    EXPECT_EQ(radius, Point::Make(5, 10));
  }
  simple.offset(3, 4);
  EXPECT_EQ(simple.rect(), Rect::MakeXYWH(8, 44, 50, 100));
  EXPECT_EQ(simple.type(), RRect::Type::Simple);
  for (const auto& radius : simple.radii()) {
    EXPECT_EQ(radius, Point::Make(5, 10));
  }
}

TGFX_TEST(PathTest, StrokeCoveragePathCrossingSegmentsKeepOverlap) {
  Path cross = {};
  cross.moveTo(-10, 0);
  cross.lineTo(10, 0);
  cross.moveTo(0, -10);
  cross.lineTo(0, 10);
  const Stroke stroke(4);
  Path coverage = {};
  ASSERT_EQ(BuildStrokeCoveragePath(stroke, cross, nullptr, StrokeAlign::Center, &coverage),
            StrokeCoverageResult::Built);
  EXPECT_EQ(coverage.getBounds(), Rect::MakeLTRB(-10, -10, 10, 10));
  EXPECT_TRUE(coverage.contains(0, 0)) << "overlapping stroke arms must stay filled";
  EXPECT_TRUE(coverage.contains(0, 1)) << "overlap near the center lost";
  EXPECT_TRUE(coverage.contains(-8, 0)) << "horizontal arm lost";
  EXPECT_TRUE(coverage.contains(0, 8)) << "vertical arm lost";
  EXPECT_FALSE(coverage.contains(5, 5)) << "diagonal outside both arms filled";
  EXPECT_FALSE(coverage.contains(20, 0)) << "area past the horizontal cap filled";
  EXPECT_FALSE(coverage.contains(0, -20)) << "area past the vertical cap filled";
}

TGFX_TEST(PathTest, StrokeCoveragePathAlignCoversRectangleBands) {
  Path rect = {};
  rect.addRect(Rect::MakeWH(100, 100));
  const Stroke stroke(4);

  Path center = {};
  ASSERT_EQ(BuildStrokeCoveragePath(stroke, rect, nullptr, StrokeAlign::Center, &center),
            StrokeCoverageResult::Built);
  EXPECT_TRUE(center.contains(1, 50));
  EXPECT_TRUE(center.contains(50, 1));
  EXPECT_TRUE(center.contains(-1, 50));
  EXPECT_TRUE(center.contains(50, -1));
  EXPECT_FALSE(center.contains(10, 50));
  EXPECT_FALSE(center.contains(50, 50));
  EXPECT_FALSE(center.contains(110, 50));

  Path inside = {};
  ASSERT_EQ(BuildStrokeCoveragePath(stroke, rect, nullptr, StrokeAlign::Inside, &inside),
            StrokeCoverageResult::Built);
  EXPECT_TRUE(inside.contains(1, 50));
  EXPECT_TRUE(inside.contains(50, 1));
  EXPECT_TRUE(inside.contains(3, 3));
  EXPECT_FALSE(inside.contains(10, 50));
  EXPECT_FALSE(inside.contains(50, 50));
  EXPECT_FALSE(inside.contains(-1, 50));
  EXPECT_FALSE(inside.contains(50, -1));
  EXPECT_FALSE(inside.contains(101, 50));

  Path outside = {};
  ASSERT_EQ(BuildStrokeCoveragePath(stroke, rect, nullptr, StrokeAlign::Outside, &outside),
            StrokeCoverageResult::Built);
  EXPECT_TRUE(outside.contains(-1, 50));
  EXPECT_TRUE(outside.contains(50, -1));
  EXPECT_TRUE(outside.contains(101, 50));
  EXPECT_TRUE(outside.contains(50, 101));
  EXPECT_TRUE(outside.contains(-3, -3));
  EXPECT_FALSE(outside.contains(1, 50));
  EXPECT_FALSE(outside.contains(50, 1));
  EXPECT_FALSE(outside.contains(3, 3));
  EXPECT_FALSE(outside.contains(50, 50));
  EXPECT_FALSE(outside.contains(-5, 50));
  EXPECT_FALSE(outside.contains(105, 50));
}

TGFX_TEST(PathTest, StrokeCoveragePathEmptyAndFailedPreserveOutput) {
  Path rect = {};
  rect.addRect(Rect::MakeWH(100, 100));
  Path empty = {};
  Path sentinel = {};
  sentinel.addRect(Rect::MakeWH(10, 10));
  auto before = sentinel;
  Path output = sentinel;

  EXPECT_EQ(BuildStrokeCoveragePath(Stroke(4), rect, nullptr, StrokeAlign::Center, nullptr),
            StrokeCoverageResult::Failed);
  EXPECT_EQ(BuildStrokeCoveragePath(Stroke(0.0f), rect, nullptr, StrokeAlign::Center, &output),
            StrokeCoverageResult::Empty);
  EXPECT_EQ(output, before);
  EXPECT_TRUE(output.isSame(before));

  output = sentinel;
  EXPECT_EQ(BuildStrokeCoveragePath(Stroke(4), empty, nullptr, StrokeAlign::Inside, &output),
            StrokeCoverageResult::Empty);
  EXPECT_EQ(output, before);
  EXPECT_TRUE(output.isSame(before));

  const auto nan = std::numeric_limits<float>::quiet_NaN();
  output = sentinel;
  EXPECT_EQ(BuildStrokeCoveragePath(Stroke(nan), rect, nullptr, StrokeAlign::Center, &output),
            StrokeCoverageResult::Failed);
  EXPECT_EQ(output, before);
  EXPECT_TRUE(output.isSame(before));

  auto effect = PathEffect::MakeTrim(0.0f, 0.5f);
  ASSERT_TRUE(effect != nullptr);
  output = sentinel;
  EXPECT_EQ(BuildStrokeCoveragePath(Stroke(4), MakeNonFinitePath(), effect.get(),
                                    StrokeAlign::Center, &output),
            StrokeCoverageResult::Failed);
  EXPECT_EQ(output, before);
  EXPECT_TRUE(output.isSame(before));
}

TGFX_TEST(PathTest, TrimPathSeparateShapePreciseGeometry) {
  Path rect = {};
  rect.addRect(Rect::MakeWH(100, 100));
  auto rectBefore = rect;
  auto sourceShape = Shape::MakeFrom(rect);
  ASSERT_TRUE(sourceShape != nullptr);
  ASSERT_EQ(MeasurePathLength(rect), 400.0f);

  auto quarter = Shape::ApplyEffect(sourceShape, PathEffect::MakeTrim(0.0f, 0.25f));
  ASSERT_TRUE(quarter != nullptr);
  ASSERT_NE(quarter.get(), sourceShape.get());
  ExpectPathSummary(quarter->getPath(), {
                                            MakePathSegmentSummary(PathVerb::Move, {0, 0}),
                                            MakePathSegmentSummary(PathVerb::Line, {100, 0}),
                                        });
  EXPECT_FALSE(quarter->getPath().isLastContourClosed());
  EXPECT_FALSE(quarter->getPath().isEmpty());

  auto half = Shape::ApplyEffect(sourceShape, PathEffect::MakeTrim(0.0f, 0.5f));
  ASSERT_TRUE(half != nullptr);
  ExpectPathSummary(half->getPath(), {
                                         MakePathSegmentSummary(PathVerb::Move, {0, 0}),
                                         MakePathSegmentSummary(PathVerb::Line, {100, 0}),
                                         MakePathSegmentSummary(PathVerb::Line, {100, 100}),
                                     });
  EXPECT_FALSE(half->getPath().isLastContourClosed());
  ExpectPointNear(LastPointOf(half->getPath()), {100, 100});

  auto threeQuarters = Shape::ApplyEffect(sourceShape, PathEffect::MakeTrim(0.0f, 0.75f));
  ASSERT_TRUE(threeQuarters != nullptr);
  ExpectPathSummary(threeQuarters->getPath(),
                    {
                        MakePathSegmentSummary(PathVerb::Move, {0, 0}),
                        MakePathSegmentSummary(PathVerb::Line, {100, 0}),
                        MakePathSegmentSummary(PathVerb::Line, {100, 100}),
                        MakePathSegmentSummary(PathVerb::Line, {0, 100}),
                    });
  EXPECT_FALSE(threeQuarters->getPath().isLastContourClosed());
  EXPECT_EQ(threeQuarters->getPath().getBounds(), Rect::MakeWH(100, 100));

  auto emptyEffect = PathEffect::MakeTrim(0.0f, 0.0f);
  ASSERT_TRUE(emptyEffect != nullptr);
  auto emptyShape = Shape::ApplyEffect(sourceShape, emptyEffect);
  ASSERT_TRUE(emptyShape != nullptr);
  EXPECT_TRUE(emptyShape->getPath().isEmpty());

  EXPECT_TRUE(PathEffect::MakeTrim(0.0f, 1.0f) == nullptr);
  auto fullShape = Shape::ApplyEffect(sourceShape, PathEffect::MakeTrim(0.0f, 1.0f));
  EXPECT_EQ(fullShape.get(), sourceShape.get());
  EXPECT_TRUE(fullShape->getPath().isLastContourClosed());
  ExpectPathSummary(fullShape->getPath(),
                    {
                        MakePathSegmentSummary(PathVerb::Move, {0, 0}),
                        MakePathSegmentSummary(PathVerb::Line, {100, 0}),
                        MakePathSegmentSummary(PathVerb::Line, {100, 100}),
                        MakePathSegmentSummary(PathVerb::Line, {0, 100}),
                        MakePathSegmentSummary(PathVerb::Line, {0, 0}),
                        MakePathSegmentSummary(PathVerb::Close, Point::Zero()),
                    });

  auto reverseFullEffect = PathEffect::MakeTrim(1.0f, 0.0f);
  ASSERT_TRUE(reverseFullEffect != nullptr);
  auto reverseFull = Shape::ApplyEffect(sourceShape, reverseFullEffect);
  ASSERT_TRUE(reverseFull != nullptr);
  ASSERT_NE(reverseFull.get(), sourceShape.get());
  const auto reverseFullPath = reverseFull->getPath();
  EXPECT_TRUE(reverseFullPath.isLastContourClosed());
  EXPECT_EQ(reverseFullPath.getBounds(), Rect::MakeWH(100, 100));
  EXPECT_GT(PolygonArea2(rect), 0.0f);
  EXPECT_NEAR(PolygonArea2(reverseFullPath), -PolygonArea2(rect), 1e-2f);
  EXPECT_EQ(CountMoveVerbs(reverseFullPath), 1);

  auto reverseHalf = Shape::ApplyEffect(sourceShape, PathEffect::MakeTrim(0.5f, 0.0f));
  ASSERT_TRUE(reverseHalf != nullptr);
  ExpectPathSummary(reverseHalf->getPath(), {
                                                MakePathSegmentSummary(PathVerb::Move, {100, 100}),
                                                MakePathSegmentSummary(PathVerb::Line, {100, 0}),
                                                MakePathSegmentSummary(PathVerb::Line, {0, 0}),
                                            });
  EXPECT_FALSE(reverseHalf->getPath().isLastContourClosed());

  auto wrap = Shape::ApplyEffect(sourceShape, PathEffect::MakeTrim(0.75f, 1.25f));
  ASSERT_TRUE(wrap != nullptr);
  const auto wrapPath = wrap->getPath();
  ASSERT_FALSE(wrapPath.isEmpty());
  EXPECT_EQ(CountMoveVerbs(wrapPath), 1);
  EXPECT_FALSE(wrapPath.isLastContourClosed());
  EXPECT_EQ(wrapPath.getBounds(), Rect::MakeWH(100, 100));
  EXPECT_NEAR(MeasurePathLength(wrapPath), 200.0f, 0.05f);
  const auto wrapSummaries = SummarizePath(wrapPath);
  ASSERT_FALSE(wrapSummaries.empty());
  ExpectPointNear(wrapSummaries[0].point, {0, 100});
  ExpectPointNear(LastPointOf(wrapPath), {100, 0});

  const std::vector<PathFillType> fillTypes = {PathFillType::Winding, PathFillType::EvenOdd,
                                               PathFillType::InverseWinding,
                                               PathFillType::InverseEvenOdd};
  for (const auto fillType : fillTypes) {
    rect.setFillType(fillType);
    auto shape = Shape::MakeFrom(rect);
    ASSERT_TRUE(shape != nullptr);
    auto trimmed = Shape::ApplyEffect(shape, PathEffect::MakeTrim(0.0f, 0.25f));
    ASSERT_TRUE(trimmed != nullptr);
    EXPECT_EQ(trimmed->getPath().getFillType(), fillType);
    EXPECT_EQ(shape->getPath().getFillType(), fillType);
  }
  rect.setFillType(PathFillType::Winding);
  EXPECT_EQ(rect, rectBefore);
  EXPECT_EQ(sourceShape->getPath(), rectBefore);
  EXPECT_TRUE(sourceShape->getPath().isLastContourClosed());
}

TGFX_TEST(PathTest, TrimPathSeparateMultiContourAndInvalidRanges) {
  Path multi = {};
  multi.moveTo(0, 0);
  multi.lineTo(100, 0);
  multi.moveTo(0, 100);
  multi.lineTo(0, 200);
  ASSERT_EQ(MeasurePathLength(multi), 200.0f);
  auto multiShape = Shape::MakeFrom(multi);
  ASSERT_TRUE(multiShape != nullptr);

  auto wrapped = Shape::ApplyEffect(multiShape, PathEffect::MakeTrim(0.75f, 1.25f));
  ASSERT_TRUE(wrapped != nullptr);
  ExpectPathSummary(wrapped->getPath(), {
                                            MakePathSegmentSummary(PathVerb::Move, {0, 0}),
                                            MakePathSegmentSummary(PathVerb::Line, {50, 0}),
                                            MakePathSegmentSummary(PathVerb::Move, {0, 150}),
                                            MakePathSegmentSummary(PathVerb::Line, {0, 200}),
                                        });
  EXPECT_EQ(CountMoveVerbs(wrapped->getPath()), 2);
  EXPECT_FALSE(wrapped->getPath().isLastContourClosed());

  auto reversedWrapped = Shape::ApplyEffect(multiShape, PathEffect::MakeTrim(0.25f, -0.25f));
  ASSERT_TRUE(reversedWrapped != nullptr);
  ExpectPathSummary(reversedWrapped->getPath(),
                    {
                        MakePathSegmentSummary(PathVerb::Move, {0, 200}),
                        MakePathSegmentSummary(PathVerb::Line, {0, 150}),
                        MakePathSegmentSummary(PathVerb::Move, {50, 0}),
                        MakePathSegmentSummary(PathVerb::Line, {0, 0}),
                    });
  EXPECT_EQ(CountMoveVerbs(reversedWrapped->getPath()), 2);

  const auto nan = std::numeric_limits<float>::quiet_NaN();
  const auto inf = std::numeric_limits<float>::infinity();
  const auto maxValue = std::numeric_limits<float>::max();
  EXPECT_TRUE(PathEffect::MakeTrim(nan, 0.5f) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(0.5f, nan) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(nan, nan) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(inf, 0.5f) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(0.5f, inf) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(-inf, 0.5f) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(0.5f, -inf) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(-maxValue, maxValue) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(maxValue, -maxValue) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(-0.5f, 0.5f) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(0.0f, 1.5f) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(0.25f, 1.25f) == nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(1.0f, 0.0f) != nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(0.5f, -0.5f) != nullptr);
  EXPECT_TRUE(PathEffect::MakeTrim(0.5f, 0.5f) != nullptr);
}

TGFX_TEST(PathTest, TrimPathSeparateRejectsNonFinitePath) {
  auto effect = PathEffect::MakeTrim(0.0f, 0.5f);
  ASSERT_TRUE(effect != nullptr);
  EXPECT_FALSE(effect->filterPath(nullptr));

  Path nonFinite = MakeNonFinitePath();
  auto before = nonFinite;
  Path shared = nonFinite;
  ASSERT_TRUE(nonFinite.isSame(shared));
  EXPECT_FALSE(effect->filterPath(&nonFinite));
  EXPECT_EQ(nonFinite, before);
  EXPECT_TRUE(nonFinite.isSame(shared));
  EXPECT_FALSE(nonFinite.isEmpty());
  EXPECT_EQ(shared, before);
  EXPECT_TRUE(shared.isSame(before));
  EXPECT_EQ(CountMoveVerbs(shared), 2);
  EXPECT_EQ(shared.getFillType(), PathFillType::EvenOdd);

  Path valid = {};
  valid.addRect(Rect::MakeWH(100, 100));
  auto validBefore = valid;
  Path validCopy = valid;
  ASSERT_TRUE(effect->filterPath(&valid));
  EXPECT_FALSE(valid.isEmpty());
  EXPECT_FALSE(valid.isSame(validCopy));
  EXPECT_EQ(validCopy, validBefore);
  EXPECT_TRUE(validCopy.isLastContourClosed());
  EXPECT_FALSE(valid.isLastContourClosed());

  Path shapeInput = MakeNonFinitePath();
  auto shapeInputBefore = shapeInput;
  auto shape = Shape::MakeFrom(shapeInput);
  ASSERT_TRUE(shape != nullptr);
  EXPECT_EQ(shape->fillType(), PathFillType::EvenOdd);
  auto trimmedShape = Shape::ApplyEffect(shape, effect);
  ASSERT_TRUE(trimmedShape != nullptr);
  const auto rejectedPath = trimmedShape->getPath();
  EXPECT_EQ(rejectedPath, shapeInputBefore);
  EXPECT_TRUE(rejectedPath.isSame(shapeInputBefore));
  EXPECT_EQ(CountMoveVerbs(rejectedPath), 2);
  EXPECT_EQ(rejectedPath.getFillType(), PathFillType::EvenOdd);
  auto sourcePath = shape->getPath();
  EXPECT_FALSE(sourcePath.isEmpty());
  EXPECT_EQ(CountMoveVerbs(sourcePath), 2);
  EXPECT_EQ(sourcePath.getFillType(), PathFillType::EvenOdd);
  EXPECT_EQ(shapeInput, shapeInputBefore);
  EXPECT_TRUE(shapeInput.isSame(shapeInputBefore));
}

TGFX_TEST(PathTest, TrimPathSeparateEvaluatesDeformedPathPerFrame) {
  const auto effect = PathEffect::MakeTrim(0.0f, 0.5f);
  ASSERT_TRUE(effect != nullptr);
  const float endYs[] = {100.0f, 200.0f, 100.0f, 300.0f, 150.0f, 100.0f};
  for (const float endY : endYs) {
    auto sourcePath = MakeBentCornerPath(endY);
    auto shape = Shape::MakeFrom(sourcePath);
    ASSERT_TRUE(shape != nullptr);
    EXPECT_NEAR(MeasurePathLength(shape->getPath()), 100.0f + endY, 1e-3f);
    auto trimmed = Shape::ApplyEffect(shape, effect);
    ASSERT_TRUE(trimmed != nullptr);
    const auto path = trimmed->getPath();
    EXPECT_EQ(CountMoveVerbs(path), 1);
    EXPECT_FALSE(path.isLastContourClosed());
    const float halfLength = (100.0f + endY) * 0.5f;
    Point expected = {};
    if (halfLength <= 100.0f) {
      expected = Point::Make(halfLength, 0.0f);
    } else {
      expected = Point::Make(100.0f, halfLength - 100.0f);
    }
    ExpectPointNear(LastPointOf(path), expected);
    EXPECT_EQ(shape->getPath(), MakeBentCornerPath(endY));
  }
}

}  // namespace tgfx
