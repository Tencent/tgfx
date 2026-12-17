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

#include "PDFFont.h"
#include "core/AdvancedTypefaceInfo.h"
#include "core/ScalerContext.h"
#include "core/utils/FontTableTag.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "pdf/PDFDocumentImpl.h"
#include "pdf/PDFTypes.h"
#include "pdf/PDFUtils.h"
#include "pdf/fontSubset/PDFMakeCIDGlyphWidthsArray.h"
#include "pdf/fontSubset/PDFMakeToUnicodeCmap.h"
#include "pdf/fontSubset/PDFSubsetFont.h"
#include "pdf/fontSubset/PDFType1Font.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/Font.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Typeface.h"
#include "tgfx/core/WriteStream.h"

namespace tgfx {

// PDF's notion of symbolic vs non-symbolic is related to the character set, not
// symbols vs. characters.  Rarely is a font the right character set to call it
// non-symbolic, so always call it symbolic.  (PDF 1.4 spec, section 5.7.1)
constexpr int32_t PDFSymbolic = 4;

namespace {
inline float FromFontUnits(float scaled, uint16_t emSize) {
  return emSize == 1000 ? scaled : scaled * 1000 / emSize;
}

inline float ScaleFromFontUnits(int16_t val, uint16_t emSize) {
  return FromFontUnits(val, emSize);
}

bool CanEmbed(const AdvancedTypefaceInfo& metrics) {
  return !(metrics.flags & AdvancedTypefaceInfo::FontFlags::NotEmbeddable);
}

bool CanSubset(const AdvancedTypefaceInfo& metrics) {
  return !(metrics.flags & AdvancedTypefaceInfo::FontFlags::NotSubsettable);
}

// bounds is in glyph space (em units, y up): left/top are the lower-left corner.
void SetGlyphWidthAndBoundingBox(float width, const Rect& bounds,
                                 const std::shared_ptr<MemoryWriteStream>& content) {
  PDFUtils::AppendFloat(width, content);
  content->writeText(" 0 ");
  PDFUtils::AppendFloat(bounds.left, content);
  content->writeText(" ");
  PDFUtils::AppendFloat(bounds.top, content);
  content->writeText(" ");
  PDFUtils::AppendFloat(bounds.right, content);
  content->writeText(" ");
  PDFUtils::AppendFloat(bounds.bottom, content);
  content->writeText(" d1\n");
}

GlyphID FirstNonzeroGlyphForSingleByteEncoding(GlyphID glyphID) {
  return glyphID != 0 ? glyphID - ((glyphID - 1) % 255) : 1;
}

}  // namespace

bool PDFFont::IsUnicodeScalar(Unichar unicode) {
  return unicode >= 0 && unicode <= 0x10FFFF && (unicode < 0xD800 || unicode > 0xDFFF);
}

bool PDFFont::setActualUnicode(GlyphID encodedGlyph, Unichar unicode) {
  if (!IsUnicodeScalar(unicode)) {
    return false;
  }
  auto result = actualUnicodeMap.try_emplace(encodedGlyph, unicode);
  return result.second || result.first->second == unicode;
}

PDFStrike::PDFStrike(PDFStrikeSpec strikeSpec, PDFDocumentImpl* document)
    : strikeSpec(std::move(strikeSpec)), document(document) {
}

std::shared_ptr<PDFStrike> PDFStrike::Make(PDFDocumentImpl* doc, const Font& font) {
  DEBUG_ASSERT(0 < font.getTypeface()->unitsPerEm());

  const Font& canonFont(font);
  float pathStrikeEM = canonFont.getSize();
  auto typefaceID = font.getTypeface()->uniqueID();
  auto iter = doc->strikes.find(typefaceID);
  if (iter != doc->strikes.end()) {
    return iter->second;
  }

  auto strike = std::shared_ptr<PDFStrike>(
      new PDFStrike(PDFStrikeSpec(font.getTypeface(), font.getSize(), pathStrikeEM), doc));
  doc->strikes[typefaceID] = strike;
  return strike;
}

const AdvancedTypefaceInfo* PDFFont::GetAdvancedInfo(const std::shared_ptr<Typeface>& typeface,
                                                     float textSize, PDFDocumentImpl* document) {
  auto id = typeface->uniqueID();
  auto iter = document->fontAdvancedInfo.find(id);
  if (iter != document->fontAdvancedInfo.end()) {
    return iter->second.get();  // canon retains ownership.
  }

  auto count = typeface->glyphsCount();
  if (count <= 0 || count > 1 + UINT16_MAX) {
    // Cache nullptr to skip this check.  Use SkSafeUnref().
    document->fontAdvancedInfo[id] = nullptr;
    return nullptr;
  }

  auto advancedInfo = typeface->getAdvancedInfo();
  if (advancedInfo.capHeight == 0) {
    Font font;
    font.setTypeface(typeface);
    font.setSize(textSize);

    float capHeight = 0;
    for (char c : {'M', 'X'}) {
      auto glyphID = font.getGlyphID(c);
      auto bounds = font.getBounds(glyphID);
      capHeight += bounds.height();
    }
    advancedInfo.capHeight = static_cast<int16_t>(std::round(capHeight / 2));
  }

  // Fonts are always subset, so always prepend the subset tag.
  advancedInfo.postScriptName = document->nextFontSubsetTag() + advancedInfo.postScriptName;
  document->fontAdvancedInfo[id] = std::make_unique<AdvancedTypefaceInfo>(advancedInfo);
  return document->fontAdvancedInfo[id].get();
}

std::shared_ptr<ScalerContext> PDFFont::GetScalerContext(const std::shared_ptr<Typeface>& typeface,
                                                         float textSize) {
  return typeface->getScalerContext(textSize);
}

PDFFont::~PDFFont() = default;

PDFFont::PDFFont(const PDFStrike* strike, GlyphID firstGlyphID, GlyphID lastGlyphID,
                 AdvancedTypefaceInfo::FontType fontType, PDFIndirectReference indirectReference)
    : _strike(strike), _glyphUsage(firstGlyphID, lastGlyphID),
      _indirectReference(indirectReference), fontType(fontType) {
  // Always include glyph 0
  this->noteGlyphUsage(0);
}

void PDFFont::PopulateCommonFontDescriptor(PDFDictionary* descriptor,
                                           const AdvancedTypefaceInfo& advancedInfo,
                                           uint16_t emSize, int16_t defaultWidth) {
  descriptor->insertName("FontName", advancedInfo.postScriptName);
  descriptor->insertInt("Flags", 32);
  descriptor->insertInt("ItalicAngle", 0);
  descriptor->insertObject("FontBBox", MakePDFArray(0.f, 0.f, 0.f, 0.f));
  if (defaultWidth > 0) {
    descriptor->insertScalar("MissingWidth", ScaleFromFontUnits(defaultWidth, emSize));
  }
}

AdvancedTypefaceInfo::FontType PDFFont::FontType(const PDFStrike& /*pdfStrike*/,
                                                 const AdvancedTypefaceInfo& advancedInfo) {
  if (advancedInfo.flags & AdvancedTypefaceInfo::FontFlags::Variable ||
      advancedInfo.flags & AdvancedTypefaceInfo::FontFlags::AltDataFormat ||
      advancedInfo.flags & AdvancedTypefaceInfo::FontFlags::NotEmbeddable) {
    // force Type3 fallback.
    return AdvancedTypefaceInfo::FontType::Other;
  }
  return advancedInfo.type;
}

PDFFont* PDFStrike::getFontResource(GlyphID glyphID) {
  auto typeface = strikeSpec.typeface;
  auto textSize = strikeSpec.textSize;
  const auto fontMetrics = PDFFont::GetAdvancedInfo(typeface, textSize, document);
  DEBUG_ASSERT(fontMetrics);  // SkPDFDevice::internalDrawText ensures the typeface is good.
                              // GetMetrics only returns null to signify a bad typeface.
  const auto& metrics = *fontMetrics;

  // Determine the FontType.
  // 1. Can the "original" font data be used directly
  // (simple OpenType, no non-default variations, not WOFF, etc).
  // 2. Is the glyph to be drawn unmodified from the font data
  // (no path effect, stroking, fake bolding, extra matrix, mask filter).
  // 3. Will PDF viewers draw this glyph the way we want
  // (at the moment this means an unmodified glyph path).
  auto type = PDFFont::FontType(*this, metrics);
  // Keep the type (and original data) if the glyph is empty or the glyph has an unmodified path.
  // Otherwise, fall back to Type3.
  // if (!(glyph.isEmpty() || (glyph->path() && !glyph->pathIsModified()))) {
  //   type = SkAdvancedFontMetrics::kOther_Font;
  // }

  bool multibyte = PDFFont::IsMultiByte(type);
  GlyphID subsetCode = multibyte ? 0 : FirstNonzeroGlyphForSingleByteEncoding(glyphID);
  auto iter = fontMap.find(subsetCode);
  if (iter != fontMap.end()) {
    // DEBUG_ASSERT(multibyte == font->multiByteGlyphs());
    return iter->second.get();
  }

  // Path/ImageUserTypeface use 1-based glyph IDs where glyphsCount() is the maximum ID.
  auto lastGlyph = typeface->isCustom() ? static_cast<GlyphID>(typeface->glyphsCount())
                                        : static_cast<GlyphID>(typeface->glyphsCount() - 1);
  DEBUG_ASSERT(glyphID <= lastGlyph);  // should be caught by SkPDFDevice::internalDrawText

  GlyphID firstNonZeroGlyph;
  if (multibyte) {
    firstNonZeroGlyph = 1;
  } else {
    firstNonZeroGlyph = subsetCode;
    lastGlyph = std::min<GlyphID>(lastGlyph, 254 + subsetCode);
  }
  auto ref = document->reserveRef();
  auto pdfFont =
      std::unique_ptr<PDFFont>(new PDFFont(this, firstNonZeroGlyph, lastGlyph, type, ref));
  fontMap[subsetCode] = std::move(pdfFont);
  return fontMap[subsetCode].get();
}

const std::vector<Unichar>& PDFFont::GetUnicodeMap(const Typeface& typeface,
                                                   PDFDocumentImpl* document) {
  DEBUG_ASSERT(document);
  auto id = typeface.uniqueID();
  auto iter = document->toUnicodeMap.find(id);
  if (iter != document->toUnicodeMap.end()) {
    return iter->second;
  }
  std::vector<Unichar> buffer = typeface.getGlyphToUnicodeMap();
  document->toUnicodeMap[id] = buffer;
  return document->toUnicodeMap[id];
}

///////////////////////////////////////////////////////////////////////////////
//  Type0Font
///////////////////////////////////////////////////////////////////////////////

void PDFFont::emitSubsetType0(PDFDocumentImpl* document) const {
  auto typeface = strike().strikeSpec.typeface;
  auto textSize = strike().strikeSpec.textSize;
  const auto metricsPtr = PDFFont::GetAdvancedInfo(typeface, textSize, document);
  if (!metricsPtr) {
    return;
  }
  const auto& metrics = *metricsPtr;
  ASSERT(CanEmbed(metrics));
  auto type = getType();

  auto descriptor = PDFDictionary::Make("FontDescriptor");
  auto emSize = static_cast<uint16_t>(std::round(strike().strikeSpec.unitsPerEM));
  PDFFont::PopulateCommonFontDescriptor(descriptor.get(), metrics, emSize, 0);

  auto fontStream = typeface->openStream();
  size_t fontSize = fontStream ? fontStream->size() : 0;
  if (0 == fontSize) {
    return;
  }

  if (type == AdvancedTypefaceInfo::FontType::TrueType ||
      type == AdvancedTypefaceInfo::FontType::CFF) {
    // Avoid use of FontFile3 OpenType (OpenType with CFF) which is PDF 1.6 (2004).
    // Instead use FontFile3 CIDFontType0C (bare CFF) which is PDF 1.3 (2000).
    // See b/352098914
    std::shared_ptr<Data> subsetFontData = nullptr;
    if (CanSubset(metrics)) {
      DEBUG_ASSERT(firstGlyphID() == 1);
      // If the face has CFF the subsetter will always return just the CFF.
      subsetFontData = PDFSubsetFont(typeface, glyphUsage());
    }
    if (!subsetFontData) {
      // If the data cannot be subset, still ensure bare CFF.
      constexpr FontTableTag CFFTag = SetFourByteTag('C', 'F', 'F', ' ');
      subsetFontData = typeface->copyTableData(CFFTag);
    }
    std::unique_ptr<Stream> subsetFontStream = nullptr;
    if (subsetFontData) {
      subsetFontStream = Stream::MakeFromData(subsetFontData);
    } else {
      // If subsetting fails, fall back to original font data.
      subsetFontStream = std::move(fontStream);
    }
    auto streamDictionary = PDFDictionary::Make();
    streamDictionary->insertInt("Length1", subsetFontStream->size());
    const char* fontFileKey;
    if (type == AdvancedTypefaceInfo::FontType::TrueType) {
      fontFileKey = "FontFile2";
    } else {
      streamDictionary->insertName("Subtype", "CIDFontType0C");
      fontFileKey = "FontFile3";
    }
    auto fontStreamRef = PDFStreamOut(std::move(streamDictionary), std::move(subsetFontStream),
                                      document, PDFSteamCompressionEnabled::Yes);
    descriptor->insertRef(fontFileKey, fontStreamRef);
  } else if (type == AdvancedTypefaceInfo::FontType::Type1CID) {
    auto streamDictionary = PDFDictionary::Make();
    streamDictionary->insertName("Subtype", "CIDFontType0C");
    auto fontStreamRef = PDFStreamOut(std::move(streamDictionary), std::move(fontStream), document,
                                      PDFSteamCompressionEnabled::Yes);
    descriptor->insertRef("FontFile3", fontStreamRef);
  } else {
    DEBUG_ASSERT(false);
  }

  auto newCIDFont = PDFDictionary::Make("Font");
  // TODO(YGaurora): Add FontDescriptor to CIDFont.
  newCIDFont->insertRef("FontDescriptor", document->emit(*descriptor));
  newCIDFont->insertName("BaseFont", metrics.postScriptName);

  switch (type) {
    case AdvancedTypefaceInfo::FontType::Type1CID:
      newCIDFont->insertName("Subtype", "CIDFontType0");
      break;
    case AdvancedTypefaceInfo::FontType::CFF:
      newCIDFont->insertName("Subtype", "CIDFontType0");
      newCIDFont->insertName("CIDToGIDMap", "Identity");
      break;
    case AdvancedTypefaceInfo::FontType::TrueType:
      newCIDFont->insertName("Subtype", "CIDFontType2");
      newCIDFont->insertName("CIDToGIDMap", "Identity");
      break;
    default:
      DEBUG_ASSERT(false);
  }
  auto sysInfo = PDFDictionary::Make();
  // These are actually ASCII strings.
  sysInfo->insertByteString("Registry", "Adobe");
  sysInfo->insertByteString("Ordering", "Identity");
  sysInfo->insertInt("Supplement", 0);
  newCIDFont->insertObject("CIDSystemInfo", std::move(sysInfo));

  // Unfortunately, poppler enforces DW (default width) must be an integer.
  int32_t defaultWidth = 0;
  {
    auto widths = PDFMakeCIDGlyphWidthsArray(strike().strikeSpec, glyphUsage(), &defaultWidth);
    if (widths && widths->size() > 0) {
      newCIDFont->insertObject("W", std::move(widths));
    }
    newCIDFont->insertInt("DW", defaultWidth);
  }

  ////////////////////////////////////////////////////////////////////////////

  PDFDictionary fontDictionary("Font");
  fontDictionary.insertName("Subtype", "Type0");
  fontDictionary.insertName("BaseFont", metrics.postScriptName);
  fontDictionary.insertName("Encoding", "Identity-H");
  auto descendantFonts = MakePDFArray();
  descendantFonts->appendRef(document->emit(*newCIDFont));
  fontDictionary.insertObject("DescendantFonts", std::move(descendantFonts));

  const std::vector<Unichar>& glyphToUnicode = PDFFont::GetUnicodeMap(*typeface, document);
  if (!glyphToUnicode.empty()) {
    DEBUG_ASSERT(static_cast<size_t>(typeface->glyphsCount()) == glyphToUnicode.size());
    auto toUnicode = PDFMakeToUnicodeCmap(glyphToUnicode.data(), &_glyphUsage, multiByteGlyphs(),
                                          firstGlyphID(), lastGlyphID());
    fontDictionary.insertRef("ToUnicode", PDFStreamOut(nullptr, std::move(toUnicode), document));
  }

  document->emit(fontDictionary, indirectReference());
}

namespace {
PDFIndirectReference type3_descriptor(PDFDocumentImpl* doc,
                                      const std::shared_ptr<Typeface>& typeface, float xHeight) {
  auto iter = doc->type3FontDescriptors.find(typeface->uniqueID());
  if (iter != doc->type3FontDescriptors.end()) {
    return iter->second;
  }

  PDFDictionary descriptor("FontDescriptor");
  int32_t fontDescriptorFlags = PDFSymbolic;

  /** PDF32000_2008: FontFamily should be used for Type3 fonts in Tagged PDF documents. */
  std::string familyName = typeface->fontFamily();
  if (!familyName.empty()) {
    descriptor.insertByteString("FontFamily", familyName);
  }

  /** PDF32000_2008: FontStretch should be used for Type3 fonts in Tagged PDF documents. */
  descriptor.insertName("FontStretch", "Normal");

  /** PDF32000_2008: FontWeight should be used for Type3 fonts in Tagged PDF documents. */
  descriptor.insertInt("FontWeight", 400);

  if (const auto metrics = PDFFont::GetAdvancedInfo(typeface, 1000.f, doc)) {
    // Type3 FontDescriptor does not require all the same fields.
    descriptor.insertName("FontName", metrics->postScriptName);
    // descriptor.insertInt("ItalicAngle", metrics->fItalicAngle);
    fontDescriptorFlags |= static_cast<int32_t>(metrics->style);
    // Adobe requests CapHeight, XHeight, and StemV be added
    // to "greatly help our workflow downstream".
    if (!FloatNearlyZero(metrics->capHeight)) {
      descriptor.insertInt("CapHeight", static_cast<int>(metrics->capHeight));
    }

    if (xHeight != 0) {
      descriptor.insertScalar("XHeight", xHeight);
    }
  }
  descriptor.insertInt("Flags", fontDescriptorFlags);
  descriptor.insertObject("FontBBox", MakePDFArray(0.f, 0.f, 1.f, 1.f));
  auto ref = doc->emit(descriptor);
  doc->type3FontDescriptors[typeface->uniqueID()] = ref;
  return ref;
}

}  // namespace

void PDFFont::emitSubsetType3(PDFDocumentImpl* doc) const {
  const PDFStrike& pdfStrike = *_strike;
  GlyphID firstGlyphID = this->firstGlyphID();
  GlyphID lastGlyphID = this->lastGlyphID();
  const PDFGlyphUse& subset = glyphUsage();
  DEBUG_ASSERT(firstGlyphID > 0);
  DEBUG_ASSERT(lastGlyphID >= firstGlyphID);

  // Subset codes run backwards from the chunk's highest source GID, so the lowest used glyph sets
  // the highest code. Codes above it correspond to unused low glyph IDs and are trimmed; codes
  // below it remain zero-width holes so codes already written to the page never shift.
  GlyphID lowestUsedGlyph = firstGlyphID;
  while (lowestUsedGlyph < lastGlyphID && !subset.has(lowestUsedGlyph)) {
    ++lowestUsedGlyph;
  }
  DEBUG_ASSERT(subset.has(lowestUsedGlyph));
  GlyphID lastCode = static_cast<GlyphID>(lastGlyphID - lowestUsedGlyph);
  DEBUG_ASSERT(lastCode <= 254);

  float emSize = pdfStrike.strikeSpec.unitsPerEM;
  auto typeface = pdfStrike.strikeSpec.typeface;
  auto textSize = pdfStrike.strikeSpec.textSize;

  GlyphID xGlyphID = typeface->getGlyphID('X');
  auto scaleContext = PDFFont::GetScalerContext(typeface, textSize);
  float xHeight = scaleContext->getBounds(xGlyphID, false, false).height();

  PDFDictionary font("Font");
  font.insertName("Subtype", "Type3");
  // Glyph space is normalized to one em with y pointing up, so the text matrix alone carries the
  // font size and viewers derive selection metrics from a unit square instead of the text size.
  font.insertObject("FontMatrix", PDFUtils::MatrixToArray(Matrix::I()));

  auto charProcs = PDFDictionary::Make();
  auto encoding = PDFDictionary::Make("Encoding");

  auto encDiffs = MakePDFArray();
  encDiffs->appendInt(0);  // index of the first code
  encDiffs->reserve(static_cast<size_t>(lastCode) + 2);

  auto widthArray = MakePDFArray();
  widthArray->reserve(static_cast<size_t>(lastCode) + 1);

  const std::vector<Unichar>& glyphToUnicode = PDFFont::GetUnicodeMap(*typeface, doc);
  std::vector<Unichar> codeToUnicode(static_cast<size_t>(lastCode) + 1, -1);
  bool hasUnusedCode = false;

  for (GlyphID code = 0; code <= lastCode; ++code) {
    auto glyphID = static_cast<GlyphID>(lastGlyphID - code);
    if (!subset.has(glyphID)) {
      hasUnusedCode = true;
      encDiffs->appendName(".notdef");
      widthArray->appendScalar(0.0f);
      continue;
    }

    std::string characterName;
    {
      char buffer[16];
      std::snprintf(buffer, sizeof(buffer), "g%X", glyphID);
      characterName = buffer;
    }
    encDiffs->appendName(characterName);

    float glyphWidth = scaleContext->getAdvance(glyphID, false) / emSize;
    widthArray->appendScalar(glyphWidth);

    auto glyphBBox = scaleContext->getBounds(glyphID, false, false);
    // Scaler contexts report bounds with y pointing down; flip into the y-up em space of CharProcs.
    Rect emBBox = Rect::MakeLTRB(glyphBBox.left / emSize, -glyphBBox.bottom / emSize,
                                 glyphBBox.right / emSize, -glyphBBox.top / emSize);

    auto content = MemoryWriteStream::Make();
    SetGlyphWidthAndBoundingBox(glyphWidth, emBBox, content);
    if (!_metricOnlyType3) {
      Path glyphPath;
      if (!typeface->hasColor() && scaleContext->generatePath(glyphID, false, false, &glyphPath)) {
        if (glyphPath.isInverseFillType()) {
          LOGE(
              "PDF Type3: inverse-filled glyphs require a finite clipping region; skipping "
              "outline.");
        } else {
          glyphPath.transform(Matrix::MakeScale(1.f / emSize, -1.f / emSize));
          PDFUtils::EmitPath(glyphPath, true, content);
          PDFUtils::PaintPath(glyphPath.getFillType(), content);
        }
      }
    }

    auto stream = Stream::MakeFromData(content->readData());
    charProcs->insertRef(std::move(characterName), PDFStreamOut(nullptr, std::move(stream), doc));

    // Typefaces use 0 as the "no mapping" sentinel, so 0 is only kept when ActualText records a
    // real U+0000 for this code.
    Unichar typefaceUnicode = glyphID < glyphToUnicode.size() ? glyphToUnicode[glyphID] : 0;
    Unichar unicode = -1;
    if (typefaceUnicode != 0 && IsUnicodeScalar(typefaceUnicode)) {
      unicode = typefaceUnicode;
    } else {
      auto iter = actualUnicodeMap.find(code);
      if (iter != actualUnicodeMap.end() && IsUnicodeScalar(iter->second)) {
        unicode = iter->second;
      }
    }
    codeToUnicode[static_cast<size_t>(code)] = unicode;
  }

  if (hasUnusedCode) {
    auto content = MemoryWriteStream::Make();
    SetGlyphWidthAndBoundingBox(0.0f, Rect::MakeEmpty(), content);
    auto stream = Stream::MakeFromData(content->readData());
    charProcs->insertRef(".notdef", PDFStreamOut(nullptr, std::move(stream), doc));
  }

  encoding->insertObject("Differences", std::move(encDiffs));
  font.insertInt("FirstChar", 0);
  font.insertInt("LastChar", lastCode);
  /* FontBBox: "A rectangle expressed in the glyph coordinate
      system, specifying the font bounding box. This is the smallest
      rectangle enclosing the shape that would result if all of the
      glyphs of the font were placed with their origins coincident and
      then filled." Glyph space is one em, so the box is the unit square;
      this is what viewers use to size the selection highlight. */
  font.insertObject("FontBBox", MakePDFArray(0.f, 0.f, 1.f, 1.f));

  font.insertName("CIDToGIDMap", "Identity");

  auto toUnicodeCmap = PDFMakeSingleByteToUnicodeCmap(codeToUnicode);
  if (toUnicodeCmap != nullptr) {
    font.insertRef("ToUnicode", PDFStreamOut(nullptr, std::move(toUnicodeCmap), doc));
  }
  font.insertRef("FontDescriptor", type3_descriptor(doc, typeface, xHeight));
  font.insertObject("Widths", std::move(widthArray));
  font.insertObject("Encoding", std::move(encoding));
  font.insertObject("CharProcs", std::move(charProcs));

  doc->emit(font, indirectReference());
}

void PDFFont::emitSubset(PDFDocumentImpl* document) const {
  switch (fontType) {
    case AdvancedTypefaceInfo::FontType::Type1CID:
    case AdvancedTypefaceInfo::FontType::TrueType:
    case AdvancedTypefaceInfo::FontType::CFF:
      return emitSubsetType0(document);
    case AdvancedTypefaceInfo::FontType::Type1:
      return EmitSubsetType1(*this, document);
    default:
      return emitSubsetType3(document);
  }
}

}  // namespace tgfx
