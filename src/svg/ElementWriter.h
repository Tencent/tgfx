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

#pragma once

#include <optional>
#include <vector>
#include "PendingImage.h"
#include "ResourceStore.h"
#include "core/filters/BlendImageFilter.h"
#include "core/filters/ColorImageFilter.h"
#include "core/filters/DropShadowImageFilter.h"
#include "core/filters/GaussianBlurImageFilter.h"
#include "core/filters/InnerShadowImageFilter.h"
#include "core/filters/MatrixColorFilter.h"
#include "core/filters/ModeColorFilter.h"
#include "core/images/PictureImage.h"
#include "core/shaders/ColorShader.h"
#include "core/shaders/GradientShader.h"
#include "core/shaders/ImageShader.h"
#include "tgfx/core/Brush.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/svg/SVGCustomWriter.h"
#include "tgfx/svg/SVGPathParser.h"
#include "xml/XMLWriter.h"

namespace tgfx {

class SVGExportContext;
class TextureImageFilter;

class ElementWriter {
 public:
  ElementWriter(const std::string& name, XMLWriter* writer,
                std::shared_ptr<ColorSpace> targetColorSpace = nullptr,
                std::shared_ptr<ColorSpace> assignColorSpace = nullptr);
  ElementWriter(const std::string& name, const std::unique_ptr<XMLWriter>& writer,
                std::shared_ptr<ColorSpace> targetColorSpace = nullptr,
                std::shared_ptr<ColorSpace> assignColorSpace = nullptr);
  ElementWriter(const std::string& name, const std::unique_ptr<XMLWriter>& writer,
                ResourceStore* bucket, std::shared_ptr<ColorSpace> targetColorSpace = nullptr,
                std::shared_ptr<ColorSpace> assignColorSpace = nullptr);
  /**
   * Writes the resources required by the brush and starts an element drawn with it.
   * @param matrix the element's transform. Its maximum scale is the resolution at which shaders
   * without an SVG equivalent are rasterized.
   * @param bounds the bounding rect of the element's geometry in local coordinates, including the
   * stroke. Shaders without an SVG equivalent are rasterized over it, and an inverted mask covers
   * it. Without it, such shaders are not exported.
   */
  ElementWriter(const std::string& name, Context* context, SVGExportContext* svgContext,
                std::vector<PendingImage>* pendings, XMLWriter* writer, ResourceStore* bucket,
                bool disableWarning, const Matrix& matrix, const Brush& brush,
                const Stroke* stroke = nullptr,
                std::shared_ptr<ColorSpace> targetColorSpace = nullptr,
                std::shared_ptr<ColorSpace> assignColorSpace = nullptr,
                const std::optional<Rect>& bounds = std::nullopt);
  ~ElementWriter();

  void addAttribute(const std::string& name, const std::string& val);
  void addAttribute(const std::string& name, int32_t val);
  void addAttribute(const std::string& name, float val);

  void addText(const std::string& text);
  void addFontAttributes(const Font& font);
  void addRectAttributes(const Rect& rect);
  /**
   * Writes rx/ry attributes for a <rect> element. The caller must ensure the RRect is not
   * Complex, since SVG <rect> only supports uniform corner radii; complex RRects should be
   * emitted as <path> instead.
   */
  void addRoundRectAttributes(const RRect& roundRect);
  void addCircleAttributes(const Rect& bound);
  void addEllipseAttributes(const Rect& bound);
  void addPathAttributes(const Path& path, SVGPathParser::PathEncoding encoding);

  /**
   * Emits SVG <filter> resources for the given image filter and returns all filter IDs. For a
   * Compose filter, each sub-filter gets its own <filter> element, and all IDs are returned in
   * application order (innermost first). The caller can use these IDs to create nested <g>
   * elements. bound is the filter input area in the filter's source space, and matrix maps that
   * space to the user space of the element that references the filters. Must be called within a
   * parent <defs> element.
   */
  std::vector<std::string> addImageFilterChain(const std::shared_ptr<ImageFilter>& imageFilter,
                                               const Rect& bound, const Matrix& matrix,
                                               const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                               Context* context,
                                               std::vector<PendingImage>* pendings = nullptr);

  /**
   * Emits an SVG <filter> resource that reproduces the given color filter and returns its
   * Resources::filter url. Returns empty Resources::filter when the color filter type cannot be
   * expressed as a vector SVG filter, in which case the caller must rasterize. Must be called
   * within a parent <defs> element.
   */
  Resources addColorFilterResource(const std::shared_ptr<ColorFilter>& colorFilter);

  /**
   * Emits an SVG <mask> resource that reproduces the given mask filter and returns its
   * Resources::mask url. Returns empty Resources::mask when the mask filter cannot be expressed as
   * an SVG mask. matrix maps the mask filter's coordinate space to the user space of the element
   * that references the mask. bounds is the area, in the mask filter's coordinate space, that the
   * mask must cover; content outside it may be masked out. Must be called within a parent <defs>
   * element.
   */
  Resources addMaskResource(const std::shared_ptr<MaskFilter>& maskFilter, Context* context,
                            SVGExportContext* svgContext, std::vector<PendingImage>* pendings,
                            const Matrix& matrix, const Rect& bounds);

 private:
  Resources addResources(const Brush& brush, Context* context, SVGExportContext* svgContext,
                         std::vector<PendingImage>* pendings, float drawScale,
                         const std::optional<Rect>& bounds);

  void addShaderResources(const std::shared_ptr<Shader>& shader, Context* context,
                          Resources* resources, std::vector<PendingImage>* pendings,
                          float drawScale, const std::optional<Rect>& bounds);
  std::string addShaderFilterPrimitives(const std::shared_ptr<Shader>& shader,
                                        const std::shared_ptr<ColorFilter>& next);
  void addPerlinNoisePrimitives(const Shader* noiseShader, const std::string& resultName = "");
  void addColorShaderResources(const ColorShader* shader, Resources* resources);
  void addGradientShaderResources(const GradientShader* shader, const Matrix& matrix,
                                  Resources* resources);
  void addImageShaderResources(const ImageShader* shader, const Matrix& matrix, Context* context,
                               Resources* resources, std::vector<PendingImage>* pendings = nullptr);

  void addMatrixColorFilterPrimitives(const MatrixColorFilter* matrixColorFilter,
                                      const std::string& inputResult = "",
                                      const std::string& outputResult = "");

  void addBlendColorFilterPrimitives(const ModeColorFilter* modeColorFilter,
                                     const std::string& inputResult,
                                     const std::string& outputResult, bool blendInput);

  bool addColorFilterPrimitives(const std::shared_ptr<ColorFilter>& colorFilter,
                                const std::string& inputResult = "",
                                const std::string& outputResult = "", bool blendInput = false);

  void addMaskResources(const std::shared_ptr<MaskFilter>& maskFilter, Resources* resources,
                        Context* context, SVGExportContext* svgContext,
                        std::vector<PendingImage>* pendings, const Matrix& matrix = Matrix::I(),
                        const std::optional<Rect>& bounds = std::nullopt);

  void addImageMaskResources(const ImageShader* imageShader, const Matrix& matrix,
                             const std::string& filterID, Context* context,
                             SVGExportContext* svgContext, std::vector<PendingImage>* pendings);

  void addPictureImageMaskResources(const PictureImage* pictureImage, const Matrix& matrix,
                                    const std::string& filterID, SVGExportContext* svgContext);

  void addRenderImageMaskResources(const ImageShader* imageShaders, const Matrix& matrix,
                                   const std::string& filterID, Context* context,
                                   std::vector<PendingImage>* pendings = nullptr);

  void addShaderMaskResources(const std::shared_ptr<Shader>& shader, const std::string& filterID,
                              Context* context, std::vector<PendingImage>* pendings,
                              float drawScale, const std::optional<Rect>& bounds);

  void addFillAndStroke(const Brush& brush, const Stroke* stroke, const Resources& resources);

  void addGradientColors(const GradientInfo& info);
  std::string addLinearGradientDef(const GradientInfo& info, const Matrix& matrix);
  std::string addRadialGradientDef(const GradientInfo& info, const Matrix& matrix);
  std::string addUnsupportedGradientDef(const GradientInfo& info, const Matrix& matrix);

  std::string addImageFilter(const std::shared_ptr<ImageFilter>& imageFilter, const Rect& bound,
                             const Matrix& matrix,
                             const std::shared_ptr<SVGCustomWriter>& exportWriter, Context* context,
                             std::vector<PendingImage>* pendings = nullptr);
  std::string emitFilterElement(const std::shared_ptr<ImageFilter>& imageFilter,
                                const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                Context* context, bool preserveSoftAlpha = false,
                                const std::optional<Rect>& bound = std::nullopt,
                                std::vector<PendingImage>* pendings = nullptr,
                                float textureUserScale = 1.0f);
  bool writeFilterPrimitives(const std::shared_ptr<ImageFilter>& imageFilter,
                             ElementWriter& filterElement,
                             const std::shared_ptr<SVGCustomWriter>& exportWriter,
                             const std::optional<Rect>& bound, Context* context,
                             bool preserveSoftAlpha, std::vector<PendingImage>* pendings = nullptr,
                             float textureUserScale = 1.0f);
  void callbackBlurImageFilter(const GaussianBlurImageFilter* filter,
                               const std::shared_ptr<SVGCustomWriter>& exportWriter,
                               ElementWriter& filterElement);
  void callbackDropShadowImageFilter(const DropShadowImageFilter* filter,
                                     const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                     ElementWriter& filterElement);
  void callbackInnerShadowImageFilter(const InnerShadowImageFilter* filter,
                                      const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                      ElementWriter& filterElement);
  void callbackTextureImageFilter(const TextureImageFilter* filter,
                                  const std::shared_ptr<SVGCustomWriter>& exportWriter,
                                  ElementWriter& filterElement);

  void addHardAlphaElement();
  void addSoftAlphaElement();
  void addBlurImageFilter(const GaussianBlurImageFilter* filter,
                          const std::string& inputResult = "");
  void addDropShadowImageFilter(const DropShadowImageFilter* filter,
                                const std::string& inputResult = "",
                                bool preserveSoftAlpha = false);
  void addInnerShadowImageFilter(const InnerShadowImageFilter* filter,
                                 const std::string& inputResult = "",
                                 bool preserveSoftAlpha = false);
  void addColorImageFilter(const ColorImageFilter* filter, const std::string& inputResult = "");
  void addBlendImageFilter(const BlendImageFilter* filter, const std::string& inputResult,
                           const Rect* filterBounds, Context* context,
                           std::vector<PendingImage>* pendings = nullptr);

  std::string emitShaderAsPrimitive(const Shader* shader, const Matrix& shaderMatrix,
                                    const Rect* filterBounds, Context* context,
                                    std::vector<PendingImage>* pendings = nullptr);

  void reportUnsupportedElement(const char* message) const;

  bool writeColorCSSStyleAttribute(const std::string& attributeName, Color color,
                                   std::string* retString);

  void generateWriteColorSpaceString();

  XMLWriter* writer = nullptr;
  ResourceStore* resourceStore = nullptr;
  bool disableWarning = false;
  std::shared_ptr<ColorSpace> _targetColorSpace = nullptr;
  std::shared_ptr<ColorSpace> _assignColorSpace = nullptr;
  std::string _writeColorSpaceString;
};

}  // namespace tgfx
