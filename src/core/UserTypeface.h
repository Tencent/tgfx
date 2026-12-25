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

#include <utility>
#include "core/utils/UniqueID.h"
#include "tgfx/core/FontMetrics.h"
#include "tgfx/core/Stream.h"
#include "tgfx/core/Typeface.h"

namespace tgfx {
class UserTypeface : public Typeface {
 public:
  // Flat immutable mapping: glyph ID g spans scalars[offsets[g], offsets[g + 1]).
  // Index 0 is reserved, the last offset is the sentinel end, and an empty span is unknown.
  struct UnicodeMappingData {
    std::vector<Unichar> scalars = {};
    std::vector<size_t> offsets = {};
  };

  uint32_t builderID() const {
    return _builderID;
  }

  uint32_t uniqueID() const override {
    return _uniqueID;
  }

  std::string fontFamily() const override {
    return _fontFamily;
  }

  std::string fontStyle() const override {
    return _fontStyle;
  }

  int unitsPerEm() const override {
    return _unitsPerEm;
  }

  const FontMetrics& fontMetrics() const {
    return _fontMetrics;
  }

  GlyphID getGlyphID(Unichar) const override {
    return 0;
  }

  std::unique_ptr<Stream> openStream() const override {
    // UserTypeface does not have byte data.
    return nullptr;
  }

  std::shared_ptr<Data> copyTableData(FontTableTag) const override {
    // UserTypeface does not support font tables.
    return nullptr;
  }

  bool isCustom() const override {
    return true;
  }

  bool onComputeBounds(Rect* bounds) const override {
    float invUpem = 1.0f / static_cast<float>(_unitsPerEm);
    bounds->setLTRB(fontBounds.left * invUpem, fontBounds.top * invUpem, fontBounds.right * invUpem,
                    fontBounds.bottom * invUpem);
    return true;
  }

 protected:
  explicit UserTypeface(uint32_t builderID, const std::string& fontFamily,
                        const std::string& fontStyle, const FontMetrics& fontMetrics,
                        const Rect& fontBounds, int unitsPerEm, UnicodeMappingData unicodeMapping)
      : _builderID(builderID), _fontFamily(fontFamily), _fontStyle(fontStyle),
        _fontMetrics(fontMetrics), fontBounds(fontBounds), _unitsPerEm(unitsPerEm),
        _unicodeMapping(std::move(unicodeMapping)) {
  }

 private:
  Typeface::GlyphUnicodeSequence onGetGlyphUnicodeSequence(GlyphID glyphID) const override {
    const auto& offsets = _unicodeMapping.offsets;
    const auto index = static_cast<size_t>(glyphID);
    if (index == 0 || index + 1 >= offsets.size()) {
      return {};
    }
    const auto start = offsets[index];
    const auto end = offsets[index + 1];
    if (start >= end || end > _unicodeMapping.scalars.size()) {
      return {};
    }
    return {_unicodeMapping.scalars.data() + start, end - start};
  }

  std::vector<Unichar> onCreateGlyphToUnicodeMap() const override {
    const auto& offsets = _unicodeMapping.offsets;
    if (offsets.size() < 2) {
      return {};
    }
    // Scalar view: index 0 is reserved, and only single-scalar glyphs map to their scalar.
    std::vector<Unichar> mapping(offsets.size() - 1, 0);
    bool hasMapping = false;
    for (size_t glyphID = 1; glyphID + 1 < offsets.size(); ++glyphID) {
      const auto start = offsets[glyphID];
      const auto end = offsets[glyphID + 1];
      if (start < end && end <= _unicodeMapping.scalars.size() && end - start == 1) {
        mapping[glyphID] = _unicodeMapping.scalars[start];
        hasMapping = true;
      }
    }
    if (!hasMapping) {
      return {};
    }
    return mapping;
  }

  uint32_t _builderID = 0;  // Builder ID for tracking the source builder
  uint32_t _uniqueID = UniqueID::Next();
  std::string _fontFamily;
  std::string _fontStyle;
  FontMetrics _fontMetrics = {};
  Rect fontBounds = {};
  int _unitsPerEm = 1;
  UnicodeMappingData _unicodeMapping = {};
};
}  // namespace tgfx
