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

#include <memory>
#include <string>
#include <string_view>
#include "tgfx/core/FontMetrics.h"
#include "tgfx/core/ImageCodec.h"
#include "tgfx/core/PathProvider.h"
#include "tgfx/core/Typeface.h"

namespace tgfx {
/**
 * CustomTypefaceBuilder is the base class for creating custom typefaces.
 */
class CustomTypefaceBuilder {
 public:
  virtual ~CustomTypefaceBuilder() = default;

  /**
   * Sets the font name and style for the typeface.
   */
  void setFontName(const std::string& fontFamily, const std::string& fontStyle);

  /**
   * Sets the font metrics for the typeface. The metrics should be specified in design space
   * coordinates (the same coordinate system as the glyph paths or images). When rendering, metrics
   * will be scaled by (fontSize / unitsPerEm) to convert to pixel values.
   */
  void setMetrics(const FontMetrics& metrics);

  /**
   * Returns the units-per-em value for the typeface.
   */
  int unitsPerEm() const {
    return _unitsPerEm;
  }

  /**
   * Detaches the typeface being built. After this call, the builder remains valid and can be used
   * to add more glyphs, but the returned typeface is no longer linked to this builder. Any later
   * detached typeface will include glyphs from previous detachments. You can safely release the
   * previously detached typeface and use the new one for rendering. All glyphs added to the same
   * typeface builder share internal caches during rendering.
   */
  virtual std::shared_ptr<Typeface> detach() const = 0;

 protected:
  explicit CustomTypefaceBuilder(int unitsPerEm);

  void appendGlyphUnicode(std::string_view utf8);

  std::string _fontFamily;
  std::string _fontStyle;
  FontMetrics _fontMetrics = {};
  int _unitsPerEm = 1;
  uint32_t uniqueID = 0;
  Rect fontBounds = {};
  // GlyphID index into a flat per-font table: index 0 is reserved, glyph i spans
  // [offsets[i], offsets[i + 1]), and the last entry is the sentinel scalar end.
  std::vector<Unichar> _glyphUnicodeScalars = {};
  std::vector<size_t> _glyphUnicodeOffsets = {0, 0};
};

/**
 * PathTypefaceBuilder is a CustomTypefaceBuilder that lets you add glyphs defined by vector paths.
 * Use it to create typefaces from custom vector shapes. The resulting typefaces are render-only and
 * contain just the information needed to display glyphs.
 */
class PathTypefaceBuilder : public CustomTypefaceBuilder {
 public:
  /**
   * Creates a PathTypefaceBuilder with the specified units-per-em value. This value defines the
   * coordinate space in which the glyph paths and font metrics are designed. The default value is
   * 1, meaning all data is expected to be in normalized coordinates. When rendering, all values
   * will be scaled by (fontSize / unitsPerEm). For example, if your glyphs are designed in a
   * 1000x1000 coordinate space, set unitsPerEm to 1000. If your glyph paths are extracted from
   * another font at a specific font size (e.g., 48px), set unitsPerEm to that font size (48).
   */
  explicit PathTypefaceBuilder(int unitsPerEm = 1);

  /**
   * Adds a glyph to the typeface using a vector path. Returns the GlyphID of the new glyph, which
   * is a unique identifier within the typeface, starting from 1. Returns 0 if the glyph cannot be
   * added because the typeface builder is full.
   * @param path The vector path that defines the glyph's outline.
   * @param advance The horizontal advance width of the glyph in design space coordinates. This
   * value determines the spacing between this glyph and the next when rendering text.
   * @param unicode The Unicode scalar mapped to this glyph, or 0 for unknown. A valid Unicode
   * scalar is used for glyph-to-Unicode mapping; other values are treated as unknown.
   */
  GlyphID addGlyph(const Path& path, float advance, Unichar unicode = 0);

  /**
   * Adds a glyph mapped to the Unicode scalar sequence decoded from utf8. Empty input, invalid
   * UTF-8, or values outside the Unicode scalar contract leave the glyph without a mapping.
   */
  GlyphID addGlyph(const Path& path, float advance, std::string_view utf8);

  /**
   * Adds a glyph to the typeface using a PathProvider. The PathProvider is expected to provide the
   * path for the glyph when requested. It may be called from any thread, so it must be thread-safe
   * and immutable after creation. Returns the GlyphID of the new glyph, which is a unique
   * identifier within the typeface, starting from 1. Returns 0 if the glyph cannot be added because
   * the typeface builder is full.
   * @param provider The PathProvider that supplies the glyph's path.
   * @param advance The horizontal advance width of the glyph in design space coordinates.
   * @param unicode The Unicode scalar mapped to this glyph, or 0 for unknown. A valid Unicode
   * scalar is used for glyph-to-Unicode mapping; other values are treated as unknown.
   */
  GlyphID addGlyph(std::shared_ptr<PathProvider> provider, float advance, Unichar unicode = 0);

  /**
   * Adds a glyph mapped to the Unicode scalar sequence decoded from utf8. Empty input, invalid
   * UTF-8, or values outside the Unicode scalar contract leave the glyph without a mapping.
   */
  GlyphID addGlyph(std::shared_ptr<PathProvider> provider, float advance, std::string_view utf8);

  /**
   * Detaches the typeface being built. After this call, the builder remains valid and can be used
   * to add more glyphs, but the returned typeface is no longer linked to this builder. Any later
   * detached typeface will include glyphs from previous detachments. You can safely release the
   * previously detached typeface and use the new one for rendering. All glyphs added to the same
   * typeface builder share internal caches during rendering.
   */
  std::shared_ptr<Typeface> detach() const override;

 private:
  friend class PathUserTypeface;

  struct PathGlyphRecord {
    std::shared_ptr<PathProvider> pathProvider = nullptr;
    float advance = 0.0f;
  };

  std::vector<PathGlyphRecord> glyphRecords = {};
};

/**
 * ImageTypefaceBuilder is a CustomTypefaceBuilder that lets you add glyphs defined by images.
 * Use it to create typefaces from custom images. The resulting typefaces are render-only and
 * contain just the information needed to display glyphs.
 */
class ImageTypefaceBuilder : public CustomTypefaceBuilder {
 public:
  /**
   * Creates an ImageTypefaceBuilder with the specified units-per-em value. This value defines the
   * coordinate space in which the glyph images and font metrics are designed. The default value is
   * 1, meaning all data is expected to be in normalized coordinates. When rendering, all values
   * will be scaled by (fontSize / unitsPerEm). For example, if your glyph images are rasterized
   * from another font at a specific font size (e.g., 48px), set unitsPerEm to that font size (48).
   */
  explicit ImageTypefaceBuilder(int unitsPerEm = 1);

  /**
   * Adds a glyph to the typeface using an ImageCodec. The ImageCodec is expected to provide the
   * image for the glyph when requested. It may be called from any thread, so it must be thread-safe
   * and immutable after creation. Returns the GlyphID of the new glyph, which is a unique
   * identifier within the typeface, starting from 1. Returns 0 if the glyph cannot be added because
   * the typeface builder is full.
   * @param image The ImageCodec that supplies the glyph's image.
   * @param offset The offset from the glyph origin to the top-left corner of the image.
   * @param advance The horizontal advance width of the glyph in design space coordinates.
   * @param unicode The Unicode scalar mapped to this glyph, or 0 for unknown. A valid Unicode
   * scalar is used for glyph-to-Unicode mapping; other values are treated as unknown.
   */
  GlyphID addGlyph(std::shared_ptr<ImageCodec> image, const Point& offset, float advance,
                   Unichar unicode = 0);

  /**
   * Adds a glyph mapped to the Unicode scalar sequence decoded from utf8. Empty input, invalid
   * UTF-8, or values outside the Unicode scalar contract leave the glyph without a mapping.
   */
  GlyphID addGlyph(std::shared_ptr<ImageCodec> image, const Point& offset, float advance,
                   std::string_view utf8);

  std::shared_ptr<Typeface> detach() const override;

 private:
  friend class ImageUserTypeface;

  struct ImageGlyphRecord {
    std::shared_ptr<ImageCodec> image = nullptr;
    Point offset = {};
    float advance = 0.0f;
  };

  std::vector<std::shared_ptr<ImageGlyphRecord>> glyphRecords = {};
};
}  // namespace tgfx
