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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "core/utils/Types.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ImageLayer.h"
#include "tgfx/layers/Layer.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/ShapeStyle.h"
#include "tgfx/layers/SolidLayer.h"
#include "tgfx/layers/TextLayer.h"
#include "tgfx/layers/VectorLayer.h"
#include "tgfx/layers/filters/BlurFilter.h"
#include "tgfx/layers/filters/DropShadowFilter.h"
#include "tgfx/layers/filters/NoiseFilter.h"
#include "tgfx/layers/filters/TextureFilter.h"
#include "tgfx/layers/layerstyles/BackgroundBlurStyle.h"
#include "tgfx/layers/layerstyles/DropShadowStyle.h"
#include "tgfx/layers/layerstyles/GlassStyle.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/SolidColor.h"
#include "utils/Baseline.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

constexpr int SurfaceSize = 520;
constexpr float ImageScale = 0.22f;
constexpr float ImageOffset = 50.0f;
constexpr int CompositionGap = 4;
constexpr int CompositionSize = SurfaceSize * 2 + CompositionGap;

struct RenderedScene {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels = {};
};

struct DiffMetrics {
  double mean = 0.0;
  int max = 0;
  double fractionOverFour = 0.0;
};

class RecordingLayerFilter : public LayerFilter {
 public:
  static std::shared_ptr<RecordingLayerFilter> Make() {
    return std::shared_ptr<RecordingLayerFilter>(new RecordingLayerFilter());
  }

  const std::vector<Rect>& contentBounds() const {
    return _contentBounds;
  }

 protected:
  std::shared_ptr<Image> onFilterImage(std::shared_ptr<Image> input, float,
                                       const Rect& contentBounds, const Point&, Point*) override {
    _contentBounds.push_back(contentBounds);
    return input;
  }

 private:
  RecordingLayerFilter() = default;

  std::vector<Rect> _contentBounds = {};
};

class FilterContentSolidLayer : public SolidLayer {
 public:
  static std::shared_ptr<FilterContentSolidLayer> Make() {
    return std::shared_ptr<FilterContentSolidLayer>(new FilterContentSolidLayer());
  }

  void setFilterContentSize(const std::optional<Size>& value) {
    if (value == _filterContentSize) {
      return;
    }
    _filterContentSize = value;
    invalidateContent();
  }

 protected:
  std::optional<Size> onGetFilterContentSize() const override {
    return _filterContentSize;
  }

 private:
  std::optional<Size> _filterContentSize = std::nullopt;
};

DiffMetrics CompareScenes(const RenderedScene& first, const RenderedScene& second) {
  DiffMetrics result = {};
  if (first.width != second.width || first.height != second.height ||
      first.pixels.size() != second.pixels.size() || first.pixels.empty()) {
    result.mean = 255.0;
    result.max = 255;
    result.fractionOverFour = 1.0;
    return result;
  }
  uint64_t total = 0;
  uint64_t pixelsOverFour = 0;
  auto pixelCount = static_cast<uint64_t>(first.width) * static_cast<uint64_t>(first.height);
  for (uint64_t pixel = 0; pixel < pixelCount; ++pixel) {
    int maxDifference = 0;
    for (size_t channel = 0; channel < 4; ++channel) {
      auto index = pixel * 4 + channel;
      auto difference =
          std::abs(static_cast<int>(first.pixels[index]) - static_cast<int>(second.pixels[index]));
      total += static_cast<uint64_t>(difference);
      maxDifference = std::max(maxDifference, difference);
    }
    result.max = std::max(result.max, maxDifference);
    if (maxDifference > 4) {
      pixelsOverFour++;
    }
  }
  result.mean = static_cast<double>(total) / static_cast<double>(pixelCount * 4);
  result.fractionOverFour = static_cast<double>(pixelsOverFour) / static_cast<double>(pixelCount);
  return result;
}

DiffMetrics CompareSceneRegion(const RenderedScene& first, const RenderedScene& second,
                               const Rect& region) {
  DiffMetrics result = {};
  if (first.width != second.width || first.height != second.height ||
      first.pixels.size() != second.pixels.size() || first.pixels.empty()) {
    result.mean = 255.0;
    result.max = 255;
    result.fractionOverFour = 1.0;
    return result;
  }
  auto left = std::max(0, static_cast<int>(std::floor(region.left)));
  auto top = std::max(0, static_cast<int>(std::floor(region.top)));
  auto right = std::min(first.width, static_cast<int>(std::ceil(region.right)));
  auto bottom = std::min(first.height, static_cast<int>(std::ceil(region.bottom)));
  if (left >= right || top >= bottom) {
    result.mean = 255.0;
    result.max = 255;
    result.fractionOverFour = 1.0;
    return result;
  }
  uint64_t total = 0;
  uint64_t pixelsOverFour = 0;
  uint64_t pixelCount = static_cast<uint64_t>(right - left) * static_cast<uint64_t>(bottom - top);
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      auto pixel =
          (static_cast<size_t>(y) * static_cast<size_t>(first.width) + static_cast<size_t>(x)) * 4;
      int maxDifference = 0;
      for (size_t channel = 0; channel < 4; ++channel) {
        auto difference = std::abs(static_cast<int>(first.pixels[pixel + channel]) -
                                   static_cast<int>(second.pixels[pixel + channel]));
        total += static_cast<uint64_t>(difference);
        maxDifference = std::max(maxDifference, difference);
      }
      result.max = std::max(result.max, maxDifference);
      if (maxDifference > 4) {
        pixelsOverFour++;
      }
    }
  }
  result.mean = static_cast<double>(total) / static_cast<double>(pixelCount * 4);
  result.fractionOverFour = static_cast<double>(pixelsOverFour) / static_cast<double>(pixelCount);
  return result;
}

bool HasRenderedContent(const RenderedScene& scene) {
  if (scene.width <= 0 || scene.height <= 0 ||
      scene.pixels.size() !=
          static_cast<size_t>(scene.width) * static_cast<size_t>(scene.height) * 4) {
    return false;
  }
  int differingPixels = 0;
  for (size_t offset = 0; offset < scene.pixels.size(); offset += 4) {
    for (size_t channel = 0; channel < 4; ++channel) {
      if (std::abs(static_cast<int>(scene.pixels[offset + channel]) -
                   static_cast<int>(scene.pixels[channel])) > 4) {
        differingPixels++;
        break;
      }
    }
  }
  return differingPixels > 16;
}

bool HasVisiblePixels(const RenderedScene& scene) {
  if (scene.width <= 0 || scene.height <= 0 ||
      scene.pixels.size() !=
          static_cast<size_t>(scene.width) * static_cast<size_t>(scene.height) * 4) {
    return false;
  }
  for (size_t offset = 0; offset < scene.pixels.size(); offset += 4) {
    if (scene.pixels[offset + 3] != 0 &&
        (scene.pixels[offset] != 255 || scene.pixels[offset + 1] != 255 ||
         scene.pixels[offset + 2] != 255)) {
      return true;
    }
  }
  return false;
}

std::shared_ptr<Image> MakeSplitImage(int size) {
  auto info = ImageInfo::Make(size, size, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(static_cast<size_t>(size) * static_cast<size_t>(size) * 4);
  const uint8_t colors[4][4] = {{255, 0, 0, 255},
                                {0, 0, 255, 255},
                                {0, 255, 0, 255},
                                {235, 190, 45, 255}};
  auto half = size / 2;
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      const auto* color = colors[(y >= half ? 2 : 0) + (x >= half ? 1 : 0)];
      auto offset =
          (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        pixels[offset + channel] = color[channel];
      }
    }
  }
  auto data = Data::MakeWithCopy(pixels.data(), pixels.size());
  return Image::MakeFrom(info, std::move(data));
}

std::shared_ptr<Image> MakeTilePhasePatternImage(int width, int height) {
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      auto checker = ((x / 17) + (y / 13)) & 1;
      auto stripe = static_cast<uint8_t>((x * 7 + y * 11) & 255);
      auto wave = static_cast<uint8_t>(127.5f + 127.5f * std::sin(static_cast<float>(x) * 0.071f +
                                                                  static_cast<float>(y) * 0.053f));
      auto offset =
          (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
      pixels[offset] = checker ? stripe : wave;
      pixels[offset + 1] = checker ? wave : stripe;
      pixels[offset + 2] = static_cast<uint8_t>((x * 3 + y * 5) & 255);
      pixels[offset + 3] = 255;
    }
  }
  auto data = Data::MakeWithCopy(pixels.data(), pixels.size());
  return Image::MakeFrom(info, std::move(data));
}

int MaxAlphaExcess(const RenderedScene& result, const RenderedScene& original) {
  if (result.width != original.width || result.height != original.height ||
      result.pixels.size() != original.pixels.size()) {
    return 255;
  }
  int maximumExcess = 0;
  for (size_t offset = 3; offset < result.pixels.size(); offset += 4) {
    maximumExcess = std::max(maximumExcess, static_cast<int>(result.pixels[offset]) -
                                                static_cast<int>(original.pixels[offset]));
  }
  return maximumExcess;
}

int MaxAlphaDifference(const RenderedScene& result, const RenderedScene& original) {
  if (result.width != original.width || result.height != original.height ||
      result.pixels.size() != original.pixels.size()) {
    return 255;
  }
  int maximumDifference = 0;
  for (size_t offset = 3; offset < result.pixels.size(); offset += 4) {
    maximumDifference =
        std::max(maximumDifference, std::abs(static_cast<int>(result.pixels[offset]) -
                                             static_cast<int>(original.pixels[offset])));
  }
  return maximumDifference;
}

int CountDarkCoveragePixels(const RenderedScene& scene, int minimumAlpha) {
  int count = 0;
  for (size_t offset = 0; offset < scene.pixels.size(); offset += 4) {
    auto alpha = static_cast<int>(scene.pixels[offset + 3]);
    if (alpha < minimumAlpha) {
      continue;
    }
    auto maximumRgb = std::max({static_cast<int>(scene.pixels[offset]),
                                static_cast<int>(scene.pixels[offset + 1]),
                                static_cast<int>(scene.pixels[offset + 2])});
    if (maximumRgb * 4 < alpha) {
      count++;
    }
  }
  return count;
}

using LayerFactory = std::function<std::shared_ptr<Layer>()>;

RenderedScene ReadScene(const std::shared_ptr<Surface>& surface) {
  if (surface == nullptr) {
    return {};
  }
  RenderedScene result = {surface->width(), surface->height(), {}};
  result.pixels.resize(static_cast<size_t>(surface->width()) *
                       static_cast<size_t>(surface->height()) * 4);
  auto info =
      ImageInfo::Make(result.width, result.height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  if (!surface->readPixels(info, result.pixels.data())) {
    result.pixels.assign(result.pixels.size(), 0);
  }
  return result;
}

std::shared_ptr<Layer> MakeTilePhaseImageLayer(const std::shared_ptr<Image>& image,
                                               std::optional<bool> preserveInputAlpha) {
  auto layer = ImageLayer::Make();
  layer->setImage(image);
  if (preserveInputAlpha) {
    layer->setFilters({TextureFilter::Make(24.0f, 24.0f, 12.0f, 3491, *preserveInputAlpha)});
  }
  return layer;
}

std::shared_ptr<Layer> MakeTilePhaseNoiseLayer(bool filtered) {
  auto layer = SolidLayer::Make();
  layer->setWidth(900.0f);
  layer->setHeight(760.0f);
  layer->setColor(Color::FromRGBA(60, 120, 200));
  if (filtered) {
    layer->setFilters({NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 255), 42.0f)});
  }
  return layer;
}

std::shared_ptr<Layer> MakeTilePhaseShapeLayer(const std::shared_ptr<Image>& repeatImage,
                                               bool noise,
                                               std::optional<bool> texturePreserveInputAlpha) {
  auto layer = ShapeLayer::Make();
  Path path = {};
  path.addOval(Rect::MakeXYWH(20.0f, 10.0f, 760.0f, 700.0f));
  layer->setPath(path);
  layer->setFillStyle(
      ShapeStyle::Make(Shader::MakeImageShader(repeatImage, TileMode::Repeat, TileMode::Repeat)));
  auto filters = std::vector<std::shared_ptr<LayerFilter>>();
  if (noise) {
    filters.push_back(
        NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 255, 255, 180), 42.0f));
  }
  if (texturePreserveInputAlpha) {
    filters.push_back(TextureFilter::Make(24.0f, 24.0f, 12.0f, 3491, *texturePreserveInputAlpha));
  }
  layer->setFilters(filters);
  return layer;
}

std::shared_ptr<Layer> MakeTilePhaseStyledShapeLayer(
    const std::shared_ptr<Image>& repeatImage, bool backgroundBlur,
    std::optional<bool> texturePreserveInputAlpha) {
  auto layer = MakeTilePhaseShapeLayer(repeatImage, false, texturePreserveInputAlpha);
  if (backgroundBlur) {
    layer->setLayerStyles({BackgroundBlurStyle::Make(8.0f, 8.0f)});
  } else {
    layer->setLayerStyles({GlassStyle::Make(70.0f, 50.0f, 20.0f, 25.0f, 20.0f, 135.0f, 60.0f)});
  }
  return layer;
}

RenderedScene RenderTilePhaseScene(Context* context, const LayerFactory& makeLayer, RenderMode mode,
                                   const LayerFactory& makeBackground = {}) {
  auto surface = Surface::Make(context, 512, 512);
  if (surface == nullptr) {
    return {};
  }
  DisplayList displayList;
  displayList.setBackgroundColor(Color::White());
  displayList.setRenderMode(mode);
  if (mode == RenderMode::Tiled) {
    displayList.setTileSize(128);
    displayList.setTileUpdateMode(TileUpdateMode::Immediate);
  }
  if (makeBackground) {
    displayList.root()->addChild(makeBackground());
  }
  displayList.root()->addChild(makeLayer());
  if (mode == RenderMode::Tiled) {
    displayList.render(surface.get());
    displayList.setContentOffset(-128.0f, -128.0f);
    displayList.render(surface.get(), false);
  } else {
    displayList.setContentOffset(-128.0f, -128.0f);
    displayList.render(surface.get());
  }
  return ReadScene(surface);
}

RenderedScene RenderLayerScene(Context* context, const LayerFactory& makeLayer,
                               const std::shared_ptr<LayerFilter>& filter) {
  constexpr int size = 320;
  auto surface = Surface::Make(context, size, size);
  if (surface == nullptr) {
    return {};
  }
  DisplayList displayList;
  auto layer = makeLayer();
  if (filter != nullptr) {
    layer->setFilters({filter});
  }
  displayList.root()->addChild(layer);
  displayList.render(surface.get());
  return ReadScene(surface);
}

std::shared_ptr<TextureFilter> MakeTexture(bool preserveInputAlpha) {
  return TextureFilter::Make(25.0f, 25.0f, 20.0f, 3491, preserveInputAlpha);
}

std::shared_ptr<Image> MakeLargeSolidPicture(int width, int height) {
  PictureRecorder recorder = {};
  auto* canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setAntiAlias(false);
  paint.setColor(Color::FromRGBA(235, 150, 60));
  canvas->drawRect(Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)), paint);
  return Image::MakeFrom(recorder.finishRecordingAsPicture(), width, height);
}

std::shared_ptr<Surface> ComposeSceneGrid(Context* context,
                                          const std::vector<RenderedScene>& scenes, int columns) {
  if (context == nullptr || scenes.empty() || columns <= 0) {
    return nullptr;
  }
  int cellWidth = 0;
  int cellHeight = 0;
  for (const auto& scene : scenes) {
    if (scene.width <= 0 || scene.height <= 0 ||
        scene.pixels.size() !=
            static_cast<size_t>(scene.width) * static_cast<size_t>(scene.height) * 4) {
      return nullptr;
    }
    cellWidth = std::max(cellWidth, scene.width);
    cellHeight = std::max(cellHeight, scene.height);
  }
  auto rows = (static_cast<int>(scenes.size()) + columns - 1) / columns;
  auto width = columns * cellWidth + (columns - 1) * CompositionGap;
  auto height = rows * cellHeight + (rows - 1) * CompositionGap;
  auto composition = Surface::Make(context, width, height);
  if (composition == nullptr) {
    return nullptr;
  }
  auto canvas = composition->getCanvas();
  canvas->clear(Color::White());
  for (size_t index = 0; index < scenes.size(); ++index) {
    const auto& scene = scenes[index];
    auto info =
        ImageInfo::Make(scene.width, scene.height, ColorType::RGBA_8888, AlphaType::Premultiplied);
    auto data = Data::MakeWithCopy(scene.pixels.data(), scene.pixels.size());
    auto image = Image::MakeFrom(info, std::move(data));
    if (image == nullptr) {
      return nullptr;
    }
    auto column = static_cast<int>(index) % columns;
    auto row = static_cast<int>(index) / columns;
    auto left = static_cast<float>(column * (cellWidth + CompositionGap));
    auto top = static_cast<float>(row * (cellHeight + CompositionGap));
    canvas->drawImage(std::move(image), left, top,
                      SamplingOptions(FilterMode::Nearest, MipmapMode::None));
  }
  return composition;
}

std::shared_ptr<Surface> ComposeScenes(Context* context,
                                       const std::shared_ptr<Surface> (&scenes)[4]) {
  auto composition = Surface::Make(context, CompositionSize, CompositionSize);
  if (composition == nullptr) {
    return nullptr;
  }
  auto canvas = composition->getCanvas();
  canvas->clear(Color::White());
  for (int index = 0; index < 4; ++index) {
    auto left = static_cast<float>((index % 2) * (SurfaceSize + CompositionGap));
    auto top = static_cast<float>((index / 2) * (SurfaceSize + CompositionGap));
    canvas->drawImage(scenes[index]->makeImageSnapshot(), left, top);
  }
  return composition;
}

std::shared_ptr<Surface> RenderSceneSurface(
    Context* context, const std::shared_ptr<Image>& image,
    const std::vector<std::shared_ptr<LayerFilter>>& filters,
    const std::vector<std::shared_ptr<LayerStyle>>& styles = {}) {
  auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
  if (surface == nullptr) {
    return nullptr;
  }

  DisplayList displayList;
  displayList.setBackgroundColor(Color::White());

  auto layer = ImageLayer::Make();
  layer->setImage(image);
  auto matrix = Matrix::MakeScale(ImageScale);
  matrix.postTranslate(ImageOffset, ImageOffset);
  layer->setMatrix(matrix);
  layer->setFilters(filters);
  layer->setLayerStyles(styles);
  displayList.root()->addChild(layer);
  displayList.render(surface.get());
  return surface;
}

std::shared_ptr<GlassStyle> MakeGlassStyle() {
  return GlassStyle::Make(70.0f, 50.0f, 20.0f, 25.0f, 20.0f, 135.0f, 60.0f);
}

std::shared_ptr<Surface> RenderGlassSceneSurface(
    Context* context, const std::shared_ptr<Image>& background,
    const std::vector<std::shared_ptr<LayerFilter>>& filters,
    const std::vector<std::shared_ptr<LayerStyle>>& styles) {
  constexpr float glassWidth = 260.0f;
  constexpr float glassHeight = 180.0f;
  auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
  if (surface == nullptr) {
    return nullptr;
  }

  DisplayList displayList;
  auto backgroundLayer = ImageLayer::Make();
  backgroundLayer->setImage(background);
  backgroundLayer->setMatrix(
      Matrix::MakeScale(static_cast<float>(SurfaceSize) / static_cast<float>(background->width())));
  displayList.root()->addChild(backgroundLayer);

  auto glass = SolidLayer::Make();
  glass->setWidth(glassWidth);
  glass->setHeight(glassHeight);
  glass->setRadiusX(30.0f);
  glass->setRadiusY(30.0f);
  glass->setColor(Color::FromRGBA(255, 255, 255, 90));
  glass->setMatrix(Matrix::MakeTrans((static_cast<float>(SurfaceSize) - glassWidth) * 0.5f,
                                     (static_cast<float>(SurfaceSize) - glassHeight) * 0.5f));
  glass->setLayerStyles(styles);
  glass->setFilters(filters);
  displayList.root()->addChild(glass);

  displayList.render(surface.get());
  return surface;
}

}  // namespace

TGFX_TEST(TextureLayerIntegrationTest, ClipComposition) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto renderSolid = [&](bool preserveInputAlpha) {
    auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
    if (surface == nullptr) {
      return surface;
    }
    DisplayList displayList;
    displayList.setBackgroundColor(Color::White());
    auto layer = SolidLayer::Make();
    layer->setWidth(280.0f);
    layer->setHeight(180.0f);
    layer->setColor(Color::FromRGBA(249, 190, 113));
    layer->setMatrix(Matrix::MakeTrans(120.0f, 170.0f));
    layer->setFilters({MakeTexture(preserveInputAlpha)});
    displayList.root()->addChild(layer);
    displayList.render(surface.get());
    return surface;
  };

  const std::shared_ptr<Surface> scenes[] = {
      RenderSceneSurface(context, image, {MakeTexture(false)}),
      RenderSceneSurface(context, image, {MakeTexture(true)}),
      renderSolid(false),
      renderSolid(true),
  };
  for (const auto& scene : scenes) {
    ASSERT_TRUE(scene != nullptr);
  }

  EXPECT_TRUE(Baseline::Compare(ComposeScenes(context, scenes),
                                "TextureLayerIntegrationTest/ClipComposition"));
}

TGFX_TEST(TextureLayerIntegrationTest, EffectComposition) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto shadow = [] {
    return DropShadowStyle::Make(18.0f, 18.0f, 8.0f, 8.0f, Color::FromRGBA(0, 0, 0, 180));
  };
  const std::shared_ptr<Surface> scenes[] = {
      RenderSceneSurface(
          context, image,
          {MakeTexture(false),
           DropShadowFilter::Make(18.0f, 18.0f, 8.0f, 8.0f, Color::FromRGBA(0, 0, 0, 180))}),
      RenderSceneSurface(context, image, {MakeTexture(false), BlurFilter::Make(5.0f, 5.0f)}),
      RenderGlassSceneSurface(context, image, {MakeTexture(true)}, {MakeGlassStyle(), shadow()}),
      RenderGlassSceneSurface(context, image, {MakeTexture(true)}, {shadow(), MakeGlassStyle()}),
  };
  for (const auto& scene : scenes) {
    ASSERT_TRUE(scene != nullptr);
  }

  EXPECT_TRUE(Baseline::Compare(ComposeScenes(context, scenes),
                                "TextureLayerIntegrationTest/EffectComposition"));
}

TGFX_TEST(TextureLayerIntegrationTest, ClipOnKeepsTextureAfterBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeSplitImage(320);
  ASSERT_TRUE(image != nullptr);

  auto blurred = ReadScene(RenderSceneSurface(context, image, {BlurFilter::Make(5.0f, 5.0f)}));
  auto textured = ReadScene(RenderSceneSurface(
      context, image,
      {BlurFilter::Make(5.0f, 5.0f), TextureFilter::Make(25.0f, 25.0f, 20.0f, 3491, true)}));
  ASSERT_TRUE(HasRenderedContent(blurred));
  ASSERT_TRUE(HasRenderedContent(textured));
  EXPECT_GT(CompareScenes(blurred, textured).mean, 0.01);
  EXPECT_LE(MaxAlphaDifference(textured, blurred), 2);
  EXPECT_EQ(CountDarkCoveragePixels(textured, 8), 0);
}

TGFX_TEST(TextureLayerIntegrationTest, LargePictureNoiseChainsStayVisible) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto side = context->gpu()->limits()->maxTextureDimension2D + 128;
  auto image = MakeLargeSolidPicture(side, side);
  ASSERT_TRUE(image != nullptr);

  auto render = [&](RenderMode mode, const std::vector<std::shared_ptr<LayerFilter>>& filters) {
    auto surface = Surface::Make(context, 512, 512);
    if (surface == nullptr) {
      return RenderedScene{};
    }
    DisplayList displayList;
    displayList.setRenderMode(mode);
    if (mode == RenderMode::Tiled) {
      displayList.setTileSize(128);
      displayList.setTileUpdateMode(TileUpdateMode::Immediate);
    }
    auto layer = ImageLayer::Make();
    layer->setImage(image);
    auto matrix = Matrix::MakeScale(384.0f / static_cast<float>(side));
    matrix.postTranslate(64.0f, 64.0f);
    layer->setMatrix(matrix);
    layer->setFilters(filters);
    displayList.root()->addChild(layer);
    displayList.render(surface.get());
    return ReadScene(surface);
  };

  auto noise = NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 255, 255, 180), 42.0f);
  auto texture = TextureFilter::Make(24.0f, 24.0f, 12.0f, 3491, true);
  ASSERT_TRUE(noise != nullptr);
  ASSERT_TRUE(texture != nullptr);
  const std::vector<std::pair<const char*, std::vector<std::shared_ptr<LayerFilter>>>> chains = {
      {"noise then texture", {noise, texture}},
      {"texture then noise", {texture, noise}},
  };
  auto control = render(RenderMode::Direct, {});
  ASSERT_TRUE(HasRenderedContent(control));
  for (const auto& chain : chains) {
    SCOPED_TRACE(chain.first);
    auto direct = render(RenderMode::Direct, chain.second);
    auto tiled = render(RenderMode::Tiled, chain.second);
    ASSERT_TRUE(HasRenderedContent(direct));
    ASSERT_TRUE(HasRenderedContent(tiled));
    EXPECT_GT(CompareScenes(direct, control).mean, 0.01);
    EXPECT_LE(CompareScenes(direct, tiled).mean, 0.3);
  }
}

TGFX_TEST(TextureLayerIntegrationTest, PublicFilterContract) {
  auto filter = TextureFilter::Make(25.0f, 18.0f, 12.0f, 3491, true);
  ASSERT_TRUE(filter != nullptr);
  EXPECT_EQ(filter->sizeX(), 25.0f);
  EXPECT_EQ(filter->sizeY(), 18.0f);
  EXPECT_EQ(filter->radius(), 12.0f);
  EXPECT_EQ(filter->seed(), 3491U);
  EXPECT_TRUE(filter->preserveInputAlpha());
  EXPECT_EQ(Types::Get(filter.get()), Types::LayerFilterType::TextureFilter);

  filter->setSizeX(32.0f);
  filter->setSizeY(24.0f);
  filter->setRadius(16.0f);
  filter->setSeed(7);
  filter->setPreserveInputAlpha(false);
  EXPECT_EQ(filter->sizeX(), 32.0f);
  EXPECT_EQ(filter->sizeY(), 24.0f);
  EXPECT_EQ(filter->radius(), 16.0f);
  EXPECT_EQ(filter->seed(), 7U);
  EXPECT_FALSE(filter->preserveInputAlpha());
  filter->setSeed(0xF1234567U);
  EXPECT_EQ(filter->seed(), 0xF1234567U);

  filter->setSizeX(101.0f);
  filter->setRadius(1000.0f);
  filter->setSizeY(std::numeric_limits<float>::infinity());
  filter->setRadius(-1.0f);
  EXPECT_EQ(filter->sizeX(), 101.0f);
  EXPECT_EQ(filter->sizeY(), 24.0f);
  EXPECT_EQ(filter->radius(), 1000.0f);
  filter->setRadius(std::numeric_limits<float>::quiet_NaN());
  EXPECT_EQ(filter->radius(), 1000.0f);

  EXPECT_TRUE(TextureFilter::Make(-1.0f, 101.0f, 20.0f) == nullptr);
  EXPECT_TRUE(TextureFilter::Make(25.0f, -1.0f, 20.0f) == nullptr);
  EXPECT_TRUE(TextureFilter::Make(25.0f, 25.0f, -1.0f) == nullptr);
  auto large = TextureFilter::Make(101.0f, 1000.0f, 1000.0f);
  ASSERT_TRUE(large != nullptr);
  EXPECT_EQ(large->sizeX(), 101.0f);
  EXPECT_EQ(large->sizeY(), 1000.0f);
  EXPECT_EQ(large->radius(), 1000.0f);

  auto srcRect = Rect::MakeXYWH(10.0f, 20.0f, 100.0f, 80.0f);
  auto zeroSize = TextureFilter::Make(0.0f, 25.0f, 20.0f);
  ASSERT_TRUE(zeroSize != nullptr);
  EXPECT_EQ(zeroSize->filterBounds(srcRect, 1.0f), srcRect);

  auto zeroRadius = TextureFilter::Make(25.0f, 25.0f, 0.0f);
  ASSERT_TRUE(zeroRadius != nullptr);
  EXPECT_EQ(zeroRadius->filterBounds(srcRect, 1.0f), srcRect);

  filter->setRadius(16.0f);
  EXPECT_EQ(filter->radius(), 16.0f);
  auto bounds = filter->filterBounds(srcRect, 1.0f);
  auto expandedBounds = filter->filterBounds(srcRect, 2.0f);
  EXPECT_EQ(filter->filterBounds(srcRect, 2.0f, MapDirection::Reverse), expandedBounds);
  EXPECT_GT(expandedBounds.width(), srcRect.width());
  EXPECT_GT(expandedBounds.height(), srcRect.height());
  EXPECT_GT(expandedBounds.width(), bounds.width());
  EXPECT_GT(expandedBounds.height(), bounds.height());

  filter->setPreserveInputAlpha(true);
  EXPECT_EQ(filter->filterBounds(srcRect, 2.0f), srcRect);
  EXPECT_EQ(filter->filterBounds(srcRect, 2.0f, MapDirection::Reverse), expandedBounds);
  auto extreme = TextureFilter::Make(25.0f, 25.0f, 1.0e30f);
  ASSERT_TRUE(extreme != nullptr);
  EXPECT_EQ(extreme->filterBounds(srcRect, 1.0f), srcRect);
  EXPECT_EQ(extreme->filterBounds(srcRect, 1.0f, MapDirection::Reverse), srcRect);

  EXPECT_TRUE(TextureFilter::Make(std::numeric_limits<float>::quiet_NaN(), 10.0f, 4.0f) == nullptr);
  EXPECT_TRUE(TextureFilter::Make(10.0f, std::numeric_limits<float>::infinity(), 4.0f) == nullptr);
  EXPECT_TRUE(TextureFilter::Make(10.0f, 10.0f, std::numeric_limits<float>::quiet_NaN()) ==
              nullptr);
}

TGFX_TEST(TextureLayerIntegrationTest, CustomFilterKeepsStableContentBounds) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  const auto expectedBounds = Rect::MakeWH(90.0f, 70.0f);
  for (auto mode : {RenderMode::Direct, RenderMode::Partial, RenderMode::Tiled}) {
    SCOPED_TRACE(static_cast<int>(mode));
    auto surface = Surface::Make(context, 320, 240);
    ASSERT_TRUE(surface != nullptr);
    DisplayList displayList;
    displayList.setRenderMode(mode);
    if (mode == RenderMode::Tiled) {
      displayList.setTileSize(128);
    }
    auto filter = RecordingLayerFilter::Make();
    auto layer = SolidLayer::Make();
    layer->setWidth(90.0f);
    layer->setHeight(70.0f);
    layer->setColor(Color::FromRGBA(40, 120, 210));
    layer->setMatrix(Matrix::MakeTrans(80.0f, 60.0f));
    layer->setFilters({filter});
    displayList.root()->addChild(layer);
    displayList.render(surface.get());

    ASSERT_FALSE(filter->contentBounds().empty());
    for (const auto& bounds : filter->contentBounds()) {
      EXPECT_EQ(bounds, expectedBounds);
    }
  }
}

TGFX_TEST(TextureLayerIntegrationTest, LogicalContentSizeDrivesFilterAnchor) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  for (const auto& desiredSize :
       {std::optional<Size>(std::nullopt), std::optional<Size>(Size::Make(180.0f, 140.0f))}) {
    auto surface = Surface::Make(context, 320, 240);
    ASSERT_TRUE(surface != nullptr);
    auto filter = RecordingLayerFilter::Make();
    auto layer = FilterContentSolidLayer::Make();
    layer->setWidth(90.0f);
    layer->setHeight(70.0f);
    layer->setColor(Color::FromRGBA(40, 120, 210));
    layer->setMatrix(Matrix::MakeTrans(80.0f, 60.0f));
    layer->setFilterContentSize(desiredSize);
    layer->setFilters({filter});

    DisplayList displayList;
    displayList.root()->addChild(layer);
    displayList.render(surface.get());

    auto expected = desiredSize.has_value() ? Rect::MakeWH(desiredSize->width, desiredSize->height)
                                            : Rect::MakeWH(90.0f, 70.0f);
    ASSERT_FALSE(filter->contentBounds().empty());
    for (const auto& bounds : filter->contentBounds()) {
      EXPECT_EQ(bounds, expected);
    }
  }
}

TGFX_TEST(TextureLayerIntegrationTest, TextLayoutSizeDrivesFilterAnchor) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto typeface = MakeTypeface("resources/font/NotoSansSC-Regular.otf");
  ASSERT_TRUE(typeface != nullptr);

  for (float width : {200.0f, 400.0f}) {
    auto surface = Surface::Make(context, 520, 520);
    ASSERT_TRUE(surface != nullptr);
    auto filter = RecordingLayerFilter::Make();
    auto layer = TextLayer::Make();
    layer->setText("Texture");
    layer->setFont(Font(typeface, 52.0f));
    layer->setWidth(width);
    layer->setHeight(80.0f);
    layer->setFilters({filter});

    DisplayList displayList;
    displayList.root()->addChild(layer);
    displayList.render(surface.get());

    ASSERT_FALSE(filter->contentBounds().empty());
    for (const auto& bounds : filter->contentBounds()) {
      EXPECT_EQ(bounds, Rect::MakeWH(width, 80.0f));
    }
  }
}

TGFX_TEST(TextureLayerIntegrationTest, LayerTypeCompatibility) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/assets/bridge.jpg");
  auto typeface = MakeTypeface("resources/font/NotoSansSC-Regular.otf");
  ASSERT_TRUE(image != nullptr);
  ASSERT_TRUE(typeface != nullptr);

  std::vector<std::pair<std::string, LayerFactory>> layerFactories = {};
  layerFactories.emplace_back("solid", [] {
    auto layer = SolidLayer::Make();
    layer->setWidth(140.0f);
    layer->setHeight(90.0f);
    layer->setColor(Color::Red());
    layer->setMatrix(Matrix::MakeTrans(90.0f, 115.0f));
    return std::static_pointer_cast<Layer>(layer);
  });
  layerFactories.emplace_back("shape", [] {
    auto layer = ShapeLayer::Make();
    Path path = {};
    path.addOval(Rect::MakeWH(150.0f, 100.0f));
    layer->setPath(path);
    layer->setFillStyle(ShapeStyle::Make(Color::Green()));
    layer->setMatrix(Matrix::MakeTrans(85.0f, 110.0f));
    return std::static_pointer_cast<Layer>(layer);
  });
  layerFactories.emplace_back("image", [image] {
    auto layer = ImageLayer::Make();
    layer->setImage(image);
    layer->setMatrix(Matrix::MakeScale(0.12f));
    return std::static_pointer_cast<Layer>(layer);
  });
  layerFactories.emplace_back("text", [typeface] {
    auto layer = TextLayer::Make();
    layer->setText("Texture");
    layer->setTextColor(Color::Blue());
    layer->setFont(Font(typeface, 52.0f));
    layer->setMatrix(Matrix::MakeTrans(40.0f, 120.0f));
    return std::static_pointer_cast<Layer>(layer);
  });
  layerFactories.emplace_back("group", [] {
    auto group = Layer::Make();
    auto child = SolidLayer::Make();
    child->setWidth(130.0f);
    child->setHeight(90.0f);
    child->setColor(Color::FromRGBA(240, 150, 40));
    child->setMatrix(Matrix::MakeTrans(10.0f, 10.0f));
    group->addChild(child);
    group->setMatrix(Matrix::MakeTrans(85.0f, 105.0f));
    return group;
  });

  for (const auto& entry : layerFactories) {
    auto original = RenderLayerScene(context, entry.second, nullptr);
    EXPECT_TRUE(HasRenderedContent(original)) << entry.first;
    auto clipped = RenderLayerScene(context, entry.second,
                                    TextureFilter::Make(16.0f, 16.0f, 8.0f, 3491, true));
    auto unclipped = RenderLayerScene(context, entry.second,
                                      TextureFilter::Make(16.0f, 16.0f, 8.0f, 3491, false));
    EXPECT_LE(MaxAlphaDifference(clipped, original), 2) << entry.first;
    if (entry.first == "image") {
      EXPECT_GT(CompareScenes(original, clipped).mean, 0.001) << entry.first;
    }
    EXPECT_GT(MaxAlphaExcess(unclipped, original), 0) << entry.first;
    EXPECT_GT(CompareScenes(original, unclipped).mean, 0.001) << entry.first;
  }
}

TGFX_TEST(TextureLayerIntegrationTest, AnchorStabilityAcrossContentOriginAndFilterChain) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto makeLayer = [](const Point& contentOrigin) {
    auto layer = ShapeLayer::Make();
    Path path = {};
    path.addRect(Rect::MakeWH(120.0f, 90.0f));
    path.transform(Matrix::MakeTrans(contentOrigin.x, contentOrigin.y));
    layer->setPath(path);
    layer->setFillStyle(ShapeStyle::Make(
        Shader::MakeLinearGradient(Point::Make(contentOrigin.x, contentOrigin.y),
                                   Point::Make(contentOrigin.x + 120.0f, contentOrigin.y + 90.0f),
                                   {Color::Red(), Color::Blue()})));
    return layer;
  };
  auto makeFilters = [](int chainMode) {
    auto filter = TextureFilter::Make(16.0f, 12.0f, 8.0f, 3491, false);
    if (chainMode < 0) {
      return std::vector<std::shared_ptr<LayerFilter>>{filter};
    }
    auto shadow = DropShadowFilter::Make(18.0f, 18.0f, 8.0f, 8.0f, Color::FromRGBA(0, 0, 0, 180));
    if (chainMode == 1) {
      return std::vector<std::shared_ptr<LayerFilter>>{shadow, filter};
    }
    return std::vector<std::shared_ptr<LayerFilter>>{filter, shadow};
  };
  auto render = [&](bool offsetPath, int chainMode, int renderCase) {
    constexpr int size = 320;
    auto surface = Surface::Make(context, size, size);
    if (surface == nullptr) {
      return RenderedScene{};
    }
    DisplayList displayList;
    auto mode = renderCase < 3 ? static_cast<RenderMode>(renderCase) : RenderMode::Direct;
    displayList.setRenderMode(mode);
    if (mode == RenderMode::Tiled) {
      displayList.setTileSize(64);
    }
    if (renderCase == 3) {
      displayList.setSubtreeCacheMaxSize(1024);
    }
    Point contentOffset = {};
    auto layer = makeLayer(contentOffset);
    layer->setFilters(makeFilters(chainMode));
    if (offsetPath) {
      contentOffset = Point::Make(60.0f, -30.0f);
      if (renderCase == 3) {
        // The cache scales its longest edge to a power of two. Shift by that edge to keep the
        // raster grid aligned; fractional shifts also change source antialiasing.
        auto bounds = layer->getBounds();
        auto edge = std::max(bounds.width(), bounds.height());
        contentOffset = Point::Make(edge, -edge);
      }
      layer = makeLayer(contentOffset);
      layer->setFilters(makeFilters(chainMode));
    }
    layer->setMatrix(Matrix::MakeTrans(60.0f - contentOffset.x, 70.0f - contentOffset.y));
    displayList.root()->addChild(layer);
    displayList.render(surface.get());
    if (renderCase == 3) {
      displayList.render(surface.get());
    }
    return ReadScene(surface);
  };

  for (auto renderCase : {0, 1, 2, 3}) {
    SCOPED_TRACE(renderCase);
    for (auto chainMode : {-1, 0, 1}) {
      SCOPED_TRACE(chainMode);
      auto offsetContent = render(true, chainMode, renderCase);
      auto transformedContent = render(false, chainMode, renderCase);
      ASSERT_TRUE(HasRenderedContent(offsetContent));
      ASSERT_TRUE(HasRenderedContent(transformedContent));
      if (renderCase == 3) {
        // A fractional cache scale can round mutually compensating source crops by one device
        // pixel. Compare the unaffected interior so this legal raster edge difference cannot hide
        // a stale texture phase.
        auto interior = Rect::MakeLTRB(68.0f, 78.0f, 172.0f, 152.0f);
        auto difference = CompareSceneRegion(offsetContent, transformedContent, interior);
        EXPECT_LE(difference.max, 8);
        EXPECT_EQ(difference.fractionOverFour, 0.0);
      } else {
        auto difference = CompareScenes(offsetContent, transformedContent);
        EXPECT_LE(difference.mean, 0.1);
        EXPECT_LE(difference.fractionOverFour, 0.0005);
        EXPECT_LE(difference.max, 8);
      }
    }
  }
}

TGFX_TEST(TextureLayerIntegrationTest, RenderModesAndCacheInvalidation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto render = [&](RenderMode mode, float initialSizeX, bool mutate) {
    constexpr int size = 320;
    auto surface = Surface::Make(context, size, size);
    if (surface == nullptr) {
      return RenderedScene{};
    }
    DisplayList displayList;
    displayList.setRenderMode(mode);
    displayList.setBackgroundColor(Color::White());
    displayList.setZoomScale(1.25f);
    displayList.setContentOffset(20.0f, 15.0f);
    if (mode == RenderMode::Tiled) {
      displayList.setTileSize(128);
      displayList.setMaxTileCount(64);
    }
    auto filter = TextureFilter::Make(initialSizeX, 16.0f, 6.0f, 3491, false);
    auto layer = SolidLayer::Make();
    layer->setWidth(120.0f);
    layer->setHeight(80.0f);
    layer->setColor(Color::FromRGBA(40, 120, 210));
    layer->setMatrix(Matrix::MakeTrans(60.0f, 70.0f));
    layer->setFilters({filter});
    displayList.root()->addChild(layer);
    displayList.render(surface.get());

    if (mutate) {
      filter->setSizeX(24.0f);
      displayList.render(surface.get());
    }
    return ReadScene(surface);
  };

  auto direct = render(RenderMode::Direct, 16.0f, false);
  auto partial = render(RenderMode::Partial, 16.0f, false);
  auto tiled = render(RenderMode::Tiled, 16.0f, false);
  EXPECT_LE(CompareScenes(direct, partial).mean, 0.1);
  EXPECT_LE(CompareScenes(direct, tiled).mean, 0.1);

  const RenderMode modes[] = {RenderMode::Direct, RenderMode::Partial, RenderMode::Tiled};
  const RenderedScene* initials[] = {&direct, &partial, &tiled};
  for (size_t index = 0; index < 3; ++index) {
    SCOPED_TRACE(index);
    auto mutated = render(modes[index], 16.0f, true);
    EXPECT_GT(CompareScenes(*initials[index], mutated).mean, 0.01);
    auto fresh = render(modes[index], 24.0f, false);
    auto difference = CompareScenes(mutated, fresh);
    EXPECT_LE(difference.mean, 0.1);
    EXPECT_LE(difference.max, 8);
  }

  for (const auto mode : modes) {
    auto zero = render(mode, 0.0f, true);
    auto fresh = render(mode, 24.0f, false);
    auto difference = CompareScenes(zero, fresh);
    EXPECT_LE(difference.mean, 0.1);
    EXPECT_LE(difference.max, 8);
  }
}

TGFX_TEST(TextureLayerIntegrationTest, TiledTextureAcrossZoomAndPartialRefresh) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto render = [&](RenderMode mode, float zoom, bool refresh) {
    auto surface = Surface::Make(context, 640, 640);
    if (!surface) {
      return RenderedScene{};
    }
    DisplayList displayList;
    displayList.setRenderMode(mode);
    displayList.setBackgroundColor(Color::White());
    displayList.setZoomScale(zoom);
    if (mode == RenderMode::Tiled) {
      displayList.setTileSize(128);
      displayList.setMaxTileCount(64);
    }
    auto layer = ImageLayer::Make();
    layer->setImage(image);
    auto matrix = Matrix::MakeScale(520.0f / static_cast<float>(image->width()));
    matrix.postTranslate(23.0f, 31.0f);
    layer->setMatrix(matrix);
    layer->setFilters({TextureFilter::Make(18.0f, 14.0f, 9.0f, 3491, false)});
    displayList.root()->addChild(layer);
    auto marker = SolidLayer::Make();
    marker->setWidth(24.0f);
    marker->setHeight(20.0f);
    marker->setMatrix(Matrix::MakeTrans(186.0f, 172.0f));
    marker->setColor(Color::FromRGBA(220, 40, 50));
    displayList.root()->addChild(marker);
    displayList.render(surface.get());
    if (refresh) {
      marker->setColor(Color::FromRGBA(40, 180, 60));
      displayList.render(surface.get());
    }
    return ReadScene(surface);
  };

  for (auto zoom : {0.5f, 1.0f, 2.0f}) {
    SCOPED_TRACE(zoom);
    auto direct = render(RenderMode::Direct, zoom, false);
    auto tiled = render(RenderMode::Tiled, zoom, false);
    auto refreshedDirect = render(RenderMode::Direct, zoom, true);
    auto refreshedTiled = render(RenderMode::Tiled, zoom, true);
    EXPECT_TRUE(HasRenderedContent(direct));
    auto contentBounds = Rect::MakeXYWH(23.0f * zoom, 31.0f * zoom, 520.0f * zoom, 520.0f * zoom);
    contentBounds.inset(2.0f, 2.0f);
    EXPECT_LE(CompareSceneRegion(direct, tiled, contentBounds).mean, 0.1);
    EXPECT_GT(CompareScenes(tiled, refreshedTiled).mean, 0.001);
    EXPECT_LE(CompareSceneRegion(refreshedDirect, refreshedTiled, contentBounds).mean, 0.1);
    // A displaced edge sample can differ at the outer boundary because direct and tiled rendering
    // cover it with different one-pixel cache edges.
    EXPECT_LE(CompareScenes(direct, tiled).mean, 0.3);
    EXPECT_LE(CompareScenes(refreshedDirect, refreshedTiled).mean, 0.3);
  }
}

TGFX_TEST(TextureLayerIntegrationTest, TiledPanPreservesProceduralFilterPhase) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeTilePhasePatternImage(900, 760);
  ASSERT_TRUE(image != nullptr);

  auto verify = [&](const char* name, const char* baselineKey,
                    const std::vector<LayerFactory>& filteredFactories,
                    const LayerFactory& controlFactory) {
    SCOPED_TRACE(name);
    auto control = RenderTilePhaseScene(context, controlFactory, RenderMode::Direct);
    ASSERT_TRUE(HasVisiblePixels(control));
    auto scenes = std::vector<RenderedScene>();
    scenes.reserve(filteredFactories.size() * 2);
    for (size_t index = 0; index < filteredFactories.size(); ++index) {
      SCOPED_TRACE(index);
      auto direct = RenderTilePhaseScene(context, filteredFactories[index], RenderMode::Direct);
      auto tiled = RenderTilePhaseScene(context, filteredFactories[index], RenderMode::Tiled);
      ASSERT_TRUE(HasRenderedContent(direct));
      ASSERT_TRUE(HasRenderedContent(tiled));
      EXPECT_GT(CompareScenes(direct, control).mean, 0.005);
      // Each clip mode occupies one row: Direct followed by Tiled.
      scenes.push_back(std::move(direct));
      scenes.push_back(std::move(tiled));
    }
    EXPECT_TRUE(Baseline::Compare(ComposeSceneGrid(context, scenes, 2),
                                  std::string("TextureLayerIntegrationTest/") + baselineKey));
  };

  verify("texture", "TiledPanTexture",
         std::vector<LayerFactory>{
             [image] { return MakeTilePhaseImageLayer(image, false); },
             [image] { return MakeTilePhaseImageLayer(image, true); },
         },
         [image] { return MakeTilePhaseImageLayer(image, std::nullopt); });
  verify("noise", "TiledPanNoise",
         std::vector<LayerFactory>{[] { return MakeTilePhaseNoiseLayer(true); }},
         [] { return MakeTilePhaseNoiseLayer(false); });
}

TGFX_TEST(TextureLayerIntegrationTest, TiledTextureKeepsDisplacedSourceCoverage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto backgroundImage = MakeTilePhasePatternImage(900, 760);
  auto repeatImage = MakeTilePhasePatternImage(64, 64);
  ASSERT_TRUE(backgroundImage != nullptr);
  ASSERT_TRUE(repeatImage != nullptr);

  // The full-viewport background can satisfy content checks by itself. The control and
  // background-only scenes verify that both the foreground and filter contribution are present.
  using ClipLayerFactory = std::function<std::shared_ptr<Layer>(bool)>;
  auto verify = [&](const char* name, const char* baselineKey,
                    const ClipLayerFactory& filteredFactory, const ClipLayerFactory& controlFactory,
                    const LayerFactory& backgroundFactory = {}) {
    SCOPED_TRACE(name);
    auto control = RenderTilePhaseScene(
        context, [&] { return controlFactory(false); }, RenderMode::Direct, backgroundFactory);
    ASSERT_TRUE(HasVisiblePixels(control));
    auto backgroundOnly = RenderedScene{};
    if (backgroundFactory) {
      backgroundOnly = RenderTilePhaseScene(
          context, [] { return Layer::Make(); }, RenderMode::Direct, backgroundFactory);
      ASSERT_TRUE(HasRenderedContent(backgroundOnly));
      EXPECT_GT(CompareScenes(control, backgroundOnly).fractionOverFour, 0.01);
    }

    auto scenes = std::vector<RenderedScene>();
    scenes.reserve(4);
    for (auto preserveInputAlpha : {false, true}) {
      SCOPED_TRACE(preserveInputAlpha);
      auto layerFactory = [filteredFactory, preserveInputAlpha] {
        return filteredFactory(preserveInputAlpha);
      };
      auto direct =
          RenderTilePhaseScene(context, layerFactory, RenderMode::Direct, backgroundFactory);
      auto tiled =
          RenderTilePhaseScene(context, layerFactory, RenderMode::Tiled, backgroundFactory);
      ASSERT_TRUE(HasRenderedContent(direct));
      ASSERT_TRUE(HasRenderedContent(tiled));
      EXPECT_GT(CompareScenes(direct, control).max, 0);
      if (backgroundFactory) {
        EXPECT_GT(CompareScenes(direct, backgroundOnly).fractionOverFour, 0.01);
      }
      // Each clip mode occupies one row: Direct followed by Tiled.
      scenes.push_back(std::move(direct));
      scenes.push_back(std::move(tiled));
    }
    EXPECT_TRUE(Baseline::Compare(ComposeSceneGrid(context, scenes, 2),
                                  std::string("TextureLayerIntegrationTest/") + baselineKey));
  };

  verify(
      "shape texture", "TiledTextureShapeTexture",
      [repeatImage](bool preserveInputAlpha) {
        return MakeTilePhaseShapeLayer(repeatImage, false, preserveInputAlpha);
      },
      [repeatImage](bool) { return MakeTilePhaseShapeLayer(repeatImage, false, std::nullopt); });
  verify(
      "shape noise then texture", "TiledTextureNoiseTexture",
      [repeatImage](bool preserveInputAlpha) {
        return MakeTilePhaseShapeLayer(repeatImage, true, preserveInputAlpha);
      },
      [repeatImage](bool) { return MakeTilePhaseShapeLayer(repeatImage, true, std::nullopt); });
  verify(
      "texture and glass", "TiledTextureGlass",
      [repeatImage](bool preserveInputAlpha) {
        return MakeTilePhaseStyledShapeLayer(repeatImage, false, preserveInputAlpha);
      },
      [repeatImage](bool) {
        return MakeTilePhaseStyledShapeLayer(repeatImage, false, std::nullopt);
      },
      [backgroundImage] { return MakeTilePhaseImageLayer(backgroundImage, std::nullopt); });
  verify(
      "texture and background blur", "TiledTextureBackgroundBlur",
      [repeatImage](bool preserveInputAlpha) {
        return MakeTilePhaseStyledShapeLayer(repeatImage, true, preserveInputAlpha);
      },
      [repeatImage](bool) {
        return MakeTilePhaseStyledShapeLayer(repeatImage, true, std::nullopt);
      },
      [backgroundImage] { return MakeTilePhaseImageLayer(backgroundImage, std::nullopt); });
}

TGFX_TEST(TextureLayerIntegrationTest, ExtremeZoomPreservesContent) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto render = [&](RenderMode mode, float zoom, bool filtered, bool preserveInputAlpha) {
    auto surface = Surface::Make(context, 128, 128);
    if (surface == nullptr) {
      return RenderedScene{};
    }
    DisplayList displayList;
    displayList.setRenderMode(mode);
    displayList.setBackgroundColor(Color::White());
    displayList.setZoomScale(zoom);
    displayList.setContentOffset(64.0f, 64.0f);
    if (mode == RenderMode::Tiled) {
      displayList.setTileSize(64);
      displayList.setMaxTileCount(16);
    }
    auto image = MakeSplitImage(520);
    if (image == nullptr) {
      return RenderedScene{};
    }
    auto layer = ImageLayer::Make();
    layer->setImage(std::move(image));
    if (filtered) {
      layer->setFilters({TextureFilter::Make(10.0f, 10.0f, 10.0f, 3491, preserveInputAlpha)});
    }
    displayList.root()->addChild(layer);
    displayList.render(surface.get());
    return ReadScene(surface);
  };

  // Exercise ordinary crops and crops whose measured source demand exceeds the backend limit.
  std::vector<float> zooms = {1.0f, 8.0f, 64.0f};
  auto textureLimit = context->gpu()->limits()->maxTextureDimension2D;
  if (textureLimit >= 8192) {
    zooms.push_back(256.0f);
  }
  if (textureLimit >= 16384) {
    zooms.push_back(512.0f);
  }
  zooms.push_back(1000.0f);
  for (auto preserveInputAlpha : {false, true}) {
    for (auto zoom : zooms) {
      SCOPED_TRACE(zoom);
      SCOPED_TRACE(preserveInputAlpha);
      auto direct = render(RenderMode::Direct, zoom, true, preserveInputAlpha);
      auto unfiltered = render(RenderMode::Direct, zoom, false, preserveInputAlpha);
      EXPECT_TRUE(HasRenderedContent(unfiltered));
      EXPECT_TRUE(HasRenderedContent(direct));
      if (!preserveInputAlpha) {
        EXPECT_GT(CompareScenes(direct, unfiltered).mean, 0.01);
      }
      for (auto mode : {RenderMode::Partial, RenderMode::Tiled}) {
        auto filtered = render(mode, zoom, true, preserveInputAlpha);
        EXPECT_TRUE(HasRenderedContent(filtered));
        EXPECT_LE(CompareScenes(direct, filtered).max, 1);
      }
    }
  }
}

TGFX_TEST(TextureLayerIntegrationTest, HardEdgeTextureAtExtremeZoom) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto image = MakeTilePhasePatternImage(900, 760);
  ASSERT_TRUE(image != nullptr);

  auto render = [&](RenderMode mode, int chain, float zoom, int tileSize) {
    auto surface = Surface::Make(context, 256, 256);
    if (surface == nullptr) {
      return RenderedScene{};
    }
    DisplayList displayList;
    displayList.setRenderMode(mode);
    displayList.setBackgroundColor(Color::White());
    displayList.setZoomScale(zoom);
    displayList.setContentOffset(-450.0f * zoom + 128.0f, -380.0f * zoom + 128.0f);
    if (mode == RenderMode::Tiled) {
      displayList.setTileSize(tileSize);
      displayList.setTileUpdateMode(TileUpdateMode::Immediate);
      displayList.setMaxTileCount(32);
    }
    auto layer = MakeTilePhaseImageLayer(image, std::nullopt);
    auto filters = std::vector<std::shared_ptr<LayerFilter>>();
    if (chain == 2) {
      filters.push_back(BlurFilter::Make(5.0f, 5.0f));
    } else if (chain == 3) {
      filters.push_back(
          DropShadowFilter::Make(8.0f, 8.0f, 4.0f, 4.0f, Color::FromRGBA(0, 0, 0, 160)));
    }
    if (chain > 0) {
      filters.push_back(TextureFilter::Make(24.0f, 24.0f, 12.0f, 3491, false));
    }
    layer->setFilters(filters);
    displayList.root()->addChild(layer);
    displayList.render(surface.get());
    return ReadScene(surface);
  };

  for (auto zoom : {13.0f, 20.0f}) {
    SCOPED_TRACE(zoom);
    auto control = render(RenderMode::Direct, 0, zoom, 128);
    ASSERT_TRUE(HasRenderedContent(control));
    for (auto chain : {1, 2, 3}) {
      SCOPED_TRACE(chain);
      auto direct = render(RenderMode::Direct, chain, zoom, 128);
      ASSERT_TRUE(HasRenderedContent(direct));
      EXPECT_GT(CompareScenes(direct, control).fractionOverFour, 0.01);
      for (auto tileSize : {128, 256}) {
        SCOPED_TRACE(tileSize);
        auto tiled = render(RenderMode::Tiled, chain, zoom, tileSize);
        ASSERT_TRUE(HasRenderedContent(tiled));
        EXPECT_LE(CompareScenes(direct, tiled).max, 4);
      }
    }
  }
}

TGFX_TEST(TextureLayerIntegrationTest, PictureTextureGridKeepsStableOrigin) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PictureRecorder recorder;
  auto pictureCanvas = recorder.beginRecording();
  Paint paint = {};
  paint.setAntiAlias(true);
  paint.setColor(Color::FromRGBA(242, 147, 72));
  Path path = {};
  path.moveTo(-2000.0f, -2000.0f);
  path.lineTo(2000.0f, -2000.0f);
  path.lineTo(-2000.0f, 2000.0f);
  path.close();
  pictureCanvas->drawPath(path, paint);
  // A single draw may be simplified to a non-Picture Image, so keep this fixture on PictureImage.
  pictureCanvas->drawPath(path, paint);
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);

  auto render = [&](int originX, bool applyFilter) {
    constexpr int width = 768;
    constexpr int height = 512;
    auto surface = Surface::Make(context, width, height);
    if (surface == nullptr) {
      return RenderedScene{};
    }
    auto matrix = Matrix::MakeTrans(-static_cast<float>(originX), 512.0f);
    auto input = Image::MakeFrom(picture, 1024, 1024, &matrix);
    if (input == nullptr) {
      return RenderedScene{};
    }
    auto bounds = Rect::MakeXYWH(-2800.0f, -400.0f, 5600.0f, 800.0f);
    Point offset = {};
    std::shared_ptr<Image> filtered = input;
    if (applyFilter) {
      auto filter = TextureFilter::Make(26.0f, 20.0f, 16.0f, 3491U, false);
      filtered = filter->filterImage(input, 1.0f, bounds,
                                     Point::Make(static_cast<float>(originX), -512.0f), &offset);
      if (filtered == nullptr) {
        return RenderedScene{};
      }
    }
    auto canvas = surface->getCanvas();
    canvas->translate(400.0f, 272.0f);
    canvas->drawImage(filtered, static_cast<float>(originX) + offset.x, -512.0f + offset.y,
                      SamplingOptions(FilterMode::Linear, MipmapMode::None));
    return ReadScene(surface);
  };

  auto control = render(-512, false);
  auto reference = render(-512, true);
  auto aligned = render(-508, true);
  auto shifted = render(-511, true);
  ASSERT_TRUE(HasRenderedContent(control));
  ASSERT_TRUE(HasRenderedContent(reference));
  ASSERT_TRUE(HasRenderedContent(aligned));
  ASSERT_TRUE(HasRenderedContent(shifted));
  EXPECT_GT(CompareScenes(reference, control).max, 0);
  EXPECT_LE(CompareScenes(reference, aligned).max, 4);
  EXPECT_LE(CompareScenes(reference, shifted).max, 4);
}

}  // namespace tgfx
