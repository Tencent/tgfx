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

#include "PDFMakeToUnicodeCmap.h"
#include <algorithm>
#include "pdf/PDFUtils.h"
#include "tgfx/core/Stream.h"
#include "tgfx/core/Typeface.h"
#include "tgfx/core/WriteStream.h"

namespace tgfx {

namespace {
void AppendToUnicodeHeader(const std::shared_ptr<MemoryWriteStream>& cmap, bool multibyte) {
  // 12 dict begin: 12 is an Adobe-suggested value. Shall not change.
  // It's there to prevent old version Adobe Readers from malfunctioning.
  const char* kHeader =
      "/CIDInit /ProcSet findresource begin\n"
      "12 dict begin\n"
      "begincmap\n";
  cmap->writeText(kHeader);

  // The /CIDSystemInfo must be consistent to the one in
  // SkPDFFont::populateCIDFont().
  // We can not pass over the system info object here because the format is
  // different. This is not a reference object.
  const char* kSysInfo =
      "/CIDSystemInfo\n"
      "<<  /Registry (Adobe)\n"
      "/Ordering (UCS)\n"
      "/Supplement 0\n"
      ">> def\n";
  cmap->writeText(kSysInfo);

  // The CMapName must be consistent to /CIDSystemInfo above.
  // /CMapType 2 means ToUnicode.
  // Codespace range just tells the PDF processor the valid range.
  const char* kTypeInfoHeader =
      "/CMapName /Adobe-Identity-UCS def\n"
      "/CMapType 2 def\n"
      "1 begincodespacerange\n";
  cmap->writeText(kTypeInfoHeader);
  if (multibyte) {
    cmap->writeText("<0000> <FFFF>\n");
  } else {
    cmap->writeText("<00> <FF>\n");
  }
  cmap->writeText("endcodespacerange\n");
}

void AppendCmapFooter(const std::shared_ptr<MemoryWriteStream>& cmap) {
  const char footer[] =
      "endcmap\n"
      "CMapName currentdict /CMap defineresource pop\n"
      "end\n"
      "end";
  cmap->writeText(footer);
}

struct CodeSequence {
  uint16_t fCode;
  const Unichar* fUnicode;
  size_t fLength;
  bool operator<(const CodeSequence& other) const {
    return fCode < other.fCode;
  }
};

struct BFRange {
  uint16_t fStart;
  uint16_t fEnd;
  Unichar fUnicode;
};

bool IsValidUnicodeScalar(Unichar unicode) {
  return unicode > 0 && unicode <= 0x10FFFF && (unicode < 0xD800 || unicode > 0xDFFF);
}

bool IsBmpScalar(Unichar unicode) {
  return unicode <= 0xFFFF && IsValidUnicodeScalar(unicode);
}

bool IsValidSequence(const Typeface::GlyphUnicodeSequence& sequence) {
  if (sequence.data == nullptr || sequence.size == 0) {
    return false;
  }
  for (size_t i = 0; i < sequence.size; ++i) {
    if (!IsValidUnicodeScalar(sequence.data[i])) {
      return false;
    }
  }
  return true;
}

void WriteCode(const std::shared_ptr<MemoryWriteStream>& cmap, bool multiByte, uint16_t code) {
  if (multiByte) {
    PDFUtils::WriteUInt16BE(cmap, code);
  } else {
    PDFUtils::WriteUInt8(cmap, static_cast<uint8_t>(code));
  }
}

void AppendBFCharSection(const std::vector<CodeSequence>& bfChar, bool multiByte,
                         const std::shared_ptr<MemoryWriteStream>& cmap) {
  // PDF spec defines that every bf* list can have at most 100 entries.
  for (size_t i = 0; i < bfChar.size(); i += 100) {
    auto count = static_cast<int>(bfChar.size() - i);
    count = std::min(count, 100);
    cmap->writeText(std::to_string(count));
    cmap->writeText(" beginbfchar\n");
    for (size_t j = 0; j < static_cast<size_t>(count); ++j) {
      const auto& entry = bfChar[i + j];
      cmap->writeText("<");
      WriteCode(cmap, multiByte, entry.fCode);
      cmap->writeText("> <");
      for (size_t k = 0; k < entry.fLength; ++k) {
        PDFUtils::WriteUTF16beHex(cmap, entry.fUnicode[k]);
      }
      cmap->writeText(">\n");
    }
    cmap->writeText("endbfchar\n");
  }
}

void AppendBFRangeSection(const std::vector<BFRange>& bfRange, bool multiByte,
                          const std::shared_ptr<MemoryWriteStream>& cmap) {
  // PDF spec defines that every bf* list can have at most 100 entries.
  for (size_t i = 0; i < bfRange.size(); i += 100) {
    int count = static_cast<int>(bfRange.size() - i);
    count = std::min(count, 100);
    cmap->writeText(std::to_string(count));
    cmap->writeText(" beginbfrange\n");
    for (size_t j = 0; j < static_cast<size_t>(count); ++j) {
      cmap->writeText("<");
      WriteCode(cmap, multiByte, bfRange[i + j].fStart);
      cmap->writeText("> <");
      WriteCode(cmap, multiByte, bfRange[i + j].fEnd);
      cmap->writeText("> <");
      PDFUtils::WriteUTF16beHex(cmap, bfRange[i + j].fUnicode);
      cmap->writeText(">\n");
    }
    cmap->writeText("endbfrange\n");
  }
}

// Generate <bfchar> and <bfrange> table according to PDF spec 1.4 and Adobe
// Technote 5014.
// The function is not static so we can test it in unit tests.
//
// Current implementation guarantees bfchar and bfrange entries do not overlap.
//
// Current implementation does not attempt aggressive optimizations against
// following case because the specification is not clear.
//
// 4 beginbfchar          1 beginbfchar
// <0003> <0013>          <0020> <0014>
// <0005> <0015>    to    endbfchar
// <0007> <0017>          1 beginbfrange
// <0020> <0014>          <0003> <0007> <0013>
// endbfchar              endbfrange
//
// Adobe Technote 5014 said: "Code mappings (unlike codespace ranges) may
// overlap, but succeeding maps supersede preceding maps."
//
// In case of searching text in PDF, bfrange will have higher precedence so
// typing char id 0x0014 in search box will get glyph id 0x0004 first.  However,
// the spec does not mention how will this kind of conflict being resolved.
//
// For the worst case (having 65536 continuous unicode and we use every other
// one of them), the possible savings by aggressive optimization is 416KB
// pre-compressed and does not provide enough motivation for implementation.
void AppendCmapSections(const std::vector<CodeSequence>& sequences, bool multiByteCodes,
                        const std::shared_ptr<MemoryWriteStream>& cmap) {
  std::vector<CodeSequence> bfCharEntries;
  std::vector<BFRange> bfRangeEntries;
  size_t i = 0;
  while (i < sequences.size()) {
    const auto& first = sequences[i];
    if (!multiByteCodes || first.fLength != 1 || !IsBmpScalar(first.fUnicode[0])) {
      bfCharEntries.push_back(first);
      ++i;
      continue;
    }
    BFRange range = {first.fCode, first.fCode, first.fUnicode[0]};
    ++i;
    while (i < sequences.size()) {
      const auto& next = sequences[i];
      const int delta = static_cast<int>(next.fCode) - static_cast<int>(range.fStart);
      // A bfrange must not change the high byte of two-byte codes.
      if (next.fLength != 1 || !IsBmpScalar(next.fUnicode[0]) || next.fCode != range.fEnd + 1 ||
          (next.fCode >> 8) != (range.fStart >> 8) || next.fUnicode[0] != range.fUnicode + delta) {
        break;
      }
      range.fEnd = next.fCode;
      ++i;
    }
    if (range.fEnd > range.fStart) {
      bfRangeEntries.push_back(range);
    } else {
      bfCharEntries.push_back(first);
    }
  }
  // The spec requires all bfchar entries for a font must come before bfrange
  // entries.
  AppendBFCharSection(bfCharEntries, multiByteCodes, cmap);
  AppendBFRangeSection(bfRangeEntries, multiByteCodes, cmap);
}

std::vector<CodeSequence> NormalizeEntries(const std::vector<PDFToUnicodeEntry>& entries,
                                           bool multiByteCodes) {
  std::vector<CodeSequence> sequences;
  sequences.reserve(entries.size());
  for (const auto& entry : entries) {
    if (!multiByteCodes && entry.code > 0xFF) {
      continue;
    }
    if (!IsValidSequence(entry.sequence)) {
      continue;
    }
    sequences.push_back({entry.code, entry.sequence.data, entry.sequence.size});
  }
  std::stable_sort(sequences.begin(), sequences.end());
  size_t writeIndex = 0;
  for (size_t i = 0; i < sequences.size(); ++i) {
    if (writeIndex > 0 && sequences[writeIndex - 1].fCode == sequences[i].fCode) {
      continue;
    }
    sequences[writeIndex++] = sequences[i];
  }
  sequences.resize(writeIndex);
  return sequences;
}

std::unique_ptr<Stream> MakeToUnicodeCmap(const std::vector<PDFToUnicodeEntry>& entries,
                                          bool multiByteCodes) {
  auto sequences = NormalizeEntries(entries, multiByteCodes);
  if (sequences.empty()) {
    return nullptr;
  }
  auto cmap = MemoryWriteStream::Make();
  AppendToUnicodeHeader(cmap, multiByteCodes);
  AppendCmapSections(sequences, multiByteCodes, cmap);
  AppendCmapFooter(cmap);
  return Stream::MakeFromData(cmap->readData());
}
}  // namespace

std::unique_ptr<Stream> PDFMakeCodeToUnicodeCmap(const std::vector<PDFToUnicodeEntry>& entries,
                                                 bool multiByteCodes) {
  return MakeToUnicodeCmap(entries, multiByteCodes);
}

}  // namespace tgfx
