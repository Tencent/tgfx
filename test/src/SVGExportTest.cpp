/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>
#include "base/TGFXTest.h"
#include "core/filters/TextureImageFilter.h"
#include "gtest/gtest.h"
#include "svg/SVGExportContext.h"
#include "svg/SVGUtils.h"
#include "tgfx/core/Buffer.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/ImageCodec.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Stream.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/SurfaceReadback.h"
#include "tgfx/core/WriteStream.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ImageLayer.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/ShapeStyle.h"
#include "tgfx/layers/filters/BlurFilter.h"
#include "tgfx/layers/filters/TextureFilter.h"
#include "tgfx/layers/layerstyles/BackgroundBlurStyle.h"
#include "tgfx/layers/layerstyles/DropShadowStyle.h"
#include "tgfx/layers/layerstyles/InnerShadowStyle.h"
#include "tgfx/svg/SVGExporter.h"
#include "tgfx/svg/SVGPathParser.h"
#include "utils/ProtocolWriter.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

bool CompareSVG(const std::shared_ptr<MemoryWriteStream>& stream, const std::string& key) {
  auto data = stream->readData();
#ifdef GENERATE_BASELINE_IMAGES
  SaveFile(data, key + "_base.svg");
#endif
  auto result = Baseline::Compare(data, key);
  if (result) {
    RemoveFile(key + ".svg");
  } else {
    SaveFile(data, key + ".svg");
  }
  return result;
}

Point ParseBaseFrequency(const std::string& svg) {
  constexpr char prefix[] = "baseFrequency=\"";
  auto start = svg.find(prefix);
  if (start == std::string::npos) {
    return Point::Make(std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::quiet_NaN());
  }
  start += sizeof(prefix) - 1;
  auto end = svg.find('"', start);
  if (end == std::string::npos) {
    return Point::Make(std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::quiet_NaN());
  }
  auto frequencyValue = svg.substr(start, end - start);
  char* parseEnd = nullptr;
  auto frequencyX = std::strtof(frequencyValue.c_str(), &parseEnd);
  if (parseEnd == frequencyValue.c_str()) {
    return Point::Make(std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::quiet_NaN());
  }
  auto frequencyY = std::strtof(parseEnd, &parseEnd);
  if (!std::isfinite(frequencyX) || !std::isfinite(frequencyY)) {
    return Point::Make(std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::quiet_NaN());
  }
  return Point::Make(frequencyX, frequencyY);
}

class TextureProtocolWriter : public ProtocolWriter {
 public:
  DOMAttribute writeTextureImageFilter(float sizeX, float sizeY, float radius, uint32_t seed,
                                       bool preserveInputAlpha) override {
    auto value = "texture:" + std::to_string(sizeX) + "," + std::to_string(sizeY) + "," +
                 std::to_string(radius) + "," + std::to_string(seed) + "," +
                 (preserveInputAlpha ? "1" : "0");
    return {"filter-data", value};
  }
};

}  // namespace

TGFX_TEST(SVGExportTest, PureColor) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" height=\"200\"><rect "
      "fill=\"#00F\" x=\"50\" y=\"50\" width=\"100\" height=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  tgfx::Paint paint;
  paint.setColor(Color::Blue());

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawRect(Rect::MakeXYWH(50, 50, 100, 100), paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, PureColorFile) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" height=\"200\"><rect "
      "fill=\"#00F\" x=\"50\" y=\"50\" width=\"100\" height=\"100\"/></svg>";

  auto path = ProjectPath::Absolute("test/out/FileWrite.txt");
  std::filesystem::path filePath = path;
  std::filesystem::create_directories(filePath.parent_path());

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  tgfx::Paint paint;
  paint.setColor(Color::Blue());

  // The writer must be destroyed before reading. On Windows, fopen() holds an exclusive file lock
  // that prevents a second fopen() on the same path until fclose() is called in the destructor.
  {
    auto SVGStream = WriteStream::MakeFromFile(path);
    auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                      SVGExportFlags::DisablePrettyXML);
    auto canvas = exporter->getCanvas();

    canvas->drawRect(Rect::MakeXYWH(50, 50, 100, 100), paint);

    exporter->close();
  }

  {
    auto readStream = Stream::MakeFromFile(path);
    EXPECT_TRUE(readStream != nullptr);
    EXPECT_EQ(readStream->size(), 211U);
    Buffer buffer(readStream->size());
    readStream->read(buffer.data(), buffer.size());
    EXPECT_EQ(std::string((char*)buffer.data(), buffer.size()), compareString);
  }

  std::filesystem::remove(path);
}

TGFX_TEST(SVGExportTest, OpacityColor) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" height=\"200\"><circle "
      "fill=\"#00F\" fill-opacity=\"0.5\" cx=\"100\" cy=\"100\" r=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  Paint paint;
  paint.setColor(Color::Blue());
  paint.setAlpha(0.5f);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawCircle(100, 100, 100, paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, OpacityColorFile) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" height=\"200\"><circle "
      "fill=\"#00F\" fill-opacity=\"0.5\" cx=\"100\" cy=\"100\" r=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto path = ProjectPath::Absolute("test/out/FileWrite.txt");
  std::filesystem::path filePath = path;
  std::filesystem::create_directories(filePath.parent_path());

  tgfx::Paint paint;
  paint.setColor(Color::Blue());
  paint.setAlpha(0.5f);

  // The writer must be destroyed before reading. On Windows, fopen() holds an exclusive file lock
  // that prevents a second fopen() on the same path until fclose() is called in the destructor.
  {
    auto SVGStream = WriteStream::MakeFromFile(path);
    auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                      SVGExportFlags::DisablePrettyXML);
    auto canvas = exporter->getCanvas();

    canvas->drawCircle(100, 100, 100, paint);

    exporter->close();
  }

  {
    auto readStream = Stream::MakeFromFile(path);
    EXPECT_TRUE(readStream != nullptr);
    EXPECT_EQ(readStream->size(), 219U);
    Buffer buffer(readStream->size());
    readStream->read(buffer.data(), buffer.size());
    EXPECT_EQ(std::string((char*)buffer.data(), buffer.size()), compareString);
  }

  std::filesystem::remove(path);
}

TGFX_TEST(SVGExportTest, LinearGradient) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" "
      "height=\"200\"><defs><linearGradient id=\"gradient_0\" gradientUnits=\"userSpaceOnUse\" "
      "x1=\"50\" y1=\"50\" x2=\"150\" y2=\"150\"><stop offset=\"0\" stop-color=\"#0F0\"/><stop "
      "offset=\"1\" stop-color=\"#000\"/></linearGradient></defs><circle fill=\"url(#gradient_0)\" "
      "cx=\"100\" cy=\"100\" r=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  tgfx::Paint paint;
  auto shader = tgfx::Shader::MakeLinearGradient(
      tgfx::Point{50.f, 50.f}, tgfx::Point{150.f, 150.f},
      {tgfx::Color{0.f, 1.f, 0.f, 1.f}, tgfx::Color{0.f, 0.f, 0.f, 1.f}}, {});
  paint.setShader(shader);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawCircle(100, 100, 100, paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, RadialGradient) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" "
      "height=\"200\"><defs><radialGradient id=\"gradient_0\" gradientUnits=\"userSpaceOnUse\" "
      "r=\"50\" cx=\"100\" cy=\"100\"><stop offset=\"0\" stop-color=\"#F00\"/><stop offset=\"0.5\" "
      "stop-color=\"#00F\"/><stop offset=\"1\" stop-color=\"#000\"/></radialGradient></defs><rect "
      "fill=\"url(#gradient_0)\" x=\"50\" y=\"50\" width=\"100\" height=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  tgfx::Paint paint;
  tgfx::Point center{100.f, 100.f};
  auto shader = tgfx::Shader::MakeRadialGradient(
      center, 50, {tgfx::Color::Red(), tgfx::Color::Blue(), tgfx::Color::Black()}, {0, 0.5, 1.0});
  paint.setShader(shader);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawRect(Rect::MakeXYWH(50, 50, 100, 100), paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, UnsupportedGradient) {

  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" "
      "height=\"200\"><defs><radialGradient id=\"gradient_0\" gradientUnits=\"userSpaceOnUse\" "
      "r=\"0\" cx=\"100\" cy=\"100\"><stop offset=\"0\" stop-color=\"#F00\"/><stop offset=\"0.5\" "
      "stop-color=\"#00F\"/><stop offset=\"1\" stop-color=\"#000\"/></radialGradient></defs><rect "
      "fill=\"url(#gradient_0)\" x=\"50\" y=\"50\" width=\"100\" height=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  tgfx::Paint paint;
  tgfx::Point center{100.f, 100.f};
  auto shader = tgfx::Shader::MakeConicGradient(
      center, 0, 360, {tgfx::Color::Red(), tgfx::Color::Blue(), tgfx::Color::Black()},
      {0, 0.5, 1.0});
  paint.setShader(shader);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawRect(Rect::MakeXYWH(50, 50, 100, 100), paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, BlendMode) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" height=\"200\"><rect "
      "fill=\"#FFF\" width=\"100\" height=\"100\"/><rect fill=\"#F00\" fill-opacity=\"1\" "
      "style=\"mix-blend-mode:difference;\" x=\"50\" y=\"50\" width=\"100\" height=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  Paint paintBackground;
  paintBackground.setColor(Color::White());

  Paint paint;
  paint.setColor(Color::Red());
  paint.setBlendMode(BlendMode::Difference);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawRect(tgfx::Rect::MakeXYWH(0, 0, 100, 100), paintBackground);
  canvas->drawRect(tgfx::Rect::MakeXYWH(50, 50, 100, 100), paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, StrokeWidth) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"200\" height=\"200\"><rect "
      "fill=\"none\" stroke=\"#F00\" stroke-width=\"5\" x=\"50\" y=\"50\" width=\"100\" "
      "height=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  Paint paint;
  paint.setColor(Color::Red());
  paint.setStyle(PaintStyle::Stroke);
  paint.setStrokeWidth(5);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawRect(tgfx::Rect::MakeXYWH(50, 50, 100, 100), paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, SimpleTextAsText) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"400\" height=\"200\"><text "
      "fill=\"#F00\" transform=\"matrix(1 0 0 1 0 80)\" font-size=\"50\" font-family=\"Noto Serif "
      "SC\" x=\"0, 43, 70, 86, 102, 132, 145, 178, 215, 246, \" y=\"0, \">Hello TGFX</text></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  Font font(typeface, 50.f);
  Paint paint;
  paint.setColor(Color::Red());

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(400, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawSimpleText("Hello TGFX", 0, 80, font, paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, SimpleTextAsPath) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"400\" height=\"200\"><path "
      "fill=\"#F00\" transform=\"matrix(1 0 0 1 0 80)\" d=\"M5 -0L9.6406 0L9.6406 -17L26.75 "
      "-17L26.75 0L31.3438 0L31.3438 -37L26.75 -37L26.75 -21L9.6406 -21L9.6406 -37L5 -37L5 "
      "0ZM40.5938 0L45.1406 0L45.1406 -27L40.5938 -27L40.5938 0ZM42.8906 -32.9844C44.6875 -32.9844 "
      "45.9375 -34.1875 45.9375 -36.0469C45.9375 -37.7969 44.6875 -39 42.8906 -39C41.0938 -39 "
      "39.8438 -37.7969 39.8438 -36.0469C39.8438 -34.1875 41.0938 -32.9844 42.8906 "
      "-32.9844Z\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSansSC-Regular.otf"));
  Font font(typeface, 50.f);
  Paint paint;
  paint.setColor(Color::Red());

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter =
      SVGExporter::Make(SVGStream, context, Rect::MakeWH(400, 200),
                        SVGExportFlags::ConvertTextToPaths | SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawSimpleText("Hi", 0, 80, font, paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, EmojiText) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"400\" height=\"200\"><text "
      "fill=\"#F00\" transform=\"matrix(1 0 0 1 0 80)\" font-size=\"50\" font-family=\"Noto Color "
      "Emoji\" x=\"0, 62.3906, 124.7812, 187.1719, 249.5625, 311.9531, \" y=\"0, "
      "\">🤡👻🐠🤩😃🤪</text></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoColorEmoji.ttf"));
  Font font(typeface, 50.f);
  Paint paint;
  paint.setColor(Color::Red());

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(400, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  canvas->drawSimpleText("🤡👻🐠🤩😃🤪", 0, 80, font, paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, EmojiTextFile) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"400\" height=\"200\"><text "
      "fill=\"#F00\" transform=\"matrix(1 0 0 1 0 80)\" font-size=\"50\" font-family=\"Noto Color "
      "Emoji\" x=\"0, 62.3906, 124.7812, 187.1719, 249.5625, 311.9531, \" y=\"0, "
      "\">🤡👻🐠🤩😃🤪</text></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto path = ProjectPath::Absolute("test/out/FileWrite.txt");
  std::filesystem::path filePath = path;
  std::filesystem::create_directories(filePath.parent_path());

  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoColorEmoji.ttf"));
  Font font(typeface, 50.f);
  Paint paint;
  paint.setColor(Color::Red());

  // The writer must be destroyed before reading. On Windows, fopen() holds an exclusive file lock
  // that prevents a second fopen() on the same path until fclose() is called in the destructor.
  {
    auto SVGStream = WriteStream::MakeFromFile(path);
    auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(400, 200),
                                      SVGExportFlags::DisablePrettyXML);
    auto canvas = exporter->getCanvas();

    canvas->drawSimpleText("🤡👻🐠🤩😃🤪", 0, 80, font, paint);

    exporter->close();
  }

  {
    auto readStream = Stream::MakeFromFile(path);
    EXPECT_TRUE(readStream != nullptr);
    EXPECT_EQ(readStream->size(), 346U);
    Buffer buffer(readStream->size());
    readStream->read(buffer.data(), buffer.size());
    EXPECT_EQ(std::string((char*)buffer.data(), buffer.size()), compareString);
  }

  std::filesystem::remove(path);
}

TGFX_TEST(SVGExportTest, ClipState) {
  std::string compareString =
      "<?xml version=\"1.0\" encoding=\"utf-8\" ?><svg xmlns=\"http://www.w3.org/2000/svg\" "
      "xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"300\" height=\"300\"><clipPath "
      "id=\"clip_0\"><rect width=\"100\" height=\"100\"/></clipPath><g "
      "clip-path=\"url(#clip_0)\"><rect fill=\"#F00\" width=\"200\" height=\"200\"/></g><clipPath "
      "id=\"clip_1\"><circle cx=\"150\" cy=\"150\" r=\"50\"/></clipPath><g "
      "clip-path=\"url(#clip_1)\"><rect fill=\"#0F0\" x=\"100\" y=\"100\" width=\"200\" "
      "height=\"200\"/></g><rect fill=\"#00F\" x=\"200\" y=\"200\" width=\"100\" "
      "height=\"100\"/></svg>";

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  {
    Paint paint;
    paint.setColor(Color::Red());
    canvas->save();
    canvas->clipRect(Rect::MakeXYWH(0, 0, 100, 100));
    canvas->drawRect(Rect::MakeXYWH(0, 0, 200, 200), paint);
    canvas->restore();

    paint.setColor(Color::Green());
    canvas->save();
    Path path;
    path.addOval(Rect::MakeXYWH(100, 100, 100, 100));
    canvas->clipPath(path);
    canvas->drawRect(Rect::MakeXYWH(100, 100, 200, 200), paint);
    canvas->restore();

    paint.setColor(Color::Blue());
    canvas->save();
    canvas->drawRect(Rect::MakeXYWH(200, 200, 100, 100), paint);
    canvas->restore();
  }

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_EQ(SVGString, compareString);
}

TGFX_TEST(SVGExportTest, RasterImageClip) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();
  auto scale = 200.0f / static_cast<float>(std::max(image->width(), image->height()));
  canvas->scale(scale, scale);
  canvas->clipRect(Rect::MakeXYWH(50, 50, 100, 100));
  canvas->drawImage(image);
  exporter->close();

  auto svg = SVGStream->readString();
  EXPECT_NE(svg.find("<clipPath"), std::string::npos);
  EXPECT_NE(svg.find("clip-path=\"url(#clip_0)\""), std::string::npos);
  EXPECT_NE(svg.find("<image"), std::string::npos);
}

TGFX_TEST(SVGExportTest, GradientMask) {

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300));
  auto canvas = exporter->getCanvas();

  {
    Paint paint;
    auto shader = tgfx::Shader::MakeLinearGradient(
        tgfx::Point{0.f, 0.f}, tgfx::Point{300.f, 300.f},
        {tgfx::Color{1.f, 1.f, 1.f, 1.f}, tgfx::Color{0.f, 0.f, 0.f, 0.f}}, {});
    auto maskFilter = tgfx::MaskFilter::MakeShader(shader);
    paint.setMaskFilter(maskFilter);
    paint.setColor(Color::Red());

    canvas->drawRect(Rect::MakeWH(300, 300), paint);
  }

  exporter->close();
  auto SVGString = SVGStream->readString();

  auto path = ProjectPath::Absolute("resources/apitest/mask_gradient.svg");
  auto readStream = Stream::MakeFromFile(path);
  EXPECT_TRUE(readStream != nullptr);
  Buffer buffer(readStream->size());
  readStream->read(buffer.data(), buffer.size());
  auto compareString = std::string(static_cast<char*>(buffer.data()), buffer.size());
  // Only this code path reads a baseline SVG file from disk, which may contain '\r\n' line endings
  // on Windows due to Git checkout CRLF conversion. Strip '\r' so it matches the runtime-generated
  // SVG string that uses '\n' only. Other SVG tests compare against in-memory strings and are not
  // affected by CRLF conversion.
  compareString.erase(std::remove(compareString.begin(), compareString.end(), '\r'),
                      compareString.end());

  EXPECT_EQ(compareString, SVGString);
}

TGFX_TEST(SVGExportTest, ImageMask) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300));
  auto canvas = exporter->getCanvas();

  {
    Paint paint;
    auto image = MakeImage("resources/apitest/image_as_mask.png");
    ASSERT_TRUE(image != nullptr);
    auto shader = tgfx::Shader::MakeImageShader(image);
    ASSERT_TRUE(shader != nullptr);
    auto maskFilter = tgfx::MaskFilter::MakeShader(shader);
    ASSERT_TRUE(maskFilter != nullptr);

    paint.setMaskFilter(maskFilter);
    paint.setColor(Color::Red());

    canvas->drawRect(Rect::MakeWH(200, 200), paint);
  }

  exporter->close();
  CompareSVG(SVGStream, "SVGExportTest/ImageMask");
}

TGFX_TEST(SVGExportTest, PictureImageMask) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300));
  auto canvas = exporter->getCanvas();

  {
    PictureRecorder recorder;
    auto pictureCanvas = recorder.beginRecording();
    {
      tgfx::Paint paint;
      pictureCanvas->drawCircle(50, 50, 50, paint);
      paint.setAlpha(0.5f);
      pictureCanvas->drawCircle(150, 150, 50, paint);
    }
    auto picture = recorder.finishRecordingAsPicture();
    ASSERT_TRUE(picture != nullptr);
    auto image = tgfx::Image::MakeFrom(picture, 125, 125);
    ASSERT_TRUE(image != nullptr);

    Paint paint;
    auto shader = tgfx::Shader::MakeImageShader(image);
    ASSERT_TRUE(shader != nullptr);
    auto maskFilter = tgfx::MaskFilter::MakeShader(shader);
    ASSERT_TRUE(maskFilter != nullptr);

    paint.setMaskFilter(maskFilter);
    paint.setColor(Color::Red());

    canvas->drawRect(Rect::MakeXYWH(50.0f, 50.0f, 100.f, 100.f), paint);
  }

  exporter->close();
  CompareSVG(SVGStream, "SVGExportTest/PictureImageMask");
}

TGFX_TEST(SVGExportTest, InvertPictureImageMask) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300));
  auto canvas = exporter->getCanvas();

  {
    PictureRecorder recorder;
    auto pictureCanvas = recorder.beginRecording();
    {
      tgfx::Paint paint;
      pictureCanvas->drawCircle(50, 50, 50, paint);
      paint.setAlpha(0.5f);
      pictureCanvas->drawCircle(150, 150, 50, paint);
    }
    auto picture = recorder.finishRecordingAsPicture();
    ASSERT_TRUE(picture != nullptr);
    auto image = tgfx::Image::MakeFrom(picture, 200, 200);
    ASSERT_TRUE(image != nullptr);

    Paint paint;
    auto shader = tgfx::Shader::MakeImageShader(image);
    ASSERT_TRUE(shader != nullptr);
    auto maskFilter = tgfx::MaskFilter::MakeShader(shader, true);
    ASSERT_TRUE(maskFilter != nullptr);

    paint.setMaskFilter(maskFilter);
    paint.setColor(Color::Red());

    canvas->drawRect(Rect::MakeXYWH(50.0f, 50.0f, 100.f, 100.f), paint);
  }

  exporter->close();
  CompareSVG(SVGStream, "SVGExportTest/InvertPictureImageMask");
}

TGFX_TEST(SVGExportTest, DrawImageRect) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();

  int width = 400;
  int height = 400;
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(width, height));
  auto canvas = exporter->getCanvas();

  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);

  Rect srcRect = Rect::MakeWH(image->width(), image->height());
  Rect dstRect = Rect::MakeXYWH(0, 0, width / 2, height / 2);
  canvas->drawImageRect(image, srcRect, dstRect, SamplingOptions(FilterMode::Linear));

  srcRect = Rect::MakeXYWH(20, 20, 60, 60);
  dstRect = Rect::MakeXYWH(width / 2, 0, width / 2, height / 2);
  canvas->drawImageRect(image, srcRect, dstRect, SamplingOptions(FilterMode::Nearest));

  srcRect = Rect::MakeXYWH(40, 40, 40, 40);
  dstRect = Rect::MakeXYWH(0, height / 2, width, height / 2);
  canvas->drawImageRect(image, srcRect, dstRect, SamplingOptions(FilterMode::Linear));

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/DrawImageRect"));
}

TGFX_TEST(SVGExportTest, LayerShadow) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(525, 315));
  auto canvas = exporter->getCanvas();

  auto displayList = std::make_unique<DisplayList>();

  auto rootLayer = Layer::Make();
  rootLayer->setMatrix(Matrix::MakeTrans(65, 60));

  Path rect;
  rect.addRect(Rect::MakeWH(50, 50));
  auto fillStyle = ShapeStyle::Make(Color::Red());

  // Case 1: Opaque drop shadow.
  {
    auto layer = ShapeLayer::Make();
    auto style = DropShadowStyle::Make(10, 10, 10, 10, Color::Blue(), true);
    layer->setPath(rect);
    layer->setFillStyle(fillStyle);
    layer->setLayerStyles({style});
    rootLayer->addChild(layer);
  }

  // Case 2: Translucent drop shadow with reduced blur.
  {
    auto layer = ShapeLayer::Make();
    auto style = DropShadowStyle::Make(10, 10, 2, 2, Color::Blue(), false);
    layer->setMatrix(Matrix::MakeTrans(120, 0));
    layer->setAlpha(0.5f);
    layer->setPath(rect);
    layer->setFillStyle(fillStyle);
    layer->setLayerStyles({style});
    rootLayer->addChild(layer);
  }

  // Case 3: Translucent drop shadow with reduced blur, shown behind the layer.
  {
    auto layer = ShapeLayer::Make();
    auto style = DropShadowStyle::Make(10, 10, 2, 2, Color::Blue(), true);
    layer->setMatrix(Matrix::MakeTrans(240, 0));
    layer->setAlpha(0.5f);
    layer->setPath(rect);
    layer->setFillStyle(fillStyle);
    layer->setLayerStyles({style});
    rootLayer->addChild(layer);
  }

  // Case 4: Opaque inner shadow.
  {
    auto layer = ShapeLayer::Make();
    auto style = InnerShadowStyle::Make(10, 10, 10, 10, Color::Blue());
    layer->setMatrix(Matrix::MakeTrans(360, 0));
    layer->setPath(rect);
    layer->setFillStyle(fillStyle);
    layer->setLayerStyles({style});
    rootLayer->addChild(layer);
  }

  // Case 5: Drop shadow with spread on the analytic path.
  {
    auto layer = ShapeLayer::Make();
    auto style = DropShadowStyle::Make(10, 10, 10, 10, Color::Blue(), true);
    style->setSpread(5);
    layer->setMatrix(Matrix::MakeTrans(0, 120));
    layer->setPath(rect);
    layer->setFillStyle(fillStyle);
    layer->setLayerStyles({style});
    rootLayer->addChild(layer);
  }

  // Case 6: Translucent drop shadow with spread and reduced blur.
  {
    auto layer = ShapeLayer::Make();
    auto style = DropShadowStyle::Make(10, 10, 2, 2, Color::Blue(), false);
    style->setSpread(5);
    layer->setMatrix(Matrix::MakeTrans(120, 120));
    layer->setAlpha(0.5f);
    layer->setPath(rect);
    layer->setFillStyle(fillStyle);
    layer->setLayerStyles({style});
    rootLayer->addChild(layer);
  }

  // Case 7: Translucent drop shadow with spread and reduced blur, shown behind the layer.
  {
    auto layer = ShapeLayer::Make();
    auto style = DropShadowStyle::Make(10, 10, 2, 2, Color::Blue(), true);
    style->setSpread(5);
    layer->setMatrix(Matrix::MakeTrans(240, 120));
    layer->setAlpha(0.5f);
    layer->setPath(rect);
    layer->setFillStyle(fillStyle);
    layer->setLayerStyles({style});
    rootLayer->addChild(layer);
  }

  // Case 8: Inner shadow with spread.
  {
    auto layer = ShapeLayer::Make();
    auto style = InnerShadowStyle::Make(10, 10, 10, 10, Color::Blue());
    style->setSpread(5);
    layer->setMatrix(Matrix::MakeTrans(360, 120));
    layer->setPath(rect);
    layer->setFillStyle(fillStyle);
    layer->setLayerStyles({style});
    rootLayer->addChild(layer);
  }

  displayList->root()->addChild(rootLayer);
  displayList->root()->draw(canvas);

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/LayerDropShadow"));
}

TGFX_TEST(SVGExportTest, DstColorSpace) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/mandrill_128.png");
  image = image->makeScaled(400, 400);
  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(2048, 2048), 0, nullptr,
                                    ColorSpace::DisplayP3());
  auto canvas = exporter->getCanvas();
  Paint paint;
  paint.setColor(Color::Green());
  canvas->drawRect(Rect::MakeXYWH(20, 20, 100, 100), paint);
  canvas->drawRRect(RRect::MakeOval(Rect::MakeXYWH(140, 20, 100, 100)), paint);
  canvas->drawImageRect(image, Rect::MakeXYWH(260, 20, 100, 100), {}, &paint);
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  Font font(typeface, 50.f);
  canvas->drawSimpleText("TGFX", 400, 80, font, paint);
  paint.setShader(Shader::MakeColorShader(Color::Red()));
  canvas->drawRect(Rect::MakeXYWH(580, 20, 100, 100), paint);
  paint.setShader(Shader::MakeLinearGradient({720, 20}, {820, 20}, {Color::Green(), Color::Red()}));
  canvas->drawRect(Rect::MakeXYWH(720, 20, 100, 100), paint);
  paint.setShader(Shader::MakeRadialGradient({70, 190}, 50, {Color::Green(), Color::Red()}));
  canvas->drawRect(Rect::MakeXYWH(20, 140, 100, 100), paint);
  paint.setShader(Shader::MakeRadialGradient({190, 190}, 50, {Color::Green(), Color::Red()}));
  paint.setColorFilter(ColorFilter::Blend(Color::White(), BlendMode::Difference));
  canvas->drawRect(Rect::MakeXYWH(140, 140, 100, 100), paint);
  paint.setImageFilter(ImageFilter::DropShadow(10, 10, 10, 10, Color::Green()));
  canvas->drawRect(Rect::MakeXYWH(260, 140, 100, 100), paint);
  paint.setImageFilter(ImageFilter::InnerShadow(10, 10, 10, 10, Color::Green()));
  canvas->drawRect(Rect::MakeXYWH(400, 140, 100, 100), paint);
  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/DstColorSpace"));
}

TGFX_TEST(SVGExportTest, AssignColorSpace) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/mandrill_128.png");
  image = image->makeScaled(400, 400);
  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(2048, 2048), 0, nullptr,
                                    nullptr, ColorSpace::SRGB());
  auto canvas = exporter->getCanvas();
  Paint paint;
  paint.setColor(Color::Green());
  canvas->drawRect(Rect::MakeXYWH(20, 20, 100, 100), paint);
  canvas->drawRRect(RRect::MakeOval(Rect::MakeXYWH(140, 20, 100, 100)), paint);
  canvas->drawImageRect(image, Rect::MakeXYWH(260, 20, 100, 100), {}, &paint);
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  Font font(typeface, 50.f);
  canvas->drawSimpleText("TGFX", 400, 80, font, paint);
  paint.setShader(Shader::MakeColorShader(Color::Red()));
  canvas->drawRect(Rect::MakeXYWH(580, 20, 100, 100), paint);
  paint.setShader(Shader::MakeLinearGradient({720, 20}, {820, 20}, {Color::Green(), Color::Red()}));
  canvas->drawRect(Rect::MakeXYWH(720, 20, 100, 100), paint);
  paint.setShader(Shader::MakeRadialGradient({70, 190}, 50, {Color::Green(), Color::Red()}));
  canvas->drawRect(Rect::MakeXYWH(20, 140, 100, 100), paint);
  paint.setShader(Shader::MakeRadialGradient({190, 190}, 50, {Color::Green(), Color::Red()}));
  paint.setColorFilter(ColorFilter::Blend(Color::White(), BlendMode::Difference));
  canvas->drawRect(Rect::MakeXYWH(140, 140, 100, 100), paint);
  paint.setImageFilter(ImageFilter::DropShadow(10, 10, 10, 10, Color::Green()));
  canvas->drawRect(Rect::MakeXYWH(260, 140, 100, 100), paint);
  paint.setImageFilter(ImageFilter::InnerShadow(10, 10, 10, 10, Color::Green()));
  canvas->drawRect(Rect::MakeXYWH(400, 140, 100, 100), paint);
  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/AssignColorSpace"));
}

TGFX_TEST(SVGExportTest, DstAssignColorSpace) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/mandrill_128.png");
  image = image->makeScaled(400, 400);
  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(2048, 2048), 0, nullptr,
                                    ColorSpace::DisplayP3(), ColorSpace::SRGB());
  auto canvas = exporter->getCanvas();
  Paint paint;
  paint.setColor(Color::Green());
  canvas->drawRect(Rect::MakeXYWH(20, 20, 100, 100), paint);
  canvas->drawRRect(RRect::MakeOval(Rect::MakeXYWH(140, 20, 100, 100)), paint);
  canvas->drawImageRect(image, Rect::MakeXYWH(260, 20, 100, 100), {}, &paint);
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  Font font(typeface, 50.f);
  canvas->drawSimpleText("TGFX", 400, 80, font, paint);
  paint.setShader(Shader::MakeColorShader(Color::Red()));
  canvas->drawRect(Rect::MakeXYWH(580, 20, 100, 100), paint);
  paint.setShader(Shader::MakeLinearGradient({720, 20}, {820, 20}, {Color::Green(), Color::Red()}));
  canvas->drawRect(Rect::MakeXYWH(720, 20, 100, 100), paint);
  paint.setShader(Shader::MakeRadialGradient({70, 190}, 50, {Color::Green(), Color::Red()}));
  canvas->drawRect(Rect::MakeXYWH(20, 140, 100, 100), paint);
  paint.setShader(Shader::MakeRadialGradient({190, 190}, 50, {Color::Green(), Color::Red()}));
  paint.setColorFilter(ColorFilter::Blend(Color::White(), BlendMode::Difference));
  canvas->drawRect(Rect::MakeXYWH(140, 140, 100, 100), paint);
  paint.setImageFilter(ImageFilter::DropShadow(10, 10, 10, 10, Color::Green()));
  canvas->drawRect(Rect::MakeXYWH(260, 140, 100, 100), paint);
  paint.setImageFilter(ImageFilter::InnerShadow(10, 10, 10, 10, Color::Green()));
  canvas->drawRect(Rect::MakeXYWH(400, 140, 100, 100), paint);
  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/DstAssignColorSpace"));
}

TGFX_TEST(SVGExportTest, LayerMaskBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  // Original SVG content bounds: x[-7.18, 23], y[-12.13, 23]. Width ~30, height ~35.
  // Scale 8x → 240x280. Surface 340x380 gives ~50px margin on each side.
  int width = 340;
  int height = 380;

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(width, height));
  auto canvas = exporter->getCanvas();

  auto displayList = std::make_unique<DisplayList>();

  // Parse the star path from the reference SVG (Mask group.svg).
  auto starPathPtr = SVGPathParser::FromSVGString(
      "M-1.7841 -11.6211C-1.5051 -12.1263 -0.7648 -12.1263 -0.6313 -11.6211"
      "L-0.1258 -9.7081C0.0372 -9.0911 0.4725 -8.6028 1.0762 -8.3595"
      "L2.9484 -7.605C3.4427 -7.4058 3.3396 -6.6908 2.7878 -6.4916"
      "L0.6983 -5.7371C0.0245 -5.4938 -0.5515 -5.0055 -0.8924 -4.3885"
      "L-1.9493 -2.4755C-2.2283 -1.9703 -2.9686 -1.9703 -3.1021 -2.4755"
      "L-3.6077 -4.3885C-3.7707 -5.0055 -4.206 -5.4938 -4.8097 -5.7371"
      "L-6.6817 -6.4916C-7.1761 -6.6908 -7.0731 -7.4058 -6.5213 -7.605"
      "L-4.4318 -8.3595C-3.7579 -8.6028 -3.1819 -9.0911 -2.8411 -9.7081"
      "L-1.7841 -11.6211Z"
      "M9.7681 -7.4933C9.6346 -7.9985 8.8944 -7.9985 8.6152 -7.4933"
      "L5.9887 -2.7391C5.1367 -1.1969 3.6967 0.024 2.0121 0.6323"
      "L-3.1806 2.5072C-3.7324 2.7064 -3.8354 3.4213 -3.341 3.6207"
      "L1.3112 5.4956C2.8205 6.1039 3.9087 7.3248 4.3163 8.8671"
      "L5.5726 13.6211C5.7061 14.1263 6.4464 14.1263 6.7255 13.6211"
      "L9.3519 8.8671C10.204 7.3248 11.6441 6.1039 13.3286 5.4956"
      "L18.5212 3.6207C19.0731 3.4213 19.1761 2.7064 18.6818 2.5072"
      "L14.0294 0.6323C12.5202 0.024 11.432 -1.1969 11.0244 -2.7391"
      "L9.7681 -7.4933Z");
  ASSERT_TRUE(starPathPtr != nullptr);
  auto starPath = *starPathPtr;
  starPath.setFillType(PathFillType::EvenOdd);

  // Mask layer: a ShapeLayer with the star path (in original SVG coordinates).
  auto maskLayer = ShapeLayer::Make();
  maskLayer->setPath(starPath);
  maskLayer->setFillStyle(ShapeStyle::Make(Color::Black()));

  // Group layer that will be masked.
  auto groupLayer = Layer::Make();
  groupLayer->setMask(maskLayer);

  // Circle 1: cyan (#07D6DD), cx=11.5 cy=11.5 r=11.5 in original SVG coordinates.
  auto circle1 = ShapeLayer::Make();
  Path circlePath1;
  circlePath1.addOval(Rect::MakeXYWH(0, 0, 23, 23));
  circle1->setPath(circlePath1);
  circle1->setFillStyle(ShapeStyle::Make(Color{0.027f, 0.839f, 0.867f, 1.0f}));
  circle1->setFilters({BlurFilter::Make(3, 3)});
  groupLayer->addChild(circle1);

  // Circle 2: blue (#24A2F7) with 80% opacity, translate(2,5) cx=9 cy=9 r=9.
  auto circle2 = ShapeLayer::Make();
  Path circlePath2;
  circlePath2.addOval(Rect::MakeXYWH(2, 5, 18, 18));
  circle2->setPath(circlePath2);
  circle2->setFillStyle(ShapeStyle::Make(Color{0.141f, 0.635f, 0.969f, 1.0f}));
  circle2->setAlpha(0.8f);
  circle2->setFilters({BlurFilter::Make(3, 3)});
  groupLayer->addChild(circle2);

  // Apply uniform transform: scale 8x, then center in the surface.
  // Content center ~(8, 5.5). Offset = surface_center - content_center * scale.
  auto layerMatrix = Matrix::MakeScale(8);
  layerMatrix.postTranslate(static_cast<float>(width) / 2 - 8 * 8,
                            static_cast<float>(height) / 2 - 5.5f * 8);
  groupLayer->setMatrix(layerMatrix);
  maskLayer->setMatrix(layerMatrix);

  displayList->root()->addChild(groupLayer);
  displayList->root()->draw(canvas);

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/LayerMaskBlur"));
}

TGFX_TEST(SVGExportTest, ClipWithMatrixTransform) {
  // Bug: applyClip received content bounds in local coordinates while the clip path was in
  // parent coordinates. When a matrix scaled or translated the content, the coordinate mismatch
  // caused contains() to return a wrong result, either skipping a needed clip or applying an
  // unnecessary one.

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200));
  auto canvas = exporter->getCanvas();

  Paint backgroundPaint;
  backgroundPaint.setColor(Color::White());
  canvas->drawRect(Rect::MakeWH(200, 200), backgroundPaint);

  Paint paint;
  paint.setColor(Color::Red());

  // A small rect (20x20) at origin that is fully inside the clip in local coordinates,
  // but after a scale(10,10) transform it becomes 200x200 and overflows the clip.
  canvas->save();
  canvas->clipRect(Rect::MakeXYWH(80, 80, 40, 40));
  canvas->translate(90, 90);
  canvas->drawRect(Rect::MakeXYWH(0, 0, 20, 20), paint);
  canvas->restore();

  exporter->close();

  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/ClipWithMatrixTransform"));
}

TGFX_TEST(SVGExportTest, PictureImageWithAlpha) {
  // Covers the alpha-only branch of SVGExportContext::drawImage for PictureImage: when a
  // PictureImage is drawn with paint.alpha < 1 and no shader/mask/color filter, the exporter
  // should wrap the playback in a <g opacity="..."> while preserving vector output inside.

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200));
  auto canvas = exporter->getCanvas();

  PictureRecorder recorder;
  auto pictureCanvas = recorder.beginRecording();
  {
    Paint redPaint;
    redPaint.setColor(Color::Red());
    pictureCanvas->drawRect(Rect::MakeWH(100, 100), redPaint);

    Paint bluePaint;
    bluePaint.setColor(Color::Blue());
    pictureCanvas->drawCircle(65, 65, 35, bluePaint);
  }
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);
  auto image = Image::MakeFrom(picture, 100, 100);
  ASSERT_TRUE(image != nullptr);

  Paint paint;
  paint.setAlpha(0.5f);
  canvas->drawImage(image, 50, 50, &paint);

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/PictureImageWithAlpha"));
}

TGFX_TEST(SVGExportTest, PictureImageWithColorFilter) {
  // Covers the colorFilter-only branch of SVGExportContext::drawImage for PictureImage:
  // when the brush carries a Blend or Matrix ColorFilter, the exporter should emit a
  // <g filter="url(...)"> wrapping a vector replay of the picture, not a rasterized image.

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200));
  auto canvas = exporter->getCanvas();

  PictureRecorder recorder;
  auto pictureCanvas = recorder.beginRecording();
  {
    Paint redPaint;
    redPaint.setColor(Color::Red());
    pictureCanvas->drawRect(Rect::MakeWH(100, 100), redPaint);

    Paint bluePaint;
    bluePaint.setColor(Color::Blue());
    pictureCanvas->drawCircle(65, 65, 35, bluePaint);
  }
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);
  auto image = Image::MakeFrom(picture, 100, 100);
  ASSERT_TRUE(image != nullptr);

  Paint paint;
  paint.setColorFilter(ColorFilter::Blend(Color::White(), BlendMode::Difference));
  canvas->drawImage(image, 50, 50, &paint);

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/PictureImageWithColorFilter"));
}

TGFX_TEST(SVGExportTest, PictureImageWithBlendMode) {
  // Covers the blend-mode branch of SVGExportContext::drawImage for PictureImage: when the
  // brush carries a separable blend mode (Multiply here), the exporter should wrap the
  // vector replay in a <g style="mix-blend-mode: ..."> rather than rasterizing.

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200));
  auto canvas = exporter->getCanvas();

  Paint backgroundPaint;
  backgroundPaint.setColor(Color::FromRGBA(255, 200, 0));
  canvas->drawRect(Rect::MakeWH(200, 200), backgroundPaint);

  PictureRecorder recorder;
  auto pictureCanvas = recorder.beginRecording();
  {
    Paint redPaint;
    redPaint.setColor(Color::Red());
    pictureCanvas->drawRect(Rect::MakeWH(100, 100), redPaint);

    Paint bluePaint;
    bluePaint.setColor(Color::Blue());
    pictureCanvas->drawCircle(65, 65, 35, bluePaint);
  }
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);
  auto image = Image::MakeFrom(picture, 100, 100);
  ASSERT_TRUE(image != nullptr);

  Paint paint;
  paint.setBlendMode(BlendMode::Multiply);
  canvas->drawImage(image, 50, 50, &paint);

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/PictureImageWithBlendMode"));
}

TGFX_TEST(SVGExportTest, PictureImageWithAlphaAndClip) {
  // Covers the alpha-only branch of SVGExportContext::drawImage for PictureImage under an
  // active outer clip. The exporter must close the outer clip group before opening the
  // <g opacity="..."> wrapper and let nested playback ops rebuild their own clip groups
  // inside it, instead of short-circuiting on a stale currentClipPath that no longer
  // corresponds to the current parent element.

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200));
  auto canvas = exporter->getCanvas();

  Paint backgroundPaint;
  backgroundPaint.setColor(Color::White());
  canvas->drawRect(Rect::MakeWH(200, 200), backgroundPaint);

  PictureRecorder recorder;
  auto pictureCanvas = recorder.beginRecording();
  {
    Paint redPaint;
    redPaint.setColor(Color::Red());
    pictureCanvas->drawRect(Rect::MakeWH(100, 100), redPaint);

    Paint bluePaint;
    bluePaint.setColor(Color::Blue());
    pictureCanvas->drawCircle(65, 65, 35, bluePaint);
  }
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);
  auto image = Image::MakeFrom(picture, 100, 100);
  ASSERT_TRUE(image != nullptr);

  canvas->save();
  canvas->clipRect(Rect::MakeXYWH(70, 70, 100, 100));

  Paint paint;
  paint.setAlpha(0.5f);
  canvas->drawImage(image, 50, 50, &paint);
  canvas->restore();

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/PictureImageWithAlphaAndClip"));
}

/**
 * Complex RRect (per-corner different radii) cannot be represented by SVG <rect> because
 * <rect> only supports uniform rx/ry. Verify the exporter falls back to <path>.
 */
TGFX_TEST(SVGExportTest, ComplexRRect) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  tgfx::Paint paint;
  paint.setColor(Color::Blue());
  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  auto complexRRect = RRect::MakeRectRadii(Rect::MakeXYWH(20, 20, 160, 160),
                                           {{{30, 30}, {10, 10}, {20, 20}, {5, 5}}});
  ASSERT_EQ(complexRRect.type(), RRect::Type::Complex);
  canvas->drawRRect(complexRRect, paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  // Complex RRect must be exported as <path>, not <rect>.
  ASSERT_NE(SVGString.find("<path"), std::string::npos);
  ASSERT_EQ(SVGString.find("<rect"), std::string::npos);
}

/**
 * Fractional simple RRects reconstruct as Complex without the recorded type. Path::isRRect() must
 * canonicalize them so SVG still exports <rect rx ry> for both circular and elliptical corners.
 */
TGFX_TEST(SVGExportTest, FractionalSimpleRRect) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  Paint paint;
  paint.setColor(Color::Blue());
  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  Path circularPath = {};
  circularPath.addRRect(
      RRect::MakeRectXY(Rect::MakeXYWH(10.3f, 20.7f, 180.3f, 120.7f), 30.3f, 30.3f));
  canvas->drawPath(circularPath, paint);

  Path ellipticalPath = {};
  ellipticalPath.addRRect(
      RRect::MakeRectXY(Rect::MakeXYWH(10.3f, 160.7f, 180.3f, 100.3f), 30.3f, 20.7f));
  canvas->drawPath(ellipticalPath, paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  auto countOccurrences = [](const std::string& text, const std::string& needle) {
    size_t count = 0;
    size_t position = 0;
    while ((position = text.find(needle, position)) != std::string::npos) {
      ++count;
      position += needle.size();
    }
    return count;
  };
  EXPECT_EQ(SVGString.find("<path"), std::string::npos);
  ASSERT_EQ(countOccurrences(SVGString, "<rect"), 2u);

  bool foundCircular = false;
  bool foundElliptical = false;
  size_t tagStart = 0;
  while ((tagStart = SVGString.find("<rect", tagStart)) != std::string::npos) {
    const auto tagEnd = SVGString.find("/>", tagStart);
    ASSERT_NE(tagEnd, std::string::npos);
    const auto tag = SVGString.substr(tagStart, tagEnd - tagStart);
    const auto rxPosition = tag.find("rx=\"");
    const auto ryPosition = tag.find("ry=\"");
    ASSERT_NE(rxPosition, std::string::npos);
    ASSERT_NE(ryPosition, std::string::npos);
    const auto rx = std::strtof(tag.c_str() + rxPosition + 4, nullptr);
    const auto ry = std::strtof(tag.c_str() + ryPosition + 4, nullptr);
    if (std::abs(rx - 30.3f) < 1e-2f && std::abs(ry - 30.3f) < 1e-2f) {
      foundCircular = true;
    }
    if (std::abs(rx - 30.3f) < 1e-2f && std::abs(ry - 20.7f) < 1e-2f) {
      foundElliptical = true;
    }
    tagStart = tagEnd + 2;
  }
  EXPECT_TRUE(foundCircular);
  EXPECT_TRUE(foundElliptical);
}

/**
 * Corner smoothness cannot be represented by SVG <rect>, so the exporter falls back to <path>.
 */
TGFX_TEST(SVGExportTest, SmoothRRect) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  tgfx::Paint paint;
  paint.setColor(Color::Blue());
  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  const auto rRect = RRect::MakeRectXY(Rect::MakeXYWH(20, 20, 160, 160), 30, 30, 0.6f);
  ASSERT_GT(rRect.smoothness(), 0.0f);
  canvas->drawRRect(rRect, paint);

  exporter->close();
  auto SVGString = SVGStream->readString();
  ASSERT_NE(SVGString.find("<path"), std::string::npos);
  ASSERT_EQ(SVGString.find("<rect"), std::string::npos);
}

/**
 * Reproduces a bug where a draw whose bounds lie fully inside an outer clip
 * gets short-circuited (no clip emitted), but is then incorrectly written into
 * a stale <g clip-path> wrapper opened by a previous draw with a different,
 * smaller clip. Sequence:
 *   1. Outer clipRect(0,0,300,300)  - must stay a convex rect so that
 *                                     conservativelyContainsRect returns true
 *                                     for steps 3/4 and triggers the
 *                                     short-circuit.
 *   2. Inner clipRect(0,0,100,100)  - small clip
 *      drawRect(0,0,200,200)         -> escapes the small clip, opens
 *                                       <g clip-path="url(#clip_0)">
 *      restore()                      -> pops the inner clip
 *   3. drawRect(150,150,100,100)     -> bounds fully inside the outer clip,
 *                                       so applyClip short-circuits and the
 *                                       rect must not stay inside the still-
 *                                       open <g clip-path="url(#clip_0)">.
 *   4. drawPath bounds (180,180,100,100) covers the real-world failure shape:
 *      a <path> draw must escape the stale group on the same code path.
 */
TGFX_TEST(SVGExportTest, ClipShortCircuitWithStaleGroup) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300));
  auto canvas = exporter->getCanvas();

  canvas->save();
  canvas->clipRect(Rect::MakeXYWH(0, 0, 300, 300));

  // First draw escapes the small clip and opens a <g clip-path> wrapper.
  Paint redPaint;
  redPaint.setColor(Color::Red());
  canvas->save();
  canvas->clipRect(Rect::MakeXYWH(0, 0, 100, 100));
  canvas->drawRect(Rect::MakeXYWH(0, 0, 200, 200), redPaint);
  canvas->restore();

  // Second draw (rect) is fully inside the outer clip - short-circuits and must
  // NOT inherit the small clip group.
  Paint bluePaint;
  bluePaint.setColor(Color::Blue());
  canvas->drawRect(Rect::MakeXYWH(150, 150, 100, 100), bluePaint);

  // Third draw (path) reproduces the real-world failure shape: a path whose
  // bounds lie fully inside the outer clip must also escape the stale group.
  // Use a triangle so Canvas cannot forward to drawRect/drawRRect; this
  // exercises SVGExportContext::drawPath directly and emits a <path>.
  Paint greenPaint;
  greenPaint.setColor(Color::Green());
  Path path;
  path.moveTo(180, 280);
  path.lineTo(230, 180);
  path.lineTo(280, 280);
  path.close();
  canvas->drawPath(path, greenPaint);

  canvas->restore();

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/ClipShortCircuitWithStaleGroup"));
}

TGFX_TEST(SVGExportTest, BackgroundBlur) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300));
  auto canvas = exporter->getCanvas();

  auto displayList = std::make_unique<DisplayList>();

  // Red background rect.
  auto backgroundLayer = ShapeLayer::Make();
  backgroundLayer->setMatrix(Matrix::MakeTrans(50, 50));
  Path rectPath;
  rectPath.addRect(Rect::MakeWH(150, 150));
  backgroundLayer->setPath(rectPath);
  backgroundLayer->setFillStyle(ShapeStyle::Make(Color::Red()));
  displayList->root()->addChild(backgroundLayer);

  // Same-sized rect offset to overlap, with background blur.
  auto overlayLayer = ShapeLayer::Make();
  overlayLayer->setMatrix(Matrix::MakeTrans(100, 100));
  overlayLayer->setPath(rectPath);
  overlayLayer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 100)));
  auto backgroundBlur = BackgroundBlurStyle::Make(15, 15);
  overlayLayer->setLayerStyles({backgroundBlur});
  displayList->root()->addChild(overlayLayer);

  displayList->root()->draw(canvas);

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/BackgroundBlur"));
}

TGFX_TEST(SVGExportTest, BackgroundBlurWithDropShadow) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300));
  auto canvas = exporter->getCanvas();

  auto displayList = std::make_unique<DisplayList>();

  // Red background rect.
  auto backgroundLayer = ShapeLayer::Make();
  backgroundLayer->setMatrix(Matrix::MakeTrans(50, 50));
  Path rectPath;
  rectPath.addRect(Rect::MakeWH(150, 150));
  backgroundLayer->setPath(rectPath);
  backgroundLayer->setFillStyle(ShapeStyle::Make(Color::Red()));
  displayList->root()->addChild(backgroundLayer);

  // Same-sized rect offset to overlap, with background blur and drop shadow.
  auto overlayLayer = ShapeLayer::Make();
  overlayLayer->setMatrix(Matrix::MakeTrans(100, 100));
  overlayLayer->setPath(rectPath);
  overlayLayer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 100)));
  auto backgroundBlur = BackgroundBlurStyle::Make(15, 15);
  auto dropShadow = DropShadowStyle::Make(5, 5, 8, 8, Color::Black(), true);
  overlayLayer->setLayerStyles({backgroundBlur, dropShadow});
  displayList->root()->addChild(overlayLayer);

  displayList->root()->draw(canvas);

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/BackgroundBlurWithDropShadow"));
}
TGFX_TEST(SVGExportTest, BlurFilterWithRotation) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  int width = 530;
  int height = 300;

  auto displayList = std::make_unique<DisplayList>();

  Path rect200;
  rect200.addRect(Rect::MakeWH(200, 200));
  Path rect100;
  rect100.addRect(Rect::MakeWH(100, 100));

  // Left group: overlay without rotation.
  auto leftBg = ShapeLayer::Make();
  leftBg->setMatrix(Matrix::MakeTrans(50, 50));
  leftBg->setPath(rect200);
  leftBg->setFillStyle(ShapeStyle::Make(Color::Red()));
  displayList->root()->addChild(leftBg);

  auto leftOverlay = ShapeLayer::Make();
  leftOverlay->setMatrix(Matrix::MakeTrans(50, 50));
  leftOverlay->setPath(rect100);
  leftOverlay->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 240)));
  leftOverlay->setFilters({BlurFilter::Make(15, 15)});
  displayList->root()->addChild(leftOverlay);

  // Right group: overlay with 180-degree rotation. The overlay is translated by its own
  // size (100,100) then rotated 180°, which maps the local (0,0)-(100,100) rect back to
  // the same canvas position as the non-rotated case.
  auto rightBg = ShapeLayer::Make();
  rightBg->setMatrix(Matrix::MakeTrans(280, 50));
  rightBg->setPath(rect200);
  rightBg->setFillStyle(ShapeStyle::Make(Color::Red()));
  displayList->root()->addChild(rightBg);

  auto rightOverlay = ShapeLayer::Make();
  auto rightMatrix = Matrix::MakeTrans(380, 150);
  rightMatrix.preRotate(180);
  rightOverlay->setMatrix(rightMatrix);
  rightOverlay->setPath(rect100);
  rightOverlay->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 255, 240)));
  rightOverlay->setFilters({BlurFilter::Make(15, 15)});
  displayList->root()->addChild(rightOverlay);

  // Export as SVG.
  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(width, height));
  displayList->root()->draw(exporter->getCanvas());
  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/BlurFilterWithRotation"));
}

TGFX_TEST(SVGExportTest, TextureFilterNativeSVG) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(240, 240), 0,
                                    std::make_shared<TextureProtocolWriter>());
  auto displayList = std::make_unique<DisplayList>();
  auto layer = ShapeLayer::Make();
  Path path = {};
  path.addOval(Rect::MakeXYWH(50, 50, 140, 100));
  layer->setPath(path);
  layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(60, 120, 200)));
  layer->setFilters({TextureFilter::Make(16.0f, 16.0f, 8.0f, 4294967295u, true)});
  displayList->root()->addChild(layer);
  auto canvas = exporter->getCanvas();
  canvas->clipRect(Rect::MakeXYWH(70, 70, 100, 80));
  displayList->root()->draw(canvas);
  exporter->close();

  auto svg = SVGStream->readString();
  EXPECT_FALSE(svg.empty());
  EXPECT_NE(svg.find("<feTurbulence"), std::string::npos);
  EXPECT_NE(svg.find("<feDisplacementMap"), std::string::npos);
  EXPECT_NE(svg.find("seed=\"6849202\""), std::string::npos);
  EXPECT_NE(svg.find("filter-data=\"texture:16.000000,16.000000,8.000000,4294967295,1\""),
            std::string::npos);
  EXPECT_NE(svg.find("scale=\"16\""), std::string::npos);
  EXPECT_EQ(svg.find("<feComponentTransfer"), std::string::npos);
  EXPECT_EQ(svg.find("operator=\"in\""), std::string::npos);
  EXPECT_NE(svg.find("operator=\"atop\""), std::string::npos);
  EXPECT_EQ(svg.find("operator=\"over\""), std::string::npos);
  EXPECT_EQ(svg.find("<image"), std::string::npos);
  EXPECT_NE(svg.find("<clipPath"), std::string::npos);
}

TGFX_TEST(SVGExportTest, TextureFilterLayerParametersNativeSVG) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto exportLayer = [&](const Rect& viewport, const Matrix& matrix, const Rect& rect,
                         const Color& color, float sizeX, float sizeY) {
    auto SVGStream = MemoryWriteStream::Make();
    auto exporter = SVGExporter::Make(SVGStream, context, viewport);
    auto displayList = std::make_unique<DisplayList>();
    auto layer = ShapeLayer::Make();
    layer->setMatrix(matrix);
    Path path = {};
    path.addRect(rect);
    layer->setPath(path);
    layer->setFillStyle(ShapeStyle::Make(color));
    layer->setFilters({TextureFilter::Make(sizeX, sizeY, 8.0f, 3491, false)});
    displayList->root()->addChild(layer);
    displayList->root()->draw(exporter->getCanvas());
    exporter->close();
    return SVGStream->readString();
  };

  auto scaled = exportLayer(Rect::MakeWH(240, 160), Matrix::MakeScale(2.0f),
                            Rect::MakeWH(100.0f, 60.0f), Color::Blue(), 16.0f, 12.0f);
  auto frequency = ParseBaseFrequency(scaled);
  // Four decimals remain preferred when they preserve relative accuracy.
  EXPECT_NEAR(frequency.x, 0.0312f, 1e-5f);
  EXPECT_NEAR(frequency.y, 0.0417f, 1e-5f);
  EXPECT_NE(scaled.find("scale=\"32\""), std::string::npos);

  auto zeroSize = exportLayer(Rect::MakeWH(80, 60), Matrix::I(), Rect::MakeWH(80.0f, 60.0f),
                              Color::Green(), 0.0f, 25.0f);
  EXPECT_NE(zeroSize.find("<feOffset"), std::string::npos);
  EXPECT_EQ(zeroSize.find("<feTurbulence"), std::string::npos);
  EXPECT_EQ(zeroSize.find("<feDisplacementMap"), std::string::npos);
  EXPECT_EQ(zeroSize.find("inf"), std::string::npos);

  for (auto size : {16.0f, 12000.0f, 19999.0f, 30000.0f}) {
    SCOPED_TRACE("texture size " + std::to_string(size));
    auto svg = exportLayer(Rect::MakeWH(240, 160), Matrix::I(), Rect::MakeWH(200.0f, 120.0f),
                           Color::Red(), size, size);
    auto frequency = ParseBaseFrequency(svg);
    auto expected = 1.0f / size;
    EXPECT_NE(svg.find("<feTurbulence"), std::string::npos);
    EXPECT_NEAR(frequency.x, expected, expected * 0.01f);
    EXPECT_NEAR(frequency.y, expected, expected * 0.01f);
  }

  for (auto size : {16.0f, 12000.0f, 19999.0f, 30000.0f}) {
    SCOPED_TRACE("Perlin size " + std::to_string(size));
    auto stream = MemoryWriteStream::Make();
    auto exporter = SVGExporter::Make(stream, context, Rect::MakeWH(120, 90));
    Paint paint = {};
    auto expected = 1.0f / size;
    paint.setShader(Shader::MakeFractalNoise(expected, expected, 3, 42));
    exporter->getCanvas()->drawRect(Rect::MakeWH(120.0f, 90.0f), paint);
    exporter->close();

    auto svg = stream->readString();
    auto frequency = ParseBaseFrequency(svg);
    EXPECT_NE(svg.find("<feTurbulence"), std::string::npos) << svg;
    EXPECT_NEAR(frequency.x, expected, expected * 0.01f) << svg;
    EXPECT_NEAR(frequency.y, expected, expected * 0.01f) << svg;
  }
}

TGFX_TEST(SVGExportTest, TextureFilterPictureNativeSVG) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PictureRecorder recorder;
  auto* recordingCanvas = recorder.beginRecording();
  Paint bluePaint = {};
  bluePaint.setColor(Color::Blue());
  recordingCanvas->drawRect(Rect::MakeXYWH(10, 10, 90, 70), bluePaint);
  Paint redPaint = {};
  redPaint.setColor(Color::Red());
  recordingCanvas->drawRect(Rect::MakeXYWH(90, 50, 80, 70), redPaint);
  auto picture = recorder.finishRecordingAsPicture();
  ASSERT_TRUE(picture != nullptr);

  auto exportPicture = [&](const Matrix& matrix, const TextureGrainParams& params) {
    auto SVGStream = MemoryWriteStream::Make();
    auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(240, 160));
    Paint texturePaint = {};
    texturePaint.setImageFilter(std::make_shared<TextureImageFilter>(params));
    exporter->getCanvas()->setMatrix(matrix);
    exporter->getCanvas()->drawPicture(picture, nullptr, &texturePaint);
    exporter->close();
    return SVGStream->readString();
  };

  auto params = MakeTextureGrainParams(16.0f, 12.0f, 8.0f, Point::Make(40.0f, 25.0f), 3491);
  auto identity = exportPicture(Matrix::I(), params);
  EXPECT_FALSE(identity.empty());
  EXPECT_NE(identity.find("<feTurbulence"), std::string::npos);
  EXPECT_NE(identity.find("<feDisplacementMap"), std::string::npos);
  EXPECT_NE(identity.find("scale=\"16\""), std::string::npos);
  EXPECT_EQ(identity.find("<feComposite"), std::string::npos);
  EXPECT_EQ(identity.find("<image"), std::string::npos);

  auto scaled = exportPicture(Matrix::MakeScale(2.0f), params);
  EXPECT_NE(scaled.find("baseFrequency=\"0.0312 0.0417\""), std::string::npos) << scaled;
  EXPECT_NE(scaled.find("scale=\"32\""), std::string::npos) << scaled;

  for (auto matrix : {Matrix::MakeRotate(30.0f), Matrix::MakeScale(2.0f, 1.0f)}) {
    auto rasterized = exportPicture(matrix, params);
    EXPECT_NE(rasterized.find("<image"), std::string::npos) << rasterized;
    EXPECT_EQ(rasterized.find("<feTurbulence"), std::string::npos) << rasterized;
  }

  auto extremeParams =
      MakeTextureGrainParams(1.0e-37f, 1.0e-37f, 8.0f, Point::Make(40.0f, 25.0f), 3491);
  auto extremeIdentity = exportPicture(Matrix::I(), extremeParams);
  EXPECT_NE(extremeIdentity.find("<feOffset"), std::string::npos);
  EXPECT_EQ(extremeIdentity.find("<feTurbulence"), std::string::npos);
  EXPECT_EQ(extremeIdentity.find("inf"), std::string::npos);
}

TGFX_TEST(SVGExportTest, OversizedTextureRasterPreservesDisplacement) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  // Exercise several readback tiles without allocating a GPU-sized test fixture.
  auto limits = const_cast<GPULimits*>(context->gpu()->limits());
  struct LimitScope {
    GPULimits* limits = nullptr;
    int previous = 0;
    ~LimitScope() {
      limits->maxTextureDimension2D = previous;
    }
  } limitScope = {limits, limits->maxTextureDimension2D};
  limits->maxTextureDimension2D = 512;
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  Paint paint;
  paint.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(40000.0f, 180.0f), paint);
  paint.setColor(Color::Blue());
  for (int x = 0; x < 320; x += 24) {
    canvas->drawRect(Rect::MakeXYWH(static_cast<float>(x), 0.0f, 12.0f, 180.0f), paint);
  }
  auto picture = recorder.finishRecordingAsPicture();
  auto params = MakeTextureGrainParams(16.0f, 12.0f, 8.0f, Point::Make(20000.0f, 90.0f), 3491);
  auto exportRasters = [&](const TextureGrainParams& filterParams) {
    std::vector<std::vector<Color>> rasters = {};
    auto stream = MemoryWriteStream::Make();
    auto exporter = SVGExporter::Make(stream, context, Rect::MakeWH(1200.0f, 160.0f));
    Paint texturePaint;
    texturePaint.setImageFilter(std::make_shared<TextureImageFilter>(filterParams));
    exporter->getCanvas()->setMatrix(Matrix::MakeScale(2.0f, 1.0f));
    exporter->getCanvas()->drawPicture(picture, nullptr, &texturePaint);
    exporter->close();
    auto svg = stream->readString();
    size_t search = 0;
    while (true) {
      auto prefix = svg.find("data:image/png;base64,", search);
      if (prefix == std::string::npos) {
        break;
      }
      prefix += std::string("data:image/png;base64,").size();
      auto end = svg.find('"', prefix);
      EXPECT_NE(end, std::string::npos);
      if (end == std::string::npos) {
        return rasters;
      }
      search = end;
      auto bytes = Base64Decode(svg.substr(prefix, end - prefix));
      auto codec = ImageCodec::MakeFrom(bytes);
      EXPECT_TRUE(codec != nullptr);
      if (codec == nullptr) {
        return rasters;
      }
      EXPECT_LE(codec->width(), 512);
      EXPECT_LE(codec->height(), 512);
      auto raster = Image::MakeFromEncoded(bytes);
      EXPECT_TRUE(raster != nullptr);
      if (raster == nullptr) {
        return rasters;
      }
      auto surface = Surface::Make(context, codec->width(), codec->height());
      EXPECT_TRUE(surface != nullptr);
      if (surface == nullptr) {
        return rasters;
      }
      surface->getCanvas()->drawImage(raster);
      Bitmap bitmap(codec->width(), codec->height());
      Pixmap pixmap(bitmap);
      EXPECT_TRUE(surface->readPixels(pixmap.info(), pixmap.writablePixels()));
      auto& pixels = rasters.emplace_back();
      pixels.resize(static_cast<size_t>(pixmap.width()) * static_cast<size_t>(pixmap.height()));
      for (int y = 0; y < pixmap.height(); ++y) {
        for (int x = 0; x < pixmap.width(); ++x) {
          pixels[static_cast<size_t>(y) * static_cast<size_t>(pixmap.width()) +
                 static_cast<size_t>(x)] = pixmap.getColor(x, y);
        }
      }
    }
    return rasters;
  };

  for (bool preserveInputAlpha : {false, true}) {
    params.preserveInputAlpha = preserveInputAlpha;
    auto identityParams = params;
    identityParams.radius = 0.0f;
    auto identity = exportRasters(identityParams);
    auto displaced = exportRasters(params);
    ASSERT_GT(identity.size(), 1U);
    ASSERT_EQ(identity.size(), displaced.size());
    size_t changedPixels = 0;
    for (size_t tile = 0; tile < identity.size(); ++tile) {
      ASSERT_EQ(identity[tile].size(), displaced[tile].size());
      for (size_t pixel = 0; pixel < identity[tile].size(); ++pixel) {
        const auto& before = identity[tile][pixel];
        const auto& after = displaced[tile][pixel];
        auto maximumDifference =
            std::max({std::abs(before.red - after.red), std::abs(before.green - after.green),
                      std::abs(before.blue - after.blue), std::abs(before.alpha - after.alpha)});
        changedPixels += maximumDifference > 0.02f;
      }
    }
    // Identity and displaced exports share the same oversized raster tiling path.
    EXPECT_GT(changedPixels, 16U);
  }
}

TGFX_TEST(SVGExportTest, FilterImageWithBlendMode) {
  // When a raster ImageLayer carries both a BlurFilter and a non-SrcOver BlendMode, filter and
  // mix-blend-mode must share the same <g>; otherwise the filter's isolation group would erase
  // the blend. Uses a real image asset so the inner content stays raster (rendered as
  // <rect fill="url(#pattern)">), matching the failing scenario from real exports.
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200));

  auto displayList = std::make_unique<DisplayList>();

  auto background = ShapeLayer::Make();
  Path bgPath;
  bgPath.addRect(Rect::MakeWH(200, 200));
  background->setPath(bgPath);
  background->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 200, 0)));
  displayList->root()->addChild(background);

  auto overlay = ImageLayer::Make();
  overlay->setMatrix(Matrix::MakeTrans(50, 50) *
                     Matrix::MakeScale(100.f / static_cast<float>(image->width()),
                                       100.f / static_cast<float>(image->height())));
  overlay->setImage(image);
  overlay->setFilters({BlurFilter::Make(4, 4)});
  overlay->setBlendMode(BlendMode::Color);
  displayList->root()->addChild(overlay);

  displayList->root()->draw(exporter->getCanvas());
  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/FilterImageWithBlendMode"));
}

TGFX_TEST(SVGExportTest, FilterImageWithBlendModeAndClip) {
  // Same as FilterImageWithBlendMode but with an active clip on the canvas. Verifies that
  // clip-path, filter and mix-blend-mode all collapse onto a single <g>: an extra <g clip-path>
  // wrapper around the blend element would isolate it from its real previous siblings and
  // silently drop the blend.
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto image = MakeImage("resources/assets/bridge.jpg");
  ASSERT_TRUE(image != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(200, 200));
  auto canvas = exporter->getCanvas();
  // Tight clip that actually crops the overlay (which spans 30..170) so needsClip is true on
  // the FilterImage export path.
  canvas->clipRect(Rect::MakeXYWH(60, 60, 80, 80));

  auto displayList = std::make_unique<DisplayList>();

  auto background = ShapeLayer::Make();
  Path bgPath;
  bgPath.addRect(Rect::MakeWH(200, 200));
  background->setPath(bgPath);
  background->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 200, 0)));
  displayList->root()->addChild(background);

  auto overlay = ImageLayer::Make();
  overlay->setMatrix(Matrix::MakeTrans(30, 30) *
                     Matrix::MakeScale(140.f / static_cast<float>(image->width()),
                                       140.f / static_cast<float>(image->height())));
  overlay->setImage(image);
  overlay->setFilters({BlurFilter::Make(4, 4)});
  overlay->setBlendMode(BlendMode::Color);
  displayList->root()->addChild(overlay);

  displayList->root()->draw(canvas);
  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/FilterImageWithBlendModeAndClip"));
}
TGFX_TEST(SVGExportTest, FilterAndShaderExport) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(800, 600),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  // 1. BlendImageFilter + Gradient: white rect with red-green gradient multiplied.
  Paint blendGradPaint;
  blendGradPaint.setColor(Color::White());
  auto gradShader = Shader::MakeLinearGradient({0, 0}, {200, 200}, {Color::Red(), Color::Green()});
  blendGradPaint.setImageFilter(ImageFilter::Blend(BlendMode::Multiply, gradShader));
  canvas->drawRect(Rect::MakeXYWH(25, 25, 150, 150), blendGradPaint);

  // 2. BlendImageFilter + Image (Screen): original image vs brown+Screen blend.
  auto image = MakeImage("resources/apitest/mandrill_128.png");
  ASSERT_TRUE(image != nullptr);
  auto imageShader = Shader::MakeImageShader(image);
  canvas->drawImageRect(image, Rect::MakeXYWH(200, 36, 128, 128));
  Paint blendImgPaint;
  blendImgPaint.setColor(Color::FromRGBA(101, 67, 33));
  blendImgPaint.setImageFilter(ImageFilter::Blend(BlendMode::Screen, imageShader));
  canvas->drawRect(Rect::MakeXYWH(350, 36, 128, 128), blendImgPaint);

  // 3. ColorFilterShader: gradient with green overlay.
  auto cfGradient = Shader::MakeLinearGradient({500, 0}, {700, 0}, {Color::Red(), Color::Blue()});
  auto cfFilter = ColorFilter::Blend(Color::FromRGBA(0, 255, 0, 128), BlendMode::SrcOver);
  Paint cfsPaint;
  cfsPaint.setShader(cfGradient->makeWithColorFilter(cfFilter));
  canvas->drawRect(Rect::MakeXYWH(500, 25, 150, 150), cfsPaint);

  // 4. PerlinNoise shader.
  Paint noisePaint;
  noisePaint.setShader(Shader::MakeFractalNoise(0.05f, 0.05f, 3, 42));
  canvas->drawRect(Rect::MakeXYWH(25, 225, 150, 150), noisePaint);

  // 5. Luma ColorFilter: black-to-white gradient converted to grayscale.
  Paint lumaPaint;
  lumaPaint.setShader(
      Shader::MakeLinearGradient({200, 0}, {400, 0}, {Color::Black(), Color::White()}));
  lumaPaint.setColorFilter(ColorFilter::Luma());
  canvas->drawRect(Rect::MakeXYWH(200, 225, 150, 150), lumaPaint);

  // 6. AlphaThreshold: alpha gradient + noise with threshold cutoff.
  auto alphaGrad = Shader::MakeLinearGradient(
      {400, 0}, {475, 0}, {Color::FromRGBA(0, 0, 255, 0), Color::FromRGBA(0, 0, 255, 255)});
  Paint atPaint;
  atPaint.setShader(alphaGrad);
  atPaint.setColorFilter(ColorFilter::AlphaThreshold(0.5f));
  canvas->drawRect(Rect::MakeXYWH(400, 225, 75, 150), atPaint);
  Paint atNoisePaint;
  atNoisePaint.setShader(Shader::MakeFractalNoise(0.05f, 0.05f, 4, 0));
  atNoisePaint.setColorFilter(ColorFilter::AlphaThreshold(0.5f));
  canvas->drawRect(Rect::MakeXYWH(485, 225, 75, 150), atNoisePaint);

  // 7. ComposeImageFilter: blur + dropShadowOnly + innerShadow + colorFilter composed together.
  auto blurFilter = ImageFilter::Blur(5, 5);
  auto dropShadowOnlyFilter = ImageFilter::DropShadowOnly(5, 5, 10, 10, Color::Black());
  auto innerShadowFilter = ImageFilter::InnerShadow(-5, -5, 3, 3, Color::White());
  auto colorImageFilter =
      ImageFilter::ColorFilter(ColorFilter::Blend(Color::Red(), BlendMode::Multiply));
  auto composeFilter =
      ImageFilter::Compose({blurFilter, dropShadowOnlyFilter, innerShadowFilter, colorImageFilter});
  Paint composePaint;
  composePaint.setColor(Color::Blue());
  composePaint.setImageFilter(composeFilter);
  canvas->drawRect(Rect::MakeXYWH(600, 225, 150, 150), composePaint);

  // 8. ComposeColorFilter with non-Multiply Blend outer: Compose(Luma, Screen(red)).
  // Verifies the Compose chain correctly bridges inner's output to outer's feBlend input.
  auto composeColorFilter = ColorFilter::Compose(
      ColorFilter::Luma(), ColorFilter::Blend(Color::Red(), BlendMode::Screen));
  Paint composeBlendPaint;
  composeBlendPaint.setColor(Color::Blue());
  composeBlendPaint.setColorFilter(composeColorFilter);
  canvas->drawRect(Rect::MakeXYWH(25, 425, 150, 150), composeBlendPaint);

  // 9. Blur FilterImage drawn with a scaled matrix: the blur spreads over the green underlay.
  Paint underlayPaint;
  underlayPaint.setColor(Color::Green());
  canvas->drawRect(Rect::MakeXYWH(195, 420, 160, 160), underlayPaint);
  PictureRecorder recorder;
  auto recordingCanvas = recorder.beginRecording();
  Paint rectPaint;
  rectPaint.setColor(Color::Red());
  recordingCanvas->drawRect(Rect::MakeWH(40, 40), rectPaint);
  auto rectImage = Image::MakeFrom(recorder.finishRecordingAsPicture(), 40, 40);
  ASSERT_TRUE(rectImage != nullptr);
  Point blurOffset = {};
  auto blurImage = rectImage->makeWithFilter(ImageFilter::Blur(10, 10), &blurOffset);
  ASSERT_TRUE(blurImage != nullptr);
  canvas->save();
  canvas->translate(235, 460);
  canvas->scale(2, 2);
  canvas->drawImage(blurImage, blurOffset.x, blurOffset.y);
  canvas->restore();

  // 10. DropShadowOnly FilterImage drawn with a scaled matrix: the shadow spreads over the green
  // underlay.
  canvas->drawRect(Rect::MakeXYWH(415, 440, 120, 120), underlayPaint);
  Point dropShadowOffset = {};
  auto dropShadowImage = rectImage->makeWithFilter(
      ImageFilter::DropShadowOnly(5, 5, 5, 5, Color::Red()), &dropShadowOffset);
  ASSERT_TRUE(dropShadowImage != nullptr);
  canvas->save();
  canvas->translate(425, 450);
  canvas->scale(2, 2);
  canvas->drawImage(dropShadowImage, dropShadowOffset.x, dropShadowOffset.y);
  canvas->restore();

  // 11. InnerShadow FilterImage drawn with a scaled matrix: the shadow band along the left and top
  // edges is as wide as the scaled offset.
  Point innerShadowOffset = {};
  auto innerShadowImage = rectImage->makeWithFilter(
      ImageFilter::InnerShadow(10, 10, 2, 2, Color::Black()), &innerShadowOffset);
  ASSERT_TRUE(innerShadowImage != nullptr);
  canvas->save();
  canvas->translate(635, 460);
  canvas->scale(2, 2);
  canvas->drawImage(innerShadowImage, innerShadowOffset.x, innerShadowOffset.y);
  canvas->restore();

  exporter->close();
  EXPECT_TRUE(CompareSVG(SVGStream, "SVGExportTest/FilterAndShaderExport"));
}

TGFX_TEST(SVGExportTest, BlendImageFilterWithColorFilterShader) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(700, 200),
                                    SVGExportFlags::DisablePrettyXML);
  auto canvas = exporter->getCanvas();

  // ColorFilterShader = inner shader + colorFilter applied on top.
  // Test all four inner shader types with a Multiply colorFilter and Multiply blend mode.
  // Use dark blue base color to make the overlay effects visible.
  auto cf = ColorFilter::Blend(Color::FromRGBA(255, 128, 0), BlendMode::Multiply);

  // 1. Inner = ColorShader (green) + Multiply(orange), Multiply blended onto blue.
  auto colorShader = Shader::MakeColorShader(Color::Green())->makeWithColorFilter(cf);
  Paint paint1;
  paint1.setColor(Color::FromRGBA(50, 50, 200));
  paint1.setImageFilter(ImageFilter::Blend(BlendMode::Multiply, colorShader));
  canvas->drawRect(Rect::MakeXYWH(25, 25, 150, 150), paint1);

  // 2. Inner = PerlinNoise + Multiply(orange), Multiply blended onto blue.
  auto noiseShader = Shader::MakeFractalNoise(0.05f, 0.05f, 2, 7)->makeWithColorFilter(cf);
  Paint paint2;
  paint2.setColor(Color::FromRGBA(50, 50, 200));
  paint2.setImageFilter(ImageFilter::Blend(BlendMode::Multiply, noiseShader));
  canvas->drawRect(Rect::MakeXYWH(200, 25, 150, 150), paint2);

  // 3. Inner = LinearGradient (red→blue) + Multiply(orange), Multiply blended onto blue.
  auto gradShader = Shader::MakeLinearGradient({0, 0}, {150, 150}, {Color::Red(), Color::Blue()})
                        ->makeWithColorFilter(cf);
  Paint paint3;
  paint3.setColor(Color::FromRGBA(50, 50, 200));
  paint3.setImageFilter(ImageFilter::Blend(BlendMode::Multiply, gradShader));
  canvas->drawRect(Rect::MakeXYWH(375, 25, 150, 150), paint3);

  // 4. Inner = ImageShader + Multiply(orange), Multiply blended onto blue.
  auto image = MakeImage("resources/apitest/mandrill_128.png");
  ASSERT_TRUE(image != nullptr);
  image = image->makeScaled(150, 150);
  auto imgShader = Shader::MakeImageShader(image)->makeWithColorFilter(cf);
  Paint paint4;
  paint4.setColor(Color::FromRGBA(50, 50, 200));
  paint4.setImageFilter(ImageFilter::Blend(BlendMode::Multiply, imgShader));
  canvas->drawRect(Rect::MakeXYWH(550, 25, 150, 150), paint4);

  exporter->close();

  auto data = SVGStream->readData();
  SaveFile(data, "SVGExportTest/BlendImageFilterWithColorFilterShader.svg");
  std::string svgText(static_cast<const char*>(data->data()), data->size());

  // Verify ColorFilterShader is properly decomposed (not reported as unsupported).
  EXPECT_TRUE(svgText.find("Unsupported") == std::string::npos);
  // Verify all four blend filters are present.
  EXPECT_TRUE(svgText.find("feFlood") != std::string::npos);
  EXPECT_TRUE(svgText.find("feTurbulence") != std::string::npos);
  EXPECT_TRUE(svgText.find("feImage") != std::string::npos);
  EXPECT_TRUE(svgText.find("feBlend") != std::string::npos);

  // Also render GPU result for visual comparison.
  auto surface = Surface::Make(context, 700, 200);
  auto gpuCanvas = surface->getCanvas();
  gpuCanvas->drawRect(Rect::MakeXYWH(25, 25, 150, 150), paint1);
  gpuCanvas->drawRect(Rect::MakeXYWH(200, 25, 150, 150), paint2);
  gpuCanvas->drawRect(Rect::MakeXYWH(375, 25, 150, 150), paint3);
  gpuCanvas->drawRect(Rect::MakeXYWH(550, 25, 150, 150), paint4);
  context->flushAndSubmit();
  Baseline::Compare(surface, "SVGExportTest/BlendImageFilterWithColorFilterShader");
}

/**
 * A readback whose transfer task has never been flushed never becomes ready, so close() must write
 * an empty href instead of leaking the pending image token into the SVG text.
 */
TGFX_TEST_PRIVATE(SVGExportTest, PendingImageEmptyHref){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = Surface::Make(context, 10, 10);
  ASSERT_TRUE(source != nullptr);
  source->getCanvas()->clear(Color::White());
  auto neverReady = source->asyncReadPixels(Rect::MakeWH(10, 10));
  ASSERT_TRUE(neverReady != nullptr);
  ASSERT_FALSE(neverReady->isReady(context));

  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(100, 100),
                                    SVGExportFlags::DisablePrettyXML);
  ASSERT_TRUE(exporter != nullptr);
  auto* drawContext = exporter->drawContext;
  auto* pendings = &exporter->pendingImages->images;
  pendings->push_back(PendingImage::Make(neverReady, pendings->size(), false, nullptr));
  auto token = pendings->back().token;
  drawContext->exportPendingImage(token, 10, 10, Matrix::MakeTrans(45, 45), Brush());

  EXPECT_FALSE(exporter->isReadyToClose());

  exporter->close();
  auto SVGString = SVGStream->readString();
  EXPECT_EQ(SVGString.find(token), std::string::npos);
  EXPECT_NE(SVGString.find("xlink:href=\"\""), std::string::npos);
})}

/**
 * A readback that has been locked once stays ready on desktop backends, so the isReadyToClose()
 * poll must encode its pixels and close() must substitute the token with the PNG data URI.
 */
TGFX_TEST_PRIVATE(SVGExportTest, PendingImageResolvedOnPoll) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_TRUE(context != nullptr);

    auto source = Surface::Make(context, 10, 10);
    ASSERT_TRUE(source != nullptr);
    source->getCanvas()->clear(Color::Green());
    auto readback = source->asyncReadPixels(Rect::MakeWH(10, 10));
    ASSERT_TRUE(readback != nullptr);
    ASSERT_TRUE(readback->lockPixels(context) != nullptr);
    readback->unlockPixels(context);
    ASSERT_TRUE(readback->isReady(context));

    auto SVGStream = MemoryWriteStream::Make();
    auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(100, 100),
                                      SVGExportFlags::DisablePrettyXML);
    ASSERT_TRUE(exporter != nullptr);
    auto* drawContext = exporter->drawContext;
    auto* pendings = &exporter->pendingImages->images;
    pendings->push_back(PendingImage::Make(readback, pendings->size(), false, nullptr));
    auto token = pendings->back().token;
    drawContext->exportPendingImage(token, 10, 10, Matrix::MakeTrans(45, 45), Brush());

    EXPECT_TRUE(exporter->isReadyToClose());
    // The poll must release the GPU buffer instead of holding it until close().
    EXPECT_TRUE(pendings->back().readback == nullptr);
    EXPECT_FALSE(pendings->back().dataUri.empty());

    exporter->close();
    auto SVGString = SVGStream->readString();
    EXPECT_EQ(SVGString.find(token), std::string::npos);
    EXPECT_NE(SVGString.find("data:image/png;base64,"), std::string::npos);
  })
}

}  // namespace tgfx
