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
#include <cmath>
#include <cstdlib>
#include <memory>
#include <vector>
#include "CornerPinEffect.h"
#include "core/filters/BlendImageFilter.h"
#include "core/filters/ColorImageFilter.h"
#include "core/filters/DropShadowImageFilter.h"
#include "core/filters/GaussianBlurImageFilter.h"
#include "core/filters/InnerShadowImageFilter.h"
#include "core/images/FilterImage.h"
#include "core/images/TextureImage.h"
#include "core/shaders/ColorFilterShader.h"
#include "core/shaders/GradientShader.h"
#include "core/shaders/ImageShader.h"
#include "core/utils/MathExtra.h"
#include "gpu/AAType.h"
#include "gpu/DrawingManager.h"
#include "gpu/ProxyProvider.h"
#include "gpu/RectsVertexProvider.h"
#include "gpu/ShaderCaps.h"
#include "gpu/TPArgs.h"
#include "gpu/ops/RectDrawOp.h"
#include "gpu/ops/ShapeDrawOp.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/proxies/TextureProxy.h"
#include "gpu/tasks/OpsRenderTask.h"
#include "gtest/gtest.h"
#include "tgfx/core/Bitmap.h"
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/BytesKey.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/EncodedFormat.h"
#include "tgfx/core/GradientType.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/ImageProvider.h"
#include "tgfx/core/MaskFilter.h"
#include "tgfx/core/Mesh.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Pixmap.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/RenderFlags.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Size.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/TileMode.h"
#include "tgfx/core/YUVData.h"
#include "tgfx/layers/filters/NoiseFilter.h"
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

TGFX_TEST(FilterTest, BlendColorFilters) {
  auto dst = ColorFilter::Blend(Color::Red(), BlendMode::SrcIn);
  auto src = ColorFilter::Blend(Color::Blue(), BlendMode::SrcIn);
  EXPECT_EQ(ColorFilter::Blend(BlendMode::Src, nullptr, src), src);
  EXPECT_EQ(ColorFilter::Blend(BlendMode::Dst, dst, nullptr), dst);
  EXPECT_EQ(ColorFilter::Blend(BlendMode::SrcOver, dst, nullptr), nullptr);
  EXPECT_EQ(ColorFilter::Blend(BlendMode::SrcOver, nullptr, src), nullptr);
  auto clear = ColorFilter::Blend(BlendMode::Clear, nullptr, nullptr);
  ASSERT_NE(clear, nullptr);
  auto blend = ColorFilter::Blend(BlendMode::SrcOver, dst, src);
  ASSERT_NE(blend, nullptr);
  EXPECT_FALSE(blend->asColorMode(nullptr, nullptr));
  EXPECT_FALSE(blend->isAlphaUnchanged());

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 3, 1);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());
  Paint paint;
  paint.setColor(Color::FromRGBA(0, 0, 0, 128));
  paint.setColorFilter(blend);
  canvas->drawRect(Rect::MakeWH(1, 1), paint);
  paint.setColorFilter(ColorFilter::Blend(BlendMode::SrcOver, src, dst));
  canvas->drawRect(Rect::MakeXYWH(1, 0, 1, 1), paint);
  paint.setColorFilter(ColorFilter::Blend(BlendMode::DstIn, dst, src));
  canvas->drawRect(Rect::MakeXYWH(2, 0, 1, 1), paint);
  auto info = ImageInfo::Make(3, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  uint8_t pixels[12] = {};
  ASSERT_TRUE(surface->readPixels(info, pixels));
  const uint8_t expected[] = {64, 0, 128, 192, 128, 0, 64, 192, 64, 0, 0, 64};
  for (size_t i = 0; i < sizeof(expected); ++i) {
    EXPECT_NEAR(pixels[i], expected[i], 1) << i;
  }
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
TGFX_TEST(FilterTest, BlendColorFilterProperties) {
  auto dst = ColorFilter::AlphaThreshold(0.25f);
  auto src = ColorFilter::AlphaThreshold(0.75f);
  auto band = ColorFilter::Blend(BlendMode::DstOut, dst, src);
  auto copy = ColorFilter::Blend(BlendMode::DstOut, ColorFilter::AlphaThreshold(0.25f),
                                 ColorFilter::AlphaThreshold(0.75f));
  auto swapped = ColorFilter::Blend(BlendMode::DstOut, src, dst);
  auto other = ColorFilter::Blend(BlendMode::DstIn, dst, src);
  EXPECT_TRUE(band->isEqual(copy.get()));
  EXPECT_FALSE(band->isEqual(swapped.get()));
  EXPECT_FALSE(band->isEqual(other.get()));
  EXPECT_FALSE(band->affectsTransparentBlack());
  auto solid = ColorFilter::Blend(Color::Black(), BlendMode::Src);
  EXPECT_TRUE(ColorFilter::Blend(BlendMode::DstOut, solid, src)->affectsTransparentBlack());
  EXPECT_FALSE(ColorFilter::Blend(BlendMode::DstIn, solid, src)->affectsTransparentBlack());
  EXPECT_FALSE(ColorFilter::Blend(BlendMode::DstOut, dst, solid)->affectsTransparentBlack());
  auto tint = ColorFilter::Blend(Color::Red(), BlendMode::SrcATop);
  EXPECT_TRUE(ColorFilter::Blend(BlendMode::SrcATop, tint, src)->isAlphaUnchanged());
  EXPECT_TRUE(ColorFilter::Blend(BlendMode::DstATop, dst, tint)->isAlphaUnchanged());
}

TGFX_TEST(FilterTest, ColorFilterShaderCoverageKey) {
  auto input = Shader::MakeColorShader(Color::FromRGBA(0, 0, 0, 128));
  auto solid = ColorFilter::Blend(Color::Red(), BlendMode::Src);
  auto clipped = input->makeWithColorFilter(solid);
  auto direct = ColorFilterShader::Make(input, solid, ColorFilterShader::AlphaMode::FilterDirectly);
  auto shift = Matrix::MakeTrans(3, 4);
  clipped = clipped->makeWithMatrix(shift);
  direct = direct->makeWithMatrix(shift);
  ASSERT_NE(clipped, nullptr);
  ASSERT_NE(direct, nullptr);
  EXPECT_FALSE(clipped->isEqual(direct.get()));
  BytesKey clippedKey(16);
  BytesKey directKey(16);
  ASSERT_TRUE(clipped->writeKey(&clippedKey));
  ASSERT_TRUE(direct->writeKey(&directKey));
  EXPECT_FALSE(clippedKey == directKey);
}
#endif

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
// Keeps channels low enough for repeated PlusLighter layers to remain distinguishable.
std::shared_ptr<Image> MakeBudgetSource(Context* context) {
  auto surface = Surface::Make(context, 160, 160);
  if (surface == nullptr) {
    return nullptr;
  }
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::FromRGBA(20, 30, 40, 255));
  Paint paint = {};
  paint.setColor(Color::FromRGBA(40, 20, 30, 255));
  canvas->drawRect(Rect::MakeXYWH(10, 12, 60, 44), paint);
  paint.setColor(Color::FromRGBA(5, 35, 15, 255));
  canvas->drawRect(Rect::MakeXYWH(70, 30, 48, 90), paint);
  paint.setColor(Color::Black());
  for (int i = 0; i < 8; ++i) {
    canvas->drawRect(Rect::MakeXYWH(14, 70 + i * 6, 40, 2), paint);
  }
  return surface->makeImageSnapshot();
}

std::shared_ptr<Image> MakeSolidImage(Context* context, int width, int height, Color color) {
  auto surface = Surface::Make(context, width, height);
  if (surface == nullptr) {
    return nullptr;
  }
  surface->getCanvas()->clear(color);
  return surface->makeImageSnapshot();
}

std::shared_ptr<Image> MakeSolidImage(Context* context, Color color) {
  return MakeSolidImage(context, 1, 1, color);
}

struct TestYUVImage {
  std::array<std::vector<uint8_t>, 3> planes = {};
  std::shared_ptr<YUVData> yuvData = nullptr;
  std::shared_ptr<Image> image = nullptr;
};

std::shared_ptr<TestYUVImage> MakeTestYUVImage(int width, int height, bool i420, uint8_t yValue,
                                               uint8_t uValue, uint8_t vValue) {
  auto holder = std::make_shared<TestYUVImage>();
  const auto pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
  holder->planes[0].assign(pixelCount, yValue);
  size_t planeCount = YUVData::I420_PLANE_COUNT;
  if (i420) {
    holder->planes[1].assign(pixelCount / 4, uValue);
    holder->planes[2].assign(pixelCount / 4, vValue);
  } else {
    holder->planes[1].resize(pixelCount / 2);
    for (size_t i = 0; i < holder->planes[1].size(); i += 2) {
      holder->planes[1][i] = uValue;
      holder->planes[1][i + 1] = vValue;
    }
    planeCount = YUVData::NV12_PLANE_COUNT;
  }
  const void* addresses[3] = {holder->planes[0].data(), holder->planes[1].data(),
                              i420 ? holder->planes[2].data() : nullptr};
  const size_t rowBytes[3] = {static_cast<size_t>(width),
                              static_cast<size_t>(width) / (i420 ? 2U : 1U),
                              i420 ? static_cast<size_t>(width) / 2U : 0U};
  holder->yuvData = YUVData::MakeFrom(width, height, addresses, rowBytes, planeCount);
  holder->image = i420 ? Image::MakeI420(holder->yuvData) : Image::MakeNV12(holder->yuvData);
  return holder;
}

class TestFilterBase : public ImageFilter {
 protected:
  Type type() const override {
    return Type::Color;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection) const override {
    return rect;
  }
};

class TestShaderImageFilter : public TestFilterBase {
 public:
  explicit TestShaderImageFilter(std::shared_ptr<Shader> shader) : shader(std::move(shader)) {
  }

  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image>, const FPArgs& args,
                                                      const SamplingOptions&, SrcRectConstraint,
                                                      const Matrix* uvMatrix) const override {
    return FragmentProcessor::Make(shader, args, uvMatrix);
  }

 private:
  std::shared_ptr<Shader> shader = nullptr;
};

class CountingFanoutFilter : public TestFilterBase {
 public:
  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image> source,
                                                      const FPArgs& args,
                                                      const SamplingOptions& sampling,
                                                      SrcRectConstraint constraint,
                                                      const Matrix* uvMatrix) const override {
    auto first = FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
    auto second = FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
    if (first == nullptr || second == nullptr) {
      return nullptr;
    }
    return FragmentProcessor::Compose(args.context->drawingAllocator(), std::move(first),
                                      std::move(second));
  }
};

std::vector<uint8_t> FlushAndReadPixels(Context* context, Surface* surface) {
  if (surface == nullptr || !context->flushAndSubmit(true)) {
    return {};
  }
  const auto width = surface->width();
  const auto height = surface->height();
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  if (!surface->readPixels(info, pixels.data())) {
    pixels.clear();
  }
  return pixels;
}

std::vector<uint8_t> RenderImagePixels(Context* context, const std::shared_ptr<Image>& image,
                                       int width, int height) {
  auto surface = Surface::Make(context, width, height);
  if (surface == nullptr || image == nullptr) {
    return {};
  }
  surface->getCanvas()->clear();
  surface->getCanvas()->drawImage(image);
  return FlushAndReadPixels(context, surface.get());
}

std::vector<uint8_t> AddColorLevels(const std::vector<uint8_t>& pixels, int red, int green,
                                    int blue) {
  auto expected = pixels;
  for (size_t i = 0; i + 3 < expected.size(); i += 4) {
    expected[i] = static_cast<uint8_t>(std::min(255, static_cast<int>(expected[i]) + red));
    expected[i + 1] =
        static_cast<uint8_t>(std::min(255, static_cast<int>(expected[i + 1]) + green));
    expected[i + 2] = static_cast<uint8_t>(std::min(255, static_cast<int>(expected[i + 2]) + blue));
  }
  return expected;
}

size_t CountVisiblePixels(const std::vector<uint8_t>& pixels) {
  size_t count = 0;
  for (size_t offset = 3; offset < pixels.size(); offset += 4) {
    if (pixels[offset] != 0) {
      ++count;
    }
  }
  return count;
}

int MaxPixelDifference(const std::vector<uint8_t>& first, const std::vector<uint8_t>& second) {
  if (first.size() != second.size() || first.empty()) {
    return 255;
  }
  int maximum = 0;
  for (size_t i = 0; i < first.size(); ++i) {
    maximum = std::max(maximum, std::abs(static_cast<int>(first[i]) - static_cast<int>(second[i])));
  }
  return maximum;
}

std::shared_ptr<Shader> MakeBudgetTestShader(Context* context, const std::shared_ptr<Image>& image,
                                             int samplerCount = -1) {
  auto imageShader = Shader::MakeImageShader(image);
  auto transparentImage = MakeSolidImage(context, Color::Transparent());
  auto transparentShader = Shader::MakeImageShader(transparentImage);
  if (imageShader == nullptr || transparentShader == nullptr) {
    return nullptr;
  }
  // Each transparent ImageShader adds one sampler while SrcOver leaves the color untouched.
  auto shader = imageShader;
  const int maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  const int count = samplerCount > 0 ? samplerCount : std::max(1, maxSamplers - 1);
  for (int i = 1; i < count; ++i) {
    shader = Shader::MakeBlend(BlendMode::SrcOver, std::move(shader), transparentShader);
    if (shader == nullptr) {
      return nullptr;
    }
  }
  return shader;
}

std::shared_ptr<Image> MakeBudgetImage(Context* context, const std::shared_ptr<Image>& source,
                                       int samplerCount = -1) {
  auto shader = MakeBudgetTestShader(context, source, samplerCount);
  if (shader == nullptr) {
    return nullptr;
  }
  return source->makeWithFilter(std::make_shared<TestShaderImageFilter>(std::move(shader)));
}

PlacementPtr<FragmentProcessor> MakeTestImageFP(Context* context,
                                                const std::shared_ptr<Image>& image, int w, int h,
                                                FilterMode filter = FilterMode::Nearest,
                                                const Matrix* uvMatrix = nullptr) {
  return FragmentProcessor::Make(
      image, FPArgs(context, 0, Rect::MakeWH(static_cast<float>(w), static_cast<float>(h)), 1.0f),
      SamplingOptions(filter, MipmapMode::None), SrcRectConstraint::Fast, uvMatrix);
}

std::shared_ptr<Image> MakePlusLighterChain(Context* context, const std::shared_ptr<Image>& base,
                                            Color overlayColor, int layers) {
  auto overlayImage = MakeSolidImage(context, overlayColor);
  auto overlayShader =
      Shader::MakeImageShader(overlayImage, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  std::vector<std::shared_ptr<ImageFilter>> filters;
  for (int i = 0; i < layers; ++i) {
    filters.push_back(ImageFilter::Blend(BlendMode::PlusLighter, overlayShader));
  }
  return base->makeWithFilter(ImageFilter::Compose(std::move(filters)));
}

PlacementPtr<DrawOp> MakeColorSlotsBudgetDrawOp(
    Context* context, std::vector<PlacementPtr<FragmentProcessor>>&& slots, int width, int height) {
  auto* allocator = context->drawingAllocator();
  auto provider = RectsVertexProvider::MakeFrom(
      allocator, Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)), AAType::None);
  auto op = RectDrawOp::Make(context, std::move(provider), RenderFlags::DisableAsyncTask);
  for (auto& fp : slots) {
    op->addColorFP(std::move(fp));
  }
  op->setBlendMode(BlendMode::Src);
  return op;
}

PlacementPtr<DrawOp> MakeRectBudgetDrawOp(Context* context, PlacementPtr<FragmentProcessor> fp,
                                          int width, int height) {
  std::vector<PlacementPtr<FragmentProcessor>> slots;
  slots.push_back(std::move(fp));
  return MakeColorSlotsBudgetDrawOp(context, std::move(slots), width, height);
}

bool CheckBudget(Context* context, DrawOp* op, size_t limit, size_t* bakedOut = nullptr) {
  const auto before = context->drawingManager()->pendingRenderTaskCount();
  const bool ok = context->drawingManager()->resolveSamplerBudget(op, 0, limit);
  if (bakedOut != nullptr) {
    *bakedOut = context->drawingManager()->pendingRenderTaskCount() - before;
  }
  return ok;
}

std::shared_ptr<Shader> MakeImageShaderForMode(const std::shared_ptr<Image>& image, FilterMode mode,
                                               TileMode tileMode = TileMode::Clamp) {
  return Shader::MakeImageShader(image, tileMode, tileMode,
                                 SamplingOptions(mode, MipmapMode::None));
}

Paint MakePaintForImageShader(const std::shared_ptr<Image>& image, FilterMode mode,
                              TileMode tileMode = TileMode::Clamp) {
  Paint paint;
  paint.setColor(Color::White());
  paint.setAntiAlias(false);
  paint.setShader(MakeImageShaderForMode(image, mode, tileMode));
  return paint;
}

PlacementPtr<DrawOp> MakePairBudgetDrawOp(Context* context, PlacementPtr<FragmentProcessor> first,
                                          PlacementPtr<FragmentProcessor> second, int size) {
  std::vector<PlacementPtr<FragmentProcessor>> slots;
  slots.push_back(std::move(first));
  slots.push_back(std::move(second));
  return MakeColorSlotsBudgetDrawOp(context, std::move(slots), size, size);
}

std::vector<uint8_t> ReadRenderTarget(Context* context,
                                      const std::shared_ptr<RenderTargetProxy>& rt) {
  context->flushAndSubmit(true);
  auto texture = TextureImage::Wrap(rt->asTextureProxy(), nullptr);
  if (texture == nullptr) {
    return {};
  }
  auto surface = Surface::Make(context, rt->width(), rt->height());
  surface->getCanvas()->clear(Color::FromRGBA(0, 255, 255, 255));
  surface->getCanvas()->drawImage(texture, 0, 0,
                                  SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  return FlushAndReadPixels(context, surface.get());
}

std::vector<uint8_t> RenderDrawOpPixels(Context* context, PlacementPtr<DrawOp> op, int width,
                                        int height) {
  auto rt = RenderTargetProxy::Make(context, width, height, false, 1, false, ImageOrigin::TopLeft,
                                    BackingFit::Exact);
  if (rt == nullptr || op == nullptr) {
    return {};
  }
  {
    auto* allocator = context->drawingAllocator();
    auto drawOps = allocator->makeArray<DrawOp>(&op, 1);
    context->drawingManager()->addOpsRenderTask(rt, std::move(drawOps), PMColor{0, 0, 0, 0});
  }
  op = nullptr;
  return ReadRenderTarget(context, rt);
}

std::vector<uint8_t> DrawRectWithPaintRGBA(Context* context, const Rect& drawRect,
                                           const Paint& paint, int width, int height) {
  auto surface = Surface::Make(context, width, height);
  if (surface == nullptr) {
    return {};
  }
  surface->getCanvas()->clear(Color::Transparent());
  surface->getCanvas()->drawRect(drawRect, paint);
  return FlushAndReadPixels(context, surface.get());
}

std::vector<uint8_t> DrawImageWithPaintRGBA(Context* context, const std::shared_ptr<Image>& image,
                                            const Paint& paint, int width, int height) {
  auto surface = Surface::Make(context, width, height);
  if (surface == nullptr) {
    return {};
  }
  surface->getCanvas()->clear(Color::Transparent());
  surface->getCanvas()->drawImage(image, 0.0f, 0.0f,
                                  SamplingOptions(FilterMode::Nearest, MipmapMode::None), &paint);
  return FlushAndReadPixels(context, surface.get());
}

void ExpectSolidRGBA(const std::vector<uint8_t>& pixels, size_t expectedSize, uint8_t r, uint8_t g,
                     uint8_t b, uint8_t a) {
  ASSERT_EQ(pixels.size(), expectedSize);
  for (size_t i = 0; i < pixels.size(); i += 4) {
    EXPECT_EQ(pixels[i], r);
    EXPECT_EQ(pixels[i + 1], g);
    EXPECT_EQ(pixels[i + 2], b);
    EXPECT_EQ(pixels[i + 3], a);
  }
}

std::vector<uint8_t> RenderImageWithBudgetCheck(Context* context,
                                                const std::shared_ptr<Image>& image, size_t limit,
                                                size_t* bakedTasksOut) {
  auto op = MakeRectBudgetDrawOp(context, MakeTestImageFP(context, image, 32, 32), 32, 32);
  if (op == nullptr || !CheckBudget(context, op.get(), limit, bakedTasksOut)) {
    return {};
  }
  return RenderDrawOpPixels(context, std::move(op), 32, 32);
}

std::shared_ptr<GPUShapeProxy> MakeTestShapeProxy(Context* context,
                                                  const std::shared_ptr<Shape>& shape, float size) {
  return context->proxyProvider()->createGPUShapeProxy(shape, AAType::Coverage,
                                                       Rect::MakeWH(size, size), 0);
}

class FixedImageProvider : public ImageProvider {
 public:
  FixedImageProvider(int width, int height, std::shared_ptr<Image> image)
      : width_(width), height_(height), image_(std::move(image)) {
  }

  int width() const override {
    return width_;
  }

  int height() const override {
    return height_;
  }

  std::shared_ptr<Image> getImage(float) const override {
    return image_;
  }

 private:
  int width_ = 0;
  int height_ = 0;
  std::shared_ptr<Image> image_ = nullptr;
};

class CustomPlaneGenerator : public ImageGenerator {
 public:
  explicit CustomPlaneGenerator(std::shared_ptr<TestYUVImage> fixture)
      : ImageGenerator(fixture->image->width(), fixture->image->height()),
        fixture_(std::move(fixture)) {
  }

  bool isAlphaOnly() const override {
    return false;
  }

  size_t planeCount() const override {
    return fixture_->yuvData->planeCount();
  }

 protected:
  std::shared_ptr<ImageBuffer> onMakeBuffer(bool) const override {
    const bool i420 = fixture_->yuvData->planeCount() == YUVData::I420_PLANE_COUNT;
    return i420 ? ImageBuffer::MakeI420(fixture_->yuvData)
                : ImageBuffer::MakeNV12(fixture_->yuvData);
  }

 private:
  std::shared_ptr<TestYUVImage> fixture_ = nullptr;
};

std::shared_ptr<Image> MakeEncodedTestImage(Context* context, EncodedFormat format) {
  auto surface = Surface::Make(context, 16, 16);
  if (surface == nullptr) {
    return nullptr;
  }
  surface->getCanvas()->clear(Color::FromRGBA(30, 120, 200, 255));
  context->flushAndSubmit(true);
  Bitmap bitmap(16, 16, false, false);
  {
    Pixmap pixmap(bitmap);
    if (!surface->readPixels(pixmap.info(), pixmap.writablePixels())) {
      return nullptr;
    }
  }
  auto encoded = bitmap.encode(format, 90);
  return Image::MakeFromEncoded(encoded);
}

void CheckInitialSamplerCount(Context* context, const std::shared_ptr<Image>& image,
                              size_t expected) {
  {
    auto fp = MakeTestImageFP(context, image, 16, 16);
    ASSERT_NE(fp, nullptr);
    EXPECT_EQ(fp->estimatedTotalTextureSamplers(), expected);
  }
  auto textureImage = image->makeTextureImage(context);
  ASSERT_NE(textureImage, nullptr);
  ASSERT_TRUE(context->flushAndSubmit(true));
  {
    auto fp = MakeTestImageFP(context, textureImage, 16, 16);
    ASSERT_NE(fp, nullptr);
    EXPECT_EQ(fp->estimatedTotalTextureSamplers(), expected);
    EXPECT_EQ(fp->numTextureSamplers(), expected);
  }
  const auto pixels = RenderImagePixels(context, textureImage, 16, 16);
  ASSERT_EQ(pixels.size(), static_cast<size_t>(16 * 16 * 4));
  EXPECT_EQ(CountVisiblePixels(pixels), static_cast<size_t>(16 * 16));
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

TGFX_TEST(FilterTest, FilterImageInputColorMatchesTexture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  std::array<float, 20> doubleAlpha = {
      1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f,
  };
  auto matrixFilter = ImageFilter::ColorFilter(ColorFilter::Matrix(doubleAlpha));
  auto filteredBlue = MakeSolidImage(context, 16, 16, Color::FromRGBA(0, 0, 255, 255))
                          ->makeWithFilter(matrixFilter);

  std::vector<uint8_t> alphaBytes(16 * 16, 128);
  auto alphaInfo = ImageInfo::Make(16, 16, ColorType::ALPHA_8, AlphaType::Premultiplied);
  auto alphaImage =
      Image::MakeFrom(alphaInfo, Data::MakeWithCopy(alphaBytes.data(), alphaBytes.size()));
  ASSERT_NE(alphaImage, nullptr);
  auto filteredAlpha = alphaImage->makeWithFilter(matrixFilter);

  struct Case {
    std::shared_ptr<Image> image;
    Color paintColor;
    float alpha;
    size_t channel;
    int expected;
  };
  const Case cases[] = {
      {filteredBlue, Color::White(), 0.5f, 2U, 128},
      {filteredAlpha, Color::FromRGBA(255, 0, 0, 255), 0.75f, 0U, 191},
  };
  for (const auto& c : cases) {
    ASSERT_NE(c.image, nullptr);
    auto textureImage = c.image->makeTextureImage(context);
    ASSERT_NE(textureImage, nullptr);
    Paint paint;
    paint.setColor(c.paintColor);
    paint.setAlpha(c.alpha);
    auto direct = DrawImageWithPaintRGBA(context, c.image, paint, 16, 16);
    auto baked = DrawImageWithPaintRGBA(context, textureImage, paint, 16, 16);
    ASSERT_EQ(direct.size(), static_cast<size_t>(16 * 16 * 4));
    ASSERT_EQ(baked.size(), direct.size());
    EXPECT_LE(MaxPixelDifference(direct, baked), 1);
    const auto center = static_cast<size_t>((8 * 16 + 8) * 4);
    EXPECT_NEAR(static_cast<int>(direct[center + c.channel]), c.expected, 2);
    EXPECT_NEAR(static_cast<int>(direct[center + 3]), c.expected, 2);
  }
}

TGFX_TEST(FilterTest, FragmentProcessorCompositionBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (maxSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }
  auto source = MakeBudgetSource(context);
  const auto samplerLimit = std::min<size_t>(maxSamplers, 8U);
  const int layers = static_cast<int>(samplerLimit) + 4;
  auto filtered = MakePlusLighterChain(context, source, Color::FromRGBA(2, 4, 6, 255), layers);
  ASSERT_NE(filtered, nullptr);

  auto op = MakeRectBudgetDrawOp(
      context, MakeTestImageFP(context, filtered, 64, 64, FilterMode::Linear), 64, 64);
  ASSERT_NE(op, nullptr);
  size_t baked = 0;
  ASSERT_TRUE(CheckBudget(context, op.get(), samplerLimit, &baked));
  EXPECT_EQ(baked, 1U);
  auto pixels = RenderDrawOpPixels(context, std::move(op), 64, 64);
  auto expected = AddColorLevels(RenderImagePixels(context, source, 64, 64), layers * 2, layers * 4,
                                 layers * 6);
  ASSERT_EQ(pixels.size(), expected.size());
  EXPECT_GT(expected.size(), 0U);
  EXPECT_LE(MaxPixelDifference(pixels, expected), 2);

  auto smallOp = MakeRectBudgetDrawOp(context, MakeTestImageFP(context, source, 32, 32), 32, 32);
  baked = 0;
  EXPECT_TRUE(CheckBudget(context, smallOp.get(), samplerLimit, &baked));
  EXPECT_EQ(baked, 0U);
}

TGFX_TEST(FilterTest, FragmentProcessorFillRTBudgetEntry) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto deviceLimit = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (deviceLimit < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  auto base = MakeSolidImage(context, 32, 32, Color::FromRGBA(10, 20, 30, 255));
  const size_t layers = deviceLimit + 6;
  auto filtered =
      MakePlusLighterChain(context, base, Color::FromRGBA(2, 3, 4, 255), static_cast<int>(layers));
  ASSERT_NE(filtered, nullptr);
  auto fp = MakeTestImageFP(context, filtered, 32, 32);
  ASSERT_NE(fp, nullptr);
  auto target = RenderTargetProxy::Make(context, 32, 32, false, 1, false, ImageOrigin::TopLeft,
                                        BackingFit::Exact);
  const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
  ASSERT_TRUE(context->drawingManager()->fillRTWithFP(target, std::move(fp), 0));
  EXPECT_GT(context->drawingManager()->pendingRenderTaskCount(), tasksBefore + 1U);

  auto pixels = ReadRenderTarget(context, target);
  ASSERT_EQ(pixels.size(), static_cast<size_t>(32 * 32 * 4));
  const int expectedR = 10 + static_cast<int>(layers) * 2;
  const int expectedG = 20 + static_cast<int>(layers) * 3;
  const int expectedB = 30 + static_cast<int>(layers) * 4;
  for (size_t i = 0; i < pixels.size(); i += 4) {
    EXPECT_NEAR(static_cast<int>(pixels[i]), expectedR, 2);
    EXPECT_NEAR(static_cast<int>(pixels[i + 1]), expectedG, 2);
    EXPECT_NEAR(static_cast<int>(pixels[i + 2]), expectedB, 2);
    EXPECT_EQ(pixels[i + 3], 255U);
  }
}

TGFX_TEST(FilterTest, FragmentProcessorBlurBudgetFailure) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const int deviceLimit = context->shaderCaps()->maxFragmentSamplers;
  if (deviceLimit < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  auto white = MakeSolidImage(context, 160, 160, Color::White());
  auto blur = ImageFilter::Blur(1.0f, 1.0f);
  ASSERT_NE(white, nullptr);
  ASSERT_NE(blur, nullptr);

  struct Case {
    int shaderSamplers;
    bool expectFP;
  };
  const Case cases[] = {{deviceLimit + 2, false}, {2, true}};
  for (const auto& c : cases) {
    SCOPED_TRACE(c.shaderSamplers);
    auto shader = MakeBudgetTestShader(context, white, c.shaderSamplers);
    ASSERT_NE(shader, nullptr);
    auto blend = ImageFilter::Blend(BlendMode::Src, std::move(shader));
    ASSERT_NE(blend, nullptr);
    auto blended = white->makeWithFilter(std::move(blend));
    ASSERT_NE(blended, nullptr);
    auto filtered = blended->makeWithFilter(blur);
    ASSERT_NE(filtered, nullptr);

    const auto uv = Matrix::MakeTrans(32.0f, 32.0f);
    auto fp = MakeTestImageFP(context, filtered, 32, 32, FilterMode::Nearest, &uv);
    if (c.expectFP) {
      ASSERT_NE(fp, nullptr);
      auto op = MakeRectBudgetDrawOp(context, std::move(fp), 32, 32);
      auto pixels = RenderDrawOpPixels(context, std::move(op), 32, 32);
      ExpectSolidRGBA(pixels, static_cast<size_t>(32 * 32 * 4), 255, 255, 255, 255);
    } else {
      EXPECT_EQ(fp.get(), nullptr);
      ASSERT_TRUE(context->flushAndSubmit(true));
    }
  }
}

TGFX_TEST(FilterTest, FragmentProcessorCandidateSelection) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  if (context->shaderCaps()->maxFragmentSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  {
    SCOPED_TRACE("strict candidate skipped");
    auto base = MakeSolidImage(context, 32, 32, Color::FromRGBA(50, 100, 150, 255));
    SamplingArgs strictArgs(TileMode::Clamp, TileMode::Clamp,
                            SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                            SrcRectConstraint::Strict);
    strictArgs.sampleArea = Rect::MakeXYWH(0.0f, 0.0f, 32.0f, 32.0f);
    auto fpA = FragmentProcessor::Make(MakeBudgetImage(context, base, 7),
                                       FPArgs(context, 0, Rect::MakeWH(32, 32), 1.0f), strictArgs,
                                       nullptr);
    auto fpB = MakeTestImageFP(context, MakeBudgetImage(context, base, 6), 32, 32);
    ASSERT_NE(fpA, nullptr);
    ASSERT_NE(fpB, nullptr);
    auto op = MakePairBudgetDrawOp(context, std::move(fpA), std::move(fpB), 32);
    size_t baked = 0;
    ASSERT_TRUE(CheckBudget(context, op.get(), 8, &baked));
    EXPECT_EQ(op->fragmentSamplerCount(0U), 8U);
    EXPECT_EQ(baked, 1U);
    op = nullptr;
    ASSERT_TRUE(context->flushAndSubmit(true));
  }

  {
    SCOPED_TRACE("largest candidate first");
    auto source = MakeBlurSource(context);
    auto imageA = MakeBudgetImage(context, source, 8);
    auto imageB = MakeBudgetImage(context, source, 4);
    auto imageC = MakeBudgetImage(context, source, 3);
    std::vector<PlacementPtr<FragmentProcessor>> slots;
    for (const auto& img : {imageB, imageC, imageA}) {
      auto fp = MakeTestImageFP(context, img, 32, 32);
      ASSERT_NE(fp, nullptr);
      slots.push_back(std::move(fp));
    }
    auto op = MakeColorSlotsBudgetDrawOp(context, std::move(slots), 32, 32);
    size_t baked = 0;
    ASSERT_TRUE(CheckBudget(context, op.get(), 9, &baked));
    EXPECT_EQ(op->fragmentSamplerCount(0U), 8U);
    EXPECT_EQ(baked, 1U);
  }
}

TGFX_TEST(FilterTest, FragmentProcessorTextureSamplerBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  constexpr int Width = 16;
  constexpr int Height = 16;
  auto first = MakeTestYUVImage(Width, Height, true, 100, 180, 60);
  auto second = MakeTestYUVImage(Width, Height, true, 100, 60, 180);
  {
    auto processor = MakeTestImageFP(context, first->image, Width, Height);
    ASSERT_NE(processor, nullptr);
    EXPECT_EQ(processor->estimatedTotalTextureSamplers(), 3U);
  }
  ASSERT_TRUE(context->flushAndSubmit(true));
  auto firstPixels = RenderImagePixels(context, first->image, Width, Height);
  auto secondPixels = RenderImagePixels(context, second->image, Width, Height);
  ASSERT_EQ(firstPixels.size(), static_cast<size_t>(Width * Height * 4));
  ASSERT_EQ(secondPixels.size(), static_cast<size_t>(Width * Height * 4));
  EXPECT_GT(CountVisiblePixels(firstPixels), 0U);
  EXPECT_GT(MaxPixelDifference(firstPixels, secondPixels), 20);

  const EncodedFormat encodedFormats[] = {EncodedFormat::PNG, EncodedFormat::JPEG,
                                          EncodedFormat::WEBP};
  for (auto format : encodedFormats) {
    auto image = MakeEncodedTestImage(context, format);
    ASSERT_NE(image, nullptr);
    CheckInitialSamplerCount(context, image, 1U);
  }
  const auto nv12Holder = MakeTestYUVImage(16, 16, false, 100, 128, 128);
  const auto i420Holder = MakeTestYUVImage(16, 16, true, 100, 180, 60);
  for (const auto& entry : {std::make_pair(nv12Holder, 2U), std::make_pair(i420Holder, 3U)}) {
    auto gen = std::make_shared<CustomPlaneGenerator>(entry.first);
    CheckInitialSamplerCount(context, entry.first->image, entry.second);
    auto genImage = Image::MakeFrom(std::move(gen));
    ASSERT_NE(genImage, nullptr);
    CheckInitialSamplerCount(context, genImage, entry.second);
  }
}

TGFX_TEST(FilterTest, FragmentProcessorProviderVariantBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  if (context->shaderCaps()->maxFragmentSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  auto variant = MakeBudgetImage(
      context, MakeSolidImage(context, 32, 32, Color::FromRGBA(200, 50, 50, 255)), 6);
  auto providerImage = Image::MakeFrom(std::make_shared<FixedImageProvider>(16, 16, variant));
  ASSERT_NE(providerImage, nullptr);

  auto fp = MakeTestImageFP(context, providerImage, 16, 16);
  ASSERT_NE(fp, nullptr);
  const auto* info = fp->getImageSamplingInfo();
  ASSERT_NE(info, nullptr);
  EXPECT_EQ(info->imageSize.width, 32);
  EXPECT_EQ(info->imageSize.height, 32);
  ASSERT_TRUE(info->uvMatrix.has_value());
  const Point mapped = info->uvMatrix->mapXY(4.0f, 4.0f);
  EXPECT_NEAR(mapped.x, 8.0f, 0.01f);
  EXPECT_NEAR(mapped.y, 8.0f, 0.01f);

  auto second = MakeTestImageFP(context, providerImage, 16, 16);
  ASSERT_NE(second, nullptr);
  auto op = MakePairBudgetDrawOp(context, std::move(fp), std::move(second), 16);
  size_t baked = 0;
  ASSERT_TRUE(CheckBudget(context, op.get(), 8, &baked));
  EXPECT_EQ(baked, 1U);
  auto pixels = RenderDrawOpPixels(context, std::move(op), 16, 16);
  ExpectSolidRGBA(pixels, static_cast<size_t>(16 * 16 * 4), 200, 50, 50, 255);
}

TGFX_TEST(FilterTest, FragmentProcessorBudgetImageLifetime) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  if (context->shaderCaps()->maxFragmentSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  std::weak_ptr<Image> weakImage;
  PlacementPtr<DrawOp> op;
  {
    auto source = MakeSolidImage(context, 32, 32, Color::FromRGBA(200, 50, 50, 255));
    auto image = MakeBudgetImage(context, source, 6);
    ASSERT_NE(image, nullptr);
    weakImage = image;
    auto first = MakeTestImageFP(context, image, 32, 32);
    auto second = MakeTestImageFP(context, image, 32, 32);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    op = MakePairBudgetDrawOp(context, std::move(first), std::move(second), 32);
    ASSERT_NE(op, nullptr);
  }

  ASSERT_TRUE(weakImage.expired());
  size_t baked = 0;
  ASSERT_TRUE(CheckBudget(context, op.get(), 8, &baked));
  EXPECT_EQ(baked, 1U);
  EXPECT_TRUE(weakImage.expired());
  auto pixels = RenderDrawOpPixels(context, std::move(op), 32, 32);
  ExpectSolidRGBA(pixels, static_cast<size_t>(32 * 32 * 4), 200, 50, 50, 255);
}

TGFX_TEST(FilterTest, FragmentProcessorAsyncShapeReservation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  std::vector<std::shared_ptr<GPUShapeProxy>> proxies;
  for (float size : {200.0f, 50.0f}) {
    Path path;
    path.addRect(Rect::MakeWH(size, size));
    auto shape = Shape::MakeFrom(std::move(path));
    auto proxy = MakeTestShapeProxy(context, shape, size);
    ASSERT_NE(proxy, nullptr);
    {
      auto op = ShapeDrawOp::Make(proxy, PMColor::White(), Matrix::I(), AAType::Coverage);
      ASSERT_NE(op, nullptr);
      EXPECT_EQ(op->extraSamplerCount(), 1U);
    }
    proxies.push_back(std::move(proxy));
  }

  ASSERT_TRUE(context->flushAndSubmit(true));
  EXPECT_NE(proxies[0]->getTriangles(), nullptr);
  EXPECT_NE(proxies[0]->getTextureProxy(), nullptr);
  EXPECT_EQ(proxies[0]->extraSamplerCount(), 0U);
  EXPECT_EQ(proxies[1]->extraSamplerCount(), 1U);
}

TGFX_TEST(FilterTest, FragmentProcessorCoverageBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  if (maxSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  {
    SCOPED_TRACE("color and coverage share budget");
    auto source = MakeBudgetSource(context);
    auto shaderImage = MakeBudgetImage(context, source, maxSamplers - 1);
    auto maskImage = MakeBudgetImage(context, source, maxSamplers);
    auto paint = MakePaintForImageShader(shaderImage, FilterMode::Linear);
    paint.setMaskFilter(
        MaskFilter::MakeShader(MakeImageShaderForMode(maskImage, FilterMode::Linear)));
    auto actual = DrawRectWithPaintRGBA(context, Rect::MakeWH(64, 64), paint, 64, 64);
    auto expected = RenderImagePixels(context, source, 64, 64);
    ASSERT_EQ(actual.size(), static_cast<size_t>(64 * 64 * 4));
    ASSERT_EQ(expected.size(), actual.size());
    EXPECT_GT(CountVisiblePixels(actual), 0U);
    EXPECT_LE(MaxPixelDifference(actual, expected), 2);
  }

  {
    SCOPED_TRACE("single sampler image with Mono noise mask");
    auto whiteContent = MakeSolidImage(context, 32, 32, Color::White());
    auto noiseMask = MakeSolidImage(context, 32, 32, Color::White());
    for (int i = 0; i < 2; ++i) {
      auto nf = NoiseFilter::MakeMono(5.0f, 0.4f + static_cast<float>(i) * 0.1f,
                                      Color::FromRGBA(255, 0, 0, 128),
                                      42.0f + static_cast<float>(i), BlendMode::SrcOver);
      noiseMask = nf->filterImage(noiseMask, 1.0f, Rect::MakeWH(32, 32));
      ASSERT_NE(noiseMask, nullptr);
    }
    auto paint = MakePaintForImageShader(whiteContent, FilterMode::Nearest);
    paint.setMaskFilter(
        MaskFilter::MakeShader(MakeImageShaderForMode(noiseMask, FilterMode::Nearest)));
    auto pixels = DrawRectWithPaintRGBA(context, Rect::MakeWH(32, 32), paint, 32, 32);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(32 * 32 * 4));
    EXPECT_GT(CountVisiblePixels(pixels), 100U);
  }
}

TGFX_TEST(FilterTest, FragmentProcessorClampAndDecalWindow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto deviceLimit = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (deviceLimit < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }
  const size_t splitLimit = std::min<size_t>(8, deviceLimit - 1);
  const int layers = static_cast<int>(std::min<size_t>(12, deviceLimit - 1));

  auto surface = Surface::Make(context, 64, 64);
  surface->getCanvas()->clear(Color::FromRGBA(40, 80, 160, 255));
  Paint redPaint;
  redPaint.setColor(Color::FromRGBA(200, 30, 20, 255));
  surface->getCanvas()->drawRect(Rect::MakeXYWH(24, 0, 40, 64), redPaint);
  auto source = surface->makeImageSnapshot();
  auto filtered = MakePlusLighterChain(context, source, Color::FromRGBA(2, 4, 6, 255), layers);
  ASSERT_NE(filtered, nullptr);

  Matrix uv0 = Matrix::MakeTrans(10.0f, 4.0f);
  Matrix uvA = Matrix::MakeTrans(7.0f, 5.0f);
  Matrix uvB;
  uvB.setConcat(Matrix::MakeTrans(3.4f, 4.6f), Matrix::MakeScale(1.2f, 0.9f));
  const Matrix uvs[] = {uv0, uvA, uvB};
  for (size_t i = 0; i < 3; ++i) {
    SCOPED_TRACE(i);
    const Matrix& uv = uvs[i];
    auto refOp = MakeRectBudgetDrawOp(
        context, MakeTestImageFP(context, filtered, 32, 32, FilterMode::Nearest, &uv), 32, 32);
    ASSERT_NE(refOp, nullptr);
    size_t refBaked = 0;
    ASSERT_TRUE(CheckBudget(context, refOp.get(), deviceLimit, &refBaked));
    EXPECT_EQ(refBaked, 0U);
    auto expected = RenderDrawOpPixels(context, std::move(refOp), 32, 32);
    ASSERT_EQ(expected.size(), static_cast<size_t>(32 * 32 * 4));

    auto op = MakeRectBudgetDrawOp(
        context, MakeTestImageFP(context, filtered, 32, 32, FilterMode::Nearest, &uv), 32, 32);
    ASSERT_NE(op, nullptr);
    size_t baked = 0;
    ASSERT_TRUE(CheckBudget(context, op.get(), splitLimit, &baked));
    EXPECT_EQ(baked, 1U);
    auto pixels = RenderDrawOpPixels(context, std::move(op), 32, 32);
    ASSERT_EQ(pixels.size(), expected.size());
    EXPECT_LE(MaxPixelDifference(pixels, expected), 2);
    if (i == 0) {
      EXPECT_GT(pixels[static_cast<size_t>((16 * 32 + 6) * 4 + 2)],
                pixels[static_cast<size_t>((16 * 32 + 6) * 4)]);
      EXPECT_GT(pixels[static_cast<size_t>((16 * 32 + 22) * 4)],
                pixels[static_cast<size_t>((16 * 32 + 22) * 4 + 2)]);
    }
  }

  auto decalSource = MakeSolidImage(context, 16, 16, Color::FromRGBA(20, 30, 40, 255));
  auto decalPaint = MakePaintForImageShader(decalSource, FilterMode::Nearest, TileMode::Decal);
  auto decal =
      DrawRectWithPaintRGBA(context, Rect::MakeXYWH(4.0f, 4.0f, 24.0f, 24.0f), decalPaint, 32, 32);
  ASSERT_EQ(decal.size(), static_cast<size_t>(32 * 32 * 4));
  const auto in = static_cast<size_t>((10 * 32 + 10) * 4);
  EXPECT_NEAR(static_cast<int>(decal[in]), 20, 1);
  EXPECT_NEAR(static_cast<int>(decal[in + 1]), 30, 1);
  EXPECT_NEAR(static_cast<int>(decal[in + 2]), 40, 1);
  EXPECT_EQ(decal[in + 3], 255U);
  EXPECT_EQ(decal[static_cast<size_t>((25 * 32 + 25) * 4) + 3], 0U);
  EXPECT_EQ(decal[static_cast<size_t>((2 * 32 + 2) * 4) + 3], 0U);
}

TGFX_TEST(FilterTest, FragmentProcessorDropShadowBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  if (maxSamplers < 4) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }
  auto source = MakeSolidImage(context, 16, 16, Color::FromRGBA(255, 0, 0, 255));
  auto awayImage =
      source->makeWithFilter(ImageFilter::DropShadow(100.0f, 0.0f, 1.0f, 1.0f, Color::Black()));
  auto surface = Surface::Make(context, 32, 32);
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());
  canvas->save();
  canvas->clipRect(Rect::MakeWH(16, 16), false);
  canvas->drawImage(awayImage, 0.0f, 0.0f, SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  canvas->restore();
  auto pixels = FlushAndReadPixels(context, surface.get());
  ASSERT_EQ(pixels.size(), static_cast<size_t>(32 * 32 * 4));
  EXPECT_EQ(pixels[static_cast<size_t>((8 * 32 + 8) * 4)], 255U);
  EXPECT_EQ(pixels[static_cast<size_t>((8 * 32 + 8) * 4 + 3)], 255U);

  auto overlapImage =
      source->makeWithFilter(ImageFilter::DropShadow(2.0f, 2.0f, 1.0f, 1.0f, Color::Black()));
  auto blockerMask = MaskFilter::MakeShader(
      MakeBudgetTestShader(context, MakeSolidImage(context, Color::White()), maxSamplers));
  Paint blockedPaint;
  blockedPaint.setAntiAlias(false);
  blockedPaint.setMaskFilter(std::move(blockerMask));
  auto blockedSurface = Surface::Make(context, 32, 32);
  blockedSurface->getCanvas()->clear(Color::FromRGBA(0, 0, 255, 255));
  blockedSurface->getCanvas()->drawImage(overlapImage, 0.0f, 0.0f,
                                         SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                         &blockedPaint);
  ExpectSolidRGBA(FlushAndReadPixels(context, blockedSurface.get()),
                  static_cast<size_t>(32 * 32 * 4), 0, 0, 255, 255);
}

TGFX_TEST(FilterTest, FragmentProcessorFanoutBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto deviceLimit = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (deviceLimit < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }
  auto source = MakeBlurSource(context);
  auto image = source;
  for (int i = 0; i < 5; ++i) {
    image = FilterImage::MakeFrom(image, std::make_shared<CountingFanoutFilter>());
    ASSERT_NE(image, nullptr);
  }

  size_t bakedTasks = 0;
  const size_t limit = std::min<size_t>(deviceLimit, 12);
  auto pixels = RenderImageWithBudgetCheck(context, image, limit, &bakedTasks);
  EXPECT_GT(bakedTasks, 0U);
  auto expected = RenderImagePixels(context, source, 32, 32);
  ASSERT_EQ(pixels.size(), expected.size());
  ASSERT_GT(expected.size(), 0U);
  EXPECT_LE(MaxPixelDifference(pixels, expected), 2);
}

TGFX_TEST(FilterTest, FragmentProcessorMeshDegenerateTexCoordAxis) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  auto source = Surface::Make(context, 64, 64);
  source->getCanvas()->clear(Color::Blue());
  Paint red;
  red.setColor(Color::Red());
  source->getCanvas()->drawRect(Rect::MakeXYWH(40, 40, 8, 8), red);
  auto image = source->makeImageSnapshot();
  auto filtered = image->makeWithFilter(
      std::make_shared<TestShaderImageFilter>(Shader::MakeImageShader(image)));
  auto paint = MakePaintForImageShader(filtered, FilterMode::Nearest);
  auto surface = Surface::Make(context, 16, 16);
  auto* canvas = surface->getCanvas();
  Point positions[] = {{0, 0}, {16, 0}, {0, 16}};
  const Point cases[][3] = {{{42.5f, 42.5f}, {42.5f, 42.5f}, {42.5f, 42.5f}},
                            {{42, 40}, {42, 46}, {42, 40}},
                            {{40, 42}, {46, 42}, {40, 42}}};
  for (const auto& texCoords : cases) {
    auto mesh = Mesh::MakeCopy(MeshTopology::Triangles, 3, positions, texCoords);
    canvas->clear(Color::Transparent());
    canvas->drawMesh(mesh, paint);
    auto pixels = FlushAndReadPixels(context, surface.get());
    ASSERT_EQ(pixels.size(), static_cast<size_t>(16 * 16 * 4));
    const auto* color = &pixels[(4 * 16 + 4) * 4];
    EXPECT_EQ(color[0], 255);
    EXPECT_EQ(color[2], 0);
    EXPECT_EQ(color[3], 255);
  }
}

TGFX_TEST(FilterTest, FragmentProcessorFailsClosed) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto whiteImage = MakeSolidImage(context, Color::White());
  auto greenImage = MakeSolidImage(context, Color::FromRGBA(0, 255, 0));
  auto impossibleImage =
      MakeBudgetImage(context, whiteImage, context->shaderCaps()->maxFragmentSamplers + 2);
  auto filtered = impossibleImage->makeWithFilter(
      ImageFilter::Blend(BlendMode::SrcOver, Shader::MakeImageShader(greenImage)));
  ASSERT_NE(filtered, nullptr);

  auto surface = Surface::Make(context, 16, 16);
  surface->getCanvas()->clear(Color::FromRGBA(0, 0, 255));
  Paint paint;
  paint.setAntiAlias(false);
  paint.setShader(Shader::MakeImageShader(filtered, TileMode::Clamp, TileMode::Clamp,
                                          SamplingOptions(FilterMode::Nearest, MipmapMode::None)));
  surface->getCanvas()->drawRect(Rect::MakeWH(16, 16), paint);
  ExpectSolidRGBA(FlushAndReadPixels(context, surface.get()), static_cast<size_t>(16 * 16 * 4), 0,
                  0, 255, 255);
}

}  // namespace tgfx
