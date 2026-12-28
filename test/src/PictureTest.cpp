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

#include "core/PictureRecords.h"
#include "core/images/RasterizedImage.h"
#include "core/images/SubsetImage.h"
#include "core/images/TextureImage.h"
#include "core/shaders/TextureGrainNoiseShader.h"
#include "gpu/ops/ShapeDrawOp.h"
#include "gpu/tasks/OpsRenderTask.h"
#include "gtest/gtest.h"
#include "layers/MaskContext.h"
#include "layers/shaders/RRectBlurShader.h"
#include "layers/shaders/RRectInnerShadowShader.h"
#include "tgfx/core/Bitmap.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/ColorSpace.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageProvider.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/RRect.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/TextBlob.h"
#include "utils/TestUtils.h"

namespace tgfx {
#ifdef TGFX_TEST_ACCESS_PRIVATE
static UniqueKey RasterKey(const std::shared_ptr<Picture>& picture, int width = 128,
                           const Matrix* matrix = nullptr,
                           std::shared_ptr<ColorSpace> colorSpace = nullptr) {
  auto image = Image::MakeFrom(picture, width, 128, matrix, std::move(colorSpace));
  return std::static_pointer_cast<RasterizedImage>(image->makeRasterized())->getTextureKey();
}

static UniqueKey FilterKey(const std::shared_ptr<Image>& source,
                           std::shared_ptr<ImageFilter> filter, const Rect* clipRect = nullptr) {
  auto image = source->makeWithFilter(std::move(filter), nullptr, clipRect);
  return image ? image->getImageKey() : UniqueKey{};
}

static std::shared_ptr<Picture> RecordVectorPicture(Color color = Color::Red(), float shift = 0,
                                                    float clipWidth = 110, float strokeWidth = 3,
                                                    float conicWeight = 0.7f) {
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  canvas->translate(shift, 0);
  canvas->clipRect(Rect::MakeWH(clipWidth, 100.f));
  Paint paint;
  paint.setColor(color);
  canvas->drawRRect(RRect::MakeRectXY(Rect::MakeWH(80, 60), 9, 7, 0.3f), paint);
  Path path;
  path.moveTo(0, 0);
  path.lineTo(60, 10);
  path.quadTo(80, 30, 50, 70);
  path.conicTo(30, 90, 0, 60, conicWeight);
  path.cubicTo(-20, 40, -10, 10, 0, 0);
  path.close();
  canvas->drawPath(path, paint);
  canvas->clipPath(path);
  paint.setStyle(PaintStyle::Stroke);
  paint.setStroke(Stroke(strokeWidth, LineCap::Round, LineJoin::Bevel, 3.f));
  canvas->drawPath(path, paint);
  return recorder.finishRecordingAsPicture();
}

static std::shared_ptr<Picture> RecordParent(const std::shared_ptr<Picture>& child,
                                             std::shared_ptr<ImageFilter> filter = nullptr) {
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  canvas->drawPicture(child);
  Paint paint;
  paint.setAlpha(0.75f);
  paint.setImageFilter(std::move(filter));
  canvas->drawPicture(child, nullptr, &paint);
  return recorder.finishRecordingAsPicture();
}

class UnsupportedRuntimeEffect : public RuntimeEffect {
 protected:
  bool onDraw(CommandEncoder*, const std::vector<std::shared_ptr<Texture>>&,
              std::shared_ptr<Texture>, const Point&) const override {
    return false;
  }
};

static std::shared_ptr<ImageFilter> UnsupportedImageFilter() {
  return ImageFilter::Runtime(std::make_shared<UnsupportedRuntimeEffect>());
}

TGFX_TEST(PictureTest, ContentKeyReuse) {
  auto first = RecordVectorPicture();
  auto second = RecordVectorPicture();
  EXPECT_EQ(first->contentHash.load(), nullptr);
  auto raster = Image::MakeFrom(first, 128, 128)->makeRasterized();
  EXPECT_EQ(first->contentHash.load(), nullptr);
  auto key = std::static_pointer_cast<RasterizedImage>(raster)->getTextureKey();
  ASSERT_FALSE(key.empty());
  EXPECT_NE(first->contentHash.load(), nullptr);
  auto image = Image::MakeFrom(first, 128, 128);
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(image->getImageKey(), key);
  EXPECT_EQ(key, RasterKey(second));
  EXPECT_EQ(key, RasterKey(first, 128, &Matrix::I()));
  EXPECT_EQ(RasterKey(RecordParent(first)), RasterKey(RecordParent(second)));
  EXPECT_NE(RasterKey(RecordParent(first)),
            RasterKey(RecordParent(RecordVectorPicture(Color::Blue()))));
}

TGFX_TEST(PictureTest, SharedPictureDrawCount) {
  // Each level references the same child twice. A wrapped count could trigger single-draw
  // optimizations or bypass the mask extraction budget for a very large subtree.
  PictureRecorder recorder;
  recorder.beginRecording()->drawRect(Rect::MakeWH(20, 20), Paint());
  auto picture = recorder.finishRecordingAsPicture();
  for (int i = 0; i < 32; ++i) {
    auto canvas = recorder.beginRecording();
    canvas->drawPicture(picture);
    canvas->drawPicture(picture);
    picture = recorder.finishRecordingAsPicture();
  }
  EXPECT_EQ(picture->drawCount, UINT32_MAX);
  EXPECT_EQ(RasterKey(picture), RasterKey(picture));
}

TGFX_TEST(PictureTest, ContentKeyIsolation) {
  auto picture = RecordVectorPicture();
  auto key = RasterKey(picture);
  auto red = Color::Red();
  EXPECT_NE(key, RasterKey(RecordVectorPicture(Color::Blue())));
  EXPECT_NE(key, RasterKey(RecordVectorPicture(red, 3)));
  EXPECT_NE(key, RasterKey(RecordVectorPicture(red, 0, 50)));
  EXPECT_NE(key, RasterKey(RecordVectorPicture(red, 0, 110, 2)));
  EXPECT_NE(key, RasterKey(RecordVectorPicture(red, 0, 110, 3, 0.9f)));
  EXPECT_NE(key, RasterKey(picture, 64));
  auto matrix = Matrix::MakeScale(0.5f);
  EXPECT_NE(key, RasterKey(picture, 128, &matrix));
  auto srgb = ColorSpace::SRGB();
  auto p3 = ColorSpace::DisplayP3();
  EXPECT_NE(RasterKey(picture, 128, nullptr, srgb), RasterKey(picture, 128, nullptr, p3));
  auto image = Image::MakeFrom(picture, 128, 128, nullptr, p3);
  EXPECT_EQ(image->makeScaled(64, 64)->colorSpace(), p3);
  EXPECT_EQ(image->makeMipmapped(true)->colorSpace(), p3);
  auto raster = std::static_pointer_cast<RasterizedImage>(image->makeRasterized());
  auto mip = std::static_pointer_cast<RasterizedImage>(raster->makeMipmapped(true));
  EXPECT_NE(raster->getTextureKey(), mip->getTextureKey());
  EXPECT_NE(raster->getTextureKey(), raster->getTextureKey(0.5f));
  UniqueKey storage;
  const auto& lookup = raster->getTextureKeyForLookup(&storage);
  EXPECT_EQ(&lookup, &raster->baseKey());
  EXPECT_TRUE(storage.empty());
  EXPECT_EQ(lookup, raster->getTextureKey());
  UniqueKey mipStorage;
  const auto& mipLookup = mip->getTextureKeyForLookup(&mipStorage);
  EXPECT_EQ(&mipLookup, &mipStorage);
  EXPECT_EQ(mipLookup, mip->getTextureKey());
  UniqueKey scaleStorage;
  const auto& scaleLookup = raster->getTextureKeyForLookup(&scaleStorage, 0.5f);
  EXPECT_EQ(&scaleLookup, &scaleStorage);
  EXPECT_EQ(scaleLookup, raster->getTextureKey(0.5f));
}

TGFX_TEST(PictureTest, ContentKeyPathVerbs) {
  auto record = [](float x) {
    Path path;
    path.moveTo(0, 0);
    path.lineTo(10, 20);
    path.lineTo(30, 0);
    path.close();
    // A trailing move changes the path bounds even though playback iteration drops it.
    path.moveTo(x, 50);
    PictureRecorder recorder;
    recorder.beginRecording()->drawPath(path, Paint());
    return recorder.finishRecordingAsPicture();
  };
  EXPECT_EQ(RasterKey(record(40)), RasterKey(record(40)));
  EXPECT_NE(RasterKey(record(40)), RasterKey(record(80)));
}

static std::shared_ptr<Picture> RecordImageDraw(const std::shared_ptr<Image>& image,
                                                const SamplingOptions& sampling = {}) {
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  canvas->drawRect(Rect::MakeWH(8, 8), Paint());
  canvas->drawImage(image, sampling);
  return recorder.finishRecordingAsPicture();
}

TGFX_TEST(PictureTest, ContentKeyUnsupportedFallback) {
  Bitmap bitmap(4, 4, false, false);
  auto bitmapImage = Image::MakeFrom(bitmap);
  ASSERT_NE(bitmapImage, nullptr);
  auto image = bitmapImage->makeWithFilter(UnsupportedImageFilter());
  ASSERT_NE(image, nullptr);
  auto picture = RecordImageDraw(image);
  auto pictureImage = Image::MakeFrom(picture, 128, 128);
  ASSERT_NE(pictureImage, nullptr);
  EXPECT_TRUE(pictureImage->getImageKey().empty());
  auto fallbackKey = RasterKey(picture);
  EXPECT_FALSE(fallbackKey.empty());
  EXPECT_NE(fallbackKey, RasterKey(picture));
  auto parent = RecordParent(picture);
  EXPECT_NE(RasterKey(parent), RasterKey(parent));

  // The same filter output can be shared once its owner explicitly rasterizes it.
  auto prepared = image->makeRasterized();
  EXPECT_EQ(RasterKey(RecordImageDraw(prepared)), RasterKey(RecordImageDraw(prepared)));

  auto filtered = RecordParent(RecordVectorPicture(), UnsupportedImageFilter());
  EXPECT_NE(RasterKey(filtered), RasterKey(filtered));

  // An opaque fill discards earlier unsupported records. Reusing the recorder must also start clean.
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  canvas->drawImage(image);
  canvas->clear(Color::White());
  auto cleared = recorder.finishRecordingAsPicture();
  recorder.beginRecording()->clear(Color::White());
  EXPECT_EQ(RasterKey(cleared), RasterKey(recorder.finishRecordingAsPicture()));
}

TGFX_TEST(PictureTest, ContentKeyImageReuse) {
  Bitmap bitmap(4, 4, false, false);
  auto image = Image::MakeFrom(bitmap);
  ASSERT_NE(image, nullptr);
  auto key = RasterKey(RecordImageDraw(image));
  EXPECT_FALSE(key.empty());
  EXPECT_EQ(key, RasterKey(RecordImageDraw(image)));
  auto other = Image::MakeFrom(Bitmap(4, 4, false, false));
  ASSERT_NE(other, nullptr);
  EXPECT_NE(key, RasterKey(RecordImageDraw(other)));

  auto pictureImage = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  auto equivalent = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  ASSERT_NE(pictureImage, nullptr);
  ASSERT_NE(equivalent, nullptr);
  auto plainKey = RasterKey(RecordImageDraw(pictureImage));
  EXPECT_FALSE(plainKey.empty());
  EXPECT_EQ(plainKey, RasterKey(RecordImageDraw(equivalent)));
  auto rasterized = pictureImage->makeRasterized();
  auto wrappedKey = RasterKey(RecordImageDraw(rasterized));
  EXPECT_NE(plainKey, wrappedKey);
  EXPECT_EQ(wrappedKey, RasterKey(RecordImageDraw(equivalent->makeRasterized())));
}

TGFX_TEST(PictureTest, ContentKeyImageState) {
  Bitmap bitmap(4, 4, false, false);
  auto image = Image::MakeFrom(bitmap);
  ASSERT_NE(image, nullptr);
  auto key = RasterKey(RecordImageDraw(image));
  auto mipmapped = image->makeMipmapped(true);
  ASSERT_NE(mipmapped, nullptr);
  auto mipKey = RasterKey(RecordImageDraw(mipmapped));
  EXPECT_NE(key, mipKey);
  EXPECT_EQ(mipKey, RasterKey(RecordImageDraw(mipmapped)));
  auto minKey =
      RasterKey(RecordImageDraw(image, SamplingOptions(FilterMode::Nearest, FilterMode::Linear)));
  auto magKey =
      RasterKey(RecordImageDraw(image, SamplingOptions(FilterMode::Linear, FilterMode::Nearest)));
  auto mipmapKey =
      RasterKey(RecordImageDraw(image, SamplingOptions(FilterMode::Linear, MipmapMode::None)));
  EXPECT_FALSE(minKey.empty());
  EXPECT_NE(key, minKey);
  EXPECT_NE(key, magKey);
  EXPECT_NE(key, mipmapKey);
  EXPECT_NE(minKey, magKey);
}

TGFX_TEST(PictureTest, ContentKeyImageRects) {
  Bitmap bitmap(32, 32, false, false);
  auto image = Image::MakeFrom(bitmap);
  ASSERT_NE(image, nullptr);
  auto rectKey = [&](const Rect& src, const Rect& dst,
                     SrcRectConstraint constraint = SrcRectConstraint::Fast,
                     const Rect* strictRect = nullptr) {
    PictureRecorder recorder;
    auto canvas = recorder.beginRecording();
    canvas->drawRect(Rect::MakeWH(8, 8), Paint());
    canvas->drawImageRect(image, src, dst, {}, nullptr, constraint, strictRect);
    return RasterKey(recorder.finishRecordingAsPicture());
  };
  auto src = Rect::MakeWH(16, 16);
  auto dst = Rect::MakeXYWH(8, 8, 16, 16);
  auto key = rectKey(src, dst);
  EXPECT_EQ(key, rectKey(src, dst));
  auto strict = rectKey(src, dst, SrcRectConstraint::Strict);
  EXPECT_NE(key, strict);
  auto bounds = Rect::MakeWH(24, 24);
  EXPECT_NE(strict, rectKey(src, dst, SrcRectConstraint::Strict, &bounds));

  // A scaled draw records the destination separately, without folding it into the matrix.
  auto scaled = Rect::MakeWH(32, 16);
  auto scaledKey = rectKey(src, scaled);
  EXPECT_EQ(scaledKey, rectKey(src, scaled));
  EXPECT_NE(scaledKey, rectKey(Rect::MakeXYWH(4, 0, 16, 16), scaled));
  EXPECT_NE(scaledKey, rectKey(src, Rect::MakeWH(24, 16)));
}

TGFX_TEST(PictureTest, ContentKeyFilterImage) {
  auto source = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  auto other = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  auto blur = ImageFilter::Blur(2, 3);
  auto key = FilterKey(source, blur);
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, FilterKey(other, ImageFilter::Blur(2, 3)));
  auto blue = Image::MakeFrom(RecordVectorPicture(Color::Blue()), 128, 128);
  EXPECT_NE(key, FilterKey(blue, blur));
  EXPECT_NE(key, FilterKey(source, ImageFilter::Blur(2, 3, TileMode::Clamp)));
  auto wrapped = FilterKey(source->makeRasterized(), blur);
  EXPECT_NE(key, wrapped);
  EXPECT_EQ(wrapped, FilterKey(other->makeRasterized(), blur));

  // Hold output dimensions fixed while varying crop origin or sigma.
  auto clip = Rect::MakeWH(64, 64);
  auto shifted = clip.makeOffset(8, 8);
  auto cropped = FilterKey(source, blur, &clip);
  ASSERT_FALSE(cropped.empty());
  EXPECT_EQ(cropped, FilterKey(other, blur, &clip));
  EXPECT_NE(cropped, FilterKey(source, blur, &shifted));
  EXPECT_NE(cropped, FilterKey(source, ImageFilter::Blur(3, 2), &clip));
  EXPECT_EQ(RasterKey(RecordImageDraw(source->makeWithFilter(blur))),
            RasterKey(RecordImageDraw(other->makeWithFilter(ImageFilter::Blur(2, 3)))));
}

TGFX_TEST(PictureTest, ContentKeyColorImageFilter) {
  auto source = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  ASSERT_NE(source, nullptr);
  auto key = [&](float threshold) {
    return FilterKey(source, ImageFilter::ColorFilter(ColorFilter::AlphaThreshold(threshold)));
  };
  ASSERT_FALSE(key(0.5f).empty());
  EXPECT_EQ(key(0.5f), key(0.5f));
  EXPECT_NE(key(0.5f), key(0.75f));
  auto luma = [] {
    return RecordParent(RecordVectorPicture(), ImageFilter::ColorFilter(ColorFilter::Luma()));
  };
  EXPECT_EQ(RasterKey(luma()), RasterKey(luma()));
}

TGFX_TEST(PictureTest, ContentKeyBlendImageFilter) {
  auto source = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  ASSERT_NE(source, nullptr);
  auto key = [&](BlendMode mode, const Color& color) {
    return FilterKey(source, ImageFilter::Blend(mode, Shader::MakeColorShader(color)));
  };
  auto red = key(BlendMode::SrcOver, Color::Red());
  ASSERT_FALSE(red.empty());
  EXPECT_EQ(red, key(BlendMode::SrcOver, Color::Red()));
  EXPECT_NE(red, key(BlendMode::Multiply, Color::Red()));
  EXPECT_NE(red, key(BlendMode::SrcOver, Color::Blue()));
  auto shader = Shader::MakeImageShader(source->makeWithFilter(UnsupportedImageFilter()));
  ASSERT_NE(shader, nullptr);
  auto unsupported = ImageFilter::Blend(BlendMode::SrcOver, shader);
  EXPECT_TRUE(FilterKey(source, unsupported).empty());
  auto picture = RecordParent(RecordVectorPicture(), unsupported);
  EXPECT_NE(RasterKey(picture), RasterKey(picture));
}

TGFX_TEST(PictureTest, ContentKeyShadow) {
  auto source = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  auto clip = Rect::MakeWH(64, 64);
  auto key = [&](const std::shared_ptr<ImageFilter>& filter) {
    return FilterKey(source, filter, &clip);
  };
  auto black = Color::Black();
  EXPECT_EQ(key(ImageFilter::DropShadow(0.0f, 5, 2, 3, black)),
            key(ImageFilter::DropShadow(-0.0f, 5, 2, 3, black)));
  auto drop = key(ImageFilter::DropShadow(4, 5, 2, 3, black));
  auto inner = key(ImageFilter::InnerShadow(4, 5, 2, 3, black));
  ASSERT_FALSE(drop.empty());
  ASSERT_FALSE(inner.empty());
  EXPECT_NE(drop, inner);
  EXPECT_EQ(drop, key(ImageFilter::DropShadow(4, 5, 2, 3, black)));
  EXPECT_NE(drop, key(ImageFilter::DropShadow(6, 5, 2, 3, black)));
  EXPECT_NE(drop, key(ImageFilter::DropShadow(4, 5, 3, 3, black)));
  EXPECT_NE(drop, key(ImageFilter::DropShadow(4, 5, 2, 3, Color::Red())));
  EXPECT_NE(drop, key(ImageFilter::DropShadowOnly(4, 5, 2, 3, black)));
  EXPECT_NE(inner, key(ImageFilter::InnerShadowOnly(4, 5, 2, 3, black)));
  EXPECT_NE(inner, key(ImageFilter::InnerShadow(4, 6, 2, 3, black)));
  EXPECT_NE(inner, key(ImageFilter::InnerShadow(4, 5, 2, 3, Color::Red())));
  auto hardShadow = key(ImageFilter::InnerShadow(4, 5, 0, 0, black));
  EXPECT_FALSE(hardShadow.empty());
  EXPECT_NE(inner, hardShadow);
  EXPECT_FALSE(key(ImageFilter::DropShadow(4, 5, 0, 0, black)).empty());
}

TGFX_TEST(PictureTest, ContentKeyComposeAndDrawLayer) {
  auto source = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  auto blur = ImageFilter::Blur(2, 3);
  auto shadow = ImageFilter::InnerShadow(1, 2, 0, 0, Color::Black());
  auto composed = ImageFilter::Compose(blur, shadow);
  auto reversed = ImageFilter::Compose(shadow, blur);
  auto key = FilterKey(source, composed);
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, source->makeWithFilter(blur)->makeWithFilter(shadow)->getImageKey());
  EXPECT_NE(key, FilterKey(source, reversed));
  auto layerKey = RasterKey(RecordParent(RecordVectorPicture(), composed));
  EXPECT_EQ(layerKey,
            RasterKey(RecordParent(RecordVectorPicture(),
                                   ImageFilter::Compose(ImageFilter::Blur(2, 3), shadow))));
  EXPECT_NE(layerKey, RasterKey(RecordParent(RecordVectorPicture(), reversed)));
  auto unsupported = ImageFilter::Compose(blur, UnsupportedImageFilter());
  EXPECT_TRUE(FilterKey(source, unsupported).empty());
  auto layer = RecordParent(RecordVectorPicture(), unsupported);
  EXPECT_NE(RasterKey(layer), RasterKey(layer));
  auto image = RecordImageDraw(source->makeWithFilter(unsupported));
  EXPECT_NE(RasterKey(image), RasterKey(image));
}

TGFX_TEST(PictureTest, TransformImageKey) {
  auto source = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  auto equivalent = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  ASSERT_NE(source, nullptr);
  ASSERT_NE(equivalent, nullptr);
  auto sourceKey = source->getImageKey();
  ASSERT_FALSE(sourceKey.empty());
  EXPECT_EQ(sourceKey, equivalent->getImageKey());

  auto subset = source->makeSubset(Rect::MakeXYWH(8, 8, 64, 64));
  auto shifted = source->makeSubset(Rect::MakeXYWH(16, 8, 64, 64));
  ASSERT_NE(subset, nullptr);
  ASSERT_NE(shifted, nullptr);
  auto subsetKey = subset->getImageKey();
  ASSERT_FALSE(subsetKey.empty());
  EXPECT_EQ(subsetKey, equivalent->makeSubset(Rect::MakeXYWH(8, 8, 64, 64))->getImageKey());
  EXPECT_NE(subsetKey, shifted->getImageKey());
  auto nested = subset->makeSubset(Rect::MakeXYWH(4, 4, 32, 32));
  ASSERT_NE(nested, nullptr);
  EXPECT_NE(subsetKey, nested->getImageKey());
  EXPECT_EQ(nested->getImageKey(),
            source->makeSubset(Rect::MakeXYWH(12, 12, 32, 32))->getImageKey());

  auto rgb = source->makeRGBAAA(32, 32, 64, 0);
  auto rgbEquivalent = equivalent->makeRGBAAA(32, 32, 64, 0);
  auto plain = source->makeSubset(Rect::MakeWH(32, 32));
  ASSERT_NE(rgb, nullptr);
  ASSERT_NE(rgbEquivalent, nullptr);
  ASSERT_NE(plain, nullptr);
  auto rgbKey = rgb->getImageKey();
  ASSERT_FALSE(rgbKey.empty());
  EXPECT_EQ(rgbKey, rgbEquivalent->getImageKey());
  EXPECT_NE(rgbKey, source->makeRGBAAA(32, 32, 72, 0)->getImageKey());
  EXPECT_NE(rgbKey, source->makeRGBAAA(32, 32, 64, 8)->getImageKey());
  EXPECT_NE(rgbKey, plain->getImageKey());

  auto oriented = source->makeOriented(Orientation::RightTop);
  auto rotated = source->makeOriented(Orientation::LeftBottom);
  ASSERT_NE(oriented, nullptr);
  ASSERT_NE(rotated, nullptr);
  auto orientKey = oriented->getImageKey();
  ASSERT_FALSE(orientKey.empty());
  EXPECT_EQ(orientKey, equivalent->makeOriented(Orientation::RightTop)->getImageKey());
  EXPECT_NE(orientKey, rotated->getImageKey());
  EXPECT_NE(orientKey, sourceKey);
  EXPECT_EQ(sourceKey, oriented->makeOriented(Orientation::LeftBottom)->getImageKey());
  EXPECT_EQ(RasterKey(RecordImageDraw(rgb->makeOriented(Orientation::RightTop))),
            RasterKey(RecordImageDraw(rgbEquivalent->makeOriented(Orientation::RightTop))));
}

TGFX_TEST(PictureTest, TransformScaleKey) {
  auto source = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  auto equivalent = Image::MakeFrom(RecordVectorPicture(), 128, 128);
  auto filtered = source->makeWithFilter(ImageFilter::Blur(2, 3));
  auto filteredEquivalent = equivalent->makeWithFilter(ImageFilter::Blur(2, 3));
  ASSERT_NE(filtered, nullptr);
  ASSERT_NE(filteredEquivalent, nullptr);
  auto scaled = filtered->makeScaled(64, 64);
  ASSERT_NE(scaled, nullptr);
  auto scaledKey = scaled->getImageKey();
  ASSERT_FALSE(scaledKey.empty());
  EXPECT_EQ(scaledKey, filteredEquivalent->makeScaled(64, 64)->getImageKey());
  EXPECT_NE(scaledKey, filtered->makeScaled(32, 32)->getImageKey());
  auto min = SamplingOptions(FilterMode::Nearest, FilterMode::Linear);
  auto mag = SamplingOptions(FilterMode::Linear, FilterMode::Nearest);
  auto mip = SamplingOptions(FilterMode::Linear, MipmapMode::None);
  EXPECT_NE(scaledKey, filtered->makeScaled(64, 64, min)->getImageKey());
  EXPECT_NE(scaledKey, filtered->makeScaled(64, 64, mag)->getImageKey());
  EXPECT_NE(scaledKey, filtered->makeScaled(64, 64, mip)->getImageKey());
  auto mipInput = filtered->makeMipmapped(true)->makeScaled(64, 64)->makeMipmapped(false);
  EXPECT_NE(scaledKey, mipInput->getImageKey());
  EXPECT_EQ(scaledKey, scaled->makeMipmapped(true)->getImageKey());
}

TGFX_TEST(PictureTest, TransformBitmapKey) {
  Bitmap bitmap(32, 32, false, false);
  auto bitmapImage = Image::MakeFrom(bitmap);
  ASSERT_NE(bitmapImage, nullptr);
  auto down = bitmapImage->makeScaled(16, 16);
  ASSERT_NE(down, nullptr);
  auto downKey = down->getImageKey();
  ASSERT_FALSE(downKey.empty());
  EXPECT_EQ(downKey, bitmapImage->makeScaled(16, 16)->getImageKey());
  auto up = bitmapImage->makeScaled(64, 64);
  ASSERT_NE(up, nullptr);
  auto upKey = up->getImageKey();
  ASSERT_FALSE(upKey.empty());
  EXPECT_EQ(upKey, bitmapImage->makeScaled(64, 64)->getImageKey());
  EXPECT_EQ(downKey, up->makeScaled(16, 16)->getImageKey());
  EXPECT_EQ(upKey, up->makeScaled(80, 80)->makeScaled(64, 64)->getImageKey());
  EXPECT_EQ(downKey, down->makeScaled(12, 12)->makeScaled(16, 16)->getImageKey());
  // Upscaling an already downsampled codec uses a different input than the original bitmap.
  EXPECT_NE(upKey, down->makeScaled(64, 64)->getImageKey());
  EXPECT_NE(downKey, upKey);
  EXPECT_NE(downKey, bitmapImage->makeScaled(8, 8)->getImageKey());
  auto mipmappedUp = bitmapImage->makeMipmapped(true)->makeScaled(64, 64);
  ASSERT_NE(mipmappedUp, nullptr);
  EXPECT_NE(upKey, mipmappedUp->getImageKey());

  auto unsupported = bitmapImage->makeWithFilter(UnsupportedImageFilter());
  ASSERT_NE(unsupported, nullptr);
  auto oriented = unsupported->makeOriented(Orientation::RightTop);
  EXPECT_TRUE(oriented->getImageKey().empty());
  EXPECT_TRUE(oriented->makeSubset(Rect::MakeWH(2, 2))->getImageKey().empty());
  EXPECT_TRUE(unsupported->makeRGBAAA(2, 2, 2, 0)->getImageKey().empty());
  auto unsupportedScaled = unsupported->makeScaled(2, 2);
  ASSERT_NE(unsupportedScaled, nullptr);
  EXPECT_TRUE(unsupportedScaled->getImageKey().empty());
}

TGFX_TEST(PictureTest, TextureInstanceKey) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  Bitmap bitmap(8, 8, false, false);
  auto original = Image::MakeFrom(bitmap);
  ASSERT_NE(original, nullptr);
  auto image = original->makeTextureImage(context);
  ASSERT_NE(image, nullptr);
  auto texture = std::static_pointer_cast<TextureImage>(image);
  auto key = image->getImageKey();
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, image->getImageKey());
  EXPECT_NE(key, original->getImageKey());
  auto wrapped = TextureImage::Wrap(texture->getTextureProxy(), texture->colorSpace());
  ASSERT_NE(wrapped, nullptr);
  EXPECT_NE(key, wrapped->getImageKey());
  EXPECT_EQ(texture->makeRasterized(), texture);
  EXPECT_EQ(RasterKey(RecordImageDraw(texture)), RasterKey(RecordImageDraw(texture)));
  auto subset = texture->makeSubset(Rect::MakeWH(4, 4));
  auto repeated = texture->makeSubset(Rect::MakeWH(4, 4));
  ASSERT_NE(subset, nullptr);
  ASSERT_NE(repeated, nullptr);
  EXPECT_FALSE(subset->getImageKey().empty());
  EXPECT_EQ(subset->getImageKey(), repeated->getImageKey());
  EXPECT_EQ(RasterKey(RecordImageDraw(subset)), RasterKey(RecordImageDraw(repeated)));
}

TGFX_TEST(PictureTest, ProviderInstanceKey) {
  class Provider : public ImageProvider {
   public:
    int width() const override {
      return 8;
    }
    int height() const override {
      return 8;
    }
    std::shared_ptr<Image> getImage(float) const override {
      ++calls;
      return nullptr;
    }

    mutable int calls = 0;
  };
  auto provider = std::make_shared<Provider>();
  auto first = Image::MakeFrom(provider);
  auto second = Image::MakeFrom(provider);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  auto key = first->getImageKey();
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, first->getImageKey());
  EXPECT_NE(key, second->getImageKey());
  auto parentKey = RasterKey(RecordImageDraw(first));
  EXPECT_EQ(parentKey, RasterKey(RecordImageDraw(first)));
  EXPECT_NE(parentKey, RasterKey(RecordImageDraw(second)));
  auto raster = first->makeRasterized();
  auto duplicate = first->makeRasterized();
  ASSERT_NE(raster, nullptr);
  ASSERT_NE(duplicate, nullptr);
  EXPECT_EQ(raster->getImageKey(), key);
  EXPECT_EQ(duplicate->getImageKey(), key);
  EXPECT_EQ(RasterKey(RecordImageDraw(raster)), RasterKey(RecordImageDraw(duplicate)));
  EXPECT_NE(parentKey, RasterKey(RecordImageDraw(raster)));
  auto mip = raster->makeMipmapped(true);
  ASSERT_NE(mip, nullptr);
  EXPECT_NE(mip->getImageKey(), key);
  auto rasterImage = std::static_pointer_cast<RasterizedImage>(raster);
  auto mipImage = std::static_pointer_cast<RasterizedImage>(mip);
  EXPECT_EQ(mip->getImageKey(), mipImage->getTextureKey());
  EXPECT_EQ(key, rasterImage->getTextureKey());
  auto restored = mip->makeMipmapped(false);
  ASSERT_NE(restored, nullptr);
  EXPECT_EQ(restored->getImageKey(), key);
  EXPECT_EQ(std::static_pointer_cast<RasterizedImage>(restored)->getTextureKey(),
            rasterImage->getTextureKey());
  EXPECT_EQ(provider->calls, 0);
}

TGFX_TEST(PictureTest, ContentKeyImageShader) {
  Bitmap bitmap(4, 4, false, false);
  auto source = Image::MakeFrom(bitmap);
  ASSERT_NE(source, nullptr);
  auto record = [](const std::shared_ptr<Shader>& shader) {
    PictureRecorder recorder;
    auto canvas = recorder.beginRecording();
    canvas->drawRect(Rect::MakeWH(8, 8), Paint());
    Paint paint;
    paint.setShader(shader);
    canvas->drawRect(Rect::MakeWH(8, 8), paint);
    return recorder.finishRecordingAsPicture();
  };
  auto key = [&](const std::shared_ptr<Shader>& shader) { return RasterKey(record(shader)); };
  auto shaderKey = key(Shader::MakeImageShader(source));
  ASSERT_FALSE(shaderKey.empty());
  EXPECT_EQ(shaderKey, key(Shader::MakeImageShader(source)));
  EXPECT_NE(shaderKey, key(Shader::MakeImageShader(source, TileMode::Repeat)));
  EXPECT_NE(shaderKey, key(Shader::MakeImageShader(source, TileMode::Clamp, TileMode::Repeat)));
  auto sampling = SamplingOptions(FilterMode::Nearest, FilterMode::Linear);
  EXPECT_NE(shaderKey,
            key(Shader::MakeImageShader(source, TileMode::Clamp, TileMode::Clamp, sampling)));
  auto other = Image::MakeFrom(Bitmap(4, 4, false, false));
  ASSERT_NE(other, nullptr);
  EXPECT_NE(shaderKey, key(Shader::MakeImageShader(other)));
  auto filtered = source->makeWithFilter(UnsupportedImageFilter());
  ASSERT_NE(filtered, nullptr);
  auto fallback = record(Shader::MakeImageShader(filtered));
  auto fallbackImage = Image::MakeFrom(fallback, 128, 128);
  ASSERT_NE(fallbackImage, nullptr);
  EXPECT_TRUE(fallbackImage->getImageKey().empty());
  EXPECT_NE(RasterKey(fallback), RasterKey(fallback));
}

static UniqueKey PaintKey(const Paint& paint) {
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  canvas->drawRect(Rect::MakeWH(8, 8), Paint());
  canvas->drawRect(Rect::MakeWH(8, 8), paint);
  return RasterKey(recorder.finishRecordingAsPicture());
}

static UniqueKey ShaderKey(const std::shared_ptr<Shader>& shader) {
  Paint paint;
  paint.setShader(shader);
  return PaintKey(paint);
}

TGFX_TEST(PictureTest, ContentKeyDrawOrder) {
  auto a = Image::MakeFrom(Bitmap(4, 4, false, false));
  auto b = Image::MakeFrom(Bitmap(4, 4, false, false));
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  auto record = [](const std::shared_ptr<Image>& first, const std::shared_ptr<Image>& second) {
    PictureRecorder recorder;
    auto canvas = recorder.beginRecording();
    canvas->drawImage(first);
    canvas->drawImage(second);
    return RasterKey(recorder.finishRecordingAsPicture());
  };
  auto key = record(a, b);
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, record(a, b));
  EXPECT_NE(key, record(b, a));
}

template <typename Record>
static void CheckDecodedReuse(int size, Record record) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, size, size);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  auto read = [&] {
    std::vector<uint32_t> pixels(static_cast<size_t>(size * size));
    auto info = ImageInfo::Make(size, size, ColorType::RGBA_8888, AlphaType::Premultiplied);
    EXPECT_TRUE(surface->readPixels(info, pixels.data()));
    return pixels;
  };
  auto reference = [&](const std::shared_ptr<Picture>& picture) {
    canvas->clear();
    canvas->drawPicture(picture);
    return read();
  };
  for (bool decodedFirst : {false, true}) {
    SCOPED_TRACE(decodedFirst ? "decoded first" : "original first");
    // Give each order a fresh source key so neither run can reuse the other's raster.
    auto original = Image::MakeFrom(MakeImageCodec("resources/apitest/mandrill_128.png"));
    ASSERT_NE(original, nullptr);
    auto decoded = original->makeDecoded();
    ASSERT_NE(decoded, nullptr);
    ASSERT_NE(original, decoded);
    EXPECT_EQ(original->getImageKey(), decoded->getImageKey());
    auto first = record(decodedFirst ? decoded : original);
    auto second = record(decodedFirst ? original : decoded);
    auto firstPixels = reference(first);
    auto a = Image::MakeFrom(first, size, size)->makeRasterized();
    auto b = Image::MakeFrom(second, size, size)->makeRasterized();
    // Both recordings describe the same content. Either one may supply the cached pixels.
    EXPECT_EQ(a->getImageKey(), b->getImageKey());
    auto texture = a->makeTextureImage(context);
    ASSERT_NE(texture, nullptr);
    canvas->clear();
    canvas->drawImage(texture);
    EXPECT_EQ(read(), firstPixels);
    canvas->clear();
    canvas->drawImage(b);
    EXPECT_EQ(read(), firstPixels);
  }
}

TGFX_TEST(PictureTest, DecodedImageSamplingKey) {
  auto record = [](const std::shared_ptr<Image>& image) {
    PictureRecorder recorder;
    auto canvas = recorder.beginRecording();
    canvas->drawRect(Rect::MakeWH(32, 32), Paint());
    canvas->scale(0.25f, 0.25f);
    canvas->drawImage(image, SamplingOptions(FilterMode::Nearest));
    return recorder.finishRecordingAsPicture();
  };
  CheckDecodedReuse(32, record);
}

TGFX_TEST(PictureTest, NestedImageSamplingRounding) {
  auto record = [](const std::shared_ptr<Image>& image) {
    auto inner = Image::MakeFrom(RecordImageDraw(image), 128, 128);
    PictureRecorder recorder;
    auto canvas = recorder.beginRecording();
    // The inner texture rounds to 64x64, crossing the half-size decoding boundary.
    canvas->scale(0.501f, 0.501f);
    canvas->drawImage(inner);
    return recorder.finishRecordingAsPicture();
  };
  CheckDecodedReuse(128, record);
}

TGFX_TEST(PictureTest, ImageShaderSamplingOnPathAndRect) {
  enum class Scene { Rect, Path, RectThenPath };
  for (auto scene : {Scene::Rect, Scene::Path, Scene::RectThenPath}) {
    SCOPED_TRACE(static_cast<int>(scene));
    auto record = [scene](const std::shared_ptr<Image>& image) {
      PictureRecorder recorder;
      auto canvas = recorder.beginRecording();
      canvas->scale(4, 4);
      Paint paint;
      paint.setShader(Shader::MakeImageShader(image)->makeWithMatrix(Matrix::MakeScale(0.25f)));
      if (scene != Scene::Path) {
        canvas->drawRect(Rect::MakeWH(32, 32), paint);
      }
      if (scene != Scene::Rect) {
        Path path;
        path.moveTo(0, 0);
        path.lineTo(32, 0);
        path.lineTo(0, 32);
        path.close();
        canvas->drawPath(path, paint);
      }
      return recorder.finishRecordingAsPicture();
    };
    CheckDecodedReuse(128, record);
  }
}

TGFX_TEST(PictureTest, FullResolutionAfterMinification) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto image = Image::MakeFrom(MakeImageCodec("resources/apitest/mandrill_128.png"));
  ASSERT_NE(image, nullptr);
  auto picture = RecordImageDraw(image);
  auto surface = Surface::Make(context, 128, 128);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  auto read = [&] {
    std::vector<uint32_t> pixels(128 * 128);
    auto info = ImageInfo::Make(128, 128, ColorType::RGBA_8888, AlphaType::Premultiplied);
    EXPECT_TRUE(surface->readPixels(info, pixels.data()));
    return pixels;
  };
  // Keep the low-resolution result alive while requesting the full-size raster.
  auto quarter = Matrix::MakeScale(0.25f);
  auto small = Image::MakeFrom(picture, 128, 128, &quarter)->makeRasterized();
  auto texture = small->makeTextureImage(context);
  ASSERT_NE(texture, nullptr);
  auto full = Image::MakeFrom(picture, 128, 128)->makeRasterized();
  canvas->clear();
  canvas->drawImage(full);
  auto pixels = read();
  canvas->clear();
  canvas->drawPicture(picture);
  EXPECT_EQ(pixels, read());
}

TGFX_TEST(PictureTest, PictureTextureAtPlaybackScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto original = MakeImage("resources/apitest/mandrill_128.png");
  ASSERT_NE(original, nullptr);
  auto a = RecordImageDraw(original);
  auto b = RecordImageDraw(original->makeDecoded());
  auto texture = [&](const std::shared_ptr<Picture>& picture, float scale) {
    auto matrix = Matrix::MakeScale(scale);
    auto image = Image::MakeFrom(picture, 128, 128, &matrix)->makeRasterized();
    auto result = image->makeTextureImage(context);
    context->flushAndSubmit();
    return result
               ? std::static_pointer_cast<TextureImage>(result)->getTextureProxy()->getTextureView()
               : nullptr;
  };
  auto full = texture(a, 1.0f);
  ASSERT_NE(full, nullptr);
  EXPECT_EQ(full, texture(b, 1.0f));
  auto reduced = texture(b, 0.25f);
  ASSERT_NE(reduced, nullptr);
  EXPECT_NE(full, reduced);
  auto sampled = texture(a, 0.25f);
  ASSERT_NE(sampled, nullptr);
  EXPECT_EQ(reduced, sampled);
  EXPECT_EQ(full, texture(a, 1.0f));
}

TGFX_TEST(PictureTest, DecodedPictureKey) {
  auto original = MakeImage("resources/apitest/mandrill_128.png");
  ASSERT_NE(original, nullptr);
  auto decoded = original->makeDecoded();
  ASSERT_NE(decoded, nullptr);
  auto a = RecordImageDraw(original);
  auto b = RecordImageDraw(decoded);
  auto half = Matrix::MakeScale(0.5f);
  auto nested = [](const std::shared_ptr<Picture>& picture, const Matrix& matrix) {
    PictureRecorder recorder;
    auto canvas = recorder.beginRecording();
    canvas->concat(matrix);
    canvas->drawPicture(picture);
    return recorder.finishRecordingAsPicture();
  };
  auto rectKey = [](const std::shared_ptr<Image>& image, float size) {
    PictureRecorder recorder;
    auto canvas = recorder.beginRecording();
    canvas->drawRect(Rect::MakeWH(8, 8), Paint());
    canvas->drawImageRect(image, Rect::MakeWH(64, 64), Rect::MakeWH(size, size),
                          SamplingOptions(FilterMode::Nearest));
    return RasterKey(recorder.finishRecordingAsPicture());
  };
  // The source's full-size texture identity is unchanged, including when mipmaps force
  // both sampling paths to use that texture for every draw.
  EXPECT_EQ(original->getImageKey(), decoded->getImageKey());
  EXPECT_EQ(RasterKey(RecordImageDraw(original->makeMipmapped(true))),
            RasterKey(RecordImageDraw(decoded->makeMipmapped(true))));
  auto check = [](const UniqueKey& first, const UniqueKey& second) {
    EXPECT_FALSE(first.empty());
    EXPECT_FALSE(second.empty());
    EXPECT_EQ(first, second);
  };
  check(ShaderKey(Shader::MakeImageShader(original)), ShaderKey(Shader::MakeImageShader(decoded)));
  check(rectKey(original, 64), rectKey(decoded, 64));
  check(rectKey(original, 16), rectKey(decoded, 16));
  check(RasterKey(a), RasterKey(b));
  check(RasterKey(a, 128, &half), RasterKey(b, 128, &half));
  auto twice = Matrix::MakeScale(2);
  check(RasterKey(nested(a, half), 128, &twice), RasterKey(nested(b, half), 128, &twice));
  check(ShaderKey(Shader::MakeImageShader(original)->makeWithMatrix(half)),
        ShaderKey(Shader::MakeImageShader(decoded)->makeWithMatrix(half)));
  EXPECT_NE(rectKey(original, 64), rectKey(original, 16));
  EXPECT_NE(RasterKey(a), RasterKey(a, 128, &half));
  auto rect = Rect::MakeWH(64, 64);
  check(RasterKey(RecordImageDraw(original->makeSubset(rect))),
        RasterKey(RecordImageDraw(decoded->makeSubset(rect))));
  EXPECT_EQ(RasterKey(a), RasterKey(RecordImageDraw(original)));
  EXPECT_EQ(RasterKey(b), RasterKey(RecordImageDraw(original->makeDecoded())));
}

TGFX_TEST(PictureTest, MixedImageScales) {
  auto image = MakeImage("resources/apitest/mandrill_128.png");
  ASSERT_NE(image, nullptr);
  auto record = [&](const std::shared_ptr<Image>& second) {
    PictureRecorder recorder;
    auto canvas = recorder.beginRecording();
    auto sampling = SamplingOptions(FilterMode::Nearest);
    canvas->scale(0.25f, 0.25f);
    canvas->drawImage(image, sampling);
    canvas->setMatrix(Matrix::MakeTrans(32, 0));
    canvas->drawImage(second, sampling);
    return recorder.finishRecordingAsPicture();
  };
  auto same = record(image);
  auto split = record(image->makeDecoded());
  EXPECT_EQ(RasterKey(same, 160), RasterKey(split, 160));
}

TGFX_TEST(PictureTest, ContentKeyGradients) {
  std::vector<Color> colors = {Color::Red(), Color::Blue()};
  std::vector<Color> three = {Color::Red(), Color::Green(), Color::Blue()};
  std::vector<Color> swapped = {Color::Blue(), Color::Red()};
  std::vector<float> positions = {0, 0.4f, 1};
  auto linear = ShaderKey(Shader::MakeLinearGradient({0, 0}, {32, 32}, colors));
  ASSERT_FALSE(linear.empty());
  EXPECT_EQ(linear, ShaderKey(Shader::MakeLinearGradient({0, 0}, {32, 32}, colors)));
  EXPECT_NE(linear, ShaderKey(Shader::MakeLinearGradient({0, 4}, {32, 32}, colors)));
  EXPECT_NE(linear, ShaderKey(Shader::MakeLinearGradient({0, 0}, {32, 32}, swapped)));
  auto stops = ShaderKey(Shader::MakeLinearGradient({0, 0}, {32, 32}, three, positions));
  EXPECT_NE(stops, ShaderKey(Shader::MakeLinearGradient({0, 0}, {32, 32}, three, {0, 0.6f, 1})));
  auto radial = ShaderKey(Shader::MakeRadialGradient({16, 16}, 8, colors));
  ASSERT_FALSE(radial.empty());
  EXPECT_EQ(radial, ShaderKey(Shader::MakeRadialGradient({16, 16}, 8, colors)));
  EXPECT_NE(radial, ShaderKey(Shader::MakeRadialGradient({16, 16}, 9, colors)));
  auto diamond = ShaderKey(Shader::MakeDiamondGradient({16, 16}, 8, colors));
  ASSERT_FALSE(diamond.empty());
  EXPECT_EQ(diamond, ShaderKey(Shader::MakeDiamondGradient({16, 16}, 8, colors)));
  EXPECT_NE(diamond, radial);
  auto conic = ShaderKey(Shader::MakeConicGradient({16, 16}, 0, 180, colors));
  ASSERT_FALSE(conic.empty());
  EXPECT_EQ(conic, ShaderKey(Shader::MakeConicGradient({16, 16}, 0, 180, colors)));
  EXPECT_NE(conic, ShaderKey(Shader::MakeConicGradient({16, 16}, 90, 270, colors)));
  EXPECT_NE(conic, ShaderKey(Shader::MakeConicGradient({16, 16}, 0, 270, colors)));
}

TGFX_TEST(PictureTest, ContentKeyShaderRecursive) {
  auto red = Shader::MakeColorShader(Color::Red());
  auto blue = Shader::MakeColorShader(Color::Blue());
  auto scale = [](float s) {
    auto gradient = Shader::MakeLinearGradient({0, 0}, {8, 8}, {Color::Red(), Color::Blue()});
    return gradient->makeWithMatrix(Matrix::MakeScale(s));
  };
  auto matrixKey = ShaderKey(scale(2));
  ASSERT_FALSE(matrixKey.empty());
  EXPECT_EQ(matrixKey, ShaderKey(scale(2)));
  EXPECT_NE(matrixKey, ShaderKey(scale(3)));
  auto blend = Shader::MakeBlend(BlendMode::SrcOver, scale(2), blue);
  auto blendKey = ShaderKey(blend);
  EXPECT_EQ(blendKey, ShaderKey(Shader::MakeBlend(BlendMode::SrcOver, scale(2), blue)));
  EXPECT_NE(blendKey, ShaderKey(Shader::MakeBlend(BlendMode::SrcOver, blue, scale(2))));
  EXPECT_NE(blendKey, ShaderKey(Shader::MakeBlend(BlendMode::Multiply, scale(2), blue)));
  auto blendFilter = [](Color color) { return ColorFilter::Blend(color, BlendMode::Multiply); };
  auto green = blendFilter(Color::Green());
  auto filteredKey = ShaderKey(blue->makeWithColorFilter(green));
  EXPECT_EQ(filteredKey, ShaderKey(blue->makeWithColorFilter(blendFilter(Color::Green()))));
  EXPECT_NE(filteredKey, ShaderKey(blue->makeWithColorFilter(blendFilter(Color::Red()))));
  EXPECT_NE(filteredKey, ShaderKey(red->makeWithColorFilter(green)));
  auto luma = ColorFilter::Luma();
  auto composedKey = ShaderKey(blue->makeWithColorFilter(ColorFilter::Compose(green, luma)));
  EXPECT_EQ(composedKey, ShaderKey(blue->makeWithColorFilter(ColorFilter::Compose(
                             blendFilter(Color::Green()), ColorFilter::Luma()))));
  EXPECT_NE(composedKey, ShaderKey(blue->makeWithColorFilter(ColorFilter::Compose(luma, green))));
  auto matrixFilter = [](float offset) {
    std::array<float, 20> matrix = {};
    matrix[19] = offset;
    return ColorFilter::Compose(ColorFilter::Matrix(matrix), ColorFilter::AlphaThreshold(0.5f));
  };
  auto adjusted = ShaderKey(blue->makeWithColorFilter(matrixFilter(0.4f)));
  EXPECT_EQ(adjusted, ShaderKey(blue->makeWithColorFilter(matrixFilter(0.4f))));
  EXPECT_NE(adjusted, ShaderKey(blue->makeWithColorFilter(matrixFilter(0.6f))));
  auto filteredBlend = ShaderKey(blend->makeWithColorFilter(luma));
  ASSERT_FALSE(filteredBlend.empty());
  EXPECT_EQ(filteredBlend, ShaderKey(Shader::MakeBlend(BlendMode::SrcOver, scale(2), blue)
                                         ->makeWithColorFilter(ColorFilter::Luma())));
}

TGFX_TEST(PictureTest, ContentKeyNoise) {
  auto tile = ISize{32, 32};
  auto otherTile = ISize{64, 32};
  auto noiseKey = ShaderKey(Shader::MakeFractalNoise(0.05f, 0.05f, 3, 1.5f));
  ASSERT_FALSE(noiseKey.empty());
  EXPECT_EQ(noiseKey, ShaderKey(Shader::MakeFractalNoise(0.05f, 0.05f, 3, 1.5f)));
  EXPECT_NE(noiseKey, ShaderKey(Shader::MakeFractalNoise(0.05f, 0.05f, 3, 2.5f)));
  auto tiledKey = ShaderKey(Shader::MakeFractalNoise(0.05f, 0.05f, 3, 1.5f, &tile));
  EXPECT_EQ(tiledKey, ShaderKey(Shader::MakeFractalNoise(0.05f, 0.05f, 3, 1.5f, &tile)));
  EXPECT_NE(tiledKey, ShaderKey(Shader::MakeFractalNoise(0.05f, 0.05f, 3, 1.5f, &otherTile)));
  auto turbulenceKey = ShaderKey(Shader::MakeTurbulence(0.05f, 0.05f, 3, 1.5f));
  ASSERT_FALSE(turbulenceKey.empty());
  EXPECT_EQ(turbulenceKey, ShaderKey(Shader::MakeTurbulence(0.05f, 0.05f, 3, 1.5f)));
  EXPECT_NE(turbulenceKey, ShaderKey(Shader::MakeTurbulence(0.05f, 0.05f, 3, 2.5f)));
  EXPECT_NE(turbulenceKey, noiseKey);
  auto tiledTurbulence = Shader::MakeTurbulence(0.05f, 0.05f, 3, 1.5f, &tile);
  EXPECT_EQ(ShaderKey(tiledTurbulence),
            ShaderKey(Shader::MakeTurbulence(0.05f, 0.05f, 3, 1.5f, &tile)));
  EXPECT_NE(ShaderKey(tiledTurbulence), turbulenceKey);
}

TGFX_TEST(PictureTest, ContentKeyShaderMaskAndPaintFilter) {
  auto red = Shader::MakeColorShader(Color::Red());
  auto maskKey = [](const std::shared_ptr<Shader>& shader, bool inverted) {
    Paint paint;
    paint.setMaskFilter(MaskFilter::MakeShader(shader, inverted));
    return PaintKey(paint);
  };
  auto normalKey = maskKey(red, false);
  auto invertedKey = maskKey(red, true);
  ASSERT_FALSE(normalKey.empty());
  ASSERT_FALSE(invertedKey.empty());
  EXPECT_NE(normalKey, invertedKey);
  EXPECT_EQ(normalKey, maskKey(Shader::MakeColorShader(Color::Red()), false));
  EXPECT_NE(normalKey, maskKey(Shader::MakeColorShader(Color::Blue()), false));
  auto filterKey = [&red](Color color) {
    Paint paint;
    paint.setShader(red);
    paint.setColorFilter(ColorFilter::Blend(color, BlendMode::Multiply));
    return PaintKey(paint);
  };
  auto filteredKey = filterKey(Color::Green());
  EXPECT_EQ(filteredKey, filterKey(Color::Green()));
  EXPECT_NE(filteredKey, ShaderKey(red));
  EXPECT_NE(filteredKey, filterKey(Color::Blue()));
}

TGFX_TEST(PictureTest, ContentKeyCustomShaders) {
  TextureGrainParams params = {};
  auto grain = ShaderKey(TextureGrainNoiseShader::Make(params));
  EXPECT_EQ(grain, ShaderKey(TextureGrainNoiseShader::Make(params)));
  params.seed++;
  EXPECT_NE(grain, ShaderKey(TextureGrainNoiseShader::Make(params)));

  auto rect = RRect::MakeRectXY(Rect::MakeWH(8, 8), 2, 2);
  auto blur = ShaderKey(RRectBlurShader::Make(rect, 1, 2, Color::Red()));
  EXPECT_EQ(blur, ShaderKey(RRectBlurShader::Make(rect, 1, 2, Color::Red())));
  EXPECT_NE(blur, ShaderKey(RRectBlurShader::Make(rect, 2, 1, Color::Red())));
  auto shadow = [&](const RRect& mask) {
    return ShaderKey(RRectInnerShadowShader::Make(rect, mask, 1, 2, Color::Red()));
  };
  EXPECT_EQ(shadow(rect), shadow(rect));
  EXPECT_NE(shadow(rect), shadow(RRect::MakeRectXY(Rect::MakeWH(8, 8), 1, 1)));
}

TGFX_TEST(PictureTest, ContentKeyNestedUnsupportedShader) {
  auto source = Image::MakeFrom(Bitmap(4, 4, false, false));
  ASSERT_NE(source, nullptr);
  auto unsupported = Shader::MakeImageShader(source->makeWithFilter(UnsupportedImageFilter()));
  ASSERT_NE(unsupported, nullptr);
  Paint paint;
  paint.setShader(Shader::MakeBlend(BlendMode::SrcOver, Shader::MakeColorShader(Color::Red()),
                                    unsupported->makeWithMatrix(Matrix::MakeScale(2))));
  EXPECT_NE(PaintKey(paint), PaintKey(paint));
}
#endif

TGFX_TEST(PictureTest, RasterizedTextureReuse) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto textureFor = [context](Color color) {
    PictureRecorder recorder;
    Paint paint;
    paint.setColor(color);
    recorder.beginRecording()->drawRect(Rect::MakeWH(32, 20), paint);
    auto image = Image::MakeFrom(recorder.finishRecordingAsPicture(), 32, 32);
    auto texture = image->makeRasterized()->makeTextureImage(context);
    context->flushAndSubmit();
    return texture ? std::static_pointer_cast<TextureImage>(texture)
                         ->getTextureProxy()
                         ->getTextureView()
                   : nullptr;
  };
  auto first = textureFor(Color::Red());
  auto other = textureFor(Color::Blue());
  ASSERT_NE(first, nullptr);
  ASSERT_NE(other, nullptr);
  EXPECT_NE(first, other);
  EXPECT_EQ(first, textureFor(Color::Red()));
}

TGFX_TEST(PictureTest, General) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  PictureRecorder recorder = {};
  auto canvas = recorder.beginRecording();
  EXPECT_TRUE(recorder.getRecordingCanvas() != nullptr);
  Path path = {};
  path.addOval(Rect::MakeXYWH(0, 0, 200, 150));
  Paint paint = {};
  paint.setColor(Color::Blue());
  paint.setAlpha(0.8f);
  paint.setBlendMode(BlendMode::Multiply);
  canvas->drawPath(path, paint);
  paint.setBlendMode(BlendMode::SrcOver);
  paint.setAlpha(1.0f);
  auto singleRecordPicture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(singleRecordPicture != nullptr);
  EXPECT_TRUE(recorder.getRecordingCanvas() == nullptr);

  auto image = MakeImage("resources/apitest/rotation.jpg");
  ASSERT_TRUE(image != nullptr);
  canvas = recorder.beginRecording();
  image = image->makeMipmapped(true);
  auto imageScale = 200.f / static_cast<float>(image->width());
  canvas->scale(imageScale, imageScale);
  canvas->drawImage(image);
  canvas->resetMatrix();
  canvas->translate(200, 0);
  paint.setColor(Color::White());
  canvas->drawRect(Rect::MakeXYWH(10, 10, 100, 100), paint);
  canvas->translate(150, 0);
  path.reset();
  path.addRoundRect(Rect::MakeXYWH(10, 10, 100, 100), 10, 10);
  paint.setColor(Color::Green());
  canvas->drawPath(path, paint);
  path.reset();
  path.addRect(Rect::MakeXYWH(0, 0, 100, 100));
  Matrix matrix = {};
  matrix.postRotate(30, 50, 50);
  path.transform(matrix);
  canvas->resetMatrix();
  canvas->save();
  canvas->translate(450, 150);
  canvas->clipRect(Rect::MakeXYWH(0, 0, 100, 100));
  canvas->drawPath(path, paint);
  canvas->restore();
  canvas->translate(200, 350);
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  Font font(typeface, 50.f);
  font.setFauxBold(true);
  paint.setColor(Color::Red());
  canvas->drawSimpleText("Hello TGFX~", 0, 0, font, paint);
  paint.setColor(Color::White());
  paint.setStyle(PaintStyle::Stroke);
  paint.setStroke(Stroke(1));
  canvas->drawSimpleText("Hello TGFX~", 0, 0, font, paint);
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);

  int width = 550;
  int height = 352;
  auto surface = Surface::Make(context, width, height + 20);
  canvas = surface->getCanvas();
  path.reset();
  path.addOval(Rect::MakeWH(width, height + 100));
  canvas->clipPath(path);
  canvas->translate(0, 10);
  canvas->drawPicture(picture);
  canvas->translate(0, static_cast<float>(height + 10));
  paint.setBlendMode(BlendMode::Screen);
  paint.setAlpha(0.8f);
  matrix = Matrix::MakeTrans(0, -180);
  canvas->drawPicture(singleRecordPicture, &matrix, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "PictureTest/General"));

  image = MakeImage("resources/apitest/test_timestretch.png");
  ASSERT_TRUE(image != nullptr);
  canvas = recorder.beginRecording();
  canvas->drawImage(image);
  auto singleImageRecord = recorder.finishRecordingAsPicture();
  auto pictureImage = Image::MakeFrom(singleImageRecord, image->width(), image->height());
  EXPECT_TRUE(pictureImage == image);
  pictureImage = Image::MakeFrom(singleImageRecord, 200, 150);
  ASSERT_TRUE(pictureImage != nullptr);
  EXPECT_FALSE(pictureImage == image);

  canvas = recorder.beginRecording();
  canvas->clipRect(Rect::MakeXYWH(100, 100, image->width() - 200, image->height() - 200));
  canvas->drawImage(image);
  singleImageRecord = recorder.finishRecordingAsPicture();
  canvas = recorder.beginRecording();
  auto imageFilter = ImageFilter::Blur(10, 10);
  paint.setImageFilter(imageFilter);
  canvas->drawPicture(singleImageRecord, nullptr, &paint);
  paint.setImageFilter(nullptr);
  auto imagePicture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(imagePicture != nullptr);
  TGFX_PRIVATE_ACCESS(
      ASSERT_TRUE(imagePicture->drawCount == 1);
      EXPECT_EQ(imagePicture->getFirstDrawRecord()->type(), PictureRecordType::DrawImage));

  surface = Surface::Make(context, image->width() - 200, image->height() - 200);
  canvas = surface->getCanvas();
  canvas->translate(-100, -100);
  canvas->drawPicture(imagePicture);
  EXPECT_TRUE(Baseline::Compare(surface, "PictureTest/Image"));

  matrix = Matrix::MakeTrans(-100, -100);
  pictureImage =
      Image::MakeFrom(singleImageRecord, image->width() - 200, image->height() - 200, &matrix);
  ASSERT_TRUE(pictureImage != nullptr);
  TGFX_PRIVATE_ACCESS(auto subsetImage = std::static_pointer_cast<SubsetImage>(pictureImage);
                      EXPECT_TRUE(subsetImage->source == image));
  EXPECT_EQ(singleImageRecord.use_count(), 1);
  pictureImage =
      Image::MakeFrom(singleImageRecord, image->width() - 100, image->height() - 100, &matrix);
  EXPECT_EQ(singleImageRecord.use_count(), 2);
  EXPECT_FALSE(pictureImage == image);
  pictureImage = Image::MakeFrom(singleImageRecord, image->width() - 100, image->height() - 100);
  EXPECT_FALSE(pictureImage == image);
  EXPECT_EQ(singleImageRecord.use_count(), 2);

  canvas = recorder.beginRecording();
  canvas->scale(0.5f, 0.5f);
  canvas->clipRect(Rect::MakeXYWH(100, 100, image->width(), image->height()));
  canvas->drawImage(image, 100, 100);
  singleImageRecord = recorder.finishRecordingAsPicture();
  matrix = Matrix::MakeScale(2.0f);
  matrix.postTranslate(-100, -100);
  pictureImage = Image::MakeFrom(singleImageRecord, image->width(), image->height(), &matrix);
  EXPECT_TRUE(pictureImage == image);

  canvas = recorder.beginRecording();
  paint.reset();
  auto textBlob = TextBlob::MakeFrom("Hello TGFX~", font);
  canvas->drawTextBlob(textBlob, 0, 0, paint);
  auto textRecord = recorder.finishRecordingAsPicture();
  auto bounds = textBlob->getTightBounds();
  matrix = Matrix::MakeTrans(-bounds.left, -bounds.top);
  auto textImage = Image::MakeFrom(textRecord, static_cast<int>(bounds.width()),
                                   static_cast<int>(bounds.height()), &matrix);
  EXPECT_EQ(textRecord.use_count(), 2);
  ASSERT_TRUE(textImage != nullptr);

  surface = Surface::Make(context, textImage->width(), textImage->height());
  canvas = surface->getCanvas();
  canvas->drawImage(textImage);
  EXPECT_TRUE(Baseline::Compare(surface, "PictureTest/Image_Text"));

  canvas = recorder.beginRecording();
  path.reset();
  path.addRect(Rect::MakeXYWH(0, 0, 100, 100));
  matrix.reset();
  matrix.postRotate(30, 50, 50);
  path.transform(matrix);
  canvas->drawPath(path, paint);
  auto patRecord = recorder.finishRecordingAsPicture();
  bounds = patRecord->getBounds();
  matrix = Matrix::MakeTrans(-bounds.left, -bounds.top);
  width = static_cast<int>(bounds.width());
  height = static_cast<int>(bounds.height());
  auto pathImage = Image::MakeFrom(patRecord, width, height, &matrix);
  EXPECT_EQ(patRecord.use_count(), 2);
  ASSERT_TRUE(pathImage != nullptr);

  surface = Surface::Make(context, pathImage->width(), pathImage->height());
  canvas = surface->getCanvas();
  canvas->drawImage(pathImage);
  EXPECT_TRUE(Baseline::Compare(surface, "PictureTest/Image_Path"));
}

TGFX_TEST(PictureTest, ImageShaderOptimization) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto image = MakeImage("resources/apitest/test_timestretch.png");
  ASSERT_TRUE(image != nullptr);

  // Test 1: Rect filled with ImageShader (should be optimized to asImage)
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  auto shader = Shader::MakeImageShader(image);
  Paint paint;
  paint.setShader(shader);
  auto rect = Rect::MakeWH(image->width(), image->height());
  canvas->drawRect(rect, paint);
  auto shaderPicture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(shaderPicture != nullptr);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(shaderPicture->drawCount, 1u));

  // Should be optimized to return the original image
  Point offset = {};
  TGFX_PRIVATE_ACCESS(auto extractedImage = shaderPicture->asImage(&offset);
                      ASSERT_TRUE(extractedImage != nullptr); EXPECT_TRUE(extractedImage == image);
                      EXPECT_EQ(offset.x, 0.0f); EXPECT_EQ(offset.y, 0.0f));

  // Test 2: Rect with ImageShader but different size (should fail optimization)
  canvas = recorder.beginRecording();
  paint.setShader(shader);
  rect = Rect::MakeWH(image->width() / 2, image->height() / 2);
  canvas->drawRect(rect, paint);
  shaderPicture = recorder.finishRecordingAsPicture();
  TGFX_PRIVATE_ACCESS(extractedImage = shaderPicture->asImage(&offset);
                      EXPECT_TRUE(extractedImage == nullptr));

  // Test 3: Rect with ImageShader but non-zero origin (should fail optimization)
  canvas = recorder.beginRecording();
  paint.setShader(shader);
  rect = Rect::MakeXYWH(10, 10, image->width(), image->height());
  canvas->drawRect(rect, paint);
  shaderPicture = recorder.finishRecordingAsPicture();
  TGFX_PRIVATE_ACCESS(extractedImage = shaderPicture->asImage(&offset);
                      EXPECT_TRUE(extractedImage == nullptr));

  // Test 4: Rect with ImageShader that has TileMode::Repeat (should fail optimization)
  canvas = recorder.beginRecording();
  shader = Shader::MakeImageShader(image, TileMode::Repeat, TileMode::Repeat);
  paint.setShader(shader);
  rect = Rect::MakeWH(image->width(), image->height());
  canvas->drawRect(rect, paint);
  shaderPicture = recorder.finishRecordingAsPicture();
  TGFX_PRIVATE_ACCESS(extractedImage = shaderPicture->asImage(&offset);
                      EXPECT_TRUE(extractedImage == nullptr));

  // Test 5: Rect with ImageShader and clip (should be optimized with subset)
  canvas = recorder.beginRecording();
  shader = Shader::MakeImageShader(image);
  paint.setShader(shader);
  canvas->clipRect(Rect::MakeXYWH(100, 100, image->width() - 200, image->height() - 200));
  rect = Rect::MakeWH(image->width(), image->height());
  canvas->drawRect(rect, paint);
  shaderPicture = recorder.finishRecordingAsPicture();
  auto matrix = Matrix::MakeTrans(-100, -100);
  ISize clipSize = {image->width() - 200, image->height() - 200};
  TGFX_PRIVATE_ACCESS(extractedImage = shaderPicture->asImage(&offset, &matrix, &clipSize);
                      ASSERT_TRUE(extractedImage != nullptr);
                      auto subsetImage = std::static_pointer_cast<SubsetImage>(extractedImage);
                      EXPECT_TRUE(subsetImage->source == image));
  EXPECT_EQ(offset.x, 0.0f);
  EXPECT_EQ(offset.y, 0.0f);
}

TGFX_TEST(PictureTest, ScaleImage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/rotation.jpg");
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  auto filter = ImageFilter::DropShadow(10, 10, 0, 0, Color::Black());
  auto paint = Paint();
  paint.setImageFilter(filter);
  canvas->clipRect(Rect::MakeLTRB(100, 100, 600, 800));
  canvas->scale(0.15f, 0.15f);
  canvas->drawImage(image, 0, 0, &paint);
  auto picture = recorder.finishRecordingAsPicture();
  auto bounds = picture->getBounds();
  bounds.roundOut();
  auto pictureMatrix = Matrix::MakeTrans(-bounds.left, -bounds.top);
  image = Image::MakeFrom(picture, static_cast<int>(bounds.width()),
                          static_cast<int>(bounds.height()), &pictureMatrix);
  auto surface = Surface::Make(context, 1100, 1400);
  canvas = surface->getCanvas();
  canvas->drawImage(image);
  EXPECT_TRUE(Baseline::Compare(surface, "PictureTest/scaled_image_origin"));
  auto scaledImage = ScaleImage(image, 0.55f);
  canvas->clear();
  canvas->drawImage(scaledImage);
  EXPECT_TRUE(Baseline::Compare(surface, "PictureTest/scaled_image"));
  canvas->clear();
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::Linear);
  scaledImage = ScaleImage(scaledImage, 2.f, sampling);
  EXPECT_EQ(scaledImage->width(), 400);
  EXPECT_EQ(scaledImage->height(), 566);
  canvas->drawImage(scaledImage);
  EXPECT_TRUE(Baseline::Compare(surface, "PictureTest/scaled_scale_up"));
  canvas->clear();
  canvas->clipRect(Rect::MakeXYWH(100, 100, 500, 500));
  canvas->drawImage(scaledImage);
  EXPECT_TRUE(Baseline::Compare(surface, "PictureTest/scaled_clip"));
}

TGFX_TEST(PictureTest, MaskPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);

  // Helper lambda to extract mask path from picture
  auto getMaskPath = [](const std::shared_ptr<Picture>& picture, Path* maskPath) -> bool {
    return MaskContext::GetMaskPath(picture, maskPath);
  };

  // Test 1: Simple rect - should return valid mask path
  PictureRecorder recorder = {};
  auto canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setColor(Color::White());
  canvas->drawRect(Rect::MakeXYWH(10.f, 20.f, 80.f, 60.f), paint);
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);

  Path maskPath = {};
  EXPECT_TRUE(getMaskPath(picture, &maskPath));
  EXPECT_EQ(maskPath.getBounds(), Rect::MakeXYWH(10.f, 20.f, 80.f, 60.f));

  // Test 2: RRect - should return valid mask path
  canvas = recorder.beginRecording();
  canvas->drawRRect(RRect::MakeRectXY(Rect::MakeWH(100.f, 80.f), 10.f, 10.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(getMaskPath(picture, &maskPath));
  EXPECT_EQ(maskPath.getBounds(), Rect::MakeWH(100.f, 80.f));

  // Test 3: Path - should return valid mask path
  canvas = recorder.beginRecording();
  Path circlePath = {};
  circlePath.addOval(Rect::MakeWH(80.f, 80.f));
  canvas->drawPath(circlePath, paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(getMaskPath(picture, &maskPath));
  EXPECT_EQ(maskPath.getBounds(), Rect::MakeWH(80.f, 80.f));

  // Test 4: With matrix transformation
  canvas = recorder.beginRecording();
  canvas->translate(20.f, 30.f);
  canvas->drawRect(Rect::MakeWH(50.f, 40.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(getMaskPath(picture, &maskPath));
  EXPECT_EQ(maskPath.getBounds(), Rect::MakeXYWH(20.f, 30.f, 50.f, 40.f));

  // Test 5: With clip - path should be clipped
  canvas = recorder.beginRecording();
  canvas->clipRect(Rect::MakeWH(60.f, 60.f));
  canvas->drawRect(Rect::MakeWH(100.f, 100.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(getMaskPath(picture, &maskPath));
  EXPECT_EQ(maskPath.getBounds(), Rect::MakeWH(60.f, 60.f));

  // Test 6: Semi-transparent color - should NOT return mask path
  canvas = recorder.beginRecording();
  paint.setAlpha(0.5f);
  canvas->drawRect(Rect::MakeWH(100.f, 100.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_FALSE(getMaskPath(picture, &maskPath));
  paint.setAlpha(1.0f);

  // Test 7: With color filter - should NOT return mask path
  canvas = recorder.beginRecording();
  paint.setColorFilter(ColorFilter::Blend(Color::Red(), BlendMode::Multiply));
  canvas->drawRect(Rect::MakeWH(100.f, 100.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_FALSE(getMaskPath(picture, &maskPath));
  paint.setColorFilter(nullptr);

  // Test 8: With mask filter - should NOT return mask path
  canvas = recorder.beginRecording();
  auto maskShader = Shader::MakeColorShader(Color::White());
  paint.setMaskFilter(MaskFilter::MakeShader(maskShader));
  canvas->drawRect(Rect::MakeWH(100.f, 100.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_FALSE(getMaskPath(picture, &maskPath));
  paint.setMaskFilter(nullptr);

  // Test 9: Draw image - should NOT return mask path
  canvas = recorder.beginRecording();
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  canvas->drawImage(image);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_FALSE(getMaskPath(picture, &maskPath));

  // Test 10: Inverse fill path - should return mask path
  canvas = recorder.beginRecording();
  Path inversePath = {};
  inversePath.addRect(Rect::MakeWH(50.f, 50.f));
  inversePath.addRect(Rect::MakeLTRB(10.f, 10.f, 60.f, 60.f));
  inversePath.setFillType(PathFillType::InverseWinding);
  ASSERT_TRUE(inversePath.isInverseFillType());
  canvas->drawPath(inversePath, paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(getMaskPath(picture, &maskPath));

  // Test 11: Multiple draws - should combine paths
  canvas = recorder.beginRecording();
  canvas->drawRect(Rect::MakeXYWH(0.f, 0.f, 50.f, 50.f), paint);
  canvas->drawRect(Rect::MakeXYWH(60.f, 60.f, 50.f, 50.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(getMaskPath(picture, &maskPath));
  EXPECT_EQ(maskPath.getBounds(), Rect::MakeWH(110.f, 110.f));
  // Disjoint draws must keep concatenating: a boolean pass would leave an even-odd result behind
  // and make every later draw pay for another boolean operation.
  EXPECT_EQ(maskPath.getFillType(), PathFillType::Winding);
  int moveCount = 0;
  for (const auto& segment : maskPath) {
    if (segment.verb == PathVerb::Move) {
      moveCount++;
    }
  }
  EXPECT_EQ(moveCount, 2) << "each disjoint draw should contribute its own contour";

  // Test 12: Transparent draw - should abort
  canvas = recorder.beginRecording();
  paint.setAlpha(0.5f);
  canvas->drawRect(Rect::MakeWH(100.f, 100.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_FALSE(getMaskPath(picture, &maskPath));

  // Test 13: With stroke
  paint.setAlpha(1.0f);
  canvas = recorder.beginRecording();
  paint.setStyle(PaintStyle::Stroke);
  paint.setStroke(Stroke(10.0f));
  canvas->drawRect(Rect::MakeWH(80.f, 80.f), paint);
  picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(getMaskPath(picture, &maskPath));
  EXPECT_EQ(maskPath.getBounds(), Rect::MakeXYWH(-5, -5, 90, 90));

  // Verify by reading pixels - draw the mask path and check pixel coverage
  paint.reset();
  paint.setColor(Color::Red());
  surface->getCanvas()->clear();
  surface->getCanvas()->drawPath(maskPath, paint);

  Bitmap bitmap = {};
  bitmap.allocPixels(200, 200);
  auto pixels = bitmap.lockPixels();
  ASSERT_TRUE(surface->readPixels(bitmap.info(), pixels));
  bitmap.unlockPixels();

  // Check that pixel at (2, 2) is red (inside the stroke area, near top-left corner)
  auto colorStroke = bitmap.getColor(2, 2);
  EXPECT_EQ(colorStroke, Color::Red());

  // Check that pixel at (40, 40) is transparent (inside the rect, outside the stroke area)
  auto colorCenter = bitmap.getColor(40, 40);
  EXPECT_EQ(colorCenter, Color::Transparent());

  // Check that pixel at (100, 100) is transparent (outside the stroke bounds)
  auto colorOutside = bitmap.getColor(100, 100);
  EXPECT_EQ(colorOutside, Color::Transparent());
}

/**
 * Verifies the complexity guards in MaskContext that protect against runaway PathOp::Union cost
 * when the source picture is too large or contains very dense paths. All three guards must abort
 * extraction so callers can fall back to the MaskFilter shader path.
 */
TGFX_TEST(PictureTest, MaskPathComplexAbort) {
  auto getMaskPath = [](const std::shared_ptr<Picture>& picture, Path* maskPath) -> bool {
    return MaskContext::GetMaskPath(picture, maskPath);
  };
  Paint paint = {};
  paint.setColor(Color::Black());

  // Guard 1: drawCount budget at the top level. 31 draws exceeds the 30-op cap.
  {
    PictureRecorder recorder = {};
    auto* canvas = recorder.beginRecording();
    for (int i = 0; i < 31; ++i) {
      canvas->drawRect(Rect::MakeXYWH(static_cast<float>(i), 0.f, 1.f, 1.f), paint);
    }
    auto picture = recorder.finishRecordingAsPicture();
    ASSERT_TRUE(picture != nullptr);
    Path maskPath = {};
    EXPECT_FALSE(getMaskPath(picture, &maskPath));
  }

  // Guard 2: accumulated-verb circuit breaker. A single drawPath with thousands of segments
  // stays under the drawCount budget but blows past the projected-verb cap before Union runs.
  {
    Path densePath = {};
    densePath.moveTo(0.f, 0.f);
    for (int i = 1; i < 4000; ++i) {
      densePath.lineTo(static_cast<float>(i), static_cast<float>(i & 1));
    }
    densePath.close();
    PictureRecorder recorder = {};
    auto* canvas = recorder.beginRecording();
    canvas->drawPath(densePath, paint);
    auto picture = recorder.finishRecordingAsPicture();
    ASSERT_TRUE(picture != nullptr);
    TGFX_PRIVATE_ACCESS(EXPECT_LE(picture->drawCount, 30u));
    Path maskPath = {};
    EXPECT_FALSE(getMaskPath(picture, &maskPath));
  }

  // Guard 3: drawCount budget propagates into nested pictures. A small outer picture that
  // embeds an oversized inner picture must abort, otherwise the inner replay would bypass the
  // top-level cap.
  {
    PictureRecorder innerRecorder = {};
    auto* innerCanvas = innerRecorder.beginRecording();
    for (int i = 0; i < 31; ++i) {
      innerCanvas->drawRect(Rect::MakeXYWH(static_cast<float>(i), 0.f, 1.f, 1.f), paint);
    }
    auto innerPicture = innerRecorder.finishRecordingAsPicture();
    ASSERT_TRUE(innerPicture != nullptr);

    PictureRecorder outerRecorder = {};
    auto* outerCanvas = outerRecorder.beginRecording();
    outerCanvas->drawPicture(innerPicture);
    auto outerPicture = outerRecorder.finishRecordingAsPicture();
    ASSERT_TRUE(outerPicture != nullptr);
    Path maskPath = {};
    EXPECT_FALSE(getMaskPath(outerPicture, &maskPath));
  }

  // Sanity: a small simple picture still succeeds, ensuring the new guards don't over-trigger.
  {
    PictureRecorder recorder = {};
    auto* canvas = recorder.beginRecording();
    canvas->drawRect(Rect::MakeWH(50.f, 50.f), paint);
    auto picture = recorder.finishRecordingAsPicture();
    ASSERT_TRUE(picture != nullptr);
    Path maskPath = {};
    EXPECT_TRUE(getMaskPath(picture, &maskPath));
  }
}

TGFX_TEST(PictureTest, RRectPlayback) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  const auto rRect = RRect::MakeRectXY(Rect::MakeXYWH(5, 5, 100, 100), 20, 20, 0.5f);
  PictureRecorder recorder = {};
  Paint strokePaint;
  strokePaint.setStyle(PaintStyle::Stroke);
  strokePaint.setStroke(Stroke(10));
  recorder.beginRecording()->drawRRect(rRect, strokePaint);
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);

  // A stroked smoothed RRect recorded and played back under the identity matrix.
  canvas->drawPicture(picture);
  TGFX_PRIVATE_ACCESS({
    auto* task = FlushAndGetLastRenderTask(surface);
    EXPECT_EQ(task->drawOps.back()->type(), DrawOp::Type::RRectDrawOp);
  });
  // The same picture played back under a scale that pushes its stroke reach beyond the distance
  // limit.
  canvas->scale(20, 20);
  canvas->drawPicture(picture);
  TGFX_PRIVATE_ACCESS({
    auto* task = FlushAndGetLastRenderTask(surface);
    EXPECT_EQ(task->drawOps.back()->type(), DrawOp::Type::ShapeDrawOp);
  });
}
}  // namespace tgfx
