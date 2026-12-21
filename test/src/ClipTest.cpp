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

#include "core/ClipStack.h"
#include "core/utils/BlockAllocator.h"
#include "gpu/OpsCompositor.h"
#include "gpu/processors/RRectEffect.h"
#include "gpu/processors/RectEffect.h"
#include "gpu/processors/SmoothRRectEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/tasks/OpsRenderTask.h"
#include "gtest/gtest.h"
#include "tgfx/core/BytesKey.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/RRect.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Surface.h"
#include "utils/TestUtils.h"

namespace tgfx {

static Path MakePath(std::initializer_list<Point> points, bool close = true) {
  Path path;
  auto it = points.begin();
  if (it != points.end()) {
    path.moveTo(*it++);
    while (it != points.end()) {
      path.lineTo(*it++);
    }
    if (close) {
      path.close();
    }
  }
  return path;
}

// Builds a clip whose single non-AA rect element degenerates to empty under transform().
static ClipStack MakeDegenerateClip() {
  ClipStack clip;
  clip.clipRect(Rect::MakeXYWH(10, 20, 40, 30), Matrix::I(), false);
  clip.transform(Matrix::MakeScale(1.0f, 0.001f));
  return clip;
}

/**
 * Flushes the pending draws of the surface and returns the last coverage processor of the last
 * recorded draw op, or nullptr if that op has no coverage processor.
 */
TGFX_PRIVATE_ACCESS(
    static FragmentProcessor* FlushAndGetLastCoverageFP(const std::shared_ptr<Surface>& surface) {
      auto task = FlushAndGetLastRenderTask(surface);
      const auto& coverages = task->drawOps.back()->coverages;
      return coverages.empty() ? nullptr : coverages.back().get();
    })

TGFX_TEST_PRIVATE(ClipTest, RectEffect) {
  TGFX_PRIVATE_ACCESS(
      BlockAllocator allocator;

      // Case 1: Identity matrix produces identity variant.
      {
        auto fp = RectEffect::Make(&allocator, Rect::MakeWH(100, 80), Matrix::I(), true);
        ASSERT_NE(fp, nullptr);
        EXPECT_FALSE(fp->needTransform());
        EXPECT_EQ(fp->rect, Rect::MakeWH(100, 80));
        EXPECT_TRUE(fp->deviceToLocal().isIdentity());
      }

      // Case 2: Axis-aligned scale bakes into rect, still identity variant.
      {
        auto fp =
            RectEffect::Make(&allocator, Rect::MakeWH(100, 80), Matrix::MakeScale(2, 3), true);
        ASSERT_NE(fp, nullptr);
        EXPECT_FALSE(fp->needTransform());
        EXPECT_EQ(fp->rect, Rect::MakeWH(200, 240));
        EXPECT_TRUE(fp->deviceToLocal().isIdentity());
      }

      // Case 3: Non-axis-aligned matrix produces transform variant.
      {
        Matrix m = {};
        m.setRotate(30);
        auto fp = RectEffect::Make(&allocator, Rect::MakeWH(100, 80), m, true);
        ASSERT_NE(fp, nullptr);
        EXPECT_TRUE(fp->needTransform());
        EXPECT_FALSE(fp->deviceToLocal().isIdentity());
      }

      // Case 4: Zero-scale matrix returns nullptr.
      {
        auto fp =
            RectEffect::Make(&allocator, Rect::MakeWH(100, 80), Matrix::MakeScale(0, 1), true);
        EXPECT_EQ(fp, nullptr);
      })
}

TGFX_TEST_PRIVATE(ClipTest, RRectEffect) {
  TGFX_PRIVATE_ACCESS(
      BlockAllocator allocator;

      // Case 1: Simple RRect + identity produces identity variant.
      {
        const auto rRect = RRect::MakeRectXY(Rect::MakeWH(100, 80), 10, 12);
        auto fp = RRectEffect::Make(&allocator, rRect, Matrix::I(), true);
        ASSERT_NE(fp, nullptr);
        EXPECT_FALSE(fp->needTransform());
        EXPECT_EQ(fp->rect, rRect.rect());
        EXPECT_EQ(fp->radii[0], (Point{10, 12}));
      }

      // Case 2: Scale matrix bakes axis scales into rect and radii.
      {
        const auto rRect = RRect::MakeRectXY(Rect::MakeWH(100, 80), 10, 12);
        auto fp = RRectEffect::Make(&allocator, rRect, Matrix::MakeScale(2, 3), true);
        ASSERT_NE(fp, nullptr);
        EXPECT_FALSE(fp->needTransform());
        EXPECT_TRUE(fp->deviceToLocal().isIdentity());
        EXPECT_FLOAT_EQ(fp->rect.width(), 200.f);
        EXPECT_FLOAT_EQ(fp->rect.height(), 240.f);
        EXPECT_FLOAT_EQ(fp->radii[0].x, 20.f);
        EXPECT_FLOAT_EQ(fp->radii[0].y, 36.f);
      }

      // Case 3: Zero-scale matrix returns nullptr.
      {
        auto fp = RRectEffect::Make(&allocator, RRect::MakeRectXY(Rect::MakeWH(100, 80), 10, 12),
                                    Matrix::MakeScale(0, 1), true);
        EXPECT_EQ(fp, nullptr);
      })
}

TGFX_TEST_PRIVATE(ClipTest, SmoothRRectEffect) {
  TGFX_PRIVATE_ACCESS(
      BlockAllocator allocator; BytesKey transformKey = {};

      // Case 1: Circular, elliptical and sharp corners at full smoothness under a non-uniform scale
      // followed by a rotation produce the transform variant.
      {
        const std::array<Point, 4> radii = {{{10, 10}, {0, 0}, {15, 10}, {10, 15}}};
        const auto rRect = RRect::MakeRectRadii(Rect::MakeWH(100, 80), radii, 1.0f);
        EXPECT_FLOAT_EQ(rRect.smoothness(), 1.0f);
        auto matrix = Matrix::MakeScale(2, 1);
        matrix.postRotate(30);
        auto fp = SmoothRRectEffect::Make(&allocator, rRect, matrix, true);
        ASSERT_NE(fp, nullptr);
        EXPECT_TRUE(fp->needTransform());
        fp->onComputeProcessorKey(&transformKey);
      }

      // Case 2: The same corners at a small smoothness without a matrix produce the identity
      // variant, whose processor key differs from the transform variant's.
      {
        const std::array<Point, 4> radii = {{{10, 10}, {0, 0}, {15, 10}, {10, 15}}};
        const auto rRect = RRect::MakeRectRadii(Rect::MakeWH(100, 80), radii, 0.1f);
        auto fp = SmoothRRectEffect::Make(&allocator, rRect, Matrix::I(), true);
        ASSERT_NE(fp, nullptr);
        EXPECT_FALSE(fp->needTransform());
        BytesKey identityKey = {};
        fp->onComputeProcessorKey(&identityKey);
        EXPECT_FALSE(identityKey == transformKey);
      }

      // Case 3: With AA, an elliptical corner that is too elongated returns nullptr.
      {
        const std::array<Point, 4> radii = {{{20, 20}, {0, 0}, {10, 50}, {20, 30}}};
        const auto rRect = RRect::MakeRectRadii(Rect::MakeWH(200, 200), radii, 1.0f);
        EXPECT_FLOAT_EQ(rRect.smoothness(), 1.0f);
        auto fp = SmoothRRectEffect::Make(&allocator, rRect, Matrix::I(), true);
        EXPECT_EQ(fp, nullptr);
      }

      // Case 4: The same elongated corner as case 3 without AA produces an effect.
      {
        const std::array<Point, 4> radii = {{{20, 20}, {0, 0}, {10, 50}, {20, 30}}};
        const auto rRect = RRect::MakeRectRadii(Rect::MakeWH(200, 200), radii, 1.0f);
        auto fp = SmoothRRectEffect::Make(&allocator, rRect, Matrix::I(), false);
        EXPECT_NE(fp, nullptr);
      }

      // Case 5: With AA, a circular corner too small to keep the AA ramp within its safe distance
      // returns nullptr.
      {
        const auto rRect = RRect::MakeRectXY(Rect::MakeWH(100, 80), 0.8f, 0.8f, 1.0f);
        EXPECT_FLOAT_EQ(rRect.smoothness(), 1.0f);
        auto fp = SmoothRRectEffect::Make(&allocator, rRect, Matrix::I(), true);
        EXPECT_EQ(fp, nullptr);
      }

      // Case 6: The same corner as case 5 without AA produces an effect.
      {
        const auto rRect = RRect::MakeRectXY(Rect::MakeWH(100, 80), 0.8f, 0.8f, 1.0f);
        auto fp = SmoothRRectEffect::Make(&allocator, rRect, Matrix::I(), false);
        EXPECT_NE(fp, nullptr);
      }

      // Case 7: A diagonal corner pair whose smoothed extents overlap returns nullptr.
      {
        const std::array<Point, 4> radii = {{{30, 30}, {0, 0}, {30, 20}, {20, 15}}};
        const auto rRect = RRect::MakeRectRadii(Rect::MakeWH(100, 100), radii, 1.0f);
        EXPECT_FLOAT_EQ(rRect.smoothness(), 1.0f);
        auto fp = SmoothRRectEffect::Make(&allocator, rRect, Matrix::I(), true);
        EXPECT_EQ(fp, nullptr);
      }

      // Case 8: Zero-scale matrix returns nullptr.
      {
        const auto rRect = RRect::MakeRectXY(Rect::MakeWH(100, 80), 10, 12, 1.0f);
        auto fp = SmoothRRectEffect::Make(&allocator, rRect, Matrix::MakeScale(0, 1), true);
        EXPECT_EQ(fp, nullptr);
      })
}

TGFX_TEST(ClipTest, State) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();

  // Case 1: WideOpen is the initial state.
  TGFX_PRIVATE_ACCESS({
    EXPECT_EQ(canvas->clipStack->state(), ClipState::WideOpen);
    EXPECT_TRUE(canvas->clipStack->elements().empty());
  });

  // Case 2: Single rect clip transitions to Rect state.
  canvas->clipRect(Rect::MakeXYWH(10, 20, 80, 60), true);
  TGFX_PRIVATE_ACCESS({
    EXPECT_EQ(canvas->clipStack->state(), ClipState::Rect);
    EXPECT_EQ(canvas->clipStack->bounds(), Rect::MakeXYWH(10, 20, 80, 60));
  });

  // Case 3: Non-rect clip transitions to Complex state.
  canvas->save();
  Path path = {};
  path.addOval(Rect::MakeXYWH(20, 30, 40, 40));
  canvas->clipPath(path, true);
  TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->state(), ClipState::Complex); });
  canvas->restore();

  // Case 4: Disjoint clip transitions to Empty state.
  canvas->save();
  canvas->clipRect(Rect::MakeXYWH(300, 300, 10, 10), true);
  TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->state(), ClipState::Empty); });
  canvas->restore();

  // Case 5: Transforming ClipStack changes Rect state to Complex.
  TGFX_PRIVATE_ACCESS({
    EXPECT_EQ(canvas->clipStack->state(), ClipState::Rect);
    canvas->clipStack->transform(Matrix::MakeRotate(45.0f));
    EXPECT_EQ(canvas->clipStack->state(), ClipState::Complex);
  });
}

TGFX_TEST(ClipTest, ElementType) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();

  // Case 1: clipRect -> Type::Rect.
  {
    canvas->save();
    canvas->clipRect(Rect::MakeXYWH(20, 30, 40, 40), true);
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 1u);
      EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::Rect);
      EXPECT_EQ(elems[0].shape().rect(), Rect::MakeXYWH(20, 30, 40, 40));
      EXPECT_TRUE(elems[0].antiAlias());
    });
    canvas->restore();
  }

  // Case 2: clipRRect(Simple) -> Type::RRect.
  {
    canvas->save();
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(20, 30, 40, 40), 8, 12), true);
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 1u);
      EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::RRect);
      EXPECT_EQ(elems[0].shape().rRect().type(), RRect::Type::SimpleElliptical);
    });
    canvas->restore();
  }

  // Case 3: clipRRect with zero radii -> degenerates to Type::Rect.
  {
    canvas->save();
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeWH(80, 60), 0, 0), true);
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 1u);
      EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::Rect);
      EXPECT_EQ(elems[0].shape().rect(), Rect::MakeWH(80, 60));
    });
    canvas->restore();
  }

  // Case 4: clipPath(rect-shaped) -> Type::Rect.
  {
    canvas->save();
    Path path = {};
    path.addRect(Rect::MakeXYWH(20, 30, 40, 40));
    canvas->clipPath(path, true);
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 1u);
      EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::Rect);
      EXPECT_EQ(elems[0].shape().rect(), Rect::MakeXYWH(20, 30, 40, 40));
    });
    canvas->restore();
  }

  // Case 5: clipPath(oval-shaped) -> Type::RRect, Oval.
  {
    canvas->save();
    Path path = {};
    path.addOval(Rect::MakeXYWH(20, 30, 60, 60));
    canvas->clipPath(path, false);
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 1u);
      EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::RRect);
      EXPECT_EQ(elems[0].shape().rRect().type(), RRect::Type::Oval);
      EXPECT_FALSE(elems[0].antiAlias());
    });
    canvas->restore();
  }

  // Case 6: clipPath(rrect-shaped) -> Type::RRect, Simple.
  {
    canvas->save();
    Path path = {};
    path.addRoundRect(Rect::MakeXYWH(20, 30, 40, 40), 8, 12);
    canvas->clipPath(path, true);
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 1u);
      EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::RRect);
      EXPECT_EQ(elems[0].shape().rRect().type(), RRect::Type::SimpleElliptical);
    });
    canvas->restore();
  }

  // Case 7: clipPath(arbitrary polygon) -> Type::Path.
  {
    canvas->save();
    auto path = MakePath({{50, 10}, {90, 90}, {10, 90}});
    canvas->clipPath(path, true);
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 1u);
      EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::Path);
    });
    canvas->restore();
  }
}

TGFX_TEST(ClipTest, ConservativeRRectTypeUnderTransform) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();

  const auto largeRect = Rect::MakeXYWH(1000000.0f, 1000000.0f, 180.0f, 120.0f);
  const auto clipMatrix = Matrix::MakeTrans(1.0f, 2.0f);
  const std::array<Point, 4> nearComplexRadii = {
      {{30.3f, 30.3f}, {30.31f, 30.31f}, {30.3f, 30.3f}, {30.3f, 30.3f}}};
  Path complexPath = {};
  complexPath.addRRect(RRect::MakeRectRadii(largeRect, nearComplexRadii));
  RRect complex = {};
  ASSERT_TRUE(complexPath.isRRect(&complex));
  ASSERT_EQ(complex.type(), RRect::Type::Complex);
  canvas->save();
  canvas->setMatrix(clipMatrix);
  canvas->clipPath(complexPath, true);
  TGFX_PRIVATE_ACCESS({
    const auto& elems = canvas->clipStack->elements();
    ASSERT_EQ(elems.size(), 1u);
    EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::RRect);
    EXPECT_EQ(elems[0].shape().rRect().type(), RRect::Type::Complex);
  });
  canvas->restore();

  Path ellipticalPath = {};
  ellipticalPath.addRRect(RRect::MakeRectXY(largeRect, 30.3f, 30.31f));
  RRect elliptical = {};
  ASSERT_TRUE(ellipticalPath.isRRect(&elliptical));
  ASSERT_EQ(elliptical.type(), RRect::Type::SimpleElliptical);
  canvas->save();
  canvas->setMatrix(clipMatrix);
  canvas->clipPath(ellipticalPath, true);
  TGFX_PRIVATE_ACCESS({
    const auto& elems = canvas->clipStack->elements();
    ASSERT_EQ(elems.size(), 1u);
    EXPECT_EQ(elems[0].shape().type(), GeometryShape::Type::RRect);
    EXPECT_EQ(elems[0].shape().rRect().type(), RRect::Type::SimpleElliptical);
  });
  canvas->restore();
}

TGFX_TEST(ClipTest, Merge) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();

  // Case 1: Redundant clip is eliminated.
  {
    canvas->save();
    canvas->clipRect(Rect::MakeXYWH(10, 20, 80, 60), true);
    canvas->clipRect(Rect::MakeXYWH(0, 0, 200, 200), true);
    TGFX_PRIVATE_ACCESS({
      EXPECT_EQ(canvas->clipStack->elements().size(), 1u);
      EXPECT_EQ(canvas->clipStack->bounds(), Rect::MakeXYWH(10, 20, 80, 60));
    });
    canvas->restore();
  }

  // Case 2: Pixel-aligned rect clips merge even when their AA flags differ, because pixel-aligned
  // edges have no visible AA effect. The merged element adopts the existing element's AA flag.
  {
    canvas->save();
    canvas->clipRect(Rect::MakeXYWH(10, 20, 80, 60), false);
    canvas->clipRect(Rect::MakeXYWH(50, 50, 100, 100), true);
    TGFX_PRIVATE_ACCESS({
      EXPECT_EQ(canvas->clipStack->elements().size(), 1u);
      EXPECT_EQ(canvas->clipStack->bounds(), Rect::MakeXYWH(50, 50, 40, 30));
      EXPECT_FALSE(canvas->clipStack->elements().front().antiAlias());
    });
    canvas->restore();
  }

  // Case 3: Non-pixel-aligned AA mismatch keeps two rect elements.
  {
    canvas->save();
    canvas->clipRect(Rect::MakeXYWH(10.5f, 20.5f, 50.0f, 50.0f), true);
    canvas->clipRect(Rect::MakeXYWH(20.5f, 30.5f, 50.0f, 50.0f), false);
    TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->elements().size(), 2u); });
    canvas->restore();
  }

  // Case 4: Duplicate RRect-shaped clipPath elimination.
  {
    canvas->save();
    Path path = {};
    path.addRoundRect(Rect::MakeLTRB(10, 10, 90, 90), 10, 10);
    canvas->clipPath(path);
    TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->elements().size(), 1u); });
    canvas->clipPath(path);
    TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->elements().size(), 1u); });
    canvas->clipPath(path, false);
    TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->elements().size(), 2u); });
    canvas->restore();
  }

  // Case 5: Partially-overlapping RRects merge conservatively.
  {
    canvas->save();
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeLTRB(0, 0, 80, 80), 10, 10));
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeLTRB(30, 30, 120, 120), 10, 10));
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      size_t valid = 0;
      const ClipElement* survivor = nullptr;
      for (const auto& e : elems) {
        if (e.isValid()) {
          ++valid;
          survivor = &e;
        }
      }
      ASSERT_EQ(valid, 1u);
      ASSERT_EQ(survivor->shape().type(), GeometryShape::Type::RRect);
      EXPECT_EQ(survivor->shape().rRect().rect(), Rect::MakeLTRB(30, 30, 80, 80));
      EXPECT_EQ(survivor->shape().rRect().radii()[0], (Point{10, 10}));
      EXPECT_EQ(survivor->shape().rRect().radii()[1], (Point{0, 0}));
      EXPECT_EQ(survivor->shape().rRect().radii()[2], (Point{10, 10}));
      EXPECT_EQ(survivor->shape().rRect().radii()[3], (Point{0, 0}));
    });
    canvas->restore();
  }

  // Case 6: Crossing radii keep both RRect clips.
  {
    canvas->save();
    canvas->clipRRect(
        RRect::MakeRectRadii(Rect::MakeWH(100, 100), {{{20, 5}, {0, 0}, {0, 0}, {0, 0}}}));
    canvas->clipRRect(
        RRect::MakeRectRadii(Rect::MakeWH(100, 100), {{{5, 20}, {0, 0}, {0, 0}, {0, 0}}}));
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      size_t valid = 0;
      for (const auto& e : elems) {
        if (e.isValid()) ++valid;
      }
      EXPECT_EQ(valid, 2u);
    });
    canvas->restore();
  }

  // Case 7: Adjacent radii overflow after intersection rejects the merge.
  {
    canvas->save();
    canvas->clipRRect(
        RRect::MakeRectRadii(Rect::MakeWH(100, 100), {{{60, 20}, {0, 0}, {0, 0}, {0, 0}}}));
    canvas->clipRRect(
        RRect::MakeRectRadii(Rect::MakeWH(100, 100), {{{0, 0}, {60, 20}, {0, 0}, {0, 0}}}));
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      size_t valid = 0;
      for (const auto& e : elems) {
        if (e.isValid()) ++valid;
      }
      EXPECT_EQ(valid, 2u);
    });
    canvas->restore();
  }

  // Case 8: Different non-axis-aligned matrices skip geometric merge.
  {
    canvas->save();
    Matrix m1 = {};
    m1.setRotate(30);
    canvas->concat(m1);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeWH(100, 100), 10, 10));
    canvas->resetMatrix();
    Matrix m2 = {};
    m2.setRotate(60);
    canvas->concat(m2);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeWH(100, 100), 10, 10));
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      size_t valid = 0;
      for (const auto& e : elems) {
        if (e.isValid()) ++valid;
      }
      EXPECT_EQ(valid, 2u);
    });
    canvas->restore();
  }

  // Case 9: AA mismatch on RRect skips merge (rounded corners are AA-sensitive).
  {
    canvas->save();
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(10, 10, 80, 80), 10, 10), true);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(10, 10, 80, 80), 10, 10), false);
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      size_t valid = 0;
      for (const auto& e : elems) {
        if (e.isValid()) ++valid;
      }
      EXPECT_EQ(valid, 2u);
    });
    canvas->restore();
  }

  // Case 10: Full containment merges two RRects into one.
  {
    canvas->save();
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeLTRB(0, 0, 100, 100), 10, 10));
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeLTRB(10, 10, 90, 90), 10, 10));
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      size_t valid = 0;
      for (const auto& e : elems) {
        if (e.isValid()) {
          ++valid;
          EXPECT_FALSE(e.outerBounds().isEmpty());
          EXPECT_FALSE(e.innerBounds().isEmpty());
        }
      }
      EXPECT_EQ(valid, 1u);
    });
    canvas->restore();
  }

  // Case 11: RRect + Rect merge succeeds but inner bounds are disjoint.
  {
    canvas->save();
    canvas->clipRRect(RRect::MakeRectRadii(Rect::MakeLTRB(0, 0, 300, 200),
                                           {{{10, 90}, {10, 90}, {20, 90}, {10, 90}}}));
    canvas->clipRect(Rect::MakeLTRB(280, 0, 300, 100));
    TGFX_PRIVATE_ACCESS({
      const auto& elems = canvas->clipStack->elements();
      size_t valid = 0;
      for (const auto& e : elems) {
        if (e.isValid()) {
          ++valid;
          EXPECT_TRUE(e.innerBounds().isEmpty());
          EXPECT_FALSE(e.outerBounds().isEmpty());
        }
      }
      EXPECT_EQ(valid, 1u);
    });
    canvas->restore();
  }

  // Case 12: Nested inverse-fill clips absorb the redundant element. The outer shape's
  // keep-region (everything outside outer) is a subset of the inner shape's keep-region
  // (everything outside inner), so the inner element is redundant. ResolveClipGeometry
  // returns BOnly for the outer toAdd, invalidating inner; appendElement then reuses the
  // freed slot for outer, so elems[1] ends up holding outer.
  {
    canvas->save();
    canvas->clipRect(Rect::MakeWH(100, 100));
    Path inner = {};
    inner.addRect(Rect::MakeLTRB(40, 40, 60, 60));
    inner.toggleInverseFillType();
    canvas->clipPath(inner);
    Path outer = {};
    outer.addRect(Rect::MakeLTRB(20, 20, 80, 80));
    outer.toggleInverseFillType();
    canvas->clipPath(outer);
    TGFX_PRIVATE_ACCESS({
      EXPECT_EQ(canvas->clipStack->state(), ClipState::Complex);
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 2u);
      // [0] is the initial clipRect, untouched.
      EXPECT_TRUE(elems[0].isValid());
      EXPECT_TRUE(elems[0].shape().isRect());
      EXPECT_EQ(elems[0].outerBounds(), Rect::MakeWH(100, 100));
      // [1] was inner originally; outer's BOnly verdict invalidated inner, and appendElement
      // reused the freed slot for outer.
      EXPECT_TRUE(elems[1].isValid());
      EXPECT_TRUE(elems[1].shape().path().isInverseFillType());
      EXPECT_EQ(elems[1].shape().path().getBounds(), Rect::MakeLTRB(20, 20, 80, 80));
    });
    canvas->restore();
  }

  // Case 13: Non-inverse clip falling entirely inside an inverse-fill hole collapses the
  // combined clip to Empty. The new clipRect's keep-region (its interior) lies entirely
  // inside the inverse-fill clip's removed shape, so the two keep-regions are disjoint
  // and ResolveClipGeometry returns Empty.
  {
    canvas->save();
    canvas->clipRect(Rect::MakeWH(100, 100));
    Path hole = {};
    hole.addRect(Rect::MakeLTRB(20, 20, 80, 80));
    hole.toggleInverseFillType();
    canvas->clipPath(hole);
    TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->state(), ClipState::Complex); });
    canvas->clipRect(Rect::MakeLTRB(30, 30, 70, 70));
    TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->state(), ClipState::Empty); });
    canvas->restore();
  }

  // Case 14: Inverse-fill clip partially overlapping a non-inverse rect keeps both clips.
  // The new clipRect's bounds partially overlap the inverse-fill's removed shape; neither
  // side's keep-region contains the other, so neither clip is redundant. tryCombine then
  // absorbs the new rect into the existing clipRect element ([0] shrinks to (10,10,40,40)),
  // while the inverse-fill element survives unchanged.
  {
    canvas->save();
    canvas->clipRect(Rect::MakeWH(100, 100));
    Path hole = {};
    hole.addRect(Rect::MakeLTRB(20, 20, 80, 80));
    hole.toggleInverseFillType();
    canvas->clipPath(hole);
    canvas->clipRect(Rect::MakeLTRB(10, 10, 40, 40));
    TGFX_PRIVATE_ACCESS({
      EXPECT_EQ(canvas->clipStack->state(), ClipState::Complex);
      const auto& elems = canvas->clipStack->elements();
      ASSERT_EQ(elems.size(), 2u);
      // [0] is the initial clipRect after tryCombine absorbed the new clipRect into it.
      EXPECT_TRUE(elems[0].isValid());
      EXPECT_TRUE(elems[0].shape().isRect());
      EXPECT_EQ(elems[0].outerBounds(), Rect::MakeLTRB(10, 10, 40, 40));
      // [1] is the inverse-fill hole. Both elements survive because the rect's bounds
      // straddle the hole's boundary, and the hole's shape does not cover the rect.
      EXPECT_TRUE(elems[1].isValid());
      EXPECT_TRUE(elems[1].shape().path().isInverseFillType());
      EXPECT_EQ(elems[1].shape().path().getBounds(), Rect::MakeLTRB(20, 20, 80, 80));
    });
    canvas->restore();
  }
}

TGFX_TEST(ClipTest, Simplify) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();

  // Case 1: Axis-aligned matrix is baked into local geometry.
  {
    canvas->save();
    canvas->translate(10, 20);
    canvas->scale(2.0f, 3.0f);
    canvas->clipRect(Rect::MakeXYWH(0, 0, 30, 20));
    TGFX_PRIVATE_ACCESS({
      const auto& elem = canvas->clipStack->elements().back();
      EXPECT_EQ(elem.shape().type(), GeometryShape::Type::Rect);
      EXPECT_TRUE(elem.matrix().isIdentity());
      EXPECT_EQ(elem.shape().rect(), Rect::MakeXYWH(10, 20, 60, 60));
    });
    canvas->restore();
  }

  // Case 2: Non-axis-aligned matrix is preserved.
  {
    canvas->save();
    canvas->rotate(45);
    canvas->clipRect(Rect::MakeWH(50, 50));
    TGFX_PRIVATE_ACCESS({
      const auto& elem = canvas->clipStack->elements().back();
      EXPECT_EQ(elem.shape().type(), GeometryShape::Type::Rect);
      EXPECT_FALSE(elem.matrix().isIdentity());
      EXPECT_EQ(elem.shape().rect(), Rect::MakeWH(50, 50));
    });
    canvas->restore();
  }

  // Case 3: Mirrored RRect reorders corner radii.
  {
    canvas->save();
    canvas->scale(-1.0f, 1.0f);
    const auto rRect =
        RRect::MakeRectRadii(Rect::MakeWH(80, 60), {{{20, 10}, {30, 15}, {5, 5}, {15, 15}}});
    canvas->clipRRect(rRect);
    TGFX_PRIVATE_ACCESS({
      const auto& elem = canvas->clipStack->elements().back();
      EXPECT_EQ(elem.shape().type(), GeometryShape::Type::RRect);
      EXPECT_TRUE(elem.matrix().isIdentity());
      EXPECT_EQ(elem.shape().rRect().radii()[0], (Point{30, 15}));
      EXPECT_EQ(elem.shape().rRect().radii()[1], (Point{20, 10}));
      EXPECT_EQ(elem.shape().rRect().radii()[2], (Point{15, 15}));
      EXPECT_EQ(elem.shape().rRect().radii()[3], (Point{5, 5}));
    });
    canvas->restore();
  }

  // Case 4: Zero-radius RRect becomes rect clip element.
  {
    canvas->save();
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeWH(80, 60), 0, 0));
    TGFX_PRIVATE_ACCESS({
      const auto& elem = canvas->clipStack->elements().back();
      EXPECT_EQ(elem.shape().type(), GeometryShape::Type::Rect);
      EXPECT_EQ(elem.shape().rect(), Rect::MakeWH(80, 60));
    });
    canvas->restore();
  }
}

TGFX_TEST(ClipTest, SaveRestore) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();

  canvas->clipRect(Rect::MakeXYWH(0, 0, 100, 100), true);
  uint32_t uniqueIDBefore = 0;
  TGFX_PRIVATE_ACCESS({
    uniqueIDBefore = canvas->clipStack->uniqueID();
    EXPECT_EQ(canvas->clipStack->_data->records.size(), 1u);
  });

  // Case 1: Three saves without clip modification do not materialize new records.
  canvas->save();
  canvas->save();
  canvas->save();
  TGFX_PRIVATE_ACCESS({
    EXPECT_EQ(canvas->clipStack->uniqueID(), uniqueIDBefore);
    EXPECT_EQ(canvas->clipStack->_data->records.size(), 1u);
  });

  // Case 2: A modifying clip materializes a new record.
  canvas->clipRect(Rect::MakeXYWH(20, 20, 60, 60), true);
  TGFX_PRIVATE_ACCESS({
    EXPECT_NE(canvas->clipStack->uniqueID(), uniqueIDBefore);
    EXPECT_EQ(canvas->clipStack->_data->records.size(), 2u);
    EXPECT_EQ(canvas->clipStack->bounds(), Rect::MakeXYWH(20, 20, 60, 60));
  });

  // Case 3: Restoring rewinds the materialized record.
  canvas->restore();
  TGFX_PRIVATE_ACCESS({ EXPECT_EQ(canvas->clipStack->_data->records.size(), 1u); });
  canvas->restore();
  canvas->restore();
  TGFX_PRIVATE_ACCESS({
    EXPECT_EQ(canvas->clipStack->_data->records.size(), 1u);
    EXPECT_EQ(canvas->clipStack->bounds(), Rect::MakeXYWH(0, 0, 100, 100));
  });
}

TGFX_TEST(ClipTest, QueryClipAndBounds) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();

  // Case 1: getTotalClip and getTotalClipBounds in WideOpen state.
  Path totalClip1 = canvas->getTotalClip();
  EXPECT_TRUE(totalClip1.isInverseFillType());
  EXPECT_FALSE(canvas->getTotalClipBounds().has_value());

  // Case 2: After adding a rect clip.
  canvas->clipRect(Rect::MakeXYWH(10, 10, 80, 80), true);
  Path totalClip2 = canvas->getTotalClip();
  EXPECT_FALSE(totalClip2.isInverseFillType());
  EXPECT_EQ(totalClip2.getBounds(), Rect::MakeXYWH(10, 10, 80, 80));
  auto clipBound = canvas->getTotalClipBounds();
  EXPECT_TRUE(clipBound.has_value());
  EXPECT_EQ(clipBound.value(), Rect::MakeXYWH(10, 10, 80, 80));
}

TGFX_TEST(ClipTest, ScissorOnlyClip) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto renderTarget = RenderTargetProxy::Make(context, 100, 100, false);
  ASSERT_NE(renderTarget, nullptr);
  // The compositor constructor is private so that no production draw path can skip the draw mark;
  // this test only needs the clip helpers, which are already behind TGFX_PRIVATE_ACCESS.
  TGFX_PRIVATE_ACCESS(OpsCompositor compositor(renderTarget, 0);)

  // Case 1: A non-AA axis-aligned rect maps to an exact integer pixel box, so the clip is a pure
  // scissor with no coverage FP.
  {
    ClipStack clip;
    clip.clipRect(Rect::MakeXYWH(10, 20, 40, 30), Matrix::I(), false);
    TGFX_PRIVATE_ACCESS({
      auto applied = compositor.applyClip(clip);
      EXPECT_EQ(applied.status, AppliedClipStatus::Clipped);
      EXPECT_EQ(applied.coverageFP, nullptr);
      ASSERT_TRUE(applied.scissor.has_value());
      EXPECT_EQ(applied.scissor.value(), Rect::MakeLTRB(10, 20, 50, 50));
    });
  }

  // Case 2: A pixel-aligned AA rect also maps to an exact integer pixel box, so it too becomes a
  // pure scissor with no coverage FP.
  {
    ClipStack clip;
    clip.clipRect(Rect::MakeXYWH(10, 20, 40, 30), Matrix::I(), true);
    TGFX_PRIVATE_ACCESS({
      auto applied = compositor.applyClip(clip);
      EXPECT_EQ(applied.status, AppliedClipStatus::Clipped);
      EXPECT_EQ(applied.coverageFP, nullptr);
      ASSERT_TRUE(applied.scissor.has_value());
      EXPECT_EQ(applied.scissor.value(), Rect::MakeLTRB(10, 20, 50, 50));
    });
  }

  // Case 3: A non-pixel-aligned AA rect has distinct inner and outer bounds, so it needs a coverage
  // FP in addition to the scissor.
  {
    ClipStack clip;
    clip.clipRect(Rect::MakeXYWH(10.5f, 20.5f, 40.0f, 30.0f), Matrix::I(), true);
    TGFX_PRIVATE_ACCESS({
      auto applied = compositor.applyClip(clip);
      EXPECT_EQ(applied.status, AppliedClipStatus::Clipped);
      EXPECT_NE(applied.coverageFP, nullptr);
      ASSERT_TRUE(applied.scissor.has_value());
      EXPECT_EQ(applied.scissor.value(), Rect::MakeLTRB(10, 20, 51, 51));
    });
  }
}

TGFX_TEST(ClipTest, EmptyElementClippedOut) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto renderTarget = RenderTargetProxy::Make(context, 100, 100, false);
  ASSERT_NE(renderTarget, nullptr);
  // The compositor constructor is private so that no production draw path can skip the draw mark;
  // this test only needs the clip helpers, which are already behind TGFX_PRIVATE_ACCESS.
  TGFX_PRIVATE_ACCESS(OpsCompositor compositor(renderTarget, 0);)

  // A non-AA rect compressed below one pixel by transform() degenerates into an empty element
  // (ClipElement::simplify marks it Empty because it covers no pixel center). ClipStack keeps the
  // record state in sync, so applyClip short-circuits on ClipState::Empty and reports ClippedOut
  // instead of feeding the empty element to the mask rasterizer.
  auto clip = MakeDegenerateClip();
  TGFX_PRIVATE_ACCESS({
    ASSERT_EQ(clip.elements().size(), 1u);
    EXPECT_EQ(clip.state(), ClipState::Empty);
    EXPECT_TRUE(clip.elements()[0].shape().isEmpty());
    auto applied = compositor.applyClip(clip);
    EXPECT_EQ(applied.status, AppliedClipStatus::ClippedOut);
  });
}

TGFX_TEST(ClipTest, SubPixelClipMaskRasterizeNoNullOp) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto renderTarget = RenderTargetProxy::Make(context, 100, 100, false);
  ASSERT_NE(renderTarget, nullptr);
  // The compositor constructor is private so that no production draw path can skip the draw mark;
  // this test only needs the clip helpers, which are already behind TGFX_PRIVATE_ACCESS.
  TGFX_PRIVATE_ACCESS(OpsCompositor compositor(renderTarget, 0);)

  // End-to-end rendering path: an empty clip region reports ClippedOut, so a degenerate clip
  // never reaches the mask rasterizer and no null draw op is queued. Flushing must not crash.
  auto clip = MakeDegenerateClip();
  TGFX_PRIVATE_ACCESS({
    auto applied = compositor.applyClip(clip);
    EXPECT_EQ(applied.status, AppliedClipStatus::ClippedOut);
  });
  context->flushAndSubmit();
}

// An inverse-empty path is an identity clip element: it keeps the whole plane. It must never
// collapse the clip. As the added element it is dropped as redundant in addElement, and as the
// sole element it rasterizes to a full-coverage mask, so applyClip must report Clipped in both
// cases and never ClippedOut.
TGFX_TEST(ClipTest, InverseEmptyClipIdentity) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  // Case 1: clipRect followed by clipPath(inverse-empty path). The identity element is dropped
  // in addElement (ResolveClipGeometry returns AOnly because its removed region is empty), so the
  // rect stays the only element and the clip keeps working.
  {
    ClipStack clip;
    clip.clipRect(Rect::MakeXYWH(10, 20, 40, 30), Matrix::I(), false);
    Path inverseEmpty = {};
    inverseEmpty.toggleInverseFillType();
    clip.clipPath(inverseEmpty, Matrix::I(), false);
    TGFX_PRIVATE_ACCESS({
      ASSERT_EQ(clip.elements().size(), 1u);
      EXPECT_TRUE(clip.elements()[0].isValid());
      EXPECT_EQ(clip.elements()[0].shape().type(), GeometryShape::Type::Rect);
      EXPECT_NE(clip.state(), ClipState::Empty);
      auto renderTarget = RenderTargetProxy::Make(context, 100, 100, false);
      ASSERT_NE(renderTarget, nullptr);
      OpsCompositor compositor(renderTarget, 0);
      auto applied = compositor.applyClip(clip);
      EXPECT_EQ(applied.status, AppliedClipStatus::Clipped);
    });
  }

  // Case 2: Inverse-empty path as the sole element. It becomes a full-coverage mask (i == 0 in
  // makeClipTexture preserves the inverse fill type), so the clip must remain Clipped.
  {
    ClipStack clip;
    Path inverseEmpty = {};
    inverseEmpty.toggleInverseFillType();
    clip.clipPath(inverseEmpty, Matrix::I(), false);
    TGFX_PRIVATE_ACCESS({
      ASSERT_EQ(clip.elements().size(), 1u);
      EXPECT_TRUE(clip.elements()[0].isValid());
      EXPECT_EQ(clip.elements()[0].shape().type(), GeometryShape::Type::Path);
      EXPECT_TRUE(clip.elements()[0].shape().path().isInverseFillType());
      auto renderTarget = RenderTargetProxy::Make(context, 100, 100, false);
      ASSERT_NE(renderTarget, nullptr);
      OpsCompositor compositor(renderTarget, 0);
      auto applied = compositor.applyClip(clip);
      EXPECT_EQ(applied.status, AppliedClipStatus::Clipped);
    });
  }

  // Case 3: The inverse-empty sole element survives a transform: its isEmpty stays false, so the
  // emptyDetected check in transform() must not collapse the clip, and applyClip keeps working.
  {
    ClipStack clip;
    Path inverseEmpty = {};
    inverseEmpty.toggleInverseFillType();
    clip.clipPath(inverseEmpty, Matrix::I(), false);
    clip.transform(Matrix::MakeScale(2.0f, 2.0f));
    TGFX_PRIVATE_ACCESS({
      EXPECT_EQ(clip.elements().size(), 1u);
      EXPECT_NE(clip.state(), ClipState::Empty);
      auto renderTarget = RenderTargetProxy::Make(context, 100, 100, false);
      ASSERT_NE(renderTarget, nullptr);
      OpsCompositor compositor(renderTarget, 0);
      auto applied = compositor.applyClip(clip);
      EXPECT_EQ(applied.status, AppliedClipStatus::Clipped);
    });
  }
}

// Verifies the technical facts behind the inverse-empty review comment: Shape::MakeFrom keeps an
// inverse-empty path (full-coverage identity shape) but rejects the same path after the inverse
// toggle turns it into a plain empty path. This is exactly the operation makeClipTexture performs
// on non-first mask elements.
TGFX_TEST(ClipTest, ShapeMakeFromInverseEmpty) {
  Path inverseEmpty = {};
  inverseEmpty.toggleInverseFillType();
  EXPECT_TRUE(inverseEmpty.isEmpty());
  EXPECT_TRUE(inverseEmpty.isInverseFillType());
  auto identityShape = Shape::MakeFrom(inverseEmpty);
  EXPECT_NE(identityShape, nullptr);
  EXPECT_TRUE(identityShape->isInverseFillType());

  inverseEmpty.toggleInverseFillType();
  EXPECT_TRUE(inverseEmpty.isEmpty());
  EXPECT_FALSE(inverseEmpty.isInverseFillType());
  EXPECT_EQ(Shape::MakeFrom(inverseEmpty), nullptr);
}

TGFX_TEST(ClipTest, Overview) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr int margin = 50;
  constexpr int cellSize = 200;
  constexpr int columns = 5;
  constexpr int rows = 5;
  constexpr int surfaceWidth = margin * 2 + cellSize * columns;
  constexpr int surfaceHeight = margin * 2 + cellSize * rows;
  auto surface = Surface::Make(context, surfaceWidth, surfaceHeight);
  auto canvas = surface->getCanvas();
  const auto cell = Rect::MakeWH(cellSize, cellSize);
  Paint fillPaint = {};
  fillPaint.setColor({0.72f, 0.22f, 0.18f, 1.0f});

  // ---------- Rect single-element variants ----------
  // Case 1: Rect under shear, AA. Non-orthogonal axes, RectEffect transform variant.
  {
    canvas->save();
    canvas->translate(margin + cellSize / 2, margin + cellSize / 2);
    Matrix shear = Matrix::I();
    shear.setSkew(0.3f, 0);
    canvas->concat(shear);
    canvas->clipRect(Rect::MakeXYWH(-60, -60, 120, 120), true);
    canvas->resetMatrix();
    canvas->translate(margin, margin);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 2: Perspective Rect clip, NonAA. Falls back to mask texture path.
  {
    canvas->save();
    canvas->translate(margin + cellSize + cellSize / 2, margin + cellSize / 2);
    Matrix persp = Matrix::I();
    persp.setAll(1, 0, 0, 0, 1, 0, 0.002f, 0, 1);
    canvas->concat(persp);
    canvas->clipRect(Rect::MakeXYWH(-70, -70, 140, 140), false);
    canvas->resetMatrix();
    canvas->translate(margin + cellSize, margin);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // ---------- RRect single-element variants ----------
  // Case 3: Simple RRect (uniform radii) AA, identity. RRectEffect identity variant.
  {
    canvas->save();
    canvas->translate(margin + 2 * cellSize, margin);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(30, 30, 140, 140), 25, 25), true);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 4: Complex RRect (4 distinct radii), identity, AA. RRectEffect identity variant.
  {
    canvas->save();
    canvas->translate(margin + 3 * cellSize, margin);
    canvas->clipRRect(RRect::MakeRectRadii(Rect::MakeXYWH(30, 30, 140, 140),
                                           {{{50, 50}, {12, 30}, {8, 8}, {30, 15}}}),
                      true);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 5: Rotated Simple RRect, AA. RRectEffect transform variant.
  {
    canvas->save();
    canvas->translate(margin + 4 * cellSize + cellSize / 2, margin + cellSize / 2);
    canvas->rotate(20);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(-70, -55, 140, 110), 20, 20), true);
    canvas->translate(-cellSize / 2, -cellSize / 2);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 6: Perspective Simple RRect, AA. Falls back to mask texture path.
  {
    canvas->save();
    canvas->translate(margin + cellSize / 2, margin + cellSize + cellSize / 2);
    Matrix persp = Matrix::I();
    persp.setAll(1, 0, 0, 0, 1, 0, 0.002f, 0, 1);
    canvas->concat(persp);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(-70, -70, 140, 140), 25, 25), true);
    canvas->resetMatrix();
    canvas->translate(margin, margin + cellSize);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // ---------- Path single-element variants ----------
  // Case 7: Pentagon Path NonAA. With antiAlias off the FreeType rasterizer binarizes the coverage
  // (see FTPathRasterizer::onReadPixels), so this case keeps hard edges instead of matching the AA
  // variant.
  {
    canvas->save();
    canvas->translate(margin + cellSize + cellSize / 2, margin + cellSize + cellSize / 2);
    canvas->clipPath(MakePath({{0, -75}, {72, -23}, {44, 60}, {-44, 60}, {-72, -23}}), false);
    canvas->translate(-cellSize / 2, -cellSize / 2);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 8: Inverse-fill Path. The inset rect is excluded from the clip, leaving an outer frame
  // where fills remain visible.
  {
    canvas->save();
    canvas->translate(margin + 2 * cellSize, margin + cellSize);
    Path path = {};
    path.addRect(Rect::MakeXYWH(40, 40, 120, 120));
    path.toggleInverseFillType();
    canvas->clipPath(path);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // ---------- Multi-element combinations ----------
  // Case 9: Two RRects with offset bounds. The intersection's TR/BL corners equal neither A's nor
  // B's, so ConservativeIntersect falls back to IsInnerToCorners and fails because the points lie
  // outside both rounded corners. Both elements survive and produce two FPs.
  {
    canvas->save();
    canvas->translate(margin + 3 * cellSize, margin + cellSize);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(20, 20, 140, 140), 50, 50), true);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(60, 60, 140, 140), 50, 50), true);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 10: 5 RRects overflow. First 4 use analytic FP, 5th falls to mask.
  {
    canvas->save();
    canvas->translate(margin + 4 * cellSize, margin + cellSize);
    for (int i = 0; i < 5; ++i) {
      canvas->translate(cellSize / 2, cellSize / 2);
      canvas->rotate(static_cast<float>(i) * 10.f + 5.f);
      canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(-70, -70, 140, 140), 12, 12), true);
      canvas->resetMatrix();
      canvas->translate(margin + 4 * cellSize, margin + cellSize);
    }
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 11: Duplicate non-rect Path clip. Two separately constructed Paths with identical
  // geometry bypass isSame() elimination, so both survive to the mask path.
  {
    canvas->save();
    canvas->translate(margin + cellSize / 2, margin + 2 * cellSize + cellSize / 2);
    auto pathA = MakePath({{0, -75}, {72, -23}, {44, 60}, {-44, 60}, {-72, -23}});
    auto pathB = MakePath({{0, -75}, {72, -23}, {44, 60}, {-44, 60}, {-72, -23}});
    canvas->clipPath(pathA);
    canvas->clipPath(pathB);
    canvas->translate(-cellSize / 2, -cellSize / 2);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 12: Inverse-fill clip whose geometry covers the current clip bounds. Combined with the
  // cell-range clipRect, the keep-region collapses to empty and the drawRect is fully suppressed
  // via the fast-path that retires the clip stack to Empty.
  {
    canvas->save();
    canvas->translate(margin + cellSize, margin + 2 * cellSize);
    canvas->clipRect(cell);
    Path inverseFill = {};
    inverseFill.addRect(Rect::MakeLTRB(-10, -10, cellSize + 10, cellSize + 10));
    inverseFill.toggleInverseFillType();
    canvas->clipPath(inverseFill);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // Case 13: Outer RRect clip combined with an inverse-fill rect clip whose shape sits inside the
  // RRect. The keep-region is the RRect interior minus the inverse shape, producing a rounded
  // outer frame with a rectangular cutout in the middle.
  {
    canvas->save();
    canvas->translate(margin + 2 * cellSize, margin + 2 * cellSize);
    canvas->clipRRect(RRect::MakeRectXY(Rect::MakeXYWH(20, 20, 160, 160), 30, 30));
    Path inverseHole = {};
    inverseHole.addRect(Rect::MakeXYWH(60, 60, 80, 80));
    inverseHole.toggleInverseFillType();
    canvas->clipPath(inverseHole);
    canvas->drawRect(cell, fillPaint);
    canvas->restore();
  }

  // ---------- State degeneracy ----------
  // Case 14: ClipStack updates its uniqueID when transitioning to the Empty state. Without that
  // update, the second drawRect can be incorrectly batched with the first one's (Empty) clip via
  // stale-uniqueID comparison and get fully suppressed, even though after restore the clip is
  // back to wide-open.
  {
    canvas->save();
    canvas->translate(margin + 3 * cellSize, margin + 2 * cellSize);
    canvas->save();
    Path path = {};
    path.addRect(Rect::MakeXYWH(500, 500, 50, 50));
    canvas->clipPath(path);
    canvas->drawRect(Rect::MakeXYWH(20, 20, 80, 80), fillPaint);
    canvas->restore();
    canvas->drawRect(Rect::MakeXYWH(50, 50, 100, 100), fillPaint);
    canvas->restore();
  }

  // ---------- Smoothed RRect variants ----------
  Paint generalPaint = {};
  generalPaint.setColor(Color::Red());
  Paint smoothPaint = {};
  smoothPaint.setColor(Color::White());
  const std::array<Point, 4> smoothRadii = {{{30, 30}, {0, 0}, {35, 20}, {20, 30}}};
  // Case 15: Smoothed Complex RRect mixing circular, elliptical and sharp corners at full
  // smoothness, AA, identity. SmoothRRectEffect identity variant.
  {
    const auto rect = Rect::MakeXYWH(30, 30, 140, 140);
    canvas->save();
    canvas->translate(margin + 4 * cellSize, margin + 2 * cellSize);
    canvas->save();
    canvas->clipRRect(RRect::MakeRectRadii(rect, smoothRadii), true);
    canvas->drawRect(cell, generalPaint);
    canvas->restore();
    canvas->clipRRect(RRect::MakeRectRadii(rect, smoothRadii, 1.0f), true);
    canvas->drawRect(cell, smoothPaint);
    canvas->restore();
    TGFX_PRIVATE_ACCESS({
      auto* fp = FlushAndGetLastCoverageFP(surface);
      ASSERT_NE(fp, nullptr);
      EXPECT_EQ(fp->classID(), SmoothRRectEffect::ClassID());
    });
  }

  // Case 16: Case 15 without AA. SmoothRRectEffect identity variant.
  {
    const auto rect = Rect::MakeXYWH(30, 30, 140, 140);
    canvas->save();
    canvas->translate(margin, margin + 3 * cellSize);
    canvas->save();
    canvas->clipRRect(RRect::MakeRectRadii(rect, smoothRadii), false);
    canvas->drawRect(cell, generalPaint);
    canvas->restore();
    canvas->clipRRect(RRect::MakeRectRadii(rect, smoothRadii, 1.0f), false);
    canvas->drawRect(cell, smoothPaint);
    canvas->restore();
    TGFX_PRIVATE_ACCESS({
      auto* fp = FlushAndGetLastCoverageFP(surface);
      ASSERT_NE(fp, nullptr);
      EXPECT_EQ(fp->classID(), SmoothRRectEffect::ClassID());
    });
  }

  // Case 17: The same corners as case 15 at a small smoothness, AA, identity. SmoothRRectEffect
  // identity variant.
  {
    const auto rect = Rect::MakeXYWH(30, 30, 140, 140);
    canvas->save();
    canvas->translate(margin + cellSize, margin + 3 * cellSize);
    canvas->save();
    canvas->clipRRect(RRect::MakeRectRadii(rect, smoothRadii), true);
    canvas->drawRect(cell, generalPaint);
    canvas->restore();
    canvas->clipRRect(RRect::MakeRectRadii(rect, smoothRadii, 0.1f), true);
    canvas->drawRect(cell, smoothPaint);
    canvas->restore();
    TGFX_PRIVATE_ACCESS({
      auto* fp = FlushAndGetLastCoverageFP(surface);
      ASSERT_NE(fp, nullptr);
      EXPECT_EQ(fp->classID(), SmoothRRectEffect::ClassID());
    });
  }

  // Case 18: Smoothed Complex RRect mixing circular, elliptical and sharp corners at full
  // smoothness under a non-uniform scale followed by a rotation, AA. SmoothRRectEffect transform
  // variant.
  {
    const auto rect = Rect::MakeXYWH(-30, -50, 60, 100);
    const std::array<Point, 4> radii = {{{15, 15}, {0, 0}, {12, 10}, {10, 15}}};
    canvas->save();
    canvas->translate(margin + 2 * cellSize + cellSize / 2, margin + 3 * cellSize + cellSize / 2);
    canvas->rotate(20);
    canvas->scale(2, 1);
    canvas->save();
    canvas->clipRRect(RRect::MakeRectRadii(rect, radii), true);
    canvas->resetMatrix();
    canvas->translate(margin + 2 * cellSize, margin + 3 * cellSize);
    canvas->drawRect(cell, generalPaint);
    canvas->restore();
    canvas->clipRRect(RRect::MakeRectRadii(rect, radii, 1.0f), true);
    canvas->resetMatrix();
    canvas->translate(margin + 2 * cellSize, margin + 3 * cellSize);
    canvas->drawRect(cell, smoothPaint);
    canvas->restore();
    TGFX_PRIVATE_ACCESS({
      auto* fp = FlushAndGetLastCoverageFP(surface);
      ASSERT_NE(fp, nullptr);
      EXPECT_EQ(fp->classID(), SmoothRRectEffect::ClassID());
    });
  }

  // Case 19: The same corners as case 15 at full smoothness under perspective, AA. Falls back to
  // mask texture path.
  {
    const auto rect = Rect::MakeXYWH(-70, -70, 140, 140);
    canvas->save();
    canvas->translate(margin + 3 * cellSize + cellSize / 2, margin + 3 * cellSize + cellSize / 2);
    Matrix persp = Matrix::I();
    persp.setAll(1, 0, 0, 0, 1, 0, 0.002f, 0, 1);
    canvas->concat(persp);
    canvas->save();
    canvas->clipRRect(RRect::MakeRectRadii(rect, smoothRadii), true);
    canvas->resetMatrix();
    canvas->translate(margin + 3 * cellSize, margin + 3 * cellSize);
    canvas->drawRect(cell, generalPaint);
    canvas->restore();
    canvas->clipRRect(RRect::MakeRectRadii(rect, smoothRadii, 1.0f), true);
    canvas->resetMatrix();
    canvas->translate(margin + 3 * cellSize, margin + 3 * cellSize);
    canvas->drawRect(cell, smoothPaint);
    canvas->restore();
    TGFX_PRIVATE_ACCESS({
      auto* fp = FlushAndGetLastCoverageFP(surface);
      ASSERT_NE(fp, nullptr);
      EXPECT_NE(fp->classID(), SmoothRRectEffect::ClassID());
    });
  }

  // Case 20: NonAA clip with S2 fragments beyond the ellipse's horizontal or vertical centerline.
  // SmoothRRectEffect identity variant.
  {
    const auto rect = Rect::MakeXYWH(0, 50, 200, 100);
    const std::array<Point, 4> radii = {{{100, 10}, {0, 0}, {0, 0}, {0, 0}}};
    canvas->save();
    canvas->translate(margin + 4 * cellSize, margin + 3 * cellSize);
    canvas->save();
    canvas->clipRRect(RRect::MakeRectRadii(rect, radii), false);
    canvas->drawRect(cell, generalPaint);
    canvas->restore();
    canvas->clipRRect(RRect::MakeRectRadii(rect, radii, 0.5f), false);
    canvas->drawRect(cell, smoothPaint);
    canvas->restore();
    TGFX_PRIVATE_ACCESS({
      auto* fp = FlushAndGetLastCoverageFP(surface);
      ASSERT_NE(fp, nullptr);
      EXPECT_EQ(fp->classID(), SmoothRRectEffect::ClassID());
    });
  }

  // Case 21: AA clip with S2 fragments beyond the ellipse's horizontal or vertical centerline.
  // SmoothRRectEffect identity variant.
  {
    const auto rect = Rect::MakeXYWH(50, 50, 100, 100);
    const std::array<Point, 4> radii = {{{10, 40}, {0, 0}, {0, 0}, {0, 0}}};
    canvas->save();
    canvas->translate(margin, margin + 4 * cellSize);
    canvas->save();
    canvas->clipRRect(RRect::MakeRectRadii(rect, radii), true);
    canvas->drawRect(cell, generalPaint);
    canvas->restore();
    canvas->clipRRect(RRect::MakeRectRadii(rect, radii, 0.75f), true);
    canvas->drawRect(cell, smoothPaint);
    canvas->restore();
    TGFX_PRIVATE_ACCESS({
      auto* fp = FlushAndGetLastCoverageFP(surface);
      ASSERT_NE(fp, nullptr);
      EXPECT_EQ(fp->classID(), SmoothRRectEffect::ClassID());
    });
  }

  EXPECT_TRUE(Baseline::Compare(surface, "ClipTest/ClipOverview"));
}

}  // namespace tgfx
