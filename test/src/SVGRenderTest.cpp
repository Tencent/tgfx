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

#include "core/PathRef.h"
#include "core/filters/ComposeImageFilter.h"
#include "core/filters/DropShadowImageFilter.h"
#include "core/filters/GaussianBlurImageFilter.h"
#include "core/filters/InnerShadowImageFilter.h"
#include "core/utils/Types.h"
#include "gtest/gtest.h"
#include "svg/SVGAttributeParser.h"
#include "svg/SVGRenderContext.h"
#include "tgfx/core/Bitmap.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Stream.h"
#include "tgfx/core/Typeface.h"
#include "tgfx/svg/SVGCustomParser.h"
#include "tgfx/svg/SVGDOM.h"
#include "tgfx/svg/SVGExporter.h"
#include "tgfx/svg/SVGLengthContext.h"
#include "tgfx/svg/TextShaper.h"
#include "tgfx/svg/node/SVGFilter.h"
#include "tgfx/svg/node/SVGNode.h"
#include "tgfx/svg/xml/XMLDOM.h"
#include "utils/ProtocolWriter.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(SVGRenderTest, XMLParse) {

  std::string xml = R"(
    <svg width="100" height="100">
      <rect width="100%" height="100%" fill="red" />
      <circle cx="150" cy="100" r="80" fill="green" />
    </svg>
  )";

  auto data = Data::MakeWithCopy(xml.data(), xml.size());
  EXPECT_TRUE(data != nullptr);
  auto stream = Stream::MakeFromData(data);
  EXPECT_TRUE(stream != nullptr);
  auto xmlDOM = DOM::Make(*stream);
  EXPECT_TRUE(xmlDOM != nullptr);

  auto rootNode = xmlDOM->getRootNode();
  EXPECT_TRUE(rootNode != nullptr);
  EXPECT_EQ(rootNode->name, "svg");
  EXPECT_EQ(static_cast<int>(rootNode->attributes.size()), 2);
  EXPECT_EQ(rootNode->attributes[0].name, "width");
  EXPECT_EQ(rootNode->attributes[0].value, "100");
  EXPECT_EQ(rootNode->attributes[1].name, "height");
  EXPECT_EQ(rootNode->attributes[1].value, "100");

  EXPECT_EQ(rootNode->countChildren(), 2);
  auto rectNode = rootNode->getFirstChild("");
  EXPECT_TRUE(rectNode != nullptr);
  EXPECT_EQ(rectNode->name, "rect");
  EXPECT_EQ(static_cast<int>(rectNode->attributes.size()), 3);
  EXPECT_EQ(rectNode->attributes[0].name, "width");
  EXPECT_EQ(rectNode->attributes[0].value, "100%");
  EXPECT_EQ(rectNode->attributes[1].name, "height");
  EXPECT_EQ(rectNode->attributes[1].value, "100%");
  EXPECT_EQ(rectNode->attributes[2].name, "fill");
  EXPECT_EQ(rectNode->attributes[2].value, "red");

  auto circleNode = rectNode->getNextSibling("");
  EXPECT_TRUE(circleNode != nullptr);
  bool isGood = false;
  std::string value;
  std::tie(isGood, value) = circleNode->findAttribute("cx");
  EXPECT_TRUE(isGood);
  EXPECT_EQ(value, "150");
  std::tie(isGood, value) = circleNode->findAttribute("cy");
  EXPECT_TRUE(isGood);
  EXPECT_EQ(value, "100");
  std::tie(isGood, value) = circleNode->findAttribute("round");
  EXPECT_FALSE(isGood);

  auto copyDOM = DOM::copy(xmlDOM);
  EXPECT_TRUE(copyDOM != nullptr);
  EXPECT_TRUE(copyDOM.get() != xmlDOM.get());
  EXPECT_EQ(copyDOM->getRootNode()->name, xmlDOM->getRootNode()->name);
}

TGFX_TEST(SVGRenderTest, XMLParseLarge) {
  // This test verifies that a large SVG with many nodes can be parsed
  // and that the DOM can be properly destructed without issues.
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/4w_node.svg"));
  EXPECT_TRUE(stream != nullptr);
  auto xmlDOM = DOM::Make(*stream);
  EXPECT_TRUE(xmlDOM != nullptr);
}

TGFX_TEST(SVGRenderTest, PathSVG) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/path.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/path"));
}

TGFX_TEST(SVGRenderTest, PNGImageSVG) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/png.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/png_image"));
}

TGFX_TEST(SVGRenderTest, JPGImageSVG) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/jpg.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/jpg_image"));
}

TGFX_TEST(SVGRenderTest, MaskSVG) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/mask.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/mask"));
}

TGFX_TEST(SVGRenderTest, Gradient) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/gradient.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/gradient"));
}

TGFX_TEST(SVGRenderTest, Filter) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/filter.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/filter"));
}

TGFX_TEST(SVGRenderTest, TextSVG) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/text.svg"));
  ASSERT_TRUE(stream != nullptr);

  std::vector<std::shared_ptr<Typeface>> fallbackTypefaceList;
  fallbackTypefaceList.push_back(
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSansSC-Regular.otf")));

  auto SVGDom = SVGDOM::Make(*stream, TextShaper::Make(fallbackTypefaceList));
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/text"));
}

TGFX_TEST(SVGRenderTest, TextFontSVG) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/textFont.svg"));
  ASSERT_TRUE(stream != nullptr);

  std::vector<std::shared_ptr<Typeface>> fallbackTypefaceList;
  fallbackTypefaceList.push_back(
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf")));

  auto SVGDom = SVGDOM::Make(*stream, TextShaper::Make(fallbackTypefaceList));
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/textFont"));
}

TGFX_TEST(SVGRenderTest, TextEmojiSVG) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/emoji.svg"));
  ASSERT_TRUE(stream != nullptr);

  std::vector<std::shared_ptr<Typeface>> fallbackTypefaceList;
  fallbackTypefaceList.push_back(
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSansSC-Regular.otf")));
  fallbackTypefaceList.push_back(
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoColorEmoji.ttf")));

  auto SVGDom = SVGDOM::Make(*stream, TextShaper::Make(fallbackTypefaceList));
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/textEmoji"));
}

TGFX_TEST(SVGRenderTest, ComplexSVG) {

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  {
    auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/complex1.svg"));
    ASSERT_TRUE(stream != nullptr);

    auto SVGDom = SVGDOM::Make(*stream);
    auto rootNode = SVGDom->getRoot();
    ASSERT_TRUE(rootNode != nullptr);

    auto surface = Surface::Make(context, 100, 100);
    auto canvas = surface->getCanvas();

    SVGDom->render(canvas);
    EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/complex1"));
  }

  {
    auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/complex2.svg"));
    ASSERT_TRUE(stream != nullptr);

    auto SVGDom = SVGDOM::Make(*stream);
    auto rootNode = SVGDom->getRoot();
    ASSERT_TRUE(rootNode != nullptr);

    auto surface = Surface::Make(context, 160, 160);
    auto canvas = surface->getCanvas();

    canvas->scale(10, 10);
    SVGDom->render(canvas);
    EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/complex2"));
  }

  {
    auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/complex3.svg"));
    ASSERT_TRUE(stream != nullptr);

    auto SVGDom = SVGDOM::Make(*stream);
    auto rootNode = SVGDom->getRoot();
    ASSERT_TRUE(rootNode != nullptr);

    auto surface = Surface::Make(context, 300, 300);
    auto canvas = surface->getCanvas();

    canvas->scale(2, 2);
    SVGDom->render(canvas);
    EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/complex3"));
  }

  {
    auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/complex4.svg"));
    ASSERT_TRUE(stream != nullptr);

    std::vector<std::shared_ptr<Typeface>> fallbackTypefaceList;
    fallbackTypefaceList.push_back(
        Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf")));

    auto SVGDom = SVGDOM::Make(*stream, TextShaper::Make(fallbackTypefaceList));
    auto rootNode = SVGDom->getRoot();
    ASSERT_TRUE(rootNode != nullptr);

    auto surface = Surface::Make(context, 500, 400);
    auto canvas = surface->getCanvas();

    SVGDom->render(canvas);
    EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/complex4"));
  }

  {
    auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/complex5.svg"));
    ASSERT_TRUE(stream != nullptr);

    auto SVGDom = SVGDOM::Make(*stream);
    auto rootNode = SVGDom->getRoot();
    ASSERT_TRUE(rootNode != nullptr);

    auto surface = Surface::Make(context, 1300, 1300);
    auto canvas = surface->getCanvas();

    SVGDom->render(canvas);
    EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/complex5"));
  }

  {
    auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/complex6.svg"));
    ASSERT_TRUE(stream != nullptr);

    auto SVGDom = SVGDOM::Make(*stream);
    auto rootNode = SVGDom->getRoot();
    ASSERT_TRUE(rootNode != nullptr);

    auto surface = Surface::Make(context, 375, 812);
    auto canvas = surface->getCanvas();

    SVGDom->render(canvas);
    EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/complex6"));
  }

  {
    auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/complex7.svg"));
    ASSERT_TRUE(stream != nullptr);

    auto SVGDom = SVGDOM::Make(*stream);
    auto rootNode = SVGDom->getRoot();
    ASSERT_TRUE(rootNode != nullptr);

    auto surface = Surface::Make(context, 1090, 2026);
    auto canvas = surface->getCanvas();

    SVGDom->render(canvas);
    EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/complex7"));
  }
}

TGFX_TEST(SVGRenderTest, ClipPathNonFiniteFirstChildPreservesValidSibling) {
  const std::string xml = R"(
    <svg width="120" height="40">
      <defs>
        <clipPath id="control" clip-rule="evenodd">
          <path d="M100 0H110V10H100Z"/>
        </clipPath>
        <clipPath id="clip" clip-rule="evenodd">
          <path id="nonfinite" d="M0 0H10V10H0Z M20 20 C1e39 20 30 30 20 30Z"/>
          <path d="M100 0H110V10H100Z"/>
        </clipPath>
      </defs>
    </svg>
  )";
  auto data = Data::MakeWithCopy(xml.data(), xml.size());
  ASSERT_TRUE(data != nullptr);
  auto stream = Stream::MakeFromData(data);
  ASSERT_TRUE(stream != nullptr);
  auto dom = SVGDOM::Make(*stream);
  ASSERT_TRUE(dom != nullptr);
  const auto& mapper = dom->nodeIDMapper();
  auto control = mapper.find("control");
  auto clip = mapper.find("clip");
  auto nonfinite = mapper.find("nonfinite");
  ASSERT_NE(control, mapper.end());
  ASSERT_NE(clip, mapper.end());
  ASSERT_NE(nonfinite, mapper.end());

  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  ASSERT_TRUE(canvas != nullptr);
  SVGLengthContext lengthContext(Size::Make(120, 40));
  SVGPresentationContext presentationContext;
  SVGRenderContext::OBBScope scope{nullptr, nullptr};
  SVGRenderContext context(canvas, nullptr, mapper, lengthContext, presentationContext, scope,
                           Matrix::I());
  auto invalidPath = nonfinite->second->asPath(context);
  ASSERT_FALSE(invalidPath.isEmpty());
  ASSERT_FALSE(PathRef::ReadAccess(invalidPath).isFinite());

  auto expected = control->second->asPath(context);
  ASSERT_TRUE(PathRef::ReadAccess(expected).isFinite());
  ASSERT_EQ(expected.getFillType(), PathFillType::EvenOdd);
  ASSERT_EQ(expected.getBounds(), Rect::MakeXYWH(100, 0, 10, 10));
  ASSERT_TRUE(expected.contains(105, 5));
  auto actual = clip->second->asPath(context);
  EXPECT_TRUE(PathRef::ReadAccess(actual).isFinite());
  EXPECT_EQ(actual.getFillType(), PathFillType::EvenOdd);
  EXPECT_EQ(actual.getBounds(), Rect::MakeXYWH(100, 0, 10, 10));
  EXPECT_TRUE(actual.contains(105, 5));
  EXPECT_FALSE(actual.contains(5, 5));
}

TGFX_TEST(SVGRenderTest, ReferenceStyleSVG) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/refStyle.svg"));
  ASSERT_TRUE(stream != nullptr);
  std::vector<std::shared_ptr<Typeface>> fallbackTypefaceList;
  fallbackTypefaceList.push_back(
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSansSC-Regular.otf")));
  auto SVGDom = SVGDOM::Make(*stream, TextShaper::Make(fallbackTypefaceList));
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface =
      Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height));
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/referenceStyle"));
}

TGFX_TEST(SVGRenderTest, SaveCustomAttribute) {
  std::string SVGString = R"(
    <svg width="100" height="100" copyright="Tencent" producer="TGFX">
      <rect width="100%" height="100%" fill="red" producer="TGFX"/>
    </svg>
  )";

  auto data = Data::MakeWithCopy(SVGString.c_str(), SVGString.size());
  auto stream = Stream::MakeFromData(data);
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);
  {
    auto attribute = rootNode->getCustomAttributes();
    EXPECT_TRUE(attribute.size() == 2);
    EXPECT_TRUE(attribute[0].name == "copyright");
    EXPECT_TRUE(attribute[0].value == "Tencent");
    EXPECT_TRUE(attribute[1].name == "producer");
    EXPECT_TRUE(attribute[1].value == "TGFX");
  }

  auto children = rootNode->getChildren();
  EXPECT_TRUE(children.size() == 1);
  auto rectNode = children[0];
  {
    auto attribute = rectNode->getCustomAttributes();
    EXPECT_TRUE(attribute.size() == 1);
    EXPECT_TRUE(attribute[0].name == "producer");
    EXPECT_TRUE(attribute[0].value == "TGFX");
  }
}

TGFX_TEST(SVGRenderTest, IDAttribute) {
  std::string SVGString = R"(
      <svg width="100" height="100">
        <filter id="blur1">
          <feGaussianBlur stdDeviation="3"/>
        </filter>
      </svg>
    )";
  auto data = Data::MakeWithCopy(SVGString.c_str(), SVGString.size());
  auto stream = Stream::MakeFromData(data);
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  auto id = rootNode->getID();
  EXPECT_FALSE(id.isValue());

  auto children = rootNode->getChildren();
  EXPECT_TRUE(children.size() == 1);
  auto filterNode = children[0];
  auto filterID = filterNode->getID();
  EXPECT_TRUE(filterID.isValue());
  EXPECT_TRUE(filterID.get().value() == "blur1");
}

TGFX_TEST(SVGRenderTest, FilterCustomAttribute) {
  class FilterAttributeSetter : public SVGCustomParser {
    void handleCustomAttribute(SVGNode& node, const std::string& name,
                               const std::string& value) override {
      if ((node.tag() == SVGTag::Svg && name == "copyright") ||
          (node.tag() != SVGTag::Svg && name == "producer")) {
        node.addCustomAttribute(name, value);
      }
    }
  };

  std::string SVGString = R"(
    <svg width="100" height="100" copyright="Tencent" producer="TGFX">
      <rect width="100%" height="100%" fill="red" copyright="Tencent" producer="TGFX"/>
    </svg>
  )";

  auto data = Data::MakeWithCopy(SVGString.c_str(), SVGString.size());
  auto stream = Stream::MakeFromData(data);
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream, nullptr, std::make_shared<FilterAttributeSetter>());
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);
  {
    auto attribute = rootNode->getCustomAttributes();
    EXPECT_TRUE(attribute.size() == 1);
    EXPECT_TRUE(attribute[0].name == "copyright");
    EXPECT_TRUE(attribute[0].value == "Tencent");
  }

  auto children = rootNode->getChildren();
  EXPECT_TRUE(children.size() == 1);
  auto rectNode = children[0];
  {
    auto attribute = rectNode->getCustomAttributes();
    EXPECT_TRUE(attribute.size() == 1);
    EXPECT_TRUE(attribute[0].name == "producer");
    EXPECT_TRUE(attribute[0].value == "TGFX");
  }
}

class ProtocolSetter : public SVGCustomParser {
 public:
  void handleCustomAttribute(SVGNode& node, const std::string& name,
                             const std::string& value) override {
    if (node.tag() != SVGTag::Filter || name != "filter-data") {
      return;
    }
    auto id = node.getID();
    if (!id.isValue()) {
      return;
    }
    auto idString = id.get().value();

    // Parse filter-data attribute
    size_t colonPos = value.find(':');
    if (colonPos == std::string::npos) {
      return;
    }

    auto filterType = value.substr(0, colonPos);
    std::string paramsStr = value.substr(colonPos + 1);

    // Parse parameters
    std::vector<float> params;
    size_t start = 0;
    size_t commaPos;
    while ((commaPos = paramsStr.find(',', start)) != std::string::npos) {
      params.push_back(std::stof(paramsStr.substr(start, commaPos - start)));
      start = commaPos + 1;
    }
    params.push_back(std::stof(paramsStr.substr(start)));

    // Build ImageFilter based on filter type
    std::shared_ptr<ImageFilter> imageFilter;
    if (filterType == "blur") {
      // blur:blurX,blurY,tileMode
      if (params.size() >= 3) {
        float blurX = params[0];
        float blurY = params[1];
        auto tileMode = static_cast<TileMode>(static_cast<int>(params[2]));
        imageFilter = ImageFilter::Blur(blurX, blurY, tileMode);
      }
    } else if (filterType == "dropshadow") {
      // dropshadow:dx,dy,blurX,blurY,r,g,b,a,shadowOnly
      if (params.size() >= 9) {
        float dx = params[0];
        float dy = params[1];
        float blurX = params[2];
        float blurY = params[3];
        Color color{params[4], params[5], params[6], params[7]};
        bool shadowOnly = params[8] > 0.5f;
        if (shadowOnly) {
          imageFilter = ImageFilter::DropShadowOnly(dx, dy, blurX, blurY, color);
        } else {
          imageFilter = ImageFilter::DropShadow(dx, dy, blurX, blurY, color);
        }
      }
    } else if (filterType == "innershadow") {
      // innershadow:dx,dy,blurX,blurY,r,g,b,a,shadowOnly
      if (params.size() >= 9) {
        float dx = params[0];
        float dy = params[1];
        float blurX = params[2];
        float blurY = params[3];
        Color color{params[4], params[5], params[6], params[7]};
        bool shadowOnly = params[8] > 0.5f;
        if (shadowOnly) {
          imageFilter = ImageFilter::InnerShadowOnly(dx, dy, blurX, blurY, color);
        } else {
          imageFilter = ImageFilter::InnerShadow(dx, dy, blurX, blurY, color);
        }
      }
    }
    // Store Filter to map with id as key
    if (imageFilter) {
      filterMap[idString] = imageFilter;
    }
  }

  std::unordered_map<std::string, std::shared_ptr<ImageFilter>> filterMap;
};

TGFX_TEST(SVGRenderTest, ProtocolFilterReadWrite) {
  // Test Writer functionality
  auto protocolWriter = std::make_shared<ProtocolWriter>();

  ContextScope scope;
  auto context = scope.getContext();
  auto SVGStream = MemoryWriteStream::Make();
  auto exporter = SVGExporter::Make(SVGStream, context, Rect::MakeWH(300, 300), 0, protocolWriter);
  auto canvas = exporter->getCanvas();

  auto blurFilter = ImageFilter::Blur(10.f, 10.f, TileMode::Clamp);
  auto dropShadowFilter =
      ImageFilter::DropShadow(10.f, 10.f, 20.f, 20.f, Color{0.0f, 0.0f, 0.0f, 0.5f});
  auto innerShadowFilter =
      ImageFilter::InnerShadow(10.f, 10.f, 20.f, 20.f, Color{0.0f, 0.0f, 0.0f, 0.5f});

  Paint paint;
  paint.setImageFilter(blurFilter);
  canvas->drawRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f), paint);
  paint.setImageFilter(dropShadowFilter);
  canvas->drawRect(Rect::MakeXYWH(100.f, 100.f, 100.f, 100.f), paint);
  paint.setImageFilter(innerShadowFilter);
  canvas->drawRect(Rect::MakeXYWH(200.f, 200.f, 100.f, 100.f), paint);

  exporter->close();

  // Test Setter parsing functionality
  auto stream = Stream::MakeFromData(SVGStream->readData());
  auto protocolSetter = std::make_shared<ProtocolSetter>();
  auto SVGDom = SVGDOM::Make(*stream, nullptr, protocolSetter);

  // Verify parsed Filters
  EXPECT_TRUE(protocolSetter->filterMap.size() >= 3);  // At least 3 filters

  for (const auto& [_, filter] : protocolSetter->filterMap) {
    if (filter) {
      auto type = Types::Get(filter.get());
      TGFX_PRIVATE_ACCESS(
          if (type == Types::ImageFilterType::Blur) {
            auto blur1 = std::static_pointer_cast<GaussianBlurImageFilter>(filter);
            auto blur2 = std::static_pointer_cast<GaussianBlurImageFilter>(blurFilter);
            EXPECT_EQ(blur1->blurrinessX, blur2->blurrinessX);
            EXPECT_EQ(blur1->blurrinessY, blur2->blurrinessY);
            EXPECT_EQ(blur1->tileMode, blur2->tileMode);
          } else if (type == Types::ImageFilterType::DropShadow) {
            auto dropShadow1 = std::static_pointer_cast<DropShadowImageFilter>(filter);
            auto dropShadow2 = std::static_pointer_cast<DropShadowImageFilter>(dropShadowFilter);
            EXPECT_EQ(dropShadow1->dx, dropShadow2->dx);
            EXPECT_EQ(dropShadow1->dy, dropShadow2->dy);
            EXPECT_EQ(dropShadow1->color, dropShadow2->color);
            EXPECT_EQ(dropShadow1->shadowOnly, dropShadow2->shadowOnly);
            auto blur1 = std::static_pointer_cast<GaussianBlurImageFilter>(dropShadow1->blurFilter);
            auto blur2 = std::static_pointer_cast<GaussianBlurImageFilter>(dropShadow2->blurFilter);
            EXPECT_EQ(blur1->blurrinessX, blur2->blurrinessX);
            EXPECT_EQ(blur1->blurrinessY, blur2->blurrinessY);
            EXPECT_EQ(blur1->tileMode, blur2->tileMode);
          } else if (type == Types::ImageFilterType::InnerShadow) {
            auto innerShadow1 = std::static_pointer_cast<InnerShadowImageFilter>(filter);
            auto innerShadow2 = std::static_pointer_cast<InnerShadowImageFilter>(innerShadowFilter);
            EXPECT_EQ(innerShadow1->dx, innerShadow2->dx);
            EXPECT_EQ(innerShadow1->dy, innerShadow2->dy);
            EXPECT_EQ(innerShadow1->color, innerShadow2->color);
            EXPECT_EQ(innerShadow1->shadowOnly, innerShadow2->shadowOnly);
            auto blur1 =
                std::static_pointer_cast<GaussianBlurImageFilter>(innerShadow1->blurFilter);
            auto blur2 =
                std::static_pointer_cast<GaussianBlurImageFilter>(innerShadow2->blurFilter);
            EXPECT_EQ(blur1->blurrinessX, blur2->blurrinessX);
            EXPECT_EQ(blur1->blurrinessY, blur2->blurrinessY);
            EXPECT_EQ(blur1->tileMode, blur2->tileMode);
          })
      (void)type;
    }
  }
}

TGFX_TEST(SVGRenderTest, DisplayP3Render) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/displayp3.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface = Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height),
                               false, 1, false, 0, ColorSpace::DisplayP3());
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/p3"));
}

TGFX_TEST(SVGRenderTest, WideGamutColorSpaces) {
  auto stream = Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/widegamut.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto size = SVGDom->getContainerSize();
  auto surface = Surface::Make(context, static_cast<int>(size.width), static_cast<int>(size.height),
                               false, 1, false, 0, ColorSpace::DisplayP3());
  auto canvas = surface->getCanvas();

  SVGDom->render(canvas);
  EXPECT_TRUE(Baseline::Compare(surface, "SVGTest/widegamut"));
}

TGFX_TEST(SVGRenderTest, MixBlendModeCustomAttribute) {
  auto stream =
      Stream::MakeFromFile(ProjectPath::Absolute("resources/apitest/SVG/mixBlendMode.svg"));
  ASSERT_TRUE(stream != nullptr);
  auto SVGDom = SVGDOM::Make(*stream);
  auto rootNode = SVGDom->getRoot();
  ASSERT_TRUE(rootNode != nullptr);

  auto children = rootNode->getChildren();
  ASSERT_TRUE(children.size() >= 3);

  // children[1]: second path with style="mix-blend-mode:screen"
  {
    auto attributes = children[1]->getCustomAttributes();
    bool found = false;
    for (const auto& attr : attributes) {
      if (attr.name == "mix-blend-mode") {
        EXPECT_EQ(attr.value, "screen");
        found = true;
      }
    }
    EXPECT_TRUE(found);
  }

  // children[2]: g element with style="mix-blend-mode:overlay"
  {
    auto attributes = children[2]->getCustomAttributes();
    bool found = false;
    for (const auto& attr : attributes) {
      if (attr.name == "mix-blend-mode") {
        EXPECT_EQ(attr.value, "overlay");
        found = true;
      }
    }
    EXPECT_TRUE(found);
  }
}

// Regression test: every copy-style constructor of SVGRenderContext must preserve _clipPath and
// deferredPaintOpacity. Originally these were dropped by the delegated constructor and only
// surfaced on MSVC Debug builds (no NRVO in CopyForPaint's return-by-value).
TGFX_TEST_PRIVATE(SVGRenderTest, RenderContextCopyPreservesOpacityAndClip) {
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  ASSERT_TRUE(canvas != nullptr);

  SVGIDMapper mapper;
  SVGLengthContext lengthContext(Size::Make(100.f, 100.f));
  SVGPresentationContext presentationContext;
  SVGRenderContext::OBBScope scope{nullptr, nullptr};

  SVGRenderContext source(canvas, TextShaper::Make({}), mapper, lengthContext, presentationContext,
                          scope, Matrix::I());

  const float expectedOpacity = 0.375f;
  Path expectedClip;
  expectedClip.addRect(Rect::MakeXYWH(10.f, 20.f, 30.f, 40.f));
  TGFX_PRIVATE_ACCESS(
      source.deferredPaintOpacity = expectedOpacity; source._clipPath = expectedClip;

      // 1-arg copy constructor.
      {
        SVGRenderContext copy(source);
        EXPECT_FLOAT_EQ(copy.deferredPaintOpacity, expectedOpacity);
        ASSERT_TRUE(copy._clipPath.has_value());
        EXPECT_EQ(*copy._clipPath, expectedClip);
      }

      // 2-arg copy constructor (override canvas).
      {
        PictureRecorder otherRecorder;
        auto* otherCanvas = otherRecorder.beginRecording();
        SVGRenderContext copy(source, otherCanvas);
        EXPECT_FLOAT_EQ(copy.deferredPaintOpacity, expectedOpacity);
        ASSERT_TRUE(copy._clipPath.has_value());
        EXPECT_EQ(*copy._clipPath, expectedClip);
      }

      // 2-arg copy constructor (override length context).
      {
        SVGLengthContext otherLengthContext(Size::Make(200.f, 200.f));
        SVGRenderContext copy(source, otherLengthContext);
        EXPECT_FLOAT_EQ(copy.deferredPaintOpacity, expectedOpacity);
        ASSERT_TRUE(copy._clipPath.has_value());
        EXPECT_EQ(*copy._clipPath, expectedClip);
      }

      // 3-arg copy constructor (override canvas and length context).
      {
        PictureRecorder otherRecorder;
        auto* otherCanvas = otherRecorder.beginRecording();
        SVGLengthContext otherLengthContext(Size::Make(200.f, 200.f));
        SVGRenderContext copy(source, otherCanvas, otherLengthContext);
        EXPECT_FLOAT_EQ(copy.deferredPaintOpacity, expectedOpacity);
        ASSERT_TRUE(copy._clipPath.has_value());
        EXPECT_EQ(*copy._clipPath, expectedClip);
      }

      // 2-arg copy constructor (establish a new OBB scope for a node).
      {
        SVGRenderContext copy(source, static_cast<const SVGNode*>(nullptr));
        EXPECT_FLOAT_EQ(copy.deferredPaintOpacity, expectedOpacity);
        ASSERT_TRUE(copy._clipPath.has_value());
        EXPECT_EQ(*copy._clipPath, expectedClip);
      }

      // Exact original bug path: CopyForPaint returns by value; both fields must survive the
      // extra copy that MSVC Debug builds materialize without NRVO.
      {
        PictureRecorder otherRecorder;
        auto* otherCanvas = otherRecorder.beginRecording();
        SVGLengthContext otherLengthContext(Size::Make(200.f, 200.f));
        auto copy = SVGRenderContext::CopyForPaint(source, otherCanvas, otherLengthContext);
        EXPECT_FLOAT_EQ(copy.deferredPaintOpacity, expectedOpacity);
        ASSERT_TRUE(copy._clipPath.has_value());
        EXPECT_EQ(*copy._clipPath, expectedClip);
      })
}

// Finds the first filter node in the document and builds its image filter chain.
static std::shared_ptr<ImageFilter> BuildImageFilterFromSVG(const std::string& svgString) {
  auto data = Data::MakeWithCopy(svgString.c_str(), svgString.size());
  auto stream = Stream::MakeFromData(data);
  auto dom = SVGDOM::Make(*stream);
  if (dom == nullptr) {
    return nullptr;
  }
  for (const auto& [id, node] : dom->nodeIDMapper()) {
    if (node->tag() == SVGTag::Filter) {
      PictureRecorder recorder;
      auto* canvas = recorder.beginRecording();
      SVGIDMapper mapper;
      SVGLengthContext lengthContext(Size::Make(100.f, 100.f));
      SVGPresentationContext presentationContext;
      SVGRenderContext::OBBScope obbScope{nullptr, nullptr};
      SVGRenderContext context(canvas, TextShaper::Make({}), mapper, lengthContext,
                               presentationContext, obbScope, Matrix::I());
      return static_cast<SVGFilter*>(node.get())->buildFilterDAG(context);
    }
  }
  return nullptr;
}

// The Pixso-style filter chain encoding a drop shadow followed by an inner shadow, in the
// pretty-printed form produced by design tool exports.
static const char* ShadowChainFormatted = R"SVG(
<svg width="100" height="100" xmlns="http://www.w3.org/2000/svg">
	<defs>
		<filter id="filter_56" filterUnits="userSpaceOnUse" color-interpolation-filters="sRGB">
			<feFlood flood-opacity="0" result="BackgroundImageFix" />
			<feColorMatrix result="hardAlpha" in="SourceAlpha" type="matrix" values="0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 2.36111 0 " />
			<feOffset dx="1.000000" dy="2.000000" in="hardAlpha" />
			<feGaussianBlur stdDeviation="0.666666687" />
			<feComposite k2="-1" k3="1" in2="hardAlpha" operator="out" />
			<feColorMatrix type="matrix" values="0 0 0 0 0.447059 0 0 0 0 0.266667 0 0 0 0 0.00392157 0 0 0 0.501961 0 " />
			<feBlend result="effect_dropShadow_1" in2="BackgroundImageFix" mode="normal" />
			<feBlend result="shape" in="SourceGraphic" in2="effect_dropShadow_1" mode="normal" />
			<feColorMatrix result="hardAlpha" in="SourceAlpha" type="matrix" values="0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 2.36111 0 " />
			<feOffset dx="0.000000" dy="0.000000" in="hardAlpha" />
			<feGaussianBlur stdDeviation="0.333333343" />
			<feComposite k2="-1" k3="1" in2="hardAlpha" operator="arithmetic" />
			<feColorMatrix type="matrix" values="0 0 0 0 1 0 0 0 0 1 0 0 0 0 1 0 0 0 1 0 " />
			<feBlend result="effect_innerShadow_2" in2="shape" mode="normal" />
		</filter>
	</defs>
	<rect width="10" height="10" filter="url(#filter_56)" />
</svg>
)SVG";

static const char* ShadowChainCompact = R"SVG(
<svg width="100" height="100" xmlns="http://www.w3.org/2000/svg"><defs><filter id="filter_56" filterUnits="userSpaceOnUse" color-interpolation-filters="sRGB"><feFlood flood-opacity="0" result="BackgroundImageFix" /><feColorMatrix result="hardAlpha" in="SourceAlpha" type="matrix" values="0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 2.36111 0 " /><feOffset dx="1.000000" dy="2.000000" in="hardAlpha" /><feGaussianBlur stdDeviation="0.666666687" /><feComposite k2="-1" k3="1" in2="hardAlpha" operator="out" /><feColorMatrix type="matrix" values="0 0 0 0 0.447059 0 0 0 0 0.266667 0 0 0 0 0.00392157 0 0 0 0.501961 0 " /><feBlend result="effect_dropShadow_1" in2="BackgroundImageFix" mode="normal" /><feBlend result="shape" in="SourceGraphic" in2="effect_dropShadow_1" mode="normal" /><feColorMatrix result="hardAlpha" in="SourceAlpha" type="matrix" values="0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 2.36111 0 " /><feOffset dx="0.000000" dy="0.000000" in="hardAlpha" /><feGaussianBlur stdDeviation="0.333333343" /><feComposite k2="-1" k3="1" in2="hardAlpha" operator="arithmetic" /><feColorMatrix type="matrix" values="0 0 0 0 1 0 0 0 0 1 0 0 0 0 1 0 0 0 1 0 " /><feBlend result="effect_innerShadow_2" in2="shape" mode="normal" /></filter></defs><rect width="10" height="10" filter="url(#filter_56)" /></svg>
)SVG";

static void ExpectDropShadowAndInnerShadow(const std::shared_ptr<ImageFilter>& filter) {
  ASSERT_TRUE(filter != nullptr);
  ASSERT_EQ(Types::Get(filter.get()), Types::ImageFilterType::Compose);
  TGFX_PRIVATE_ACCESS(
      auto compose = std::static_pointer_cast<ComposeImageFilter>(filter);
      ASSERT_TRUE(compose->filters.size() == 2);
      ASSERT_EQ(Types::Get(compose->filters[0].get()), Types::ImageFilterType::DropShadow);
      ASSERT_EQ(Types::Get(compose->filters[1].get()), Types::ImageFilterType::InnerShadow);
      auto dropShadow = std::static_pointer_cast<DropShadowImageFilter>(compose->filters[0]);
      auto dropBlur = std::static_pointer_cast<GaussianBlurImageFilter>(dropShadow->blurFilter);
      EXPECT_FLOAT_EQ(dropShadow->dx, 1.f); EXPECT_FLOAT_EQ(dropShadow->dy, 2.f);
      EXPECT_FLOAT_EQ(dropBlur->blurrinessX, 0.666666687f);
      EXPECT_FLOAT_EQ(dropShadow->color.red, 0.447059f);
      EXPECT_FLOAT_EQ(dropShadow->color.green, 0.266667f);
      EXPECT_FLOAT_EQ(dropShadow->color.blue, 0.00392157f);
      EXPECT_FLOAT_EQ(dropShadow->color.alpha, 0.501961f); EXPECT_FALSE(dropShadow->shadowOnly);
      auto innerShadow = std::static_pointer_cast<InnerShadowImageFilter>(compose->filters[1]);
      auto innerBlur = std::static_pointer_cast<GaussianBlurImageFilter>(innerShadow->blurFilter);
      EXPECT_FLOAT_EQ(innerShadow->dx, 0.f); EXPECT_FLOAT_EQ(innerShadow->dy, 0.f);
      EXPECT_FLOAT_EQ(innerBlur->blurrinessX, 0.333333343f);
      EXPECT_FLOAT_EQ(innerShadow->color.alpha, 1.f); EXPECT_FALSE(innerShadow->shadowOnly);)
}

// A chain carrying both a drop shadow and an inner shadow must be recognized as a Compose of
// the two, even when whitespace text nodes sit between the primitives.
TGFX_TEST(SVGRenderTest, ShadowFilterChainRecognition) {
  ExpectDropShadowAndInnerShadow(BuildImageFilterFromSVG(ShadowChainFormatted));
}

// Whitespace between primitives must not change the recognition result.
TGFX_TEST(SVGRenderTest, FilterChainFormattedVsCompact) {
  ExpectDropShadowAndInnerShadow(BuildImageFilterFromSVG(ShadowChainCompact));
}

// Reference ids that merely start with a reserved keyword must parse as named references
// instead of being dropped.
TGFX_TEST(SVGRenderTest, FeInputTypeReservedPrefix) {
  auto customId = SVGAttributeParser::parse<SVGFeInputType>("BackgroundImageFix");
  ASSERT_TRUE(customId.has_value());
  EXPECT_EQ(customId->type(), SVGFeInputType::Type::FilterPrimitiveReference);
  EXPECT_EQ(customId->id(), "BackgroundImageFix");

  auto keyword = SVGAttributeParser::parse<SVGFeInputType>("BackgroundImage");
  ASSERT_TRUE(keyword.has_value());
  EXPECT_EQ(keyword->type(), SVGFeInputType::Type::BackgroundImage);

  auto reference = SVGAttributeParser::parse<SVGFeInputType>("effect_dropShadow_1");
  ASSERT_TRUE(reference.has_value());
  EXPECT_EQ(reference->type(), SVGFeInputType::Type::FilterPrimitiveReference);
  EXPECT_EQ(reference->id(), "effect_dropShadow_1");
}

// A chain containing feFlood must build successfully instead of being discarded.
TGFX_TEST(SVGRenderTest, FeFloodChainBuildsFilter) {
  std::string svgString = R"SVG(
<svg width="100" height="100" xmlns="http://www.w3.org/2000/svg">
  <defs>
    <filter id="f" filterUnits="userSpaceOnUse">
      <feFlood flood-opacity="0" result="b"/>
      <feBlend mode="normal" in="SourceGraphic" in2="b" result="shape"/>
      <feGaussianBlur stdDeviation="5"/>
    </filter>
  </defs>
  <rect width="10" height="10" filter="url(#f)"/>
</svg>
)SVG";
  auto filter = BuildImageFilterFromSVG(svgString);
  EXPECT_TRUE(filter != nullptr);
}

// Renders a 10x10 svg and samples the column center at two rows.
static void RenderGradientAndSample(Context* context, const std::string& svgString,
                                    uint8_t* topPixel, uint8_t* bottomPixel) {
  auto data = Data::MakeWithCopy(svgString.c_str(), svgString.size());
  auto stream = Stream::MakeFromData(data);
  auto dom = SVGDOM::Make(*stream);
  auto surface = Surface::Make(context, 10, 10);
  auto canvas = surface->getCanvas();
  dom->render(canvas);
  auto bitmap = Bitmap(10, 10, false);
  auto* pixels = static_cast<uint8_t*>(bitmap.lockPixels());
  if (pixels != nullptr && surface->readPixels(bitmap.info(), pixels)) {
    memcpy(topPixel, pixels + bitmap.info().rowBytes() + 5 * 4, 4);
    memcpy(bottomPixel, pixels + 8 * bitmap.info().rowBytes() + 5 * 4, 4);
  }
  bitmap.unlockPixels();
}

// A rect filled with a vertical white-to-black linear gradient must show the first stop near
// the top and the last stop near the bottom, for both gradientUnits flavors.
TGFX_TEST(SVGRenderTest, LinearGradientUnits) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  std::string userSpaceSvg = R"SVG(
<svg width="10" height="10" xmlns="http://www.w3.org/2000/svg">
  <defs>
    <linearGradient id="g" x1="5" y1="0" x2="5" y2="10" gradientUnits="userSpaceOnUse">
      <stop stop-color="#FFFFFF"/>
      <stop offset="1" stop-color="#000000"/>
    </linearGradient>
  </defs>
  <rect width="10" height="10" fill="url(#g)"/>
</svg>
)SVG";
  std::string boundingBoxSvg = R"SVG(
<svg width="10" height="10" xmlns="http://www.w3.org/2000/svg">
  <defs>
    <linearGradient id="g" x1="0.5" y1="0" x2="0.5" y2="1">
      <stop stop-color="#FFFFFF"/>
      <stop offset="1" stop-color="#000000"/>
    </linearGradient>
  </defs>
  <rect width="10" height="10" fill="url(#g)"/>
</svg>
)SVG";

  for (const auto& svgString : {userSpaceSvg, boundingBoxSvg}) {
    uint8_t top[4] = {};
    uint8_t bottom[4] = {};
    RenderGradientAndSample(context, svgString, top, bottom);
    EXPECT_GT(top[0], 200);
    EXPECT_LT(bottom[0], 60);
  }
}

}  // namespace tgfx
