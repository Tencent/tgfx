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

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>
#include "core/images/CodecImage.h"
#include "core/images/RasterizedImage.h"
#include "core/images/SubsetImage.h"
#include "core/images/TransformImage.h"
#include "core/utils/PixelFormatUtil.h"
#include "gpu/CoordTransform.h"
#include "gpu/ProxyProvider.h"
#include "gpu/ResourceCache.h"
#include "gpu/TPArgs.h"
#include "gpu/proxies/TextureProxy.h"
#include "gpu/resources/TextureView.h"
#include "gtest/gtest.h"
#include "tgfx/core/Bitmap.h"
#include "tgfx/core/Buffer.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageBuffer.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageGenerator.h"
#include "tgfx/core/ImageProvider.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Surface.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(ImageRenderTest, DecodedScaledImageCache) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr auto path = "resources/apitest/mandrill_128.png";
  auto source = MakeImage(path);
  ASSERT_NE(source, nullptr);
  // Use a separate decoder so the reference draw leaves the tested cache cold.
  auto referenceSource = Image::MakeFrom(MakeImageCodec(path));
  ASSERT_NE(referenceSource, nullptr);
  constexpr int width = 64;
  constexpr int height = 80;
  auto image = source->makeScaled(width, height);
  auto reference = referenceSource->makeScaled(width, height);
  ASSERT_NE(image, nullptr);
  ASSERT_NE(reference, nullptr);
  auto surface = Surface::Make(context, width, height);
  ASSERT_NE(surface, nullptr);
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> expected(info.byteSize()), actual(info.byteSize());
  surface->getCanvas()->drawImage(reference);
  ASSERT_TRUE(surface->readPixels(info, expected.data()));
  ASSERT_EQ(expected[3], 255);

  auto prepared = image->makeDecoded(context);
  ASSERT_NE(prepared, image);
  ASSERT_EQ(prepared->width(), image->width());
  ASSERT_EQ(prepared->height(), image->height());
  auto texture = prepared->makeTextureImage(context);
  ASSERT_NE(texture, nullptr);
  auto backend = texture->getBackendTexture(context);
  ASSERT_TRUE(backend.isValid());
  EXPECT_EQ(backend.width(), width);
  EXPECT_EQ(backend.height(), width);
  surface->getCanvas()->clear();
  surface->getCanvas()->drawImage(prepared);
  ASSERT_TRUE(surface->readPixels(info, actual.data()));
  EXPECT_EQ(actual, expected);

  texture.reset();
  prepared.reset();
  EXPECT_EQ(image->makeDecoded(context), image);
  auto sharedImage = source->makeScaled(width, height);
  ASSERT_NE(sharedImage, nullptr);
  EXPECT_EQ(sharedImage->makeDecoded(context), sharedImage);

  surface->getCanvas()->clear();
  surface->getCanvas()->drawImage(image);
  ASSERT_TRUE(surface->readPixels(info, actual.data()));
  EXPECT_EQ(actual, expected);
}

static std::shared_ptr<Image> MakeCroppedImage(const std::shared_ptr<Image>& source) {
  return source->makeScaled(64, 64)->makeSubset(Rect::MakeXYWH(32, 16, 24, 24))->makeRasterized();
}

TGFX_TEST(ImageRenderTest, DecodedScaledSubsetCache) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr auto path = "resources/apitest/mandrill_128.png";
  auto source = MakeImage(path);
  ASSERT_NE(source, nullptr);
  // Use a separate decoder so the reference draw leaves the tested cache cold.
  auto referenceSource = Image::MakeFrom(MakeImageCodec(path));
  ASSERT_NE(referenceSource, nullptr);
  auto image = MakeCroppedImage(source);
  ASSERT_NE(image, nullptr);
  auto surface = Surface::Make(context, 24, 24);
  ASSERT_NE(surface, nullptr);
  auto info = ImageInfo::Make(24, 24, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> expected(info.byteSize()), actual(info.byteSize());
  surface->getCanvas()->drawImage(MakeCroppedImage(referenceSource));
  ASSERT_TRUE(surface->readPixels(info, expected.data()));
  ASSERT_EQ(expected[3], 255);

  surface->getCanvas()->clear();
  surface->getCanvas()->drawImage(image->makeDecoded());
  ASSERT_TRUE(surface->readPixels(info, actual.data()));
  EXPECT_EQ(actual, expected);
  EXPECT_EQ(image->makeDecoded(context), image);
  auto sharedImage = MakeCroppedImage(source);
  ASSERT_NE(sharedImage, nullptr);
  EXPECT_EQ(sharedImage->makeDecoded(context), sharedImage);

  surface->getCanvas()->clear();
  surface->getCanvas()->drawImage(image);
  ASSERT_TRUE(surface->readPixels(info, actual.data()));
  EXPECT_EQ(actual, expected);
}

namespace {
// Records when and where the generator runs, including failed buffer requests.
class CountingImageGenerator : public ImageGenerator {
 public:
  explicit CountingImageGenerator(std::shared_ptr<ImageBuffer> buffer)
      : ImageGenerator(4, 4), buffer(std::move(buffer)) {
  }

  bool isAlphaOnly() const override {
    return false;
  }

  mutable std::atomic<int> decodeCount = 0;
  mutable std::atomic<bool> onCaller = false;

 protected:
  std::shared_ptr<ImageBuffer> onMakeBuffer(bool) const override {
    onCaller = std::this_thread::get_id() == caller;
    ++decodeCount;
    return buffer;
  }

 private:
  const std::thread::id caller = std::this_thread::get_id();
  std::shared_ptr<ImageBuffer> buffer;
};

// A failed read must propagate through scaling and orientation to the original image.
class FailingCodec : public ImageCodec {
 public:
  FailingCodec() : ImageCodec(8, 8, Orientation::RightTop) {
  }

  mutable std::atomic<int> reads = 0;

 protected:
  bool onReadPixels(ColorType, AlphaType, size_t, std::shared_ptr<ColorSpace>,
                    void*) const override {
    ++reads;
    return false;
  }
};

std::shared_ptr<ImageBuffer> MakeTestBuffer() {
  Bitmap bitmap(4, 4, false, false);
  auto info = ImageInfo::Make(4, 4, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(info.byteSize(), 255);
  return bitmap.writePixels(info, pixels.data()) ? bitmap.makeBuffer() : nullptr;
}
}  // namespace

TGFX_TEST(ImageRenderTest, DecodedSyncFailure) {
  auto generator = std::make_shared<CountingImageGenerator>(nullptr);
  auto image = Image::MakeFrom(generator);
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(image->makeDecoded(nullptr, false), image);
  EXPECT_EQ(generator->decodeCount.load(), 1);
  EXPECT_TRUE(generator->onCaller.load());

  auto codec = std::make_shared<FailingCodec>();
  auto scaled = Image::MakeFrom(codec)->makeScaled(4, 4);
  ASSERT_NE(scaled, nullptr);
  EXPECT_EQ(scaled->makeDecoded(nullptr, false), scaled);
  EXPECT_EQ(codec->reads.load(), 1);
}

TGFX_TEST(ImageRenderTest, DecodedSyncImage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto imageBuffer = MakeTestBuffer();
  ASSERT_NE(imageBuffer, nullptr);
  auto generator = std::make_shared<CountingImageGenerator>(imageBuffer);
  auto image = Image::MakeFrom(generator);
  ASSERT_NE(image, nullptr);
  auto surface = Surface::Make(context, imageBuffer->width(), imageBuffer->height());
  ASSERT_NE(surface, nullptr);
  auto info = ImageInfo::Make(imageBuffer->width(), imageBuffer->height(), ColorType::RGBA_8888,
                              AlphaType::Premultiplied);
  std::vector<uint8_t> expected(info.byteSize()), actual(info.byteSize());
  surface->getCanvas()->drawImage(Image::MakeFrom(imageBuffer));
  ASSERT_TRUE(surface->readPixels(info, expected.data()));
  surface->getCanvas()->clear();
  auto prepared = image->makeDecoded(context, false);
  ASSERT_NE(prepared, image);
  EXPECT_EQ(generator->decodeCount.load(), 1);
  EXPECT_TRUE(generator->onCaller.load());
  surface->getCanvas()->drawImage(prepared);
  ASSERT_TRUE(surface->readPixels(info, actual.data()));
  EXPECT_EQ(actual, expected);
  EXPECT_EQ(generator->decodeCount.load(), 1);
  EXPECT_EQ(image->makeDecoded(context, false), image);
}

TGFX_TEST(ImageRenderTest, DecodedSyncAfterAsync) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto generator = std::make_shared<CountingImageGenerator>(MakeTestBuffer());
  auto image = Image::MakeFrom(generator)->makeOriented(Orientation::RightTop);
  auto prepared = image->makeDecoded();
  ASSERT_NE(prepared, image);
  auto ready = prepared->makeDecoded(nullptr, false);
  ASSERT_NE(ready, nullptr);
  EXPECT_EQ(generator->decodeCount.load(), 1);
  auto surface = Surface::Make(context, 4, 4);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->drawImage(ready);
  auto info = ImageInfo::Make(4, 4, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(info.byteSize());
  ASSERT_TRUE(surface->readPixels(info, pixels.data()));
  EXPECT_EQ(pixels[3], 255);
  EXPECT_EQ(generator->decodeCount.load(), 1);
}

TGFX_TEST(ImageRenderTest, DecodedSyncPendingProxy) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto generator = std::make_shared<CountingImageGenerator>(MakeTestBuffer());
  auto image = Image::MakeFrom(generator);
  auto pending = image->makeTextureImage(context);
  ASSERT_NE(pending, nullptr);
  EXPECT_EQ(image->makeDecoded(context), image);
  EXPECT_EQ(image->makeDecoded(context, false), image);
  EXPECT_EQ(pending->makeDecoded(context, false), pending);
  EXPECT_TRUE(pending->getBackendTexture(context).isValid());
  EXPECT_EQ(generator->decodeCount.load(), 1);
}

#ifdef __EMSCRIPTEN__
TGFX_TEST(ImageRenderTest, DecodedSyncNativeImage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto canvas = emscripten::val::global("OffscreenCanvas").new_(8, 8);
  auto painter = canvas.call<emscripten::val>("getContext", std::string("2d"));
  for (int size : {8, 4}) {
    for (bool prepareFirst : {false, true}) {
      painter.call<void>("fillRect", 0, 0, 8, 8);
      auto image = Image::MakeFrom(canvas)->makeScaled(size, size);
      ASSERT_NE(image, nullptr);
      if (prepareFirst) {
        image = image->makeDecoded();
      }
      auto ready = image->makeDecoded(context, false);
      ASSERT_NE(ready, nullptr);
      // A deferred upload from the live canvas would now see transparent pixels.
      painter.call<void>("clearRect", 0, 0, 8, 8);
      auto surface = Surface::Make(context, size, size);
      ASSERT_NE(surface, nullptr);
      surface->getCanvas()->drawImage(ready);
      auto info = ImageInfo::Make(size, size, ColorType::RGBA_8888, AlphaType::Premultiplied);
      std::vector<uint8_t> pixels(info.byteSize());
      ASSERT_TRUE(surface->readPixels(info, pixels.data()));
      EXPECT_EQ(pixels[3], 255);
    }
  }
}
#endif

TGFX_TEST(ImageRenderTest, TileMode) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/rotation.jpg");
  image = image->makeMipmapped(true);
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, image->width() / 2, image->height() / 2);
  auto canvas = surface->getCanvas();
  Paint paint;
  auto shader = Shader::MakeImageShader(image, TileMode::Repeat, TileMode::Mirror)
                    ->makeWithMatrix(Matrix::MakeScale(0.125f));
  paint.setShader(shader);
  canvas->translate(100, 100);
  auto drawRect = Rect::MakeXYWH(0, 0, surface->width() - 200, surface->height() - 200);
  canvas->drawRect(drawRect, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/tile_mode_normal"));
  canvas->clear();
  image = image->makeSubset(Rect::MakeXYWH(300, 1000, 2400, 2000));
  shader = Shader::MakeImageShader(image, TileMode::Mirror, TileMode::Repeat)
               ->makeWithMatrix(Matrix::MakeScale(0.125f));
  paint.setShader(shader);
  canvas->drawRect(drawRect, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/tile_mode_subset"));
  canvas->clear();
  image = MakeImage("resources/apitest/rgbaaa.png");
  ASSERT_TRUE(image != nullptr);
  image = image->makeRGBAAA(512, 512, 512, 0);
  ASSERT_TRUE(image != nullptr);
  shader = Shader::MakeImageShader(image, TileMode::Repeat, TileMode::Mirror);
  paint.setShader(shader);
  canvas->drawRect(drawRect, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/tile_mode_rgbaaa"));
}

TGFX_TEST(ImageRenderTest, filterMode) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);
  int width = image->width() * 2;
  int height = image->height() * 2;
  auto surface = Surface::Make(context, width, height);
  auto canvas = surface->getCanvas();
  canvas->setMatrix(Matrix::MakeScale(2.f));
  canvas->drawImage(image, SamplingOptions(FilterMode::Nearest));
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/filter_mode_nearest"));
  canvas->clear();
  canvas->drawImage(image, SamplingOptions(FilterMode::Linear));
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/filter_mode_linear"));
}

TGFX_TEST(ImageRenderTest, rasterizedImage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto defaultExpirationFrames = context->resourceExpirationFrames();
  context->setResourceExpirationFrames(1);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  auto rasterImage = image->makeRasterized();
  EXPECT_TRUE(rasterImage == image);
  image = MakeImage("resources/apitest/rotation.jpg");
  rasterImage = ScaleImage(image, 0.15f)->makeRasterized();
  EXPECT_FALSE(rasterImage->hasMipmaps());
  EXPECT_FALSE(rasterImage == image);
  EXPECT_EQ(rasterImage->width(), 454);
  EXPECT_EQ(rasterImage->height(), 605);
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, 1100, 1400);
  auto canvas = surface->getCanvas();
  canvas->drawImage(rasterImage, 100, 100);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/rasterized"));
  TGFX_PRIVATE_ACCESS(auto rasterImageUniqueKey = rasterImage->getImageKey();
                      auto textureView = Resource::Find<TextureView>(context, rasterImageUniqueKey);
                      ASSERT_TRUE(textureView != nullptr); EXPECT_TRUE(textureView != nullptr);
                      EXPECT_EQ(textureView->width(), 454); EXPECT_EQ(textureView->height(), 605);
                      auto source = std::static_pointer_cast<TransformImage>(image)->source;
                      auto imageUniqueKey = source->getImageKey();
                      textureView = Resource::Find<TextureView>(context, imageUniqueKey);
                      EXPECT_TRUE(textureView == nullptr));
  canvas->clear();
  image = image->makeMipmapped(true);
  EXPECT_TRUE(image->hasMipmaps());
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::Linear);
  auto scaledImage = ScaleImage(image, 0.15f, sampling);
  rasterImage = scaledImage->makeRasterized();
  EXPECT_TRUE(rasterImage->hasMipmaps());
  canvas->drawImage(rasterImage, 100, 100);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/rasterized_mipmap"));
  TGFX_PRIVATE_ACCESS(textureView = Resource::Find<TextureView>(context, rasterImageUniqueKey);
                      EXPECT_TRUE(textureView == nullptr);
                      rasterImageUniqueKey = rasterImage->getImageKey();
                      textureView = Resource::Find<TextureView>(context, rasterImageUniqueKey);
                      EXPECT_TRUE(textureView != nullptr));
  canvas->clear();
  scaledImage = scaledImage->makeMipmapped(false);
  EXPECT_FALSE(scaledImage->hasMipmaps());
  rasterImage = scaledImage->makeScaled(907, 1210, sampling)->makeRasterized();
  EXPECT_FALSE(rasterImage->hasMipmaps());
  rasterImage = rasterImage->makeMipmapped(true);
  EXPECT_TRUE(rasterImage->hasMipmaps());
  EXPECT_EQ(rasterImage->width(), 907);
  EXPECT_EQ(rasterImage->height(), 1210);
  canvas->drawImage(rasterImage, 100, 100);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/rasterized_scale_up"));
  context->setResourceExpirationFrames(defaultExpirationFrames);
}

TGFX_TEST(ImageRenderTest, mipmap) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto codec = MakeImageCodec("resources/apitest/rotation.jpg");
  ASSERT_TRUE(codec != nullptr);
  Bitmap bitmap(codec->width(), codec->height(), false, false, codec->colorSpace());
  ASSERT_FALSE(bitmap.isEmpty());
  Pixmap pixmap(bitmap);
  auto result = codec->readPixels(pixmap.info(), pixmap.writablePixels());
  pixmap.reset();
  EXPECT_TRUE(result);
  auto imageBuffer = bitmap.makeBuffer();
  auto image = Image::MakeFrom(imageBuffer);
  ASSERT_TRUE(image != nullptr);
  auto imageMipmapped = image->makeMipmapped(true);
  ASSERT_TRUE(imageMipmapped != nullptr);
  float scale = 0.03f;
  auto width = codec->width();
  auto height = codec->height();
  auto imageWidth = static_cast<float>(width) * scale;
  auto imageHeight = static_cast<float>(height) * scale;
  auto imageMatrix = Matrix::MakeScale(scale);
  auto surface =
      Surface::Make(context, static_cast<int>(imageWidth), static_cast<int>(imageHeight));
  auto canvas = surface->getCanvas();
  canvas->setMatrix(imageMatrix);
  // 绘制没有 mipmap 的 texture 时，使用 MipmapMode::Linear 会回退到 MipmapMode::None。
  canvas->drawImage(image, SamplingOptions(FilterMode::Linear, MipmapMode::Linear));
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/mipmap_none"));
  canvas->clear();
  canvas->drawImage(imageMipmapped, SamplingOptions(FilterMode::Linear, MipmapMode::Nearest));
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/mipmap_nearest"));
  canvas->clear();
  canvas->drawImage(imageMipmapped, SamplingOptions(FilterMode::Linear, MipmapMode::Linear));
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/mipmap_linear"));
  surface = Surface::Make(context, static_cast<int>(imageWidth * 4.f),
                          static_cast<int>(imageHeight * 4.f));
  canvas = surface->getCanvas();
  Paint paint;
  paint.setShader(Shader::MakeImageShader(imageMipmapped, TileMode::Mirror, TileMode::Repeat,
                                          SamplingOptions(FilterMode::Linear, MipmapMode::Linear))
                      ->makeWithMatrix(imageMatrix));
  canvas->drawRect(Rect::MakeWH(surface->width(), surface->height()), paint);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/mipmap_linear_texture_effect"));
}

TGFX_TEST(ImageRenderTest, hardwareMipmap) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto codec = MakeImageCodec("resources/apitest/rotation.jpg");
  ASSERT_TRUE(codec != nullptr);
  Bitmap bitmap(codec->width(), codec->height(), false, true, codec->colorSpace());
  ASSERT_FALSE(bitmap.isEmpty());
  Pixmap pixmap(bitmap);
  auto result = codec->readPixels(pixmap.info(), pixmap.writablePixels());
  pixmap.reset();
  EXPECT_TRUE(result);
  auto image = Image::MakeFrom(bitmap);
  auto imageMipmapped = image->makeMipmapped(true);
  ASSERT_TRUE(imageMipmapped != nullptr);
  float scale = 0.03f;
  auto width = codec->width();
  auto height = codec->height();
  auto imageWidth = static_cast<float>(width) * scale;
  auto imageHeight = static_cast<float>(height) * scale;
  auto imageMatrix = Matrix::MakeScale(scale);
  auto surface =
      Surface::Make(context, static_cast<int>(imageWidth), static_cast<int>(imageHeight));
  auto canvas = surface->getCanvas();
  canvas->setMatrix(imageMatrix);
  canvas->drawImage(imageMipmapped, SamplingOptions(FilterMode::Linear, MipmapMode::Linear));
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/mipmap_linear_hardware"));
}

TGFX_TEST(ImageRenderTest, image) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 500, false, 1, false, RenderFlags::DisableCache);
  auto canvas = surface->getCanvas();
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);
  EXPECT_FALSE(image->isFullyDecoded());
  EXPECT_FALSE(image->isTextureBacked());
  EXPECT_FALSE(image->hasMipmaps());
  auto rotatedImage = image->makeOriented(Orientation::RightTop);
  EXPECT_NE(rotatedImage, image);
  rotatedImage = rotatedImage->makeOriented(Orientation::LeftBottom);
  EXPECT_EQ(rotatedImage, image);
  canvas->drawImage(image);
  auto decodedImage = image->makeDecoded(context);
  EXPECT_FALSE(decodedImage == image);
  context->flushAndSubmit();
  decodedImage = image->makeDecoded(context);
  EXPECT_FALSE(decodedImage == image);
  auto textureImage = image->makeTextureImage(context);
  ASSERT_TRUE(textureImage != nullptr);
  EXPECT_TRUE(textureImage->isTextureBacked());
  EXPECT_TRUE(textureImage->isFullyDecoded());
  decodedImage = image->makeDecoded(context);
  EXPECT_TRUE(decodedImage == image);
  textureImage = nullptr;
  decodedImage = image->makeDecoded(context);
  EXPECT_TRUE(decodedImage == image);
  context->flushAndSubmit();
  decodedImage = image->makeDecoded(context);
  EXPECT_FALSE(decodedImage == image);

  surface = Surface::Make(context, 400, 500);
  canvas = surface->getCanvas();
  canvas->drawImage(image);
  textureImage = image->makeTextureImage(context);
  canvas->drawImage(textureImage, 200, 0);
  auto subset = image->makeSubset(Rect::MakeWH(120, 120));
  EXPECT_TRUE(subset == nullptr);
  subset = image->makeSubset(Rect::MakeXYWH(-10, -10, 50, 50));
  EXPECT_TRUE(subset == nullptr);
  subset = image->makeSubset(Rect::MakeXYWH(15, 15, 80, 90));
  ASSERT_TRUE(subset != nullptr);
  EXPECT_EQ(subset->width(), 80);
  EXPECT_EQ(subset->height(), 90);
  canvas->drawImage(subset, 115, 15);
  decodedImage = image->makeDecoded(context);
  EXPECT_TRUE(decodedImage == image);
  decodedImage = image->makeDecoded();
  EXPECT_FALSE(decodedImage == image);
  ASSERT_TRUE(decodedImage != nullptr);
  EXPECT_TRUE(decodedImage->isFullyDecoded());
  EXPECT_FALSE(decodedImage->isTextureBacked());
  canvas->drawImage(decodedImage, 315, 0);
  auto data = Data::MakeFromFile(ProjectPath::Absolute("resources/apitest/rotation.jpg"));
  auto rotationImage = Image::MakeFromEncoded(std::move(data));
  EXPECT_EQ(rotationImage->width(), 3024);
  EXPECT_EQ(rotationImage->height(), 4032);
  EXPECT_FALSE(rotationImage->hasMipmaps());
  rotationImage = rotationImage->makeMipmapped(true);
  EXPECT_TRUE(rotationImage->hasMipmaps());
  auto matrix = Matrix::MakeScale(0.05f);
  matrix.postTranslate(0, 120);
  rotationImage = rotationImage->makeOriented(Orientation::BottomRight);
  rotationImage = rotationImage->makeOriented(Orientation::BottomRight);
  canvas->setMatrix(matrix);
  canvas->drawImage(rotationImage);
  subset = rotationImage->makeSubset(Rect::MakeXYWH(500, 800, 2000, 2400));
  ASSERT_TRUE(subset != nullptr);
  matrix.postTranslate(160, 30);
  canvas->setMatrix(matrix);
  canvas->drawImage(subset);
  subset = subset->makeSubset(Rect::MakeXYWH(400, 500, 1600, 1900));
  ASSERT_TRUE(subset != nullptr);
  matrix.postTranslate(110, -30);
  canvas->setMatrix(matrix);
  canvas->drawImage(subset);
  subset = subset->makeOriented(Orientation::RightTop);
  textureImage = subset->makeTextureImage(context);
  ASSERT_TRUE(textureImage != nullptr);
  matrix.postTranslate(0, 110);
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::None);
  canvas->setMatrix(matrix);
  canvas->drawImage(textureImage, sampling);
  auto rgbAAA = subset->makeRGBAAA(500, 500, 500, 0);
  EXPECT_TRUE(rgbAAA != nullptr);
  image = MakeImage("resources/apitest/rgbaaa.png");
  EXPECT_EQ(image->width(), 1024);
  EXPECT_EQ(image->height(), 512);
  image = image->makeMipmapped(true);
  rgbAAA = image->makeRGBAAA(512, 512, 512, 0);
  EXPECT_EQ(rgbAAA->width(), 512);
  EXPECT_EQ(rgbAAA->height(), 512);
  matrix = Matrix::MakeScale(0.25);
  matrix.postTranslate(0, 330);
  canvas->setMatrix(matrix);
  canvas->drawImage(rgbAAA);
  subset = rgbAAA->makeSubset(Rect::MakeXYWH(100, 100, 300, 200));
  matrix.postTranslate(140, 5);
  canvas->setMatrix(matrix);
  canvas->drawImage(subset);
  auto originImage = subset->makeOriented(Orientation::BottomLeft);
  EXPECT_TRUE(originImage != nullptr);
  matrix.postTranslate(0, 70);
  canvas->setMatrix(matrix);
  canvas->drawImage(originImage);
  rgbAAA = image->makeRGBAAA(512, 512, 0, 0);
  EXPECT_EQ(rgbAAA->width(), 512);
  EXPECT_EQ(rgbAAA->height(), 512);
  matrix.postTranslate(110, -75);
  canvas->setMatrix(matrix);
  canvas->drawImage(rgbAAA);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/drawImage"));
}

TGFX_TEST(ImageRenderTest, drawImageRect) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);

  int width = 400;
  int height = 400;
  auto surface = Surface::Make(context, width, height);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());

  Rect srcRect = Rect::MakeWH(image->width(), image->height());
  Rect dstRect = Rect::MakeXYWH(0, 0, width / 2, height / 2);
  canvas->drawImageRect(image, srcRect, dstRect, SamplingOptions(FilterMode::Linear));

  srcRect = Rect::MakeXYWH(20, 20, 60, 60);
  dstRect = Rect::MakeXYWH(width / 2, 0, width / 2, height / 2);
  canvas->drawImageRect(image, srcRect, dstRect, SamplingOptions(FilterMode::Nearest));

  srcRect = Rect::MakeXYWH(40, 40, 40, 40);
  dstRect = Rect::MakeXYWH(0, height / 2, width, height / 2);
  canvas->drawImageRect(image, srcRect, dstRect, SamplingOptions(FilterMode::Linear));

  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/drawImageRect"));
}

TGFX_TEST(ImageRenderTest, atlas) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 1300, 740, false, 1, false, RenderFlags::DisableCache);
  auto canvas = surface->getCanvas();
  auto imageCodec = MakeImageCodec("resources/apitest/test_timestretch.png");
  ASSERT_TRUE(imageCodec != nullptr);
  EXPECT_EQ(imageCodec->width(), 1280);
  EXPECT_EQ(imageCodec->height(), 720);
  EXPECT_EQ(imageCodec->orientation(), Orientation::TopLeft);
  auto rowBytes = static_cast<size_t>(imageCodec->width()) * 4;
  Buffer buffer(rowBytes * static_cast<size_t>(imageCodec->height()));
  auto pixels = buffer.data();
  ASSERT_TRUE(pixels != nullptr);
  auto RGBAInfo = ImageInfo::Make(imageCodec->width(), imageCodec->height(), ColorType::RGBA_8888,
                                  AlphaType::Premultiplied, 0, imageCodec->colorSpace());
  EXPECT_TRUE(imageCodec->readPixels(RGBAInfo, pixels));
  auto pixelsData = Data::MakeWithCopy(buffer.data(), buffer.size());
  ASSERT_TRUE(pixelsData != nullptr);
  auto image = Image::MakeFrom(RGBAInfo, std::move(pixelsData));
  ASSERT_TRUE(image != nullptr);
  Matrix matrix[4] = {Matrix::I(), Matrix::MakeTrans(660, 0), Matrix::MakeTrans(0, 380),
                      Matrix::MakeTrans(660, 380)};
  Rect rect[4] = {Rect::MakeXYWH(0, 0, 640, 360), Rect::MakeXYWH(640, 0, 640, 360),
                  Rect::MakeXYWH(0, 360, 640, 360), Rect::MakeXYWH(640, 360, 640, 360)};
  canvas->drawAtlas(std::move(image), matrix, rect, nullptr, 4);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/atlas"));
}

TGFX_TEST(ImageRenderTest, YUVImage) {
  int width = 1440;
  size_t height = 1280;
  size_t lineSize = 1440;
  size_t yDataSize = lineSize * height;
  auto data = Data::MakeFromFile(ProjectPath::Absolute("resources/apitest/yuv_data/data.yuv"));
  ASSERT_TRUE(data != nullptr);
  EXPECT_TRUE(data->size() == yDataSize * 2);
  const uint8_t* dataAddress[3];
  dataAddress[0] = data->bytes();
  dataAddress[1] = data->bytes() + yDataSize;
  dataAddress[2] = data->bytes() + yDataSize + yDataSize / 2;
  const size_t lineSizes[3] = {lineSize, lineSize / 2, lineSize / 2};
  auto yuvData = YUVData::MakeFrom(width, static_cast<int>(height), (const void**)dataAddress,
                                   lineSizes, YUVData::I420_PLANE_COUNT);
  ASSERT_TRUE(yuvData != nullptr);
  auto image = Image::MakeI420(std::move(yuvData));
  ASSERT_TRUE(image != nullptr);
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, image->width(), image->height());
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->drawImage(image);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/YUVImage"));
  canvas->clear();
  auto rgbaa = image->makeRGBAAA(width / 2, static_cast<int>(height), width / 2, 0);
  ASSERT_TRUE(rgbaa != nullptr);
  canvas->setMatrix(Matrix::MakeTrans(static_cast<float>(width / 4), 0.f));
  canvas->drawImage(rgbaa);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/YUVImage_RGBAA"));
}

TGFX_TEST(ImageRenderTest, YUVImageWithRowBytesTooSmall) {
  constexpr int width = 64;
  constexpr int height = 64;
  std::vector<uint8_t> yData(static_cast<size_t>(width) * height);
  std::vector<uint8_t> uvData(static_cast<size_t>(width) * height / 4);
  const void* addresses[3] = {yData.data(), uvData.data(), uvData.data()};
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  // A row of one byte cannot hold a line of any plane, which is what a decoder returns when it
  // produces a frame that is smaller than the size its caller declared. Such data must not reach the
  // upload, which would read past the buffers the caller described.
  const size_t narrowRowBytes[3] = {1, 1, 1};
  auto narrowI420 =
      YUVData::MakeFrom(width, height, addresses, narrowRowBytes, YUVData::I420_PLANE_COUNT);
  ASSERT_TRUE(narrowI420 != nullptr);
  EXPECT_EQ(TextureView::MakeI420(context, narrowI420.get(), YUVColorSpace::BT601_LIMITED),
            nullptr);
  auto narrowNV12 =
      YUVData::MakeFrom(width, height, addresses, narrowRowBytes, YUVData::NV12_PLANE_COUNT);
  ASSERT_TRUE(narrowNV12 != nullptr);
  EXPECT_EQ(TextureView::MakeNV12(context, narrowNV12.get(), YUVColorSpace::BT601_LIMITED),
            nullptr);

  // The same buffers with rows that can hold a full line are accepted.
  const size_t rowBytes[3] = {width, width / 2, width / 2};
  auto validData = YUVData::MakeFrom(width, height, addresses, rowBytes, YUVData::I420_PLANE_COUNT);
  ASSERT_TRUE(validData != nullptr);
  EXPECT_NE(TextureView::MakeI420(context, validData.get(), YUVColorSpace::BT601_LIMITED), nullptr);
}

static std::shared_ptr<Image> MakeSubsetTestTexture(Context* context, bool checkerAlpha,
                                                    int size = 32) {
  auto info = ImageInfo::Make(size, size, ColorType::RGBA_8888);
  const auto side = static_cast<size_t>(size);
  std::vector<uint8_t> pixels(info.byteSize());
  for (size_t y = 0; y < side; ++y) {
    for (size_t x = 0; x < side; ++x) {
      size_t alpha = checkerAlpha ? ((x / 4 + y / 4) % 2 == 0 ? 240 : 64) : 255;
      auto pixel = pixels.data() + (y * side + x) * 4;
      pixel[0] = static_cast<uint8_t>((x * 256 / side) * alpha / 255);
      pixel[1] = static_cast<uint8_t>((y * 256 / side) * alpha / 255);
      pixel[2] = static_cast<uint8_t>(80 * alpha / 255);
      pixel[3] = static_cast<uint8_t>(alpha);
    }
  }
  auto image = Image::MakeFrom(info, Data::MakeWithCopy(pixels.data(), pixels.size()));
  return image ? image->makeTextureImage(context) : nullptr;
}

static std::shared_ptr<Surface> RenderImageAtScale(Context* context,
                                                   const std::shared_ptr<Image>& image,
                                                   int scale = 1) {
  auto surface = Surface::Make(context, image->width() * scale, image->height() * scale);
  if (surface) {
    auto canvas = surface->getCanvas();
    canvas->clear();
    canvas->scale(static_cast<float>(scale), static_cast<float>(scale));
    canvas->drawImage(image, 0, 0);
  }
  return surface;
}

static void CheckStrictSubset(Context* context, const std::shared_ptr<Image>& reference,
                              const std::shared_ptr<Image>& filtered, int size,
                              SrcRectConstraint referenceConstraint, Point offset = {},
                              float referenceScale = 1.0f, const Rect* strictRect = nullptr) {
  SCOPED_TRACE(::testing::Message() << "size=" << size << " offset=(" << offset.x << ", "
                                    << offset.y << ") referenceScale=" << referenceScale);
  auto surface = Surface::Make(context, size, size);
  ASSERT_NE(surface, nullptr);
  auto info = ImageInfo::Make(size, size, ColorType::RGBA_8888);
  std::vector<uint8_t> expected(info.byteSize());
  std::vector<uint8_t> actual(info.byteSize());
  auto src = Rect::MakeXYWH(8.0f - offset.x, 8.0f - offset.y, 16.0f, 16.0f);
  auto referenceSrc = src;
  referenceSrc.scale(referenceScale, referenceScale);
  auto dst = Rect::MakeWH(size, size);
  Paint paint;
  paint.setAntiAlias(false);
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::None);
  auto canvas = surface->getCanvas();
  // At 1:1 every pixel center is inside the crop, so Strict should preserve the Fast result.
  // When scaling up, a reference without Strict would sample outside the crop, so the caller
  // passes Strict for a 1x reference or a pre-scaled snapshot with referenceScale.
  canvas->clear();
  canvas->drawImageRect(reference, referenceSrc, dst, sampling, &paint, referenceConstraint);
  ASSERT_TRUE(surface->readPixels(info, expected.data()));
  canvas->clear();
  canvas->drawImageRect(filtered, src, dst, sampling, &paint, SrcRectConstraint::Strict,
                        strictRect);
  ASSERT_TRUE(surface->readPixels(info, actual.data()));
  ASSERT_GT(expected[3], 0);
  ASSERT_GT(actual[3], 0);
  for (size_t i = 0; i < expected.size(); ++i) {
    ASSERT_NEAR(expected[i], actual[i], 1) << "Pixel " << i / 4 << ", channel " << i % 4;
  }
}

static void CheckStrictBlendSubset(int size, SrcRectConstraint referenceConstraint) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSubsetTestTexture(context, false);
  ASSERT_NE(source, nullptr);
  // The overlay has a different UV scale. A colored patch inside the crop also makes
  // incorrect overlay coordinates visible, independently of the source's Strict clamp.
  auto overlay = Surface::Make(context, 64, 32);
  ASSERT_NE(overlay, nullptr);
  for (bool visible : {false, true}) {
    SCOPED_TRACE(::testing::Message() << "visible overlay=" << visible);
    overlay->getCanvas()->clear();
    auto reference = source;
    if (visible) {
      // Constant alpha makes compositing commute with linear filtering at the patch edge.
      auto composite = RenderImageAtScale(context, source);
      ASSERT_NE(composite, nullptr);
      for (auto canvas : {overlay->getCanvas(), composite->getCanvas()}) {
        Paint paint;
        paint.setAntiAlias(false);
        paint.setColor(Color::FromRGBA(0, 0, 255, 128));
        canvas->drawRect(Rect::MakeXYWH(0, 0, 15, 32), paint);
        paint.setColor(Color::FromRGBA(255, 0, 0, 128));
        canvas->drawRect(Rect::MakeXYWH(15, 0, 49, 32), paint);
      }
      reference = composite->makeImageSnapshot();
      ASSERT_NE(reference, nullptr);
    }
    auto shader =
        Shader::MakeImageShader(overlay->makeImageSnapshot(), TileMode::Clamp, TileMode::Clamp,
                                SamplingOptions(FilterMode::Linear, MipmapMode::None));
    ASSERT_NE(shader, nullptr);
    auto filtered = source->makeWithFilter(ImageFilter::Blend(BlendMode::SrcOver, shader));
    ASSERT_NE(filtered, nullptr);
    CheckStrictSubset(context, reference, filtered, size, referenceConstraint);
  }
}

TGFX_TEST(ImageRenderTest, StrictBlendSubset) {
  CheckStrictBlendSubset(16, SrcRectConstraint::Fast);
}

TGFX_TEST(ImageRenderTest, StrictBlendScaledSubset) {
  CheckStrictBlendSubset(64, SrcRectConstraint::Strict);
}

TGFX_TEST(ImageRenderTest, StrictBlendFastOverlayBoundary) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSubsetTestTexture(context, false);
  ASSERT_NE(source, nullptr);
  auto overlay = Surface::Make(context, 64, 32);
  ASSERT_NE(overlay, nullptr);
  auto overlayCanvas = overlay->getCanvas();
  overlayCanvas->clear(Color::FromRGBA(0, 0, 255, 255));
  Paint paint;
  paint.setAntiAlias(false);
  paint.setColor(Color::FromRGBA(255, 0, 0, 255));
  overlayCanvas->drawRect(Rect::MakeXYWH(8, 0, 16, 32), paint);
  auto shader =
      Shader::MakeImageShader(overlay->makeImageSnapshot(), TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Linear, MipmapMode::None));
  ASSERT_NE(shader, nullptr);
  auto filtered = source->makeWithFilter(ImageFilter::Blend(BlendMode::SrcOver, shader));
  ASSERT_NE(filtered, nullptr);
  auto surface = Surface::Make(context, 64, 64);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear();
  canvas->drawImageRect(filtered, Rect::MakeXYWH(8, 8, 16, 16), Rect::MakeWH(64, 64),
                        SamplingOptions(FilterMode::Linear, MipmapMode::None), &paint,
                        SrcRectConstraint::Strict);
  auto info = ImageInfo::Make(64, 64, ColorType::RGBA_8888);
  std::vector<uint8_t> pixels(info.byteSize());
  ASSERT_TRUE(surface->readPixels(info, pixels.data()));
  for (int x : {0, 63}) {
    // At 4x, the first and last output pixels sample 3/8 of their linear footprint
    // outside the crop edge, so the Fast overlay picks up blue instead of pure red.
    auto pixel = pixels.data() + (32 * 64 + x) * 4;
    EXPECT_NEAR(pixel[0], 159, 1) << "x=" << x << " red";
    EXPECT_NEAR(pixel[1], 0, 1) << "x=" << x << " green";
    EXPECT_NEAR(pixel[2], 96, 1) << "x=" << x << " blue";
    EXPECT_NEAR(pixel[3], 255, 1) << "x=" << x << " alpha";
  }
}

TGFX_TEST(ImageRenderTest, StrictDropShadowSubset) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSubsetTestTexture(context, true);
  ASSERT_NE(source, nullptr);
  // The blurred shadow samples the source through a separate offset transform.
  auto filter = ImageFilter::DropShadow(5, 0, 2, 2, Color::Red());
  Point offset = {};
  auto filtered = source->makeWithFilter(filter, &offset);
  ASSERT_NE(filtered, nullptr);
  auto referenceSurface = RenderImageAtScale(context, filtered);
  ASSERT_NE(referenceSurface, nullptr);
  // The checker has alpha 64 at (8, 12). Verify that the shadow actually contributes.
  uint8_t pixel[4] = {};
  ASSERT_TRUE(referenceSurface->readPixels(ImageInfo::Make(1, 1, ColorType::RGBA_8888), pixel,
                                           8 - static_cast<int>(offset.x),
                                           12 - static_cast<int>(offset.y)));
  EXPECT_GT(pixel[3], 64);
  auto reference = referenceSurface->makeImageSnapshot();
  ASSERT_NE(reference, nullptr);
  CheckStrictSubset(context, reference, filtered, 16, SrcRectConstraint::Fast, offset);
}

TGFX_TEST(ImageRenderTest, StrictDropShadowBlurScaledSubset) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSubsetTestTexture(context, true);
  ASSERT_NE(source, nullptr);
  auto filter = ImageFilter::DropShadow(5, 0, 2, 2, Color::Red());
  Point offset = {};
  auto filtered = source->makeWithFilter(filter, &offset);
  ASSERT_NE(filtered, nullptr);
  // Render the full filtered image at 4x as an independent reference. A 1x snapshot upscaled to
  // 4x is not equivalent to evaluating this blur at 4x.
  auto referenceSurface = RenderImageAtScale(context, filtered, 4);
  ASSERT_NE(referenceSurface, nullptr);
  auto reference = referenceSurface->makeImageSnapshot();
  ASSERT_NE(reference, nullptr);
  // A larger strictRect allows the crop edges to sample the surrounding pixels.
  const Rect strictRect = Rect::MakeXYWH(7.0f - offset.x, 7.0f - offset.y, 18.0f, 18.0f);
  CheckStrictSubset(context, reference, filtered, 64, SrcRectConstraint::Strict, offset, 4.0f,
                    &strictRect);
}

TGFX_TEST(ImageRenderTest, StrictDropShadowOnlyScaledSubset) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSubsetTestTexture(context, true);
  ASSERT_NE(source, nullptr);
  auto filter = ImageFilter::DropShadowOnly(5, 0, 0, 0, Color::Red());
  Point offset = {};
  auto filtered = source->makeWithFilter(filter, &offset);
  ASSERT_NE(filtered, nullptr);
  EXPECT_EQ(offset, Point(5, 0));
  // Zero blur takes the direct Decal sampling path instead of GaussianBlur, and the offset (5, 0)
  // cancels the shadow's (-5, 0) translation. The full 1x snapshot is an independent reference for
  // the 4x Strict crop.
  auto referenceSurface = RenderImageAtScale(context, filtered);
  ASSERT_NE(referenceSurface, nullptr);
  auto reference = referenceSurface->makeImageSnapshot();
  ASSERT_NE(reference, nullptr);
  CheckStrictSubset(context, reference, filtered, 64, SrcRectConstraint::Strict);
}

TGFX_TEST(ImageRenderTest, StrictInnerShadowOpaqueScaledSubset) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSubsetTestTexture(context, false);
  ASSERT_NE(source, nullptr);
  auto filter = ImageFilter::InnerShadow(10, 0, 2, 2, Color::Red());
  Point offset = {};
  auto filtered = source->makeWithFilter(filter, &offset);
  ASSERT_NE(filtered, nullptr);
  EXPECT_EQ(offset, Point(0, 0));
  // An opaque source keeps alpha 255 across the whole 4x Strict crop, including its edges.
  auto surface = Surface::Make(context, 64, 64);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear();
  Paint paint;
  paint.setAntiAlias(false);
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::None);
  canvas->drawImageRect(filtered, Rect::MakeXYWH(8, 8, 16, 16), Rect::MakeWH(64, 64), sampling,
                        &paint, SrcRectConstraint::Strict);
  auto info = ImageInfo::Make(64, 64, ColorType::RGBA_8888);
  std::vector<uint8_t> pixels(info.byteSize());
  ASSERT_TRUE(surface->readPixels(info, pixels.data()));
  // The shadow darkens the green channel near the left edge of this gradient.
  constexpr size_t middleRow = 32 * 64 * 4;
  EXPECT_LT(pixels[middleRow + 1] + 32, pixels[middleRow + 63 * 4 + 1]);
  for (size_t i = 3; i < pixels.size(); i += 4) {
    ASSERT_EQ(pixels[i], 255) << "Pixel " << (i - 3) / 4;
  }

  // Compare all channels at 1:1, where a Fast crop of a full snapshot is an independent
  // reference. Upscaling a precomposited shadow would change the order of filtering and blending.
  auto full = RenderImageAtScale(context, filtered);
  ASSERT_NE(full, nullptr);
  auto reference = full->makeImageSnapshot();
  ASSERT_NE(reference, nullptr);
  CheckStrictSubset(context, reference, filtered, 16, SrcRectConstraint::Fast);
}

TGFX_TEST(ImageRenderTest, StrictNarrowSubset) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSubsetTestTexture(context, false);
  ASSERT_NE(source, nullptr);
  auto surface = Surface::Make(context, 8, 8);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  const auto info = ImageInfo::Make(8, 8, ColorType::RGBA_8888);
  Paint paint;
  paint.setAntiAlias(false);
  // Linear collapses [2, 2.5] to 2.25, sampling 14 between texels 1 and 2. Nearest first
  // rounds out to [2, 3], then samples texel 2 (16). The wide axis [4, 8] clamps to the
  // centers of texels 4 and 7, giving 32 and 56 at the corners.
  constexpr int expectedWide[] = {32, 56};
  const size_t cornerOffsets[] = {0, info.byteSize() - 4};
  std::vector<uint8_t> pixels(info.byteSize());
  for (bool narrowX : {true, false}) {
    const auto srcRect =
        narrowX ? Rect::MakeLTRB(2.0f, 4.0f, 2.5f, 8.0f) : Rect::MakeLTRB(4.0f, 2.0f, 8.0f, 2.5f);
    for (auto filter : {FilterMode::Linear, FilterMode::Nearest}) {
      SCOPED_TRACE(::testing::Message() << "narrowX=" << narrowX << " filter="
                                        << (filter == FilterMode::Linear ? "Linear" : "Nearest"));
      const int narrow = filter == FilterMode::Linear ? 14 : 16;
      canvas->clear();
      canvas->drawImageRect(source, srcRect, Rect::MakeWH(8, 8),
                            SamplingOptions(filter, MipmapMode::None), &paint,
                            SrcRectConstraint::Strict);
      ASSERT_TRUE(surface->readPixels(info, pixels.data()));
      for (int corner = 0; corner < 2; ++corner) {
        const uint8_t* pixel = pixels.data() + cornerOffsets[corner];
        const int wide = expectedWide[corner];
        EXPECT_NEAR(pixel[0], narrowX ? narrow : wide, 1);
        EXPECT_NEAR(pixel[1], narrowX ? wide : narrow, 1);
        EXPECT_NEAR(pixel[2], 80, 1);
        EXPECT_NEAR(pixel[3], 255, 1);
      }
    }
  }
}

TGFX_TEST(ImageRenderTest, StrictNearestFractionalSubset) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSubsetTestTexture(context, false);
  ASSERT_NE(source, nullptr);
  auto surface = Surface::Make(context, 4, 4);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear();
  Paint paint;
  paint.setAntiAlias(false);
  // The subpixel crop straddles texels 2 and 3. Nearest must round out before insetting.
  canvas->drawImageRect(source, Rect::MakeXYWH(2.625f, 2.625f, 0.75f, 0.75f), Rect::MakeWH(4, 4),
                        SamplingOptions(FilterMode::Nearest, MipmapMode::None), &paint,
                        SrcRectConstraint::Strict);
  auto info = ImageInfo::Make(4, 4, ColorType::RGBA_8888);
  std::vector<uint8_t> pixels(info.byteSize());
  ASSERT_TRUE(surface->readPixels(info, pixels.data()));
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      auto index = static_cast<size_t>(y) * 4 + static_cast<size_t>(x);
      auto pixel = pixels.data() + index * 4;
      auto texelX = x >= 2 ? 3 : 2;
      auto texelY = y >= 2 ? 3 : 2;
      EXPECT_NEAR(pixel[0], texelX * 8, 1) << "Pixel " << index;
      EXPECT_NEAR(pixel[1], texelY * 8, 1) << "Pixel " << index;
      EXPECT_NEAR(pixel[2], 80, 1) << "Pixel " << index;
      EXPECT_NEAR(pixel[3], 255, 1) << "Pixel " << index;
    }
  }
}

TGFX_TEST(ImageRenderTest, RotateImageRect) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  int surfaceWidth = 100;
  int surfaceHeight = 100;
  auto surface = Surface::Make(context, surfaceWidth, surfaceHeight);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  image = image->makeOriented(Orientation::RightBottom);
  ASSERT_TRUE(image != nullptr);

  auto srcRect = Rect::MakeXYWH(20, 20, 40, 40);
  auto dstRect = Rect::MakeXYWH(0, 0, 100, 100);
  canvas->drawImageRect(image, srcRect, dstRect, {}, nullptr, SrcRectConstraint::Strict);
  context->flushAndSubmit();
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/RotateImageRect"));
}

TGFX_TEST(ImageRenderTest, ScaleImage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  auto scaledImage = image->makeScaled(image->width(), image->height());
  EXPECT_TRUE(scaledImage == image);
  image = MakeImage("resources/apitest/rotation.jpg");
  scaledImage = ScaleImage(image, 0.15f);
  EXPECT_FALSE(scaledImage->hasMipmaps());
  EXPECT_FALSE(scaledImage == image);
  EXPECT_EQ(scaledImage->width(), 454);
  EXPECT_EQ(scaledImage->height(), 605);
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, 1100, 1400);
  auto canvas = surface->getCanvas();
  canvas->drawImage(scaledImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/scaled_image"));
  canvas->clear();
  image = image->makeMipmapped(true);
  EXPECT_TRUE(image->hasMipmaps());
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::Linear);
  scaledImage = ScaleImage(image, 0.15f, sampling);
  EXPECT_TRUE(scaledImage->hasMipmaps());
  canvas->drawImage(scaledImage, 100, 100);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/scaled_mipmap"));
  canvas->clear();
  scaledImage = scaledImage->makeMipmapped(false);
  EXPECT_FALSE(scaledImage->hasMipmaps());
  scaledImage = ScaleImage(scaledImage, 2.0f, sampling);
  EXPECT_FALSE(scaledImage->hasMipmaps());
  scaledImage = scaledImage->makeMipmapped(true);
  EXPECT_TRUE(scaledImage->hasMipmaps());
  EXPECT_EQ(scaledImage->width(), 908);
  EXPECT_EQ(scaledImage->height(), 1210);
  canvas->drawImage(scaledImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/scaled_scale_up"));
  canvas->clear();
  canvas->clipRect(Rect::MakeXYWH(100, 100, 500, 500));
  canvas->drawImage(scaledImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/scaled_clip"));
  auto imagePath = "resources/apitest/rotation.jpg";
  image = MakeImage(imagePath);
  auto newWidth = image->width() / 8;
  auto newHeight = image->height() / 8;
  scaledImage = image->makeScaled(newWidth, newHeight);
  canvas->clear();
  canvas->drawImage(scaledImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/scaled_imageCodec_box_filter"));
  auto codec = MakeImageCodec(imagePath);
  ASSERT_TRUE(codec != nullptr);
  Bitmap bitmap(codec->width(), codec->height(), false, true, codec->colorSpace());
  ASSERT_FALSE(bitmap.isEmpty());
  Pixmap pixmap(bitmap);
  auto result = codec->readPixels(pixmap.info(), pixmap.writablePixels());
  pixmap.reset();
  EXPECT_TRUE(result);
  image = Image::MakeFrom(bitmap);
  newWidth = image->width() / 8;
  newHeight = image->height() / 8;
  scaledImage = image->makeScaled(newWidth, newHeight);
  canvas->clear();
  canvas->drawImage(scaledImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/scaled_imageBuffer_box_filter"));
}

TGFX_TEST(ImageRenderTest, RasterizedMipmapImage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  TGFX_PRIVATE_ACCESS(auto originKey = image->getImageKey();
                      auto textureProxy =
                          context->proxyProvider()->findOrWrapTextureProxy(originKey);
                      EXPECT_TRUE(textureProxy == nullptr));
  auto surface = Surface::Make(context, 300, 300);
  auto canvas = surface->getCanvas();
  canvas->drawImage(image);
  context->flushAndSubmit();
  TGFX_PRIVATE_ACCESS(textureProxy = context->proxyProvider()->findOrWrapTextureProxy(originKey);
                      EXPECT_TRUE(textureProxy != nullptr));

  image = image->makeMipmapped(true);
  EXPECT_TRUE(image->hasMipmaps());
  TGFX_PRIVATE_ACCESS(auto mipmapKey = image->getImageKey(); EXPECT_TRUE(mipmapKey != originKey);
                      auto mipmapTexture =
                          context->proxyProvider()->findOrWrapTextureProxy(mipmapKey);
                      EXPECT_TRUE(mipmapTexture == nullptr));
  canvas->drawImage(image);
  context->flushAndSubmit();
  TGFX_PRIVATE_ACCESS(mipmapTexture = context->proxyProvider()->findOrWrapTextureProxy(mipmapKey);
                      EXPECT_TRUE(mipmapTexture != nullptr));

  image = image->makeMipmapped(false);
  EXPECT_FALSE(image->hasMipmaps());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(originKey == image->getImageKey());
                      textureProxy = context->proxyProvider()->findOrWrapTextureProxy(originKey);
                      EXPECT_TRUE(textureProxy != nullptr));
  image = image->makeMipmapped(true);
  EXPECT_TRUE(image->hasMipmaps());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(mipmapKey == image->getImageKey());
                      mipmapTexture = context->proxyProvider()->findOrWrapTextureProxy(mipmapKey);
                      EXPECT_TRUE(mipmapTexture != nullptr));
}

TGFX_TEST(ImageRenderTest, RasterizedScaledProxySize) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  // GenMesh.png is 1563x1563, an odd size so that width * 0.5 is not an integer. The decoder rounds
  // the downscaled cache texture to round(1563 * 0.5) = 782. getRasterizedSize() must report that
  // same 782, and the wrapped proxy served from the resource cache on a later draw must keep the
  // real texture size instead of a recomputed one, otherwise a cached draw would sample a different
  // number of texels than the first draw.
  auto image = MakeImage("resources/assets/GenMesh.png");
  ASSERT_TRUE(image != nullptr);
  image = image->makeRasterized();
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, 800, 800);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->setMatrix(Matrix::MakeScale(0.4f));
  canvas->drawImage(image);
  context->flushAndSubmit();
  TGFX_PRIVATE_ACCESS(
      auto raster = std::static_pointer_cast<RasterizedImage>(image); UniqueKey scaledStorage;
      const auto& scaledKey = raster->getTextureKey(&scaledStorage, 0.5f);
      EXPECT_EQ(&scaledKey, &scaledStorage);
      EXPECT_TRUE(context->resourceCache()->hasUniqueResource(scaledKey));
      auto contentSize = raster->source->getRasterizedSize(0.5f); EXPECT_EQ(contentSize.width, 782);
      EXPECT_EQ(contentSize.height, 782); TPArgs tpArgs(context, 0, false, 0.5f, BackingFit::Exact);
      auto proxy = raster->lockTextureProxy(tpArgs); ASSERT_TRUE(proxy != nullptr);
      EXPECT_EQ(proxy->width(), 782); EXPECT_EQ(proxy->height(), 782));
}

TGFX_TEST(ImageRenderTest, RasterizedTextureBackedMipmap) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  // A texture backed image cannot generate mipmaps, so makeMipmapped(true) on it returns nullptr.
  // The rasterized wrapper must propagate that failure instead of wrapping the nullptr in a
  // non-null image whose empty source crashes on the next width() or hasMipmaps() call.
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);
  auto textureImage = image->makeTextureImage(context);
  ASSERT_TRUE(textureImage != nullptr);
  ASSERT_TRUE(textureImage->isTextureBacked());
  auto subset = textureImage->makeSubset(Rect::MakeXYWH(15, 15, 80, 90));
  ASSERT_TRUE(subset != nullptr);
  EXPECT_TRUE(subset->makeMipmapped(true) == nullptr);
  auto rasterized = subset->makeRasterized();
  ASSERT_TRUE(rasterized != nullptr);
  EXPECT_FALSE(rasterized->hasMipmaps());
  EXPECT_EQ(rasterized->makeMipmapped(false), rasterized);
  EXPECT_TRUE(rasterized->makeMipmapped(true) == nullptr);
  // Disabling mipmaps leaves the image untouched, so the rasterized wrapper is still drawable.
  auto surface = Surface::Make(context, rasterized->width(), rasterized->height());
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->drawImage(rasterized, 0, 0);
  context->flushAndSubmit();
}

namespace {
class VariantOnlyProvider : public ImageProvider {
 public:
  VariantOnlyProvider(int width, int height, std::shared_ptr<Image> variant)
      : _width(width), _height(height), variant(std::move(variant)) {
  }

  int width() const override {
    return _width;
  }

  int height() const override {
    return _height;
  }

  std::shared_ptr<Image> getImage(float) const override {
    return variant;
  }

 private:
  int _width = 0;
  int _height = 0;
  std::shared_ptr<Image> variant = nullptr;
};
}  // namespace

TGFX_TEST(ImageRenderTest, ProviderFastNearestSampleArea) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto variant = MakeSubsetTestTexture(context, false);
  ASSERT_NE(variant, nullptr);
  auto provider = Image::MakeFrom(std::make_shared<VariantOnlyProvider>(48, 48, variant));
  ASSERT_NE(provider, nullptr);
  // [4, 8] maps to [2 2/3, 5 1/3] in the variant. Fast leaves the clamp to sampleArea.
  auto subset = provider->makeSubset(Rect::MakeXYWH(4, 4, 4, 4));
  ASSERT_NE(subset, nullptr);
  Paint paint;
  paint.setAntiAlias(false);
  auto surface = Surface::Make(context, 8, 8);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->drawImageRect(subset, Rect::MakeWH(4, 4), Rect::MakeWH(8, 8),
                                      SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                      &paint, SrcRectConstraint::Fast);
  uint8_t pixels[8 * 8 * 4] = {};
  ASSERT_TRUE(surface->readPixels(ImageInfo::Make(8, 8, ColorType::RGBA_8888), pixels));
  // Nearest must include texels 2 and 5 even though only a fraction of each is visible.
  EXPECT_EQ(pixels[0], 2 * 8);
  EXPECT_EQ(pixels[7 * 4], 5 * 8);
}

TGFX_TEST(ImageRenderTest, RasterizedProviderVariant) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  // A provider reports a 10x10 logical image but only serves a lower-density 6x6 variant with four
  // distinct quadrants. RasterizedImage has no content size of its own for this source, so it must
  // fall back to the variant texture size (6) instead of the logical size (10); otherwise fpMatrix
  // becomes 1 and only the top-left quadrant is sampled and stretched over the whole image.
  constexpr int vw = 6;
  constexpr int vh = 6;
  constexpr uint32_t red = 0xFF0000FFu;
  constexpr uint32_t green = 0xFF00FF00u;
  constexpr uint32_t blue = 0xFFFF0000u;
  constexpr uint32_t yellow = 0xFF00FFFFu;
  std::vector<uint32_t> pixels(static_cast<size_t>(vw) * static_cast<size_t>(vh));
  for (int y = 0; y < vh; y++) {
    for (int x = 0; x < vw; x++) {
      auto right = x >= vw / 2;
      auto bottom = y >= vh / 2;
      pixels[static_cast<size_t>(y) * static_cast<size_t>(vw) + static_cast<size_t>(x)] =
          bottom ? (right ? yellow : blue) : (right ? green : red);
    }
  }
  auto variantInfo = ImageInfo::Make(vw, vh, ColorType::RGBA_8888, AlphaType::Premultiplied);
  auto variantData = Data::MakeWithCopy(pixels.data(), pixels.size() * sizeof(uint32_t));
  auto variant = Image::MakeFrom(variantInfo, std::move(variantData));
  ASSERT_TRUE(variant != nullptr);
  auto provider = std::make_shared<VariantOnlyProvider>(10, 10, std::move(variant));
  auto image = Image::MakeFrom(provider);
  ASSERT_TRUE(image != nullptr);
  auto rasterized = image->makeRasterized();
  ASSERT_TRUE(rasterized != nullptr);
  auto surface = Surface::Make(context, 10, 10);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->drawImage(rasterized);
  context->flushAndSubmit();
  auto info = ImageInfo::Make(10, 10, ColorType::RGBA_8888, AlphaType::Premultiplied);
  Buffer buffer(info.byteSize());
  ASSERT_TRUE(surface->readPixels(info, buffer.data()));
  auto result = reinterpret_cast<const uint32_t*>(buffer.data());
  // Each quadrant center maps inside a single variant texel region, so the sampled color is exact.
  EXPECT_EQ(result[2 * 10 + 2], red);
  EXPECT_EQ(result[2 * 10 + 7], green);
  EXPECT_EQ(result[7 * 10 + 2], blue);
  EXPECT_EQ(result[7 * 10 + 7], yellow);
}

namespace {
void CheckProviderStrictSampling(Context* context, float density, const Rect& logicalSrcRect,
                                 FilterMode filterMode, int first, int last) {
  SCOPED_TRACE(::testing::Message() << "density=" << density << " filter="
                                    << (filterMode == FilterMode::Nearest ? "Nearest" : "Linear"));
  constexpr int logicalSize = 32;
  constexpr int dstSize = 64;
  auto variantSize = static_cast<int>(static_cast<float>(logicalSize) * density);
  auto variant = MakeSubsetTestTexture(context, false, variantSize);
  ASSERT_NE(variant, nullptr);
  auto provider = std::make_shared<VariantOnlyProvider>(logicalSize, logicalSize, variant);
  auto providerImage = Image::MakeFrom(provider);
  ASSERT_NE(providerImage, nullptr);
  auto surface = Surface::Make(context, dstSize, dstSize);
  ASSERT_NE(surface, nullptr);
  auto info = ImageInfo::Make(dstSize, dstSize, ColorType::RGBA_8888);
  std::vector<uint8_t> expected(info.byteSize());
  std::vector<uint8_t> actual(info.byteSize());
  Paint paint;
  paint.setAntiAlias(false);
  SamplingOptions sampling(filterMode, MipmapMode::None);
  auto dstRect = Rect::MakeWH(dstSize, dstSize);
  auto variantSrcRect = logicalSrcRect;
  variantSrcRect.scale(density, density);
  auto canvas = surface->getCanvas();
  canvas->clear();
  canvas->drawImageRect(variant, variantSrcRect, dstRect, sampling, &paint,
                        SrcRectConstraint::Strict);
  ASSERT_TRUE(surface->readPixels(info, expected.data()));
  ASSERT_GT(expected[3], 0);
  canvas->clear();
  canvas->drawImageRect(providerImage, logicalSrcRect, dstRect, sampling, &paint,
                        SrcRectConstraint::Strict);
  ASSERT_TRUE(surface->readPixels(info, actual.data()));
  ASSERT_GT(actual[3], 0);
  const auto lastPixel = actual.size() - 4;
  EXPECT_NEAR(actual[0], first, 1) << "Top-left red";
  EXPECT_NEAR(actual[1], first, 1) << "Top-left green";
  EXPECT_NEAR(actual[lastPixel], last, 1) << "Bottom-right red";
  EXPECT_NEAR(actual[lastPixel + 1], last, 1) << "Bottom-right green";
  for (size_t i = 0; i < expected.size(); ++i) {
    ASSERT_NEAR(expected[i], actual[i], 1) << "Pixel " << i / 4 << ", channel " << i % 4;
  }
}
}  // namespace

TGFX_TEST(ImageRenderTest, ProviderSubsetFastLinearClamp) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto variant = MakeSubsetTestTexture(context, false, 16);
  ASSERT_NE(variant, nullptr);
  auto provider = std::make_shared<VariantOnlyProvider>(32, 32, variant);
  auto providerImage = Image::MakeFrom(provider);
  ASSERT_NE(providerImage, nullptr);
  auto subset = providerImage->makeSubset(Rect::MakeXYWH(8, 8, 1, 8));
  ASSERT_NE(subset, nullptr);
  constexpr int dstWidth = 8;
  constexpr int dstHeight = 64;
  auto surface = Surface::Make(context, dstWidth, dstHeight);
  ASSERT_NE(surface, nullptr);
  Paint paint;
  paint.setAntiAlias(false);
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::None);
  surface->getCanvas()->drawImageRect(subset, Rect::MakeWH(1, 8), Rect::MakeWH(dstWidth, dstHeight),
                                      sampling, &paint, SrcRectConstraint::Fast);
  auto info = ImageInfo::Make(dstWidth, dstHeight, ColorType::RGBA_8888);
  std::vector<uint8_t> pixels(info.byteSize());
  ASSERT_TRUE(surface->readPixels(info, pixels.data()));
  // The 1-logical-unit-wide subset covers 0.5 texel of the 16px variant. Fast clamps its
  // sampleArea [4, 4.5] with a half-texel inset, collapsing x to the center 4.25. The gradient's
  // red channel increases by 16 per texel, giving 48 + (64 - 48) * 3/4 = 60.
  // The y coordinate is 4 + (y + 0.5) / 16, clamped to [4.5, 7.5]. Green is 16 times the
  // distance from the first texel center, so its unclamped value is 56.5 + y.
  for (size_t i = 0; i < pixels.size(); i += 4) {
    const auto pixelIndex = i / 4;
    const auto y = static_cast<float>(pixelIndex / dstWidth);
    const auto expectedGreen = std::clamp(56.5f + y, 64.0f, 112.0f);
    ASSERT_NEAR(pixels[i], 60, 1) << "Pixel " << pixelIndex;
    ASSERT_NEAR(pixels[i + 1], expectedGreen, 1) << "Pixel " << pixelIndex;
    ASSERT_NEAR(pixels[i + 2], 80, 1) << "Pixel " << pixelIndex;
    ASSERT_EQ(pixels[i + 3], 255) << "Pixel " << pixelIndex;
  }
}

TGFX_TEST(ImageRenderTest, InsetSubsetRect) {
  auto rect = InsetSubsetRect(Rect::MakeLTRB(4, 4, 12, 12), 0.5f, false);
  EXPECT_EQ(rect, Rect::MakeLTRB(4.5f, 4.5f, 11.5f, 11.5f));
  rect = InsetSubsetRect(Rect::MakeLTRB(4, 4, 4.5f, 8), 0.5f, false);
  EXPECT_EQ(rect, Rect::MakeLTRB(4.25f, 4.5f, 4.25f, 7.5f));
  rect = InsetSubsetRect(Rect::MakeLTRB(4, 4, 5, 12), 1.0f, false);
  EXPECT_EQ(rect, Rect::MakeLTRB(4.5f, 5, 4.5f, 11));
  rect = InsetSubsetRect(Rect::MakeLTRB(4, 4, 12, 5), 1.0f, false);
  EXPECT_EQ(rect, Rect::MakeLTRB(5, 4.5f, 11, 4.5f));
  rect = InsetSubsetRect(Rect::MakeLTRB(4, 4, 12, 12), 1.0f, false);
  EXPECT_EQ(rect, Rect::MakeLTRB(5, 5, 11, 11));
  rect = InsetSubsetRect(Rect::MakeLTRB(4.25f, 4.25f, 11.75f, 11.75f), 0.5f, true);
  EXPECT_EQ(rect, Rect::MakeLTRB(4.5f, 4.5f, 11.5f, 11.5f));
}

TGFX_TEST(ImageRenderTest, ProviderStrictSampling) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto srcRect = Rect::MakeXYWH(8, 8, 16, 16);
  for (auto density : {0.5f, 1.0f, 1.5f, 2.0f}) {
    // [8, 24) spans the middle half of the gradient. The last texel is one step below
    // 192, and the step is 256 / (32 * density).
    const auto last = static_cast<int>(192.0f - 8.0f / density);
    for (auto filterMode : {FilterMode::Linear, FilterMode::Nearest}) {
      CheckProviderStrictSampling(context, density, srcRect, filterMode, 64, last);
    }
  }
}

TGFX_TEST(ImageRenderTest, ProviderNonIntegerStrictSampling) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto srcRect = Rect::MakeLTRB(8.25f, 8.25f, 23.75f, 23.75f);
  // The variant's red and green channels are floor(256 * texel / variantSize): at density 1.5
  // (48px) that is 64/69 and 181/186 for texels 12/13 and 34/35, and at density 2 (64px) each
  // texel adds 4. Strict insets the scaled srcRect by half a texel, so 8.25..23.75 samples
  // [12.875, 35.125] at 1.5x and [17, 47] at 2x, giving Linear 66/184 and 66/186, while
  // Nearest picks 64/186 and 64/188.
  CheckProviderStrictSampling(context, 1.5f, srcRect, FilterMode::Linear, 66, 184);
  CheckProviderStrictSampling(context, 1.5f, srcRect, FilterMode::Nearest, 64, 186);
  CheckProviderStrictSampling(context, 2.0f, srcRect, FilterMode::Linear, 66, 186);
  CheckProviderStrictSampling(context, 2.0f, srcRect, FilterMode::Nearest, 64, 188);
}

namespace {
// An ImageBuffer whose GPU texture is taller than its logical content: the extra rows are red
// padding below the green content, mimicking a hardware-decoded buffer aligned by the decoder.
class PaddedImageBuffer : public ImageBuffer {
 public:
  PaddedImageBuffer(int width, int height) : _width(width), _height(height) {
  }

  int width() const override {
    return _width;
  }

  int height() const override {
    return _height;
  }

  bool isAlphaOnly() const override {
    return false;
  }

  const std::shared_ptr<ColorSpace>& colorSpace() const override {
    return imageColorSpace;
  }

 protected:
  std::shared_ptr<TextureView> onMakeTexture(Context* context, bool mipmapped) const override {
    auto bufferHeight = _height + PADDING;
    std::vector<uint32_t> pixels(static_cast<size_t>(_width) * static_cast<size_t>(bufferHeight));
    for (int y = 0; y < bufferHeight; y++) {
      auto color = y < _height ? 0xFF00FF00u : 0xFFFF0000u;
      for (int x = 0; x < _width; x++) {
        pixels[static_cast<size_t>(y) * static_cast<size_t>(_width) + static_cast<size_t>(x)] =
            color;
      }
    }
    return TextureView::MakeRGBA(context, _width, bufferHeight, pixels.data(),
                                 static_cast<size_t>(_width) * sizeof(uint32_t), mipmapped);
  }

 private:
  static constexpr int PADDING = 8;
  int _width = 0;
  int _height = 0;
  std::shared_ptr<ColorSpace> imageColorSpace = ColorSpace::SRGB();
};
}  // namespace

TGFX_TEST(ImageRenderTest, RasterizedPaddedBuffer) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  // The buffer reports 16x16 content but its texture is 16x24, the extra 8 rows being red padding.
  // RasterizedImage must keep the content size (16) after the proxy is released and rewrapped from
  // the cache at the full 24-row texture size, otherwise the draw stretches the content and samples
  // the red padding.
  constexpr int w = 16;
  constexpr int h = 16;
  auto buffer = std::make_shared<PaddedImageBuffer>(w, h);
  auto image = Image::MakeFrom(buffer);
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, w, h);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->drawImage(image);
  context->flushAndSubmit();
  canvas->clear();
  canvas->drawImage(image);
  context->flushAndSubmit();
  auto info = ImageInfo::Make(w, h, ColorType::RGBA_8888, AlphaType::Premultiplied);
  Buffer readback(info.byteSize());
  ASSERT_TRUE(surface->readPixels(info, readback.data()));
  auto pixels = reinterpret_cast<const uint32_t*>(readback.data());
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      ASSERT_EQ(pixels[y * w + x], 0xFF00FF00u) << "mismatch at " << x << "," << y;
    }
  }
}

TGFX_TEST(ImageRenderTest, drawScaleImage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto imagePath = "resources/apitest/rotation.jpg";
  auto codec = MakeImageCodec(imagePath);
  ASSERT_TRUE(codec != nullptr);
  auto image = Image::MakeFrom(codec);
  ASSERT_TRUE(image != nullptr);
  PictureRecorder recorder = {};
  auto canvas = recorder.beginRecording();
  auto paint = Paint();
  paint.setColor(Color::Red());
  auto rect1 = Rect::MakeWH(1000, 1000);
  auto rect2 = Rect::MakeXYWH(1000, 2000, 1000, 1000);
  canvas->drawImage(image);
  canvas->drawRect(rect1, paint);
  canvas->drawRect(rect2, paint);
  auto singleImageRecord = recorder.finishRecordingAsPicture();
  auto pictureImage = Image::MakeFrom(singleImageRecord, image->width(), image->height());
  pictureImage = pictureImage->makeRasterized();
  auto scale = 0.5f;
  auto width = static_cast<int>(static_cast<float>(image->width()) * scale);
  auto height = static_cast<int>(static_cast<float>(image->height()) * scale);
  auto matrix = Matrix::MakeScale(scale);
  auto surface = Surface::Make(context, width, height);
  canvas = surface->getCanvas();
  canvas->setMatrix(matrix);
  canvas->drawImage(pictureImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/drawScalePictureImage"));
  auto scaleImage = image->makeScaled(width, height);
  canvas->clear();
  canvas->setMatrix(matrix);
  canvas->drawImage(scaleImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/drawScaleCodecImage"));
  auto rect = Rect::MakeXYWH(500, 1000, 2000, 1000);
  auto subImage = image->makeSubset(rect)->makeRasterized();
  canvas->clear();
  canvas->setMatrix(matrix);
  canvas->drawImage(subImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/drawScaleSubImage"));
  Bitmap bitmap(codec->width(), codec->height(), false, true, codec->colorSpace());
  ASSERT_FALSE(bitmap.isEmpty());
  Pixmap pixmap(bitmap);
  auto result = codec->readPixels(pixmap.info(), pixmap.writablePixels());
  pixmap.reset();
  EXPECT_TRUE(result);
  auto bufferImage = Image::MakeFrom(bitmap);
  width = static_cast<int>(static_cast<float>(bufferImage->width()) * scale);
  height = static_cast<int>(static_cast<float>(bufferImage->height()) * scale);
  scaleImage = bufferImage->makeScaled(width, height);
  canvas->clear();
  canvas->setMatrix(matrix);
  canvas->drawImage(scaleImage);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/drawScaleBufferImage"));
}

/**
 * Draws the visible part of a subset image with a src rect that starts inside the subset bounds
 * and overflows them, at half scale. The crop is rendered into a texture at the draw scale and
 * sampled through the crop origin, so this covers the crop uv mapping end to end.
 */
TGFX_TEST(ImageRenderTest, SubsetImageCropDownscale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto source = MakeImage("resources/apitest/mandrill_128.png");
  ASSERT_TRUE(source != nullptr);
  auto subset = source->makeSubset(Rect::MakeXYWH(4, 4, 120, 120));
  ASSERT_TRUE(subset != nullptr);
  auto surface = Surface::Make(context, 96, 96);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());
  auto srcRect = Rect::MakeXYWH(12, 8, 116, 116);
  canvas->drawImageRect(subset, srcRect, Rect::MakeXYWH(10, 10, 54, 56));
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/subset_crop_downscale"));
}

// NV12 keeps its chroma in one RG plane whose read swizzle is rgrg. A reader that drops the swizzle
// returns a constant V for every frame, so both chroma settings below would flatten to one color.
TGFX_TEST(ImageRenderTest, NV12ChromaReadsBothChannels) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int size = 8;
  auto renderNV12 = [&](uint8_t u, uint8_t v, std::array<uint8_t, 4>* pixel) -> bool {
    std::vector<uint8_t> yPlane(static_cast<size_t>(size) * size, 128);
    std::vector<uint8_t> uvPlane(static_cast<size_t>(size) * size / 2);
    for (size_t index = 0; index + 1 < uvPlane.size(); index += 2) {
      uvPlane[index] = u;
      uvPlane[index + 1] = v;
    }
    const void* addresses[3] = {yPlane.data(), uvPlane.data(), uvPlane.data()};
    // The NV12 chroma plane holds two bytes per chroma sample, so its row spans the whole width.
    const size_t rowBytes[3] = {size, size, size};
    auto yuvData = YUVData::MakeFrom(size, size, addresses, rowBytes, YUVData::NV12_PLANE_COUNT);
    if (yuvData == nullptr) {
      return false;
    }
    auto image = Image::MakeNV12(std::move(yuvData), YUVColorSpace::BT601_LIMITED);
    if (image == nullptr) {
      return false;
    }
    auto surface = Surface::Make(context, size, size);
    if (surface == nullptr) {
      return false;
    }
    surface->getCanvas()->drawImage(image);
    context->flushAndSubmit();
    auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
    return surface->readPixels(info, pixel->data(), size / 2, size / 2);
  };
  std::array<uint8_t, 4> first = {};
  std::array<uint8_t, 4> second = {};
  // U stays fixed so only the V channel can explain a difference: a reader that drops V returns
  // the same color for both frames.
  ASSERT_TRUE(renderNV12(128, 60, &first));
  ASSERT_TRUE(renderNV12(128, 200, &second));
  EXPECT_EQ(first[3], 255);
  EXPECT_EQ(second[3], 255);
  const int difference = std::abs(static_cast<int>(first[0]) - static_cast<int>(second[0])) +
                         std::abs(static_cast<int>(first[1]) - static_cast<int>(second[1])) +
                         std::abs(static_cast<int>(first[2]) - static_cast<int>(second[2]));
  EXPECT_GT(difference, 24);
}

// The paint alpha modulates a YUV read exactly like any other texture read.
TGFX_TEST(ImageRenderTest, YUVImageAppliesPaintAlpha) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int size = 8;
  std::vector<uint8_t> yPlane(static_cast<size_t>(size) * size, 128);
  std::vector<uint8_t> uPlane(static_cast<size_t>(size) * size / 4, 128);
  std::vector<uint8_t> vPlane(static_cast<size_t>(size) * size / 4, 128);
  const void* addresses[3] = {yPlane.data(), uPlane.data(), vPlane.data()};
  const size_t rowBytes[3] = {size, size / 2, size / 2};
  auto yuvData = YUVData::MakeFrom(size, size, addresses, rowBytes, YUVData::I420_PLANE_COUNT);
  ASSERT_TRUE(yuvData != nullptr);
  auto image = Image::MakeI420(std::move(yuvData), YUVColorSpace::BT601_LIMITED);
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, size, size);
  ASSERT_TRUE(surface != nullptr);
  Paint paint = {};
  paint.setAlpha(0.5f);
  surface->getCanvas()->drawImage(image, &paint);
  context->flushAndSubmit();
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::array<uint8_t, 4> pixel = {};
  ASSERT_TRUE(surface->readPixels(info, pixel.data(), size / 2, size / 2));
  EXPECT_GT(pixel[3], 100);
  EXPECT_LT(pixel[3], 160);
}

// The alpha plane premultiplies the RGBAAA read, and the paint alpha still modulates the result
// exactly once.
TGFX_TEST(ImageRenderTest, RGBAAAImageAppliesPaintAlpha) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int width = 8;
  constexpr int height = 4;
  constexpr uint32_t red = 0xFF0000FFu;
  constexpr uint32_t white = 0xFFFFFFFFu;
  std::vector<uint32_t> pixels(static_cast<size_t>(width) * height);
  for (int y = 0; y < height; y++) {
    for (int x = 0; x < width; x++) {
      pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] =
          x < width / 2 ? red : white;
    }
  }
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  auto data = Data::MakeWithCopy(pixels.data(), pixels.size() * sizeof(uint32_t));
  auto image = Image::MakeFrom(info, std::move(data));
  ASSERT_TRUE(image != nullptr);
  auto rgbaa = image->makeRGBAAA(width / 2, height, width / 2, 0);
  ASSERT_TRUE(rgbaa != nullptr);
  auto surface = Surface::Make(context, width / 2, height);
  ASSERT_TRUE(surface != nullptr);
  Paint paint = {};
  paint.setAlpha(0.5f);
  surface->getCanvas()->drawImage(rgbaa, &paint);
  context->flushAndSubmit();
  auto pixelInfo = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::array<uint8_t, 4> pixel = {};
  ASSERT_TRUE(surface->readPixels(pixelInfo, pixel.data(), width / 4, height / 2));
  EXPECT_GT(pixel[3], 100);
  EXPECT_LT(pixel[3], 160);
}

static void CheckYUVStrictSubset(Context* context, const std::shared_ptr<Image>& image,
                                 const char* formatName, FilterMode filterMode, int scale) {
  const int outputWidth = 16 * scale;
  const int outputHeight = 8 * scale;
  SCOPED_TRACE(::testing::Message()
               << formatName << " " << (filterMode == FilterMode::Linear ? "Linear" : "Nearest")
               << " x" << scale);
  auto surface = Surface::Make(context, outputWidth, outputHeight);
  ASSERT_NE(surface, nullptr);
  auto info =
      ImageInfo::Make(outputWidth, outputHeight, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(info.byteSize());
  auto canvas = surface->getCanvas();
  canvas->clear();
  Paint paint;
  paint.setAntiAlias(false);
  const SamplingOptions sampling(filterMode, MipmapMode::None);
  const Rect srcRect = filterMode == FilterMode::Linear
                           ? Rect::MakeXYWH(8, 4, 16, 8)
                           : Rect::MakeLTRB(9.25f, 5.25f, 22.75f, 10.75f);
  // A fractional nearest crop catches mistakenly applying Linear chroma inset.
  canvas->drawImageRect(image, srcRect, Rect::MakeWH(outputWidth, outputHeight), sampling, &paint,
                        SrcRectConstraint::Strict);
  ASSERT_TRUE(surface->readPixels(info, pixels.data()));
  // With V fixed at 128, only Y varies in red. BT.601 limited-range conversion gives
  // R = 1.164384 * (Y - 16) + 1.596027 * (V - 127.5) and
  // B = 1.164384 * (Y - 16) + 2.017232 * (U - 127.5).
  const auto stride = static_cast<size_t>(outputWidth) * 4;
  auto check = [&](int x, int y, int expectedRed, int expectedBlue) {
    const auto offset = static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4;
    SCOPED_TRACE(::testing::Message() << "x=" << x << " y=" << y);
    EXPECT_NEAR(pixels[offset], expectedRed, 2);
    EXPECT_NEAR(pixels[offset + 2], expectedBlue, 2);
    EXPECT_EQ(pixels[offset + 3], 255);
  };
  const int midX = outputWidth / 2;
  const int midY = outputHeight / 2;
  // Linear samples the crop border (Y=96). The fractional Nearest crop starts one texel
  // further in (Y=128). Both still sample the same chroma border (U=160).
  const bool linear = filterMode == FilterMode::Linear;
  const int edgeRed = linear ? 94 : 131;
  const int edgeBlue = linear ? 159 : 196;
  check(0, midY, edgeRed, edgeBlue);
  check(outputWidth - 1, midY, edgeRed, edgeBlue);
  check(midX, 0, edgeRed, edgeBlue);
  check(midX, outputHeight - 1, edgeRed, edgeBlue);
  check(midX, midY, 131, 131);
}

TGFX_TEST(ImageRenderTest, YUVStrictSubset) {
  // A one-texel border detects applying the larger chroma inset to luma.
  std::vector<uint8_t> yData(32 * 16, 160);
  for (size_t y = 4; y < 12; ++y) {
    for (size_t x = 8; x < 24; ++x) {
      yData[y * 32 + x] = (x == 8 || x == 23 || y == 4 || y == 11) ? 96 : 128;
    }
  }
  // The non-square chroma plane makes swapped X and Y insets observable at the edges.
  std::vector<uint8_t> uData(16 * 8, 128);
  std::vector<uint8_t> vData(16 * 8, 128);
  std::vector<uint8_t> uvData(16 * 8 * 2, 128);
  for (size_t y = 0; y < 8; ++y) {
    for (size_t x = 0; x < 16; ++x) {
      uint8_t u = 96;
      if (x >= 4 && x < 12 && y >= 2 && y < 6) {
        u = (x == 4 || x == 11 || y == 2 || y == 5) ? 160 : 128;
      }
      const auto index = y * 16 + x;
      uData[index] = u;
      uvData[index * 2] = u;
    }
  }
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  for (bool nv12 : {false, true}) {
    const void* addresses[] = {yData.data(), nv12 ? uvData.data() : uData.data(), vData.data()};
    const size_t rowBytes[] = {32, nv12 ? 32u : 16u, 16};
    auto data = YUVData::MakeFrom(32, 16, addresses, rowBytes,
                                  nv12 ? YUVData::NV12_PLANE_COUNT : YUVData::I420_PLANE_COUNT);
    ASSERT_NE(data, nullptr);
    auto image = nv12 ? Image::MakeNV12(std::move(data)) : Image::MakeI420(std::move(data));
    ASSERT_NE(image, nullptr);
    const char* formatName = nv12 ? "NV12" : "I420";
    CheckYUVStrictSubset(context, image, formatName, FilterMode::Linear, 1);
    CheckYUVStrictSubset(context, image, formatName, FilterMode::Linear, 4);
    CheckYUVStrictSubset(context, image, formatName, FilterMode::Nearest, 4);
  }
}

}  // namespace tgfx
