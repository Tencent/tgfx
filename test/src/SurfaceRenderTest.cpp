/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "core/PathRef.h"
#include "core/PictureRecords.h"
#include "core/images/SubsetImage.h"
#include "core/shapes/AppendShape.h"
#include "core/shapes/ProviderShape.h"
#include "gpu/DrawingManager.h"
#include "gpu/RenderContext.h"
#include "gpu/resources/TextureView.h"
#include "tgfx/core/Buffer.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/platform/ImageReader.h"
#include "utils/TestUtils.h"
#include "utils/common.h"

namespace tgfx {

// ==================== Surface Tests ====================

TGFX_TEST(SurfaceRenderTest, WrappedTextureOrigin) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  for (auto origin : {ImageOrigin::TopLeft, ImageOrigin::BottomLeft}) {
    SCOPED_TRACE(origin == ImageOrigin::TopLeft ? "TopLeft" : "BottomLeft");
    auto texture = context->gpu()->createTexture(
        {16, 16, PixelFormat::RGBA_8888, false, 1,
         TextureUsage::TEXTURE_BINDING | TextureUsage::RENDER_ATTACHMENT});
    ASSERT_TRUE(texture);
    auto surface = Surface::MakeFrom(context, texture->getBackendTexture(), origin);
    ASSERT_TRUE(surface);
    auto canvas = surface->getCanvas();
    canvas->clear(Color::White());
    Paint paint;
    paint.setColor(Color::Red());
    canvas->drawRect(Rect::MakeXYWH(2, 1, 8, 5), paint);
    EXPECT_EQ(surface->getColor(4, 3), PMColor::Red());
    EXPECT_EQ(surface->getColor(4, 12), PMColor::White());

    // Reading the same storage with the opposite origin must reverse the rows.
    surface = nullptr;
    auto opposite = origin == ImageOrigin::TopLeft ? ImageOrigin::BottomLeft : ImageOrigin::TopLeft;
    auto reversed = Surface::MakeFrom(context, texture->getBackendTexture(), opposite);
    ASSERT_TRUE(reversed);
    EXPECT_EQ(reversed->getColor(4, 3), PMColor::White());
    EXPECT_EQ(reversed->getColor(4, 12), PMColor::Red());
  }
}

TGFX_TEST(SurfaceRenderTest, ImageSnapshot) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto width = 200;
  auto height = 200;
  auto texture = context->gpu()->createTexture(
      {width, height, PixelFormat::RGBA_8888, false, 1,
       TextureUsage::TEXTURE_BINDING | TextureUsage::RENDER_ATTACHMENT});
  ASSERT_TRUE(texture != nullptr);
  auto surface =
      Surface::MakeFrom(context, texture->getBackendTexture(), ImageOrigin::BottomLeft, 4);
  ASSERT_TRUE(surface != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear();
  canvas->drawImage(image);
  auto snapshotImage = surface->makeImageSnapshot();
  auto snapshotImage2 = surface->makeImageSnapshot();
  EXPECT_TRUE(snapshotImage == snapshotImage2);
  auto compareSurface = Surface::Make(context, width, height);
  auto compareCanvas = compareSurface->getCanvas();
  compareCanvas->drawImage(snapshotImage);
  EXPECT_TRUE(Baseline::Compare(compareSurface, "SurfaceRenderTest/ImageSnapshot1"));
  canvas->drawImage(image, 100, 100);
  EXPECT_TRUE(Baseline::Compare(surface, "SurfaceRenderTest/ImageSnapshot_Surface1"));
  compareCanvas->clear();
  compareCanvas->drawImage(snapshotImage);
  EXPECT_TRUE(Baseline::Compare(compareSurface, "SurfaceRenderTest/ImageSnapshot1"));

  surface = Surface::Make(context, width, height, false, 4);
  canvas = surface->getCanvas();
  snapshotImage = surface->makeImageSnapshot();
  TGFX_PRIVATE_ACCESS(auto renderTargetProxy = surface->renderContext->renderTarget;)
  snapshotImage = nullptr;
  canvas->drawImage(image);
  context->flushAndSubmit();
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(renderTargetProxy == surface->renderContext->renderTarget);)
  snapshotImage = surface->makeImageSnapshot();
  snapshotImage2 = surface->makeImageSnapshot();
  EXPECT_TRUE(snapshotImage == snapshotImage2);
  compareCanvas->clear();
  compareCanvas->drawImage(snapshotImage);
  EXPECT_TRUE(Baseline::Compare(compareSurface, "SurfaceRenderTest/ImageSnapshot2"));
  canvas->drawImage(image, 100, 100);
  EXPECT_TRUE(Baseline::Compare(surface, "SurfaceRenderTest/ImageSnapshot_Surface2"));
  compareCanvas->clear();
  compareCanvas->drawImage(snapshotImage);
  EXPECT_TRUE(Baseline::Compare(compareSurface, "SurfaceRenderTest/ImageSnapshot2"));
}

// ==================== Dst Texture Tests ====================

TGFX_TEST(SurfaceRenderTest, EmptyLocalBounds) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto width = 800;
  auto height = 600;
  auto renderTarget = RenderTarget::Make(context, width, height);
  auto backendRenderTarget = renderTarget->getBackendRenderTarget();

  auto surface = Surface::MakeFrom(context, backendRenderTarget, ImageOrigin::BottomLeft);
  auto canvas = surface->getCanvas();
  canvas->clear();
  auto paint = Paint();
  auto clipPath = Path();
  clipPath.addRect(Rect::MakeLTRB(0, 0, 400, 300));

  paint.setColor(Color::FromRGBA(0, 255, 0));
  canvas->drawPath(clipPath, paint);
  canvas->clipPath(clipPath);
  auto drawPath = Path();
  drawPath.addRoundRect(Rect::MakeLTRB(100, 100, 300, 250), 30.f, 30.f);
  paint.setColor(Color::FromRGBA(255, 0, 0));
  canvas->drawPath(drawPath, paint);
  auto matrix = Matrix::MakeTrans(750, 0);
  paint.setColor(Color::FromRGBA(0, 0, 255));
  drawPath.transform(matrix);
  paint.setBlendMode(BlendMode::SoftLight);
  canvas->drawPath(drawPath, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "SurfaceRenderTest/EmptyLocalBounds"));
}

TGFX_TEST(SurfaceRenderTest, OutOfRenderTarget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto width = 800;
  auto height = 600;
  auto renderTarget = RenderTarget::Make(context, width, height);
  auto backendRenderTarget = renderTarget->getBackendRenderTarget();

  auto surface = Surface::MakeFrom(context, backendRenderTarget, ImageOrigin::BottomLeft);
  auto canvas = surface->getCanvas();
  canvas->clear();
  auto paint = Paint();
  auto clipPath = Path();
  clipPath.addRect(Rect::MakeLTRB(0, 0, 400, 300));

  paint.setColor(Color::FromRGBA(0, 255, 0));
  canvas->drawPath(clipPath, paint);
  canvas->clipPath(clipPath);
  auto drawPath = Path();
  drawPath.addRect(Rect::MakeLTRB(100, 100, 300, 250));
  paint.setColor(Color::FromRGBA(255, 0, 0));
  canvas->drawPath(drawPath, paint);
  auto matrix = Matrix::MakeTrans(750, 0);
  paint.setColor(Color::FromRGBA(0, 0, 255));
  drawPath.transform(matrix);
  paint.setBlendMode(BlendMode::SoftLight);
  canvas->drawPath(drawPath, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "SurfaceRenderTest/OutOfRenderTarget"));
}

TGFX_TEST(SurfaceRenderTest, ClipPathOrigin) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto width = 200;
  auto height = 300;

  Path trianglePath;
  trianglePath.moveTo(100, 50);
  trianglePath.lineTo(150, 120);
  trianglePath.lineTo(50, 120);
  trianglePath.close();

  Paint paint;
  paint.setColor(Color::Red());

  auto topLeftSurface = Surface::Make(context, width, height);
  ASSERT_TRUE(topLeftSurface != nullptr);
  auto canvas = topLeftSurface->getCanvas();
  canvas->clear(Color::White());
  canvas->save();
  canvas->clipPath(trianglePath);
  canvas->drawRect(Rect::MakeWH(width, height), paint);
  canvas->restore();
  EXPECT_TRUE(Baseline::Compare(topLeftSurface, "SurfaceRenderTest/ClipPathOrigin"));

  auto texture = context->gpu()->createTexture(
      {width, height, PixelFormat::RGBA_8888, false, 1,
       TextureUsage::TEXTURE_BINDING | TextureUsage::RENDER_ATTACHMENT});
  ASSERT_TRUE(texture != nullptr);
  auto bottomLeftSurface =
      Surface::MakeFrom(context, texture->getBackendTexture(), ImageOrigin::BottomLeft);
  ASSERT_TRUE(bottomLeftSurface != nullptr);
  canvas = bottomLeftSurface->getCanvas();
  canvas->clear(Color::White());
  canvas->save();
  canvas->clipPath(trianglePath);
  canvas->drawRect(Rect::MakeWH(width, height), paint);
  canvas->restore();
  EXPECT_TRUE(Baseline::Compare(bottomLeftSurface, "SurfaceRenderTest/ClipPathOrigin"));
}

}  // namespace tgfx
