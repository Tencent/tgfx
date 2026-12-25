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

#include <array>
#include <memory>
#include <vector>
#include "CornerPinEffect.h"
#include "core/filters/ColorImageFilter.h"
#include "core/filters/DropShadowImageFilter.h"
#include "core/filters/GaussianBlurImageFilter.h"
#include "core/filters/InnerShadowImageFilter.h"
#include "core/shaders/GradientShader.h"
#include "core/shaders/ImageShader.h"
#include "core/utils/MathExtra.h"
#include "gtest/gtest.h"
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/GradientType.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Size.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/TileMode.h"
#include "tgfx/core/YUVData.h"
#include "utils/EffectCache.h"
#include "utils/TestUtils.h"
#include "utils/common.h"

namespace tgfx {

TGFX_TEST(FilterTest, ColorMatrixFilter) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/test_timestretch.png");
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, image->width(), image->height());
  auto canvas = surface->getCanvas();
  Paint paint;
  std::array<float, 20> matrix = {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0};
  paint.setColorFilter(ColorFilter::Matrix(matrix));
  canvas->drawImage(image, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/identityMatrix"));
  canvas->clear();
  std::array<float, 20> greyColorMatrix = {0.21f, 0.72f, 0.07f, 0.41f, 0,  // red
                                           0.21f, 0.72f, 0.07f, 0.41f, 0,  // green
                                           0.21f, 0.72f, 0.07f, 0.41f, 0,  // blue
                                           0,     0,     0,     1.0f,  0};
  paint.setColorFilter(ColorFilter::Matrix(greyColorMatrix));
  canvas->drawImage(image, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/greyColorMatrix"));
}

TGFX_TEST(FilterTest, ModeColorFilter) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/rotation.jpg");
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, image->width() / 4, image->height() / 4);
  auto canvas = surface->getCanvas();
  canvas->scale(0.25f, 0.25f);
  Paint paint;
  auto modeColorFilter = ColorFilter::Blend(Color::Red(), BlendMode::Multiply);
  paint.setColorFilter(modeColorFilter);
  canvas->drawImage(image, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ModeColorFilter"));
}

TGFX_TEST(FilterTest, ComposeColorFilter) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/rotation.jpg");
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, image->width() / 4, image->height() / 4);
  auto canvas = surface->getCanvas();
  canvas->scale(0.25f, 0.25f);
  Paint paint;
  auto matrixFilter = ColorFilter::Matrix({0.2f, 0,    0, 0, 0,  // red
                                           0,    0.2f, 0, 0, 0,  // green
                                           0,    0,    2, 0, 0,  // blue
                                           0,    0,    0, 1, 0});
  auto lumaFilter = ColorFilter::Matrix(lumaColorMatrix);
  auto composeFilter = ColorFilter::Compose(matrixFilter, lumaFilter);
  paint.setColorFilter(std::move(composeFilter));
  canvas->drawImage(image, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ComposeColorFilter"));
}

TGFX_TEST(FilterTest, ShaderMaskFilter) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto mask = MakeImage("resources/apitest/test_timestretch.png");
  ASSERT_TRUE(mask != nullptr);
  auto shader = Shader::MakeImageShader(mask);
  ASSERT_TRUE(shader != nullptr);
  auto lumaFilter = ColorFilter::Matrix(lumaColorMatrix);
  shader = shader->makeWithColorFilter(lumaFilter);
  ASSERT_TRUE(shader != nullptr);
  auto maskFilter = MaskFilter::MakeShader(shader);
  auto image = MakeImage("resources/apitest/rotation.jpg");
  image = image->makeOriented(Orientation::LeftBottom);
  image = image->makeMipmapped(true);
  image = ScaleImage(image, 0.25f);
  image = image->makeRasterized();
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, image->width(), image->height());
  auto canvas = surface->getCanvas();
  Paint paint;
  paint.setMaskFilter(maskFilter);
  canvas->drawImage(image, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/shaderMaskFilter"));
}

TGFX_TEST(FilterTest, Blur) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/rotation.jpg");
  ASSERT_TRUE(image != nullptr);
  auto imageMatrix = Matrix::MakeScale(0.2f, 0.2f);
  auto bounds = Rect::MakeWH(image->width(), image->height());
  imageMatrix.mapRect(&bounds);
  auto imageWidth = static_cast<float>(bounds.width());
  auto imageHeight = static_cast<float>(bounds.height());
  auto padding = 30.f;
  Paint paint;
  auto surface = Surface::Make(context, static_cast<int>(imageWidth * 2.f + padding * 3.f),
                               static_cast<int>(imageHeight * 2.f + padding * 3.f));
  auto canvas = surface->getCanvas();
  canvas->concat(Matrix::MakeTrans(padding, padding));
  canvas->save();
  canvas->concat(imageMatrix);
  canvas->drawImage(image, &paint);
  canvas->restore();
  Path path;
  path.addRect(Rect::MakeWH(imageWidth, imageHeight));
  Stroke stroke(1.f);
  stroke.applyToPath(&path);
  paint.setImageFilter(nullptr);
  paint.setColor(Color{1.f, 0.f, 0.f, 1.f});
  canvas->drawPath(path, paint);

  canvas->concat(Matrix::MakeTrans(imageWidth + padding, 0));
  canvas->save();
  canvas->concat(imageMatrix);
  // The blur filter is applied to the scaled image after it is drawn on the canvas.
  paint.setImageFilter(ImageFilter::Blur(130, 130, TileMode::Decal));
  canvas->drawImage(image, &paint);
  canvas->restore();
  paint.setImageFilter(nullptr);
  canvas->drawPath(path, paint);
  paint.setImageFilter(nullptr);

  canvas->concat(Matrix::MakeTrans(-imageWidth - padding, imageHeight + padding));
  canvas->save();
  canvas->concat(imageMatrix);
  Point filterOffset = {};
  auto cropRect = Rect::MakeXYWH(0, 0, image->width(), image->height());
  auto filterImage = image->makeWithFilter(ImageFilter::Blur(130, 130, TileMode::Repeat),
                                           &filterOffset, &cropRect);
  ASSERT_TRUE(filterImage != nullptr);
  EXPECT_EQ(filterImage->width(), image->width());
  EXPECT_EQ(filterImage->height(), image->height());
  EXPECT_EQ(filterOffset.x, 0.0f);
  EXPECT_EQ(filterOffset.y, 0.0f);
  canvas->drawImage(filterImage, &paint);
  canvas->restore();
  paint.setImageFilter(nullptr);
  canvas->drawPath(path, paint);

  canvas->concat(Matrix::MakeTrans(imageWidth + padding, 0));
  canvas->save();
  canvas->concat(imageMatrix);
  auto filter = ImageFilter::Blur(130, 130, TileMode::Clamp);
  cropRect = Rect::MakeLTRB(2000, -100, 3124, 2000);
  filterImage = image->makeWithFilter(filter, &filterOffset, &cropRect);
  canvas->drawImage(filterImage, 2000, -100, &paint);
  cropRect = Rect::MakeXYWH(1000, 1000, 1000, 1000);
  filterImage = image->makeWithFilter(filter, &filterOffset, &cropRect);
  canvas->drawImage(filterImage, 1000, 1000, &paint);
  cropRect = Rect::MakeXYWH(1000, 2000, 1000, 1000);
  filterImage = image->makeWithFilter(filter, &filterOffset, &cropRect);
  canvas->drawImage(filterImage, 1000, 2000, &paint);
  canvas->restore();
  canvas->drawPath(path, paint);

  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/blur"));
}

TGFX_TEST(FilterTest, DropShadow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(image != nullptr);
  auto imageWidth = static_cast<float>(image->width());
  auto imageHeight = static_cast<float>(image->height());
  auto padding = 30.f;
  Paint paint;
  auto surface = Surface::Make(context, static_cast<int>(imageWidth * 2.f + padding * 3.f),
                               static_cast<int>(imageHeight * 2.f + padding * 3.f));
  auto canvas = surface->getCanvas();
  canvas->concat(Matrix::MakeTrans(padding, padding));
  paint.setImageFilter(ImageFilter::Blur(5, 5));
  canvas->drawImage(image, &paint);

  canvas->concat(Matrix::MakeTrans(imageWidth + padding, 0));
  paint.setImageFilter(ImageFilter::DropShadowOnly(0, 0, 5, 5, Color::White()));
  canvas->drawImage(image, &paint);

  canvas->concat(Matrix::MakeTrans(-imageWidth - padding, imageWidth + padding));
  paint.setImageFilter(ImageFilter::DropShadow(0, 0, 5, 5, Color::White()));
  canvas->drawImage(image, &paint);

  canvas->concat(Matrix::MakeTrans(imageWidth + padding, 0));
  auto filter = ImageFilter::DropShadow(3, 3, 0, 0, Color::White());
  paint.setImageFilter(filter);
  canvas->drawImage(image, &paint);

  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/dropShadow"));

  auto src = Rect::MakeXYWH(10, 10, 10, 10);
  auto bounds = filter->filterBounds(src);
  EXPECT_EQ(bounds, Rect::MakeXYWH(10, 10, 13, 13));
  bounds = ImageFilter::DropShadowOnly(3, 3, 0, 0, Color::White())->filterBounds(src);
  EXPECT_EQ(bounds, Rect::MakeXYWH(13, 13, 10, 10));
}

TGFX_TEST(FilterTest, BlurLargePixel) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/rotation.jpg");
  ASSERT_TRUE(image != nullptr);
  Matrix imageMatrix = {};
  image = image->makeRasterized();
  auto bounds = Rect::MakeWH(image->width(), image->height());
  imageMatrix.mapRect(&bounds);
  auto imageWidth = static_cast<float>(bounds.width());
  auto imageHeight = static_cast<float>(bounds.height());
  auto surface =
      Surface::Make(context, static_cast<int>(imageWidth * 2), static_cast<int>(imageHeight * 2));
  auto canvas = surface->getCanvas();
  canvas->concat(Matrix::MakeTrans(imageWidth / 2.0f, imageHeight / 2.0f));

  Paint paint;
  paint.setImageFilter(ImageFilter::Blur(5000, 1500));
  canvas->drawImage(image, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/blur-large-pixel"));
}

TGFX_TEST(FilterTest, ImageFilterShader) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, 720, 720);
  auto canvas = surface->getCanvas();
  image = image->makeMipmapped(true);
  auto filter = ImageFilter::DropShadow(0, 0, 90, 90, Color::Black());
  image = image->makeWithFilter(std::move(filter));
  auto imageSize = 480.0f;
  auto imageScale = imageSize / static_cast<float>(image->width());
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::Linear);
  auto shader = Shader::MakeImageShader(image, TileMode::Repeat, TileMode::Repeat, sampling);
  auto matrix = Matrix::MakeScale(imageScale);
  matrix.postTranslate(120, 120);
  shader = shader->makeWithMatrix(matrix);
  Paint paint = {};
  paint.setShader(std::move(shader));
  canvas->drawRect(Rect::MakeWH(720, 720), paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ImageFilterShader"));
}

TGFX_TEST(FilterTest, ComposeImageFilter) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, 720, 720);
  auto canvas = surface->getCanvas();
  image = image->makeMipmapped(true);
  auto blueFilter = ImageFilter::DropShadow(100, 100, 0, 0, Color::Blue());
  auto greenFilter = ImageFilter::DropShadow(-100, -100, 0, 0, Color::Green());
  auto blackFilter = ImageFilter::DropShadow(0, 0, 100, 100, Color::Black());
  auto composeFilter = ImageFilter::Compose({blueFilter, greenFilter, blackFilter});
  auto filterImage = image->makeWithFilter(std::move(composeFilter));
  auto imageSize = 512.0f;
  auto imageScale = imageSize / static_cast<float>(filterImage->width());
  canvas->translate(104, 104);
  canvas->scale(imageScale, imageScale);
  canvas->drawImage(filterImage);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ComposeImageFilter"));

  filterImage = image->makeWithFilter(blueFilter);
  auto filterBounds =
      greenFilter->filterBounds(Rect::MakeWH(filterImage->width(), filterImage->height()));
  filterImage = filterImage->makeWithFilter(greenFilter, nullptr, &filterBounds);
  filterBounds =
      blackFilter->filterBounds(Rect::MakeWH(filterImage->width(), filterImage->height()));
  filterBounds.inset(200, 200);
  filterImage = filterImage->makeWithFilter(blackFilter, nullptr, &filterBounds);
  canvas->clear();
  canvas->translate(200, 200);
  canvas->drawImage(filterImage);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ComposeImageFilter2"));
}

// A single identity pass must preserve scanline order. Two successive flips can cancel.
TGFX_TEST(FilterTest, RuntimeEffectIdentityCornerPin) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  constexpr int width = 32;
  constexpr int height = 16;
  using Pixel = std::array<uint8_t, 4>;
  constexpr Pixel colors[] = {{255, 0, 0, 255},
                              {0, 255, 0, 255},
                              {0, 0, 255, 255},
                              {255, 255, 255, 255}};
  constexpr int pixelCount = width * height;
  std::array<Pixel, pixelCount> pixels = {};
  for (size_t y = 0; y < height; ++y) {
    for (size_t x = 0; x < width; ++x) {
      pixels[y * width + x] = colors[(y < height / 2 ? 0 : 2) + (x < width / 2 ? 0 : 1)];
    }
  }
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  auto image = Image::MakeFrom(info, Data::MakeWithCopy(pixels.data(), info.byteSize()));
  ASSERT_TRUE(image);
  EffectCache cache = {};
  auto effect = CornerPinEffect::Make(&cache, {0, 0}, {width, 0}, {width, height}, {0, height});
  auto filtered = image->makeWithFilter(ImageFilter::Runtime(effect));
  ASSERT_TRUE(filtered);
  auto surface = Surface::Make(context, width, height);
  ASSERT_TRUE(surface);
  surface->getCanvas()->drawImage(filtered);
  std::array<Pixel, pixelCount> result = {};
  ASSERT_TRUE(surface->readPixels(info, result.data()));
  EXPECT_EQ(result, pixels);
}

TGFX_TEST(FilterTest, RuntimeEffect) {
  ContextScope scope;
  auto context = scope.getContext();
  EffectCache effectCache = {};
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, 720, 720);
  auto canvas = surface->getCanvas();
  image = image->makeMipmapped(true);
  image = ScaleImage(image, 0.5f, SamplingOptions(FilterMode::Linear, MipmapMode::Linear));
  image = image->makeRasterized();

  auto effect1 = CornerPinEffect::Make(
      &effectCache, {0, 0}, {static_cast<float>(image->width()), 0},
      {static_cast<float>(image->width()), static_cast<float>(image->height())},
      {0, static_cast<float>(image->height())});
  auto effect2 = CornerPinEffect::Make(&effectCache, {484, 54}, {764, 80}, {764, 504}, {482, 512});
  auto filter1 = ImageFilter::Runtime(std::move(effect1));
  auto filter2 = ImageFilter::Runtime(effect2);
  auto composeFilter = ImageFilter::Compose(filter1, filter2);
  image = image->makeWithFilter(std::move(composeFilter));
  canvas->drawImage(image, 200, 100);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/RuntimeEffect"));
}

// A runtime effect cannot sample a YUV input directly: RuntimeDrawTask first flattens it through a
// plain texture draw. That internal draw carries no record-time IR, so it must still resolve a
// program — the regression this test pins is a dropped flatten draw that leaves the effect output
// empty.
TGFX_TEST(FilterTest, RuntimeEffectYUVInput) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int size = 64;
  std::vector<uint8_t> yPlane(static_cast<size_t>(size) * size, 128);
  std::vector<uint8_t> uvPlane(static_cast<size_t>(size) * size / 4, 128);
  const void* addresses[3] = {yPlane.data(), uvPlane.data(), uvPlane.data()};
  const size_t rowBytes[3] = {size, size / 2, size / 2};
  auto yuvData = YUVData::MakeFrom(size, size, addresses, rowBytes, YUVData::I420_PLANE_COUNT);
  ASSERT_TRUE(yuvData != nullptr);
  auto image = Image::MakeI420(std::move(yuvData));
  ASSERT_TRUE(image != nullptr);

  EffectCache effectCache = {};
  auto effect = CornerPinEffect::Make(&effectCache, {0, 0}, {size, 0}, {size, size}, {0, size});
  auto filtered = image->makeWithFilter(ImageFilter::Runtime(std::move(effect)));
  ASSERT_TRUE(filtered != nullptr);
  auto surface = Surface::Make(context, size, size);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->drawImage(filtered);

  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::array<uint8_t, 4> pixel = {};
  ASSERT_TRUE(surface->readPixels(info, pixel.data(), size / 2, size / 2));
  // Mid-gray I420 (Y=U=V=128) flattens to a near-gray opaque pixel; a dropped flatten draw leaves
  // the surface transparent.
  EXPECT_EQ(pixel[3], 255);
  EXPECT_GT(pixel[0], 100);
  EXPECT_GT(pixel[1], 100);
  EXPECT_GT(pixel[2], 100);
}

TGFX_TEST(FilterTest, InnerShadow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);
  auto imageWidth = static_cast<float>(image->width());
  auto imageHeight = static_cast<float>(image->height());
  auto padding = 30.f;
  Paint paint;
  auto surface = Surface::Make(context, static_cast<int>(imageWidth * 2.f + padding * 3.f),
                               static_cast<int>(imageHeight * 2.f + padding * 3.f));
  auto canvas = surface->getCanvas();
  canvas->concat(Matrix::MakeTrans(padding, padding));
  paint.setImageFilter(ImageFilter::Blur(15, 15));
  canvas->drawImage(image, &paint);

  canvas->concat(Matrix::MakeTrans(imageWidth + padding, 0));
  paint.setImageFilter(ImageFilter::InnerShadowOnly(0, 0, 15, 15, Color::White()));
  canvas->drawImage(image, &paint);

  canvas->concat(Matrix::MakeTrans(-imageWidth - padding, imageWidth + padding));
  paint.setImageFilter(ImageFilter::InnerShadow(0, 0, 15, 15, Color::White()));
  canvas->drawImage(image, &paint);

  canvas->concat(Matrix::MakeTrans(imageWidth + padding, 0));
  auto filter = ImageFilter::InnerShadow(3, 3, 0, 0, Color::White());
  paint.setImageFilter(filter);
  canvas->drawImage(image, &paint);

  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/innerShadow"));
}

TGFX_TEST(FilterTest, GetFilterProperties) {
  auto modeColorFilter = ColorFilter::Blend(Color::Red(), BlendMode::Multiply);
  Color color;
  BlendMode mode;
  bool ret = modeColorFilter->asColorMode(&color, &mode);
  EXPECT_TRUE(ret);
  EXPECT_EQ(color, Color::Red());
  EXPECT_EQ(mode, BlendMode::Multiply);

  auto lumaFilter = ColorFilter::Matrix(lumaColorMatrix);
  ret = lumaFilter->asColorMode(nullptr, nullptr);
  EXPECT_FALSE(ret);

  auto filter = ColorFilter::Compose(modeColorFilter, lumaFilter);
  ret = filter->asColorMode(nullptr, nullptr);
  EXPECT_FALSE(ret);

  {
    auto imageFilter = ImageFilter::Blur(20, 30);
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(imageFilter->type(), ImageFilter::Type::Blur));
    Size blurSize = imageFilter->filterBounds({}).size();
    EXPECT_EQ(blurSize.width, 80.f);
    EXPECT_EQ(blurSize.height, 120.f);
  }

  {
    auto imageFilter = ImageFilter::DropShadow(15.f, 15.f, 20.f, 30.f, Color::White());
    TGFX_PRIVATE_ACCESS(
        EXPECT_EQ(imageFilter->type(), ImageFilter::Type::DropShadow);
        auto dropShadowFilter = std::static_pointer_cast<const DropShadowImageFilter>(imageFilter);
        Size blurSize = dropShadowFilter->blurFilter->filterBounds({}).size();
        EXPECT_EQ(blurSize.width, 80.f); EXPECT_EQ(blurSize.height, 120.f);
        EXPECT_EQ(dropShadowFilter->dx, 15.f); EXPECT_EQ(dropShadowFilter->dy, 15.f);
        EXPECT_EQ(dropShadowFilter->color, Color::White());
        EXPECT_EQ(dropShadowFilter->shadowOnly, false));
  }

  {
    auto imageFilter = ImageFilter::DropShadowOnly(15.f, 15.f, 20.f, 30.f, Color::White());
    TGFX_PRIVATE_ACCESS(
        EXPECT_EQ(imageFilter->type(), ImageFilter::Type::DropShadow);
        auto dropShadowFilter = std::static_pointer_cast<const DropShadowImageFilter>(imageFilter);
        Size blurSize = dropShadowFilter->blurFilter->filterBounds({}).size();
        EXPECT_EQ(blurSize.width, 80.f); EXPECT_EQ(blurSize.height, 120.f);
        EXPECT_EQ(dropShadowFilter->dx, 15.f); EXPECT_EQ(dropShadowFilter->dy, 15.f);
        EXPECT_EQ(dropShadowFilter->color, Color::White());
        EXPECT_EQ(dropShadowFilter->shadowOnly, true));
  }

  {
    auto imageFilter = ImageFilter::InnerShadow(15.f, 15.f, 20.f, 30.f, Color::White());
    TGFX_PRIVATE_ACCESS(
        EXPECT_EQ(imageFilter->type(), ImageFilter::Type::InnerShadow);
        auto innerShadowFilter = std::static_pointer_cast<InnerShadowImageFilter>(imageFilter);
        Size blurSize = innerShadowFilter->blurFilter->filterBounds({}).size();
        EXPECT_EQ(blurSize.width, 80.f); EXPECT_EQ(blurSize.height, 120.f);
        EXPECT_EQ(innerShadowFilter->dx, 15.f); EXPECT_EQ(innerShadowFilter->dy, 15.f);
        EXPECT_EQ(innerShadowFilter->color, Color::White());
        EXPECT_EQ(innerShadowFilter->shadowOnly, false));
  }

  {
    auto imageFilter = ImageFilter::InnerShadowOnly(15.f, 15.f, 20.f, 30.f, Color::White());
    TGFX_PRIVATE_ACCESS(
        EXPECT_EQ(imageFilter->type(), ImageFilter::Type::InnerShadow);
        auto innerShadowFilter = std::static_pointer_cast<InnerShadowImageFilter>(imageFilter);
        Size blurSize = innerShadowFilter->blurFilter->filterBounds({}).size();
        EXPECT_EQ(blurSize.width, 80.f); EXPECT_EQ(blurSize.height, 120.f);
        EXPECT_EQ(innerShadowFilter->dx, 15.f); EXPECT_EQ(innerShadowFilter->dy, 15.f);
        EXPECT_EQ(innerShadowFilter->color, Color::White());
        EXPECT_EQ(innerShadowFilter->shadowOnly, true));
  }

  {
    auto imageFilter = ImageFilter::ColorFilter(modeColorFilter);
    TGFX_PRIVATE_ACCESS(
        EXPECT_EQ(imageFilter->type(), ImageFilter::Type::Color);
        auto colorFilter = std::static_pointer_cast<ColorImageFilter>(imageFilter); Color color;
        BlendMode mode; bool ret = colorFilter->filter->asColorMode(&color, &mode);
        EXPECT_TRUE(ret); EXPECT_EQ(color, Color::Red()); EXPECT_EQ(mode, BlendMode::Multiply));
  }

  {
    auto blueFilter = ImageFilter::DropShadow(100, 100, 0, 0, Color::Blue());
    auto greenFilter = ImageFilter::DropShadow(-100, -100, 0, 0, Color::Green());
    auto blackFilter = ImageFilter::DropShadow(0, 0, 300, 300, Color::Black());
    auto imageFilter = ImageFilter::Compose({blueFilter, greenFilter, blackFilter});
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(imageFilter->type(), ImageFilter::Type::Compose));
  }

  {
    EffectCache effectCache = {};
    auto effect = CornerPinEffect::Make(&effectCache, {484, 54}, {764, 80}, {764, 504}, {482, 512});
    auto imageFilter = ImageFilter::Runtime(std::move(effect));
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(imageFilter->type(), ImageFilter::Type::Runtime));
  }
}

TGFX_TEST(FilterTest, GetShaderProperties) {

  {
    auto colorShader = Shader::MakeColorShader(Color::Red());
    ASSERT_TRUE(colorShader != nullptr);
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(colorShader->type(), Shader::Type::Color));

    Color color = {};
    bool ret = colorShader->asColor(&color);
    EXPECT_TRUE(ret);
    EXPECT_EQ(color, Color::Red());
  }

  {
    auto inputImage = MakeImage("resources/apitest/imageReplacement.png");
    ASSERT_TRUE(inputImage != nullptr);
    auto shader = Shader::MakeImageShader(inputImage, TileMode::Mirror, TileMode::Repeat);
    ASSERT_TRUE(shader != nullptr);

    TGFX_PRIVATE_ACCESS(EXPECT_EQ(shader->type(), Shader::Type::Image);
                        auto imageShader = std::static_pointer_cast<ImageShader>(shader);
                        EXPECT_TRUE(imageShader != nullptr);
                        EXPECT_EQ(imageShader->tileModeX, TileMode::Mirror);
                        EXPECT_EQ(imageShader->tileModeY, TileMode::Repeat));
  }

  {
    auto redShader = Shader::MakeColorShader(Color::Red());
    auto greenShader = Shader::MakeColorShader(Color::Green());
    auto blendShader = Shader::MakeBlend(BlendMode::SrcOut, redShader, greenShader);
    ASSERT_TRUE(blendShader != nullptr);
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(blendShader->type(), Shader::Type::Blend));
  }

  std::vector<Color> colors = {Color::Red(), Color::Green(), Color::Blue()};
  std::vector<float> positions = {0.f, 0.5f, 1.f};
  auto startPoint = Point::Make(0, 0);
  auto endPoint = Point::Make(100, 100);
  {
    auto shader = Shader::MakeLinearGradient(startPoint, endPoint, colors, positions);
    ASSERT_TRUE(shader != nullptr);
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(shader->type(), Shader::Type::Gradient));

    auto gradientShader = std::static_pointer_cast<LinearGradientShader>(shader);

    GradientInfo info;
    auto gradientType = gradientShader->asGradient(&info);
    EXPECT_EQ(gradientType, GradientType::Linear);
    EXPECT_EQ(info.colors, colors);
    EXPECT_EQ(info.positions, positions);
    EXPECT_EQ(info.points[0], startPoint);
    EXPECT_EQ(info.points[1], endPoint);
  }

  auto center = Point::Make(50, 50);
  float radius = 50;
  {
    auto shader = Shader::MakeRadialGradient(center, radius, colors, positions);
    ASSERT_TRUE(shader != nullptr);
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(shader->type(), Shader::Type::Gradient));

    auto gradientShader = std::static_pointer_cast<LinearGradientShader>(shader);

    GradientInfo info;
    auto gradientType = gradientShader->asGradient(&info);
    EXPECT_EQ(gradientType, GradientType::Radial);
    EXPECT_EQ(info.colors, colors);
    EXPECT_EQ(info.positions, positions);
    EXPECT_EQ(info.points[0], center);
    EXPECT_EQ(info.radiuses[0], radius);
  }

  {
    float startAngle = 0.f;
    float endAngle = 360.f;
    auto shader = Shader::MakeConicGradient(center, startAngle, endAngle, colors, positions);
    ASSERT_TRUE(shader != nullptr);
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(shader->type(), Shader::Type::Gradient));

    auto gradientShader = std::static_pointer_cast<LinearGradientShader>(shader);

    GradientInfo info;
    auto gradientType = gradientShader->asGradient(&info);
    EXPECT_EQ(gradientType, GradientType::Conic);
    EXPECT_EQ(info.colors, colors);
    EXPECT_EQ(info.positions, positions);
    EXPECT_EQ(info.points[0], center);
    EXPECT_EQ(info.radiuses[0], startAngle);
    EXPECT_EQ(info.radiuses[1], endAngle);
  }

  center = Point::Make(50, 50);
  float diamondRadius = 50;
  {
    auto shader = Shader::MakeDiamondGradient(center, diamondRadius, colors, positions);
    ASSERT_TRUE(shader != nullptr);
    TGFX_PRIVATE_ACCESS(EXPECT_EQ(shader->type(), Shader::Type::Gradient));

    auto gradientShader = std::static_pointer_cast<DiamondGradientShader>(shader);

    GradientInfo info;
    auto gradientType = gradientShader->asGradient(&info);
    EXPECT_EQ(gradientType, GradientType::Diamond);
    EXPECT_EQ(info.colors, colors);
    EXPECT_EQ(info.positions, positions);
    EXPECT_FLOAT_EQ(info.points[0].x, center.x);
    EXPECT_FLOAT_EQ(info.points[0].y, center.y);
    EXPECT_FLOAT_EQ(info.radiuses[0], diamondRadius);
  }
}

TGFX_TEST(FilterTest, AlphaThreshold) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();
  auto paint = Paint();
  paint.setColor(Color::FromRGBA(100, 0, 0, 128));
  auto opacityFilter = ColorFilter::AlphaThreshold(129.f / 255.f);
  paint.setColorFilter(opacityFilter);
  auto rect = Rect::MakeWH(100, 100);
  canvas->drawRect(rect, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/AlphaThreshold_empty"));
  opacityFilter = ColorFilter::AlphaThreshold(-1.f);
  paint.setColorFilter(opacityFilter);
  canvas->drawRect(rect, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/AlphaThreshold"));
}

TGFX_TEST(FilterTest, EmptyShadowTest) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 100, 100);
  auto canvas = surface->getCanvas();
  auto paint = Paint();
  paint.setColor(Color::FromRGBA(100, 0, 0, 255));
  auto filter = ImageFilter::DropShadow(20, 20, 0, 0, Color::Transparent());
  EXPECT_EQ(filter, nullptr);
  filter = ImageFilter::DropShadowOnly(20, 20, 0, 0, Color::Transparent());
  EXPECT_NE(filter, nullptr);
  paint.setImageFilter(filter);

  auto rect = Rect::MakeWH(100, 100);
  canvas->drawRect(rect, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/EmptyShadowTest"));

  filter = ImageFilter::InnerShadow(20, 20, 0, 0, Color::Transparent());
  EXPECT_EQ(filter, nullptr);

  filter = ImageFilter::InnerShadowOnly(20, 20, 0, 0, Color::Transparent());
  EXPECT_NE(filter, nullptr);
  paint.setImageFilter(filter);
  canvas->drawRect(rect, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/EmptyShadowTest"));
}

TGFX_TEST(FilterTest, OpacityShadowTest) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->drawColor(Color::Black());

  auto paint = Paint();
  paint.setColor(Color::FromRGBA(255, 0, 0, 255));

  Color shadowColor{1.0, 1.0, 1.0, 0.5};
  paint.setImageFilter(ImageFilter::DropShadow(20, 20, 10, 10, shadowColor));
  canvas->drawRect(Rect::MakeXYWH(10, 10, 50, 50), paint);

  paint.setImageFilter(ImageFilter::DropShadowOnly(20, 20, 10, 10, shadowColor));
  canvas->drawRect(Rect::MakeXYWH(110, 10, 50, 50), paint);

  paint.setImageFilter(ImageFilter::InnerShadow(20, 20, 10, 10, shadowColor));
  canvas->drawRect(Rect::MakeXYWH(10, 110, 50, 50), paint);

  paint.setImageFilter(ImageFilter::InnerShadowOnly(20, 20, 10, 10, shadowColor));
  canvas->drawRect(Rect::MakeXYWH(110, 110, 50, 50), paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/OpacityShadowTest"));
}

TGFX_TEST(FilterTest, InnerShadowBadCase) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  auto canvas = surface->getCanvas();
  auto paint = Paint();
  paint.setColor(Color::FromRGBA(255, 0, 0, 255));
  auto filter = ImageFilter::InnerShadow(80, 80, 1, 1, Color::Green());
  paint.setImageFilter(filter);
  auto rect = Rect::MakeWH(250, 250);
  Path path;
  path.addOval(rect);
  canvas->drawPath(path, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/InnerShadowBadCase"));
}

TGFX_TEST(FilterTest, ClipInnerShadowImageFilter) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  int surfaceWidth = 100;
  int surfaceHeight = 100;
  auto surface = Surface::Make(context, surfaceWidth, surfaceHeight);
  ASSERT_TRUE(surface != nullptr);

  auto image = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(image != nullptr);
  auto shadowFilter = ImageFilter::InnerShadow(0, -10.5, 2, 2, Color::FromRGBA(0, 0, 0, 128));
  image = image->makeWithFilter(shadowFilter);
  auto canvas = surface->getCanvas();
  canvas->scale(0.8571f, 0.8571f);
  {
    AutoCanvasRestore restore(canvas);
    canvas->clipRect(Rect::MakeWH(100.f, 30.f));
    canvas->drawImage(image);
  }
  {
    AutoCanvasRestore restore(canvas);
    canvas->clipRect(Rect::MakeXYWH(0.f, 30.f, 100.f, 30.f));
    canvas->drawImage(image);
  }
  {
    AutoCanvasRestore restore(canvas);
    canvas->clipRect(Rect::MakeXYWH(0, 60, 100, 30));
    canvas->drawImage(image);
  }
  {
    AutoCanvasRestore restore(canvas);
    canvas->clipRect(Rect::MakeXYWH(0, 90, 100, 10));
    canvas->drawImage(image);
  }
  context->flushAndSubmit();
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ClipInnerShadowImageFilter"));
}

TGFX_TEST(FilterTest, GaussianBlurImageFilter) {
  ContextScope scope;
  Context* context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  std::shared_ptr<Image> simpleImage = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(simpleImage != nullptr);
  // The Gaussian blur operation expands image boundaries to reserve space for effect validation.
  constexpr float simpleCanvasMargin = 25.0f;
  const int simpleSurfaceWidth = simpleImage->width() + static_cast<int>(simpleCanvasMargin) * 2;
  const int simpleSurfaceHeight = simpleImage->height() + static_cast<int>(simpleCanvasMargin) * 2;
  auto simpleSurface = Surface::Make(context, simpleSurfaceWidth, simpleSurfaceHeight);
  ASSERT_TRUE(simpleSurface != nullptr);
  Canvas* simpleCanvas = simpleSurface->getCanvas();

  // Simple two-dimensional image blur.
  {
    simpleCanvas->save();

    simpleCanvas->clear();
    auto gaussianBlurFilter =
        std::make_shared<GaussianBlurImageFilter>(3.0f, 3.0f, TileMode::Decal);
    auto image = simpleImage->makeWithFilter(gaussianBlurFilter);
    const float drawLeft = static_cast<float>(simpleSurfaceWidth - image->width()) * 0.5f;
    const float drawTop = static_cast<float>(simpleSurfaceHeight - image->height()) * 0.5f;
    simpleCanvas->drawImage(image, drawLeft, drawTop);
    context->flushAndSubmit();
    EXPECT_TRUE(Baseline::Compare(simpleSurface, "FilterTest/GaussianBlurImageFilterSimple2D"));

    simpleCanvas->restore();
  }

  // Complex one-dimensional image blur.
  {
    simpleCanvas->save();

    simpleCanvas->clear();
    constexpr float imageScale = 0.8f;
    simpleCanvas->scale(imageScale, imageScale);
    // Move the image center to the left-top corner of the canvas.
    simpleCanvas->translate(static_cast<float>(simpleSurfaceWidth) * -0.5f / imageScale,
                            static_cast<float>(simpleSurfaceHeight) * -0.5f / imageScale);
    // Set a value exceeding the maximum blur factor.
    auto gaussianBlurFilter =
        std::make_shared<GaussianBlurImageFilter>(12.0f, 0.0f, TileMode::Decal);
    auto image = simpleImage->makeWithFilter(gaussianBlurFilter);
    const float drawLeft =
        (static_cast<float>(simpleSurfaceWidth) - static_cast<float>(image->width()) * imageScale) *
        0.5f / imageScale;
    const float drawTop = (static_cast<float>(simpleSurfaceHeight) -
                           static_cast<float>(image->height()) * imageScale) *
                          0.5f / imageScale;
    simpleCanvas->drawImage(image, drawLeft, drawTop);
    context->flushAndSubmit();
    EXPECT_TRUE(Baseline::Compare(simpleSurface, "FilterTest/GaussianBlurImageFilterComplex1D"));

    simpleCanvas->restore();
  }

  std::shared_ptr<Image> opaqueImage = MakeImage("resources/apitest/imageReplacement.jpg");
  ASSERT_TRUE(opaqueImage != nullptr);
  // Simulate tile-based rendering to validate seamless pixel transitions between adjacent tiles.
  {
    constexpr float canvasMargin = 25.0f;
    constexpr float imageScale = 1.2f;
    const int surfaceWidth = static_cast<int>(
        static_cast<float>(opaqueImage->width()) * imageScale + canvasMargin * 2.0f);
    const int surfaceHeight = static_cast<int>(
        static_cast<float>(opaqueImage->height()) * imageScale + canvasMargin * 2.0f);
    auto surface = Surface::Make(context, surfaceWidth, surfaceHeight);
    ASSERT_TRUE(surface != nullptr);
    Canvas* canvas = surface->getCanvas();
    canvas->scale(imageScale, imageScale);
    canvas->translate(canvasMargin / imageScale, canvasMargin / imageScale);
    auto gaussianBlurFilter =
        std::make_shared<GaussianBlurImageFilter>(5.0f, 5.0f, TileMode::Decal);

    // Divide into 4 equal tiles.
    auto clipRect1 = Rect::MakeWH(std::floor(static_cast<float>(opaqueImage->width()) * 0.5f),
                                  std::floor(static_cast<float>(opaqueImage->height()) * 0.5f));
    auto image1 = opaqueImage->makeWithFilter(gaussianBlurFilter, nullptr, &clipRect1);
    canvas->drawImage(image1, 0.0f, 0.0f);

    auto clipRect2 =
        Rect(clipRect1.right, 0.0f, static_cast<float>(opaqueImage->width()), clipRect1.bottom);
    auto image2 = opaqueImage->makeWithFilter(gaussianBlurFilter, nullptr, &clipRect2);
    canvas->drawImage(image2, static_cast<float>(opaqueImage->width()) * 0.5f, 0.0f);

    auto clipRect3 =
        Rect(0.0f, clipRect1.bottom, clipRect1.right, static_cast<float>(opaqueImage->height()));
    auto image3 = opaqueImage->makeWithFilter(gaussianBlurFilter, nullptr, &clipRect3);
    canvas->drawImage(image3, 0.0f, static_cast<float>(opaqueImage->height()) * 0.5f);

    auto clipRect4 = Rect(clipRect2.left, clipRect2.bottom, clipRect2.right, clipRect3.bottom);
    auto image4 = opaqueImage->makeWithFilter(gaussianBlurFilter, nullptr, &clipRect4);
    canvas->drawImage(image4, static_cast<float>(opaqueImage->width()) * 0.5f,
                      static_cast<float>(opaqueImage->height()) * 0.5f);

    context->flushAndSubmit();
    EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/GaussianBlurImageFilterComplex2D"));
  }
}

namespace {
constexpr int BlurSurfaceSize = 200;

// Renders `image` blurred by `sigma`, clipped to `clip` when it is not null, and reads the surface
// back. Drawing at 40 + offset keeps every case aligned on the same world position, so two runs
// differ only in the path the filter takes.
std::vector<uint8_t> RenderClippedBlur(Context* context, const std::shared_ptr<Image>& image,
                                       float sigma, const Rect* clip) {
  auto surface = Surface::Make(context, BlurSurfaceSize, BlurSurfaceSize);
  if (surface == nullptr) {
    return {};
  }
  auto canvas = surface->getCanvas();
  canvas->clear();
  auto filter = std::make_shared<GaussianBlurImageFilter>(sigma, sigma, TileMode::Decal);
  Point offset = {};
  auto filtered = image->makeWithFilter(filter, &offset, clip);
  if (filtered != nullptr) {
    canvas->drawImage(filtered, 40.0f + offset.x, 40.0f + offset.y);
  }
  context->flushAndSubmit();
  std::vector<uint8_t> pixels(static_cast<size_t>(BlurSurfaceSize * BlurSurfaceSize * 4));
  auto info = ImageInfo::Make(BlurSurfaceSize, BlurSurfaceSize, ColorType::RGBA_8888,
                              AlphaType::Premultiplied);
  EXPECT_TRUE(surface->readPixels(info, pixels.data()));
  return pixels;
}

// Spread of the red channel inside the window, used to prove the comparison is not looking at a
// blank area.
int WindowSpread(const std::vector<uint8_t>& pixels, int left, int top, int right, int bottom) {
  int low = 255;
  int high = 0;
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      auto value = static_cast<int>(pixels[static_cast<size_t>((y * BlurSurfaceSize + x) * 4)]);
      low = std::min(low, value);
      high = std::max(high, value);
    }
  }
  return high - low;
}

int MaxDiffInWindow(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int left, int top,
                    int right, int bottom) {
  int maxDiff = 0;
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      auto index = static_cast<size_t>((y * BlurSurfaceSize + x) * 4);
      for (size_t channel = 0; channel < 4; ++channel) {
        auto diff = static_cast<int>(a[index + channel]) - static_cast<int>(b[index + channel]);
        maxDiff = std::max(maxDiff, diff < 0 ? -diff : diff);
      }
    }
  }
  return maxDiff;
}

// Hard edges and thin lines, so a wrong sampling shows up instead of being averaged away.
std::shared_ptr<Image> MakeBlurSource(Context* context) {
  constexpr int SourceSize = 160;
  auto surface = Surface::Make(context, SourceSize, SourceSize);
  if (surface == nullptr) {
    return nullptr;
  }
  auto canvas = surface->getCanvas();
  canvas->clear(Color::White());
  Paint paint = {};
  paint.setColor(Color::FromRGBA(20, 40, 200, 255));
  canvas->drawRect(Rect::MakeXYWH(10, 12, 60, 44), paint);
  paint.setColor(Color::FromRGBA(200, 30, 30, 255));
  canvas->drawRect(Rect::MakeXYWH(70, 30, 48, 90), paint);
  paint.setColor(Color::Black());
  for (int i = 0; i < 8; ++i) {
    canvas->drawRect(Rect::MakeXYWH(14, 70 + i * 6, 40, 2), paint);
  }
  return surface->makeImageSnapshot();
}
}  // namespace

// A blur within the single-pass limits has to match the separable blur it replaces. The clip picks
// the path: a target of at most 64 px on its long edge runs the single pass, a larger one keeps the
// two passes. The single pass keeps the horizontal result in floating point, the separable one
// rounds it to 8 bits between the passes, so the two differ by at most 1/255.
TGFX_TEST(FilterTest, GaussianBlurSmallSigmaMatchesSeparable) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto source = MakeBlurSource(context);
  ASSERT_TRUE(source != nullptr);
  const auto smallClip = Rect::MakeXYWH(6, 5, 24, 19);  // long edge 24: single pass
  const auto bigClip = Rect::MakeXYWH(0, 0, 120, 100);  // long edge 120: two passes
  auto single = RenderClippedBlur(context, source, 1.5f, &smallClip);
  auto separable = RenderClippedBlur(context, source, 1.5f, &bigClip);
  ASSERT_FALSE(single.empty());
  ASSERT_FALSE(separable.empty());
  // Stay a kernel radius (2 * sigma) away from the clip edge, where the two paths can read
  // different rows of the source.
  constexpr int Inset = 3;
  auto left = 40 + 6 + Inset;
  auto top = 40 + 5 + Inset;
  auto right = 40 + 6 + 24 - Inset;
  auto bottom = 40 + 5 + 19 - Inset;
  // The window must cover something with contrast, otherwise the comparison proves nothing.
  EXPECT_GT(WindowSpread(single, left, top, right, bottom), 8);
  EXPECT_LE(MaxDiffInWindow(single, separable, left, top, right, bottom), 1);
}

// Letting the vertical pass write the requested bounds directly must match the copy it replaces: it
// reads the same samples of the horizontal result. Software rasterizers resolve that shifted read a
// fraction of a texel off the center, so the interpolated sample may differ by 1/255.
TGFX_TEST(FilterTest, GaussianBlurFoldedCropMatchesTheCopy) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto source = MakeBlurSource(context);
  ASSERT_TRUE(source != nullptr);
  // No clip: the blurred target already has the requested bounds, so nothing is copied at all.
  const auto clip = Rect::MakeXYWH(10, 12, 60, 44);
  auto noCopy = RenderClippedBlur(context, source, 3.0f, nullptr);
  // A clip inside those bounds only translates, so the last pass writes it and no copy is needed.
  auto folded = RenderClippedBlur(context, source, 3.0f, &clip);
  ASSERT_FALSE(noCopy.empty());
  ASSERT_FALSE(folded.empty());
  EXPECT_GT(WindowSpread(noCopy, 40 + 10, 40 + 12, 40 + 10 + 60, 40 + 12 + 44), 8);
  EXPECT_LE(MaxDiffInWindow(noCopy, folded, 40 + 10, 40 + 12, 40 + 10 + 60, 40 + 12 + 44), 1);
}

TGFX_TEST(FilterTest, ReverseFilterBounds) {
  auto rect = Rect::MakeXYWH(0, 0, 100, 100);
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  EXPECT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->clear();
  auto paint = Paint();
  canvas->translate(50, 50);
  canvas->clipRect(rect);
  PictureRecorder recorder;

  auto blurFilter = ImageFilter::Blur(10.f, 10.f);
  auto dst = blurFilter->filterBounds(rect);
  auto src = blurFilter->filterBounds(dst, MapDirection::Reverse);
  EXPECT_TRUE(src == Rect::MakeXYWH(-40, -40, 180, 180));
  auto pictureCanvas = recorder.beginRecording();
  pictureCanvas->translate(-50, -50);
  pictureCanvas->clipRect(src);
  pictureCanvas->drawImage(image);
  auto picture = recorder.finishRecordingAsPicture();
  paint.setImageFilter(blurFilter);
  canvas->clear();
  canvas->drawPicture(picture, nullptr, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ReverseFilterBounds_Blur"));

  auto dropShadowFilter = ImageFilter::DropShadowOnly(10.f, 10.f, 20.f, 20.f, Color::Black());
  dst = dropShadowFilter->filterBounds(rect);
  src = dropShadowFilter->filterBounds(dst, MapDirection::Reverse);
  EXPECT_TRUE(src == Rect::MakeXYWH(-80, -80, 260, 260));

  pictureCanvas = recorder.beginRecording();
  pictureCanvas->translate(-50, -50);
  pictureCanvas->clipRect(src);
  pictureCanvas->drawImage(image);
  picture = recorder.finishRecordingAsPicture();
  paint.setImageFilter(dropShadowFilter);
  canvas->clear();
  canvas->drawPicture(picture, nullptr, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ReverseFilterBounds_dropShadowOnly"));

  auto colorFilter = ColorFilter::Blend(Color::Red(), BlendMode::Multiply);
  auto colorImageFilter = ImageFilter::ColorFilter(colorFilter);
  dst = colorImageFilter->filterBounds(rect);
  src = colorImageFilter->filterBounds(dst, MapDirection::Reverse);
  EXPECT_TRUE(rect == src);

  pictureCanvas = recorder.beginRecording();
  pictureCanvas->translate(-50, -50);
  pictureCanvas->clipRect(src);
  pictureCanvas->drawImage(image);
  picture = recorder.finishRecordingAsPicture();
  paint.setImageFilter(colorImageFilter);
  canvas->clear();
  canvas->drawPicture(picture, nullptr, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ReverseFilterBounds_color"));

  auto innerShadowFilter = ImageFilter::InnerShadow(-10.f, -10.f, 5.f, 5.f, Color::White());
  dst = innerShadowFilter->filterBounds(rect);
  src = innerShadowFilter->filterBounds(dst, MapDirection::Reverse);
  EXPECT_TRUE(rect == src);

  pictureCanvas = recorder.beginRecording();
  pictureCanvas->translate(-50, -50);
  pictureCanvas->clipRect(src);
  pictureCanvas->drawImage(image);
  picture = recorder.finishRecordingAsPicture();
  paint.setImageFilter(innerShadowFilter);
  canvas->clear();
  canvas->drawPicture(picture, nullptr, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ReverseFilterBounds_inner"));

  auto composeFilter =
      ImageFilter::Compose({blurFilter, dropShadowFilter, innerShadowFilter, colorImageFilter});
  dst = composeFilter->filterBounds(rect);
  src = composeFilter->filterBounds(dst, MapDirection::Reverse);
  EXPECT_TRUE(src == Rect::MakeXYWH(-120, -120, 340, 340));

  pictureCanvas = recorder.beginRecording();
  pictureCanvas->translate(-50, -50);
  pictureCanvas->clipRect(src);
  pictureCanvas->drawImage(image);
  picture = recorder.finishRecordingAsPicture();
  paint.setImageFilter(composeFilter);
  canvas->clear();
  canvas->drawPicture(picture, nullptr, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ReverseFilterBounds_compose"));

  auto dropShadowFilter2 = ImageFilter::DropShadow(10.f, 10.f, 0, 0, Color::Black());
  dst = dropShadowFilter2->filterBounds(rect);
  src = dropShadowFilter2->filterBounds(dst, MapDirection::Reverse);
  EXPECT_TRUE(src == Rect::MakeXYWH(-10.f, -10.f, 120.f, 120.f));

  pictureCanvas = recorder.beginRecording();
  pictureCanvas->translate(-50, -50);
  pictureCanvas->clipRect(src);
  pictureCanvas->drawImage(image);
  picture = recorder.finishRecordingAsPicture();
  paint.setImageFilter(dropShadowFilter2);
  canvas->clear();
  canvas->drawPicture(picture, nullptr, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ReverseFilterBounds_dropShadow"));
}

TGFX_TEST_PRIVATE(FilterTest, AffectsTransparentBlack) {
  // ModeColorFilter: modes that do NOT affect transparent black
  TGFX_PRIVATE_ACCESS(
      EXPECT_FALSE(ColorFilter::Blend(Color::Red(), BlendMode::SrcIn)->affectsTransparentBlack()));
  // Blend(Red, DstIn) returns nullptr because alpha=1 DstIn is a no-op (result = dst * 1 = dst).
  EXPECT_TRUE(ColorFilter::Blend(Color::Red(), BlendMode::DstIn) == nullptr);
  TGFX_PRIVATE_ACCESS(
      EXPECT_FALSE(ColorFilter::Blend(Color::Red(), BlendMode::DstOut)->affectsTransparentBlack());
      EXPECT_FALSE(ColorFilter::Blend(Color::Red(), BlendMode::SrcATop)->affectsTransparentBlack());
      EXPECT_FALSE(
          ColorFilter::Blend(Color::Red(), BlendMode::Modulate)->affectsTransparentBlack()));

  // ModeColorFilter: modes that DO affect transparent black
  TGFX_PRIVATE_ACCESS(
      EXPECT_TRUE(ColorFilter::Blend(Color::Red(), BlendMode::Src)->affectsTransparentBlack());
      EXPECT_TRUE(
          ColorFilter::Blend(Color::White(), BlendMode::SrcOver)->affectsTransparentBlack());
      EXPECT_TRUE(ColorFilter::Blend(Color::White(), BlendMode::Screen)->affectsTransparentBlack());
      EXPECT_TRUE(ColorFilter::Blend(Color::Red(), BlendMode::DstOver)->affectsTransparentBlack());
      EXPECT_TRUE(ColorFilter::Blend(Color::Red(), BlendMode::SrcOut)->affectsTransparentBlack());
      EXPECT_TRUE(ColorFilter::Blend(Color::Red(), BlendMode::DstATop)->affectsTransparentBlack());
      EXPECT_TRUE(ColorFilter::Blend(Color::Red(), BlendMode::Xor)->affectsTransparentBlack());
      EXPECT_TRUE(
          ColorFilter::Blend(Color::Red(), BlendMode::PlusLighter)->affectsTransparentBlack());
      EXPECT_TRUE(ColorFilter::Blend(Color::Red(), BlendMode::Overlay)->affectsTransparentBlack());
      EXPECT_TRUE(
          ColorFilter::Blend(Color::Red(), BlendMode::Multiply)->affectsTransparentBlack()));

  // ModeColorFilter: transparent color never affects transparent black
  auto transparentFilter = ColorFilter::Blend(Color::Transparent(), BlendMode::Screen);
  // Blend() with alpha=0 and SrcOver converts to Dst, which is a no-op and returns nullptr.
  // Screen with transparent color: src=(0,0,0,0), dst=(0,0,0,0) → 0, not affected.
  TGFX_PRIVATE_ACCESS(
      EXPECT_TRUE(transparentFilter == nullptr || !transparentFilter->affectsTransparentBlack()));

  // MatrixColorFilter: no alpha offset → false
  std::array<float, 20> identityMatrix = {1, 0, 0, 0, 0, 0, 1, 0, 0, 0,
                                          0, 0, 1, 0, 0, 0, 0, 0, 1, 0};
  TGFX_PRIVATE_ACCESS(EXPECT_FALSE(ColorFilter::Matrix(identityMatrix)->affectsTransparentBlack()));

  // MatrixColorFilter: positive alpha offset → true
  std::array<float, 20> alphaOffsetMatrix = {1, 0, 0, 0, 0, 0, 1, 0, 0, 0,
                                             0, 0, 1, 0, 0, 0, 0, 0, 1, 0.5f};
  TGFX_PRIVATE_ACCESS(
      EXPECT_TRUE(ColorFilter::Matrix(alphaOffsetMatrix)->affectsTransparentBlack()));

  // MatrixColorFilter: RGB offset only (no alpha offset) → false (premultiply makes rgb 0)
  std::array<float, 20> rgbOffsetMatrix = {1, 0, 0, 0, 0.5f, 0, 1, 0, 0, 0,
                                           0, 0, 1, 0, 0,    0, 0, 0, 1, 0};
  TGFX_PRIVATE_ACCESS(
      EXPECT_FALSE(ColorFilter::Matrix(rgbOffsetMatrix)->affectsTransparentBlack()));

  // AlphaThresholdColorFilter
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(ColorFilter::AlphaThreshold(0.0f)->affectsTransparentBlack());
                      EXPECT_FALSE(ColorFilter::AlphaThreshold(0.5f)->affectsTransparentBlack()));

  // LumaColorFilter
  TGFX_PRIVATE_ACCESS(EXPECT_FALSE(ColorFilter::Luma()->affectsTransparentBlack()));

  // ComposeColorFilter
  auto innerSafe = ColorFilter::Blend(Color::Red(), BlendMode::SrcIn);
  auto outerUnsafe = ColorFilter::Blend(Color::White(), BlendMode::Screen);
  TGFX_PRIVATE_ACCESS(
      EXPECT_TRUE(ColorFilter::Compose(innerSafe, outerUnsafe)->affectsTransparentBlack());
      EXPECT_TRUE(ColorFilter::Compose(outerUnsafe, innerSafe)->affectsTransparentBlack());
      EXPECT_FALSE(ColorFilter::Compose(innerSafe, innerSafe)->affectsTransparentBlack()));
}

TGFX_TEST(FilterTest, ColorImageFilterTransparent) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(image != nullptr);
  auto width = image->width() + 100;
  auto height = image->height() + 100;
  auto surface = Surface::Make(context, width, height);
  auto canvas = surface->getCanvas();

  // Apply Screen(Red) as ImageFilter::ColorFilter - affects transparent black.
  // Transparent regions should remain transparent.
  auto screenFilter = ImageFilter::ColorFilter(ColorFilter::Blend(Color::Red(), BlendMode::Screen));
  auto filteredImage = image->makeWithFilter(screenFilter);
  ASSERT_TRUE(filteredImage != nullptr);
  canvas->drawImage(filteredImage, 50, 50);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ColorImageFilterTransparent_Screen"));
  canvas->clear();

  // Apply Multiply(Red) as ImageFilter::ColorFilter - does NOT affect transparent black.
  auto multiplyFilter =
      ImageFilter::ColorFilter(ColorFilter::Blend(Color::Red(), BlendMode::Modulate));
  filteredImage = image->makeWithFilter(multiplyFilter);
  ASSERT_TRUE(filteredImage != nullptr);
  canvas->drawImage(filteredImage, 50, 50);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ColorImageFilterTransparent_Modulate"));
}

TGFX_TEST(FilterTest, ColorFilterShaderTransparent) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(image != nullptr);
  auto width = image->width() + 100;
  auto height = image->height() + 100;
  auto surface = Surface::Make(context, width, height);
  auto canvas = surface->getCanvas();

  // ImageShader + makeWithColorFilter(Screen(Red))
  // Transparent regions should remain transparent.
  auto shader = Shader::MakeImageShader(image);
  ASSERT_TRUE(shader != nullptr);
  auto coloredShader =
      shader->makeWithColorFilter(ColorFilter::Blend(Color::Red(), BlendMode::Screen));
  ASSERT_TRUE(coloredShader != nullptr);
  Paint paint;
  paint.setShader(coloredShader);
  canvas->translate(50, 50);
  canvas->drawRect(
      Rect::MakeWH(static_cast<float>(image->width()), static_cast<float>(image->height())), paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/ColorFilterShaderTransparent"));
}

TGFX_TEST(FilterTest, BrushColorFilterTransparent) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(image != nullptr);
  auto width = image->width() + 100;
  auto height = image->height() + 100;
  auto surface = Surface::Make(context, width, height);
  auto canvas = surface->getCanvas();

  // Brush with ImageShader + ColorFilter(Screen(Red))
  // Transparent regions should remain transparent.
  auto shader = Shader::MakeImageShader(image);
  ASSERT_TRUE(shader != nullptr);
  Paint paint;
  paint.setShader(shader);
  paint.setColorFilter(ColorFilter::Blend(Color::Red(), BlendMode::Screen));
  canvas->translate(50, 50);
  canvas->drawRect(
      Rect::MakeWH(static_cast<float>(image->width()), static_cast<float>(image->height())), paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/BrushColorFilterTransparent"));
}

TGFX_TEST(FilterTest, AlphaThresholdZero) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();

  // Draw a half-transparent rect with AlphaThreshold(0).
  // The threshold=0 with step(0,0)=1 bug would make transparent pixels opaque.
  // After fix, transparent pixels should remain transparent.
  Paint paint;
  paint.setColor(Color::FromRGBA(255, 0, 0, 128));
  paint.setColorFilter(ColorFilter::AlphaThreshold(0.0f));
  canvas->drawRect(Rect::MakeXYWH(50, 50, 100, 100), paint);
  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/AlphaThresholdZero"));
}

TGFX_TEST(FilterTest, BlendImageFilter) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(image != nullptr);
  auto imageWidth = static_cast<float>(image->width());
  auto imageHeight = static_cast<float>(image->height());
  auto padding = 30.f;
  auto surfaceWidth = static_cast<int>(imageWidth * 2.f + padding * 3.f);
  auto surfaceHeight = static_cast<int>(imageHeight * 2.f + padding * 3.f);
  auto surface = Surface::Make(context, surfaceWidth, surfaceHeight);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::FromRGBA(217, 217, 217));

  // Top-left: SrcOver blend with a color shader.
  canvas->save();
  canvas->concat(Matrix::MakeTrans(padding, padding));
  auto colorShader = Shader::MakeColorShader(Color{1.0f, 0.0f, 0.0f, 0.5f});
  auto filter = ImageFilter::Blend(BlendMode::SrcOver, colorShader);
  Paint paint = {};
  paint.setImageFilter(filter);
  canvas->drawImage(image, &paint);
  canvas->restore();

  // Top-right: SrcOver blend with a noise shader.
  canvas->save();
  canvas->concat(Matrix::MakeTrans(imageWidth + padding * 2.f, padding));
  auto noiseShader = Shader::MakeFractalNoise(0.05f, 0.05f, 3, 42);
  filter = ImageFilter::Blend(BlendMode::SrcOver, noiseShader);
  paint.setImageFilter(filter);
  canvas->drawImage(image, &paint);
  canvas->restore();

  // Bottom-left: SrcIn blend with a gradient shader (clips to source alpha).
  canvas->save();
  canvas->concat(Matrix::MakeTrans(padding, imageHeight + padding * 2.f));
  auto gradientShader = Shader::MakeLinearGradient(
      Point::Make(0, 0), Point::Make(imageWidth, imageHeight),
      {Color{0.0f, 0.0f, 1.0f, 1.0f}, Color{0.0f, 1.0f, 0.0f, 1.0f}}, {});
  filter = ImageFilter::Blend(BlendMode::SrcIn, gradientShader);
  paint.setImageFilter(filter);
  canvas->drawImage(image, &paint);
  canvas->restore();

  // Bottom-right: Multiply blend with a color shader.
  canvas->save();
  canvas->concat(Matrix::MakeTrans(imageWidth + padding * 2.f, imageHeight + padding * 2.f));
  auto whiteShader = Shader::MakeColorShader(Color{1.0f, 1.0f, 0.0f, 0.8f});
  filter = ImageFilter::Blend(BlendMode::Multiply, whiteShader);
  paint.setImageFilter(filter);
  canvas->drawImage(image, &paint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/BlendImageFilter"));
}

TGFX_TEST(FilterTest, BlendImageFilterClipToSource) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(image != nullptr);
  auto imageWidth = static_cast<float>(image->width());
  auto imageHeight = static_cast<float>(image->height());
  auto padding = 30.f;
  auto surfaceWidth = static_cast<int>(imageWidth * 2.f + padding * 3.f);
  auto surfaceHeight = static_cast<int>(imageHeight + padding * 2.f);
  auto surface = Surface::Make(context, surfaceWidth, surfaceHeight);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::FromRGBA(217, 217, 217));

  // Binarized noise: luminanceToAlpha -> AlphaThreshold(0.5) -> fill with semi-transparent black
  // (0.25 alpha). Reproduces the SVG filter: feTurbulence -> luminanceToAlpha -> discrete threshold
  // -> feComposite(in, shape) -> feFlood(rgba(0,0,0,0.25)) -> feComposite(in) -> feMerge(shape).
  // ColorFilter::Matrix correctly handles the premultiplied noise output, producing a clean
  // luminance value in alpha.
  constexpr std::array<float, 20> luminanceToAlpha = {
      0.0f,    0.0f,    0.0f,    0.0f, 0.0f,  //
      0.0f,    0.0f,    0.0f,    0.0f, 0.0f,  //
      0.0f,    0.0f,    0.0f,    0.0f, 0.0f,  //
      0.2126f, 0.7152f, 0.0722f, 0.0f, 0.0f,
  };
  auto binarize = ColorFilter::Compose(ColorFilter::Matrix(luminanceToAlpha),
                                       ColorFilter::AlphaThreshold(0.5f));
  binarize = ColorFilter::Compose(
      binarize, ColorFilter::Blend(Color{0.0f, 0.0f, 0.0f, 0.25f}, BlendMode::SrcIn));
  auto noiseShader =
      Shader::MakeFractalNoise(0.25f, 0.25f, 3, 6903)->makeWithColorFilter(std::move(binarize));

  // Left: plain Blend with binarized noise, shader extends beyond source bounds.
  canvas->save();
  canvas->concat(Matrix::MakeTrans(padding, padding));
  auto filter = ImageFilter::Blend(BlendMode::SrcOver, noiseShader);
  Paint paint = {};
  paint.setImageFilter(filter);
  canvas->drawImage(image, &paint);
  canvas->restore();

  // Right: simulate clipToSource by composing Blend(noise) with Blend(DstIn, imageShader),
  // clipping the result to the source content area.
  canvas->save();
  canvas->concat(Matrix::MakeTrans(imageWidth + padding * 2.f, padding));
  auto blendFilter = ImageFilter::Blend(BlendMode::SrcOver, noiseShader);
  auto imageShader = Shader::MakeImageShader(image);
  auto clipFilter = ImageFilter::Blend(BlendMode::DstIn, imageShader);
  filter = ImageFilter::Compose(blendFilter, clipFilter);
  paint.setImageFilter(filter);
  canvas->drawImage(image, &paint);
  canvas->restore();

  EXPECT_TRUE(Baseline::Compare(surface, "FilterTest/BlendImageFilterClipToSource"));
}

TGFX_TEST(FilterTest, BlendImageFilterNullShader) {
  auto filter = ImageFilter::Blend(BlendMode::SrcOver, nullptr);
  EXPECT_EQ(filter, nullptr);
}

TGFX_TEST(FilterTest, BlendImageFilterVariousModes) {
  // Valid shader but caller passes a range of blend modes. All combinations must produce a
  // non-null filter; the DstIsRequired short-circuit only takes effect at FP generation time when
  // the source image is absent, which the rendering tests above already exercise.
  auto shader = Shader::MakeColorShader(Color{0.0f, 0.0f, 0.0f, 0.5f});
  ASSERT_TRUE(shader != nullptr);
  const BlendMode modes[] = {BlendMode::Src,     BlendMode::SrcOver, BlendMode::SrcOut,
                             BlendMode::DstIn,   BlendMode::DstOut,  BlendMode::Modulate,
                             BlendMode::Multiply};
  for (auto mode : modes) {
    EXPECT_NE(ImageFilter::Blend(mode, shader), nullptr);
  }
}

}  // namespace tgfx
