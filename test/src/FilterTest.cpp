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

class TestShaderImageFilter : public ImageFilter {
 public:
  explicit TestShaderImageFilter(std::shared_ptr<Shader> shader, float outset = 0.0f)
      : shader(std::move(shader)), outset(outset) {
  }

 protected:
  Type type() const override {
    return Type::Color;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection) const override {
    return rect.makeOutset(outset, outset);
  }

  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image>, const FPArgs& args,
                                                      const SamplingOptions&, SrcRectConstraint,
                                                      const Matrix* uvMatrix) const override {
    return FragmentProcessor::Make(shader, args, uvMatrix);
  }

 private:
  std::shared_ptr<Shader> shader = nullptr;
  float outset = 0.0f;
};

// Reads its source twice, like a noise or shadow layer does, so a chain of these doubles the
// fragment sampler demand at every level and forces materialization.
class CountingFanoutFilter : public ImageFilter {
 protected:
  Type type() const override {
    return Type::Color;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection) const override {
    return rect;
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

std::shared_ptr<Image> MakeBudgetImage(Context* context, const std::shared_ptr<Image>& source,
                                       float outset = 0.0f, int samplerCount = -1) {
  auto shader = MakeBudgetTestShader(context, source, samplerCount);
  if (shader == nullptr) {
    return nullptr;
  }
  return source->makeWithFilter(std::make_shared<TestShaderImageFilter>(std::move(shader), outset));
}

size_t CountSamplers(const FragmentProcessor* root) {
  size_t count = 0;
  for (FragmentProcessor::Iter iter(root); auto* child = iter.next();) {
    count += child->numTextureSamplers();
  }
  return count;
}

PlacementPtr<DrawOp> MakeRectBudgetDrawOp(Context* context, PlacementPtr<FragmentProcessor> fp,
                                          int width, int height) {
  auto* allocator = context->drawingAllocator();
  auto provider = RectsVertexProvider::MakeFrom(
      allocator, Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)), AAType::None);
  auto op = RectDrawOp::Make(context, std::move(provider), RenderFlags::DisableAsyncTask);
  op->addColorFP(std::move(fp));
  op->setBlendMode(BlendMode::Src);
  return op;
}

size_t DrawOpColorSamplers(DrawOp* op) {
  size_t total = 0;
  for (size_t i = 0; i < op->colorFPCount(); ++i) {
    if (const auto* fp = op->colorFP(i)) {
      total += CountSamplers(fp);
    }
  }
  return total;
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

std::vector<uint8_t> DrawImageWithPaintRGBA(Context* context, const std::shared_ptr<Image>& image,
                                            const Paint& paint) {
  constexpr int Size = 16;
  auto surface = Surface::Make(context, Size, Size);
  if (surface == nullptr) {
    return {};
  }
  surface->getCanvas()->clear(Color::Transparent());
  surface->getCanvas()->drawImage(image, 0.0f, 0.0f,
                                  SamplingOptions(FilterMode::Nearest, MipmapMode::None), &paint);
  return FlushAndReadPixels(context, surface.get());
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

std::shared_ptr<Shape> MakeRectShapeForBudget(float size) {
  Path path;
  path.addRect(Rect::MakeWH(size, size));
  return Shape::MakeFrom(std::move(path));
}

std::shared_ptr<GPUShapeProxy> MakeShapeProxyForBudget(Context* context,
                                                       const std::shared_ptr<Shape>& shape,
                                                       float size) {
  return context->proxyProvider()->createGPUShapeProxy(shape, AAType::Coverage,
                                                       Rect::MakeWH(size, size), 0);
}

std::vector<uint8_t> RenderImageWithBudgetCheck(Context* context,
                                                const std::shared_ptr<Image>& image, size_t limit,
                                                size_t* bakedTasksOut) {
  auto fp = FragmentProcessor::Make(image, FPArgs(context, 0, Rect::MakeWH(32.0f, 32.0f), 1.0f),
                                    SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                    SrcRectConstraint::Fast);
  if (fp == nullptr) {
    return {};
  }
  auto op = MakeRectBudgetDrawOp(context, std::move(fp), 32, 32);
  const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
  if (!context->drawingManager()->checkDrawOpSamplerBudget(op.get(), 0, limit)) {
    return {};
  }
  if (bakedTasksOut != nullptr) {
    *bakedTasksOut = context->drawingManager()->pendingRenderTaskCount() - tasksBefore;
  }
  return RenderDrawOpPixels(context, std::move(op), 32, 32);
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
  explicit CustomPlaneGenerator(bool i420) : ImageGenerator(16, 16), i420_(i420) {
    planes_[0].assign(16 * 16, 100);
    if (i420) {
      planes_[1].assign(16 * 16 / 4, 180);
      planes_[2].assign(16 * 16 / 4, 60);
      const void* addresses[3] = {planes_[0].data(), planes_[1].data(), planes_[2].data()};
      size_t rowBytes[3] = {16, 8, 8};
      yuvData_ = YUVData::MakeFrom(16, 16, addresses, rowBytes, YUVData::I420_PLANE_COUNT);
    } else {
      planes_[1].assign(16 * 16 / 2, 128);
      const void* addresses[2] = {planes_[0].data(), planes_[1].data()};
      size_t rowBytes[2] = {16, 16};
      yuvData_ = YUVData::MakeFrom(16, 16, addresses, rowBytes, YUVData::NV12_PLANE_COUNT);
    }
  }

  bool isAlphaOnly() const override {
    return false;
  }

  size_t planeCount() const override {
    return yuvData_->planeCount();
  }

 protected:
  std::shared_ptr<ImageBuffer> onMakeBuffer(bool) const override {
    return i420_ ? ImageBuffer::MakeI420(yuvData_) : ImageBuffer::MakeNV12(yuvData_);
  }

 private:
  bool i420_ = false;
  std::array<std::vector<uint8_t>, 3> planes_ = {};
  std::shared_ptr<YUVData> yuvData_ = nullptr;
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
    auto fp = FragmentProcessor::Make(image, FPArgs(context, 0, Rect::MakeWH(16, 16), 1.0f),
                                      SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                      SrcRectConstraint::Fast);
    ASSERT_NE(fp, nullptr);
    EXPECT_EQ(fp->estimatedTotalTextureSamplers(), expected);
  }
  // Lock to a texture Image (shared_ptr proxy) and flush its upload before inspecting actual views.
  auto textureImage = image->makeTextureImage(context);
  ASSERT_NE(textureImage, nullptr);
  ASSERT_TRUE(context->flushAndSubmit(true));
  {
    auto fp = FragmentProcessor::Make(textureImage, FPArgs(context, 0, Rect::MakeWH(16, 16), 1.0f),
                                      SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                      SrcRectConstraint::Fast);
    ASSERT_NE(fp, nullptr);
    EXPECT_EQ(fp->numTextureSamplers(), expected);
    EXPECT_EQ(fp->estimatedTotalTextureSamplers(), expected);
  }
  auto pixels = RenderImagePixels(context, textureImage, 16, 16);
  ASSERT_EQ(pixels.size(), static_cast<size_t>(16 * 16 * 4));
  EXPECT_EQ(CountVisiblePixels(pixels), static_cast<size_t>(16 * 16));
}

}  // namespace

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
  // non-null filter; the DstIsRequired short-circuit oTGFX_TEST(FilterTest, FragmentProcessorCompositionBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (maxSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }
  auto source = MakeBudgetSource(context);
  ASSERT_NE(source, nullptr);

  auto overlayImage = MakeSolidImage(context, Color::FromRGBA(2, 4, 6, 255));
  auto overlayShader =
      Shader::MakeImageShader(overlayImage, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  ASSERT_NE(overlayShader, nullptr);

  const auto samplerLimit = std::min<size_t>(maxSamplers, 8U);
  const size_t filterCount = samplerLimit + 4;
  std::vector<std::shared_ptr<ImageFilter>> filters;
  for (size_t i = 0; i < filterCount; ++i) {
    filters.push_back(ImageFilter::Blend(BlendMode::PlusLighter, overlayShader));
  }
  auto filtered = source->makeWithFilter(ImageFilter::Compose(std::move(filters)));
  ASSERT_NE(filtered, nullptr);

  FPArgs args(context, 0, Rect::MakeWH(64.0f, 64.0f), 1.0f);
  auto fp =
      FragmentProcessor::Make(filtered, args, SamplingOptions(FilterMode::Linear, MipmapMode::None),
                              SrcRectConstraint::Fast);
  ASSERT_NE(fp, nullptr);
  auto op = MakeRectBudgetDrawOp(context, std::move(fp), 64, 64);
  ASSERT_NE(op, nullptr);
  EXPECT_GT(DrawOpColorSamplers(op.get()), samplerLimit);

  EXPECT_TRUE(context->drawingManager()->checkDrawOpSamplerBudget(op.get(), 0, samplerLimit));
  EXPECT_LE(DrawOpColorSamplers(op.get()), samplerLimit);
  auto pixels = RenderDrawOpPixels(context, std::move(op), 64, 64);
  auto sourcePixels = RenderImagePixels(context, source, 64, 64);
  ASSERT_EQ(pixels.size(), static_cast<size_t>(64 * 64 * 4));
  ASSERT_EQ(sourcePixels.size(), pixels.size());
  ASSERT_GT(CountVisiblePixels(pixels), 0U);
  const auto levels = static_cast<int>(filterCount);
  auto expected = AddColorLevels(sourcePixels, levels * 2, levels * 4, levels * 6);
  EXPECT_LE(MaxPixelDifference(pixels, expected), 2);

  // Under-budget images stay inline without queueing any offscreen render tasks.
  auto smallFP = FragmentProcessor::Make(
      source, FPArgs(context, 0, Rect::MakeWH(32.0f, 32.0f), 1.0f),
      SamplingOptions(FilterMode::Nearest, MipmapMode::None), SrcRectConstraint::Fast);
  auto smallOp = MakeRectBudgetDrawOp(context, std::move(smallFP), 32, 32);
  const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
  EXPECT_TRUE(context->drawingManager()->checkDrawOpSamplerBudget(smallOp.get(), 0, samplerLimit));
  EXPECT_EQ(context->drawingManager()->pendingRenderTaskCount(), tasksBefore);
}

TGFX_TEST(FilterTest, FragmentProcessorPartialWindowBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (maxSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  // Left half solid red, right half solid blue; non-zero origin windows must sample the left half.
  auto surface = Surface::Make(context, 128, 64);
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::FromRGBA(220, 20, 20, 255));
  Paint blue;
  blue.setColor(Color::FromRGBA(20, 20, 220, 255));
  canvas->drawRect(Rect::MakeXYWH(64, 0, 64, 64), blue);
  auto source = surface->makeImageSnapshot();

  auto overlayImage = MakeSolidImage(context, Color::FromRGBA(2, 4, 6, 255));
  auto overlayShader =
      Shader::MakeImageShader(overlayImage, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  std::vector<std::shared_ptr<ImageFilter>> filters;
  for (int i = 0; i < 12; ++i) {
    filters.push_back(ImageFilter::Blend(BlendMode::PlusLighter, overlayShader));
  }
  auto filtered = source->makeWithFilter(ImageFilter::Compose(std::move(filters)));
  ASSERT_NE(filtered, nullptr);

  Matrix uvA = Matrix::MakeTrans(7.0f, 5.0f);
  Matrix uvB;
  uvB.setConcat(Matrix::MakeTrans(3.4f, 4.6f), Matrix::MakeScale(1.2f, 0.9f));
  const Matrix uvs[] = {uvA, uvB};
  const size_t samplerLimit = 8;
  for (const auto& uv : uvs) {
    SCOPED_TRACE(uv.getTranslateX());
    const auto drawRect = Rect::MakeWH(32.0f, 32.0f);
    auto fp = FragmentProcessor::Make(filtered, FPArgs(context, 0, drawRect, 1.0f),
                                      SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                      SrcRectConstraint::Fast, &uv);
    ASSERT_NE(fp, nullptr);
    auto op = MakeRectBudgetDrawOp(context, std::move(fp), 32, 32);
    const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
    ASSERT_TRUE(context->drawingManager()->checkDrawOpSamplerBudget(op.get(), 0, samplerLimit));
    EXPECT_GT(context->drawingManager()->pendingRenderTaskCount(), tasksBefore);
    EXPECT_LE(DrawOpColorSamplers(op.get()), samplerLimit);
    auto pixels = RenderDrawOpPixels(context, std::move(op), 32, 32);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(32 * 32 * 4));
    for (int y = 6; y < 26; y += 4) {
      for (int x = 4; x < 24; x += 4) {
        const auto offset = static_cast<size_t>((y * 32 + x) * 4);
        EXPECT_NEAR(static_cast<int>(pixels[offset]), 244, 2) << "x=" << x << ", y=" << y;
        EXPECT_NEAR(static_cast<int>(pixels[offset + 1]), 68, 2) << "x=" << x << ", y=" << y;
        EXPECT_NEAR(static_cast<int>(pixels[offset + 2]), 92, 2) << "x=" << x << ", y=" << y;
        EXPECT_EQ(pixels[offset + 3], 255U) << "x=" << x << ", y=" << y;
      }
    }
  }
}

TGFX_TEST(FilterTest, FragmentProcessorFillRTBudgetEntry) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto deviceLimit = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (deviceLimit < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  // Uniform color arithmetic gives an exact pixel oracle regardless of sampling grid order.
  auto base = MakeSolidImage(context, 32, 32, Color::FromRGBA(10, 20, 30, 255));
  auto overlayImage = MakeSolidImage(context, Color::FromRGBA(2, 3, 4, 255));
  auto overlayShader =
      Shader::MakeImageShader(overlayImage, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  std::vector<std::shared_ptr<ImageFilter>> filters;
  const size_t layers = deviceLimit + 6;
  for (size_t i = 0; i < layers; ++i) {
    filters.push_back(ImageFilter::Blend(BlendMode::PlusLighter, overlayShader));
  }
  auto filtered = base->makeWithFilter(ImageFilter::Compose(std::move(filters)));
  ASSERT_NE(filtered, nullptr);

  auto fp = FragmentProcessor::Make(filtered, FPArgs(context, 0, Rect::MakeWH(32.0f, 32.0f), 1.0f),
                                    SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                    SrcRectConstraint::Fast);
  ASSERT_NE(fp, nullptr);
  const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
  auto target = RenderTargetProxy::Make(context, 32, 32, false, 1, false, ImageOrigin::TopLeft,
                                        BackingFit::Exact);
  ASSERT_NE(target, nullptr);
  EXPECT_TRUE(context->drawingManager()->fillRTWithFP(target, std::move(fp), 0));
  const auto tasksAfter = context->drawingManager()->pendingRenderTaskCount();
  EXPECT_GT(tasksAfter, tasksBefore + 1U) << "fillRTWithFP should enqueue budget offscreen bakes";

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

TGFX_TEST(FilterTest, FragmentProcessorCandidateRetry) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  if (context->shaderCaps()->maxFragmentSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  // A higher-cost candidate on an unverified path (Strict constraint) is skipped for a legal one.
  auto base = MakeSolidImage(context, 32, 32, Color::FromRGBA(50, 100, 150, 255));
  auto candidateA = MakeBudgetImage(context, base, 0.0f, 7);
  auto candidateB = MakeBudgetImage(context, base, 0.0f, 6);
  ASSERT_NE(candidateA, nullptr);
  ASSERT_NE(candidateB, nullptr);

  SamplingArgs strictArgs(TileMode::Clamp, TileMode::Clamp,
                          SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                          SrcRectConstraint::Strict);
  strictArgs.sampleArea = Rect::MakeXYWH(0.0f, 0.0f, 32.0f, 32.0f);

  auto fpA = FragmentProcessor::Make(candidateA, FPArgs(context, 0, Rect::MakeWH(32, 32), 1.0f),
                                     strictArgs, nullptr);
  auto fpB = FragmentProcessor::Make(
      candidateB, FPArgs(context, 0, Rect::MakeWH(32, 32), 1.0f),
      SamplingArgs(TileMode::Clamp, TileMode::Clamp,
                   SamplingOptions(FilterMode::Nearest, MipmapMode::None), SrcRectConstraint::Fast),
      nullptr);
  ASSERT_NE(fpA, nullptr);
  ASSERT_NE(fpB, nullptr);

  auto* allocator = context->drawingAllocator();
  auto provider = RectsVertexProvider::MakeFrom(allocator, Rect::MakeWH(32, 32), AAType::None);
  auto op = RectDrawOp::Make(context, std::move(provider), RenderFlags::DisableAsyncTask);
  op->addColorFP(std::move(fpA));
  op->addColorFP(std::move(fpB));
  op->setBlendMode(BlendMode::Src);

  const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
  ASSERT_TRUE(context->drawingManager()->checkDrawOpSamplerBudget(op.get(), 0, 8));
  EXPECT_EQ(DrawOpColorSamplers(op.get()), 8U);
  EXPECT_EQ(context->drawingManager()->pendingRenderTaskCount() - tasksBefore, 1U);
}

TGFX_TEST(FilterTest, FragmentProcessorLargestCandidateFirst) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeBlurSource(context);
  auto imageA = MakeBudgetImage(context, source, 0.0f, 8);
  auto imageB = MakeBudgetImage(context, source, 0.0f, 4);
  auto imageC = MakeBudgetImage(context, source, 0.0f, 3);
  ASSERT_NE(imageA, nullptr);
  ASSERT_NE(imageB, nullptr);
  ASSERT_NE(imageC, nullptr);

  // Costs in tree order are 4, 3, 8: largest-first bakes cost 8 once, leaving 4 + 3 + 1 = 8 <= 9.
  // Picking the first legal candidate would need more splits and a different sampler count.
  std::vector<PlacementPtr<FragmentProcessor>> fps;
  for (const auto& img : {imageB, imageC, imageA}) {
    auto fp = FragmentProcessor::Make(img, FPArgs(context, 0, Rect::MakeWH(32, 32), 1.0f),
                                      SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                      SrcRectConstraint::Fast);
    ASSERT_NE(fp, nullptr);
    fps.push_back(std::move(fp));
  }

  auto* allocator = context->drawingAllocator();
  auto provider = RectsVertexProvider::MakeFrom(allocator, Rect::MakeWH(32, 32), AAType::None);
  auto op = RectDrawOp::Make(context, std::move(provider), RenderFlags::DisableAsyncTask);
  for (auto& fp : fps) {
    op->addColorFP(std::move(fp));
  }
  op->setBlendMode(BlendMode::Src);

  const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
  ASSERT_TRUE(context->drawingManager()->checkDrawOpSamplerBudget(op.get(), 0, 9));
  EXPECT_EQ(DrawOpColorSamplers(op.get()), 8U);
  EXPECT_EQ(context->drawingManager()->pendingRenderTaskCount() - tasksBefore, 1U);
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
    auto processor = FragmentProcessor::Make(
        first->image, FPArgs(context, 0, Rect::MakeWH(Width, Height), 1.0f),
        SamplingOptions(FilterMode::Nearest, MipmapMode::None), SrcRectConstraint::Fast);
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
}

TGFX_TEST(FilterTest, FragmentProcessorInitialTextureSamplerCount) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  const EncodedFormat encodedFormats[] = {EncodedFormat::PNG, EncodedFormat::JPEG,
                                          EncodedFormat::WEBP};
  for (auto format : encodedFormats) {
    auto image = MakeEncodedTestImage(context, format);
    ASSERT_NE(image, nullptr);
    CheckInitialSamplerCount(context, image, 1U);
  }

  auto nv12Holder = MakeTestYUVImage(16, 16, false, 100, 128, 128);
  auto i420Holder = MakeTestYUVImage(16, 16, true, 100, 180, 60);
  ASSERT_NE(nv12Holder->image, nullptr);
  ASSERT_NE(i420Holder->image, nullptr);
  // BufferImage-backed NV12 and I420 images take the ImageBuffer planeCount() path.
  CheckInitialSamplerCount(context, nv12Holder->image, 2U);
  CheckInitialSamplerCount(context, i420Holder->image, 3U);

  // Custom generators returning multi-plane buffers take the ImageGenerator::planeCount() path.
  auto nv12GenImage = Image::MakeFrom(std::make_shared<CustomPlaneGenerator>(false));
  auto i420GenImage = Image::MakeFrom(std::make_shared<CustomPlaneGenerator>(true));
  ASSERT_NE(nv12GenImage, nullptr);
  ASSERT_NE(i420GenImage, nullptr);
  CheckInitialSamplerCount(context, nv12GenImage, 2U);
  CheckInitialSamplerCount(context, i420GenImage, 3U);
}

TGFX_TEST(FilterTest, FragmentProcessorProviderVariantBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  auto variantBase = MakeSolidImage(context, 32, 32, Color::FromRGBA(200, 50, 50, 255));
  auto variant = MakeBudgetImage(context, variantBase, 0.0f, 6);
  ASSERT_NE(variant, nullptr);
  auto providerImage = Image::MakeFrom(std::make_shared<FixedImageProvider>(16, 16, variant));
  ASSERT_NE(providerImage, nullptr);

  FPArgs args(context, 0, Rect::MakeWH(16.0f, 16.0f), 1.0f);
  auto fp = FragmentProcessor::Make(providerImage, args,
                                    SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                    SrcRectConstraint::Fast);
  ASSERT_NE(fp, nullptr);
  const auto* info = fp->getImageSamplingInfo();
  ASSERT_NE(info, nullptr);
  // Inner variant sampling context (32x32 and 2x UV) must win over outer 16x16 provider context.
  EXPECT_EQ(info->image->width(), 32);
  ASSERT_TRUE(info->uvMatrix.has_value());
  const Point mapped = info->uvMatrix->mapXY(4.0f, 4.0f);
  EXPECT_NEAR(mapped.x, 8.0f, 0.01f);
  EXPECT_NEAR(mapped.y, 8.0f, 0.01f);

  auto second = FragmentProcessor::Make(providerImage, args,
                                        SamplingOptions(FilterMode::Nearest, MipmapMode::None),
                                        SrcRectConstraint::Fast);
  ASSERT_NE(second, nullptr);
  auto* allocator = context->drawingAllocator();
  auto provider = RectsVertexProvider::MakeFrom(allocator, Rect::MakeWH(16, 16), AAType::None);
  auto op = RectDrawOp::Make(context, std::move(provider), RenderFlags::DisableAsyncTask);
  op->addColorFP(std::move(fp));
  op->addColorFP(std::move(second));
  op->setBlendMode(BlendMode::Src);

  const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
  ASSERT_TRUE(context->drawingManager()->checkDrawOpSamplerBudget(op.get(), 0, 8));
  EXPECT_GT(context->drawingManager()->pendingRenderTaskCount(), tasksBefore);
  EXPECT_LE(DrawOpColorSamplers(op.get()), 8U);
}

TGFX_TEST(FilterTest, FragmentProcessorAsyncShapeReservation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto largeShape = MakeRectShapeForBudget(200.0f);
  auto smallShape = MakeRectShapeForBudget(50.0f);
  auto largeProxy = MakeShapeProxyForBudget(context, largeShape, 200.0f);
  {
    auto largeOp = ShapeDrawOp::Make(largeProxy, PMColor::White(), Matrix::I(), AAType::Coverage);
    ASSERT_NE(largeOp, nullptr);
    EXPECT_EQ(largeOp->extraSamplerCount(), 1U);
  }
  auto smallProxy = MakeShapeProxyForBudget(context, smallShape, 50.0f);
  ASSERT_NE(smallProxy, nullptr);
  {
    auto smallOp = ShapeDrawOp::Make(smallProxy, PMColor::White(), Matrix::I(), AAType::Coverage);
    ASSERT_NE(smallOp, nullptr);
    EXPECT_EQ(smallOp->extraSamplerCount(), 1U);
  }

  ASSERT_TRUE(context->flushAndSubmit(true));
  ASSERT_NE(largeProxy->getTriangles(), nullptr);
  ASSERT_NE(largeProxy->getTextureProxy(), nullptr);
  EXPECT_EQ(largeProxy->extraSamplerCount(), 0U);
  EXPECT_EQ(smallProxy->extraSamplerCount(), 1U);
  EXPECT_EQ(MakeShapeProxyForBudget(context, largeShape, 200.0f)->extraSamplerCount(), 0U);
  EXPECT_EQ(MakeShapeProxyForBudget(context, smallShape, 50.0f)->extraSamplerCount(), 1U);
}

// Both color and coverage FP trees participate in budget splitting; pixel results must survive.
TGFX_TEST(FilterTest, FragmentProcessorCoverageBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  if (maxSamplers < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  // Part 1: color is near budget and mask alone fits the device budget; together they exceed it.
  auto source = MakeBudgetSource(context);
  auto shaderImage = MakeBudgetImage(context, source, 0.0f, maxSamplers - 1);
  auto maskImage = MakeBudgetImage(context, source, 0.0f, maxSamplers);
  ASSERT_NE(shaderImage, nullptr);
  ASSERT_NE(maskImage, nullptr);

  constexpr int Size = 64;
  Paint paint;
  paint.setColor(Color::White());
  paint.setAntiAlias(false);
  paint.setShader(Shader::MakeImageShader(shaderImage, TileMode::Clamp, TileMode::Clamp,
                                          SamplingOptions(FilterMode::Linear, MipmapMode::None)));
  paint.setMaskFilter(MaskFilter::MakeShader(
      Shader::MakeImageShader(maskImage, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Linear, MipmapMode::None))));
  auto actual = DrawRectWithPaintRGBA(context, Rect::MakeWH(Size, Size), paint, Size, Size);
  ASSERT_EQ(actual.size(), static_cast<size_t>(Size * Size * 4));
  EXPECT_GT(CountVisiblePixels(actual), 0U);
  auto expected = RenderImagePixels(context, source, Size, Size);
  ASSERT_EQ(expected.size(), actual.size());
  EXPECT_GT(CountVisiblePixels(expected), 0U);
  EXPECT_LE(MaxPixelDifference(actual, expected), 2);

  // Part 2: color uses only one sampler; two chained Mono Noise filters in the mask exceed budget.
  auto whiteContent = MakeSolidImage(context, 32, 32, Color::White());
  auto noiseMask = MakeSolidImage(context, 32, 32, Color::White());
  ASSERT_NE(whiteContent, nullptr);
  ASSERT_NE(noiseMask, nullptr);
  for (int i = 0; i < 2; ++i) {
    auto nf = NoiseFilter::MakeMono(5.0f, 0.4f + static_cast<float>(i) * 0.1f,
                                    Color::FromRGBA(255, 0, 0, 128), 42.0f + static_cast<float>(i),
                                    BlendMode::SrcOver);
    noiseMask = nf->filterImage(noiseMask, 1.0f, Rect::MakeWH(32, 32));
    ASSERT_NE(noiseMask, nullptr);
  }

  Paint maskPaint;
  maskPaint.setAntiAlias(false);
  maskPaint.setShader(
      Shader::MakeImageShader(whiteContent, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Nearest, MipmapMode::None)));
  maskPaint.setMaskFilter(MaskFilter::MakeShader(
      Shader::MakeImageShader(noiseMask, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Nearest, MipmapMode::None))));
  auto maskPixels = DrawRectWithPaintRGBA(context, Rect::MakeWH(32, 32), maskPaint, 32, 32);
  ASSERT_EQ(maskPixels.size(), static_cast<size_t>(32 * 32 * 4));
  EXPECT_GT(CountVisiblePixels(maskPixels), 100U);
}

TGFX_TEST(FilterTest, FragmentProcessorClampAndDecalWindow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto deviceLimit = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (deviceLimit < 8) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }

  // Two-tone source so window placement errors are visible; map drawRect into [10, 42] of the
  // 64x64 source so FilterImage stays inline and budget splitting must choose its boundaries.
  auto surface = Surface::Make(context, 64, 64);
  surface->getCanvas()->clear(Color::FromRGBA(40, 80, 160, 255));
  Paint redPaint;
  redPaint.setColor(Color::FromRGBA(200, 30, 20, 255));
  surface->getCanvas()->drawRect(Rect::MakeXYWH(24, 0, 40, 64), redPaint);
  auto source = surface->makeImageSnapshot();

  auto overlayImage = MakeSolidImage(context, Color::FromRGBA(2, 4, 6, 255));
  auto overlayShader =
      Shader::MakeImageShader(overlayImage, TileMode::Clamp, TileMode::Clamp,
                              SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  std::vector<std::shared_ptr<ImageFilter>> filters;
  for (int i = 0; i < 10; ++i) {
    filters.push_back(ImageFilter::Blend(BlendMode::PlusLighter, overlayShader));
  }
  auto filtered = source->makeWithFilter(ImageFilter::Compose(std::move(filters)));
  ASSERT_NE(filtered, nullptr);

  // Map [0,32] to [10,42] in source coordinates (origin +10, +4 inside source).
  Matrix uv = Matrix::MakeTrans(10.0f, 4.0f);
  // Reference stays inline under full device budget.
  auto refFP = FragmentProcessor::Make(
      filtered, FPArgs(context, 0, Rect::MakeWH(32.0f, 32.0f), 1.0f),
      SamplingOptions(FilterMode::Nearest, MipmapMode::None), SrcRectConstraint::Fast, &uv);
  ASSERT_NE(refFP, nullptr);
  auto refOp = MakeRectBudgetDrawOp(context, std::move(refFP), 32, 32);
  const auto refTasksBefore = context->drawingManager()->pendingRenderTaskCount();
  ASSERT_TRUE(context->drawingManager()->checkDrawOpSamplerBudget(refOp.get(), 0, deviceLimit));
  EXPECT_EQ(context->drawingManager()->pendingRenderTaskCount(), refTasksBefore);
  auto expected = RenderDrawOpPixels(context, std::move(refOp), 32, 32);
  ASSERT_EQ(expected.size(), static_cast<size_t>(32 * 32 * 4));

  // Forced-budget pass must split into offscreen bakes and stay within the limit, with matching pixels.
  auto splitFP = FragmentProcessor::Make(
      filtered, FPArgs(context, 0, Rect::MakeWH(32.0f, 32.0f), 1.0f),
      SamplingOptions(FilterMode::Nearest, MipmapMode::None), SrcRectConstraint::Fast, &uv);
  ASSERT_NE(splitFP, nullptr);
  auto op = MakeRectBudgetDrawOp(context, std::move(splitFP), 32, 32);
  const size_t limit = 8;
  const auto tasksBefore = context->drawingManager()->pendingRenderTaskCount();
  ASSERT_TRUE(context->drawingManager()->checkDrawOpSamplerBudget(op.get(), 0, limit));
  EXPECT_GT(context->drawingManager()->pendingRenderTaskCount(), tasksBefore);
  EXPECT_LE(DrawOpColorSamplers(op.get()), limit);
  auto pixels = RenderDrawOpPixels(context, std::move(op), 32, 32);
  ASSERT_EQ(pixels.size(), expected.size());
  EXPECT_LE(MaxPixelDifference(pixels, expected), 2);
  // Source boundary is at x=24 -> local draw x=14. Interior left is blue-ish, right is red-ish.
  const auto leftPx = static_cast<size_t>((16 * 32 + 6) * 4);
  const auto rightPx = static_cast<size_t>((16 * 32 + 22) * 4);
  EXPECT_GT(pixels[leftPx + 2], pixels[leftPx]);
  EXPECT_GT(pixels[rightPx], pixels[rightPx + 2]);

  // Decal: inside 16x16 source visible, outside source transparent (also outside draw rect).
  auto decalSource = MakeSolidImage(context, 16, 16, Color::FromRGBA(20, 30, 40, 255));
  Paint decalPaint;
  decalPaint.setAntiAlias(false);
  decalPaint.setShader(
      Shader::MakeImageShader(decalSource, TileMode::Decal, TileMode::Decal,
                              SamplingOptions(FilterMode::Nearest, MipmapMode::None)));
  auto decalPixels =
      DrawRectWithPaintRGBA(context, Rect::MakeXYWH(4.0f, 4.0f, 24.0f, 24.0f), decalPaint, 32, 32);
  ASSERT_EQ(decalPixels.size(), static_cast<size_t>(32 * 32 * 4));
  const auto inside = static_cast<size_t>((10 * 32 + 10) * 4);
  EXPECT_NEAR(static_cast<int>(decalPixels[inside]), 20, 1);
  EXPECT_NEAR(static_cast<int>(decalPixels[inside + 1]), 30, 1);
  EXPECT_NEAR(static_cast<int>(decalPixels[inside + 2]), 40, 1);
  EXPECT_EQ(decalPixels[inside + 3], 255U);
  const auto outsideInRect = static_cast<size_t>((25 * 32 + 25) * 4);
  EXPECT_EQ(decalPixels[outsideInRect + 3], 0U);
  const auto outsideDraw = static_cast<size_t>((2 * 32 + 2) * 4);
  EXPECT_EQ(decalPixels[outsideDraw + 3], 0U);
}

TGFX_TEST(FilterTest, FragmentProcessorDropShadowBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto maxSamplers = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (maxSamplers < 4) {
    GTEST_SKIP() << "Backend sampler budget is too small for this test.";
  }
  auto source = MakeSolidImage(context, 16, 16, Color::FromRGBA(255, 0, 0, 255));
  auto awayImage =
      source->makeWithFilter(ImageFilter::DropShadow(100.0f, 0.0f, 1.0f, 1.0f, Color::Black()));
  constexpr int Size = 32;
  auto surface = Surface::Make(context, Size, Size);
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());
  canvas->save();
  canvas->clipRect(Rect::MakeWH(16, 16), false);
  canvas->drawImage(awayImage, 0.0f, 0.0f, SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  canvas->restore();
  auto pixels = FlushAndReadPixels(context, surface.get());
  ASSERT_EQ(pixels.size(), static_cast<size_t>(Size * Size * 4));
  const auto center = static_cast<size_t>((8 * Size + 8) * 4);
  EXPECT_EQ(pixels[center], 255U);
  EXPECT_EQ(pixels[center + 3], 255U);

  auto overlapImage =
      source->makeWithFilter(ImageFilter::DropShadow(2.0f, 2.0f, 1.0f, 1.0f, Color::Black()));
  auto blockerShader = MakeBudgetTestShader(context, MakeSolidImage(context, Color::White()),
                                            static_cast<int>(maxSamplers));
  auto blockerMask = MaskFilter::MakeShader(std::move(blockerShader));
  auto blockedSurface = Surface::Make(context, Size, Size);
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

TGFX_TEST(FilterTest, FragmentProcessorFanoutAndOffscreenBudgets) {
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
  ASSERT_EQ(pixels.size(), static_cast<size_t>(32 * 32 * 4));
  EXPECT_GT(CountVisiblePixels(pixels), 0U);
  EXPECT_LE(MaxPixelDifference(pixels, expected), 2);

  // Sequential offscreen fills get independent budgets and identical results.
  auto material = MakeBudgetImage(context, MakeSolidImage(context, Color::White()), 0.0f, 8);
  auto rt1 = RenderTargetProxy::Make(context, 16, 16, false, 1, false, ImageOrigin::TopLeft,
                                     BackingFit::Exact);
  auto rt2 = RenderTargetProxy::Make(context, 16, 16, false, 1, false, ImageOrigin::TopLeft,
                                     BackingFit::Exact);
  ASSERT_NE(rt1, nullptr);
  ASSERT_NE(rt2, nullptr);
  auto passFP1 = FragmentProcessor::Make(
      material, FPArgs(context, 0, Rect::MakeWH(16.0f, 16.0f), 1.0f),
      SamplingOptions(FilterMode::Nearest, MipmapMode::None), SrcRectConstraint::Fast);
  auto passFP2 = FragmentProcessor::Make(
      material, FPArgs(context, 0, Rect::MakeWH(16.0f, 16.0f), 1.0f),
      SamplingOptions(FilterMode::Nearest, MipmapMode::None), SrcRectConstraint::Fast);
  EXPECT_TRUE(context->drawingManager()->fillRTWithFP(rt1, std::move(passFP1), 0));
  EXPECT_TRUE(context->drawingManager()->fillRTWithFP(rt2, std::move(passFP2), 0));
  auto p1 = ReadRenderTarget(context, rt1);
  auto p2 = ReadRenderTarget(context, rt2);
  ASSERT_EQ(p1.size(), static_cast<size_t>(16 * 16 * 4));
  ASSERT_EQ(p2.size(), p1.size());
  EXPECT_LE(MaxPixelDifference(p1, p2), 1);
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
  Paint paint;
  paint.setAntiAlias(false);
  paint.setShader(Shader::MakeImageShader(filtered, TileMode::Clamp, TileMode::Clamp,
                                          SamplingOptions(FilterMode::Nearest, MipmapMode::None)));
  auto surface = Surface::Make(context, 16, 16);
  auto canvas = surface->getCanvas();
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
  const auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
  auto whiteImage = MakeSolidImage(context, Color::White());
  auto greenImage = MakeSolidImage(context, Color::FromRGBA(0, 255, 0));
  auto impossibleImage = MakeBudgetImage(context, whiteImage, 0.0f, maxSamplers + 2);
  ASSERT_NE(impossibleImage, nullptr);
  auto filtered = impossibleImage->makeWithFilter(
      ImageFilter::Blend(BlendMode::SrcOver, Shader::MakeImageShader(greenImage)));
  ASSERT_NE(filtered, nullptr);

  constexpr int Size = 16;
  auto surface = Surface::Make(context, Size, Size);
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

TGFX_TEST(FilterTest, FilterImageInputColorMatchesTexture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  // Non-alpha-only path: inline filter must apply the ColorMatrix before paint alpha, just like
  // makeTextureImage() does, rather than feeding paint alpha into the matrix.
  std::array<float, 20> doubleAlpha = {
      1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f,
  };
  auto matrixFilter = ImageFilter::ColorFilter(ColorFilter::Matrix(doubleAlpha));
  ASSERT_NE(matrixFilter, nullptr);
  auto blue = MakeSolidImage(context, 16, 16, Color::FromRGBA(0, 0, 255, 255));
  ASSERT_NE(blue, nullptr);
  auto filteredBlue = blue->makeWithFilter(matrixFilter);
  ASSERT_NE(filteredBlue, nullptr);
  auto textureBlue = filteredBlue->makeTextureImage(context);
  ASSERT_NE(textureBlue, nullptr);

  Paint halfAlphaPaint;
  halfAlphaPaint.setColor(Color::White());
  halfAlphaPaint.setAlpha(0.5f);
  auto directBlue = DrawImageWithPaintRGBA(context, filteredBlue, halfAlphaPaint);
  auto bakedBlue = DrawImageWithPaintRGBA(context, textureBlue, halfAlphaPaint);
  ASSERT_EQ(directBlue.size(), static_cast<size_t>(16 * 16 * 4));
  ASSERT_EQ(bakedBlue.size(), directBlue.size());
  EXPECT_LE(MaxPixelDifference(directBlue, bakedBlue), 1);
  const auto center = static_cast<size_t>((8 * 16 + 8) * 4);
  EXPECT_NEAR(static_cast<int>(directBlue[center]), 0, 1);
  EXPECT_NEAR(static_cast<int>(directBlue[center + 1]), 0, 1);
  EXPECT_NEAR(static_cast<int>(directBlue[center + 2]), 128, 2);
  EXPECT_NEAR(static_cast<int>(directBlue[center + 3]), 128, 2);

  // Alpha-only path: filter produces alpha and external paint color multiplies it.
  std::vector<uint8_t> alphaBytes(16 * 16, 128);
  auto alphaInfo = ImageInfo::Make(16, 16, ColorType::ALPHA_8, AlphaType::Premultiplied);
  auto alphaImage =
      Image::MakeFrom(alphaInfo, Data::MakeWithCopy(alphaBytes.data(), alphaBytes.size()));
  ASSERT_NE(alphaImage, nullptr);
  ASSERT_TRUE(alphaImage->isAlphaOnly());
  auto filteredAlpha = alphaImage->makeWithFilter(matrixFilter);
  ASSERT_NE(filteredAlpha, nullptr);
  auto textureAlpha = filteredAlpha->makeTextureImage(context);
  ASSERT_NE(textureAlpha, nullptr);

  Paint redPaint;
  redPaint.setColor(Color::FromRGBA(255, 0, 0, 255));
  redPaint.setAlpha(0.75f);
  auto directAlpha = DrawImageWithPaintRGBA(context, filteredAlpha, redPaint);
  auto bakedAlpha = DrawImageWithPaintRGBA(context, textureAlpha, redPaint);
  ASSERT_EQ(directAlpha.size(), static_cast<size_t>(16 * 16 * 4));
  ASSERT_EQ(bakedAlpha.size(), directAlpha.size());
  EXPECT_LE(MaxPixelDifference(directAlpha, bakedAlpha), 1);
  EXPECT_NEAR(static_cast<int>(directAlpha[center]), 191, 2);
  EXPECT_NEAR(static_cast<int>(directAlpha[center + 1]), 0, 1);
  EXPECT_NEAR(static_cast<int>(directAlpha[center + 2]), 0, 1);
  EXPECT_NEAR(static_cast<int>(directAlpha[center + 3]), 191, 2);
}

}  // namespace tgfx
