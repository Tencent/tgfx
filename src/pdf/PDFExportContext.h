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

#pragma once

#include <string>
#include <unordered_set>
#include <vector>
#include "core/DrawContext.h"
#include "core/PictureRecords.h"
#include "core/filters/DropShadowImageFilter.h"
#include "core/filters/InnerShadowImageFilter.h"
#include "pdf/PDFGraphicStackState.h"
#include "pdf/PDFTypes.h"
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/Brush.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/GlyphRun.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Size.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/core/Typeface.h"
#include "tgfx/core/WriteStream.h"

namespace tgfx {

class PDFExportContext : public DrawContext {
 public:
  explicit PDFExportContext(ISize pageSize, PDFDocumentImpl* document,
                            const Matrix& transform = Matrix::I());

  ~PDFExportContext() override;

  void drawFill(const Brush& brush) override;

  void drawRect(const Rect& rect, const Matrix& matrix, const ClipStack& clip, const Brush& brush,
                const Stroke* stroke) override;

  void drawRRect(const RRect& rRect, const Matrix& matrix, const ClipStack& clip,
                 const Brush& brush, const Stroke* stroke) override;

  void drawPath(const Path& path, const Matrix& matrix, const ClipStack& clip,
                const Brush& brush) override;

  void drawShape(std::shared_ptr<Shape> shape, const Matrix& matrix, const ClipStack& clip,
                 const Brush& brush, const Stroke* stroke) override;

  void drawMesh(std::shared_ptr<Mesh>, const Matrix&, const ClipStack&, const Brush&) override {
    // PDF does not support mesh rendering.
  }

  void drawImage(std::shared_ptr<Image> image, const SamplingOptions& sampling,
                 const Matrix& matrix, const ClipStack& clip, const Brush& brush) override;

  void drawImageRect(std::shared_ptr<Image> image, const Rect& srcRect, const Rect& dstRect,
                     const SamplingOptions& sampling, const Matrix& matrix, const ClipStack& clip,
                     const Brush& brush, SrcRectConstraint constraint,
                     const Rect* strictRect = nullptr) override;

  void drawTextBlob(std::shared_ptr<TextBlob> textBlob, const Matrix& matrix, const ClipStack& clip,
                    const Brush& brush, const Stroke* stroke, TextDrawMode mode) override;

  void drawPicture(std::shared_ptr<Picture> picture, const Matrix& matrix,
                   const ClipStack& clip) override;

  void drawLayer(std::shared_ptr<Picture> picture, std::shared_ptr<ImageFilter> filter,
                 const Matrix& matrix, const ClipStack& clip, const Brush& brush) override;

  std::unique_ptr<PDFDictionary> makeResourceDictionary();

  /**
   * Finalizes the content stream and returns its bytes. Drains any open graphic-state frames
   * (balancing residual q's with Q's) and resets the active stack state so the returned stream is
   * self-balanced. The context itself remains usable: callers that intend to keep drawing after
   * this (e.g. makeFormXObjectFromDevice followed by additional draws on the same context) must
   * first call reset() to clear the content buffer; the next setUpContentEntry will then rebuild
   * the graphic-state stack from scratch.
   */
  std::shared_ptr<Data> getContent();

  ISize pageSize() const {
    return _pageSize;
  }

  const Matrix& initialTransform() {
    return _initialTransform;
  }

 private:
  struct GlyphRunTextInfo;

  void reset();

  void onDrawPath(const Matrix& matrix, const ClipStack& clip, const Path& path,
                  const Brush& brush);

  void onDrawImageRect(std::shared_ptr<Image> image, const Rect& rect,
                       const SamplingOptions& sampling, const Matrix& matrix, const ClipStack& clip,
                       const Brush& brush);

  void onDrawGlyphRun(const GlyphRun& glyphRun, const Matrix& matrix, const ClipStack& clip,
                      const Brush& brush, const Stroke* stroke);

  bool drawGlyphRunPath(const GlyphRun& glyphRun, const Matrix& matrix, const ClipStack& clip,
                        const Brush& brush, const Stroke* stroke);

  bool drawGlyphRunImage(const GlyphRun& glyphRun, const Matrix& matrix, const ClipStack& clip,
                         const Brush& brush, std::vector<bool>* glyphAvailability);

  void exportGlyphRunAsText(const GlyphRun& glyphRun, const Matrix& matrix, const ClipStack& clip,
                            const Brush& brush, const Stroke* stroke, bool visible,
                            const std::vector<bool>* glyphAvailability);

  bool getGlyphRunTextInfo(const GlyphRun& glyphRun, GlyphRunTextInfo* info);

  void writeGlyphRunAsText(const GlyphRun& glyphRun, const GlyphRunTextInfo& textInfo,
                           const std::shared_ptr<MemoryWriteStream>& out, bool visible,
                           const std::vector<bool>& glyphVisible,
                           const std::vector<Typeface::GlyphUnicodeSequence>& glyphUnicode,
                           bool trustedRunOnly);

  void exportGlyphRunAsPath(const GlyphRun& glyphRun, const Matrix& matrix, const ClipStack& clip,
                            const Brush& brush, const Stroke* stroke);

  void exportGlyphRunAsImage(const GlyphRun& glyphRun, const Matrix& matrix, const ClipStack& clip,
                             const Brush& brush);

  std::shared_ptr<MemoryWriteStream> setUpContentEntry(const Matrix& matrix, const ClipStack& clip,
                                                       const Matrix& contentExtraMatrix,
                                                       const Brush& brush, float scale,
                                                       PDFIndirectReference* destination);

  void finishContentEntry(const Matrix& matrix, const ClipStack& clip, BlendMode blendMode,
                          PDFIndirectReference destination, Path* path);

  bool isContentEmpty();

  std::shared_ptr<PDFExportContext> makeCongruentDevice() {
    return std::make_shared<PDFExportContext>(pageSize(), document);
  }

  PDFIndirectReference makeFormXObjectFromDevice(bool alpha = false);

  PDFIndirectReference makeFormXObjectFromDevice(Rect bounds, bool alpha = false);

  void drawFormXObjectWithMask(PDFIndirectReference xObject, PDFIndirectReference sMask,
                               BlendMode mode, bool invertClip);

  void clearMaskOnGraphicState(const std::shared_ptr<MemoryWriteStream>& stream);

  void setGraphicState(PDFIndirectReference graphicState,
                       const std::shared_ptr<MemoryWriteStream>& stream);

  void drawFormXObject(PDFIndirectReference xObject,
                       const std::shared_ptr<MemoryWriteStream>& stream, Path* shape);

  void drawDropShadowBeforeLayer(const std::shared_ptr<Picture>& picture,
                                 const DropShadowImageFilter* dropShadowFilter,
                                 const Matrix& matrix, const ClipStack& clip, const Brush& brush);

  void drawInnerShadowAfterLayer(const PictureRecord* record,
                                 const InnerShadowImageFilter* innerShadowFilter,
                                 const Matrix& matrix, const ClipStack& clip,
                                 const Matrix& currentMatrix);

  void drawBlurLayer(const std::shared_ptr<Picture>& picture,
                     const std::shared_ptr<ImageFilter>& imageFilter, const Matrix& matrix,
                     const ClipStack& clip, const Brush& brush);

  void drawPathWithFilter(const Matrix& matrix, const ClipStack& clip, const Path& originPath,
                          const Matrix& pathExtraMatrix, const Brush& originPaint);

  ISize _pageSize = {};
  PDFDocumentImpl* document = nullptr;
  Matrix _initialTransform = {};

  bool needsExtraSave = false;
  std::shared_ptr<MemoryWriteStream> content = nullptr;
  std::shared_ptr<MemoryWriteStream> contentBuffer = nullptr;
  PDFGraphicStackState activeStackState;

  std::unordered_set<PDFIndirectReference> graphicStateResources;
  std::unordered_set<PDFIndirectReference> xObjectResources;
  std::unordered_set<PDFIndirectReference> shaderResources;
  std::unordered_set<PDFIndirectReference> fontResources;

  friend class ScopedContentEntry;
  friend class PDFFont;
};

}  // namespace tgfx
