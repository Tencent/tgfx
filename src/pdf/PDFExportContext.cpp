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
#include "core/utils/Types.h"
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
#include "tgfx/core/UTF.h"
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

Unichar MapGlyph(const std::vector<Unichar>& glyphToUnicode, GlyphID glyph) {
  return glyph < glyphToUnicode.size() ? glyphToUnicode[glyph] : -1;
}

bool ParseActualUnicodes(const std::string& actualText, size_t glyphCount,
                         std::vector<Unichar>& unicodes) {
  unicodes.clear();
  const char* textPtr = actualText.data();
  const char* textEnd = textPtr + actualText.size();
  while (textPtr < textEnd) {
    auto unicode = UTF::NextUTF8(&textPtr, textEnd);
    if (unicode < 0 || !PDFFont::IsUnicodeScalar(unicode)) {
      unicodes.clear();
      return false;
    }
    unicodes.push_back(unicode);
  }
  if (unicodes.size() != glyphCount) {
    unicodes.clear();
    return false;
  }
  return true;
}

size_t CountVisibleGlyphs(const GlyphRun& glyphRun) {
  size_t count = 0;
  for (size_t index = 0; index < glyphRun.glyphCount; ++index) {
    if (glyphRun.glyphs[index] != 0) {
      ++count;
    }
  }
  return count;
}

bool DecodeActualTextCodepoints(const std::string& actualText,
                                std::vector<std::string>& codepoints) {
  codepoints.clear();
  const char* textPtr = actualText.data();
  const char* textEnd = textPtr + actualText.size();
  while (textPtr < textEnd) {
    const char* codepointStart = textPtr;
    auto unicode = UTF::NextUTF8(&textPtr, textEnd);
    if (unicode < 0 || !PDFFont::IsUnicodeScalar(unicode)) {
      codepoints.clear();
      return false;
    }
    codepoints.emplace_back(codepointStart, static_cast<size_t>(textPtr - codepointStart));
  }
  return true;
}

bool RecordType3Unicode(PDFFont* font, Unichar nativeUnicode, GlyphID encodedGlyph,
                        Unichar actualUnicode) {
  if (!PDFFont::IsUnicodeScalar(actualUnicode)) {
    return false;
  }
  // A valid native mapping wins; otherwise the first actual binding for the code is kept.
  if (nativeUnicode != 0 && PDFFont::IsUnicodeScalar(nativeUnicode)) {
    return nativeUnicode == actualUnicode;
  }
  return font->setActualUnicode(encodedGlyph, actualUnicode);
}

void WriteActualTextStart(const std::shared_ptr<MemoryWriteStream>& out,
                          const std::string& actualText, bool invisibleText) {
  if (invisibleText) {
    // 3 = invisible text rendering mode; q/Q keeps it from leaking into later drawing.
    out->writeText("q\n3 Tr\n");
  }
  out->writeText("/Span<</ActualText ");
  PDFWriteTextString(out, actualText);
  // begin marked-content sequence with an associated property list.
  out->writeText(" >> BDC\n");
}

void WriteActualTextEnd(const std::shared_ptr<MemoryWriteStream>& out, bool invisibleText) {
  out->writeText("EMC\n");
  if (invisibleText) {
    out->writeText("Q\n");
  }
}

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
}  // namespace

void PDFExportContext::drawTextBlob(std::shared_ptr<TextBlob> textBlob, const Matrix& matrix,
                                    const ClipStack& clip, const Brush& brush,
                                    const Stroke* stroke) {
  if (textBlob == nullptr) {
    return;
  }
  const auto& actualText = textBlob->actualText();
  const std::string* blobActualText = actualText.empty() ? nullptr : &actualText;

  size_t runCount = 0;
  for (auto iterator = textBlob->begin(); iterator != textBlob->end(); ++iterator) {
    ++runCount;
  }
  if (runCount == 1) {
    for (auto glyphRun : *textBlob) {
      onDrawGlyphRun(glyphRun, matrix, clip, brush, stroke, blobActualText);
    }
    return;
  }

  // actualText covers only rendered glyphs, so each run takes the code points matching its visible
  // glyphs and zero glyphs consume none.
  std::vector<std::string> codepoints;
  bool splitActualText = false;
  if (blobActualText != nullptr) {
    size_t totalVisibleGlyphs = 0;
    for (auto glyphRun : *textBlob) {
      totalVisibleGlyphs += CountVisibleGlyphs(glyphRun);
    }
    splitActualText = DecodeActualTextCodepoints(actualText, codepoints) &&
                      totalVisibleGlyphs == codepoints.size();
  }
  if (splitActualText) {
    size_t codepointIndex = 0;
    for (auto glyphRun : *textBlob) {
      const auto visibleGlyphCount = CountVisibleGlyphs(glyphRun);
      const std::string* runActualText = nullptr;
      std::string segment;
      if (visibleGlyphCount > 0) {
        for (size_t index = 0; index < visibleGlyphCount; ++index) {
          segment += codepoints[codepointIndex + index];
        }
        codepointIndex += visibleGlyphCount;
        runActualText = &segment;
      }
      onDrawGlyphRun(glyphRun, matrix, clip, brush, stroke, runActualText);
    }
    return;
  }

  const std::string* remainingActualText = blobActualText;
  for (auto glyphRun : *textBlob) {
    const std::string* runActualText = nullptr;
    if (remainingActualText != nullptr && glyphRun.glyphCount > 0 && !glyphRun.font.hasColor()) {
      runActualText = remainingActualText;
      remainingActualText = nullptr;
    }
    onDrawGlyphRun(glyphRun, matrix, clip, brush, stroke, runActualText);
  }
}

void PDFExportContext::onDrawGlyphRun(const GlyphRun& glyphRun, const Matrix& matrix,
                                      const ClipStack& clip, const Brush& brush,
                                      const Stroke* stroke, const std::string* actualText) {

  auto& font = glyphRun.font;
  if (font.hasColor()) {
    exportGlyphRunAsImage(glyphRun, matrix, clip, brush, actualText);
  } else {
    exportGlyphRunAsPath(glyphRun, matrix, clip, brush, stroke, actualText);
  }
}

void PDFExportContext::exportGlyphRunAsText(const GlyphRun& glyphRun, const Matrix& matrix,
                                            const ClipStack& clip, const Brush& brush,
                                            const std::string* actualText, bool visible) {
  if (glyphRun.glyphCount == 0) {
    return;
  }

  const auto& glyphRunFont = glyphRun.font;
  auto pdfStrike = PDFStrike::Make(document, glyphRunFont);
  if (!pdfStrike) {
    return;
  }

  auto typeface = pdfStrike->strikeSpec.typeface;
  auto textSize = pdfStrike->strikeSpec.textSize;

  const auto advancedInfo = PDFFont::GetAdvancedInfo(typeface, textSize, document);
  if (!advancedInfo) {
    return;
  }

  const auto& glyphToUnicode = PDFFont::GetUnicodeMap(*typeface, document);
  if (actualText == nullptr && glyphToUnicode.empty()) {
    return;
  }

  AdvancedTypefaceInfo::FontType initialFontType = PDFFont::FontType(*pdfStrike, *advancedInfo);
  // Type3 CharProcs declare metrics only, so this text layer paints nothing and stays in the
  // default render mode; fonts with real glyph outlines must be hidden behind the path.
  const bool emptyType3CharProcs = initialFontType == AdvancedTypefaceInfo::FontType::Other;

  // The size, skewX, and scaleX are applied here.
  float advanceScale = textSize * 1.f / pdfStrike->strikeSpec.unitsPerEM;

  // Clear everything from the runPaint that will be applied by the strike.
  Brush brushPaint(brush);
  brushPaint.maskFilter = nullptr;
  auto paint = clean_paint(brushPaint);
  ScopedContentEntry content(this, matrix, clip, Matrix::I(), paint);
  if (!content) {
    return;
  }
  auto out = content.stream();

  std::vector<Unichar> actualUnicodes;
  const bool hasPerGlyphActualText =
      actualText != nullptr &&
      ParseActualUnicodes(*actualText, glyphRun.glyphCount, actualUnicodes);
  const bool perCodeType3Candidate =
      hasPerGlyphActualText && initialFontType == AdvancedTypefaceInfo::FontType::Other;
  const bool invisibleText = !visible && !emptyType3CharProcs;
  // Type3 per-code ToUnicode can carry the whole original text only when every glyph gets a
  // reliable entry; buffer BT..ET until that is known so ActualText stays a fallback.
  auto textOut = perCodeType3Candidate ? MemoryWriteStream::Make() : out;
  if (actualText != nullptr && !perCodeType3Candidate) {
    WriteActualTextStart(out, *actualText, invisibleText);
  }
  bool mappingsReliable = perCodeType3Candidate;
  size_t emittedGlyphCount = 0;
  textOut->writeText("BT\n");
  {
    // Destinations are in absolute coordinates.
    // The glyphs bounds go through the localToDevice separately for clipping.
    Matrix pageXform = matrix;
    pageXform.postConcat(document->currentPageTransform());

    const auto numGlyphs = typeface->glyphsCount();
    auto offset = GetGlyphPosition(glyphRun, 0);
    GlyphPositioner glyphPositioner(textOut, glyphRunFont.getMetrics().leading, offset);
    glyphPositioner.setTrustAdvances(actualText != nullptr);
    PDFFont* font = nullptr;

    // Use clip bounds to cull glyphs outside the visible area, preventing ghost text in the PDF
    // text layer that would otherwise be selectable but visually invisible.
    const auto clipStackBounds =
        clip.state() == ClipState::WideOpen ? Rect::MakeSize(_pageSize) : clip.bounds();

    for (size_t index = 0; index < glyphRun.glyphCount; ++index) {
      auto glyphID = glyphRun.glyphs[index];
      // Path/ImageUserTypeface: 1-based glyph IDs, glyphsCount() is max; system fonts are 0-based.
      if (glyphID == 0 || glyphID > numGlyphs) {
        continue;
      }
      auto xy = GetGlyphPosition(glyphRun, index);
      // Skip glyphs outside the clip region to keep visual and text layers consistent.
      auto glyphBounds = glyphRunFont.getBounds(glyphID);
      glyphBounds.scale(advanceScale, advanceScale);
      glyphBounds.offset(xy);
      matrix.mapRect(&glyphBounds);
      if (!glyphBounds.isEmpty() && !Rect::Intersects(clipStackBounds, glyphBounds)) {
        continue;
      }
      if (glyphBounds.isEmpty() && !clipStackBounds.contains(glyphBounds.x(), glyphBounds.y())) {
        continue;
      }

      if (actualText == nullptr) {
        // The per-glyph span needs its own text showing operator.
        glyphPositioner.flush();
        textOut->writeText("/Span<</ActualText ");
        auto unichar = MapGlyph(glyphToUnicode, glyphID);
        auto utf8Text = UTF::ToUTF8(unichar);
        PDFWriteTextString(textOut, utf8Text);
        // begin marked-content sequence with an associated property list.
        textOut->writeText(" >> BDC\n");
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
        float textMatrixScale = 1.0f;
        if (font->getType() == AdvancedTypefaceInfo::FontType::Other) {
          fontSize = 1.0f;
          textMatrixScale = glyphRunFont.getSize();
        }
        glyphPositioner.setFont(font, textMatrixScale);
        PDFWriteResourceName(textOut, PDFResourceType::Font,
                             add_resource(fontResources, font->indirectReference()));
        textOut->writeText(" ");
        PDFUtils::AppendFloat(fontSize, textOut);
        textOut->writeText(" Tf\n");
      }
      font->noteGlyphUsage(glyphID);
      GlyphID encodedGlyph = font->glyphToPDFFontEncoding(glyphID);
      if (font->getType() == AdvancedTypefaceInfo::FontType::Other) {
        if (hasPerGlyphActualText) {
          auto nativeUnicode = MapGlyph(glyphToUnicode, glyphID);
          if (!RecordType3Unicode(font, nativeUnicode, encodedGlyph, actualUnicodes[index])) {
            mappingsReliable = false;
          }
        }
      } else if (perCodeType3Candidate) {
        mappingsReliable = false;
      }
      float advance = advanceScale * glyphRunFont.getAdvance(glyphID);
      glyphPositioner.writeGlyph(encodedGlyph, advance, xy);
      ++emittedGlyphCount;
    }
    glyphPositioner.flush();
    if (actualText == nullptr) {
      textOut->writeText("EMC\n");
    }
  }
  textOut->writeText("ET\n");
  if (perCodeType3Candidate) {
    const bool canRelyOnToUnicode = mappingsReliable && emittedGlyphCount == glyphRun.glyphCount;
    if (!canRelyOnToUnicode) {
      WriteActualTextStart(out, *actualText, invisibleText);
    }
    textOut->writeToAndReset(out);
    if (!canRelyOnToUnicode) {
      WriteActualTextEnd(out, invisibleText);
    }
  } else if (actualText != nullptr) {
    WriteActualTextEnd(out, invisibleText);
  }
}

void PDFExportContext::exportGlyphRunAsPath(const GlyphRun& glyphRun, const Matrix& matrix,
                                            const ClipStack& clip, const Brush& brush,
                                            const Stroke* stroke, const std::string* actualText) {
  // Glyph shapes are always painted as outlines; the text layer below only carries selection data,
  // so its Type3 CharProcs never paint and the visible brush stays on the path.
  auto path = GetGlyphRunPath(glyphRun, matrix.getMaxScale());
  if (path.isEmpty()) {
    return;
  }
  auto shape = Shape::MakeFrom(path);
  drawShape(shape, matrix, clip, brush, stroke);

  //TODO (YGaurora): maybe hasPerspective()
  Brush transparentBrush = brush;
  transparentBrush.color = Color::Transparent();
  exportGlyphRunAsText(glyphRun, matrix, clip, transparentBrush, actualText, false);
}

void PDFExportContext::exportGlyphRunAsImage(const GlyphRun& glyphRun, const Matrix& matrix,
                                             const ClipStack& clip, const Brush& brush,
                                             const std::string* actualText) {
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
    tempMatrix.preConcat(imageMatrix);
    tempMatrix.postConcat(glyphMatrix);

    auto glyphImage = Image::MakeFrom(glyphImageCodec);
    auto rect = Rect::MakeWH(glyphImage->width(), glyphImage->height());
    drawImageRect(std::move(glyphImage), rect, rect, {}, tempMatrix, clip, brush,
                  SrcRectConstraint::Fast);
  }

  //TODO (YGaurora): maybe hasPerspective()
  Brush transparentBrush = brush;
  transparentBrush.color = Color::Transparent();
  exportGlyphRunAsText(glyphRun, matrix, clip, transparentBrush, actualText, false);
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

bool TreatAsRegularPDFBlendMode(BlendMode blendMode) {
  return PDFUtils::BlendModeName(blendMode) != nullptr;
}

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
  activeStackState.updateMatrixClip(matrix, clip);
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
