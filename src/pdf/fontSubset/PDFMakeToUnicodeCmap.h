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

#include <cstdint>
#include <vector>
#include "tgfx/core/Typeface.h"

namespace tgfx {

class Stream;

// A PDF character code paired with the borrowed Unicode scalar sequence of the glyph it selects.
// The sequence data must stay valid for the duration of PDFMakeCodeToUnicodeCmap.
struct PDFToUnicodeEntry {
  uint16_t code = 0;
  Typeface::GlyphUnicodeSequence sequence = {};
};

// Writes a ToUnicode CMap from explicit PDF character codes in ascending code order.
// `multiByteCodes` selects two-byte codes; single-byte codes above 0xFF are ignored. Entries
// with an empty or invalid sequence are omitted, duplicate codes keep the first entry, and
// nullptr is returned when nothing maps.
std::unique_ptr<Stream> PDFMakeCodeToUnicodeCmap(const std::vector<PDFToUnicodeEntry>& entries,
                                                 bool multiByteCodes);

}  // namespace tgfx
