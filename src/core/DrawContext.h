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
#include <stack>
#include "core/ClipStack.h"
#include "core/utils/OutputGridUtils.h"
#include "tgfx/core/Brush.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Mesh.h"
#include "tgfx/core/Picture.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/SrcRectConstraint.h"
#include "tgfx/core/Stroke.h"

namespace tgfx {
class Surface;
class TextBlob;

/**
 * DrawContext is an abstract class that provides drawing APIs for rendering graphics primitives.
 */
class DrawContext {
 public:
  virtual ~DrawContext() = default;

  /**
   * Fills the entire clip area with the specified Brush.
   */
  virtual void drawFill(const Brush& brush) = 0;

  /**
   * Draws a rectangle with the specified matrix, clip, and brush.
   */
  virtual void drawRect(const Rect& rect, const Matrix& matrix, const ClipStack& clip,
                        const Brush& brush, const Stroke* stroke) = 0;

  /**
   * Draws a rounded rectangle with the specified matrix, clip, and brush.
   */
  virtual void drawRRect(const RRect& rRect, const Matrix& matrix, const ClipStack& clip,
                         const Brush& brush, const Stroke* stroke) = 0;

  /**
   * Draws a path with the specified matrix, clip, and brush.
   */
  virtual void drawPath(const Path& path, const Matrix& matrix, const ClipStack& clip,
                        const Brush& brush) = 0;

  /**
   * Draws a complex Shape with the specified matrix, clip, and brush.
   */
  virtual void drawShape(std::shared_ptr<Shape> shape, const Matrix& matrix, const ClipStack& clip,
                         const Brush& brush, const Stroke* stroke) = 0;

  /**
   * Draws a Mesh with the specified matrix, clip, and brush.
   */
  virtual void drawMesh(std::shared_ptr<Mesh> mesh, const Matrix& matrix, const ClipStack& clip,
                        const Brush& brush) = 0;

  /**
   * Draws an image with the specified sampling options, matrix, clip, and brush.
   */
  virtual void drawImage(std::shared_ptr<Image> image, const SamplingOptions& sampling,
                         const Matrix& matrix, const ClipStack& clip, const Brush& brush) = 0;

  /**
   * Draws a rectangle filled with the specified image, sampling options, matrix, clip, and brush.
   * @param strictRect  Optional. Only effective when constraint == SrcRectConstraint::Strict.
   * If non-null, the shader clamps UV samples within strictRect (in image space). If null,
   * defaults to using srcRect as the clamp range.
   */
  virtual void drawImageRect(std::shared_ptr<Image> image, const Rect& srcRect, const Rect& dstRect,
                             const SamplingOptions& sampling, const Matrix& matrix,
                             const ClipStack& clip, const Brush& brush,
                             SrcRectConstraint constraint, const Rect* strictRect = nullptr) = 0;

  /**
   * Draws a TextBlob with the specified matrix, clip, brush, and optional stroke.
   */
  virtual void drawTextBlob(std::shared_ptr<TextBlob> textBlob, const Matrix& matrix,
                            const ClipStack& clip, const Brush& brush, const Stroke* stroke) = 0;

  /**
   * Draws a Picture with the specified matrix and clip.
   */
  virtual void drawPicture(std::shared_ptr<Picture> picture, const Matrix& matrix,
                           const ClipStack& clip) = 0;

  /**
   * Draws a Picture into an offscreen layer. This offscreen layer is then passed to the image
   * filter (if not nullptr), which generates a new image. This new image is finally drawn using the
   * specified brush.
   */
  virtual void drawLayer(std::shared_ptr<Picture> picture, std::shared_ptr<ImageFilter> filter,
                         const Matrix& matrix, const ClipStack& clip, const Brush& brush) = 0;

  /**
   * Draws an image whose filter chain requires evaluation on the output pixel grid before it is
   * linearly sampled. The default resolves the grid against the known final matrix and explicit
   * clip before forwarding to drawImage(). Recording contexts override this to preserve the
   * requirement for playback.
   */
  virtual void drawImageWithOutputPixelGrid(std::shared_ptr<Image> image,
                                            const SamplingOptions& sampling, const Matrix& matrix,
                                            const ClipStack& clip, const Brush& brush) {
    std::optional<Rect> deviceClip = std::nullopt;
    if (clip.state() != ClipState::WideOpen) {
      deviceClip = clip.bounds();
    }
    auto draw = PrepareOutputGridDraw(image, matrix, deviceClip);
    if (draw == std::nullopt) {
      return;
    }
    if (draw->dstRect.isEmpty()) {
      drawImage(std::move(draw->image), sampling, matrix, clip, brush);
    } else {
      drawImageRect(std::move(draw->image), draw->srcRect, draw->dstRect, sampling, matrix, clip,
                    brush, SrcRectConstraint::Fast);
    }
  }
};
}  // namespace tgfx
