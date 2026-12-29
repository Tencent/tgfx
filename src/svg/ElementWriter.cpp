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

#include "ElementWriter.h"
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include "SVGExportContext.h"
#include "SVGUtils.h"
#include "core/codecs/jpeg/JpegCodec.h"
#include "core/codecs/png/PngCodec.h"
#include "core/filters/AlphaThresholdColorFilter.h"
#include "core/filters/BlendColorFilter.h"
#include "core/filters/ComposeColorFilter.h"
#include "core/filters/ComposeImageFilter.h"
#include "core/filters/GaussianBlurImageFilter.h"
#include "core/filters/LumaColorFilter.h"
#include "core/filters/ShaderMaskFilter.h"
#include "core/filters/TextureImageFilter.h"
#include "core/shaders/ColorFilterShader.h"
#include "core/shaders/PerlinNoiseShader.h"
#include "core/utils/ColorHelper.h"
#include "core/utils/ColorSpaceHelper.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "core/utils/ShaderUtils.h"
#include "core/utils/TextureGrainNoise.h"
#include "core/utils/Types.h"
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/GradientType.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Pixmap.h"
#include "tgfx/core/RRect.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/svg/SVGPathParser.h"

namespace tgfx {

namespace {

std::string FrequencyToString(float value) {
  auto result = FloatToString(value);
  std::istringstream roundedStream(result);
  roundedStream.imbue(std::locale::classic());
  float rounded = 0.0f;
  roundedStream >> rounded;
  // Four decimals can change low noise frequencies substantially, or round them to zero.
  if (roundedStream && (value == rounded || std::abs(value - rounded) <= std::abs(value) * 0.01f)) {
    return result;
  }
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::setprecision(std::numeric_limits<float>::max_digits10) << value;
  return out.str();
}

uint32_t ToSVGTextureSeed(uint32_t seed) {
  return TextureGrainSeed(seed);
}

void WriteTextureImageFilter(XMLWriter* writer, const TextureImageFilter* filter,
                             const Rect& sourceBounds, float userScale) {
  const auto& params = filter->getParams();
  auto totalScale = params.sourcePixelsPerLayerUnit * userScale;
  auto baseFrequencyX = params.frequencyX / totalScale;
  auto baseFrequencyY = params.frequencyY / totalScale;
  auto displacementScale = 2.0f * std::abs(params.radius) * totalScale;
  if (IsTextureGrainIdentity(params, sourceBounds) || !std::isfinite(totalScale) ||
      totalScale <= 0.0f || baseFrequencyX <= 0.0f || baseFrequencyY <= 0.0f ||
      !std::isfinite(baseFrequencyX) || !std::isfinite(baseFrequencyY) ||
      !std::isfinite(displacementScale)) {
    ElementWriter identityElement("feOffset", writer);
    identityElement.addAttribute("in", "SourceGraphic");
    identityElement.addAttribute("dx", 0);
    identityElement.addAttribute("dy", 0);
    return;
  }
  {
    ElementWriter turbulenceElement("feTurbulence", writer);
    turbulenceElement.addAttribute("type", "fractalNoise");
    turbulenceElement.addAttribute("baseFrequency", FrequencyToString(baseFrequencyX) + " " +
                                                        FrequencyToString(baseFrequencyY));
    turbulenceElement.addAttribute("numOctaves", TextureGrainOctaveCount);
    turbulenceElement.addAttribute("seed", std::to_string(ToSVGTextureSeed(params.seed)));
    turbulenceElement.addAttribute("result", "textureNoise");
  }
  {
    ElementWriter displacementElement("feDisplacementMap", writer);
    displacementElement.addAttribute("in", "SourceGraphic");
    displacementElement.addAttribute("in2", "textureNoise");
    displacementElement.addAttribute("scale", displacementScale);
    displacementElement.addAttribute("xChannelSelector", "R");
    displacementElement.addAttribute("yChannelSelector", "G");
    displacementElement.addAttribute("result", "textureDisplaced");
  }
  if (params.preserveInputAlpha) {
    ElementWriter clipElement("feComposite", writer);
    clipElement.addAttribute("in", "textureDisplaced");
    clipElement.addAttribute("in2", "SourceGraphic");
    clipElement.addAttribute("operator", "atop");
  }
}

}  // namespace

Resources::Resources(const Color& color) {
  colorValue = color;
  paintColor = ToSVGColor(color);
}

ElementWriter::ElementWriter(const std::string& name, XMLWriter* writer,
                             std::shared_ptr<ColorSpace> targetColorSpace,
                             std::shared_ptr<ColorSpace> assignColorSpace)
    : writer(writer), _targetColorSpace(std::move(targetColorSpace)),
      _assignColorSpace(std::move(assignColorSpace)) {
  writer->startElement(name);
}

ElementWriter::ElementWriter(const std::string& name, const std::unique_ptr<XMLWriter>& writer,
                             std::shared_ptr<ColorSpace> targetColorSpace,
                             std::shared_ptr<ColorSpace> assignColorSpace)
    : ElementWriter(name, writer.get(), std::move(targetColorSpace), std::move(assignColorSpace)) {
}

ElementWriter::ElementWriter(const std::string& name, const std::unique_ptr<XMLWriter>& writer,
                             ResourceStore* bucket, std::shared_ptr<ColorSpace> targetColorSpace,
                             std::shared_ptr<ColorSpace> assignColorSpace)
    : writer(writer.get()), resourceStore(bucket), _targetColorSpace(std::move(targetColorSpace)),
      _assignColorSpace(std::move(assignColorSpace)) {
  writer->startElement(name);
}

ElementWriter::ElementWriter(const std::string& name, Context* context,
                             SVGExportContext* svgContext, std::vector<PendingImage>* pendings,
                             XMLWriter* writer, ResourceStore* bucket, bool disableWarning,
                             const Matrix& matrix, const Brush& brush, const Stroke* stroke,
                             std::shared_ptr<ColorSpace> targetColorSpace,
                             std::shared_ptr<ColorSpace> assignColorSpace,
                             const std::optional<Rect>& bounds)
    : writer(writer), resourceStore(bucket), disableWarning(disableWarning),
      _targetColorSpace(std::move(targetColorSpace)),
      _assignColorSpace(std::move(assignColorSpace)) {
  generateWriteColorSpaceString();
  Resources resource =
      addResources(brush, context, svgContext, pendings, matrix.getMaxScale(), bounds);

  writer->startElement(name);

  addFillAndStroke(brush, stroke, resource);

  if (!matrix.isIdentity()) {
    addAttribute("transform", ToSVGTransform(matrix));
  }
}

ElementWriter::~ElementWriter() {
  writer->endElement();
  resourceStore = nullptr;
}

void ElementWriter::reportUnsupportedElement(const char* message) const {
  if (!disableWarning) {
    LOGE("[SVG exporting]:%s", message);
  }
}

bool ElementWriter::writeColorCSSStyleAttribute(const std::string& attributeName, Color color,
                                                std::string* retString) {
  if (_writeColorSpaceString.empty()) {
    return false;
  }
  *retString += attributeName + ":" + ToSVGColor(color) + ";" + attributeName + ":color(" +
                _writeColorSpaceString + " " + FloatToString(color.red) + " " +
                FloatToString(color.green) + " " + FloatToString(color.blue) + ");";
  return true;
}

void ElementWriter::generateWriteColorSpaceString() {
  static std::shared_ptr<ColorSpace> srgb = ColorSpace::SRGB();
  static std::shared_ptr<ColorSpace> displayP3 = ColorSpace::DisplayP3();
  static std::shared_ptr<ColorSpace> a98rgb =
      ColorSpace::MakeRGB(NamedTransferFunction::A98RGB, NamedGamut::AdobeRGB);
  static std::shared_ptr<ColorSpace> rec2020 =
      ColorSpace::MakeRGB(NamedTransferFunction::Rec2020, NamedGamut::Rec2020);
  ColorMatrix33 matrix{};
  NamedPrimaries::ProPhotoRGB.toXYZD50(&matrix);
  static std::shared_ptr<ColorSpace> prophoto =
      ColorSpace::MakeRGB(NamedTransferFunction::ProPhotoRGB, matrix);
  auto tempColorSpace = _assignColorSpace ? _assignColorSpace : _targetColorSpace;
  if (ColorSpace::Equals(tempColorSpace.get(), displayP3.get())) {
    _writeColorSpaceString = "display-p3";
  } else if (ColorSpace::Equals(tempColorSpace.get(), a98rgb.get())) {
    _writeColorSpaceString = "a98-rgb";
  } else if (ColorSpace::Equals(tempColorSpace.get(), rec2020.get())) {
    _writeColorSpaceString = "rec2020";
  } else {
    _writeColorSpaceString = std::string{};
  }
}

void ElementWriter::addFillAndStroke(const Brush& brush, const Stroke* stroke,
                                     const Resources& resources) {
  if (!stroke) {  //fill draw
    static const std::string defaultFill = "black";
    if (resources.paintColor != defaultFill) {
      addAttribute("fill", resources.paintColor);
    }
    if (!brush.isOpaque()) {
      addAttribute("fill-opacity", brush.color.alpha);
    }
  } else {  //stroke draw
    addAttribute("fill", "none");

    addAttribute("stroke", resources.paintColor);

    float strokeWidth = stroke->width;
    if (strokeWidth == 0) {
      // Hairline stroke
      strokeWidth = 1;
      addAttribute("vector-effect", "non-scaling-stroke");
    }
    addAttribute("stroke-width", strokeWidth);

    auto cap = ToSVGCap(stroke->cap);
    if (!cap.empty()) {
      addAttribute("stroke-linecap", cap);
    }

    auto join = ToSVGJoin(stroke->join);
    if (!join.empty()) {
      addAttribute("stroke-linejoin", join);
    }

    if (stroke->join == LineJoin::Miter && !FloatNearlyEqual(stroke->miterLimit, 4.f)) {
      addAttribute("stroke-miterlimit", stroke->miterLimit);
    }

    if (!brush.isOpaque()) {
      addAttribute("stroke-opacity", brush.color.alpha);
    }
  }
  std::string cssStyle;
  if (resources.paintColor.find("url") == std::string::npos) {
    writeColorCSSStyleAttribute(stroke ? "stroke" : "fill", resources.colorValue, &cssStyle);
  }

  if (brush.blendMode != BlendMode::SrcOver) {
    auto blendModeString = ToSVGBlendMode(brush.blendMode);
    if (!blendModeString.empty()) {
      blendModeString = "mix-blend-mode:" + blendModeString;
      cssStyle += blendModeString + ";";
    } else {
      reportUnsupportedElement("Unsupported blend mode");
    }
  }
  if (!cssStyle.empty()) {
    addAttribute("style", cssStyle);
  }

  if (!resources.filter.empty()) {
    addAttribute("filter", resources.filter);
  }

  if (!resources.mask.empty()) {
    addAttribute("mask", resources.mask);
  }
}

void ElementWriter::addAttribute(const std::string& name, const std::string& val) {
  writer->addAttribute(name, val);
}

void ElementWriter::addAttribute(const std::string& name, int32_t val) {
  writer->addS32Attribute(name, val);
}

void ElementWriter::addAttribute(const std::string& name, float val) {
  writer->addScalarAttribute(name, val);
}

void ElementWriter::addText(const std::string& text) {
  writer->addText(text);
}

void ElementWriter::addFontAttributes(const Font& font) {
  addAttribute("font-size", font.getSize());

  auto typeface = font.getTypeface();
  if (typeface == nullptr) {
    return;
  }
  auto familyName = typeface->fontFamily();
  if (!familyName.empty()) {
    addAttribute("font-family", familyName);
  }

  if (font.isFauxItalic()) {
    addAttribute("font-style", "italic");
  }
  if (font.isFauxBold()) {
    addAttribute("font-weight", "bold");
  }
}

void ElementWriter::addRectAttributes(const Rect& rect) {
  // x, y default to 0
  if (rect.x() != 0) {
    addAttribute("x", rect.x());
  }
  if (rect.y() != 0) {
    addAttribute("y", rect.y());
  }

  addAttribute("width", rect.width());
  addAttribute("height", rect.height());
}

void ElementWriter::addRoundRectAttributes(const RRect& roundRect) {
  // SVG <rect> only supports uniform rx/ry; complex RRects must be emitted as <path>.
  DEBUG_ASSERT(!roundRect.isComplex());
  addRectAttributes(roundRect.rect());
  if (FloatNearlyZero(roundRect.radii()[0].x) && FloatNearlyZero(roundRect.radii()[0].y)) {
    return;
  }
  addAttribute("rx", roundRect.radii()[0].x);
  addAttribute("ry", roundRect.radii()[0].y);
}

void ElementWriter::addCircleAttributes(const Rect& bound) {
  addAttribute("cx", bound.centerX());
  addAttribute("cy", bound.centerY());
  addAttribute("r", bound.width() * 0.5f);
}

void ElementWriter::addEllipseAttributes(const Rect& bound) {
  addAttribute("cx", bound.centerX());
  addAttribute("cy", bound.centerY());
  addAttribute("rx", bound.width() * 0.5f);
  addAttribute("ry", bound.height() * 0.5f);
}

void ElementWriter::addPathAttributes(const Path& path, SVGPathParser::PathEncoding encoding) {
  addAttribute("d", SVGPathParser::ToSVGString(path, encoding));
}

Resources ElementWriter::addColorFilterResource(const std::shared_ptr<ColorFilter>& colorFilter) {
  Resources resources;
  if (!colorFilter) {
    return resources;
  }
  auto type = Types::Get(colorFilter.get());
  if (type == Types::ColorFilterType::Blend || type == Types::ColorFilterType::Matrix ||
      type == Types::ColorFilterType::Compose || type == Types::ColorFilterType::Luma ||
      type == Types::ColorFilterType::AlphaThreshold ||
      type == Types::ColorFilterType::BlendFilters) {
    std::string filterID = resourceStore->addFilter();
    {
      ElementWriter filterElement("filter", writer);
      filterElement.addAttribute("id", filterID);
      filterElement.addAttribute("color-interpolation-filters", "sRGB");
      filterElement.addAttribute("x", "0%");
      filterElement.addAttribute("y", "0%");
      filterElement.addAttribute("width", "100%");
      filterElement.addAttribute("height", "100%");
      addColorFilterPrimitives(colorFilter);
    }
    resources.filter = "url(#" + filterID + ")";
  }
  return resources;
}

Resources ElementWriter::addMaskResource(const std::shared_ptr<MaskFilter>& maskFilter,
                                         Context* context, SVGExportContext* svgContext,
                                         std::vector<PendingImage>* pendings, const Matrix& matrix,
                                         const Rect& bounds) {
  Resources resources;
  addMaskResources(maskFilter, &resources, context, svgContext, pendings, matrix, bounds);
  return resources;
}

bool ElementWriter::writeFilterPrimitives(const std::shared_ptr<ImageFilter>& imageFilter,
                                          ElementWriter& filterElement,
                                          const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                          const std::optional<Rect>& bound, Context* context,
                                          bool preserveSoftAlpha,
                                          std::vector<PendingImage>* pendings,
                                          float textureUserScale) {
  auto type = Types::Get(imageFilter.get());
  switch (type) {
    case Types::ImageFilterType::Blur: {
      const auto blurFilter = static_cast<const GaussianBlurImageFilter*>(imageFilter.get());
      callbackBlurImageFilter(blurFilter, exportWriter, filterElement);
      addBlurImageFilter(blurFilter);
      break;
    }
    case Types::ImageFilterType::DropShadow: {
      const auto dropShadowFilter = static_cast<const DropShadowImageFilter*>(imageFilter.get());
      callbackDropShadowImageFilter(dropShadowFilter, exportWriter, filterElement);
      addDropShadowImageFilter(dropShadowFilter, "", preserveSoftAlpha);
      break;
    }
    case Types::ImageFilterType::InnerShadow: {
      const auto innerShadowFilter = static_cast<const InnerShadowImageFilter*>(imageFilter.get());
      callbackInnerShadowImageFilter(innerShadowFilter, exportWriter, filterElement);
      addInnerShadowImageFilter(innerShadowFilter, "", preserveSoftAlpha);
      break;
    }
    case Types::ImageFilterType::Color: {
      const auto colorFilter = static_cast<const ColorImageFilter*>(imageFilter.get());
      addColorImageFilter(colorFilter);
      break;
    }
    case Types::ImageFilterType::Texture: {
      const auto textureFilter = static_cast<const TextureImageFilter*>(imageFilter.get());
      callbackTextureImageFilter(textureFilter, exportWriter, filterElement);
      WriteTextureImageFilter(writer, textureFilter, bound.value_or(Rect::MakeEmpty()),
                              textureUserScale);
      break;
    }
    case Types::ImageFilterType::Blend: {
      const auto blendFilter = static_cast<const BlendImageFilter*>(imageFilter.get());
      addBlendImageFilter(blendFilter, "", bound ? &*bound : nullptr, context, pendings);
      break;
    }
    default:
      reportUnsupportedElement("Unsupported image filter");
      return false;
  }
  return true;
}

std::string ElementWriter::emitFilterElement(const std::shared_ptr<ImageFilter>& imageFilter,
                                             const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                             Context* context, bool preserveSoftAlpha,
                                             const std::optional<Rect>& bound,
                                             std::vector<PendingImage>* pendings,
                                             float textureUserScale) {
  std::string filterID = resourceStore->addFilter();
  ElementWriter filterElement("filter", writer);
  filterElement.addAttribute("id", filterID);
  filterElement.addAttribute("color-interpolation-filters", "sRGB");
  if (bound.has_value()) {
    // InnerShadow needs extra space for the shadow offset since filterBounds() does not expand.
    float extraWidth = 0;
    float extraHeight = 0;
    if (Types::Get(imageFilter.get()) == Types::ImageFilterType::InnerShadow) {
      const auto innerShadowFilter = static_cast<const InnerShadowImageFilter*>(imageFilter.get());
      extraWidth = innerShadowFilter->dx;
      extraHeight = innerShadowFilter->dy;
    }
    filterElement.addAttribute("x", bound->x());
    filterElement.addAttribute("y", bound->y());
    filterElement.addAttribute("width", bound->width() + extraWidth);
    filterElement.addAttribute("height", bound->height() + extraHeight);
    filterElement.addAttribute("filterUnits", "userSpaceOnUse");
  }
  if (!writeFilterPrimitives(imageFilter, filterElement, exportWriter, bound, context,
                             preserveSoftAlpha, pendings, textureUserScale)) {
    return "";
  }
  return filterID;
}

// Returns the blurriness along the user space axes after mapping the source-space blur through
// the linear part of matrix. SVG cannot express the orientation of a blur that is not aligned
// with the user space axes, so only the spread along each axis is kept.
static Point MapFilterBlurriness(const Matrix& matrix, float blurrinessX, float blurrinessY) {
  return {std::hypot(matrix.getScaleX() * blurrinessX, matrix.getSkewX() * blurrinessY),
          std::hypot(matrix.getSkewY() * blurrinessX, matrix.getScaleY() * blurrinessY)};
}

static Point MapShadowFilterBlurriness(const Matrix& matrix,
                                       const std::shared_ptr<ImageFilter>& blurFilter) {
  if (blurFilter == nullptr || Types::Get(blurFilter.get()) != Types::ImageFilterType::Blur) {
    return {};
  }
  const auto gaussianFilter = static_cast<const GaussianBlurImageFilter*>(blurFilter.get());
  return MapFilterBlurriness(matrix, gaussianFilter->blurrinessX, gaussianFilter->blurrinessY);
}

static Point MapFilterOffset(const Matrix& matrix, float dx, float dy) {
  return {matrix.getScaleX() * dx + matrix.getSkewX() * dy,
          matrix.getSkewY() * dx + matrix.getScaleY() * dy};
}

// Returns the filter with its blurriness and offset mapped into the user space of the filtered
// element, since the <g> referencing the filter carries no transform.
static std::shared_ptr<ImageFilter> MapFilterToUserSpace(const std::shared_ptr<ImageFilter>& filter,
                                                         const Matrix& matrix) {
  if (matrix.isTranslate()) {
    return filter;
  }

  switch (Types::Get(filter.get())) {
    case Types::ImageFilterType::Blur: {
      const auto blurFilter = static_cast<const GaussianBlurImageFilter*>(filter.get());
      auto blurriness =
          MapFilterBlurriness(matrix, blurFilter->blurrinessX, blurFilter->blurrinessY);
      return std::make_shared<GaussianBlurImageFilter>(blurriness.x, blurriness.y,
                                                       blurFilter->tileMode);
    }
    case Types::ImageFilterType::DropShadow: {
      const auto shadowFilter = static_cast<const DropShadowImageFilter*>(filter.get());
      auto blurriness = MapShadowFilterBlurriness(matrix, shadowFilter->blurFilter);
      auto offset = MapFilterOffset(matrix, shadowFilter->dx, shadowFilter->dy);
      return std::make_shared<DropShadowImageFilter>(offset.x, offset.y, blurriness.x, blurriness.y,
                                                     shadowFilter->color, shadowFilter->shadowOnly);
    }
    case Types::ImageFilterType::InnerShadow: {
      const auto shadowFilter = static_cast<const InnerShadowImageFilter*>(filter.get());
      auto blurriness = MapShadowFilterBlurriness(matrix, shadowFilter->blurFilter);
      auto offset = MapFilterOffset(matrix, shadowFilter->dx, shadowFilter->dy);
      return std::make_shared<InnerShadowImageFilter>(offset.x, offset.y, blurriness.x,
                                                      blurriness.y, shadowFilter->color,
                                                      shadowFilter->shadowOnly);
    }
    default:
      return filter;
  }
}

std::string ElementWriter::addImageFilter(const std::shared_ptr<ImageFilter>& imageFilter,
                                          const Rect& bound, const Matrix& matrix,
                                          const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                          Context* context, std::vector<PendingImage>* pendings) {
  auto filteredBound = matrix.mapRect(imageFilter->filterBounds(bound));
  auto userSpaceFilter = MapFilterToUserSpace(imageFilter, matrix);
  auto textureUserScale =
      IsUniformPositiveScaleTranslate(matrix) ? GetUniformPositiveScale(matrix) : 1.0f;
  return emitFilterElement(userSpaceFilter, exportWriter, context, false, filteredBound, pendings,
                           textureUserScale);
}

std::vector<std::string> ElementWriter::addImageFilterChain(
    const std::shared_ptr<ImageFilter>& imageFilter, const Rect& bound, const Matrix& matrix,
    const std::shared_ptr<SVGCustomWriter>& exportWriter, Context* context,
    std::vector<PendingImage>* pendings) {
  if (!imageFilter) {
    return {};
  }
  auto type = Types::Get(imageFilter.get());
  if (type == Types::ImageFilterType::Compose) {
    const auto composeFilter = static_cast<const ComposeImageFilter*>(imageFilter.get());
    // GPU pipeline: each sub-filter receives the previous sub-filter's full output as its source.
    // In SVG, nested <g filter="..."> achieves exactly this: each layer's SourceGraphic/SourceAlpha
    // is the output of the inner layer's filter. This matches the GPU's serial FilterImage chain.
    auto composeBound = matrix.mapRect(imageFilter->filterBounds(bound));
    auto textureUserScale =
        IsUniformPositiveScaleTranslate(matrix) ? GetUniformPositiveScale(matrix) : 1.0f;
    std::vector<std::string> filterIDs;
    for (const auto& filterItem : composeFilter->filters) {
      auto userSpaceFilter = MapFilterToUserSpace(filterItem, matrix);
      filterIDs.push_back(emitFilterElement(userSpaceFilter, exportWriter, context, true,
                                            composeBound, pendings, textureUserScale));
    }
    return filterIDs;
  }
  auto id = addImageFilter(imageFilter, bound, matrix, exportWriter, context, pendings);
  if (!id.empty()) {
    return {id};
  }
  return {};
}

void ElementWriter::callbackBlurImageFilter(const GaussianBlurImageFilter* filter,
                                            const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                            ElementWriter& filterElement) {
  if (!exportWriter) {
    return;
  }
  auto attribute = exportWriter->writeBlurImageFilter(filter->blurrinessX, filter->blurrinessY,
                                                      filter->tileMode);
  if (!attribute.name.empty() && !attribute.value.empty()) {
    filterElement.addAttribute(attribute.name, attribute.value);
  }
}

void ElementWriter::callbackDropShadowImageFilter(
    const DropShadowImageFilter* filter, const std::shared_ptr<SVGCustomWriter>& exportWriter,
    ElementWriter& filterElement) {
  if (!exportWriter) {
    return;
  }
  float blurrinessX = 0.f;
  float blurrinessY = 0.f;
  if (filter->blurFilter) {
    if (Types::Get(filter->blurFilter.get()) == Types::ImageFilterType::Blur) {
      const auto blurFilter = static_cast<const GaussianBlurImageFilter*>(filter->blurFilter.get());
      blurrinessX = blurFilter->blurrinessX;
      blurrinessY = blurFilter->blurrinessY;
    }
  }
  auto attribute = exportWriter->writeDropShadowImageFilter(
      filter->dx, filter->dy, blurrinessX, blurrinessY, filter->color, filter->shadowOnly);
  if (!attribute.name.empty() && !attribute.value.empty()) {
    filterElement.addAttribute(attribute.name, attribute.value);
  }
}

void ElementWriter::callbackInnerShadowImageFilter(
    const InnerShadowImageFilter* filter, const std::shared_ptr<SVGCustomWriter>& exportWriter,
    ElementWriter& filterElement) {
  if (!exportWriter) {
    return;
  }
  float blurrinessX = 0.f;
  float blurrinessY = 0.f;
  if (filter->blurFilter) {
    if (Types::Get(filter->blurFilter.get()) == Types::ImageFilterType::Blur) {
      const auto blurFilter = static_cast<const GaussianBlurImageFilter*>(filter->blurFilter.get());
      blurrinessX = blurFilter->blurrinessX;
      blurrinessY = blurFilter->blurrinessY;
    }
  }
  auto attribute = exportWriter->writeInnerShadowImageFilter(
      filter->dx, filter->dy, blurrinessX, blurrinessY, filter->color, filter->shadowOnly);
  if (!attribute.name.empty() && !attribute.value.empty()) {
    filterElement.addAttribute(attribute.name, attribute.value);
  }
}

void ElementWriter::callbackTextureImageFilter(const TextureImageFilter* filter,
                                               const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                               ElementWriter& filterElement) {
  if (!exportWriter) {
    return;
  }
  const auto& params = filter->getParams();
  if (params.frequencyX <= 0.0f || params.frequencyY <= 0.0f) {
    return;
  }
  auto attribute =
      exportWriter->writeTextureImageFilter(1.0f / params.frequencyX, 1.0f / params.frequencyY,
                                            params.radius, params.seed, params.preserveInputAlpha);
  if (!attribute.name.empty() && !attribute.value.empty()) {
    filterElement.addAttribute(attribute.name, attribute.value);
  }
}

void ElementWriter::addBlurImageFilter(const GaussianBlurImageFilter* filter,
                                       const std::string& inputResult) {
  ElementWriter blurElement("feGaussianBlur", writer);
  if (!inputResult.empty()) {
    blurElement.addAttribute("in", inputResult);
  }
  if (FloatNearlyEqual(filter->blurrinessX, filter->blurrinessY)) {
    blurElement.addAttribute("stdDeviation", filter->blurrinessX);
  } else {
    blurElement.addAttribute("stdDeviation", FloatToString(filter->blurrinessX) + " " +
                                                 FloatToString(filter->blurrinessY));
  }
  blurElement.addAttribute("result", "blur");
}

void ElementWriter::addHardAlphaElement() {
  ElementWriter colorMatrixElement("feColorMatrix", writer);
  colorMatrixElement.addAttribute("in", "SourceAlpha");
  colorMatrixElement.addAttribute("type", "matrix");
  colorMatrixElement.addAttribute("values", "0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 127 0");
  colorMatrixElement.addAttribute("result", "hardAlpha");
}

void ElementWriter::addSoftAlphaElement() {
  ElementWriter colorMatrixElement("feColorMatrix", writer);
  colorMatrixElement.addAttribute("in", "SourceAlpha");
  colorMatrixElement.addAttribute("type", "matrix");
  // Match the GPU pipeline: preserve the source's soft alpha instead of hardening blurred edges.
  colorMatrixElement.addAttribute("values", "0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 1 0");
  colorMatrixElement.addAttribute("result", "softAlpha");
}

void ElementWriter::addDropShadowImageFilter(const DropShadowImageFilter* filter,
                                             const std::string& inputResult,
                                             bool preserveSoftAlpha) {
  const auto alphaResult = preserveSoftAlpha ? "softAlpha" : "hardAlpha";
  if (preserveSoftAlpha) {
    addSoftAlphaElement();
  } else {
    addHardAlphaElement();
  }
  {
    ElementWriter offsetElement("feOffset", writer);
    offsetElement.addAttribute("dx", filter->dx);
    offsetElement.addAttribute("dy", filter->dy);
  }
  {
    ElementWriter blurElement("feGaussianBlur", writer);
    float blurX = 0.f;
    float blurY = 0.f;
    if (filter->blurFilter &&
        Types::Get(filter->blurFilter.get()) == Types::ImageFilterType::Blur) {
      const auto blurFilter = static_cast<const GaussianBlurImageFilter*>(filter->blurFilter.get());
      blurX = blurFilter->blurrinessX;
      blurY = blurFilter->blurrinessY;
    }
    if (FloatNearlyEqual(blurX, blurY)) {
      blurElement.addAttribute("stdDeviation", blurX);
    } else {
      blurElement.addAttribute("stdDeviation", FloatToString(blurX) + " " + FloatToString(blurY));
    }
  }
  if (!filter->shadowOnly) {
    ElementWriter compositeElement("feComposite", writer);
    compositeElement.addAttribute("in2", alphaResult);
    compositeElement.addAttribute("operator", "out");
  }
  {
    ElementWriter colorMatrixElement("feColorMatrix", writer);
    colorMatrixElement.addAttribute("type", "matrix");
    auto color = filter->color;
    color = ConvertColorSpace(color, _targetColorSpace);
    colorMatrixElement.addAttribute("values", "0 0 0 0 " + FloatToString(color.red) + " 0 0 0 0 " +
                                                  FloatToString(color.green) + " 0 0 0 0 " +
                                                  FloatToString(color.blue) + " 0 0 0 " +
                                                  FloatToString(color.alpha) + " 0");
    colorMatrixElement.addAttribute("result", "shadow");
  }
  if (!filter->shadowOnly) {
    auto sourceRef = inputResult.empty() ? "SourceGraphic" : inputResult;
    ElementWriter blendElement("feBlend", writer);
    blendElement.addAttribute("mode", "normal");
    blendElement.addAttribute("in", sourceRef);
    blendElement.addAttribute("in2", "shadow");
  }
}
void ElementWriter::addInnerShadowImageFilter(const InnerShadowImageFilter* filter,
                                              const std::string& inputResult,
                                              bool preserveSoftAlpha) {
  if (!filter->blurFilter) {
    return;
  }
  const auto alphaResult = preserveSoftAlpha ? "softAlpha" : "hardAlpha";
  if (preserveSoftAlpha) {
    addSoftAlphaElement();
  } else {
    addHardAlphaElement();
  }
  auto sourceRef = inputResult.empty() ? std::string("SourceGraphic") : inputResult;
  if (!filter->shadowOnly) {
    {
      ElementWriter floodElement("feFlood", writer);
      floodElement.addAttribute("flood-opacity", "0");
      floodElement.addAttribute("result", "BackgroundImageFix");
    }
    {
      ElementWriter blendElement("feBlend", writer);
      blendElement.addAttribute("mode", "normal");
      blendElement.addAttribute("in", sourceRef);
      blendElement.addAttribute("in2", "BackgroundImageFix");
      blendElement.addAttribute("result", "shape");
    }
  }
  {
    ElementWriter offsetElement("feOffset", writer);
    offsetElement.addAttribute("in", alphaResult);
    offsetElement.addAttribute("dx", filter->dx);
    offsetElement.addAttribute("dy", filter->dy);
    offsetElement.addAttribute("result", "offsetAlpha");
  }
  {
    ElementWriter blurElement("feGaussianBlur", writer);
    blurElement.addAttribute("in", "offsetAlpha");
    if (Types::Get(filter->blurFilter.get()) == Types::ImageFilterType::Blur) {
      auto blurFilter = static_cast<const GaussianBlurImageFilter*>(filter->blurFilter.get());
      if (FloatNearlyEqual(blurFilter->blurrinessX, blurFilter->blurrinessY)) {
        blurElement.addAttribute("stdDeviation", blurFilter->blurrinessX);
      } else {
        blurElement.addAttribute("stdDeviation", FloatToString(blurFilter->blurrinessX) + " " +
                                                     FloatToString(blurFilter->blurrinessY));
      }
    }
    blurElement.addAttribute("result", "blurredAlpha");
  }
  if (!preserveSoftAlpha) {
    {
      ElementWriter compositeElement("feComposite", writer);
      compositeElement.addAttribute("in2", alphaResult);
      compositeElement.addAttribute("operator", "arithmetic");
      compositeElement.addAttribute("k2", "-1");
      compositeElement.addAttribute("k3", "1");
    }
    {
      ElementWriter colorMatrixElement("feColorMatrix", writer);
      colorMatrixElement.addAttribute("type", "matrix");
      auto color = ConvertColorSpace(filter->color, _targetColorSpace);
      colorMatrixElement.addAttribute("values", "0 0 0 0 " + FloatToString(color.red) +
                                                    " 0 0 0 0 " + FloatToString(color.green) +
                                                    " 0 0 0 0 " + FloatToString(color.blue) +
                                                    " 0 0 0 " + FloatToString(color.alpha) + " 0");
    }
    if (!filter->shadowOnly) {
      ElementWriter blendElement("feBlend", writer);
      blendElement.addAttribute("mode", "normal");
      blendElement.addAttribute("in2", "shape");
    }
    return;
  }

  auto color = ConvertColorSpace(filter->color, _targetColorSpace);
  {
    ElementWriter floodElement("feFlood", writer);
    floodElement.addAttribute("flood-color", ToSVGColor(color));
    floodElement.addAttribute("flood-opacity", color.alpha);
    floodElement.addAttribute("result", "shadowColor");
    std::string cssStyle;
    if (writeColorCSSStyleAttribute("flood-color", color, &cssStyle)) {
      floodElement.addAttribute("style", cssStyle);
    }
  }
  {
    // Match InnerShadowImageFilter::getShadowFragmentProcessor():
    // colorShadow = SrcOut(shadowColor, blurredAlpha).
    ElementWriter compositeElement("feComposite", writer);
    compositeElement.addAttribute("in", "shadowColor");
    compositeElement.addAttribute("in2", "blurredAlpha");
    compositeElement.addAttribute("operator", "out");
    compositeElement.addAttribute("result", "colorShadow");
  }
  if (filter->shadowOnly) {
    ElementWriter compositeElement("feComposite", writer);
    compositeElement.addAttribute("in", "colorShadow");
    compositeElement.addAttribute("in2", "shape");
    compositeElement.addAttribute("operator", "in");
    return;
  }
  {
    // Match InnerShadowImageFilter::asFragmentProcessor():
    // result = SrcATop(colorShadow, source).
    ElementWriter shadowInsideElement("feComposite", writer);
    shadowInsideElement.addAttribute("in", "colorShadow");
    shadowInsideElement.addAttribute("in2", "shape");
    shadowInsideElement.addAttribute("operator", "in");
    shadowInsideElement.addAttribute("result", "shadowInside");
  }
  {
    ElementWriter shapeOutsideElement("feComposite", writer);
    shapeOutsideElement.addAttribute("in", "shape");
    shapeOutsideElement.addAttribute("in2", "colorShadow");
    shapeOutsideElement.addAttribute("operator", "out");
    shapeOutsideElement.addAttribute("result", "shapeOutsideShadow");
  }
  {
    ElementWriter mergeElement("feMerge", writer);
    mergeElement.addAttribute("result", "innerShadowResult");
    {
      ElementWriter mergeNode("feMergeNode", writer);
      mergeNode.addAttribute("in", "shapeOutsideShadow");
    }
    {
      ElementWriter mergeNode("feMergeNode", writer);
      mergeNode.addAttribute("in", "shadowInside");
    }
  }
}

void ElementWriter::addColorImageFilter(const ColorImageFilter* filter,
                                        const std::string& inputResult) {
  if (!filter->filter) {
    return;
  }
  if (!addColorFilterPrimitives(filter->filter, inputResult)) {
    reportUnsupportedElement("Unsupported color filter in ColorImageFilter");
  }
}

std::string ElementWriter::emitShaderAsPrimitive(const Shader* shader, const Matrix& shaderMatrix,
                                                 const Rect* filterBounds, Context* context,
                                                 std::vector<PendingImage>* pendings) {
  auto resultName = resourceStore->addFilterResult();
  switch (Types::Get(shader)) {
    case Types::ShaderType::Color: {
      const auto colorShader = static_cast<const ColorShader*>(shader);
      Color color;
      if (!colorShader->asColor(&color)) {
        return "";
      }
      color = ConvertColorSpace(color, _targetColorSpace);
      ElementWriter floodElement("feFlood", writer);
      floodElement.addAttribute("flood-color", ToSVGColor(color));
      if (!color.isOpaque()) {
        floodElement.addAttribute("flood-opacity", color.alpha);
      }
      floodElement.addAttribute("result", resultName);
      std::string cssStyle;
      if (writeColorCSSStyleAttribute("flood-color", color, &cssStyle)) {
        floodElement.addAttribute("style", cssStyle);
      }
      return resultName;
    }
    case Types::ShaderType::PerlinNoise: {
      addPerlinNoisePrimitives(shader, resultName);
      return resultName;
    }
    case Types::ShaderType::Gradient: {
      auto gradientShader = static_cast<const GradientShader*>(shader);
      GradientInfo info;
      GradientType gradientType = gradientShader->asGradient(&info);
      std::string svgFragment = "<svg xmlns='http://www.w3.org/2000/svg'";
      if (filterBounds) {
        svgFragment += " width='" + FloatToString(filterBounds->width()) + "'";
        svgFragment += " height='" + FloatToString(filterBounds->height()) + "'";
        svgFragment += " viewBox='" + FloatToString(filterBounds->x()) + " " +
                       FloatToString(filterBounds->y()) + " " +
                       FloatToString(filterBounds->width()) + " " +
                       FloatToString(filterBounds->height()) + "'";
      }
      svgFragment += ">";
      // Shader gradient coordinates are in local space (relative to the shape's top-left).
      // Offset them by filterBounds origin to convert to the viewBox coordinate system.
      float offsetX = filterBounds ? filterBounds->x() : 0;
      float offsetY = filterBounds ? filterBounds->y() : 0;
      if (gradientType == GradientType::Linear) {
        svgFragment += "<defs><linearGradient id='g' gradientUnits='userSpaceOnUse'";
        svgFragment += " x1='" + FloatToString(info.points[0].x + offsetX) + "'";
        svgFragment += " y1='" + FloatToString(info.points[0].y + offsetY) + "'";
        svgFragment += " x2='" + FloatToString(info.points[1].x + offsetX) + "'";
        svgFragment += " y2='" + FloatToString(info.points[1].y + offsetY) + "'>";
      } else if (gradientType == GradientType::Radial) {
        svgFragment += "<defs><radialGradient id='g' gradientUnits='userSpaceOnUse'";
        svgFragment += " cx='" + FloatToString(info.points[0].x + offsetX) + "'";
        svgFragment += " cy='" + FloatToString(info.points[0].y + offsetY) + "'";
        svgFragment += " r='" + FloatToString(info.radiuses[0]) + "'>";
      } else {
        reportUnsupportedElement("Unsupported gradient type in emitShaderAsPrimitive");
        return "";
      }
      for (size_t i = 0; i < info.colors.size(); ++i) {
        auto color = ConvertColorSpace(info.colors[i], _targetColorSpace);
        svgFragment += "<stop offset='" + FloatToString(info.positions[i]) + "'";
        svgFragment += " stop-color='" + ToSVGColor(color) + "'";
        if (!color.isOpaque()) {
          svgFragment += " stop-opacity='" + FloatToString(color.alpha) + "'";
        }
        svgFragment += "/>";
      }
      if (gradientType == GradientType::Linear) {
        svgFragment += "</linearGradient></defs>";
      } else {
        svgFragment += "</radialGradient></defs>";
      }
      svgFragment += "<rect fill='url(#g)'";
      if (filterBounds) {
        svgFragment += " x='" + FloatToString(filterBounds->x()) + "'";
        svgFragment += " y='" + FloatToString(filterBounds->y()) + "'";
        svgFragment += " width='" + FloatToString(filterBounds->width()) + "'";
        svgFragment += " height='" + FloatToString(filterBounds->height()) + "'";
      }
      svgFragment += "/></svg>";
      auto svgData = reinterpret_cast<const unsigned char*>(svgFragment.data());
      auto svgLength = svgFragment.size();
      auto base64Length = ((svgLength + 2) / 3) * 4;
      std::string base64String(base64Length, '\0');
      Base64Encode(svgData, svgLength, base64String.data());
      ElementWriter feImageElement("feImage", writer);
      feImageElement.addAttribute("xlink:href", "data:image/svg+xml;base64," + base64String);
      if (filterBounds) {
        feImageElement.addAttribute("x", filterBounds->x());
        feImageElement.addAttribute("y", filterBounds->y());
        feImageElement.addAttribute("width", filterBounds->width());
        feImageElement.addAttribute("height", filterBounds->height());
      }
      feImageElement.addAttribute("result", resultName);
      return resultName;
    }
    case Types::ShaderType::Image: {
      const auto imageShader = static_cast<const ImageShader*>(shader);
      auto dataUri = SVGExportContext::EncodeImageToDataUri(imageShader->image, context, pendings);
      if (!dataUri) {
        return "";
      }
      ElementWriter imageElement("feImage", writer);
      auto imgRect = Rect::MakeWH(static_cast<float>(imageShader->image->width()),
                                  static_cast<float>(imageShader->image->height()));
      auto mappedRect = shaderMatrix.mapRect(imgRect);
      float offsetX = filterBounds ? filterBounds->x() : 0;
      float offsetY = filterBounds ? filterBounds->y() : 0;
      imageElement.addAttribute("x", mappedRect.x() + offsetX);
      imageElement.addAttribute("y", mappedRect.y() + offsetY);
      imageElement.addAttribute("width", mappedRect.width());
      imageElement.addAttribute("height", mappedRect.height());
      imageElement.addAttribute("preserveAspectRatio", "none");
      imageElement.addAttribute("xlink:href", static_cast<const char*>(dataUri->data()));
      imageElement.addAttribute("result", resultName);
      return resultName;
    }
    default:
      return "";
  }
}

void ElementWriter::addBlendImageFilter(const BlendImageFilter* filter,
                                        const std::string& inputResult, const Rect* filterBounds,
                                        Context* context, std::vector<PendingImage>* pendings) {
  if (!filter->shader) {
    reportUnsupportedElement("Missing shader in BlendImageFilter");
    return;
  }
  auto sourceRef = inputResult.empty() ? std::string("SourceGraphic") : inputResult;
  if (filter->blendMode == BlendMode::DstIn) {
    if (Types::Get(filter->shader.get()) != Types::ShaderType::Image) {
      reportUnsupportedElement("Unsupported DstIn shader type in BlendImageFilter");
      return;
    }
    const auto imageShader = static_cast<const ImageShader*>(filter->shader.get());
    auto dataUri = SVGExportContext::EncodeImageToDataUri(imageShader->image, context, pendings);
    if (!dataUri) {
      reportUnsupportedElement("Failed to encode DstIn image shader in BlendImageFilter");
      return;
    }
    {
      ElementWriter imageElement("feImage", writer);
      if (filterBounds) {
        imageElement.addAttribute("x", filterBounds->x());
        imageElement.addAttribute("y", filterBounds->y());
      }
      imageElement.addAttribute("width", imageShader->image->width());
      imageElement.addAttribute("height", imageShader->image->height());
      imageElement.addAttribute("xlink:href", static_cast<const char*>(dataUri->data()));
      imageElement.addAttribute("result", "blendMask");
    }
    {
      ElementWriter compositeElement("feComposite", writer);
      compositeElement.addAttribute("in", sourceRef);
      compositeElement.addAttribute("in2", "blendMask");
      compositeElement.addAttribute("operator", "in");
    }
    return;
  }
  auto blendModeString = ToSVGBlendMode(filter->blendMode);
  if (blendModeString.empty()) {
    reportUnsupportedElement("Unsupported blend mode in BlendImageFilter");
    return;
  }
  // Unwrap MatrixShader to get the actual shader type and accumulated matrix.
  auto [blendShader, shaderMatrix] = ShaderUtils::UnwrapMatrixShader(filter->shader);
  auto shaderType = Types::Get(blendShader.get());
  if (shaderType == Types::ShaderType::ColorFilter) {
    auto colorFilterShader = static_cast<const ColorFilterShader*>(blendShader.get());
    // Unwrap the inner shader's MatrixShader layer.
    auto [innerShader, innerShaderMatrix] =
        ShaderUtils::UnwrapMatrixShader(colorFilterShader->shader);
    auto innerMatrix = shaderMatrix;
    innerMatrix.preConcat(innerShaderMatrix);
    // Step 1: Emit inner shader as a filter primitive.
    auto shaderResult =
        emitShaderAsPrimitive(innerShader.get(), innerMatrix, filterBounds, context, pendings);
    if (shaderResult.empty()) {
      reportUnsupportedElement("Unsupported inner shader in ColorFilterShader BlendImageFilter");
      return;
    }
    // Step 2: Apply the color filter on top of the inner shader output.
    std::string finalResult = shaderResult;
    if (colorFilterShader->colorFilter) {
      auto cfResult = resourceStore->addFilterResult();
      if (!addColorFilterPrimitives(colorFilterShader->colorFilter, shaderResult, cfResult)) {
        reportUnsupportedElement("Unsupported color filter in ColorFilterShader BlendImageFilter");
        return;
      }
      finalResult = cfResult;
    }
    // Step 3: Blend the processed result with the source.
    ElementWriter blendElement("feBlend", writer);
    blendElement.addAttribute("in", finalResult);
    blendElement.addAttribute("in2", sourceRef);
    blendElement.addAttribute("mode", blendModeString);
    return;
  }
  // Color, PerlinNoise, Gradient, Image shaders share the same pattern:
  // emit shader as filter primitive, then blend with source.
  auto resultName =
      emitShaderAsPrimitive(blendShader.get(), shaderMatrix, filterBounds, context, pendings);
  if (resultName.empty()) {
    reportUnsupportedElement("Unsupported shader type in BlendImageFilter");
    return;
  }
  ElementWriter blendElement("feBlend", writer);
  blendElement.addAttribute("in", resultName);
  blendElement.addAttribute("in2", sourceRef);
  blendElement.addAttribute("mode", blendModeString);
}

static bool ContainsBlendFilters(const ColorFilter* filter) {
  if (!filter) {
    return false;
  }
  if (Types::Get(filter) == Types::ColorFilterType::Compose) {
    auto compose = static_cast<const ComposeColorFilter*>(filter);
    return ContainsBlendFilters(compose->inner.get()) || ContainsBlendFilters(compose->outer.get());
  }
  return Types::Get(filter) == Types::ColorFilterType::BlendFilters;
}

static void WriteColorBlend(XMLWriter* writer, BlendMode mode, const std::string& dst,
                            const std::string& src, const std::string& result) {
  auto blend = ToSVGBlendMode(mode);
  bool reverse = mode == BlendMode::DstIn || mode == BlendMode::DstOut ||
                 mode == BlendMode::DstATop || mode == BlendMode::DstOver;
  ElementWriter element(blend.empty() ? "feComposite" : "feBlend", writer);
  element.addAttribute("in", reverse ? dst : src);
  element.addAttribute("in2", reverse ? src : dst);
  if (mode == BlendMode::Modulate) {
    element.addAttribute("operator", "arithmetic");
    element.addAttribute("k1", 1);
  } else if (!blend.empty()) {
    element.addAttribute("mode", blend);
  } else if (mode == BlendMode::SrcIn || mode == BlendMode::DstIn) {
    element.addAttribute("operator", "in");
  } else if (mode == BlendMode::SrcOut || mode == BlendMode::DstOut) {
    element.addAttribute("operator", "out");
  } else if (mode == BlendMode::SrcATop || mode == BlendMode::DstATop) {
    element.addAttribute("operator", "atop");
  } else {
    element.addAttribute("operator", mode == BlendMode::Xor ? "xor" : "over");
  }
  if (!result.empty()) {
    element.addAttribute("result", result);
  }
}

bool ElementWriter::addColorFilterPrimitives(const std::shared_ptr<ColorFilter>& colorFilter,
                                             const std::string& inputResult,
                                             const std::string& outputResult, bool blendInput) {
  if (!colorFilter) {
    return false;
  }
  switch (Types::Get(colorFilter.get())) {
    case Types::ColorFilterType::Matrix:
      addMatrixColorFilterPrimitives(static_cast<const MatrixColorFilter*>(colorFilter.get()),
                                     inputResult, outputResult);
      return true;
    case Types::ColorFilterType::Blend:
      addBlendColorFilterPrimitives(static_cast<const ModeColorFilter*>(colorFilter.get()),
                                    inputResult, outputResult, blendInput);
      return true;
    case Types::ColorFilterType::BlendFilters: {
      auto filter = static_cast<const BlendColorFilter*>(colorFilter.get());
      // The default SVG input is the preceding primitive, which would chain the two branches.
      auto input = inputResult.empty() ? std::string("SourceGraphic") : inputResult;
      auto dst = resourceStore->addFilterResult();
      auto src = resourceStore->addFilterResult();
      if (!addColorFilterPrimitives(filter->dst, input, dst, true) ||
          !addColorFilterPrimitives(filter->src, input, src, true)) {
        return false;
      }
      WriteColorBlend(writer, filter->mode, dst, src, outputResult);
      return true;
    }
    case Types::ColorFilterType::Compose: {
      const auto compose = static_cast<const ComposeColorFilter*>(colorFilter.get());
      // Generate a unique result name to bridge inner's output to outer's input.
      // Without this, outer's Blend path falls back to SourceGraphic instead of inner's output.
      blendInput = blendInput || ContainsBlendFilters(compose);
      auto bridgeResult = resourceStore->addFilterResult();
      if (!addColorFilterPrimitives(compose->inner, inputResult, bridgeResult, blendInput)) {
        return false;
      }
      return addColorFilterPrimitives(compose->outer, bridgeResult, outputResult, blendInput);
    }
    case Types::ColorFilterType::Luma: {
      // tgfx Luma outputs vec4(luma) where luma = dot(rgb, vec3(Kr, Kg, Kb)).
      // All four channels (R, G, B, A) are set to the luminance value.
      // Use a custom feColorMatrix to replicate: R'=G'=B'=A' = Kr*R + Kg*G + Kb*B.
      ElementWriter colorMatrixElement("feColorMatrix", writer);
      if (!inputResult.empty()) {
        colorMatrixElement.addAttribute("in", inputResult);
      }
      colorMatrixElement.addAttribute("type", "matrix");
      colorMatrixElement.addAttribute("values",
                                      "0.2126 0.7152 0.0722 0 0 "
                                      "0.2126 0.7152 0.0722 0 0 "
                                      "0.2126 0.7152 0.0722 0 0 "
                                      "0.2126 0.7152 0.0722 0 0");
      if (!outputResult.empty()) {
        colorMatrixElement.addAttribute("result", outputResult);
      }
      return true;
    }
    case Types::ColorFilterType::AlphaThreshold: {
      const auto thresholdFilter = static_cast<const AlphaThresholdColorFilter*>(colorFilter.get());
      float threshold = thresholdFilter->threshold;
      ElementWriter transferElement("feComponentTransfer", writer);
      if (!inputResult.empty()) {
        transferElement.addAttribute("in", inputResult);
      }
      if (!outputResult.empty()) {
        transferElement.addAttribute("result", outputResult);
      }
      {
        ElementWriter funcA("feFuncA", writer);
        funcA.addAttribute("type", "discrete");
        // Generate a 256-entry discrete table: values below threshold map to 0, at or above to 1.
        int cutoff = FloatCeilToInt(threshold * 256.0f);
        if (cutoff < 0) {
          cutoff = 0;
        }
        if (cutoff > 256) {
          cutoff = 256;
        }
        std::string tableValues;
        for (int i = 0; i < 256; ++i) {
          if (i > 0) {
            tableValues += " ";
          }
          tableValues += (i < cutoff) ? "0" : "1";
        }
        funcA.addAttribute("tableValues", tableValues);
      }
      return true;
    }
    default:
      return false;
  }
}

void ElementWriter::addMatrixColorFilterPrimitives(const MatrixColorFilter* matrixColorFilter,
                                                   const std::string& inputResult,
                                                   const std::string& outputResult) {
  ElementWriter colorMatrixElement("feColorMatrix", writer);
  if (!inputResult.empty()) {
    colorMatrixElement.addAttribute("in", inputResult);
  }
  colorMatrixElement.addAttribute("type", "matrix");
  auto colorMatrix = matrixColorFilter->matrix;
  std::string matrixString;
  for (uint32_t i = 0; i < colorMatrix.size(); i++) {
    matrixString += FloatToString(colorMatrix[i]);
    if (i != 19) {
      matrixString += " ";
    }
  }
  colorMatrixElement.addAttribute("values", matrixString);
  if (!outputResult.empty()) {
    colorMatrixElement.addAttribute("result", outputResult);
  }
}

void ElementWriter::addBlendColorFilterPrimitives(const ModeColorFilter* modeColorFilter,
                                                  const std::string& inputResult,
                                                  const std::string& outputResult,
                                                  bool blendInput) {
  auto color = ConvertColorSpace(modeColorFilter->color, _targetColorSpace);
  auto mode = modeColorFilter->mode;
  // blendSource: the color data to blend against. In a Compose chain, this is inner's output.
  auto blendSource = inputResult.empty() ? std::string("SourceGraphic") : inputResult;

  // SVG feBlend modes include Porter-Duff compositing terms (e.g. src*(1-dstA)), which causes
  // color leakage into transparent regions. For Multiply mode, use feColorMatrix instead — it
  // performs pure per-channel multiplication without compositing, matching the GPU pipeline.
  if (!blendInput && mode == BlendMode::Multiply) {
    ElementWriter colorMatrixElement("feColorMatrix", writer);
    if (!inputResult.empty()) {
      colorMatrixElement.addAttribute("in", inputResult);
    }
    colorMatrixElement.addAttribute("type", "matrix");
    colorMatrixElement.addAttribute("values", FloatToString(color.red) + " 0 0 0 0 0 " +
                                                  FloatToString(color.green) + " 0 0 0 0 0 " +
                                                  FloatToString(color.blue) + " 0 0 0 0 0 " +
                                                  FloatToString(color.alpha) + " 0");
    if (!outputResult.empty()) {
      colorMatrixElement.addAttribute("result", outputResult);
    }
    return;
  }

  // Intermediate branches must retain their own alpha until the final blend.
  if (!blendInput && ToSVGBlendMode(mode).empty()) {
    reportUnsupportedElement("Unsupported blend mode in color filter");
    return;
  }
  {
    ElementWriter floodElement("feFlood", writer);
    floodElement.addAttribute("flood-color", ToSVGColor(color));
    floodElement.addAttribute("flood-opacity", color.alpha);
    floodElement.addAttribute(
        "result", mode == BlendMode::Src && !outputResult.empty() ? outputResult : "flood");
    std::string cssStyle;
    if (writeColorCSSStyleAttribute("flood-color", color, &cssStyle)) {
      floodElement.addAttribute("style", cssStyle);
    }
  }
  if (mode == BlendMode::Src) {
    return;
  }
  WriteColorBlend(writer, mode, blendSource, "flood", blendInput ? outputResult : "blend");
  if (!blendInput) {
    // Always clip to SourceGraphic alpha (the original shape boundary), not inner's potentially
    // alpha-modified output. GPU's ModeColorFilter operates per-pixel without an extra alpha clip
    // from inner — the shape boundary itself provides the clip.
    ElementWriter compositeElement("feComposite", writer);
    compositeElement.addAttribute("in", "blend");
    compositeElement.addAttribute("in2", "SourceGraphic");
    compositeElement.addAttribute("operator", "in");
    if (!outputResult.empty()) {
      compositeElement.addAttribute("result", outputResult);
    }
  }
}

Resources ElementWriter::addResources(const Brush& brush, Context* context,
                                      SVGExportContext* svgContext,
                                      std::vector<PendingImage>* pendings, float drawScale,
                                      const std::optional<Rect>& bounds) {
  auto color = ConvertColorSpace(brush.color, _targetColorSpace);
  Resources resources(color);

  if (auto shader = brush.shader) {
    // Unwrap all Matrix and ColorFilter layers to find the leaf shader type.
    // Only PerlinNoise leaf shaders skip defs (they use filter primitives instead).
    auto leaf = ShaderUtils::UnwrapMatrixShader(shader).first;
    while (leaf != nullptr && Types::Get(leaf.get()) == Types::ShaderType::ColorFilter) {
      auto colorFilterShader = static_cast<const ColorFilterShader*>(leaf.get());
      leaf = ShaderUtils::UnwrapMatrixShader(colorFilterShader->shader).first;
    }
    bool needsDefs = leaf == nullptr || Types::Get(leaf.get()) != Types::ShaderType::PerlinNoise;
    if (needsDefs) {
      ElementWriter defs("defs", writer);
      addShaderResources(shader, context, &resources, pendings, drawScale, bounds);
    } else {
      resources.filter = "pending";
    }
  }

  // Determine whether the shader produced filter primitives (PerlinNoise / ColorFilterShader)
  // that need to be combined with brush.colorFilter into a single <filter> element.
  // A "pending" value in resources.filter means the shader needs filter primitives but has not
  // yet emitted the <filter> element.
  bool shaderNeedsFilter = (resources.filter == "pending");
  bool hasColorFilter = brush.colorFilter != nullptr;

  if (shaderNeedsFilter || hasColorFilter) {
    resources.filter = "";
    std::string filterID = resourceStore->addFilter();
    {
      ElementWriter filterElement("filter", writer);
      filterElement.addAttribute("id", filterID);
      filterElement.addAttribute("color-interpolation-filters", "sRGB");
      filterElement.addAttribute("x", "0%");
      filterElement.addAttribute("y", "0%");
      filterElement.addAttribute("width", "100%");
      filterElement.addAttribute("height", "100%");
      std::string input;
      if (shaderNeedsFilter) {
        input = addShaderFilterPrimitives(brush.shader, brush.colorFilter);
      }
      if (hasColorFilter) {
        addColorFilterPrimitives(brush.colorFilter, input);
      }
    }
    resources.filter = "url(#" + filterID + ")";
  }

  if (auto maskFilter = brush.maskFilter) {
    // The mask is referenced by this element, whose user space already includes the element's
    // transform, so the mask content needs no further mapping.
    addMaskResources(maskFilter, &resources, context, svgContext, pendings, Matrix::I(), bounds);
  }

  return resources;
}

// Rasterizes the shader over bounds and returns it as an image shader that places the image back
// over bounds. drawScale is the scale at which the content is drawn; rendering at it keeps the
// image from being magnified when drawn, which would blur it.
static std::shared_ptr<Shader> RasterizeShader(const std::shared_ptr<Shader>& shader,
                                               const Rect& bounds, float drawScale,
                                               Context* context) {
  auto width = static_cast<int>(std::ceil(bounds.width() * drawScale));
  auto height = static_cast<int>(std::ceil(bounds.height() * drawScale));
  if (width <= 0 || height <= 0) {
    return nullptr;
  }
  auto surface = Surface::Make(context, width, height);
  if (surface == nullptr) {
    return nullptr;
  }
  auto* canvas = surface->getCanvas();
  canvas->scale(static_cast<float>(width) / bounds.width(),
                static_cast<float>(height) / bounds.height());
  canvas->translate(-bounds.left, -bounds.top);
  Paint paint = {};
  paint.setShader(shader);
  canvas->drawRect(bounds, paint);
  auto image = surface->makeImageSnapshot();
  if (image == nullptr) {
    return nullptr;
  }
  auto imageMatrix = Matrix::MakeTrans(bounds.left, bounds.top);
  imageMatrix.preScale(bounds.width() / static_cast<float>(width),
                       bounds.height() / static_cast<float>(height));
  return Shader::MakeImageShader(std::move(image), TileMode::Decal, TileMode::Decal)
      ->makeWithMatrix(imageMatrix);
}

void ElementWriter::addShaderResources(const std::shared_ptr<Shader>& shader, Context* context,
                                       Resources* resources, std::vector<PendingImage>* pendings,
                                       float drawScale, const std::optional<Rect>& bounds) {
  auto [decomposedShader, shaderMatrix] = ShaderUtils::UnwrapMatrixShader(shader);

  auto type = Types::Get(decomposedShader.get());
  switch (type) {
    case Types::ShaderType::Color:
      addColorShaderResources(static_cast<const ColorShader*>(decomposedShader.get()), resources);
      break;
    case Types::ShaderType::Gradient:
      addGradientShaderResources(static_cast<const GradientShader*>(decomposedShader.get()),
                                 shaderMatrix, resources);
      break;
    case Types::ShaderType::Image:
      addImageShaderResources(static_cast<const ImageShader*>(decomposedShader.get()), shaderMatrix,
                              context, resources, pendings);
      break;
    case Types::ShaderType::ColorFilter: {
      auto colorFilterShader = static_cast<const ColorFilterShader*>(decomposedShader.get());
      // Process the inner shader (may set fill/gradient/pattern resources).
      auto innerShader = colorFilterShader->shader->makeWithMatrix(shaderMatrix);
      addShaderResources(innerShader, context, resources, pendings, drawScale, bounds);
      // Mark that filter primitives are needed. The actual <filter> element will be emitted
      // by addResources, which may combine it with a brush colorFilter.
      if (colorFilterShader->colorFilter) {
        resources->filter = "pending";
      }
      break;
    }
    case Types::ShaderType::PerlinNoise: {
      // Mark that this shader needs a filter. The actual <filter> element will be emitted by
      // addResources, which may combine it with a brush colorFilter.
      resources->filter = "pending";
      break;
    }
    case Types::ShaderType::Custom: {
      // SVG has no equivalent for custom shaders, so the shader is rasterized over the drawn
      // bounds and exported as an image fill.
      auto imageShader =
          bounds.has_value() ? RasterizeShader(shader, *bounds, drawScale, context) : nullptr;
      if (imageShader == nullptr) {
        reportUnsupportedElement("Unsupported custom shader");
        break;
      }
      addShaderResources(imageShader, context, resources, pendings, drawScale, bounds);
      break;
    }
    default:
      reportUnsupportedElement("Unsupported shader");
  }
}

std::string ElementWriter::addShaderFilterPrimitives(const std::shared_ptr<Shader>& shader,
                                                     const std::shared_ptr<ColorFilter>& next) {
  auto inner = ShaderUtils::UnwrapMatrixShader(shader).first;
  if (inner == nullptr) {
    return "";
  }
  auto output = ContainsBlendFilters(next.get()) ? resourceStore->addFilterResult() : "";
  switch (Types::Get(inner.get())) {
    case Types::ShaderType::PerlinNoise:
      addPerlinNoisePrimitives(inner.get(), output);
      return output;
    case Types::ShaderType::ColorFilter: {
      auto colorFilterShader = static_cast<const ColorFilterShader*>(inner.get());
      auto input =
          addShaderFilterPrimitives(colorFilterShader->shader, colorFilterShader->colorFilter);
      addColorFilterPrimitives(colorFilterShader->colorFilter, input, output);
      return output;
    }
    default:
      return "";
  }
}

void ElementWriter::addPerlinNoisePrimitives(const Shader* shader, const std::string& resultName) {
  auto noiseShader = static_cast<const PerlinNoiseShader*>(shader);
  ElementWriter turbulenceElement("feTurbulence", writer);
  turbulenceElement.addAttribute("type", noiseShader->noiseType == PerlinNoiseType::FractalNoise
                                             ? "fractalNoise"
                                             : "turbulence");
  turbulenceElement.addAttribute("baseFrequency",
                                 FrequencyToString(noiseShader->baseFrequencyX) + " " +
                                     FrequencyToString(noiseShader->baseFrequencyY));
  turbulenceElement.addAttribute("numOctaves", noiseShader->numOctaves);
  turbulenceElement.addAttribute("seed", static_cast<int32_t>(noiseShader->seed));
  if (noiseShader->stitchTiles) {
    turbulenceElement.addAttribute("stitchTiles", "stitch");
  }
  if (!resultName.empty()) {
    turbulenceElement.addAttribute("result", resultName);
  }
}

void ElementWriter::addColorShaderResources(const ColorShader* shader, Resources* resources) {
  Color color;
  if (shader->asColor(&color)) {
    color = ConvertColorSpace(color, _targetColorSpace);
    resources->paintColor = ToSVGColor(color);
    resources->colorValue = color;
  }
}

void ElementWriter::addGradientShaderResources(const GradientShader* shader, const Matrix& matrix,
                                               Resources* resources) {
  GradientInfo info;
  GradientType type = shader->asGradient(&info);

  DEBUG_ASSERT(info.colors.size() == info.positions.size());
  if (type == GradientType::Linear) {
    resources->paintColor = "url(#" + addLinearGradientDef(info, matrix) + ")";
  } else if (type == GradientType::Radial) {
    resources->paintColor = "url(#" + addRadialGradientDef(info, matrix) + ")";
  } else {
    resources->paintColor = "url(#" + addUnsupportedGradientDef(info, matrix) + ")";
    reportUnsupportedElement("Unsupported gradient type");
  }
}

void ElementWriter::addGradientColors(const GradientInfo& info) {
  DEBUG_ASSERT(info.colors.size() >= 2);
  std::unique_ptr<ColorSpaceXformSteps> steps = nullptr;
  if (NeedConvertColorSpace(ColorSpace::SRGB(), _targetColorSpace)) {
    steps =
        std::make_unique<ColorSpaceXformSteps>(ColorSpace::SRGB().get(), AlphaType::Unpremultiplied,
                                               _targetColorSpace.get(), AlphaType::Unpremultiplied);
  }
  for (uint32_t i = 0; i < info.colors.size(); ++i) {
    auto color = info.colors[i];
    if (steps) {
      steps->apply(color.array());
    }
    auto colorStr = ToSVGColor(color);
    ElementWriter stop("stop", writer);
    stop.addAttribute("offset", info.positions[i]);
    stop.addAttribute("stop-color", colorStr);
    std::string cssStyle;
    if (writeColorCSSStyleAttribute("stop-color", color, &cssStyle)) {
      stop.addAttribute("style", cssStyle);
    }
    if (!color.isOpaque()) {
      stop.addAttribute("stop-opacity", color.alpha);
    }
  }
}

std::string ElementWriter::addLinearGradientDef(const GradientInfo& info, const Matrix& matrix) {
  DEBUG_ASSERT(resourceStore);
  auto id = resourceStore->addGradient();

  {
    ElementWriter gradient("linearGradient", writer);

    gradient.addAttribute("id", id);
    if (!matrix.isIdentity()) {
      gradient.addAttribute("gradientTransform", ToSVGTransform(matrix));
    }
    gradient.addAttribute("gradientUnits", "userSpaceOnUse");
    gradient.addAttribute("x1", info.points[0].x);
    gradient.addAttribute("y1", info.points[0].y);
    gradient.addAttribute("x2", info.points[1].x);
    gradient.addAttribute("y2", info.points[1].y);
    addGradientColors(info);
  }
  return id;
}

std::string ElementWriter::addRadialGradientDef(const GradientInfo& info, const Matrix& matrix) {
  DEBUG_ASSERT(resourceStore);
  auto id = resourceStore->addGradient();

  {
    ElementWriter gradient("radialGradient", writer);

    gradient.addAttribute("id", id);
    if (!matrix.isIdentity()) {
      gradient.addAttribute("gradientTransform", ToSVGTransform(matrix));
    }
    gradient.addAttribute("gradientUnits", "userSpaceOnUse");
    gradient.addAttribute("r", info.radiuses[0]);
    gradient.addAttribute("cx", info.points[0].x);
    gradient.addAttribute("cy", info.points[0].y);
    addGradientColors(info);
  }
  return id;
}

std::string ElementWriter::addUnsupportedGradientDef(const GradientInfo& info,
                                                     const Matrix& matrix) {
  DEBUG_ASSERT(resourceStore);
  auto id = resourceStore->addGradient();

  {
    ElementWriter gradient("radialGradient", writer);

    gradient.addAttribute("id", id);
    if (!matrix.isIdentity()) {
      gradient.addAttribute("gradientTransform", ToSVGTransform(matrix));
    }
    gradient.addAttribute("gradientUnits", "userSpaceOnUse");
    gradient.addAttribute("r", info.radiuses[0]);
    gradient.addAttribute("cx", info.points[0].x);
    gradient.addAttribute("cy", info.points[0].y);
    addGradientColors(info);
  }
  return id;
};

void ElementWriter::addImageShaderResources(const ImageShader* shader, const Matrix& matrix,
                                            Context* context, Resources* resources,
                                            std::vector<PendingImage>* pendings) {
  auto image = shader->image;
  DEBUG_ASSERT(image);
  auto pendingCount = pendings == nullptr ? 0u : pendings->size();
  image = ConvertImageColorSpace(image, context, _targetColorSpace, _assignColorSpace, pendings);
  std::shared_ptr<Data> dataUri = nullptr;
  if (image == nullptr && pendings != nullptr && pendings->size() > pendingCount) {
    // The registered readback holds the converted full-size pixels.
    dataUri = PendingImage::MakeTokenData(pendings->back().token);
  } else {
    dataUri = SVGExportContext::EncodeImageToDataUri(image, context, pendings);
  }
  if (!dataUri) {
    return;
  }

  auto imageWidth = image == nullptr ? shader->image->width() : image->width();
  auto imageHeight = image == nullptr ? shader->image->height() : image->height();
  auto transDimension = [](TileMode mode, int length) -> std::string {
    if (mode == TileMode::Repeat) {
      return std::to_string(length);
    } else {
      return "100%";
    }
  };
  std::string widthValue = transDimension(shader->tileModeX, imageWidth);
  std::string heightValue = transDimension(shader->tileModeY, imageHeight);
  // Pattern content is positioned relative to the pattern tile's origin, so the tile starts at the
  // image's mapped top-left corner; otherwise image content left of or above it is clipped.
  auto imageBounds =
      matrix.mapRect(Rect::MakeWH(static_cast<float>(imageWidth), static_cast<float>(imageHeight)));
  auto imageMatrix = matrix;
  imageMatrix.postTranslate(-imageBounds.left, -imageBounds.top);

  std::string patternID = resourceStore->addPattern();
  std::string imageID = resourceStore->addImage();
  {
    ElementWriter pattern("pattern", writer);
    pattern.addAttribute("id", patternID);
    pattern.addAttribute("patternUnits", "userSpaceOnUse");
    pattern.addAttribute("patternContentUnits", "userSpaceOnUse");
    pattern.addAttribute("width", widthValue);
    pattern.addAttribute("height", heightValue);
    pattern.addAttribute("x", imageBounds.left);
    pattern.addAttribute("y", imageBounds.top);

    {
      ElementWriter useTag("use", writer);
      useTag.addAttribute("xlink:href", "#" + imageID);
      if (!imageMatrix.isIdentity()) {
        useTag.addAttribute("transform", ToSVGTransform(imageMatrix));
      }
    }
  }
  {
    ElementWriter imageTag("image", writer);
    imageTag.addAttribute("id", imageID);
    imageTag.addAttribute("x", 0);
    imageTag.addAttribute("y", 0);
    imageTag.addAttribute("width", imageWidth);
    imageTag.addAttribute("height", imageHeight);
    imageTag.addAttribute("xlink:href", static_cast<const char*>(dataUri->data()));
  }
  resources->paintColor = "url(#" + patternID + ")";
}

void ElementWriter::addMaskResources(const std::shared_ptr<MaskFilter>& maskFilter,
                                     Resources* resources, Context* context,
                                     SVGExportContext* svgContext,
                                     std::vector<PendingImage>* pendings, const Matrix& matrix,
                                     const std::optional<Rect>& bounds) {
  if (Types::Get(maskFilter.get()) != Types::MaskFilterType::Shader) {
    return;
  }

  auto maskShaderFilter = static_cast<const ShaderMaskFilter*>(maskFilter.get());
  auto [maskShader, shaderMatrix] = ShaderUtils::UnwrapMatrixShader(maskShaderFilter->getShader());
  auto contentMatrix = matrix;
  contentMatrix.preConcat(shaderMatrix);
  auto type = Types::Get(maskShader.get());

  bool inverse = maskShaderFilter->isInverted();
  std::string filterID;
  if (inverse) {
    const auto invertFilter = ImageFilter::ColorFilter(
        ColorFilter::Matrix({1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, -1, 1}));
    auto filterBounds = bounds;
    // Without an explicit mask region, use the PictureImage extent rather than the replayed
    // content's bounds as the effective mask area.
    if (!filterBounds.has_value() && type == Types::ShaderType::Image &&
        Types::Get(static_cast<const ImageShader*>(maskShader.get())->image.get()) ==
            Types::ImageType::Picture) {
      const auto* pictureImage = static_cast<const PictureImage*>(
          static_cast<const ImageShader*>(maskShader.get())->image.get());
      filterBounds = shaderMatrix.mapRect(Rect::MakeWH(static_cast<float>(pictureImage->width()),
                                                       static_cast<float>(pictureImage->height())));
    }
    if (filterBounds.has_value()) {
      filterBounds = matrix.mapRect(*filterBounds);
    }
    filterID = emitFilterElement(invertFilter, nullptr, context, false, filterBounds);
    DEBUG_ASSERT(!filterID.empty());
    filterID = "url(#" + filterID + ")";
  }

  switch (type) {
    case Types::ShaderType::Image: {
      auto imageShader = static_cast<const ImageShader*>(maskShader.get());
      auto image = imageShader->image;

      ElementWriter maskElement("mask", writer);
      auto maskID = resourceStore->addMask();
      maskElement.addAttribute("id", maskID);
      maskElement.addAttribute("style", "mask-type:alpha");
      maskElement.addAttribute("maskUnits", "userSpaceOnUse");
      maskElement.addAttribute("width", "100%");
      maskElement.addAttribute("height", "100%");

      addImageMaskResources(imageShader, contentMatrix, filterID, context, svgContext, pendings);

      resources->mask = "url(#" + maskID + ")";
      break;
    }
    case Types::ShaderType::Color:
    case Types::ShaderType::Gradient: {
      ElementWriter maskElement("mask", writer);
      auto maskID = resourceStore->addMask();
      maskElement.addAttribute("id", maskID);
      maskElement.addAttribute("style", "mask-type:alpha");
      maskElement.addAttribute("maskUnits", "userSpaceOnUse");
      maskElement.addAttribute("width", "100%");
      maskElement.addAttribute("height", "100%");

      // The shader is mapped into the user space of the element referencing the mask, so the
      // bounds are mapped the same way.
      std::optional<Rect> shaderBounds = std::nullopt;
      if (bounds.has_value()) {
        shaderBounds = matrix.mapRect(*bounds);
      }
      // The scale from that user space to the canvas is not known here, so the shader is
      // rasterized at the resolution of the user space itself.
      addShaderMaskResources(maskShader->makeWithMatrix(contentMatrix), filterID, context, pendings,
                             1.0f, shaderBounds);

      resources->mask = "url(#" + maskID + ")";
      break;
    }
    default:
      reportUnsupportedElement("unsupported mask filter");
  }
}

void ElementWriter::addImageMaskResources(const ImageShader* imageShader, const Matrix& matrix,
                                          const std::string& filterID, Context* context,
                                          SVGExportContext* svgContext,
                                          std::vector<PendingImage>* pendings) {
  auto image = imageShader->image;
  Types::ImageType type = Types::Get(image.get());
  if (type == Types::ImageType::Picture) {
    addPictureImageMaskResources(static_cast<const PictureImage*>(image.get()), matrix, filterID,
                                 svgContext);
  } else {
    addRenderImageMaskResources(imageShader, matrix, filterID, context, pendings);
  }
}

void ElementWriter::addPictureImageMaskResources(const PictureImage* pictureImage,
                                                 const Matrix& matrix, const std::string& filterID,
                                                 SVGExportContext* svgContext) {
  auto picture = pictureImage->picture;
  auto pictureBound = picture->getBounds();
  if (pictureImage->matrix) {
    pictureImage->matrix->mapRect(&pictureBound);
  }
  auto imageBound = Rect::MakeWH(pictureImage->width(), pictureImage->height());
  std::string clipID;
  if (!imageBound.contains(pictureBound)) {
    clipID = resourceStore->addClip();
    writer->startElement("clipPath");
    writer->addAttribute("id", clipID);
    {
      writer->startElement("rect");
      addRectAttributes(imageBound);
      if (!matrix.isIdentity()) {
        writer->addAttribute("transform", ToSVGTransform(matrix));
      }
      writer->endElement();
    }
    writer->endElement();
  }

  auto pictureMatrix = matrix;
  if (pictureImage->matrix) {
    pictureMatrix.preConcat(*pictureImage->matrix);
  }

  // Clip to the image extent before applying the filter so the mask covers the filter's entire
  // output region. SVG applies filter before clip when both are on the same element, so the clip
  // needs a nested group to enforce this order.
  bool nestClip = !filterID.empty() && !clipID.empty();
  writer->startElement("g");
  if (!filterID.empty()) {
    writer->addAttribute("filter", filterID);
  }
  if (nestClip) {
    writer->startElement("g");
  }
  if (!clipID.empty()) {
    writer->addAttribute("clip-path", "url(#" + clipID + ")");
  }
  svgContext->drawPicture(picture, pictureMatrix, ClipStack());
  if (nestClip) {
    writer->endElement();
  }
  writer->endElement();
}

void ElementWriter::addRenderImageMaskResources(const ImageShader* imageShader,
                                                const Matrix& matrix, const std::string& filterID,
                                                Context* context,
                                                std::vector<PendingImage>* pendings) {
  Resources resources;
  addImageShaderResources(imageShader, matrix, context, &resources, pendings);

  writer->startElement("rect");
  addAttribute("fill", resources.paintColor);
  if (!filterID.empty()) {
    writer->addAttribute("filter", filterID);
  }
  addAttribute("width", "100%");
  addAttribute("height", "100%");
  writer->endElement();
}

void ElementWriter::addShaderMaskResources(const std::shared_ptr<Shader>& shader,
                                           const std::string& filterID, Context* context,
                                           std::vector<PendingImage>* pendings, float drawScale,
                                           const std::optional<Rect>& bounds) {
  Resources resources;
  addShaderResources(shader, context, &resources, pendings, drawScale, bounds);

  writer->startElement("rect");
  addAttribute("fill", resources.paintColor);
  if (resources.paintColor.find("url") == std::string::npos) {
    std::string cssStyle;
    if (writeColorCSSStyleAttribute("fill", resources.colorValue, &cssStyle)) {
      addAttribute("style", cssStyle);
    }
  }
  if (!filterID.empty()) {
    writer->addAttribute("filter", filterID);
  }
  addAttribute("width", "100%");
  addAttribute("height", "100%");
  writer->endElement();
}

}  // namespace tgfx
