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
#include "core/shaders/GradientShader.h"
#include "core/shaders/ImageShader.h"
#include "core/utils/MathExtra.h"
#include "gpu/AAType.h"
#include "gpu/DrawingManager.h"
#include "gpu/ProxyProvider.h"
#include "gpu/ShaderCaps.h"
#include "gpu/TPArgs.h"
#include "gpu/ops/ShapeDrawOp.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/FragmentProcessorBuildState.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/proxies/TextureProxy.h"
#include "gtest/gtest.h"
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/GradientType.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/MaskFilter.h"
#include "tgfx/core/Mesh.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Shape.h"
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

std::shared_ptr<Image> MakeSolidImage(Context* context, Color color) {
  auto surface = Surface::Make(context, 1, 1);
  if (surface == nullptr) {
    return nullptr;
  }
  surface->getCanvas()->clear(color);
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

struct TestYUVImage {
  std::array<std::vector<uint8_t>, 3> planes = {};
  std::shared_ptr<Image> image = nullptr;
};

std::unique_ptr<TestYUVImage> MakeTestYUVImage(int width, int height, bool i420, uint8_t yValue,
                                               uint8_t uValue, uint8_t vValue) {
  auto holder = std::make_unique<TestYUVImage>();
  const auto pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
  holder->planes[0].assign(pixelCount, yValue);
  if (i420) {
    holder->planes[1].assign(pixelCount / 4, uValue);
    holder->planes[2].assign(pixelCount / 4, vValue);
  } else {
    holder->planes[1].resize(pixelCount / 2);
    for (size_t i = 0; i < holder->planes[1].size(); i += 2) {
      holder->planes[1][i] = uValue;
      holder->planes[1][i + 1] = vValue;
    }
  }
  const void* addresses[3] = {};
  size_t rowBytes[3] = {};
  auto planeCount = size_t{0};
  if (i420) {
    addresses[0] = holder->planes[0].data();
    addresses[1] = holder->planes[1].data();
    addresses[2] = holder->planes[2].data();
    rowBytes[0] = static_cast<size_t>(width);
    rowBytes[1] = static_cast<size_t>(width) / 2;
    rowBytes[2] = static_cast<size_t>(width) / 2;
    planeCount = YUVData::I420_PLANE_COUNT;
  } else {
    addresses[0] = holder->planes[0].data();
    addresses[1] = holder->planes[1].data();
    rowBytes[0] = static_cast<size_t>(width);
    rowBytes[1] = static_cast<size_t>(width);
    planeCount = YUVData::NV12_PLANE_COUNT;
  }
  auto yuvData = YUVData::MakeFrom(width, height, addresses, rowBytes, planeCount);
  holder->image = i420 ? Image::MakeI420(std::move(yuvData)) : Image::MakeNV12(std::move(yuvData));
  return holder;
}

std::shared_ptr<Image> MakeCornerColorImage(Context* context) {
  auto surface = Surface::Make(context, 2, 2);
  if (surface == nullptr) {
    return nullptr;
  }
  auto* canvas = surface->getCanvas();
  Paint paint;
  paint.setAntiAlias(false);
  const Color colors[4] = {Color::FromRGBA(200, 20, 20), Color::FromRGBA(20, 200, 20),
                           Color::FromRGBA(20, 20, 200), Color::FromRGBA(20, 80, 160)};
  for (int index = 0; index < 4; ++index) {
    paint.setColor(colors[index]);
    canvas->drawRect(
        Rect::MakeXYWH(static_cast<float>(index % 2), static_cast<float>(index / 2), 1.0f, 1.0f),
        paint);
  }
  return surface->makeImageSnapshot();
}

class RecordingImageFilter : public ImageFilter {
 public:
  RecordingImageFilter(std::shared_ptr<Shader> shader, float outset = 0.0f, bool failLock = false)
      : shader(std::move(shader)), outset(outset), failLock(failLock) {
  }

  mutable int lockCount = 0;
  mutable Rect lastLockBounds = {};

 protected:
  Type type() const override {
    return Type::Color;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection) const override {
    return rect.makeOutset(outset, outset);
  }

  std::shared_ptr<TextureProxy> lockTextureProxy(std::shared_ptr<Image> source,
                                                 const Rect& renderBounds,
                                                 const TPArgs& args) const override {
    lockCount++;
    lastLockBounds = renderBounds;
    if (failLock) {
      return nullptr;
    }
    return ImageFilter::lockTextureProxy(std::move(source), renderBounds, args);
  }

  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image>, const FPArgs& args,
                                                      const SamplingOptions&, SrcRectConstraint,
                                                      const Matrix* uvMatrix) const override {
    return FragmentProcessor::Make(shader, args, uvMatrix);
  }

 private:
  std::shared_ptr<Shader> shader = nullptr;
  float outset = 0.0f;
  bool failLock = false;
};

class RecordingBlendFilter : public BlendImageFilter {
 public:
  using BlendImageFilter::BlendImageFilter;

  mutable int lockCount = 0;

 protected:
  std::shared_ptr<TextureProxy> lockTextureProxy(std::shared_ptr<Image> source,
                                                 const Rect& renderBounds,
                                                 const TPArgs& args) const override {
    lockCount++;
    return ImageFilter::lockTextureProxy(std::move(source), renderBounds, args);
  }
};

// Reads its source twice, like a noise or shadow layer does, so a chain of these doubles the
// fragment sampler demand at every level and forces materialization.
class CountingFanoutFilter : public ImageFilter {
 public:
  mutable int lockCount = 0;

 protected:
  Type type() const override {
    return Type::Color;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection) const override {
    return rect;
  }

  std::shared_ptr<TextureProxy> lockTextureProxy(std::shared_ptr<Image> source,
                                                 const Rect& renderBounds,
                                                 const TPArgs& args) const override {
    lockCount++;
    return ImageFilter::lockTextureProxy(std::move(source), renderBounds, args);
  }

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
                                       int width, int height, const Matrix& matrix = Matrix::I()) {
  auto surface = Surface::Make(context, width, height);
  if (surface == nullptr || image == nullptr) {
    return {};
  }
  auto canvas = surface->getCanvas();
  canvas->clear();
  canvas->concat(matrix);
  canvas->drawImage(image);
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
    auto difference = std::abs(static_cast<int>(first[i]) - static_cast<int>(second[i]));
    maximum = std::max(maximum, difference);
  }
  return maximum;
}

std::shared_ptr<Shader> MakeBudgetTestShader(Context* context, const std::shared_ptr<Image>& image,
                                             int samplerCount = -1) {
  auto imageShader = Shader::MakeImageShader(image);
  if (imageShader == nullptr) {
    return nullptr;
  }
  auto transparentImage = MakeSolidImage(context, Color::Transparent());
  if (transparentImage == nullptr) {
    return nullptr;
  }
  // Each transparent ImageShader adds one sampler while SrcOver leaves the input untouched,
  // including pixels with partial alpha.
  auto transparentShader = Shader::MakeImageShader(transparentImage);
  if (transparentShader == nullptr) {
    return nullptr;
  }
  auto shader = imageShader;
  auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  auto count = samplerCount > 0 ? samplerCount
                                : std::max(1, maxSamplers > 4 ? maxSamplers - 1 : maxSamplers);
  for (int i = 1; i < count; ++i) {
    shader = Shader::MakeBlend(BlendMode::SrcOver, std::move(shader), transparentShader);
    if (shader == nullptr) {
      return nullptr;
    }
  }
  return shader;
}

struct BudgetImage {
  std::shared_ptr<RecordingImageFilter> filter = nullptr;
  std::shared_ptr<Image> image = nullptr;
};

BudgetImage MakeBudgetImage(Context* context, const std::shared_ptr<Image>& source,
                            float outset = 0.0f, int samplerCount = -1) {
  auto shader = MakeBudgetTestShader(context, source, samplerCount);
  if (shader == nullptr) {
    return {};
  }
  auto filter = std::make_shared<RecordingImageFilter>(std::move(shader), outset);
  auto image = source->makeWithFilter(filter);
  return {std::move(filter), std::move(image)};
}

size_t CountSamplers(const FragmentProcessor* root) {
  size_t count = 0;
  for (FragmentProcessor::Iter iter(root); auto* child = iter.next();) {
    count += child->numTextureSamplers();
  }
  return count;
}

struct MaterializedWindow {
  int lockCount = 0;
  Rect bounds = {};
};

// Forces the image to materialize under an explicit budget and reports what the offscreen bake was
// locked with.
MaterializedWindow MaterializeForWindow(Context* context, const std::shared_ptr<Image>& source,
                                        const Rect& drawRect, const Matrix* uvMatrix,
                                        const SamplingArgs& samplingArgs, float filterOutset) {
  MaterializedWindow result = {};
  auto budget = MakeBudgetImage(context, source, filterOutset);
  if (budget.image == nullptr) {
    return result;
  }
  FragmentProcessorBuildState state(context, 0, 4);
  FPArgs args(context, 0, drawRect, 1.0f);
  args.buildState = &state;
  auto processor = FragmentProcessor::Make(budget.image, args, samplingArgs, uvMatrix);
  EXPECT_NE(processor, nullptr);
  EXPECT_FALSE(state.failed());
  if (processor != nullptr) {
    EXPECT_LE(CountSamplers(processor.get()), 4U);
  }
  result.lockCount = budget.filter->lockCount;
  result.bounds = budget.filter->lastLockBounds;
  return result;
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

TGFX_TEST(FilterTest, FragmentProcessorCompositionBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  auto source = MakeBudgetSource(context);
  ASSERT_NE(source, nullptr);

  auto overlayImage = MakeSolidImage(context, Color::FromRGBA(2, 4, 6, 255));
  ASSERT_NE(overlayImage, nullptr);
  auto overlayShader = Shader::MakeImageShader(overlayImage, TileMode::Clamp, TileMode::Clamp,
                                               SamplingOptions(FilterMode::Nearest));
  ASSERT_NE(overlayShader, nullptr);

  const auto maxSamplers = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  // Keep the deep chain materializing early so this test exercises the sampler budget without
  // depending on the deferred WebGPU varying optimization.
  const auto samplerLimit = std::max<size_t>(1U, std::min<size_t>(maxSamplers, 6U));
  const auto filterCount = samplerLimit + 4;
  std::vector<std::shared_ptr<ImageFilter>> filters;
  filters.reserve(filterCount);
  for (size_t i = 0; i < filterCount; ++i) {
    filters.push_back(ImageFilter::Blend(BlendMode::PlusLighter, overlayShader));
  }
  auto filter = ImageFilter::Compose(std::move(filters));
  ASSERT_NE(filter, nullptr);
  auto filtered = source->makeWithFilter(std::move(filter));
  ASSERT_NE(filtered, nullptr);

  {
    FragmentProcessorBuildState state(context, 0, samplerLimit);
    FPArgs args(
        context, 0,
        Rect::MakeWH(static_cast<float>(filtered->width()), static_cast<float>(filtered->height())),
        1.0f);
    args.buildState = &state;
    auto processor =
        FragmentProcessor::Make(filtered, args, SamplingOptions(), SrcRectConstraint::Fast);
    ASSERT_NE(processor, nullptr);
    auto samplerCount = CountSamplers(processor.get());
    EXPECT_LE(samplerCount, samplerLimit);
  }
  {
    FragmentProcessorBuildState state(context, 0, samplerLimit);
    FPArgs partialArgs(context, 0, Rect::MakeWH(40.0f, 24.0f), 1.0f);
    partialArgs.buildState = &state;
    Matrix partialMatrix = Matrix::MakeScale(2.0f, 2.0f);
    partialMatrix.postTranslate(20.25f, 30.75f);
    auto processor = FragmentProcessor::Make(filtered, partialArgs, SamplingOptions(),
                                             SrcRectConstraint::Fast, &partialMatrix);
    ASSERT_NE(processor, nullptr);
    auto samplerCount = CountSamplers(processor.get());
    EXPECT_LE(samplerCount, samplerLimit);
  }

  auto filteredPixels = RenderImagePixels(context, filtered, source->width(), source->height());
  auto sourcePixels = RenderImagePixels(context, source, source->width(), source->height());
  ASSERT_GT(CountVisiblePixels(filteredPixels), 0U);
  ASSERT_GT(CountVisiblePixels(sourcePixels), 0U);
  const auto levels = static_cast<int>(filterCount);
  // Each PlusLighter layer adds the overlay color (2, 4, 6) once.
  auto expectedPixels = AddColorLevels(sourcePixels, levels * 2, levels * 4, levels * 6);
  EXPECT_LE(MaxPixelDifference(filteredPixels, expectedPixels), 2);

  Matrix viewMatrix = Matrix::MakeScale(1.75f, 1.75f);
  viewMatrix.postTranslate(-20.25f, -30.75f);
  auto expectedSourcePixels = RenderImagePixels(context, source, 96, 96, viewMatrix);
  auto actualPixels = RenderImagePixels(context, filtered, 96, 96, viewMatrix);
  ASSERT_GT(CountVisiblePixels(expectedSourcePixels), 0U);
  ASSERT_GT(CountVisiblePixels(actualPixels), 0U);
  expectedPixels = AddColorLevels(expectedSourcePixels, levels * 2, levels * 4, levels * 6);
  EXPECT_LE(MaxPixelDifference(actualPixels, expectedPixels), 2);
}

// Materializing an image bakes exactly the region the final draw samples, widened for the sampling
// footprint and for periodic tile modes. Each case forces materialization with an explicit budget
// and records the bounds the offscreen bake was locked with.
TGFX_TEST(FilterTest, FragmentProcessorMaterializedWindow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  if (context->shaderCaps()->maxFragmentSamplers < 4) {
    GTEST_SKIP() << "Backend cannot express a sampler count above the reserved budget.";
  }
  auto source = MakeBlurSource(context);
  ASSERT_NE(source, nullptr);
  auto fullBounds =
      Rect::MakeWH(static_cast<float>(source->width()), static_cast<float>(source->height()));
  Matrix uvMatrix = Matrix::MakeScale(2.0f, 2.0f);
  uvMatrix.postTranslate(20.25f, 30.75f);
  const auto drawRect = Rect::MakeWH(40.0f, 24.0f);
  const SamplingArgs clampSampling(TileMode::Clamp, TileMode::Clamp, SamplingOptions(),
                                   SrcRectConstraint::Fast);
  const SamplingArgs repeatSampling(TileMode::Repeat, TileMode::Repeat, SamplingOptions(),
                                    SrcRectConstraint::Fast);
  const SamplingArgs mirrorSampling(TileMode::Mirror, TileMode::Mirror, SamplingOptions(),
                                    SrcRectConstraint::Fast);
  SamplingArgs sampleAreaSampling(TileMode::Clamp, TileMode::Clamp, SamplingOptions(),
                                  SrcRectConstraint::Strict);
  sampleAreaSampling.sampleArea = Rect::MakeXYWH(20.0f, 30.0f, 40.0f, 24.0f);

  // The mapped window, widened by one texel for the linear taps.
  auto exact = MaterializeForWindow(context, source, drawRect, &uvMatrix, clampSampling, 0.0f);
  EXPECT_EQ(exact.lockCount, 1);
  EXPECT_EQ(exact.bounds, Rect::MakeLTRB(19.0f, 29.0f, 102.0f, 80.0f));

  // A filter that outsets its bounds keeps the draw rect inside the enlarged image.
  auto outset =
      MaterializeForWindow(context, source, Rect::MakeLTRB(10.25f, 20.75f, 50.25f, 44.75f), nullptr,
                           clampSampling, 4.0f);
  EXPECT_EQ(outset.lockCount, 1);
  EXPECT_EQ(outset.bounds, Rect::MakeLTRB(5.0f, 15.0f, 48.0f, 42.0f));

  // Periodic tile modes wrap, so the bake has to cover the whole image.
  for (const auto& sampling : {repeatSampling, mirrorSampling}) {
    auto periodic = MaterializeForWindow(context, source, drawRect, &uvMatrix, sampling, 0.0f);
    EXPECT_EQ(periodic.lockCount, 1);
    EXPECT_EQ(periodic.bounds, fullBounds);
  }

  auto sampleArea =
      MaterializeForWindow(context, source, drawRect, &uvMatrix, sampleAreaSampling, 0.0f);
  EXPECT_EQ(sampleArea.lockCount, 1);

  // Cropping a mipmapped image changes its mip generation grid, so it keeps the whole image too.
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  canvas->drawColor(Color::White());
  Paint paint = {};
  paint.setColor(Color::FromRGBA(20, 40, 200));
  canvas->drawRect(Rect::MakeXYWH(10, 12, 60, 44), paint);
  paint.setColor(Color::FromRGBA(200, 30, 30));
  canvas->drawRect(Rect::MakeXYWH(70, 30, 48, 90), paint);
  auto mipSource = Image::MakeFrom(recorder.finishRecordingAsPicture(), 160, 160);
  ASSERT_NE(mipSource, nullptr);
  mipSource = mipSource->makeMipmapped(true);
  ASSERT_NE(mipSource, nullptr);
  if (!mipSource->hasMipmaps()) {
    GTEST_SKIP() << "Backend image does not support mipmaps.";
  }
  auto mipmapped =
      MaterializeForWindow(context, mipSource, drawRect, &uvMatrix,
                           SamplingArgs(TileMode::Clamp, TileMode::Clamp,
                                        SamplingOptions(FilterMode::Linear, MipmapMode::Linear),
                                        SrcRectConstraint::Fast),
                           0.0f);
  EXPECT_EQ(mipmapped.lockCount, 1);
  EXPECT_EQ(mipmapped.bounds, Rect::MakeWH(static_cast<float>(mipSource->width()),
                                           static_cast<float>(mipSource->height())));
  EXPECT_TRUE(context->flushAndSubmit(true));
}

// The highest-cost candidate fails materialization and must be rejected; the next candidate then
// materializes a smaller share of the pass so the draw finishes with the inline output.
TGFX_TEST(FilterTest, FragmentProcessorCandidateRetry) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto deviceLimit = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (deviceLimit < 11) {
    GTEST_SKIP() << "Backend cannot express the inline reference budget.";
  }

  // Costs: unmaterializable candidate A = 5, fallback candidate B = 4, trailing Perlin = 2.
  // Perlin has no Image candidates, so overflowing on it retries candidates from A and B.
  auto source = MakeSolidImage(context, 64, 64, Color::FromRGBA(60, 0, 0, 255));
  ASSERT_NE(source, nullptr);
  auto failFilter =
      std::make_shared<RecordingImageFilter>(MakeBudgetTestShader(context, source, 5), 0.0f, true);
  auto nextFilter =
      std::make_shared<RecordingImageFilter>(MakeBudgetTestShader(context, source, 4));
  auto failImage = source->makeWithFilter(failFilter);
  auto nextImage = source->makeWithFilter(nextFilter);
  ASSERT_NE(failImage, nullptr);
  ASSERT_NE(nextImage, nullptr);

  auto pair = Shader::MakeBlend(BlendMode::PlusLighter, Shader::MakeImageShader(failImage),
                                Shader::MakeImageShader(nextImage));
  auto root = Shader::MakeBlend(BlendMode::PlusLighter, std::move(pair),
                                Shader::MakeFractalNoise(0.1f, 0.1f, 2, 42));
  ASSERT_NE(root, nullptr);

  struct RenderResult {
    bool ok = false;
    size_t samplers = 0;
    std::vector<uint8_t> pixels;
  };
  auto renderWithLimit = [&](size_t limit) {
    RenderResult result = {};
    FragmentProcessorBuildState state(context, 0, limit);
    FPArgs args(context, 0, Rect::MakeWH(32, 32), 1.0f);
    args.buildState = &state;
    auto processor = FragmentProcessor::Make(root, args);
    result.ok = processor != nullptr && !state.failed() &&
                processor->estimatedTotalTextureSamplers() <= limit;
    std::shared_ptr<RenderTargetProxy> target = nullptr;
    if (result.ok) {
      result.samplers = processor->estimatedTotalTextureSamplers();
      target = RenderTargetProxy::Make(context, 32, 32, false, 1);
      result.ok = target != nullptr &&
                  context->drawingManager()->fillRTWithFP(target, std::move(processor), 0);
    }
    processor = nullptr;
    if (result.ok) {
      auto texture = TextureImage::Wrap(target->asTextureProxy(), nullptr);
      auto output = Surface::Make(context, 32, 32);
      if (texture == nullptr || output == nullptr) {
        return result;
      }
      output->getCanvas()->drawImage(texture, 0, 0);
      if (!context->flushAndSubmit(true)) {
        result.ok = false;
        return result;
      }
      result.pixels.resize(32 * 32 * 4);
      result.ok = output->readPixels(
          ImageInfo::Make(32, 32, ColorType::RGBA_8888, AlphaType::Premultiplied),
          result.pixels.data());
    }
    return result;
  };

  auto reference = renderWithLimit(deviceLimit);
  ASSERT_TRUE(reference.ok);
  ASSERT_EQ(reference.samplers, 11U);
  ASSERT_EQ(failFilter->lockCount, 0);
  ASSERT_EQ(nextFilter->lockCount, 0);

  auto budgeted = renderWithLimit(9);
  EXPECT_TRUE(budgeted.ok);
  EXPECT_LE(budgeted.samplers, 9U);
  EXPECT_LE(MaxPixelDifference(reference.pixels, budgeted.pixels), 2);
  EXPECT_EQ(failFilter->lockCount, 1);
  EXPECT_EQ(nextFilter->lockCount, 1);
}

TGFX_TEST(FilterTest, FragmentProcessorBinaryFanoutBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeBlurSource(context);
  ASSERT_NE(source, nullptr);

  std::vector<std::shared_ptr<ImageFilter>> filters;
  size_t shadowCount = 1;
  for (size_t samplers = 2;
       samplers <= static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers); samplers *= 2) {
    ++shadowCount;
  }
  for (size_t i = 0; i < shadowCount; ++i) {
    auto shadow = ImageFilter::DropShadow(1.0f, 1.0f, 0.0f, 0.0f, Color::FromRGBA(0, 0, 0, 128));
    ASSERT_NE(shadow, nullptr);
    filters.push_back(std::move(shadow));
  }
  auto filtered = source->makeWithFilter(ImageFilter::Compose(std::move(filters)));
  ASSERT_NE(filtered, nullptr);
  EXPECT_EQ(filtered->width(), source->width() + static_cast<int>(shadowCount));

  FPArgs args(
      context, 0,
      Rect::MakeWH(static_cast<float>(filtered->width()), static_cast<float>(filtered->height())),
      1.0f);
  {
    auto processor =
        FragmentProcessor::Make(filtered, args, SamplingOptions(), SrcRectConstraint::Fast);
    ASSERT_NE(processor, nullptr);
    auto samplerCount = CountSamplers(processor.get());
    EXPECT_LE(samplerCount, static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers));
  }

  constexpr int RenderSize = 200;
  constexpr int DrawOffset = 10;
  auto pixels = RenderImagePixels(context, filtered, RenderSize, RenderSize,
                                  Matrix::MakeTrans(DrawOffset, DrawOffset));
  auto sourcePixels = RenderImagePixels(context, source, RenderSize, RenderSize,
                                        Matrix::MakeTrans(DrawOffset, DrawOffset));
  ASSERT_FALSE(pixels.empty());
  ASSERT_GT(CountVisiblePixels(sourcePixels), 0U);
  EXPECT_GT(CountVisiblePixels(pixels), CountVisiblePixels(sourcePixels));

  const int outerX = DrawOffset + filtered->width() - 1;
  const int sampleY = DrawOffset + source->height() / 2;
  ASSERT_LT(outerX, RenderSize);
  auto outerOffset = static_cast<size_t>((sampleY * RenderSize + outerX) * 4);
  EXPECT_GT(pixels[outerOffset + 3], 0U);
  const auto expectedAlpha = static_cast<int>(
      std::lround(255.0 * std::pow(128.0 / 255.0, static_cast<double>(shadowCount))));
  EXPECT_LE(std::abs(static_cast<int>(pixels[outerOffset + 3]) - expectedAlpha), 2);

  const int centerX = DrawOffset + source->width() / 2;
  const int centerY = DrawOffset + source->height() / 2;
  auto centerOffset = static_cast<size_t>((centerY * RenderSize + centerX) * 4);
  EXPECT_EQ(pixels[centerOffset + 3], 255U);
}

TGFX_TEST(FilterTest, FragmentProcessorDrawBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  if (context->shaderCaps()->maxFragmentSamplers < 4) {
    GTEST_SKIP() << "Backend cannot express multiple top-level fragment processors.";
  }
  auto source = MakeBudgetSource(context);
  ASSERT_NE(source, nullptr);
  auto shaderImage = MakeBudgetImage(context, source);
  // The mask alone fits, but the final color stage must also have a sampler.
  auto maskImage =
      MakeBudgetImage(context, source, 0.0f, context->shaderCaps()->maxFragmentSamplers);
  ASSERT_NE(shaderImage.image, nullptr);
  ASSERT_NE(maskImage.image, nullptr);

  constexpr int Size = 64;
  auto surface = Surface::Make(context, Size, Size);
  ASSERT_NE(surface, nullptr);
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());
  Paint paint;
  paint.setColor(Color::White());
  paint.setAntiAlias(false);
  paint.setShader(Shader::MakeImageShader(shaderImage.image, TileMode::Clamp, TileMode::Clamp,
                                          SamplingOptions(FilterMode::Linear, MipmapMode::None)));
  paint.setMaskFilter(MaskFilter::MakeShader(
      Shader::MakeImageShader(maskImage.image, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Linear, MipmapMode::None))));
  canvas->drawRect(Rect::MakeWH(Size, Size), paint);

  auto actual = FlushAndReadPixels(context, surface.get());
  ASSERT_FALSE(actual.empty());
  EXPECT_GT(CountVisiblePixels(actual), 0U);
  auto expected = RenderImagePixels(context, source, Size, Size);
  ASSERT_GT(CountVisiblePixels(expected), 0U);
  EXPECT_LE(MaxPixelDifference(actual, expected), 2);
  EXPECT_GT(shaderImage.filter->lockCount + maskImage.filter->lockCount, 0);
}

TGFX_TEST(FilterTest, FragmentProcessorYUVSamplerBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr int Width = 16;
  constexpr int Height = 16;
  auto first = MakeTestYUVImage(Width, Height, true, 100, 180, 60);
  auto second = MakeTestYUVImage(Width, Height, true, 100, 60, 180);
  ASSERT_NE(first->image, nullptr);
  ASSERT_NE(second->image, nullptr);

  {
    FragmentProcessorBuildState state(context, 0, 3);
    FPArgs args(context, 0, Rect::MakeWH(static_cast<float>(Width), static_cast<float>(Height)),
                1.0f);
    args.buildState = &state;
    auto processor =
        FragmentProcessor::Make(first->image, args, SamplingOptions(), SrcRectConstraint::Fast);
    ASSERT_NE(processor, nullptr);
    EXPECT_EQ(processor->estimatedTotalTextureSamplers(), 3U);
    EXPECT_FALSE(state.failed());
  }
  ASSERT_TRUE(context->flushAndSubmit(true));

  auto render = [&](const std::shared_ptr<Image>& image) {
    auto surface = Surface::Make(context, Width, Height);
    if (surface == nullptr) {
      return std::vector<uint8_t>();
    }
    surface->getCanvas()->clear(Color::Transparent());
    surface->getCanvas()->drawImage(image);
    return FlushAndReadPixels(context, surface.get());
  };
  auto firstPixels = render(first->image);
  auto secondPixels = render(second->image);
  ASSERT_EQ(firstPixels.size(), static_cast<size_t>(Width * Height * 4));
  ASSERT_EQ(secondPixels.size(), static_cast<size_t>(Width * Height * 4));
  EXPECT_GT(CountVisiblePixels(firstPixels), 0U);
  EXPECT_GT(MaxPixelDifference(firstPixels, secondPixels), 20);
}

TGFX_TEST(FilterTest, FragmentProcessorShaderBudgetRetry) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto first = MakeTestYUVImage(16, 16, true, 100, 180, 60);
  auto second = MakeTestYUVImage(16, 16, true, 160, 40, 200);
  ASSERT_NE(first->image, nullptr);
  ASSERT_NE(second->image, nullptr);
  auto shader = Shader::MakeBlend(BlendMode::SrcOver, Shader::MakeImageShader(first->image),
                                  Shader::MakeImageShader(second->image));
  ASSERT_NE(shader, nullptr);

  {
    FragmentProcessorBuildState state(context, 0, 3);
    FPArgs args(context, 0, Rect::MakeWH(4.0f, 4.0f), 1.0f);
    args.buildState = &state;
    auto processor = FragmentProcessor::Make(shader, args, nullptr, nullptr);
    ASSERT_NE(processor, nullptr);
    EXPECT_FALSE(state.failed());
    EXPECT_LE(processor->estimatedTotalTextureSamplers(), 3U);
  }
  EXPECT_TRUE(context->flushAndSubmit(true));
}

TGFX_TEST(FilterTest, FragmentProcessorAsyncShapeReservation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto makeShape = [](float size) {
    Path path;
    path.addRect(Rect::MakeWH(size, size));
    return Shape::MakeFrom(std::move(path));
  };
  auto makeProxy = [&](std::shared_ptr<Shape> shape, float size) {
    return context->proxyProvider()->createGPUShapeProxy(std::move(shape), AAType::Coverage,
                                                         Rect::MakeWH(size, size), 0);
  };
  auto largeShape = makeShape(200.0f);
  auto smallShape = makeShape(50.0f);
  ASSERT_NE(largeShape, nullptr);
  ASSERT_NE(smallShape, nullptr);
  auto largeProxy = makeProxy(largeShape, 200.0f);
  ASSERT_NE(largeProxy, nullptr);
  {
    auto largeOp = ShapeDrawOp::Make(largeProxy, PMColor::White(), Matrix::I(), AAType::Coverage);
    ASSERT_NE(largeOp, nullptr);
    EXPECT_EQ(largeOp->reservedFragmentSamplerCount(), 1U);
  }

  auto smallProxy = makeProxy(smallShape, 50.0f);
  ASSERT_NE(smallProxy, nullptr);
  {
    auto smallOp = ShapeDrawOp::Make(smallProxy, PMColor::White(), Matrix::I(), AAType::Coverage);
    ASSERT_NE(smallOp, nullptr);
    EXPECT_EQ(smallOp->reservedFragmentSamplerCount(), 1U);
  }

  ASSERT_TRUE(context->flushAndSubmit(true));
  // Keep the original wrappers (including their unused texture placeholders) alive to verify the
  // reservation comes from resolved resources rather than wrapper lifetime.
  ASSERT_NE(largeProxy->getTriangles(), nullptr);
  ASSERT_NE(largeProxy->getTextureProxy(), nullptr);
  EXPECT_EQ(largeProxy->reservedFragmentSamplerCount(), 0U);
  EXPECT_EQ(smallProxy->reservedFragmentSamplerCount(), 1U);
  auto cachedLargeProxy = makeProxy(largeShape, 200.0f);
  ASSERT_NE(cachedLargeProxy, nullptr);
  EXPECT_EQ(cachedLargeProxy->reservedFragmentSamplerCount(), 0U);
  auto cachedSmallProxy = makeProxy(smallShape, 50.0f);
  ASSERT_NE(cachedSmallProxy, nullptr);
  EXPECT_EQ(cachedSmallProxy->reservedFragmentSamplerCount(), 1U);
}

TGFX_TEST(FilterTest, FragmentProcessorClampAndDecalWindow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  if (maxSamplers < 4) {
    GTEST_SKIP() << "Backend cannot express the sampler budget needed by this test.";
  }
  auto source = MakeCornerColorImage(context);
  ASSERT_NE(source, nullptr);
  const auto samplerCount = std::max(2, maxSamplers / 2);
  auto transparentImage = MakeSolidImage(context, Color::Transparent());
  ASSERT_NE(transparentImage, nullptr);
  auto overheadShader = MakeBudgetTestShader(context, transparentImage, samplerCount);
  ASSERT_NE(overheadShader, nullptr);
  std::vector<std::shared_ptr<RecordingBlendFilter>> recordingFilters;
  for (int i = 0; i < 3; ++i) {
    recordingFilters.push_back(
        std::make_shared<RecordingBlendFilter>(BlendMode::SrcOver, overheadShader));
  }
  std::vector<std::shared_ptr<ImageFilter>> filters(recordingFilters.begin(),
                                                    recordingFilters.end());
  auto filtered = source->makeWithFilter(ImageFilter::Compose(std::move(filters)));
  ASSERT_NE(filtered, nullptr);

  constexpr int Size = 32;
  auto render = [&](TileMode tileMode, const Rect& drawRect) {
    auto surface = Surface::Make(context, Size, Size);
    if (surface == nullptr) {
      return std::vector<uint8_t>();
    }
    auto* canvas = surface->getCanvas();
    canvas->clear(Color::Transparent());
    Paint paint;
    paint.setAntiAlias(false);
    paint.setShader(Shader::MakeImageShader(filtered, tileMode, tileMode,
                                            SamplingOptions(FilterMode::Linear, MipmapMode::None)));
    canvas->drawRect(drawRect, paint);
    return FlushAndReadPixels(context, surface.get());
  };

  auto clamped = render(TileMode::Clamp, Rect::MakeXYWH(1.0f, 1.0f, 4.0f, 4.0f));
  ASSERT_EQ(clamped.size(), static_cast<size_t>(Size * Size * 4));
  const auto centerOffset = static_cast<size_t>((2 * Size + 2) * 4);
  EXPECT_EQ(clamped[centerOffset + 3], 255U);
  EXPECT_NEAR(clamped[centerOffset], 20, 2);
  EXPECT_NEAR(clamped[centerOffset + 1], 80, 2);
  EXPECT_NEAR(clamped[centerOffset + 2], 160, 2);
  size_t lockCount = 0;
  for (const auto& filter : recordingFilters) {
    lockCount += static_cast<size_t>(filter->lockCount);
  }
  EXPECT_GT(lockCount, 0U);

  auto decaled = render(TileMode::Decal, Rect::MakeXYWH(10.0f, 10.0f, 4.0f, 4.0f));
  ASSERT_EQ(decaled.size(), static_cast<size_t>(Size * Size * 4));
  EXPECT_EQ(decaled[static_cast<size_t>((11 * Size + 11) * 4) + 3], 0U);
}

// A shadow that is genuinely outside the draw rect still lets DropShadow render the source image.
// A shadow that becomes unavailable only because the sampler budget is exhausted must drop the
// whole draw instead of falling back to a source-only result.
TGFX_TEST(FilterTest, FragmentProcessorDropShadowBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (maxSamplers < 4) {
    GTEST_SKIP() << "Backend cannot express the sampler budget needed by this test.";
  }
  auto source = MakeSolidImage(context, 16, 16, Color::FromRGBA(255, 0, 0, 255));
  ASSERT_NE(source, nullptr);

  auto awayFilter = ImageFilter::DropShadow(100.0f, 0.0f, 1.0f, 1.0f, Color::Black());
  ASSERT_NE(awayFilter, nullptr);
  auto awayImage = source->makeWithFilter(std::move(awayFilter));
  ASSERT_NE(awayImage, nullptr);

  constexpr int Size = 32;
  auto surface = Surface::Make(context, Size, Size);
  ASSERT_NE(surface, nullptr);
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());
  canvas->save();
  canvas->clipRect(Rect::MakeWH(16, 16), false);
  canvas->drawImage(awayImage, 0.0f, 0.0f, SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  canvas->restore();
  auto pixels = FlushAndReadPixels(context, surface.get());
  ASSERT_EQ(pixels.size(), static_cast<size_t>(Size * Size * 4));
  constexpr int Center = 8;
  const auto* center = &pixels[static_cast<size_t>((Center * Size + Center) * 4)];
  EXPECT_EQ(center[0], 255U);
  EXPECT_EQ(center[1], 0U);
  EXPECT_EQ(center[2], 0U);
  EXPECT_EQ(center[3], 255U);

  auto overlapFilter = ImageFilter::DropShadow(2.0f, 2.0f, 1.0f, 1.0f, Color::Black());
  ASSERT_NE(overlapFilter, nullptr);
  auto overlapImage = source->makeWithFilter(std::move(overlapFilter));
  ASSERT_NE(overlapImage, nullptr);
  auto blockerImage = MakeSolidImage(context, Color::White());
  ASSERT_NE(blockerImage, nullptr);
  auto blockerShader = MakeBudgetTestShader(context, blockerImage, static_cast<int>(maxSamplers));
  ASSERT_NE(blockerShader, nullptr);
  auto blockerMask = MaskFilter::MakeShader(std::move(blockerShader));
  ASSERT_NE(blockerMask, nullptr);

  auto blockedSurface = Surface::Make(context, Size, Size);
  ASSERT_NE(blockedSurface, nullptr);
  auto* blockedCanvas = blockedSurface->getCanvas();
  blockedCanvas->clear(Color::FromRGBA(0, 0, 255, 255));
  Paint blockedPaint;
  blockedPaint.setAntiAlias(false);
  blockedPaint.setMaskFilter(std::move(blockerMask));
  blockedCanvas->drawImage(overlapImage, 0.0f, 0.0f,
                           SamplingOptions(FilterMode::Nearest, MipmapMode::None), &blockedPaint);
  auto blockedPixels = FlushAndReadPixels(context, blockedSurface.get());
  ASSERT_EQ(blockedPixels.size(), static_cast<size_t>(Size * Size * 4));
  for (size_t i = 0; i < blockedPixels.size(); i += 4) {
    EXPECT_EQ(blockedPixels[i], 0U);
    EXPECT_EQ(blockedPixels[i + 1], 0U);
    EXPECT_EQ(blockedPixels[i + 2], 255U);
    EXPECT_EQ(blockedPixels[i + 3], 255U);
  }
}

// A chain of fan-out filters forces materialization at every level. Every offscreen pass belongs to
// the same draw, so it must reuse the bakes the enclosing draw already produced. Otherwise every
// pass re-bakes the whole chain below it and the pass count grows exponentially with the chain
// length until one draw stalls the renderer.
TGFX_TEST(FilterTest, FragmentProcessorMaterializationBounded) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeBlurSource(context);
  ASSERT_NE(source, nullptr);

  constexpr int ChainLength = 16;
  std::vector<std::shared_ptr<CountingFanoutFilter>> filters;
  auto image = source;
  for (int i = 0; i < ChainLength; ++i) {
    auto filter = std::make_shared<CountingFanoutFilter>();
    filters.push_back(filter);
    image = FilterImage::MakeFrom(image, filter);
    ASSERT_NE(image, nullptr);
  }

  FPArgs args(context, 0,
              Rect::MakeWH(static_cast<float>(image->width()), static_cast<float>(image->height())),
              1.0f);
  auto processor = FragmentProcessor::Make(image, args, SamplingOptions(), SrcRectConstraint::Fast);
  ASSERT_NE(processor, nullptr);
  EXPECT_LE(CountSamplers(processor.get()),
            static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers));

  int totalLocks = 0;
  for (const auto& filter : filters) {
    totalLocks += filter->lockCount;
  }
  // CountingFanoutFilter has no sampler-budget code; the build layer must find and retry its
  // nested image boundaries on its own.
  EXPECT_GT(totalLocks, 0);
  EXPECT_LE(totalLocks, ChainLength) << "offscreen passes: " << totalLocks;
  // Destroy placement objects before flush recycles their drawing buffer.
  processor = nullptr;
  EXPECT_TRUE(context->flushAndSubmit(true));

  // A rasterized filter starts a new pass. Its first source read can fill the device budget,
  // leaving the second read dependent on materializing that same source.
  const int limit = context->shaderCaps()->maxFragmentSamplers;
  auto white = MakeSolidImage(context, Color::White());
  auto wide = MakeBudgetImage(context, white, 0.0f, limit);
  auto twice = FilterImage::MakeFrom(wide.image, std::make_shared<CountingFanoutFilter>());
  ASSERT_NE(twice, nullptr);
  auto pixels = RenderImagePixels(context, twice->makeRasterized(), 1, 1);
  EXPECT_EQ(pixels, (std::vector<uint8_t>{255, 255, 255, 255}));
}

// Calls the inherited protected entry on this so MSVC (without -fno-access-control) can compile it.
class BlendFilterAccess : public BlendImageFilter {
 public:
  BlendFilterAccess(BlendMode mode, std::shared_ptr<Shader> shader)
      : BlendImageFilter(mode, std::move(shader)) {
  }

  std::shared_ptr<TextureProxy> lockForTest(std::shared_ptr<Image> source, const Rect& bounds,
                                            const TPArgs& args) const {
    return lockTextureProxy(std::move(source), bounds, args);
  }
};

// Two offscreen passes in one draw share materialized windows, while each pass gets its own
// sampler budget. Both passes use nearly the full device budget and trigger the same source
// materialization.
TGFX_TEST(FilterTest, FragmentProcessorNestedPassesShareMaterialization) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = static_cast<int>(context->shaderCaps()->maxFragmentSamplers);
  if (maxSamplers < 4) {
    GTEST_SKIP() << "Backend cannot express the nested pass budget scenario.";
  }
  auto source = MakeSolidImage(context, Color::White());
  ASSERT_NE(source, nullptr);
  auto materializable = MakeBudgetImage(context, source, 0.0f, 2);
  ASSERT_NE(materializable.image, nullptr);
  auto transparent = MakeSolidImage(context, Color::Transparent());
  ASSERT_NE(transparent, nullptr);
  auto nearLimitShader = MakeBudgetTestShader(context, transparent, maxSamplers - 1);
  ASSERT_NE(nearLimitShader, nullptr);
  auto filter = std::make_shared<BlendFilterAccess>(BlendMode::SrcOver, std::move(nearLimitShader));
  ASSERT_NE(filter, nullptr);

  FragmentProcessorBuildState state(context);
  TPArgs args(context, 0, false, 1.0f, BackingFit::Exact, &state);
  const auto bounds = Rect::MakeWH(1.0f, 1.0f);
  auto first = filter->lockForTest(materializable.image, bounds, args);
  ASSERT_NE(first, nullptr);
  auto second = filter->lockForTest(materializable.image, bounds, args);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(materializable.filter->lockCount, 1);
  EXPECT_TRUE(context->flushAndSubmit(true));
}

// A mesh that supplies texture coordinates makes the geometry processor feed those coordinates to
// the fragment processors, so the window a materializing shader needs is in texture-coordinate
// space, not in position space.
TGFX_TEST(FilterTest, FragmentProcessorMeshTexCoordWindow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  if (maxSamplers < 8) {
    GTEST_SKIP() << "Backend cannot express the sampler budget split.";
  }
  auto source = MakeBlurSource(context);
  ASSERT_NE(source, nullptr);
  // Put most of the over-budget demand on the image so its subtree materializes. Keeping only five
  // mask samplers in the main pass leaves varying room on WebGPU, which caps user varyings at 16.
  auto budget = MakeBudgetImage(context, source, 0.0f, maxSamplers - 4);
  ASSERT_NE(budget.image, nullptr);

  // Positions cover a 10x10 square while the texture coordinates cover the whole source.
  const auto texWidth = static_cast<float>(source->width());
  const auto texHeight = static_cast<float>(source->height());
  Point positions[] = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
  Point texCoords[] = {{0, 0}, {texWidth, 0}, {texWidth, texHeight}, {0, texHeight}};
  uint16_t indices[] = {0, 1, 2, 0, 2, 3};
  auto mesh = Mesh::MakeCopy(MeshTopology::Triangles, 4, positions, texCoords, nullptr, 6, indices);
  ASSERT_NE(mesh, nullptr);

  constexpr int Size = 32;
  auto surface = Surface::Make(context, Size, Size);
  ASSERT_NE(surface, nullptr);
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());
  Paint paint;
  paint.setAntiAlias(false);
  paint.setShader(Shader::MakeImageShader(budget.image, TileMode::Clamp, TileMode::Clamp,
                                          SamplingOptions(FilterMode::Nearest, MipmapMode::None)));
  // Five mask samplers plus maxSamplers - 4 image samplers exceed maxSamplers by one.
  auto maskShader = MakeBudgetTestShader(context, source, 5);
  ASSERT_NE(maskShader, nullptr);
  paint.setMaskFilter(MaskFilter::MakeShader(maskShader));
  canvas->drawMesh(mesh, paint);

  ASSERT_EQ(budget.filter->lockCount, 1);
  EXPECT_EQ(budget.filter->lastLockBounds, Rect::MakeWH(texWidth, texHeight));
  EXPECT_TRUE(context->flushAndSubmit(true));
}

TGFX_TEST(FilterTest, FragmentProcessorMeshDegenerateTexCoordAxis) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  auto source = Surface::Make(context, 64, 64);
  ASSERT_NE(source, nullptr);
  source->getCanvas()->clear(Color::Blue());
  Paint red;
  red.setColor(Color::Red());
  source->getCanvas()->drawRect(Rect::MakeXYWH(40, 40, 8, 8), red);
  auto image = source->makeImageSnapshot();
  auto filtered =
      image->makeWithFilter(std::make_shared<RecordingImageFilter>(Shader::MakeImageShader(image)));
  ASSERT_NE(filtered, nullptr);
  Paint paint;
  paint.setAntiAlias(false);
  paint.setShader(Shader::MakeImageShader(filtered, TileMode::Clamp, TileMode::Clamp,
                                          SamplingOptions(FilterMode::Nearest, MipmapMode::None)));
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  Point positions[] = {{0, 0}, {16, 0}, {0, 16}};
  // The sampled texels are outside the mesh's position bounds on both axes.
  const Point cases[][3] = {{{42.5f, 42.5f}, {42.5f, 42.5f}, {42.5f, 42.5f}},
                            {{42, 40}, {42, 46}, {42, 40}},
                            {{40, 42}, {46, 42}, {40, 42}}};
  for (const auto& texCoords : cases) {
    auto mesh = Mesh::MakeCopy(MeshTopology::Triangles, 3, positions, texCoords);
    ASSERT_NE(mesh, nullptr);
    canvas->clear(Color::Transparent());
    canvas->drawMesh(mesh, paint);
    auto pixels = FlushAndReadPixels(context, surface.get());
    ASSERT_EQ(pixels.size(), 16U * 16 * 4);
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
  const auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  auto whiteImage = MakeSolidImage(context, Color::White());
  auto greenImage = MakeSolidImage(context, Color::FromRGBA(0, 255, 0));
  ASSERT_NE(whiteImage, nullptr);
  ASSERT_NE(greenImage, nullptr);

  auto impossible = MakeBudgetImage(context, whiteImage, 0.0f, maxSamplers + 2);
  ASSERT_NE(impossible.image, nullptr);
  auto visibleShader = Shader::MakeImageShader(greenImage);
  ASSERT_NE(visibleShader, nullptr);
  auto filtered = impossible.image->makeWithFilter(
      ImageFilter::Blend(BlendMode::SrcOver, std::move(visibleShader)));
  ASSERT_NE(filtered, nullptr);

  constexpr int Size = 16;
  auto surface = Surface::Make(context, Size, Size);
  ASSERT_NE(surface, nullptr);
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::FromRGBA(0, 0, 255));
  Paint paint;
  paint.setAntiAlias(false);
  canvas->drawImage(filtered, 0.0f, 0.0f, SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                    &paint);
  auto pixels = FlushAndReadPixels(context, surface.get());
  ASSERT_EQ(pixels.size(), static_cast<size_t>(Size * Size * 4));
  for (size_t i = 0; i < pixels.size(); i += 4) {
    EXPECT_EQ(pixels[i], 0U);
    EXPECT_EQ(pixels[i + 1], 0U);
    EXPECT_EQ(pixels[i + 2], 255U);
    EXPECT_EQ(pixels[i + 3], 255U);
  }
}

}  // namespace tgfx
