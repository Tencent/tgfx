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
#include "ImageUserTypeface.h"
#include "PathUserTypeface.h"
#include "core/utils/UniqueID.h"
#include "tgfx/core/PathProvider.h"

namespace tgfx {

namespace {
bool IsValidGlyphToUnicode(Unichar unicode) {
  return unicode > 0 && unicode <= 0x10FFFF && (unicode < 0xD800 || unicode > 0xDFFF);
}

std::vector<Unichar> SnapshotGlyphToUnicodeMap(const std::vector<Unichar>& mapping,
                                               size_t glyphCount) {
  // Index 0 is reserved and glyph IDs are 1-based, so the logical table size is glyphCount + 1.
  if (mapping.empty() || mapping.size() != glyphCount + 1) {
    return {};
  }
  std::vector<Unichar> snapshot(glyphCount + 1, 0);
  bool hasMapping = false;
  for (size_t glyphID = 1; glyphID <= glyphCount; ++glyphID) {
    auto unicode = mapping[glyphID];
    if (IsValidGlyphToUnicode(unicode)) {
      snapshot[glyphID] = unicode;
      hasMapping = true;
    }
  }
  if (!hasMapping) {
    return {};
  }
  return snapshot;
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

void CustomTypefaceBuilder::setGlyphToUnicodeMap(std::vector<Unichar> mapping) {
  glyphToUnicodeMap = std::move(mapping);
}

PathTypefaceBuilder::PathTypefaceBuilder(int unitsPerEm) : CustomTypefaceBuilder(unitsPerEm) {
}

GlyphID PathTypefaceBuilder::addGlyph(const Path& path, float advance) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    // Reached the maximum number of glyphs. Return an invalid GlyphID
    return 0;
  }
  // GlyphID starts from 1
  auto glyphID = static_cast<GlyphID>(glyphRecords.size() + 1);
  auto bounds = path.getBounds();
  fontBounds.join(bounds);
  glyphRecords.push_back({PathProvider::Wrap(path), advance});
  return glyphID;
}

GlyphID PathTypefaceBuilder::addGlyph(std::shared_ptr<PathProvider> provider, float advance) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    // Reached the maximum number of glyphs. Return an invalid GlyphID
    return 0;
  }
  // GlyphID starts from 1
  auto glyphID = static_cast<GlyphID>(glyphRecords.size() + 1);
  auto bounds = provider->getBounds();
  fontBounds.join(bounds);
  glyphRecords.push_back({std::move(provider), advance});
  return glyphID;
}

std::shared_ptr<Typeface> PathTypefaceBuilder::detach() const {
  if (glyphRecords.empty()) {
    return nullptr;
  }
  auto glyphToUnicode = SnapshotGlyphToUnicodeMap(glyphToUnicodeMap, glyphRecords.size());
  return PathUserTypeface::Make(uniqueID, _fontFamily, _fontStyle, _fontMetrics, fontBounds,
                                _unitsPerEm, glyphRecords, std::move(glyphToUnicode));
}

ImageTypefaceBuilder::ImageTypefaceBuilder(int unitsPerEm) : CustomTypefaceBuilder(unitsPerEm) {
}

GlyphID ImageTypefaceBuilder::addGlyph(std::shared_ptr<ImageCodec> image, const Point& offset,
                                       float advance) {
  if (glyphRecords.size() >= std::numeric_limits<GlyphID>::max()) {
    // Reached the maximum number of glyphs.Return an invalid GlyphID
    return 0;
  }
  auto glyphID = static_cast<GlyphID>(glyphRecords.size() + 1);
  auto bounds = Rect::MakeWH(image->width(), image->height());
  bounds.offset(offset);
  fontBounds.join(bounds);
  glyphRecords.push_back(
      std::make_shared<ImageGlyphRecord>(ImageGlyphRecord{std::move(image), offset, advance}));
  return glyphID;
}

std::shared_ptr<Typeface> ImageTypefaceBuilder::detach() const {
  if (glyphRecords.empty()) {
    return nullptr;
  }
  auto glyphToUnicode = SnapshotGlyphToUnicodeMap(glyphToUnicodeMap, glyphRecords.size());
  return ImageUserTypeface::Make(uniqueID, _fontFamily, _fontStyle, _fontMetrics, fontBounds,
                                 _unitsPerEm, glyphRecords, std::move(glyphToUnicode));
}

}  // namespace tgfx
