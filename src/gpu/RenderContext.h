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

#pragma once

#include <optional>
#include "core/DrawContext.h"
#include "gpu/OpsCompositor.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "tgfx/core/GlyphRun.h"

namespace tgfx {

class FilterEvaluationContext;

class RenderContext : public DrawContext {
 public:
  RenderContext(std::shared_ptr<RenderTargetProxy> proxy, uint32_t renderFlags,
                bool clearAll = false, Surface* surface = nullptr,
                std::shared_ptr<ColorSpace> colorSpace = nullptr,
                FilterEvaluationContext* filterContext = nullptr);

  Context* getContext() const {
    return renderTarget->getContext();
  }

  void drawFill(const Brush& brush) override;

  void drawRect(const Rect& rect, const Matrix& matrix, const ClipStack& clip, const Brush& brush,
                const Stroke* stroke) override;

  void drawRRect(const RRect& rRect, const Matrix& matrix, const ClipStack& clip,
                 const Brush& brush, const Stroke* stroke) override;

  void drawPath(const Path& path, const Matrix& matrix, const ClipStack& clip,
                const Brush& brush) override;

  void drawShape(std::shared_ptr<Shape> shape, const Matrix& matrix, const ClipStack& clip,
                 const Brush& brush, const Stroke* stroke) override;

  void drawMesh(std::shared_ptr<Mesh> mesh, const Matrix& matrix, const ClipStack& clip,
                const Brush& brush) override;

  void drawImage(std::shared_ptr<Image> image, const SamplingOptions& sampling,
                 const Matrix& matrix, const ClipStack& clip, const Brush& brush) override;

  void drawImageRect(std::shared_ptr<Image> image, const Rect& srcRect, const Rect& dstRect,
                     const SamplingOptions& sampling, const Matrix& matrix, const ClipStack& clip,
                     const Brush& brush, SrcRectConstraint constraint,
                     const Rect* strictRect = nullptr) override;

  void drawTextBlob(std::shared_ptr<TextBlob> textBlob, const Matrix& matrix, const ClipStack& clip,
                    const Brush& brush, const Stroke* stroke) override;

  void drawPicture(std::shared_ptr<Picture> picture, const Matrix& matrix,
                   const ClipStack& clip) override;

  void drawLayer(std::shared_ptr<Picture> picture, std::shared_ptr<ImageFilter> filter,
                 const Matrix& matrix, const ClipStack& clip, const Brush& brush) override;

  /**
   * Flushes the render context, submitting all pending operations to the drawing manager. Returns
   * true if any operations were submitted.
   */
  bool flush();

  /**
   * Returns true if an image draw in this context was skipped because its fragment processor
   * failed to build. Per-draw failures remain isolated for picture playback; callers that render
   * an internal source window can use this to reject an otherwise transparent target.
   */
  bool hadDrawFailure() const {
    return drawFailed;
  }

  const std::shared_ptr<ColorSpace>& colorSpace() const {
    return _colorSpace;
  }

 private:
  /**
   * Draws glyphs using direct mask rendering. Glyphs that fail to render (too large for atlas,
   * etc.) are recorded in rejectedIndices if provided.
   */
  void drawGlyphsAsDirectMask(const GlyphRun& sourceGlyphRun, const Matrix& matrix,
                              const ClipStack& clip, const Brush& brush, const Stroke* stroke,
                              const Rect& localClipBounds, std::vector<size_t>* rejectedIndices);

  void drawGlyphAsPath(const Font& font, GlyphID glyphID, const Matrix& glyphMatrix,
                       const Matrix& matrix, const ClipStack& clip, const Brush& brush,
                       const Stroke* stroke, Rect& localClipBounds);

  void drawGlyphsAsTransformedMask(const GlyphRun& sourceGlyphRun,
                                   const std::vector<size_t>& glyphIndices, const Matrix& matrix,
                                   const ClipStack& clip, const Brush& brush, const Stroke* stroke);

  std::shared_ptr<RenderTargetProxy> renderTarget = nullptr;
  uint32_t renderFlags = 0;
  Surface* surface = nullptr;
  std::shared_ptr<OpsCompositor> opsCompositor = nullptr;
  std::shared_ptr<ColorSpace> _colorSpace = nullptr;
  FilterEvaluationContext* filterContext = nullptr;
  bool drawFailed = false;

  Rect getClipBounds(const ClipStack& clip);
  OpsCompositor* getOpsCompositor(bool discardContent = false);
  void replaceRenderTarget(std::shared_ptr<RenderTargetProxy> newRenderTarget,
                           std::shared_ptr<Image> oldContent);

  friend class Surface;
};
}  // namespace tgfx
