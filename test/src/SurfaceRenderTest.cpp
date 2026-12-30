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

#include <vector>
#include "core/PathRef.h"
#include "core/PictureRecords.h"
#include "core/images/SubsetImage.h"
#include "core/images/TextureImage.h"
#include "core/shapes/AppendShape.h"
#include "core/shapes/ProviderShape.h"
#include "gpu/DrawingManager.h"
#include "gpu/ProxyProvider.h"
#include "gpu/RenderContext.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/resources/TextureView.h"
#include "tgfx/core/Buffer.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/SurfaceReadback.h"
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

TGFX_TEST(SurfaceRenderTest, ReuseAfterReadback) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  context->purgeResourcesUntilMemoryTo(0);
  const auto before = context->memoryUsage();
  constexpr int size = 512;
  std::vector<std::shared_ptr<SurfaceReadback>> reads;
  for (int i = 0; i < 4; ++i) {
    auto surface = Surface::Make(context, size, size);
    ASSERT_NE(surface, nullptr);
    surface->getCanvas()->clear(i % 2 ? Color::Green() : Color::Red());
    auto read = surface->asyncReadPixels(Rect::MakeWH(1, 1));
    ASSERT_NE(read, nullptr);
    reads.push_back(std::move(read));
  }
  ASSERT_TRUE(context->flushAndSubmit(true));
  // One color attachment and four small readback buffers should fit below two attachments.
  EXPECT_LT(context->memoryUsage(), before + 2 * size * size * 4);
  for (size_t i = 0; i < reads.size(); ++i) {
    auto pixels = static_cast<const uint8_t*>(reads[i]->lockPixels(context));
    ASSERT_NE(pixels, nullptr);
    EXPECT_EQ(pixels[1], i % 2 ? 255 : 0);
    EXPECT_EQ(pixels[3], 255);
    reads[i]->unlockPixels(context);
  }
}

TGFX_TEST(SurfaceRenderTest, ReuseBlurChainPreservesEarlierDraw) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto output = Surface::Make(context, 128, 64);
  ASSERT_NE(output, nullptr);
  auto blur = ImageFilter::Blur(2, 2, TileMode::Clamp);
  for (int i = 0; i < 2; ++i) {
    auto source = Surface::Make(context, 64, 64);
    ASSERT_NE(source, nullptr);
    source->getCanvas()->clear(i == 0 ? Color::Red() : Color::Blue());
    auto image = source->makeImageSnapshot();
    for (int pass = 0; pass < 3; ++pass) {
      image = image->makeWithFilter(blur);
      ASSERT_NE(image, nullptr);
    }
    output->getCanvas()->drawImage(image, i == 0 ? 0.f : 64.f, 0.f);
    ASSERT_NE(output->makeImageSnapshot(), nullptr);
  }
  ASSERT_TRUE(context->flushAndSubmit(true));
  EXPECT_EQ(output->getColor(32, 32), PMColor::Red());
  EXPECT_EQ(output->getColor(96, 32), PMColor::Blue());
}

TGFX_TEST(SurfaceRenderTest, ReuseFilterChain) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  context->purgeResourcesUntilMemoryTo(0);
  const auto before = context->memoryUsage();
  constexpr int size = 512;
  auto manager = context->drawingManager();
  auto target = RenderTargetProxy::Make(context, size, size, false);
  ASSERT_NE(target, nullptr);
  manager->addOpsRenderTask(target, {}, PMColor::Red());
  for (int i = 0; i < 6; ++i) {
    auto fp = TextureEffect::Make(manager->drawingAllocator(), target->asTextureProxy());
    target = RenderTargetProxy::Make(context, size, size, false);
    ASSERT_TRUE(manager->fillRTWithFP(target, std::move(fp), 0));
  }
  auto output = Surface::Make(context, 1, 1);
  ASSERT_NE(output, nullptr);
  output->getCanvas()->drawImage(TextureImage::Wrap(target->asTextureProxy(), nullptr));
  target.reset();
  ASSERT_TRUE(context->flushAndSubmit(true));
  // Adjacent passes overlap, but every other pass can reuse the same attachment.
  EXPECT_LT(context->memoryUsage(), before + 3 * size * size * 4);
  EXPECT_EQ(output->getColor(0, 0), PMColor::Red());
}

TGFX_TEST(SurfaceRenderTest, CopyTextureReusePreservesEarlierDraw) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto source = RenderTargetProxy::Make(context, 32, 32, false);
  ASSERT_NE(source, nullptr);
  std::shared_ptr<Surface> outputs[2];
  for (int i = 0; i < 2; ++i) {
    manager->addOpsRenderTask(source, {}, i == 0 ? PMColor::Red() : PMColor::Blue());
    // Both use 16x16 storage. The second copy initializes only its 9x9 logical image.
    int size = i == 0 ? 16 : 9;
    auto copy = context->proxyProvider()->createTextureProxy(
        {}, size, size, PixelFormat::RGBA_8888, false, ImageOrigin::TopLeft, BackingFit::Approx);
    ASSERT_NE(copy, nullptr);
    manager->addRenderTargetCopyTask(source, copy, 32 - size, 32 - size);
    outputs[i] = Surface::Make(context, 16, 16);
    ASSERT_NE(outputs[i], nullptr);
    outputs[i]->getCanvas()->drawImage(TextureImage::Wrap(std::move(copy), nullptr));
    // Close this draw before recording the next copy into the same storage.
    ASSERT_NE(outputs[i]->makeImageSnapshot(), nullptr);
  }
  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);
  ASSERT_TRUE(context->submit(std::move(recording), true));
  EXPECT_EQ(outputs[0]->getColor(0, 0), PMColor::Red());
  EXPECT_EQ(outputs[1]->getColor(0, 0), PMColor::Blue());
  EXPECT_EQ(outputs[1]->getColor(8, 8), PMColor::Blue());
  EXPECT_EQ(outputs[1]->getColor(9, 9), PMColor::Transparent());
}

TGFX_TEST(SurfaceRenderTest, CopyTextureRetainedByLaterRecording) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto source = RenderTargetProxy::Make(context, 16, 16, false);
  ASSERT_NE(source, nullptr);
  std::weak_ptr<TextureProxy> firstCopy;
  for (auto color : {PMColor::Red(), PMColor::Blue()}) {
    manager->addOpsRenderTask(source, {}, color);
    auto copy = source->makeTextureProxy();
    ASSERT_NE(copy, nullptr);
    if (color == PMColor::Red()) {
      firstCopy = copy;
    }
    manager->addRenderTargetCopyTask(source, std::move(copy), 0, 0);
  }
  auto first = context->flush();
  ASSERT_NE(first, nullptr);

  // At the first flush both copies were temporary. Only the later recording needs the red one.
  auto output = Surface::Make(context, 16, 16);
  ASSERT_NE(output, nullptr);
  auto image = TextureImage::Wrap(firstCopy.lock(), nullptr);
  ASSERT_NE(image, nullptr);
  output->getCanvas()->drawImage(std::move(image));
  auto second = context->flush();
  ASSERT_NE(second, nullptr);
  ASSERT_TRUE(context->submit(std::move(second), true));
  EXPECT_EQ(output->getColor(0, 0), PMColor::Red());
}

TGFX_TEST(SurfaceRenderTest, SnapshotReadInLaterRecording) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = Surface::Make(context, 32, 32);
  ASSERT_NE(source, nullptr);
  source->getCanvas()->clear(Color::Red());
  auto image = source->makeImageSnapshot();
  ASSERT_NE(image, nullptr);
  source.reset();
  auto temp = Surface::Make(context, 32, 32);
  ASSERT_NE(temp, nullptr);
  temp->getCanvas()->clear(Color::Green());
  auto read = temp->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_NE(read, nullptr);
  temp.reset();
  auto first = context->flush();
  ASSERT_NE(first, nullptr);

  // Only the second batch still holds the snapshot when the first batch is encoded.
  auto output = Surface::Make(context, 32, 32);
  ASSERT_NE(output, nullptr);
  output->getCanvas()->drawImage(std::move(image));
  auto second = context->flush();
  ASSERT_NE(second, nullptr);
  ASSERT_TRUE(context->submit(std::move(second), true));
  EXPECT_EQ(output->getColor(0, 0), PMColor::Red());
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
