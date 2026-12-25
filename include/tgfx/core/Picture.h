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

#include <atomic>
#include <cstdint>
#include "tgfx/core/Matrix.h"

namespace tgfx {
class PictureRecord;
class Canvas;
class DrawContext;
class ClipStack;
class Image;
class Brush;
class BlockBuffer;
template <typename T>
class PlacementPtr;

/**
 * The Picture class captures the drawing commands made on a Canvas, which can be replayed later.
 * The Picture object is thread-safe and immutable once created. Pictures can be created by a
 * PictureRecorder or loaded from serialized data.
 */
class Picture {
 public:
  /**
   * AbortCallback is an abstract class that allows interrupting the playback of a Picture.
   * Subclasses can override the abort() method to determine whether to stop playback.
   */
  class AbortCallback {
   public:
    virtual ~AbortCallback() = default;

    /**
     * Called before each drawing command during playback. If this returns true, the playback will
     * be aborted immediately.
     */
    virtual bool abort() = 0;
  };

  ~Picture();

  /**
   * Returns true if the Picture contains any drawing commands that fill an unbounded (infinite)
   * area. For example, drawing a Path with an inverse fill type or drawing a Paint to cover the
   * entire canvas.
   */
  bool hasUnboundedFill() const {
    return _hasUnboundedFill;
  }

  /**
   * Returns the bounding box of the Picture. Note that the bounds only include the combined
   * geometry of each drawing command, but some commands may draw outside these bounds. Use the
   * hasUnboundedFill() method to check for this.
   * @param computeTightBounds When true, measures what each drawing command actually covers, such
   *                           as per-glyph text bounds and stroked outlines, instead of the
   *                           conservative font-level bounds. The result costs more to compute and
   *                           may differ slightly from the conservative bounds, so use it where
   *                           the bounds define geometry rather than a culling rectangle.
   */
  Rect getBounds(bool computeTightBounds = false) const;

  /**
   * Replays the drawing commands on the specified canvas. In the case that the commands are
   * recorded, each command in the Picture is sent separately to canvas. To add a single command to
   * draw the Picture to a canvas, call Canvas::drawPicture() instead.
   * @param canvas The receiver of drawing commands.
   * @param callback Optional callback that can abort playback. If callback->abort() returns true,
   *                 playback stops immediately.
   */
  void playback(Canvas* canvas, AbortCallback* callback = nullptr) const;

 private:
  struct ContentHash {
    uint64_t low = 0;
    uint64_t high = 0;

    bool isValid() const {
      return low != 0 || high != 0;
    }
  };
  class ContentHasher;
  struct SamplingRecord {
    const PictureRecord* record;
    const Matrix* matrix;
    bool shapeSampling = false;
  };
  struct CachedContent {
    ContentHash hash;
    std::vector<SamplingRecord> samples;
  };
  ContentHash getContentHash(const Matrix& matrix) const;

  std::unique_ptr<BlockBuffer> blockBuffer;
  std::vector<PlacementPtr<PictureRecord>> records;
  mutable std::atomic<Rect*> bounds = {nullptr};
  mutable std::atomic<Rect*> tightBounds = {nullptr};
  // Null until requested. Cache unsupported pictures as well, using an invalid hash.
  mutable std::atomic<CachedContent*> contentHash = {nullptr};
  // Used for small draw-count thresholds only. Saturate nested counts to keep the hash pointer
  // within the original Picture size on 64-bit platforms.
  uint32_t drawCount = 0;
  bool _hasUnboundedFill = false;

  Picture(std::unique_ptr<BlockBuffer> buffer, std::vector<PlacementPtr<PictureRecord>> records,
          uint64_t drawCount);

  void playback(DrawContext* drawContext, const Matrix& matrix, const ClipStack& clip,
                AbortCallback* callback = nullptr) const;

  std::shared_ptr<Image> asImage(Point* offset, const Matrix* matrix = nullptr,
                                 const ISize* clipSize = nullptr) const;

  const PictureRecord* getFirstDrawRecord(Matrix* matrix = nullptr, ClipStack* clip = nullptr,
                                          Brush* brush = nullptr, bool* hasStroke = nullptr) const;

  friend class MeasureContext;
  friend class RenderContext;
  friend class PictureContext;
  friend class SVGExportContext;
  friend class Image;
  friend class PictureImage;
  friend class Canvas;
  friend class PDFExportContext;
  friend class OpaqueContext;
  friend class MaskContext;
  friend class GeometryShapeContext;
};
}  // namespace tgfx
