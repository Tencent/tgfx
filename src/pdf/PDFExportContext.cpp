/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "PDFExportContext.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "core/AdvancedTypefaceInfo.h"
#include "core/CanvasState.h"
#include "core/ClipStack.h"
#include "core/DrawContext.h"
#include "core/GlyphTransform.h"
#include "core/MeasureContext.h"
#include "core/PictureRecords.h"
#include "core/RunRecord.h"
#include "core/ScalerContext.h"
#include "core/filters/DropShadowImageFilter.h"
#include "core/filters/GaussianBlurImageFilter.h"
#include "core/filters/InnerShadowImageFilter.h"
#include "core/filters/ShaderMaskFilter.h"
#include "core/images/FilterImage.h"
#include "core/images/PictureImage.h"
#include "core/shaders/ColorShader.h"
#include "core/shaders/ImageShader.h"
#include "core/shaders/MatrixShader.h"
#include "core/utils/ColorHelper.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "core/utils/PlacementPtr.h"
#include "core/utils/ShaderUtils.h"
#include "core/utils/ShapeUtils.h"
#include "core/utils/StrictUTF8.h"
#include "core/utils/StrokeUtils.h"
#include "core/utils/Types.h"
#include "pdf/GlyphClusterIterator.h"
#include "pdf/PDFBitmap.h"
#include "pdf/PDFDocumentImpl.h"
#include "pdf/PDFFont.h"
#include "pdf/PDFFormXObject.h"
#include "pdf/PDFGraphicState.h"
#include "pdf/PDFResourceDictionary.h"
#include "pdf/PDFShader.h"
#include "pdf/PDFTypes.h"
#include "pdf/PDFUtils.h"
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/Brush.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/ColorType.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/FontMetrics.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/MaskFilter.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PathTypes.h"
#include "tgfx/core/Picture.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/SamplingOptions.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Size.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/TileMode.h"
#include "tgfx/core/Typeface.h"
#include "tgfx/core/WriteStream.h"
#include "tgfx/layers/filters/DropShadowFilter.h"

namespace tgfx {

// A helper class to automatically finish a ContentEntry at the end of a
// drawing method and maintain the state needed between set up and finish.
// It manages both the drawn content and an optional shape mask for blend mode post-processing.
class ScopedContentEntry {
 public:
  /**
   * @param matrix The current transform matrix, used for both content and shape.
   * @param contentExtraMatrix Additional transform for the content only.
   */
  ScopedContentEntry(PDFExportContext* device, const Matrix& matrix, const ClipStack& clip,
                     const Matrix& contentExtraMatrix, const Brush& brush, float textScale = 0)
      : drawContext(device), matrix(matrix), clip(clip) {
    blendMode = brush.blendMode;
    contentStream = drawContext->setUpContentEntry(matrix, clip, contentExtraMatrix, brush,
                                                   textScale, &destFormXObject);
  }

  ~ScopedContentEntry() {
    if (contentStream) {
      Path* shape = &path;
      if (shape->isEmpty()) {
        shape = nullptr;
      }
      drawContext->finishContentEntry(matrix, clip, blendMode, destFormXObject, shape);
    }
  }

  explicit operator bool() const {
    return contentStream != nullptr;
  }

  std::shared_ptr<MemoryWriteStream> stream() {
    return contentStream;
  }

  /* Returns true when we explicitly need the shape of the drawing. */
  bool needShape() {
    switch (blendMode) {
      case BlendMode::Clear:
      case BlendMode::Src:
      case BlendMode::SrcIn:
      case BlendMode::SrcOut:
      case BlendMode::DstIn:
      case BlendMode::DstOut:
      case BlendMode::SrcATop:
      case BlendMode::DstATop:
      case BlendMode::Modulate:
        return true;
      default:
        return false;
    }
  }

  /* Returns true unless we only need the shape of the drawing. */
  bool needSource() {
    return blendMode != BlendMode::Clear;
  }

  /* If the shape is different than the alpha component of the content, then
     * setShape should be called with the shape.  In particular, images and
     * devices have rectangular shape.
     */
  void setShape(const Path& shape) {
    path = shape;
  }

 private:
  PDFExportContext* drawContext = nullptr;
  std::shared_ptr<MemoryWriteStream> contentStream = nullptr;
  BlendMode blendMode = {};
  PDFIndirectReference destFormXObject = {};
  Path path;
  Matrix matrix;
  ClipStack clip;
};

PDFExportContext::PDFExportContext(ISize pageSize, PDFDocumentImpl* document,
                                   const Matrix& transform)
    : _pageSize(pageSize), document(document), _initialTransform(transform) {
  DEBUG_ASSERT(!_pageSize.isEmpty());
  content = MemoryWriteStream::Make();
  contentBuffer = MemoryWriteStream::Make();
}

PDFExportContext::~PDFExportContext() = default;

void PDFExportContext::reset() {
  content->reset();
}

void PDFExportContext::drawFill(const Brush& brush) {
  Path path;
  path.addRect(Rect::MakeSize(_pageSize));
  onDrawPath(Matrix::I(), ClipStack(), path, brush);
};

void PDFExportContext::drawRect(const Rect& rect, const Matrix& matrix, const ClipStack& clip,
                                const Brush& brush, const Stroke* stroke) {
  Path path;
  path.addRect(rect);
  if (stroke) {
    stroke->applyToPath(&path);
  }
  onDrawPath(matrix, clip, path, brush);
}

void PDFExportContext::drawRRect(const RRect& rRect, const Matrix& matrix, const ClipStack& clip,
                                 const Brush& brush, const Stroke* stroke) {
  Path path;
  path.addRRect(rRect);
  if (stroke) {
    stroke->applyToPath(&path);
  }
  onDrawPath(matrix, clip, path, brush);
}

void PDFExportContext::drawPath(const Path& path, const Matrix& matrix, const ClipStack& clip,
                                const Brush& brush) {
  this->onDrawPath(matrix, clip, path, brush);
};

void PDFExportContext::drawShape(std::shared_ptr<Shape> shape, const Matrix& matrix,
                                 const ClipStack& clip, const Brush& brush, const Stroke* stroke) {
  shape = Shape::ApplyStroke(std::move(shape), stroke);
  auto path = ShapeUtils::GetShapeRenderingPath(shape, matrix.getMaxScale());
  this->onDrawPath(matrix, clip, path, brush);
}

void PDFExportContext::drawImage(std::shared_ptr<Image> image, const SamplingOptions& sampling,
                                 const Matrix& matrix, const ClipStack& clip, const Brush& brush) {
  auto rect = Rect::MakeWH(image->width(), image->height());
  onDrawImageRect(image, rect, sampling, matrix, clip, brush);
}

void PDFExportContext::drawImageRect(std::shared_ptr<Image> image, const Rect& srcRect,
                                     const Rect& dstRect, const SamplingOptions& sampling,
                                     const Matrix& matrix, const ClipStack& clip,
                                     const Brush& brush, SrcRectConstraint,
                                     const Rect* /*strictRect*/) {
  // The raster pipeline clamps out-of-range sampling coordinates instead of dropping the draw, so
  // match it by intersecting srcRect with the image bounds and shrinking dstRect accordingly.
  auto bounds =
      Rect::MakeWH(static_cast<float>(image->width()), static_cast<float>(image->height()));
  auto clippedSrc = srcRect;
  if (!clippedSrc.intersect(bounds)) {
    LOGE(
        "PDFExportContext::drawImageRect() The srcRect is outside the image, the draw is skipped!");
    return;
  }
  auto clippedDst = dstRect;
  if (clippedSrc != srcRect) {
    auto scaleX = dstRect.width() / srcRect.width();
    auto scaleY = dstRect.height() / srcRect.height();
    clippedDst = Rect::MakeLTRB(dstRect.left + (clippedSrc.left - srcRect.left) * scaleX,
                                dstRect.top + (clippedSrc.top - srcRect.top) * scaleY,
                                dstRect.left + (clippedSrc.right - srcRect.left) * scaleX,
                                dstRect.top + (clippedSrc.bottom - srcRect.top) * scaleY);
  }
  auto subsetImage = image->makeSubset(clippedSrc);
  if (subsetImage == nullptr) {
    LOGE("PDFExportContext::drawImageRect() Failed to make the image subset, the draw is skipped!");
    return;
  }
  onDrawImageRect(std::move(subsetImage), clippedDst, sampling, matrix, clip, brush);
}
namespace {
enum class BlendFastPath {
  Normal,      // draw normally
  SrcOver,     //< draw as if in srcover mode
  SkipDrawing  //< draw nothing
};

bool just_solid_color(const Brush& brush) {
  return brush.isOpaque() && !brush.colorFilter && !brush.shader;
}

BlendFastPath check_fast_path(const Brush& brush, bool dstIsOpaque) {
  const auto blendMode = brush.blendMode;
  switch (blendMode) {
    case BlendMode::SrcOver:
      return BlendFastPath::SrcOver;
    case BlendMode::Src:
      if (just_solid_color(brush)) {
        return BlendFastPath::SrcOver;
      }
      return BlendFastPath::Normal;
    case BlendMode::Dst:
      return BlendFastPath::SkipDrawing;
    case BlendMode::DstOver:
      if (dstIsOpaque) {
        return BlendFastPath::SkipDrawing;
      }
      return BlendFastPath::Normal;
    case BlendMode::SrcIn:
      if (dstIsOpaque && just_solid_color(brush)) {
        return BlendFastPath::SrcOver;
      }
      return BlendFastPath::Normal;
    case BlendMode::DstIn:
      if (just_solid_color(brush)) {
        return BlendFastPath::SkipDrawing;
      }
      return BlendFastPath::Normal;
    default:
      return BlendFastPath::Normal;
  }
}

void remove_color_filter(Brush& brush) {
  if (auto filter = brush.colorFilter) {
    if (auto shader = brush.shader) {
      shader = shader->makeWithColorFilter(filter);
      brush.shader = shader;
    } else {
      //TODO (YGaurora): filter->filterColor() with color space
    }
    brush.colorFilter = nullptr;
  }
}

Brush clean_paint(const Brush& srcBrush) {
  Brush brush(srcBrush);
  if (brush.blendMode != BlendMode::SrcOver &&
      check_fast_path(brush, false) == BlendFastPath::SrcOver) {
    brush.blendMode = BlendMode::SrcOver;
  }
  if (brush.colorFilter) {
    // We assume here that PDFs all draw in sRGB.
    remove_color_filter(brush);
  }
  return brush;
}

int add_resource(std::unordered_set<PDFIndirectReference>& resources, PDFIndirectReference ref) {
  resources.insert(ref);
  return ref.value;
}

// Detects the (BlendMode::Src + FilterImage<Blur> + maskFilter) draw pattern. Today this shape is
// only produced by BackgroundBlurStyle's lower path, but the check intentionally matches on the
// pattern itself rather than the originating layer style: any caller that ends up in this exact
// combination is known to render incorrectly through the current PDF maskFilter path, so the
// caller treats a positive result as a "PDF cannot express this" guard and skips the draw (see
// TODO at the call site).
bool IsBackgroundBlurStylePattern(const Brush& brush, const Image* image) {
  if (brush.blendMode != BlendMode::Src) {
    return false;
  }
  if (Types::Get(image) != Types::ImageType::Filter) {
    return false;
  }
  const auto* filterImage = static_cast<const FilterImage*>(image);
  return filterImage->filter &&
         Types::Get(filterImage->filter.get()) == Types::ImageFilterType::Blur;
}

// Generates a glyph path at the given resolutionScale to match the hinting result used by GPU
// rasterization. FreeType hinting snaps glyph control points to the pixel grid at the rendered
// font size, so a path obtained at 60px and scaled 4x differs from one obtained directly at 240px.
// By generating the path at the final device font size (fontSize * resolutionScale) and then
// scaling back to logical coordinates, the path shape matches the GPU-rasterized mask used by
// InnerShadowStyle and NoiseStyle.
Path GetGlyphRunPath(const GlyphRun& glyphRun, float resolutionScale) {
  if (resolutionScale <= 0.0f) {
    return {};
  }
  const bool hasScale = resolutionScale != 1.0f;
  const auto scaleMatrix = Matrix::MakeScale(resolutionScale, resolutionScale);
  auto font = glyphRun.font;
  if (hasScale) {
    font = font.makeWithSize(resolutionScale * font.getSize());
  }

  Path path = {};
  for (size_t index = 0; index < glyphRun.glyphCount; index++) {
    auto glyphID = glyphRun.glyphs[index];
    Path glyphPath = {};
    if (!font.getPath(glyphID, &glyphPath)) {
      continue;
    }
    auto glyphMatrix = GetGlyphMatrix(glyphRun, index);
    if (hasScale) {
      glyphMatrix.preScale(1.0f / resolutionScale, 1.0f / resolutionScale);
      glyphMatrix.postConcat(scaleMatrix);
    }
    glyphPath.transform(glyphMatrix);
    path.addPath(glyphPath);
  }
  if (hasScale) {
    auto inverseMatrix = Matrix::MakeScale(1.0f / resolutionScale, 1.0f / resolutionScale);
    path.transform(inverseMatrix);
  }
  return path;
}

}  // namespace

struct PDFExportContext::GlyphRunTextInfo {
  std::shared_ptr<PDFStrike> pdfStrike;
  std::shared_ptr<Typeface> typeface;
  AdvancedTypefaceInfo::FontType fontType = AdvancedTypefaceInfo::FontType::Other;
  std::vector<bool> glyphVisible;
  std::vector<Typeface::GlyphUnicodeSequence> glyphUnicode;
  bool trustedRunOnly = false;
};

namespace {
class GlyphPositioner {
 public:
  GlyphPositioner(std::shared_ptr<MemoryWriteStream> content, float textSkewX, Point origin)
      : content(std::move(content)), currentMatrixOrigin(origin), textSkewX(textSkewX) {
  }
  ~GlyphPositioner() {
    this->flush();
  }
  void flush() {
    if (inText) {
      content->writeText("> Tj\n");
      inText = false;
    }
  }
  // Batches glyphs into one Tj while explicit positions match the accumulated advances; a mismatch
  // (per-glyph placement or kerning) falls back to an explicit Td.
  void setTrustAdvances(bool trust) {
    trustAdvances = trust;
  }
  void setFont(PDFFont* pdfFont, float matrixScale) {
    bool hadPendingText = inText;
    this->flush();
    // A font switch splits the string; reposition to keep the text matrix exact for the new font.
    forceReposition = trustAdvances && hadPendingText;
    _pdfFont = pdfFont;
    // Degenerate sizes would make Td divide by zero, so keep the matrix at a usable unit scale.
    textMatrixScale = matrixScale > 0.0f && std::isfinite(matrixScale) ? matrixScale : 1.0f;
    // Reader 2020.013.20064 incorrectly advances some Type3 fonts https://crbug.com/1226960
    bool convertedToType3 = _pdfFont->getType() == AdvancedTypefaceInfo::FontType::Other;
    bool thousandEM = _pdfFont->strike().strikeSpec.unitsPerEM == 1000;
    viewersAgreeOnAdvancesInFont = thousandEM || !convertedToType3;
  }

  void writeGlyph(uint16_t glyph, float advanceWidth, Point xy) {
    if (!initialized) {
      // Flip the text about the x-axis for the origin swap; Type3 em metrics carry the font size
      // in this matrix instead of Tf.
      PDFUtils::AppendFloat(textMatrixScale, content);
      content->writeText(" 0 ");
      PDFUtils::AppendFloat(-textSkewX * textMatrixScale, content);
      content->writeText(" ");
      PDFUtils::AppendFloat(-textMatrixScale, content);
      content->writeText(" ");
      PDFUtils::AppendFloat(currentMatrixOrigin.x, content);
      content->writeText(" ");
      PDFUtils::AppendFloat(currentMatrixOrigin.y, content);
      content->writeText(" Tm\n");
      initialized = true;
    }
    Point position = xy - currentMatrixOrigin;
    bool advancesMatch = trustAdvances
                             ? !forceReposition &&
                                   FloatNearlyEqual(position.x, XAdvance, kAdvanceTolerance) &&
                                   FloatNearlyZero(position.y, kAdvanceTolerance)
                             : viewersAgreeOnXAdvance && position == Point{XAdvance, 0};
    if (!advancesMatch) {
      this->flush();
      // Td is in text space, which the matrix already scales by textMatrixScale; divide to keep
      // the offset in run coordinates.
      PDFUtils::AppendFloat((position.x - (position.y * textSkewX)) / textMatrixScale, content);
      content->writeText(" ");
      PDFUtils::AppendFloat(-position.y / textMatrixScale, content);
      content->writeText(" Td ");
      currentMatrixOrigin = xy;
      XAdvance = 0;
      viewersAgreeOnXAdvance = true;
      forceReposition = false;
    }
    XAdvance += advanceWidth;
    if (!viewersAgreeOnAdvancesInFont && !trustAdvances) {
      viewersAgreeOnXAdvance = false;
    }
    if (!inText) {
      content->writeText("<");
      inText = true;
    }
    if (_pdfFont->multiByteGlyphs()) {
      PDFUtils::WriteUInt16BE(content, glyph);
    } else {
      PDFUtils::WriteUInt8(content, static_cast<uint8_t>(glyph));
    }
  }

  void writeGlyphAtMatrix(uint16_t glyph, const Matrix& textMatrix) {
    this->flush();
    float values[6];
    textMatrix.get6(values);
    PDFUtils::AppendFloat(values[0], content);
    content->writeText(" ");
    PDFUtils::AppendFloat(values[3], content);
    content->writeText(" ");
    PDFUtils::AppendFloat(values[1], content);
    content->writeText(" ");
    PDFUtils::AppendFloat(values[4], content);
    content->writeText(" ");
    PDFUtils::AppendFloat(values[2], content);
    content->writeText(" ");
    PDFUtils::AppendFloat(values[5], content);
    content->writeText(" Tm\n");
    initialized = true;
    currentMatrixOrigin = Point::Zero();
    XAdvance = 0.0f;
    forceReposition = false;
    viewersAgreeOnXAdvance = true;
    if (!inText) {
      content->writeText("<");
      inText = true;
    }
    if (_pdfFont->multiByteGlyphs()) {
      PDFUtils::WriteUInt16BE(content, glyph);
    } else {
      PDFUtils::WriteUInt8(content, static_cast<uint8_t>(glyph));
    }
  }

 private:
  static constexpr float kAdvanceTolerance = 0.01f;
  std::shared_ptr<MemoryWriteStream> content;
  PDFFont* _pdfFont = nullptr;
  Point currentMatrixOrigin;
  float XAdvance = 0.0f;
  bool viewersAgreeOnAdvancesInFont = true;
  bool viewersAgreeOnXAdvance = true;
  bool trustAdvances = false;
  bool forceReposition = false;
  float textSkewX;
  float textMatrixScale = 1.0f;
  bool inText = false;
  bool initialized = false;
};

bool NeedsNewFont(PDFFont* font, GlyphID glyphID, AdvancedTypefaceInfo::FontType initialFontType) {
  if (!font || !font->hasGlyph(glyphID)) {
    return true;
  }
  if (initialFontType == AdvancedTypefaceInfo::FontType::Other) {
    return false;
  }

  auto scaleContext = PDFFont::GetScalerContext(font->strike().strikeSpec.typeface,
                                                font->strike().strikeSpec.textSize);
  Path glyphPath;
  bool hasUnmodifiedPath = scaleContext->generatePath(glyphID, false, false, &glyphPath);
  bool convertedToType3 = font->getType() == AdvancedTypefaceInfo::FontType::Other;
  return convertedToType3 == hasUnmodifiedPath;
}

bool TreatAsRegularPDFBlendMode(BlendMode blendMode) {
  return PDFUtils::BlendModeName(blendMode) != nullptr;
}

void BeginGlyphRunText(const std::shared_ptr<MemoryWriteStream>& out, bool invisibleText) {
  if (invisibleText) {
    // q/Q isolates the invisible text state from later drawing.
    out->writeText("q\n");
  }
  out->writeText("BT\n");
  if (invisibleText) {
    // 3 = invisible text rendering mode inside the text object.
    out->writeText("3 Tr\n");
  }
}

bool IsValidGlyphUnicodeScalar(Unichar unichar) {
  return unichar > 0 && unichar <= 0x10FFFF && (unichar < 0xD800 || unichar > 0xDFFF);
}

bool IsValidGlyphUnicodeSequence(const Typeface::GlyphUnicodeSequence& sequence) {
  if (sequence.data == nullptr || sequence.size == 0) {
    return false;
  }
  for (size_t i = 0; i < sequence.size; ++i) {
    if (!IsValidGlyphUnicodeScalar(sequence.data[i])) {
      return false;
    }
  }
  return true;
}

bool HasValidGlyphUnicodeSequence(const Typeface& typeface, GlyphID glyphID) {
  return IsValidGlyphUnicodeSequence(typeface.getGlyphUnicodeSequence(glyphID));
}

bool HasActualGlyphUnicodeSequence(const Typeface& typeface, bool isCustom,
                                   const GlyphRun& glyphRun) {
  const auto numGlyphs = typeface.glyphsCount();
  if (numGlyphs == 0) {
    return false;
  }
  const GlyphID lastGlyph =
      isCustom ? static_cast<GlyphID>(numGlyphs) : static_cast<GlyphID>(numGlyphs - 1);
  for (size_t i = 0; i < glyphRun.glyphCount; ++i) {
    const auto glyphID = glyphRun.glyphs[i];
    if (glyphID > lastGlyph || (isCustom && glyphID == 0)) {
      continue;
    }
    if (HasValidGlyphUnicodeSequence(typeface, glyphID)) {
      return true;
    }
  }
  return false;
}

bool HasUsableGlyph(const GlyphRun& glyphRun, size_t index, GlyphID lastGlyph, bool isCustom,
                    const std::vector<bool>* glyphAvailability) {
  if (glyphAvailability != nullptr &&
      (index >= glyphAvailability->size() || !(*glyphAvailability)[index])) {
    return false;
  }
  const auto glyphID = glyphRun.glyphs[index];
  return glyphID <= lastGlyph && !(isCustom && glyphID == 0);
}

bool IsFiniteRect(const Rect& rect) {
  return std::isfinite(rect.left) && std::isfinite(rect.top) && std::isfinite(rect.right) &&
         std::isfinite(rect.bottom);
}

bool IsFiniteStroke(const Stroke& stroke) {
  return std::isfinite(stroke.width) && std::isfinite(stroke.miterLimit);
}

bool GetPageClipBounds(const ClipStack& clip, ISize pageSize, Rect* bounds) {
  if (clip.state() == ClipState::Empty) {
    return false;
  }
  auto result = Rect::MakeSize(pageSize);
  if (result.isEmpty()) {
    return false;
  }
  if (clip.state() != ClipState::WideOpen && !result.intersect(clip.bounds())) {
    return false;
  }
  if (result.isEmpty()) {
    return false;
  }
  *bounds = result;
  return true;
}

bool GetGuaranteedVisibleBounds(const ClipStack& clip, ISize pageSize, Rect* bounds) {
  Rect result = {};
  if (!GetPageClipBounds(clip, pageSize, &result)) {
    return false;
  }
  if (clip.state() != ClipState::WideOpen) {
    const auto& elements = clip.elements();
    for (size_t i = clip.oldestValidIndex(); i < elements.size(); ++i) {
      const auto& element = elements[i];
      if (!element.isValid()) {
        continue;
      }
      if (!result.intersect(element.innerBounds())) {
        return false;
      }
    }
  }
  if (result.isEmpty()) {
    return false;
  }
  *bounds = result;
  return true;
}

struct GlyphBounds {
  Rect rect = {};
  bool provable = false;
};

// Matches GetGlyphRunPath() by measuring glyph bounds with the device-resolution font size.
class GlyphBoundsCalculator {
 public:
  GlyphBoundsCalculator(const GlyphRun& glyphRun, const Matrix& matrix, const Stroke* stroke)
      : glyphRun(glyphRun), matrix(matrix), stroke(stroke), font(glyphRun.font) {
    matrixFinite = matrix.isFinite();
    const auto resolutionScale = matrix.getMaxScale();
    if (std::isfinite(resolutionScale) && resolutionScale > 0.0f) {
      const auto scaledSize = resolutionScale * glyphRun.font.getSize();
      if (std::isfinite(scaledSize)) {
        resolutionProvable = true;
        if (resolutionScale != 1.0f) {
          font = glyphRun.font.makeWithSize(scaledSize);
          inverseResolutionScale = 1.0f / resolutionScale;
          hasResolutionScale = true;
        }
      }
    }
    strokeProvable = stroke == nullptr || IsFiniteStroke(*stroke);
  }

  GlyphBounds getBounds(size_t index) const {
    auto bounds = font.getBounds(glyphRun.glyphs[index]);
    const auto hasGlyphBounds = !bounds.isEmpty();
    auto provable = resolutionProvable && strokeProvable && matrixFinite && IsFiniteRect(bounds);
    auto glyphMatrix = GetGlyphMatrix(glyphRun, index);
    provable = provable && glyphMatrix.isFinite();
    if (hasResolutionScale) {
      glyphMatrix.preScale(inverseResolutionScale, inverseResolutionScale);
    }
    glyphMatrix.mapRect(&bounds);
    provable = provable && IsFiniteRect(bounds);
    if (hasGlyphBounds && stroke != nullptr && strokeProvable) {
      ApplyStrokeToBounds(*stroke, &bounds, matrix, true);
      provable = provable && IsFiniteRect(bounds);
    }
    matrix.mapRect(&bounds);
    provable = provable && IsFiniteRect(bounds);
    return {bounds, provable};
  }

 private:
  const GlyphRun& glyphRun;
  const Matrix& matrix;
  const Stroke* stroke = nullptr;
  Font font;
  bool matrixFinite = false;
  float inverseResolutionScale = 1.0f;
  bool hasResolutionScale = false;
  bool resolutionProvable = false;
  bool strokeProvable = false;
};

bool CanProveGlyphRunBounds(const GlyphRun& glyphRun, const Matrix& matrix, const Stroke* stroke) {
  if (glyphRun.glyphCount == 0 || matrix.hasPerspective() || !matrix.isFinite()) {
    return false;
  }
  // GetGlyphPosition() has no per-glyph RSXform/Matrix placement for the PDF text layout.
  if (HasComplexTransform(glyphRun)) {
    return false;
  }
  if (!std::isfinite(glyphRun.font.getSize())) {
    return false;
  }
  return stroke == nullptr || IsFiniteStroke(*stroke);
}

bool IsGlyphBoundsVisible(const Rect& glyphBounds, const Rect& clipStackBounds) {
  if (!glyphBounds.isEmpty()) {
    return Rect::Intersects(clipStackBounds, glyphBounds);
  }
  return clipStackBounds.contains(glyphBounds.x(), glyphBounds.y());
}

bool GlyphIntersectsClipPath(const Rect& glyphBounds, const Path& clipPath) {
  const auto clipBounds = clipPath.getBounds();
  if (glyphBounds.isEmpty()) {
    if (!clipBounds.contains(glyphBounds.x(), glyphBounds.y())) {
      return false;
    }
    return clipPath.contains(glyphBounds.x(), glyphBounds.y());
  }
  if (!Rect::Intersects(clipBounds, glyphBounds)) {
    return false;
  }
  if (clipPath.contains(glyphBounds)) {
    return true;
  }
  Path boundsPath;
  boundsPath.addRect(glyphBounds);
  if (!boundsPath.addPath(clipPath, PathOp::Intersect)) {
    // Boolean intersection failure cannot prove the glyph is clipped, so keep the text.
    return true;
  }
  return !boundsPath.isEmpty();
}

bool IsGlyphBoundsFullyContained(const Rect& glyphBounds, const Rect& visibleBounds) {
  if (glyphBounds.isEmpty()) {
    return visibleBounds.contains(glyphBounds.x(), glyphBounds.y());
  }
  return visibleBounds.contains(glyphBounds);
}

bool GlyphClusterMatchesTypeface(const std::vector<Typeface::GlyphUnicodeSequence>& glyphUnicode,
                                 const GlyphCluster& cluster) {
  const char* textPtr = cluster.text.data();
  const char* textEnd = textPtr + cluster.text.size();
  for (size_t i = cluster.begin; i < cluster.end; ++i) {
    if (i >= glyphUnicode.size()) {
      return false;
    }
    const auto& sequence = glyphUnicode[i];
    if (sequence.data == nullptr || sequence.size == 0) {
      return false;
    }
    for (size_t j = 0; j < sequence.size; ++j) {
      if (textPtr >= textEnd) {
        return false;
      }
      const char* next = textPtr;
      const auto scalar = NextStrictUTF8(&next, textEnd);
      if (scalar < 0 || static_cast<Unichar>(scalar) != sequence.data[j]) {
        return false;
      }
      textPtr = next;
    }
  }
  return textPtr == textEnd;
}

}  // namespace

bool PDFExportContext::getGlyphRunTextInfo(const GlyphRun& glyphRun, GlyphRunTextInfo* info) {
  if (document == nullptr || glyphRun.glyphCount == 0 || glyphRun.font.getTypeface() == nullptr) {
    return false;
  }
  auto pdfStrike = PDFStrike::Make(document, glyphRun.font);
  if (pdfStrike == nullptr) {
    return false;
  }
  auto typeface = pdfStrike->strikeSpec.typeface;
  if (typeface == nullptr || typeface->glyphsCount() == 0) {
    return false;
  }
  auto advancedInfo = PDFFont::GetAdvancedInfo(typeface, pdfStrike->strikeSpec.textSize, document);
  if (advancedInfo == nullptr) {
    return false;
  }
  const bool isCustom = typeface->isCustom();
  const bool hasRunText = glyphRun.runText != nullptr && !glyphRun.runText->text.empty();
  if (!hasRunText && !HasActualGlyphUnicodeSequence(*typeface, isCustom, glyphRun)) {
    return false;
  }
  if (info != nullptr) {
    info->pdfStrike = std::move(pdfStrike);
    info->typeface = std::move(typeface);
    info->fontType = PDFFont::FontType(*info->pdfStrike, *advancedInfo);
  }
  return true;
}

void PDFExportContext::drawTextBlob(std::shared_ptr<TextBlob> textBlob, const Matrix& matrix,
                                    const ClipStack& clip, const Brush& brush,
                                    const Stroke* stroke) {
  if (textBlob == nullptr) {
    return;
  }
  for (auto glyphRun : *textBlob) {
    onDrawGlyphRun(glyphRun, matrix, clip, brush, stroke);
  }
}

void PDFExportContext::onDrawGlyphRun(const GlyphRun& glyphRun, const Matrix& matrix,
                                      const ClipStack& clip, const Brush& brush,
                                      const Stroke* stroke) {

  auto& font = glyphRun.font;
  if (font.hasColor()) {
    exportGlyphRunAsImage(glyphRun, matrix, clip, brush);
  } else {
    exportGlyphRunAsPath(glyphRun, matrix, clip, brush, stroke);
  }
}

void PDFExportContext::exportGlyphRunAsText(const GlyphRun& glyphRun, const Matrix& matrix,
                                            const ClipStack& clip, const Brush& brush,
                                            const Stroke* stroke,
                                            const std::vector<bool>* glyphAvailability) {
  if (glyphRun.glyphCount == 0) {
    return;
  }
  // Use clip bounds intersected with the page to cull glyphs outside the visible area, preventing
  // ghost text in the PDF text layer that would otherwise be selectable but visually invisible.
  Rect clipStackBounds = {};
  if (!GetPageClipBounds(clip, _pageSize, &clipStackBounds)) {
    return;
  }
  GlyphRunTextInfo textInfo;
  if (!getGlyphRunTextInfo(glyphRun, &textInfo)) {
    return;
  }
  const auto& typeface = *textInfo.typeface;
  const auto numGlyphs = typeface.glyphsCount();
  const bool isCustom = typeface.isCustom();
  const GlyphID lastGlyph =
      isCustom ? static_cast<GlyphID>(numGlyphs) : static_cast<GlyphID>(numGlyphs - 1);
  const auto* runText = glyphRun.runText;
  const bool hasRunText = runText != nullptr && !runText->text.empty();
  const bool hasOffsets = hasRunText && !runText->clusters.empty();

  Rect runOnlyVisibleBounds = {};
  textInfo.trustedRunOnly = hasRunText && !hasOffsets &&
                            CanProveGlyphRunBounds(glyphRun, matrix, stroke) &&
                            GetGuaranteedVisibleBounds(clip, _pageSize, &runOnlyVisibleBounds);

  const bool hasComplexClip = clip.state() == ClipState::Complex;
  Path clipPath;
  if (hasComplexClip) {
    clipPath = PDFGraphicStackState::GetClipPath(clip, Rect::MakeSize(_pageSize));
  }

  GlyphBoundsCalculator boundsCalculator(glyphRun, matrix, stroke);
  textInfo.glyphVisible.assign(glyphRun.glyphCount, false);
  textInfo.glyphUnicode.resize(glyphRun.glyphCount);
  bool hasVisibleGlyph = false;
  bool hasVisibleUnicodeGlyph = false;
  for (size_t i = 0; i < glyphRun.glyphCount; ++i) {
    const bool usable = HasUsableGlyph(glyphRun, i, lastGlyph, isCustom, glyphAvailability);
    if (!usable) {
      textInfo.trustedRunOnly = false;
      continue;
    }
    const auto bounds = boundsCalculator.getBounds(i);
    bool isVisible = IsGlyphBoundsVisible(bounds.rect, clipStackBounds);
    if (isVisible && hasComplexClip && !clipPath.isEmpty()) {
      isVisible = GlyphIntersectsClipPath(bounds.rect, clipPath);
    }
    textInfo.glyphVisible[i] = isVisible;
    if (isVisible) {
      hasVisibleGlyph = true;
      textInfo.glyphUnicode[i] = typeface.getGlyphUnicodeSequence(glyphRun.glyphs[i]);
      if (IsValidGlyphUnicodeSequence(textInfo.glyphUnicode[i])) {
        hasVisibleUnicodeGlyph = true;
      }
    }
    if (textInfo.trustedRunOnly) {
      textInfo.trustedRunOnly =
          bounds.provable && IsGlyphBoundsFullyContained(bounds.rect, runOnlyVisibleBounds);
    }
  }
  const bool needsUnicodeGlyph = !hasOffsets && !textInfo.trustedRunOnly;
  if (needsUnicodeGlyph ? !hasVisibleUnicodeGlyph : !hasVisibleGlyph) {
    return;
  }
  Brush brushPaint(brush);
  brushPaint.maskFilter = nullptr;
  auto paint = clean_paint(brushPaint);
  ScopedContentEntry content(this, matrix, clip, Matrix::I(), paint);
  if (!content) {
    return;
  }
  writeGlyphRunAsText(glyphRun, textInfo, content.stream());
}

void PDFExportContext::writeGlyphRunAsText(const GlyphRun& glyphRun,
                                           const GlyphRunTextInfo& textInfo,
                                           const std::shared_ptr<MemoryWriteStream>& out) {
  if (glyphRun.glyphCount == 0 || out == nullptr) {
    return;
  }
  auto& pdfStrike = textInfo.pdfStrike;
  auto& typeface = textInfo.typeface;

  const auto& glyphRunFont = glyphRun.font;
  auto textSize = pdfStrike->strikeSpec.textSize;
  AdvancedTypefaceInfo::FontType initialFontType = textInfo.fontType;
  // Type3 CharProcs declare metrics only, so this text layer paints nothing and stays in the
  // default render mode; fonts with real glyph outlines must be hidden behind the path.
  const bool emptyType3CharProcs = initialFontType == AdvancedTypefaceInfo::FontType::Other;

  // The size, skewX, and scaleX are applied here.
  float advanceScale = textSize * 1.f / pdfStrike->strikeSpec.unitsPerEM;

  const auto* runText = glyphRun.runText;
  const bool hasOffsets =
      runText != nullptr && !runText->text.empty() && !runText->clusters.empty();

  const bool invisibleText = !emptyType3CharProcs;
  bool textObjectOpen = false;
  // The PDF text matrix flips Y, so GlyphPositioner negates the X skew; non-faux passes +0 to keep
  // the negated matrix entry serializing as -0.
  const float textSkewX = glyphRunFont.isFauxItalic() ? ITALIC_SKEW : 0.0f;
  float textMatrixScale = 1.0f;
  {
    // Destinations are in absolute coordinates.
    auto offset = GetGlyphPosition(glyphRun, 0);
    GlyphPositioner glyphPositioner(out, textSkewX, offset);
    // Custom typefaces with native glyph maps keep the mergeable advance matching path.
    glyphPositioner.setTrustAdvances(typeface->isCustom());
    PDFFont* font = nullptr;

    // Non-monotonic clusters are emitted in source offset order for the hidden text layer; visible
    // glyph order is unchanged.
    GlyphClusterIterator iterator(glyphRun);
    GlyphCluster cluster = {};
    while (iterator.next(&cluster)) {
      bool allVisible = cluster.begin < cluster.end;
      for (size_t i = cluster.begin; i < cluster.end && allVisible; ++i) {
        if (i >= textInfo.glyphVisible.size() || !textInfo.glyphVisible[i]) {
          allVisible = false;
        }
      }
      bool writeActualText = false;
      if (allVisible && !cluster.text.empty() && (hasOffsets || textInfo.trustedRunOnly)) {
        writeActualText = !GlyphClusterMatchesTypeface(textInfo.glyphUnicode, cluster);
      }
      if (writeActualText) {
        if (!textObjectOpen) {
          BeginGlyphRunText(out, invisibleText);
          textObjectOpen = true;
        }
        glyphPositioner.flush();
        out->writeText("/Span<</ActualText ");
        PDFWriteByteString(out, cluster.text.data(), cluster.text.size());
        out->writeText(" >> BDC\n");
      }
      for (size_t index = cluster.begin; index < cluster.end; ++index) {
        if (!textInfo.glyphVisible[index]) {
          continue;
        }
        auto glyphID = glyphRun.glyphs[index];
        // Unmapped glyphs are only written when an ActualText span supplies their text.
        if (!writeActualText && !IsValidGlyphUnicodeSequence(textInfo.glyphUnicode[index])) {
          continue;
        }
        if (!textObjectOpen) {
          BeginGlyphRunText(out, invisibleText);
          textObjectOpen = true;
        }

        if (NeedsNewFont(font, glyphID, initialFontType)) {
          // Not yet specified font or need to switch font.
          font = pdfStrike->getFontResource(glyphID);
          DEBUG_ASSERT(font);
          if (emptyType3CharProcs) {
            font->setMetricOnlyType3(true);
          }
          // Type3 glyphs are normalized to one em, so Tf stays at 1 and the text matrix carries the
          // run's font size; other fonts keep the size in Tf.
          float fontSize = textSize;
          textMatrixScale = 1.0f;
          if (font->getType() == AdvancedTypefaceInfo::FontType::Other) {
            fontSize = 1.0f;
            textMatrixScale = glyphRunFont.getSize();
          }
          glyphPositioner.setFont(font, textMatrixScale);
          PDFWriteResourceName(out, PDFResourceType::Font,
                               add_resource(fontResources, font->indirectReference()));
          out->writeText(" ");
          PDFUtils::AppendFloat(fontSize, out);
          out->writeText(" Tf\n");
        }
        font->noteGlyphUsage(glyphID);
        GlyphID encodedGlyph = font->glyphToPDFFontEncoding(glyphID);
        if (HasComplexTransform(glyphRun)) {
          auto glyphMatrix = GetGlyphMatrix(glyphRun, index);
          Matrix fontMatrix = Matrix::MakeAll(textMatrixScale, -textSkewX * textMatrixScale, 0, 0,
                                              -textMatrixScale, 0);
          glyphMatrix.preConcat(fontMatrix);
          glyphPositioner.writeGlyphAtMatrix(encodedGlyph, glyphMatrix);
        } else {
          auto xy = GetGlyphPosition(glyphRun, index);
          float advance = advanceScale * glyphRunFont.getAdvance(glyphID);
          glyphPositioner.writeGlyph(encodedGlyph, advance, xy);
        }
      }
      if (writeActualText) {
        glyphPositioner.flush();
        out->writeText("EMC\n");
      }
    }
    glyphPositioner.flush();
  }
  if (!textObjectOpen) {
    return;
  }
  out->writeText("ET\n");
  if (invisibleText) {
    out->writeText("Q\n");
  }
}

bool PDFExportContext::drawGlyphRunPath(const GlyphRun& glyphRun, const Matrix& matrix,
                                        const ClipStack& clip, const Brush& brush,
                                        const Stroke* stroke) {
  auto path = GetGlyphRunPath(glyphRun, matrix.getMaxScale());
  if (path.isEmpty()) {
    return false;
  }
  auto shape = Shape::MakeFrom(path);
  drawShape(shape, matrix, clip, brush, stroke);
  return true;
}

bool PDFExportContext::drawGlyphRunImage(const GlyphRun& glyphRun, const Matrix& matrix,
                                         const ClipStack& clip, const Brush& brush,
                                         std::vector<bool>* glyphAvailability) {
  if (glyphAvailability != nullptr) {
    glyphAvailability->assign(glyphRun.glyphCount, false);
  }
  bool hasGlyphImage = false;
  const auto& glyphFont = glyphRun.font;
  for (size_t i = 0; i < glyphRun.glyphCount; ++i) {
    auto glyphID = glyphRun.glyphs[i];
    auto glyphMatrix = GetGlyphMatrix(glyphRun, i);
    auto tempMatrix = matrix;
    Matrix imageMatrix;
    auto glyphImageCodec = glyphFont.getImage(glyphID, nullptr, &imageMatrix);
    if (glyphImageCodec == nullptr) {
      continue;
    }
    if (glyphAvailability != nullptr) {
      (*glyphAvailability)[i] = true;
    }
    hasGlyphImage = true;
    tempMatrix.preConcat(glyphMatrix);
    tempMatrix.preConcat(imageMatrix);

    auto glyphImage = Image::MakeFrom(glyphImageCodec);
    auto rect = Rect::MakeWH(glyphImage->width(), glyphImage->height());
    drawImageRect(std::move(glyphImage), rect, rect, {}, tempMatrix, clip, brush,
                  SrcRectConstraint::Fast);
  }
  return hasGlyphImage;
}

void PDFExportContext::exportGlyphRunAsPath(const GlyphRun& glyphRun, const Matrix& matrix,
                                            const ClipStack& clip, const Brush& brush,
                                            const Stroke* stroke) {
  // Glyph shapes are painted as outlines; pathless runs still reach the shared text eligibility
  // checks so typeface-mapped spaces keep selectable text, and Type3 CharProcs never paint.
  drawGlyphRunPath(glyphRun, matrix, clip, brush, stroke);
  //TODO (YGaurora): maybe hasPerspective()
  Brush transparentBrush = brush;
  transparentBrush.color = Color::Transparent();
  exportGlyphRunAsText(glyphRun, matrix, clip, transparentBrush, stroke, nullptr);
}

void PDFExportContext::exportGlyphRunAsImage(const GlyphRun& glyphRun, const Matrix& matrix,
                                             const ClipStack& clip, const Brush& brush) {
  std::vector<bool> glyphAvailability;
  if (!drawGlyphRunImage(glyphRun, matrix, clip, brush, &glyphAvailability)) {
    return;
  }
  //TODO (YGaurora): maybe hasPerspective()
  Brush transparentBrush = brush;
  transparentBrush.color = Color::Transparent();
  exportGlyphRunAsText(glyphRun, matrix, clip, transparentBrush, nullptr, &glyphAvailability);
}

void PDFExportContext::drawPicture(std::shared_ptr<Picture> picture, const Matrix& matrix,
                                   const ClipStack& clip) {
  picture->playback(this, matrix, clip);
}

void PDFExportContext::drawDropShadowBeforeLayer(const std::shared_ptr<Picture>& picture,
                                                 const DropShadowImageFilter* dropShadowFilter,
                                                 const Matrix& matrix, const ClipStack& clip,
                                                 const Brush& brush) {
  DEBUG_ASSERT(Types::Get(dropShadowFilter->blurFilter.get()) == Types::ImageFilterType::Blur);
  const auto blurFilter =
      static_cast<const GaussianBlurImageFilter*>(dropShadowFilter->blurFilter.get());
  auto copyFilter = ImageFilter::DropShadowOnly(0.f, 0.f, blurFilter->blurrinessX,
                                                blurFilter->blurrinessY, dropShadowFilter->color);

  auto pictureBounds = picture->getBounds();
  auto blurBounds = copyFilter->filterBounds(pictureBounds);
  auto offset = Point::Make(pictureBounds.x() - blurBounds.x(), pictureBounds.y() - blurBounds.y());

  auto surface = Surface::Make(document->context(), static_cast<int>(blurBounds.width()),
                               static_cast<int>(blurBounds.height()), false, 1, false, 0,
                               document->dstColorSpace());
  DEBUG_ASSERT(surface);
  if (surface == nullptr) {
    return;
  }
  auto canvas = surface->getCanvas();

  Paint picturePaint = {};
  picturePaint.setImageFilter(copyFilter);

  auto offsetMatrix =
      Matrix::MakeTrans(-pictureBounds.x() + offset.x, -pictureBounds.y() + offset.y);
  canvas->drawPicture(picture, &offsetMatrix, &picturePaint);

  auto image = surface->makeImageSnapshot();
  if (image) {
    image = image->makeTextureImage(document->context());
    const auto snapshotOffset = Point::Make(pictureBounds.x() - offset.x + dropShadowFilter->dx,
                                            pictureBounds.y() - offset.y + dropShadowFilter->dy);
    auto imageMatrix = matrix;
    imageMatrix.preTranslate(snapshotOffset.x, snapshotOffset.y);
    // The snapshotOffset translation propagates to the brush's space, so apply the inverse to
    // the mask shader to keep it anchored in the original space.
    Brush imageBrush = brush;
    if (imageBrush.maskFilter != nullptr) {
      imageBrush.maskFilter = imageBrush.maskFilter->makeWithMatrix(
          Matrix::MakeTrans(-snapshotOffset.x, -snapshotOffset.y));
    }
    drawImage(std::move(image), SamplingOptions(), imageMatrix, clip, imageBrush);
  }
}

void PDFExportContext::drawInnerShadowAfterLayer(const PictureRecord* record,
                                                 const InnerShadowImageFilter* innerShadowFilter,
                                                 const Matrix& matrix, const ClipStack& clip,
                                                 const Matrix& currentMatrix) {
  MeasureContext measureContext;
  PlaybackContext playbackContext = {};
  record->playback(&measureContext, &playbackContext);
  auto pictureBounds = measureContext.getBounds();
  if (pictureBounds.isEmpty()) {
    return;
  }

  auto surface = Surface::Make(document->context(), static_cast<int>(pictureBounds.width()),
                               static_cast<int>(pictureBounds.height()), false, 1, false, 0,
                               document->dstColorSpace());
  DEBUG_ASSERT(surface);
  auto canvas = surface->getCanvas();
  canvas->translate(-pictureBounds.x(), -pictureBounds.y());

  DEBUG_ASSERT(Types::Get(innerShadowFilter->blurFilter.get()) == Types::ImageFilterType::Blur);
  const auto blurFilter =
      static_cast<const GaussianBlurImageFilter*>(innerShadowFilter->blurFilter.get());
  // Transform (dx, dy) as a vector through the inverse matrix (ignoring translation)
  Matrix invertedMatrix = Matrix::I();
  currentMatrix.invert(&invertedMatrix);
  auto correctedDx = (innerShadowFilter->dx * invertedMatrix.getScaleX()) +
                     (innerShadowFilter->dy * invertedMatrix.getSkewX());
  auto correctedDy = (innerShadowFilter->dx * invertedMatrix.getSkewY()) +
                     (innerShadowFilter->dy * invertedMatrix.getScaleY());
  // Scale blur values by inverse scale. Use getAxisScales() to correctly decompose the scale
  // factors from a matrix that may contain rotation. getScaleX/Y would give wrong values for
  // rotated matrices (e.g., cos(45°) instead of 1.0 for pure rotation).
  auto scales = currentMatrix.getAxisScales();
  auto invScaleX = scales.x != 0.0f ? 1.0f / scales.x : 1.0f;
  auto invScaleY = scales.y != 0.0f ? 1.0f / scales.y : 1.0f;
  auto copyFilter =
      ImageFilter::InnerShadowOnly(correctedDx, correctedDy, blurFilter->blurrinessX * invScaleX,
                                   blurFilter->blurrinessY * invScaleY, innerShadowFilter->color);

  Paint picturePaint = {};
  picturePaint.setImageFilter(copyFilter);

  canvas->saveLayer(&picturePaint);
  {
    auto surfaceContext = canvas->drawContext;
    auto offsetMatrix = Matrix::MakeTrans(-pictureBounds.x(), -pictureBounds.y());
    PlaybackContext tempPlaybackContext(offsetMatrix, clip);
    record->playback(surfaceContext, &tempPlaybackContext);
  }
  canvas->restore();

  {
    auto image = surface->makeImageSnapshot();
    auto imageShader = Shader::MakeImageShader(image);
    imageShader =
        imageShader->makeWithMatrix(Matrix::MakeTrans(pictureBounds.x(), pictureBounds.y()));
    Matrix tempMatrix = matrix;
    tempMatrix.preConcat(currentMatrix);
    PlaybackContext tempPlaybackContext(tempMatrix, clip);
    Brush tempBrush;
    tempBrush.shader = imageShader;
    tempPlaybackContext.setBrush(tempBrush);
    record->playback(this, &tempPlaybackContext);
  }
}

void PDFExportContext::drawBlurLayer(const std::shared_ptr<Picture>& picture,
                                     const std::shared_ptr<ImageFilter>& imageFilter,
                                     const Matrix& matrix, const ClipStack& clip,
                                     const Brush& brush) {
  auto pictureBounds = picture->getBounds();
  auto blurBounds = imageFilter->filterBounds(pictureBounds);
  blurBounds = blurBounds.makeOutset(100, 100);
  Point offset = {pictureBounds.x() - blurBounds.x(), pictureBounds.y() - blurBounds.y()};

  auto surface = Surface::Make(document->context(), static_cast<int>(blurBounds.width()),
                               static_cast<int>(blurBounds.height()), false, 1, false, 0,
                               document->dstColorSpace());
  DEBUG_ASSERT(surface);

  Canvas* canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());

  Paint picturePaint = {};
  picturePaint.setImageFilter(imageFilter);

  auto pictureMatrix = matrix;
  pictureMatrix.postTranslate(-pictureBounds.x() + offset.x, -pictureBounds.y() + offset.y);
  canvas->drawPicture(picture, &pictureMatrix, &picturePaint);

  auto image = surface->makeImageSnapshot();
  if (image) {
    image = image->makeTextureImage(document->context());
    auto imageMatrix = matrix;
    imageMatrix.postTranslate(pictureBounds.x() - offset.x, pictureBounds.y() - offset.y);
    drawImage(std::move(image), SamplingOptions(), imageMatrix, clip, brush);
  }
}

void PDFExportContext::drawLayer(std::shared_ptr<Picture> picture,
                                 std::shared_ptr<ImageFilter> imageFilter, const Matrix& matrix,
                                 const ClipStack& clip, const Brush& brush) {

  if (imageFilter) {
    if (Types::Get(imageFilter.get()) == Types::ImageFilterType::DropShadow) {
      const auto dropShadowFilter = static_cast<const DropShadowImageFilter*>(imageFilter.get());
      drawDropShadowBeforeLayer(picture, dropShadowFilter, matrix, clip, brush);
      if (!dropShadowFilter->shadowOnly) {
        picture->playback(this, matrix, clip);
      }
      return;
    }
    if (Types::Get(imageFilter.get()) == Types::ImageFilterType::InnerShadow) {
      const auto innerShadowFilter = static_cast<const InnerShadowImageFilter*>(imageFilter.get());
      PlaybackContext playbackContext = {};
      Matrix currentMatrix = Matrix::I();
      for (const auto& record : picture->records) {
        if (!innerShadowFilter->shadowOnly) {
          record->playback(this, &playbackContext);
        }
        if (record->type() == PictureRecordType::SetMatrix) {
          const auto setMatrix = static_cast<const SetMatrix*>(record.get());
          currentMatrix = setMatrix->matrix;
        }
        drawInnerShadowAfterLayer(record.get(), innerShadowFilter, matrix, clip, currentMatrix);
      }
      return;
    }
    if (Types::Get(imageFilter.get()) == Types::ImageFilterType::Blur) {
      drawBlurLayer(picture, imageFilter, matrix, clip, brush);
      return;
    }
  }
  picture->playback(this, matrix, clip);
}

std::shared_ptr<Data> PDFExportContext::getContent() {
  // Close any graphic-state stack frames that ScopedContentEntry left open. finishContentEntry()
  // intentionally skips drainStack() for regular blend modes so that consecutive draws can reuse
  // the same activeStackState (and avoid re-emitting clip / cm sequences). The residual q's must
  // still be balanced before the stream is sealed into a Form XObject or page content stream.
  activeStackState.drainStack();
  activeStackState = PDFGraphicStackState();
  if (content->bytesWritten() == 0) {
    return Data::MakeEmpty();
  }
  auto buffer = MemoryWriteStream::Make();
  if (!_initialTransform.isIdentity()) {
    PDFUtils::AppendTransform(_initialTransform, buffer);
  }
  if (needsExtraSave) {
    buffer->writeText("q\n");
  }
  content->writeToAndReset(buffer);
  if (needsExtraSave) {
    buffer->writeText("Q\n");
  }
  needsExtraSave = false;
  return buffer->readData();
}

void PDFExportContext::onDrawPath(const Matrix& matrix, const ClipStack& clip, const Path& path,
                                  const Brush& brush) {
  if (brush.maskFilter) {
    this->drawPathWithFilter(matrix, clip, path, Matrix::I(), brush);
    return;
  }

  // Fast path for simple ImageShader rectangle fills.
  // Keep strict constraints to avoid changing non-rectangular/path-based shader behavior.
  Rect pathRect;
  if (!path.isInverseFillType() && path.isRect(&pathRect) && brush.shader) {
    auto [shader, shaderMatrix] = ShaderUtils::UnwrapMatrixShader(brush.shader);
    bool isSimpleImageShader = true;
    if (Types::Get(shader.get()) != Types::ShaderType::Image) {
      isSimpleImageShader = false;
    }
    if (isSimpleImageShader) {
      const auto imageShader = static_cast<const ImageShader*>(shader.get());
      auto image = imageShader->image;
      if (image && imageShader->tileModeX == TileMode::Clamp &&
          imageShader->tileModeY == TileMode::Clamp) {
        auto mappedImageRect = Rect::MakeWH(image->width(), image->height());
        shaderMatrix.mapRect(&mappedImageRect);
        auto sortedPathRect = pathRect.makeSorted();
        auto sortedMappedImageRect = mappedImageRect.makeSorted();
        if (sortedMappedImageRect == sortedPathRect) {
          Brush imageBrush = brush;
          imageBrush.shader = nullptr;
          onDrawImageRect(image, sortedMappedImageRect, imageShader->sampling, matrix, clip,
                          imageBrush);
          return;
        }
      }
    }
  }

  ScopedContentEntry scopedContent(this, matrix, clip, Matrix::I(), brush);
  if (!scopedContent) {
    return;
  }

  if (scopedContent.needShape()) {
    Path shape(path);
    shape.transform(matrix);
    scopedContent.setShape(shape);
  }

  auto stream = scopedContent.stream();
  PDFUtils::EmitPath(path, false, stream);
  PDFUtils::PaintPath(path.getFillType(), stream);
}

void PDFExportContext::onDrawImageRect(std::shared_ptr<Image> image, const Rect& rect,
                                       const SamplingOptions& sampling, const Matrix& matrix,
                                       const ClipStack& clip, const Brush& brush) {
  if (!image) {
    return;
  }

  // First, figure out the src->dst transform and subset the image if needed.
  auto bound = Rect::MakeWH(image->width(), image->height());
  float scaleX = rect.width() / bound.width();
  float scaleY = rect.height() / bound.height();
  float transX = rect.left - (bound.left * scaleX);
  float transY = rect.top - (bound.top * scaleY);
  auto transform = Matrix::I();
  transform.postScale(scaleX, scaleY);
  transform.postTranslate(transX, transY);

  // Alpha-only images need to get their color from the shader, before applying the colorfilter.
  auto modifiedBrush = brush;
  if (image->isAlphaOnly() && modifiedBrush.colorFilter) {
    // must blend alpha image and shader before applying colorfilter.
    auto surface = Surface::Make(document->context(), image->width(), image->height(), false, 1,
                                 false, 0, document->dstColorSpace());
    Canvas* canvas = surface->getCanvas();
    Paint tmpPaint;
    // In the case of alpha images with shaders, the shader's coordinate system is the image's
    // coordiantes.
    tmpPaint.setShader(modifiedBrush.shader);
    tmpPaint.setColor(modifiedBrush.color);
    canvas->clear();
    canvas->drawImage(image, &tmpPaint);
    if (modifiedBrush.shader != nullptr) {
      modifiedBrush.shader = nullptr;
    }
    image = surface->makeImageSnapshot();
    DEBUG_ASSERT(!image->isAlphaOnly());
  }

  if (image->isAlphaOnly()) {
    // The ColorFilter applies to the paint color/shader, not the alpha layer.
    DEBUG_ASSERT(modifiedBrush.colorFilter == nullptr);

    // PDF doesn't seem to allow masking vector graphics with an Image XObject. Must mask with a
    // Form XObject.
    auto maskContext = PDFExportContext(ISize::Make(image->width(), image->height()), document);
    {
      auto canvas = PDFDocumentImpl::MakeCanvas(&maskContext);
      // This clip prevents the mask image shader from covering entire device if unnecessary.
      canvas->clipRect(clip.bounds());
      if (modifiedBrush.maskFilter) {
        Paint tmpPaint;
        auto imageShader =
            Shader::MakeImageShader(image, TileMode::Clamp, TileMode::Clamp, SamplingOptions());
        imageShader = imageShader->makeWithMatrix(transform);
        tmpPaint.setShader(imageShader);
        tmpPaint.setMaskFilter(modifiedBrush.maskFilter);
        canvas->drawRect(rect, tmpPaint);
      } else {
        canvas->concat(transform);
        canvas->drawImage(image, sampling);
      }
    }
    // SkIRect maskDeviceBounds = maskDevice->cs().bounds(maskDevice->bounds()).roundOut();
    auto maskDeviceBounds = Rect::MakeSize(maskContext.pageSize());
    ScopedContentEntry content(this, matrix, clip, Matrix::I(), modifiedBrush);
    if (!content) {
      return;
    }
    auto xObjext = maskContext.makeFormXObjectFromDevice(maskDeviceBounds, true);
    auto graphicState = PDFGraphicState::GetSMaskGraphicState(
        xObjext, false, PDFGraphicState::SMaskMode::Luminosity, document);
    this->setGraphicState(graphicState, content.stream());
    PDFUtils::AppendRectangle(Rect::MakeSize(_pageSize), content.stream());
    PDFUtils::PaintPath(PathFillType::Winding, content.stream());
    this->clearMaskOnGraphicState(content.stream());
    return;
  }
  if (modifiedBrush.maskFilter) {
    // TODO(pdf): BackgroundBlurStyle currently lowers to (BlendMode::Src + FilterImage<Blur> +
    // maskFilter). The PDF maskFilter path cannot express this combination correctly — running
    // it produces visibly wrong output. Skip the draw as a temporary workaround until the PDF
    // backend gains a proper backdrop-blur path. Add a regression test once the real path lands.
    if (IsBackgroundBlurStylePattern(modifiedBrush, image.get())) {
      return;
    }
    // Convert the image into an image shader and route through onDrawPath, which emits the
    // bitmap as a tiling pattern combined with the existing maskFilter machinery. This is the
    // historical PDF path that supports DropShadowStyle's mask-filter case.
    auto imageShader =
        Shader::MakeImageShader(image, TileMode::Clamp, TileMode::Clamp, SamplingOptions());
    imageShader = imageShader->makeWithMatrix(transform);
    modifiedBrush.shader = imageShader;

    Path path;
    path.addRect(rect);
    this->onDrawPath(matrix, clip, path, modifiedBrush);
    return;
  }

  const auto& mapMatrix = transform;
  Matrix scaled;
  // Adjust for origin flip.
  scaled.setScale(1.f, -1.f);
  scaled.postTranslate(0, 1.f);
  // Scale the image up from 1x1 to WxH.
  auto subset = Rect::MakeWH(image->width(), image->height());
  scaled.postScale(subset.width(), subset.height());
  scaled.postConcat(mapMatrix);
  ScopedContentEntry content(this, matrix, clip, scaled, modifiedBrush);
  if (!content) {
    return;
  }
  Path shape;
  shape.addRect(subset);
  shape.transform(mapMatrix);
  if (content.needShape()) {
    content.setShape(shape);
  }
  if (!content.needSource()) {
    return;
  }

  if (auto colorFilter = modifiedBrush.colorFilter) {
    auto imageFilter = ImageFilter::ColorFilter(colorFilter);
    image = image->makeWithFilter(imageFilter);
    if (!image) {
      return;
    }
  }

  PDFIndirectReference pdfImage =
      PDFBitmap::Serialize(image, document, document->metadata().encodingQuality);
  this->drawFormXObject(pdfImage, content.stream(), &shape);
}

namespace {
std::vector<PDFIndirectReference> Sort(const std::unordered_set<PDFIndirectReference>& src) {
  std::vector<PDFIndirectReference> dst;
  dst.reserve(src.size());
  for (auto ref : src) {
    dst.push_back(ref);
  }
  std::sort(dst.begin(), dst.end(),
            [](PDFIndirectReference a, PDFIndirectReference b) { return a.value < b.value; });
  return dst;
}
}  // namespace

std::unique_ptr<PDFDictionary> PDFExportContext::makeResourceDictionary() {
  auto resourceDict = MakePDFResourceDictionary(Sort(graphicStateResources), Sort(shaderResources),
                                                Sort(xObjectResources), Sort(fontResources));
  // Inject the document-wide /CS color space into the Resources/ColorSpace dictionary whenever a
  // target color space has been set. Form XObjects and Tiling Patterns own independent Resources
  // dictionaries (ISO 32000-1 §8.10.1, §8.7.3.3) and cannot inherit ColorSpace from the page, so
  // their content streams that emit "/CS CS" or "/CS cs" would fail in strict PDF readers (Adobe
  // Acrobat, qpdf) when /CS is not declared locally.
  if (auto ref = document->colorSpaceRef()) {
    auto colorSpaceDic = PDFDictionary::Make();
    colorSpaceDic->insertRef("CS", ref);
    resourceDict->insertObject("ColorSpace", std::move(colorSpaceDic));
  }
  return resourceDict;
}

bool PDFExportContext::isContentEmpty() {
  return content->bytesWritten() == 0 && contentBuffer->bytesWritten() == 0;
}

PDFIndirectReference PDFExportContext::makeFormXObjectFromDevice(Rect bounds, bool alpha) {
  auto inverseTransform = Matrix::I();
  if (!_initialTransform.isIdentity()) {
    if (!_initialTransform.invert(&inverseTransform)) {
      LOGE("Layer initial transform should be invertible.");
      inverseTransform.reset();
    }
  }

  const char* colorSpace = alpha ? "DeviceGray" : nullptr;

  auto mediaBox = MakePDFArray(static_cast<int>(bounds.left), static_cast<int>(bounds.top),
                               static_cast<int>(bounds.right), static_cast<int>(bounds.bottom));
  PDFIndirectReference xObject =
      MakePDFFormXObject(document, getContent(), std::move(mediaBox), makeResourceDictionary(),
                         inverseTransform, colorSpace);

  reset();
  return xObject;
}

PDFIndirectReference PDFExportContext::makeFormXObjectFromDevice(bool alpha) {
  return makeFormXObjectFromDevice(
      Rect{0, 0, static_cast<float>(_pageSize.width), static_cast<float>(_pageSize.height)}, alpha);
}

namespace {

void PopulateGraphicStateEntryFromPaint(
    PDFDocumentImpl* document, const Matrix& matrix, Rect deviceBounds, const Brush& brush,
    const Matrix& initialTransform, float textScale, const std::shared_ptr<ColorSpace>& colorSpace,
    PDFGraphicStackState::Entry* entry, std::unordered_set<PDFIndirectReference>* shaderResources,
    std::unordered_set<PDFIndirectReference>* graphicStateResources) {

  entry->matrix = matrix;
  auto color = brush.color;
  color.alpha = 1;
  entry->color = color;
  entry->shaderIndex = -1;

  // PDF treats a shader as a color, so we only set one or the other.
  if (auto shader = brush.shader) {
    // note: we always present the alpha as 1 for the shader, knowing that it will be accounted for
    // when we create our newGraphicsState (below)
    if (Types::Get(shader.get()) == Types::ShaderType::Color) {
      const auto colorShader = static_cast<const ColorShader*>(shader.get());
      if (colorShader->asColor(&color)) {
        color.alpha = 1;
        entry->color = color;
      }
    } else {
      // PDF positions patterns relative to the initial transform, so we need to apply the current
      // transform to the shader parameters.
      auto transform = entry->matrix;
      transform.postConcat(initialTransform);

      // PDF doesn't support kClamp_TileMode, so we simulate it by making a pattern the size of the
      // current clip.
      Rect clipStackBounds = deviceBounds;

      // We need to apply the initial transform to bounds in order to get bounds in a consistent
      // coordinate system.
      initialTransform.mapRect(&clipStackBounds);
      clipStackBounds.roundOut();

      PDFIndirectReference pdfShader =
          PDFShader::Make(document, shader, transform, clipStackBounds, color);
      if (pdfShader) {
        // pdfShader has been canonicalized so we can directly compare pointers.
        entry->shaderIndex = add_resource(*shaderResources, pdfShader);
      }
    }
  }

  auto newGraphicState = PDFGraphicState::GetGraphicStateForPaint(document, brush);
  entry->graphicStateIndex = add_resource(*graphicStateResources, newGraphicState);
  entry->textScaleX = textScale;
  entry->color = ConvertColorSpace(entry->color, colorSpace);
}

}  // namespace

std::shared_ptr<MemoryWriteStream> PDFExportContext::setUpContentEntry(
    const Matrix& matrix, const ClipStack& clip, const Matrix& contentExtraMatrix,
    const Brush& brush, float scale, PDFIndirectReference* destination) {
  DEBUG_ASSERT(!*destination);
  BlendMode blendMode = brush.blendMode;

  if (blendMode == BlendMode::Dst) {
    return nullptr;
  }

  if (!TreatAsRegularPDFBlendMode(blendMode) && blendMode != BlendMode::DstOver) {
    if (!isContentEmpty()) {
      activeStackState.drainStack();
      activeStackState = PDFGraphicStackState();
      *destination = this->makeFormXObjectFromDevice();
      DEBUG_ASSERT(isContentEmpty());
    } else if (blendMode != BlendMode::Src && blendMode != BlendMode::SrcOut) {
      return nullptr;
    }
  }

  if (TreatAsRegularPDFBlendMode(blendMode)) {
    if (!activeStackState.contentStream) {
      if (content->bytesWritten() != 0) {
        content->writeText("Q\nq\n");
        needsExtraSave = true;
      }
      activeStackState = PDFGraphicStackState(content);
    } else {
      DEBUG_ASSERT(activeStackState.contentStream == content);
    }
  } else {
    activeStackState.drainStack();
    activeStackState = PDFGraphicStackState(contentBuffer);
  }

  DEBUG_ASSERT(activeStackState.contentStream);
  auto contentMatrix = matrix * contentExtraMatrix;
  PDFGraphicStackState::Entry entry;
  PopulateGraphicStateEntryFromPaint(document, contentMatrix, Rect::MakeSize(_pageSize), brush,
                                     _initialTransform, scale, document->dstColorSpace(), &entry,
                                     &shaderResources, &graphicStateResources);
  activeStackState.updateMatrixClip(matrix, clip, Rect::MakeSize(_pageSize));
  activeStackState.updateEntryMatrix(entry.matrix);
  activeStackState.updateDrawingState(entry, document->colorSpaceRef());

  return activeStackState.contentStream;
}

void PDFExportContext::finishContentEntry(const Matrix& matrix, const ClipStack& clip,
                                          BlendMode blendMode, PDFIndirectReference destination,
                                          Path* path) {
  DEBUG_ASSERT(blendMode != BlendMode::Dst);
  if (TreatAsRegularPDFBlendMode(blendMode)) {
    DEBUG_ASSERT(!destination);
    return;
  }

  DEBUG_ASSERT(activeStackState.contentStream);

  activeStackState.drainStack();
  activeStackState = PDFGraphicStackState();

  if (blendMode == BlendMode::DstOver) {
    DEBUG_ASSERT(!destination);
    if (contentBuffer->bytesWritten() != 0) {
      if (content->bytesWritten() != 0) {
        contentBuffer->writeText("Q\nq\n");
        needsExtraSave = true;
      }
      contentBuffer->prependToAndReset(content);
      DEBUG_ASSERT(contentBuffer->bytesWritten() == 0);
    }
    return;
  }
  if (contentBuffer->bytesWritten() != 0) {
    if (content->bytesWritten() != 0) {
      content->writeText("Q\nq\n");
      needsExtraSave = true;
    }
    contentBuffer->writeToAndReset(content);
    DEBUG_ASSERT(contentBuffer->bytesWritten() == 0);
  }

  if (!destination) {
    DEBUG_ASSERT((blendMode == BlendMode::Src || blendMode == BlendMode::SrcOut));
    return;
  }

  DEBUG_ASSERT(destination);
  // Changing the current content into a form-xobject will destroy the clip objects which is fine
  // since the xobject will already be clipped. However if source has shape, we need to clip it too,
  // so a copy of the clip is saved.

  Brush stockBrush;
  PDFIndirectReference srcFormXObject;
  if (this->isContentEmpty()) {
    // If nothing was drawn and there's no shape, then the draw was a no-op, but dst needs to be
    // restored for that to be true. If there is shape, then an empty source with Src, SrcIn,
    // SrcOut, DstIn, DstAtop or Modulate reduces to Clear and DstOut or SrcAtop reduces to Dst.
    if (path == nullptr || blendMode == BlendMode::DstOut || blendMode == BlendMode::SrcATop) {
      ScopedContentEntry contentEntry(this, Matrix::I(), ClipStack(), Matrix::I(), stockBrush);
      this->drawFormXObject(destination, contentEntry.stream(), nullptr);
      return;
    } else {
      blendMode = BlendMode::Clear;
    }
  } else {
    srcFormXObject = this->makeFormXObjectFromDevice();
  }

  PDFIndirectReference xObject;
  PDFIndirectReference sMask;
  if (blendMode == BlendMode::SrcATop) {
    xObject = srcFormXObject;
    sMask = destination;
  } else {
    if (path != nullptr) {
      // Draw shape into a form-xobject.
      Brush filledBrush;
      filledBrush.color = Color::Black();
      PDFExportContext shapeContext(_pageSize, document, _initialTransform);
      shapeContext.onDrawPath(matrix, clip, *path, filledBrush);
      xObject = destination;
      sMask = shapeContext.makeFormXObjectFromDevice();
    } else {
      xObject = destination;
      sMask = srcFormXObject;
    }
  }
  this->drawFormXObjectWithMask(xObject, sMask, BlendMode::SrcOver, true);

  if (blendMode == BlendMode::Clear) {
    return;
  } else if (blendMode == BlendMode::Src || blendMode == BlendMode::DstATop) {
    ScopedContentEntry content(this, Matrix::I(), ClipStack(), Matrix::I(), stockBrush);
    if (content) {
      this->drawFormXObject(srcFormXObject, content.stream(), nullptr);
    }
    if (blendMode == BlendMode::Src) {
      return;
    }
  } else if (blendMode == BlendMode::SrcATop) {
    ScopedContentEntry content(this, Matrix::I(), ClipStack(), Matrix::I(), stockBrush);
    if (content) {
      this->drawFormXObject(destination, content.stream(), nullptr);
    }
  }

  DEBUG_ASSERT((blendMode == BlendMode::SrcIn || blendMode == BlendMode::DstIn ||
                blendMode == BlendMode::SrcOut || blendMode == BlendMode::DstOut ||
                blendMode == BlendMode::SrcATop || blendMode == BlendMode::DstATop ||
                blendMode == BlendMode::Modulate));

  if (blendMode == BlendMode::SrcIn || blendMode == BlendMode::SrcOut ||
      blendMode == BlendMode::SrcATop) {
    this->drawFormXObjectWithMask(srcFormXObject, destination, BlendMode::SrcOver,
                                  blendMode == BlendMode::SrcOut);
    return;
  } else {
    auto mode = BlendMode::SrcOver;
    if (blendMode == BlendMode::Modulate) {
      this->drawFormXObjectWithMask(srcFormXObject, destination, BlendMode::SrcOver, false);
      mode = BlendMode::Multiply;
    }
    this->drawFormXObjectWithMask(destination, srcFormXObject, mode,
                                  blendMode == BlendMode::DstOut);
    return;
  }
}

void PDFExportContext::drawFormXObject(PDFIndirectReference xObject,
                                       const std::shared_ptr<MemoryWriteStream>& stream,
                                       Path* shape) {
  auto point = Point::Zero();
  if (shape) {
    // Destinations are in absolute coordinates.
    auto pageXform = document->currentPageTransform();
    // The shape already has localToDevice applied.
    auto shapeBounds = shape->getBounds();
    pageXform.mapRect(&shapeBounds);
    point = Point{shapeBounds.left, shapeBounds.bottom};
  }

  DEBUG_ASSERT(xObject);
  PDFWriteResourceName(stream, PDFResourceType::XObject, add_resource(xObjectResources, xObject));
  stream->writeText(" Do\n");
}

void PDFExportContext::clearMaskOnGraphicState(const std::shared_ptr<MemoryWriteStream>& stream) {
  auto& noSMaskGS = document->noSmaskGraphicState;
  if (!noSMaskGS) {
    auto tmp = PDFDictionary::Make("ExtGState");
    tmp->insertName("SMask", "None");
    noSMaskGS = document->emit(*tmp);
  }
  this->setGraphicState(noSMaskGS, stream);
}

void PDFExportContext::setGraphicState(PDFIndirectReference graphicState,
                                       const std::shared_ptr<MemoryWriteStream>& stream) {
  PDFUtils::ApplyGraphicState(add_resource(graphicStateResources, graphicState), stream);
}

void PDFExportContext::drawFormXObjectWithMask(PDFIndirectReference xObject,
                                               PDFIndirectReference sMask, BlendMode mode,
                                               bool invertClip) {
  DEBUG_ASSERT(sMask);
  Brush brush;
  brush.blendMode = mode;
  ScopedContentEntry content(this, Matrix::I(), ClipStack(), Matrix::I(), brush);
  if (!content) {
    return;
  }

  this->setGraphicState(PDFGraphicState::GetSMaskGraphicState(
                            sMask, invertClip, PDFGraphicState::SMaskMode::Alpha, document),
                        content.stream());
  this->drawFormXObject(xObject, content.stream(), nullptr);
  this->clearMaskOnGraphicState(content.stream());
}

namespace {

std::tuple<std::shared_ptr<Picture>, Matrix> MaskFilterToPicture(
    const ShaderMaskFilter* shaderMaskFilter) {
  auto matrix = Matrix::I();
  auto shader = shaderMaskFilter->getShader();
  while (true) {
    if (Types::Get(shader.get()) == Types::ShaderType::Matrix) {
      const auto matrixShader = static_cast<const MatrixShader*>(shader.get());
      matrix.postConcat(matrixShader->matrix);
      shader = matrixShader->source;
    } else if (Types::Get(shader.get()) == Types::ShaderType::Image) {
      const auto imageShader = static_cast<const ImageShader*>(shader.get());
      auto image = imageShader->image;
      if (Types::Get(image.get()) == Types::ImageType::Picture) {
        const auto pictureImage = static_cast<const PictureImage*>(imageShader->image.get());
        if (pictureImage->matrix) {
          matrix.preConcat(*pictureImage->matrix);
        }
        return {pictureImage->picture, matrix};
      }
      return {nullptr, Matrix::I()};
    } else {
      return {nullptr, Matrix::I()};
    }
  }
};

}  // namespace

void PDFExportContext::drawPathWithFilter(const Matrix& matrix, const ClipStack& clip,
                                          const Path& originPath, const Matrix& pathExtraMatrix,
                                          const Brush& originPaint) {
  DEBUG_ASSERT(originPaint.maskFilter);

  Path path(originPath);
  path.transform(pathExtraMatrix);
  auto maskBound = path.getBounds();

  Brush paint(originPaint);

  if (Types::Get(originPaint.maskFilter.get()) != Types::MaskFilterType::Shader) {
    return;
  }
  const auto shaderMaskFilter = static_cast<const ShaderMaskFilter*>(originPaint.maskFilter.get());
  auto [picture, pictureMatrix] = MaskFilterToPicture(shaderMaskFilter);
  // Inverted masks have no vector Picture representation — always rasterize as bitmap.
  bool useBitmapMask = !picture || shaderMaskFilter->isInverted();

  auto maskContext = makeCongruentDevice();
  if (useBitmapMask) {
    auto surface = Surface::Make(document->context(), static_cast<int>(maskBound.width()),
                                 static_cast<int>(maskBound.height()), false, 1, false, 0,
                                 document->dstColorSpace());
    if (surface == nullptr) {
      LOGE(
          "PDFExportContext::drawPathWithFilter() Failed to create the mask surface, the masked "
          "content is skipped!");
      return;
    }
    Canvas* maskCanvas = surface->getCanvas();
    // The mask shader's coordinates are in the path's space, which starts at maskBound.x/y, while
    // the surface starts at (0, 0).
    auto shader = shaderMaskFilter->getShader();
    if (maskBound.x() != 0 || maskBound.y() != 0) {
      shader = shader->makeWithMatrix(Matrix::MakeTrans(-maskBound.x(), -maskBound.y()));
    }
    // A PDF luminosity SMask reads the RGB brightness, so the shader alpha has to end up in RGB
    // with the result opaque. Both variants below build that with blending rather than a color
    // matrix: a matrix that lights up transparent pixels makes ColorFilterShader mask its own
    // output with the original shader alpha (SrcIn), which crushes the antialiased edge.
    Paint maskPaint;
    if (shaderMaskFilter->isInverted()) {
      // DstOut over a white backdrop gives Cr = 1 - A, then DstOver with an opaque black restores
      // A' = 1 without touching RGB. The region the shader never covers stays white, i.e. unmasked.
      maskCanvas->clear(Color::White());
      maskPaint.setShader(shader);
      maskPaint.setBlendMode(BlendMode::DstOut);
      maskCanvas->drawPaint(maskPaint);
      Paint opaquePaint;
      opaquePaint.setColor(Color::Black());
      opaquePaint.setBlendMode(BlendMode::DstOver);
      maskCanvas->drawPaint(opaquePaint);
    } else {
      // SrcOver of an opaque white with the shader alpha as coverage onto an opaque black backdrop
      // yields Cr = A at Ar = 1. The uncovered region stays black, i.e. fully masked.
      maskCanvas->clear(Color::Black());
      maskPaint.setColor(Color::White());
      maskPaint.setMaskFilter(MaskFilter::MakeShader(shader));
      maskCanvas->drawPaint(maskPaint);
    }

    auto maskImage = surface->makeImageSnapshot();
    if (maskImage == nullptr) {
      LOGE(
          "PDFExportContext::drawPathWithFilter() Failed to snapshot the mask, the masked content "
          "is skipped!");
      return;
    }

    // PDF doesn't seem to allow masking vector graphics with an Image XObject.
    // Must mask with a Form XObject.
    {
      Canvas canvas(maskContext.get());
      canvas.drawImage(maskImage, maskBound.x(), maskBound.y());
    }
  } else {
    Canvas canvas(maskContext.get());
    canvas.concat(pictureMatrix);
    canvas.drawPicture(picture);
  }

  if (!matrix.isIdentity() && paint.shader) {
    paint.shader = paint.shader->makeWithMatrix(pathExtraMatrix);
  }
  ScopedContentEntry contentEntry(this, matrix, clip, Matrix::I(), paint);
  if (!contentEntry) {
    return;
  }

  setGraphicState(PDFGraphicState::GetSMaskGraphicState(
                      maskContext->makeFormXObjectFromDevice(maskBound, true), false,
                      useBitmapMask ? PDFGraphicState::SMaskMode::Luminosity
                                    : PDFGraphicState::SMaskMode::Alpha,
                      document),
                  contentEntry.stream());

  PDFUtils::EmitPath(path, false, contentEntry.stream());

  PDFUtils::PaintPath(path.getFillType(), contentEntry.stream());
  clearMaskOnGraphicState(contentEntry.stream());
}

}  // namespace tgfx
