/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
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

namespace tgfx {
/**
 * RenderMode defines the different modes of rendering a DisplayList.
 */
enum class RenderMode {
  /**
   * Direct rendering mode. In this mode, the display list is rendered directly to the target
   * surface without any caching or optimization.
   */
  Direct,

  /**
   * Partial rendering mode. In this mode, only the dirty regions of the display list are rendered
   * to the target surface. This can improve performance when only a small part of the display list
   * changes. However, enabling partial rendering may cause some blending issues, since all layers
   * are first drawn onto a cached surface before being composited onto the target surface. Partial
   * rendering also requires extra memory (equal to the size of the target surface) to cache the
   * previous frame. This is the default rendering mode.
   */
  Partial,

  /**
   * Tiled rendering mode. In this mode, the display list is split into tiles, and each tile is
   * cached separately. This improves performance by redrawing only the parts of the display list
   * that have changed, and also enables efficient scrolling and zooming using contentOffset and
   * zoomScale. Only the portions of tiles that overlap dirty regions are redrawn, not the entire
   * tile. Tiles reached only by dirty regions outside the viewport are invalidated instead of
   * redrawn; they are rasterized again once the viewport reaches them. Whenever possible, adjacent
   * tiles are combined into a single draw call to reduce the total number of draw calls. Performance is similar to partial rendering when the viewport isn’t
   * zoomed or scrolled, though tiled rendering uses a bit more memory. However, for zooming and
   * scrolling, tiled rendering is much more efficient than partial rendering.
   */
  Tiled
};

/**
 * TileUpdateMode defines how missing tiles are produced in tiled rendering mode when the
 * zoomScale changes or when the viewport scrolls into uncached regions. A missing tile either
 * shows a fallback, which is a coarser rendering of the same content prepared ahead of time or the
 * tile of an earlier zoom scale, and is therefore still usable after the zoom changes, or is
 * rasterized at the current zoomScale. A frame with nothing left to rasterize prepares fallbacks
 * for later zoom instead.
 *
 * TileUpdateMode::Smooth and TileUpdateMode::Fast trade memory for zoom smoothness by keeping up to
 * four fallback levels above the current zoom scale; see setTileSize() for how much memory that
 * reserves.
 */
enum class TileUpdateMode {
  /**
   * Missing tiles are rasterized at the current zoomScale, and no fallback is prepared ahead of
   * time. This produces the highest visual fidelity but may cause frame drops during heavy zoom or
   * pan. A tile cached at another scale still shows in place of one the time budget did not reach.
   * This is the default mode.
   */
  Immediate,

  /**
   * A missing tile shows the fallback covering it as a temporary stand-in, which produces brief
   * zoom blur. While the viewport moves, the budget sharpens those fallbacks one step at a time and
   * no exact tile is rasterized; the tiles at the current zoomScale start filling in once the
   * viewport stops, at most setMaxTilesRefinedPerFrame() per frame to keep the frame rate stable.
   * An area no fallback covers yet is rasterized within the same frame, so the screen always shows
   * content. While the pool is still preparing fallbacks for a later zoom, hasContentChanged() keeps
   * returning true so a caller that renders on demand finishes that work.
   */
  Smooth,

  /**
   * Same as Smooth, except that rasterizing an area no fallback covers yet comes out of the same
   * setMaxTilesRefinedPerFrame() budget as the refinement, so a zoom that uncovers more cells than
   * the budget allows leaves those cells with what covers them, an earlier zoom scale's tiles or
   * the background color. This keeps the frame rate stable during heavy zoom or pan at the cost of
   * longer-lasting blur or background-colored regions.
   */
  Fast
};

}  // namespace tgfx
