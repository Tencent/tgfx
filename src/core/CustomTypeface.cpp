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

#include "tgfx/core/CustomTypeface.h"
#include <cstdint>
#include "ImageUserTypeface.h"
#include "PathUserTypeface.h"
#include "core/utils/StrictUTF8.h"
#include "core/utils/UniqueID.h"
#include "tgfx/core/PathProvider.h"

namespace tgfx {

namespace {
bool IsValidGlyphToUnicode(Unichar unicode) {
  return unicode > 0 && unicode <= 0x10FFFF && (unicode < 0xD800 || unicode > 0xDFFF);
}

void AppendGlyphScalar(std::vector<Unichar>& scalars, std::vector<size_t>& offsets,
                       Unichar unicode) {
  if (IsValidGlyphToUnicode(unicode)) {
    scalars.push_back(unicode);
  }
  offsets.push_back(scalars.size());
}

template <typename Record>
GlyphID AppendGlyphRecord(std::vector<Record>& glyphRecords, Rect& fontBounds, const Rect& bounds,
                          Record record) {
  fontBounds.join(bounds);
  glyphRecords.push_back(std::move(record));
  return static_cast<GlyphID>(glyphRecords.size());
}

UserTypeface::UnicodeMappingData SnapshotUnicodeMapping(const std::vector<Unichar>& scalars,
                                                        const std::vector<size_t>& offsets) {
  return {scalars, offsets};
}
}  // namespace

CustomTypefaceBuilder::CustomTypefaceBuilder(int unitsPerEm)
    : _unitsPerEm(unitsPerEm > 0 ? unitsPerEm : 1), uniqueID(UniqueID::Next()) {
}

void CustomTypefaceBuilder::setFontName(const std::string& fontFamily,
                                        const std::string& fontStyle) {
  _fontFamily = fontFamily;
  _fontStyle = fontStyle;
}

void CustomTypefaceBuilder::setMetrics(const FontMetrics& metrics) {
  _fontMetrics = metrics;
}

void CustomTypefaceBuilder::appendGlyphUnicode(std::string_view utf8) {
  const auto start = _glyphUnicodeScalars.size();
  if (!utf8.empty()) {
    const char* ptr = utf8.data();
    const char* end = ptr + utf8.size();
    while (ptr < end) {
      const auto unicode = NextStrictUTF8(&ptr, end);
      if (unicode <= 0) {
        _glyphUnicodeScalars.resize(start);
        break;
      }
      _glyphUnicodeScalars.push_back(static_cast<Unichar>(unicode));
    }
  }
  _glyphUnicodeOffsets.push_back(_glyphUnicodeScalars.size());
}

PathTypefaceBuilder::PathTypefaceBuilder(int unitsPerEm) : CustomTypefaceBuilder(unitsPerEm) {
}

GlyphID PathTypefaceBuilder::addGlyph(const Path& path, float advance, Unichar unicode) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    return 0;
  }
  auto glyphID = AppendGlyphRecord(glyphRecords, fontBounds, path.getBounds(),
                                   PathGlyphRecord{PathProvider::Wrap(path), advance});
  AppendGlyphScalar(_glyphUnicodeScalars, _glyphUnicodeOffsets, unicode);
  return glyphID;
}

GlyphID PathTypefaceBuilder::addGlyph(const Path& path, float advance, std::string_view utf8) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    // Reached the maximum number of glyphs. Return an invalid GlyphID
    return 0;
  }
  // GlyphID starts from 1
  auto glyphID = AppendGlyphRecord(glyphRecords, fontBounds, path.getBounds(),
                                   PathGlyphRecord{PathProvider::Wrap(path), advance});
  appendGlyphUnicode(utf8);
  return glyphID;
}

GlyphID PathTypefaceBuilder::addGlyph(std::shared_ptr<PathProvider> provider, float advance,
                                      Unichar unicode) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    return 0;
  }
  auto bounds = provider->getBounds();
  auto glyphID = AppendGlyphRecord(glyphRecords, fontBounds, bounds,
                                   PathGlyphRecord{std::move(provider), advance});
  AppendGlyphScalar(_glyphUnicodeScalars, _glyphUnicodeOffsets, unicode);
  return glyphID;
}

GlyphID PathTypefaceBuilder::addGlyph(std::shared_ptr<PathProvider> provider, float advance,
                                      std::string_view utf8) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    // Reached the maximum number of glyphs. Return an invalid GlyphID
    return 0;
  }
  // GlyphID starts from 1
  auto bounds = provider->getBounds();
  auto glyphID = AppendGlyphRecord(glyphRecords, fontBounds, bounds,
                                   PathGlyphRecord{std::move(provider), advance});
  appendGlyphUnicode(utf8);
  return glyphID;
}

std::shared_ptr<Typeface> PathTypefaceBuilder::detach() const {
  if (glyphRecords.empty()) {
    return nullptr;
  }
  auto unicodeMapping = SnapshotUnicodeMapping(_glyphUnicodeScalars, _glyphUnicodeOffsets);
  return PathUserTypeface::Make(uniqueID, _fontFamily, _fontStyle, _fontMetrics, fontBounds,
                                _unitsPerEm, glyphRecords, std::move(unicodeMapping));
}

ImageTypefaceBuilder::ImageTypefaceBuilder(int unitsPerEm) : CustomTypefaceBuilder(unitsPerEm) {
}

GlyphID ImageTypefaceBuilder::addGlyph(std::shared_ptr<ImageCodec> image, const Point& offset,
                                       float advance, Unichar unicode) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    return 0;
  }
  auto bounds = Rect::MakeWH(image->width(), image->height());
  bounds.offset(offset);
  auto glyphID = AppendGlyphRecord(
      glyphRecords, fontBounds, bounds,
      std::make_shared<ImageGlyphRecord>(ImageGlyphRecord{std::move(image), offset, advance}));
  AppendGlyphScalar(_glyphUnicodeScalars, _glyphUnicodeOffsets, unicode);
  return glyphID;
}

GlyphID ImageTypefaceBuilder::addGlyph(std::shared_ptr<ImageCodec> image, const Point& offset,
                                       float advance, std::string_view utf8) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    // Reached the maximum number of glyphs.Return an invalid GlyphID
    return 0;
  }
  auto bounds = Rect::MakeWH(image->width(), image->height());
  bounds.offset(offset);
  auto glyphID = AppendGlyphRecord(
      glyphRecords, fontBounds, bounds,
      std::make_shared<ImageGlyphRecord>(ImageGlyphRecord{std::move(image), offset, advance}));
  appendGlyphUnicode(utf8);
  return glyphID;
}

std::shared_ptr<Typeface> ImageTypefaceBuilder::detach() const {
  if (glyphRecords.empty()) {
    return nullptr;
  }
  auto unicodeMapping = SnapshotUnicodeMapping(_glyphUnicodeScalars, _glyphUnicodeOffsets);
  return ImageUserTypeface::Make(uniqueID, _fontFamily, _fontStyle, _fontMetrics, fontBounds,
                                 _unitsPerEm, glyphRecords, std::move(unicodeMapping));
}

}  // namespace tgfx
