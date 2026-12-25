/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 THL A29 Limited, a Tencent company. All rights reserved.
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

#include <hb-subset.h>
#include <hb.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <sstream>
#include <string_view>
#include <vector>
#include "base/TGFXTest.h"
#include "core/utils/MD5.h"
#include "pdf/DeflateStream.h"
#include "pdf/GlyphClusterIterator.h"
#include "pdf/PDFDocumentImpl.h"
#include "pdf/PDFFont.h"
#include "pdf/PDFTypes.h"
#include "pdf/fontSubset/PDFMakeToUnicodeCmap.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/CustomTypeface.h"
#include "tgfx/core/Font.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/PathProvider.h"
#include "tgfx/core/Picture.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/RRect.h"
#include "tgfx/core/RSXform.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/SurfaceReadback.h"
#include "tgfx/core/TextBlobBuilder.h"
#include "tgfx/core/TileMode.h"
#include "tgfx/core/Typeface.h"
#include "tgfx/core/UTF.h"
#include "tgfx/core/WriteStream.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ImageLayer.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/ShapeStyle.h"
#include "tgfx/layers/TextLayer.h"
#include "tgfx/layers/filters/BlurFilter.h"
#include "tgfx/layers/filters/DropShadowFilter.h"
#include "tgfx/layers/filters/InnerShadowFilter.h"
#include "tgfx/layers/filters/NoiseFilter.h"
#include "tgfx/layers/filters/TextureFilter.h"
#include "tgfx/layers/layerstyles/DropShadowStyle.h"
#include "tgfx/layers/layerstyles/InnerShadowStyle.h"
#include "tgfx/layers/layerstyles/NoiseStyle.h"
#include "tgfx/layers/vectors/Text.h"
#include "tgfx/pdf/PDFDocument.h"
#include "tgfx/pdf/PDFMetadata.h"
#include "tgfx/svg/SVGPathParser.h"
#include "utils/Baseline.h"
#include "utils/ContextScope.h"
#include "utils/ProjectPath.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {
bool ComparePDF(const std::shared_ptr<MemoryWriteStream>& stream, const std::string& key) {
  auto data = stream->readData();
#ifdef GENERATE_BASELINE_IMAGES
  SaveFile(data, key + "_base.pdf");
#endif
  auto result = Baseline::Compare(data, key);
  if (result) {
    RemoveFile(key + ".pdf");
  } else {
    SaveFile(data, key + ".pdf");
  }
  return result;
}

size_t CountOccurrences(const std::string& text, const std::string& pattern) {
  size_t count = 0;
  size_t position = 0;
  while ((position = text.find(pattern, position)) != std::string::npos) {
    ++count;
    position += pattern.size();
  }
  return count;
}
}  // namespace

namespace {
// Builds a path-only typeface whose glyph order follows the code points of text, matching the
// outline typeface PDF export receives from design tools.
std::shared_ptr<Typeface> MakePathTypeface(const std::shared_ptr<Typeface>& source,
                                           const std::string& text) {
  if (source == nullptr) {
    return nullptr;
  }
  const auto unitsPerEm = source->unitsPerEm();
  Font sourceFont(source, static_cast<float>(unitsPerEm));
  PathTypefaceBuilder builder(unitsPerEm);
  const char* ptr = text.data();
  const char* end = ptr + text.size();
  while (ptr < end) {
    auto unicode = UTF::NextUTF8(&ptr, end);
    if (unicode < 0) {
      return nullptr;
    }
    auto glyphID = sourceFont.getGlyphID(unicode);
    Path glyphPath;
    if (glyphID == 0 || !sourceFont.getPath(glyphID, &glyphPath)) {
      return nullptr;
    }
    builder.addGlyph(glyphPath, sourceFont.getAdvance(glyphID), unicode);
  }
  return builder.detach();
}

// Builds a single run with one glyph per code point; the path typeface assigns glyph IDs in the
// order the glyphs were added and carries the matching Unicode table.
std::shared_ptr<TextBlob> MakeMappedGlyphLine(const std::shared_ptr<Typeface>& typeface,
                                              const std::string& text, float fontSize, float x,
                                              float y) {
  Font font(typeface, fontSize);
  std::vector<Unichar> unicodes;
  const char* ptr = text.data();
  const char* end = ptr + text.size();
  while (ptr < end) {
    auto unicode = UTF::NextUTF8(&ptr, end);
    if (unicode < 0) {
      return nullptr;
    }
    unicodes.push_back(unicode);
  }
  TextBlobBuilder builder;
  const auto& buffer = builder.allocRun(font, unicodes.size(), x, y);
  for (size_t index = 0; index < unicodes.size(); ++index) {
    buffer.glyphs[index] = static_cast<GlyphID>(index + 1);
  }
  return builder.build();
}

// Builds a 257-glyph path typeface whose IDs span the 255-glyph Type3 subset boundary. Advances
// vary with the final digit so each Widths entry identifies its source glyph.
std::shared_ptr<Typeface> MakeChunkedPathTypeface(const std::vector<Unichar>& glyphUnicodes) {
  PathTypefaceBuilder builder(1000);
  for (GlyphID glyphID = 1; glyphID <= 257; ++glyphID) {
    auto advance = 100.f * static_cast<float>(10 + glyphID % 10);
    Path glyphPath = {};
    glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, advance * 0.5f, 800.f));
    auto unicode = static_cast<size_t>(glyphID) < glyphUnicodes.size() ? glyphUnicodes[glyphID]
                                                                       : static_cast<Unichar>(0);
    if (builder.addGlyph(glyphPath, advance, unicode) != glyphID) {
      return nullptr;
    }
  }
  return builder.detach();
}

std::shared_ptr<Typeface> MakeSingleGlyphPathTypeface(Unichar unicode = 0) {
  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 80.f, 100.f));
  if (builder.addGlyph(glyphPath, 100.f, unicode) != static_cast<GlyphID>(1)) {
    return nullptr;
  }
  return builder.detach();
}

std::shared_ptr<TextBlob> MakeGlyphBlob(const std::shared_ptr<Typeface>& typeface, GlyphID glyphID,
                                        float fontSize, float x, float y) {
  Font font(typeface, fontSize);
  TextBlobBuilder builder;
  const auto& buffer = builder.allocRun(font, 1, x, y);
  buffer.glyphs[0] = glyphID;
  return builder.build();
}

struct PDFTestObject {
  int number = 0;
  std::string body;
};

std::vector<PDFTestObject> ParsePDFObjects(const std::string& pdf) {
  std::vector<PDFTestObject> objects;
  size_t position = 0;
  while ((position = pdf.find(" 0 obj\n", position)) != std::string::npos) {
    auto lineStart = pdf.rfind('\n', position);
    if (lineStart == std::string::npos) {
      position += 7;
      continue;
    }
    int objectNumber = 0;
    bool validNumber = position > lineStart + 1;
    for (size_t i = lineStart + 1; i < position && validNumber; ++i) {
      char c = pdf[i];
      if (c < '0' || c > '9') {
        validNumber = false;
        break;
      }
      objectNumber = objectNumber * 10 + static_cast<int>(c - '0');
    }
    if (!validNumber) {
      position += 7;
      continue;
    }
    auto bodyStart = position + 7;
    auto bodyEnd = pdf.find("\nendobj\n", bodyStart);
    if (bodyEnd == std::string::npos) {
      break;
    }
    objects.push_back({objectNumber, pdf.substr(bodyStart, bodyEnd - bodyStart)});
    position = bodyEnd + 8;
  }
  return objects;
}

const PDFTestObject* FindPDFObjectByNumber(const std::vector<PDFTestObject>& objects,
                                           int objectNumber) {
  for (const auto& object : objects) {
    if (object.number == objectNumber) {
      return &object;
    }
  }
  return nullptr;
}

const PDFTestObject* FindPDFObjectContaining(const std::vector<PDFTestObject>& objects,
                                             const std::string& pattern) {
  for (const auto& object : objects) {
    if (object.body.find(pattern) != std::string::npos) {
      return &object;
    }
  }
  return nullptr;
}

const PDFTestObject* FindPageObject(const std::vector<PDFTestObject>& objects, int structParents) {
  const std::string marker = "/StructParents " + std::to_string(structParents);
  for (const auto& object : objects) {
    if (object.body.find("/Type /Page\n") == std::string::npos) {
      continue;
    }
    auto position = object.body.find(marker);
    if (position == std::string::npos) {
      continue;
    }
    auto end = position + marker.size();
    if (end < object.body.size() && object.body[end] >= '0' && object.body[end] <= '9') {
      continue;
    }
    return &object;
  }
  return nullptr;
}

bool ParsePDFInt(const std::string& text, size_t* position, int* value) {
  while (*position < text.size() && (text[*position] == ' ' || text[*position] == '\n' ||
                                     text[*position] == '\r' || text[*position] == '\t')) {
    ++(*position);
  }
  auto start = *position;
  int result = 0;
  while (*position < text.size() && text[*position] >= '0' && text[*position] <= '9') {
    result = result * 10 + static_cast<int>(text[*position] - '0');
    ++(*position);
  }
  if (*position == start) {
    return false;
  }
  *value = result;
  return true;
}

bool ReadPDFStreamData(const PDFTestObject& object, std::string* data) {
  constexpr char LengthKey[] = "/Length ";
  constexpr char StreamKeyword[] = " stream\n";
  constexpr char EndStream[] = "\nendstream";
  auto lengthPosition = object.body.find(LengthKey);
  auto streamPosition = object.body.find(StreamKeyword);
  if (lengthPosition == std::string::npos || streamPosition == std::string::npos ||
      lengthPosition > streamPosition) {
    return false;
  }
  auto filterPosition = object.body.find("/Filter");
  if (filterPosition != std::string::npos && filterPosition < streamPosition) {
    return false;
  }
  auto position = lengthPosition + std::strlen(LengthKey);
  int length = 0;
  if (!ParsePDFInt(object.body, &position, &length) || length < 0) {
    return false;
  }
  const auto dataStart = streamPosition + std::strlen(StreamKeyword);
  const auto dataEnd = dataStart + static_cast<size_t>(length);
  if (dataEnd > object.body.size() ||
      object.body.compare(dataEnd, std::strlen(EndStream), EndStream) != 0) {
    return false;
  }
  *data = object.body.substr(dataStart, static_cast<size_t>(length));
  return true;
}

const PDFTestObject* FindFormObjectContaining(const std::vector<PDFTestObject>& objects,
                                              const std::string& pattern) {
  for (const auto& object : objects) {
    if (object.body.find("/Subtype /Form") == std::string::npos) {
      continue;
    }
    std::string content;
    if (ReadPDFStreamData(object, &content) && content.find(pattern) != std::string::npos) {
      return &object;
    }
  }
  return nullptr;
}

int ReadPDFRefAfterKey(const std::string& body, const std::string& key) {
  auto position = body.find(key);
  if (position == std::string::npos) {
    return -1;
  }
  position += key.size();
  int objectNumber = 0;
  if (!ParsePDFInt(body, &position, &objectNumber)) {
    return -1;
  }
  int generation = 0;
  if (!ParsePDFInt(body, &position, &generation) || generation != 0) {
    return -1;
  }
  while (position < body.size() && (body[position] == ' ' || body[position] == '\n')) {
    ++position;
  }
  if (position >= body.size() || body[position] != 'R') {
    return -1;
  }
  return objectNumber;
}

std::vector<int> ReadPDFRefArray(const std::string& body) {
  std::vector<int> refs;
  auto position = body.find('[');
  if (position == std::string::npos) {
    return refs;
  }
  ++position;
  while (position < body.size()) {
    while (position < body.size() &&
           (body[position] == ' ' || body[position] == '\n' || body[position] == '\t')) {
      ++position;
    }
    if (position >= body.size() || body[position] == ']') {
      break;
    }
    int objectNumber = 0;
    if (!ParsePDFInt(body, &position, &objectNumber)) {
      break;
    }
    int generation = 0;
    if (!ParsePDFInt(body, &position, &generation) || generation != 0) {
      break;
    }
    while (position < body.size() && (body[position] == ' ' || body[position] == '\n')) {
      ++position;
    }
    if (position >= body.size() || body[position] != 'R') {
      break;
    }
    ++position;
    refs.push_back(objectNumber);
  }
  return refs;
}

struct ParentTreeEntry {
  int structParents = 0;
  int arrayRef = 0;
};

bool ReadParentTreeNums(const std::string& parentTreeBody, std::vector<ParentTreeEntry>* entries) {
  entries->clear();
  auto position = parentTreeBody.find("/Nums [");
  if (position == std::string::npos) {
    return false;
  }
  position += std::strlen("/Nums [");
  while (position < parentTreeBody.size()) {
    while (position < parentTreeBody.size() &&
           (parentTreeBody[position] == ' ' || parentTreeBody[position] == '\n')) {
      ++position;
    }
    if (position >= parentTreeBody.size()) {
      return false;
    }
    if (parentTreeBody[position] == ']') {
      return true;
    }
    int key = 0;
    if (!ParsePDFInt(parentTreeBody, &position, &key)) {
      return false;
    }
    int arrayRef = 0;
    if (!ParsePDFInt(parentTreeBody, &position, &arrayRef)) {
      return false;
    }
    int generation = 0;
    if (!ParsePDFInt(parentTreeBody, &position, &generation) || generation != 0) {
      return false;
    }
    while (position < parentTreeBody.size() &&
           (parentTreeBody[position] == ' ' || parentTreeBody[position] == '\n')) {
      ++position;
    }
    if (position >= parentTreeBody.size() || parentTreeBody[position] != 'R') {
      return false;
    }
    ++position;
    entries->push_back({key, arrayRef});
  }
  return false;
}

const PDFTestObject* FindParentTreeObject(const std::vector<PDFTestObject>& objects) {
  const auto* structTreeRoot = FindPDFObjectContaining(objects, "/Type /StructTreeRoot");
  if (structTreeRoot == nullptr) {
    return nullptr;
  }
  return FindPDFObjectByNumber(objects, ReadPDFRefAfterKey(structTreeRoot->body, "/ParentTree "));
}

int FindParentTreeSpanRef(const std::vector<PDFTestObject>& objects, int structParents, int mcid,
                          int* pageObjectNumber) {
  const auto* parentTree = FindParentTreeObject(objects);
  if (parentTree == nullptr) {
    return -1;
  }
  std::vector<ParentTreeEntry> entries;
  if (!ReadParentTreeNums(parentTree->body, &entries)) {
    return -1;
  }
  int marksRef = -1;
  for (const auto& entry : entries) {
    if (entry.structParents == structParents) {
      marksRef = entry.arrayRef;
      break;
    }
  }
  const auto* marks = FindPDFObjectByNumber(objects, marksRef);
  if (marks == nullptr) {
    return -1;
  }
  auto spanRefs = ReadPDFRefArray(marks->body);
  if (mcid < 0 || static_cast<size_t>(mcid) >= spanRefs.size()) {
    return -1;
  }
  const auto* page = FindPageObject(objects, structParents);
  if (page == nullptr) {
    return -1;
  }
  if (pageObjectNumber != nullptr) {
    *pageObjectNumber = page->number;
  }
  return spanRefs[static_cast<size_t>(mcid)];
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

bool DecodeUTF16BE(const std::string& bytes, std::string* output) {
  output->clear();
  if (bytes.size() % 2 != 0) {
    return false;
  }
  for (size_t i = 0; i < bytes.size(); i += 2) {
    uint32_t first = (static_cast<uint32_t>(static_cast<uint8_t>(bytes[i])) << 8) |
                     static_cast<uint32_t>(static_cast<uint8_t>(bytes[i + 1]));
    if (first >= 0xD800 && first <= 0xDBFF) {
      if (i + 3 >= bytes.size()) {
        return false;
      }
      uint32_t second = (static_cast<uint32_t>(static_cast<uint8_t>(bytes[i + 2])) << 8) |
                        static_cast<uint32_t>(static_cast<uint8_t>(bytes[i + 3]));
      if (second < 0xDC00 || second > 0xDFFF) {
        return false;
      }
      uint32_t codePoint = 0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00);
      *output += UTF::ToUTF8(static_cast<int32_t>(codePoint));
      i += 2;
    } else if (first >= 0xDC00 && first <= 0xDFFF) {
      return false;
    } else {
      *output += UTF::ToUTF8(static_cast<int32_t>(first));
    }
  }
  return true;
}

bool ReadPDFStringAt(const std::string& text, size_t position, std::string* value,
                     size_t* nextPosition) {
  if (position >= text.size()) {
    return false;
  }
  if (text[position] == '<') {
    if (position + 1 < text.size() && text[position + 1] == '<') {
      return false;
    }
    ++position;
    std::string bytes;
    int highNibble = -1;
    while (position < text.size() && text[position] != '>') {
      int digit = HexValue(text[position]);
      if (digit < 0) {
        return false;
      }
      if (highNibble < 0) {
        highNibble = digit;
      } else {
        bytes.push_back(static_cast<char>((highNibble << 4) | digit));
        highNibble = -1;
      }
      ++position;
    }
    if (position >= text.size() || text[position] != '>') {
      return false;
    }
    if (highNibble >= 0) {
      bytes.push_back(static_cast<char>(highNibble << 4));
    }
    ++position;
    *nextPosition = position;
    if (bytes.size() >= 2 && static_cast<uint8_t>(bytes[0]) == 0xFE &&
        static_cast<uint8_t>(bytes[1]) == 0xFF) {
      return DecodeUTF16BE(bytes.substr(2), value);
    }
    *value = bytes;
    return true;
  }
  if (text[position] != '(') {
    return false;
  }
  ++position;
  value->clear();
  int depth = 1;
  while (position < text.size()) {
    char c = text[position++];
    if (c == '\\') {
      if (position >= text.size()) {
        return false;
      }
      char escape = text[position++];
      switch (escape) {
        case 'n':
          value->push_back('\n');
          break;
        case 'r':
          value->push_back('\r');
          break;
        case 't':
          value->push_back('\t');
          break;
        case 'b':
          value->push_back('\b');
          break;
        case 'f':
          value->push_back('\f');
          break;
        case '(':
          value->push_back('(');
          break;
        case ')':
          value->push_back(')');
          break;
        case '\\':
          value->push_back('\\');
          break;
        case '\n':
          break;
        case '\r':
          if (position < text.size() && text[position] == '\n') {
            ++position;
          }
          break;
        default:
          if (escape >= '0' && escape <= '7') {
            int octal = escape - '0';
            int digits = 1;
            while (digits < 3 && position < text.size() && text[position] >= '0' &&
                   text[position] <= '7') {
              octal = octal * 8 + (text[position] - '0');
              ++position;
              ++digits;
            }
            value->push_back(static_cast<char>(octal));
          } else {
            value->push_back(escape);
          }
          break;
      }
    } else if (c == '(') {
      ++depth;
      value->push_back(c);
    } else if (c == ')') {
      --depth;
      if (depth == 0) {
        *nextPosition = position;
        return true;
      }
      value->push_back(c);
    } else {
      value->push_back(c);
    }
  }
  return false;
}

bool ExtractPDFStringAfterKey(const std::string& body, const std::string& key, std::string* value) {
  auto position = body.find(key);
  if (position == std::string::npos) {
    return false;
  }
  position += key.size();
  while (position < body.size() && (body[position] == ' ' || body[position] == '\n')) {
    ++position;
  }
  size_t nextPosition = 0;
  return ReadPDFStringAt(body, position, value, &nextPosition);
}

std::string RenderBlobToPDF(Context* context, const std::shared_ptr<TextBlob>& blob) {
  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  auto canvas = document->beginPage(512.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();
  auto data = stream->readData();
  return data != nullptr ? std::string(reinterpret_cast<const char*>(data->bytes()), data->size())
                         : std::string();
}

std::string RenderBlobToPDF(Context* context, const std::shared_ptr<TextBlob>& blob,
                            PaintStyle paintStyle) {
  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  auto canvas = document->beginPage(512.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  paint.setStyle(paintStyle);
  if (paintStyle == PaintStyle::Stroke) {
    paint.setStrokeWidth(2.f);
  }
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();
  auto data = stream->readData();
  return data != nullptr ? std::string(reinterpret_cast<const char*>(data->bytes()), data->size())
                         : std::string();
}

std::string RenderClippedBlobToPDF(Context* context, const std::shared_ptr<TextBlob>& blob,
                                   const Rect& clipRect, PaintStyle paintStyle = PaintStyle::Fill,
                                   float strokeWidth = 2.f) {
  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  canvas->clipRect(clipRect);
  Paint paint;
  paint.setColor(Color::Black());
  paint.setStyle(paintStyle);
  if (paintStyle == PaintStyle::Stroke) {
    paint.setStrokeWidth(strokeWidth);
  }
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();
  auto data = stream->readData();
  return data != nullptr ? std::string(reinterpret_cast<const char*>(data->bytes()), data->size())
                         : std::string();
}

const PDFTestObject* FindToUnicodeObject(const std::vector<PDFTestObject>& objects,
                                         const PDFTestObject& fontObject) {
  auto ref = ReadPDFRefAfterKey(fontObject.body, "/ToUnicode ");
  return ref > 0 ? FindPDFObjectByNumber(objects, ref) : nullptr;
}

const PDFTestObject* FindPageContentObject(const std::vector<PDFTestObject>& objects) {
  const auto* page = FindPageObject(objects, 0);
  return page == nullptr
             ? nullptr
             : FindPDFObjectByNumber(objects, ReadPDFRefAfterKey(page->body, "/Contents "));
}

std::string FormatPDFCode(uint16_t code, bool multiByte) {
  char buffer[8];
  std::snprintf(buffer, sizeof(buffer), multiByte ? "<%04X>" : "<%02X>",
                static_cast<unsigned>(code));
  return buffer;
}

std::string ReadCMapMappings(const PDFTestObject& cmapObject) {
  auto start = cmapObject.body.find("endcodespacerange\n");
  return start == std::string::npos ? std::string() : cmapObject.body.substr(start);
}

bool CMapHasEntry(const std::string& mappings, uint16_t code, bool multiByte,
                  const std::string& utf16Hex) {
  return mappings.find(FormatPDFCode(code, multiByte) + " <" + utf16Hex + ">") != std::string::npos;
}

bool SequenceEquals(const Typeface::GlyphUnicodeSequence& sequence,
                    std::initializer_list<Unichar> expected) {
  if (sequence.size != expected.size() || (sequence.size > 0 && sequence.data == nullptr)) {
    return false;
  }
  return std::equal(expected.begin(), expected.end(), sequence.data);
}

bool ReadTjGlyphCodes(const std::string& content, size_t codeBytes, std::vector<uint16_t>* codes) {
  if (codes == nullptr || codeBytes == 0 || codeBytes > 2) {
    return false;
  }
  codes->clear();
  size_t position = 0;
  while ((position = content.find("> Tj", position)) != std::string::npos) {
    auto start = content.rfind('<', position);
    if (start == std::string::npos) {
      return false;
    }
    std::string bytes;
    for (auto i = start + 1; i < position; i += 2) {
      int high = HexValue(content[i]);
      int low = i + 1 < position ? HexValue(content[i + 1]) : -1;
      if (high < 0 || low < 0) {
        return false;
      }
      bytes.push_back(static_cast<char>((high << 4) | low));
    }
    if (bytes.size() % codeBytes != 0) {
      return false;
    }
    for (size_t i = 0; i < bytes.size(); i += codeBytes) {
      uint16_t code = static_cast<uint8_t>(bytes[i]);
      if (codeBytes == 2) {
        code = static_cast<uint16_t>((code << 8) | static_cast<uint8_t>(bytes[i + 1]));
      }
      codes->push_back(code);
    }
    position += 4;
  }
  return true;
}

struct Type3Result {
  std::string pdf;
  std::vector<PDFTestObject> objects;
  const PDFTestObject* content = nullptr;
  std::string contentData;
  std::vector<uint16_t> codes;
  std::string mappings;
};

std::shared_ptr<TextBlob> MakeClusterBlob(std::initializer_list<std::string_view> glyphTexts,
                                          float fontSize, const std::vector<GlyphID>& glyphs,
                                          float x, float y, std::string_view text,
                                          const std::vector<uint32_t>& offsets) {
  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  for (auto glyphText : glyphTexts) {
    if (typefaceBuilder.addGlyph(glyphPath, 100.f, glyphText) == 0) {
      return nullptr;
    }
  }
  auto typeface = typefaceBuilder.detach();
  Font font(typeface, fontSize);
  TextBlobBuilder builder;
  const auto& buffer = builder.allocRun(font, glyphs.size(), x, y);
  if (buffer.runText == nullptr) {
    return nullptr;
  }
  *buffer.runText = RunText{std::string(text), offsets};
  std::copy(glyphs.begin(), glyphs.end(), buffer.glyphs);
  return builder.build();
}

std::unique_ptr<Type3Result> ParseType3Result(const std::string& pdf, bool readCodes = true) {
  auto result = std::make_unique<Type3Result>();
  result->pdf = pdf;
  result->objects = ParsePDFObjects(pdf);
  result->content = FindPageContentObject(result->objects);
  if (result->content != nullptr && !ReadPDFStreamData(*result->content, &result->contentData)) {
    result->content = nullptr;
  }
  if (result->content != nullptr && readCodes &&
      !ReadTjGlyphCodes(result->contentData, 1, &result->codes)) {
    result->content = nullptr;
  }
  const auto* font = FindPDFObjectContaining(result->objects, "/Subtype /Type3");
  const auto* cmap = font == nullptr ? nullptr : FindToUnicodeObject(result->objects, *font);
  if (cmap != nullptr) {
    result->mappings = ReadCMapMappings(*cmap);
  }
  return result;
}

std::unique_ptr<Type3Result> RenderType3Result(Context* context,
                                               const std::shared_ptr<TextBlob>& blob,
                                               bool readCodes = true) {
  return ParseType3Result(RenderBlobToPDF(context, blob), readCodes);
}

bool ReadInlineActualTextSpan(const std::string& content, size_t from, size_t* span, size_t* emc,
                              std::string* text, std::vector<uint16_t>* codes) {
  constexpr char SpanKey[] = "/Span<</ActualText ";
  constexpr char BdcSuffix[] = " >> BDC\n";
  *span = content.find(SpanKey, from);
  if (*span == std::string::npos) {
    return false;
  }
  auto position = *span + std::strlen(SpanKey);
  while (position < content.size() && (content[position] == ' ' || content[position] == '\n')) {
    ++position;
  }
  size_t nextPosition = 0;
  if (!ReadPDFStringAt(content, position, text, &nextPosition) ||
      content.compare(nextPosition, std::strlen(BdcSuffix), BdcSuffix) != 0) {
    return false;
  }
  const auto spanBodyStart = nextPosition + std::strlen(BdcSuffix);
  *emc = content.find("EMC\n", spanBodyStart);
  if (*emc == std::string::npos) {
    return false;
  }
  return codes == nullptr ||
         ReadTjGlyphCodes(content.substr(spanBodyStart, *emc - spanBodyStart), 1, codes);
}

bool ReadPDFTmValues(const std::string& content, size_t from, float values[6],
                     size_t* nextPosition) {
  auto tmPosition = content.find(" Tm\n", from);
  if (tmPosition == std::string::npos) {
    return false;
  }
  auto lineStart = content.rfind('\n', tmPosition);
  lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
  auto line = content.substr(lineStart, tmPosition + 4 - lineStart);
  if (std::sscanf(line.c_str(), "%f %f %f %f %f %f Tm", &values[0], &values[1], &values[2],
                  &values[3], &values[4], &values[5]) != 6) {
    return false;
  }
  if (nextPosition != nullptr) {
    *nextPosition = tmPosition + 4;
  }
  return true;
}

bool ReadPDFCmBefore(const std::string& content, const std::string& marker, float values[6]) {
  auto markerPosition = content.find(marker);
  if (markerPosition == std::string::npos) {
    return false;
  }
  auto cmPosition = content.rfind(" cm\n", markerPosition);
  if (cmPosition == std::string::npos) {
    return false;
  }
  auto lineStart = content.rfind('\n', cmPosition);
  lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
  auto line = content.substr(lineStart, cmPosition + 4 - lineStart);
  return std::sscanf(line.c_str(), "%f %f %f %f %f %f cm", &values[0], &values[1], &values[2],
                     &values[3], &values[4], &values[5]) == 6;
}

bool DecodeCMapSingleByteCode(const std::string& mappings, uint16_t code, std::string* decoded) {
  const auto codeKey = FormatPDFCode(code, false);
  auto block = mappings.find("beginbfchar\n");
  while (block != std::string::npos) {
    auto position = block + std::strlen("beginbfchar\n");
    auto blockEnd = mappings.find("endbfchar\n", position);
    if (blockEnd == std::string::npos) {
      return false;
    }
    while (position < blockEnd) {
      auto lineEnd = mappings.find('\n', position);
      if (lineEnd == std::string::npos || lineEnd > blockEnd) {
        lineEnd = blockEnd;
      }
      if (mappings.compare(position, codeKey.size(), codeKey) == 0 &&
          position + codeKey.size() < lineEnd && mappings[position + codeKey.size()] == ' ') {
        auto valueStart = mappings.find('<', position + codeKey.size() + 1);
        if (valueStart == std::string::npos || valueStart >= lineEnd) {
          return false;
        }
        auto valueEnd = mappings.find('>', valueStart);
        if (valueEnd == std::string::npos || valueEnd > lineEnd ||
            (valueEnd - valueStart) % 2 == 0) {
          return false;
        }
        std::string bytes;
        for (size_t i = valueStart + 1; i < valueEnd; i += 2) {
          int high = HexValue(mappings[i]);
          int low = HexValue(mappings[i + 1]);
          if (high < 0 || low < 0) {
            return false;
          }
          bytes.push_back(static_cast<char>((high << 4) | low));
        }
        return DecodeUTF16BE(bytes, decoded);
      }
      position = lineEnd + 1;
    }
    block = mappings.find("beginbfchar\n", blockEnd);
  }
  return false;
}

bool ReadStreamOrderText(const Type3Result& result, std::string* text) {
  if (text == nullptr) {
    return false;
  }
  text->clear();
  const auto& content = result.contentData;
  size_t position = 0;
  while (position < content.size()) {
    auto spanPosition = content.find("/Span<</ActualText ", position);
    auto tjPosition = content.find("> Tj", position);
    if (spanPosition == std::string::npos && tjPosition == std::string::npos) {
      break;
    }
    if (spanPosition != std::string::npos &&
        (tjPosition == std::string::npos || spanPosition < tjPosition)) {
      size_t span = 0;
      size_t emc = 0;
      std::string spanText;
      if (!ReadInlineActualTextSpan(content, position, &span, &emc, &spanText, nullptr) ||
          span < position) {
        return false;
      }
      *text += spanText;
      position = emc + std::strlen("EMC\n");
      continue;
    }
    auto codeStart = content.rfind('<', tjPosition);
    if (codeStart == std::string::npos) {
      return false;
    }
    std::vector<uint16_t> codes;
    if (!ReadTjGlyphCodes(content.substr(codeStart, tjPosition - codeStart + 4), 1, &codes)) {
      return false;
    }
    for (auto code : codes) {
      std::string decoded;
      if (!DecodeCMapSingleByteCode(result.mappings, code, &decoded)) {
        return false;
      }
      *text += decoded;
    }
    position = tjPosition + 4;
  }
  return true;
}
}  // namespace

TGFX_TEST(PDFExportTest, Empty) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  PDFMetadata metadata;
  metadata.title = "Empty PDF";

  auto document = PDFDocument::Make(PDFStream, context, metadata);
  document->beginPage(256.f, 256.f);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/Empty"));
}

TGFX_TEST(PDFExportTest, EmptyMultiPage) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  PDFMetadata metadata;
  metadata.title = "Empty Multi Page";

  auto document = PDFDocument::Make(PDFStream, context, metadata);
  document->beginPage(256.f, 256.f);
  document->endPage();
  document->beginPage(512.f, 512.f);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/EmptyMultiPage"));
}

TGFX_TEST(PDFExportTest, DrawColor) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(256.f, 256.f);
  canvas->drawColor(Color::Red());
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/DrawColor"));
}

TGFX_TEST(PDFExportTest, DrawShape) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(512.f, 512.f);
  {
    Paint paint;
    paint.setStyle(PaintStyle::Fill);

    paint.setColor(Color::FromRGBA(0, 0, 255, 128));
    canvas->drawRect(Rect::MakeXYWH(10.f, 10.f, 236.f, 236.f), paint);
    canvas->translate(256.f, 0);
    paint.setColor(Color::Green());
    canvas->drawRoundRect(Rect::MakeXYWH(10.f, 10.f, 236.f, 236.f), 30.f, 30.f, paint);
    canvas->translate(0.f, 256.f);
    paint.setColor(Color::Red());
    canvas->drawCircle(128.f, 128.f, 50.f, paint);
    canvas->translate(-256.f, 0.f);
    paint.setColor(Color::Black());
    canvas->drawOval(Rect::MakeXYWH(28.f, 78.f, 200.f, 100.f), paint);
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/DrawShape"));
}

TGFX_TEST(PDFExportTest, DrawShapeStroke) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(512.f, 512.f);
  {
    Paint paint;
    paint.setStyle(PaintStyle::Stroke);
    paint.setStrokeWidth(2.f);

    paint.setColor(Color::Blue());
    canvas->drawRect(Rect::MakeXYWH(10.f, 10.f, 236.f, 236.f), paint);
    canvas->translate(256.f, 0);
    paint.setColor(Color::Green());
    canvas->drawRoundRect(Rect::MakeXYWH(10.f, 10.f, 236.f, 236.f), 30.f, 30.f, paint);
    canvas->translate(0.f, 256.f);
    paint.setColor(Color::Red());
    canvas->drawCircle(128.f, 128.f, 50.f, paint);
    canvas->translate(-256.f, 0.f);
    paint.setColor(Color::Black());
    canvas->drawOval(Rect::MakeXYWH(28.f, 78.f, 200.f, 100.f), paint);
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/DrawShapeStroke"));
}

TGFX_TEST(PDFExportTest, SimpleText) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(1500.f, 400.f);
  canvas->translate(40.0, 20.0);
  {
    auto typeface =
        Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
    Font font(typeface, 150.f);

    Paint paint;
    paint.setColor(Color::Blue());
    canvas->drawSimpleText("TGFX from 腾讯", 55, 125, font, paint);

    Paint strokePaint;
    strokePaint.setColor(Color::Black());
    strokePaint.setStyle(PaintStyle::Stroke);
    strokePaint.setStrokeWidth(2.f);
    canvas->drawSimpleText("TGFX from 腾讯", 55, 325, font, strokePaint);
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/SimpleText"));
}

TGFX_TEST(PDFExportTest, TextType3SingleGlyph) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  auto glyphID = typefaceBuilder.addGlyph(glyphPath, 100.f, 'A');
  ASSERT_EQ(glyphID, static_cast<GlyphID>(1));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_EQ(typeface->glyphsCount(), static_cast<size_t>(1));

  // 1pt text exercises the Type3 normalization: glyph space is one em, so Tf stays at 1 and the
  // text matrix carries the run's font size.
  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  // Non-zero offset: if the glyph bounds are offset twice, they fall outside the page clip and the
  // text layer silently drops the glyph.
  const auto& buffer = blobBuilder.allocRun(font, 1, 32.f, 160.f);
  buffer.glyphs[0] = glyphID;
  // The typeface glyph-to-Unicode map drives ToUnicode; no cluster text is attached, so the text
  // layer carries only the mapped glyph and writes no ActualText.
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  EXPECT_EQ(pdf.rfind("%PDF-1.7", 0), 0u);
  EXPECT_NE(pdf.find("BT\n"), std::string::npos);
  EXPECT_NE(pdf.find("<00> Tj"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
  EXPECT_NE(pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_NE(pdf.find("<00> <0041>"), std::string::npos);
  EXPECT_EQ(pdf.find("<00> <0042>"), std::string::npos);
  // The glyph is painted as a filled path; the Type3 text layer only declares metrics (d1), so it
  // stays in the normal render mode and writes no path operators of its own.
  EXPECT_EQ(pdf.find("3 Tr"), std::string::npos);
  auto fillPosition = pdf.find("\nf\n");
  auto textPosition = pdf.find("BT\n");
  ASSERT_NE(fillPosition, std::string::npos);
  ASSERT_NE(textPosition, std::string::npos);
  EXPECT_LT(fillPosition, textPosition);
  EXPECT_EQ(CountOccurrences(pdf, " d1\n\nendstream"), 1u);
  EXPECT_NE(pdf.find("/CharProcs"), std::string::npos);
  // A single used code leaves no sparse slot, so no .notdef CharProc is emitted.
  EXPECT_EQ(pdf.find(".notdef"), std::string::npos);
  // Type3 metrics are normalized to one em: identity FontMatrix, unit-square FontBBox, widths in
  // em units and Tf 1, with the font size carried by the text matrix.
  EXPECT_NE(pdf.find("/FontMatrix [1.000000 0.000000 0.000000 1.000000 0.000000 0.000000]"),
            std::string::npos);
  EXPECT_NE(pdf.find("/FontBBox [0.000000 0.000000 1.000000 1.000000]"), std::string::npos);
  EXPECT_NE(pdf.find("/Widths [1.000000]"), std::string::npos);
  EXPECT_NE(pdf.find("1.000000 0 0.000000 -1.000000 1.000000 -0.000000 d1"), std::string::npos);
  EXPECT_NE(pdf.find(" 1.000000 Tf"), std::string::npos);
  EXPECT_NE(pdf.find("1.000000 0 -0.000000 -1.000000 32.000000 160.000000 Tm"), std::string::npos);
  EXPECT_NE(pdf.find("/LastChar 0"), std::string::npos);
  EXPECT_NE(pdf.find("/g1"), std::string::npos);
  EXPECT_EQ(pdf.find("/g0 "), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3BatchedTj) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  auto glyphID = typefaceBuilder.addGlyph(glyphPath, 100.f, 'A');
  ASSERT_EQ(glyphID, static_cast<GlyphID>(1));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 5, 32.f, 160.f);
  for (size_t index = 0; index < 5; index++) {
    buffer.glyphs[index] = glyphID;
  }
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Consecutive glyphs whose positions match their advances must share one text showing operator
  // so viewers treat the line as a single selectable run.
  const std::string batchedString = "<0000000000> Tj";
  EXPECT_NE(pdf.find(batchedString), std::string::npos);
  auto firstTj = pdf.find("> Tj");
  ASSERT_NE(firstTj, std::string::npos);
  EXPECT_EQ(pdf.find("> Tj", firstTj + 1), std::string::npos);
  EXPECT_EQ(pdf.find(" Td "), std::string::npos);
  // The visible glyphs are filled paths placed before the metric-only text layer.
  EXPECT_EQ(pdf.find("3 Tr"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
  EXPECT_NE(pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_NE(pdf.find("<00> <0041>"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, " d1\n\nendstream"), 1u);
  auto fillPosition = pdf.find("\nf\n");
  ASSERT_NE(fillPosition, std::string::npos);
  EXPECT_LT(fillPosition, firstTj);
}

TGFX_TEST(PDFExportTest, TextType3TdFallback) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  auto glyphID = typefaceBuilder.addGlyph(glyphPath, 100.f, 'A');
  ASSERT_EQ(glyphID, static_cast<GlyphID>(1));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);

  // 12pt puts the font size into the Type3 text matrix, so Td must be written in run coordinates
  // divided by that scale. Explicit positions disagree with the 12pt advances and y steps, which
  // forces the per-glyph fallback.
  Font font(typeface, 12.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRunPos(font, 3);
  buffer.glyphs[0] = glyphID;
  buffer.glyphs[1] = glyphID;
  buffer.glyphs[2] = glyphID;
  buffer.positions[0] = 32.f;
  buffer.positions[1] = 160.f;
  buffer.positions[2] = 80.f;
  buffer.positions[3] = 172.f;
  buffer.positions[4] = 104.f;
  buffer.positions[5] = 184.f;
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // The run-space gaps 48 and 24 and the 12pt y steps are divided by the 12pt matrix scale, so the
  // text layer keeps its placement with Td 4/-1 and 2/-1 instead of the run-space values.
  EXPECT_NE(pdf.find("4.000000 -1.000000 Td"), std::string::npos);
  EXPECT_NE(pdf.find("2.000000 -1.000000 Td"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, " Td "), 2u);
  EXPECT_EQ(pdf.find("48.000000 -12.000000 Td"), std::string::npos);
  EXPECT_EQ(pdf.find("24.000000 -12.000000 Td"), std::string::npos);
  const std::string scaledTm = "12.000000 0 -0.000000 -12.000000 32.000000 160.000000 Tm";
  EXPECT_NE(pdf.find(scaledTm), std::string::npos);
  EXPECT_NE(pdf.find("<00> Tj"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
  EXPECT_NE(pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_NE(pdf.find("<00> <0041>"), std::string::npos);
  auto firstTj = pdf.find("> Tj");
  ASSERT_NE(firstTj, std::string::npos);
  EXPECT_NE(pdf.find("> Tj", firstTj + 1), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3EmptyCharProcs) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto sourceTypeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  ASSERT_TRUE(sourceTypeface != nullptr);
  const std::string line = "123456测试";
  // Separate typefaces per size keep each run on its own PDF strike, so both lines batch into one
  // Tj with advances that match the glyph positions.
  auto largeTypeface = MakePathTypeface(sourceTypeface, line);
  auto smallTypeface = MakePathTypeface(sourceTypeface, line);
  ASSERT_TRUE(largeTypeface != nullptr);
  ASSERT_TRUE(smallTypeface != nullptr);
  auto firstLine = MakeMappedGlyphLine(largeTypeface, line, 24.f, 40.f, 80.f);
  auto secondLine = MakeMappedGlyphLine(smallTypeface, line, 12.f, 40.f, 150.f);
  ASSERT_TRUE(firstLine != nullptr);
  ASSERT_TRUE(secondLine != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(420.f, 200.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(firstLine, 0.f, 0.f, paint);
  canvas->drawTextBlob(secondLine, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());

  EXPECT_EQ(pdf.find("3 Tr"), std::string::npos);
  EXPECT_EQ(pdf.find(" TJ"), std::string::npos);
  EXPECT_EQ(pdf.find(" Td "), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "> Tj"), 2u);
  // One d1 per used glyph, eight in each line's font.
  EXPECT_EQ(CountOccurrences(pdf, " d1\n\nendstream"), 16u);
  auto fillPosition = pdf.find("\nf\n");
  auto textPosition = pdf.find("BT\n");
  ASSERT_NE(fillPosition, std::string::npos);
  ASSERT_NE(textPosition, std::string::npos);
  EXPECT_LT(fillPosition, textPosition);
  EXPECT_EQ(CountOccurrences(pdf, "\nf\n"), 2u);
  EXPECT_EQ(CountOccurrences(pdf, "ActualText"), 0u);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
  EXPECT_NE(pdf.find("/FontMatrix [1.000000 0.000000 0.000000 1.000000 0.000000 0.000000]"),
            std::string::npos);
  EXPECT_NE(pdf.find("/FontBBox [0.000000 0.000000 1.000000 1.000000]"), std::string::npos);
  // Codes count down from the chunk's highest source GID, so the line shows 07..00 while every
  // code keeps its own glyph: 00 is the last character and 07 is the first.
  EXPECT_EQ(CountOccurrences(pdf, "<0706050403020100> Tj"), 2u);
  EXPECT_EQ(CountOccurrences(pdf, "/LastChar 7"), 2u);
  // NotoSerifSC digits share the tabular advance 0.539 em; CJK glyphs advance one em.
  EXPECT_EQ(CountOccurrences(pdf,
                             "/Widths [1.000000 1.000000 0.539000 0.539000 0.539000 0.539000 "
                             "0.539000 0.539000]"),
            2u);
  EXPECT_EQ(CountOccurrences(pdf,
                             "8 beginbfchar\n"
                             "<00> <8BD5>\n"
                             "<01> <6D4B>\n"
                             "<02> <0036>\n"
                             "<03> <0035>\n"
                             "<04> <0034>\n"
                             "<05> <0033>\n"
                             "<06> <0032>\n"
                             "<07> <0031>\n"
                             "endbfchar"),
            2u);
}

TGFX_TEST(PDFExportTest, TextType3SparseChunkCodes) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  std::vector<Unichar> glyphToUnicode(258, 0);
  glyphToUnicode[253] = 0x20BB7;
  glyphToUnicode[255] = 'A';
  glyphToUnicode[256] = 'B';
  glyphToUnicode[257] = 'C';
  auto typeface = MakeChunkedPathTypeface(glyphToUnicode);
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_EQ(typeface->glyphsCount(), static_cast<size_t>(257));

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 5, 32.f, 160.f);
  // GID 255 repeats so one code keeps one width and one ToUnicode entry; GID 254 is skipped,
  // leaving code 01 unused in the first chunk; GID 256 starts the next chunk.
  buffer.glyphs[0] = 255;
  buffer.glyphs[1] = 253;
  buffer.glyphs[2] = 255;
  buffer.glyphs[3] = 256;
  buffer.glyphs[4] = 257;
  // ToUnicode follows the typeface map; no cluster metadata is attached.
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(420.f, 200.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Codes count down from each chunk's highest source GID: 255/253 become 00/02 and 257/256
  // become 00/01, so the mid-run font switch keeps every code in a single byte.
  EXPECT_NE(pdf.find("<000200> Tj"), std::string::npos);
  EXPECT_NE(pdf.find("<0100> Tj"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "> Tj"), 2u);
  EXPECT_EQ(CountOccurrences(pdf, " Td "), 1u);
  EXPECT_EQ(CountOccurrences(pdf, "/Subtype /Type3"), 2u);

  // Widths follow the same code order; the unused code 01 stays at zero width.
  EXPECT_EQ(CountOccurrences(pdf, "/LastChar 2"), 1u);
  EXPECT_NE(pdf.find("/Widths [1.500000 0.000000 1.300000]"), std::string::npos);
  EXPECT_NE(pdf.find("/Differences [0 /gFF /.notdef /gFD]"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "/LastChar 1"), 1u);
  EXPECT_NE(pdf.find("/Widths [1.700000 1.600000]"), std::string::npos);
  EXPECT_NE(pdf.find("/Differences [0 /g101 /g100]"), std::string::npos);

  // One CharProc and one d1 per used glyph: the repeated GID 255 owns a single stream and the
  // unused GID 254 has none.
  EXPECT_EQ(CountOccurrences(pdf, " d1\n\nendstream"), 5u);
  EXPECT_EQ(CountOccurrences(pdf, "/gFF "), 2u);
  EXPECT_EQ(pdf.find("/gFE "), std::string::npos);

  // CMap entries match the codes; the supplementary code point becomes a surrogate pair and the
  // hole code 01 has no ToUnicode entry.
  EXPECT_EQ(CountOccurrences(pdf, "2 beginbfchar\n<00> <0041>\n<02> <D842DFB7>\nendbfchar"), 1u);
  EXPECT_EQ(CountOccurrences(pdf, "2 beginbfchar\n<00> <0043>\n<01> <0042>\nendbfchar"), 1u);
  EXPECT_EQ(pdf.find("<01> <D842DFB7>"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3UnmappedGlyphsKeepOutlines) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 0xD800), static_cast<GlyphID>(2));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 0), static_cast<GlyphID>(3));
  // Glyph 1 maps to A; glyph 2 carries a lone surrogate and glyph 3 stays unknown.
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_EQ(typeface->glyphsCount(), static_cast<size_t>(3));

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 3, 32.f, 160.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  buffer.glyphs[2] = static_cast<GlyphID>(3);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Every glyph outline is still painted; only glyph 1 has a usable Unicode mapping, so the text
  // layer carries just its code and unmapped glyphs stay geometry-only.
  auto fillPosition = pdf.find("\nf\n");
  auto textPosition = pdf.find("BT\n");
  ASSERT_NE(fillPosition, std::string::npos);
  ASSERT_NE(textPosition, std::string::npos);
  EXPECT_LT(fillPosition, textPosition);
  EXPECT_EQ(CountOccurrences(pdf, "> Tj"), 1u);
  EXPECT_NE(pdf.find("<02> Tj"), std::string::npos);
  EXPECT_EQ(pdf.find("<020100> Tj"), std::string::npos);
  EXPECT_NE(pdf.find("1 beginbfchar\n<02> <0041>\nendbfchar"), std::string::npos);
  EXPECT_EQ(pdf.find("<00> <0041>"), std::string::npos);
  EXPECT_EQ(pdf.find("<01> <0041>"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3InvalidMappingsProduceNoCmap) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  // Zero, surrogate code points, values above U+10FFFF, and negative values all stay unmapped;
  // without a glyph map or trusted clusters each blob stays geometry-only.
  auto noMappingTypeface = MakeSingleGlyphPathTypeface();
  auto surrogateTypeface = MakeSingleGlyphPathTypeface(0xD800);
  auto outOfRangeTypeface = MakeSingleGlyphPathTypeface(0x110000);
  auto negativeTypeface = MakeSingleGlyphPathTypeface(-1);
  ASSERT_TRUE(noMappingTypeface != nullptr);
  ASSERT_TRUE(surrogateTypeface != nullptr);
  ASSERT_TRUE(outOfRangeTypeface != nullptr);
  ASSERT_TRUE(negativeTypeface != nullptr);

  auto firstBlob = MakeGlyphBlob(noMappingTypeface, static_cast<GlyphID>(1), 1.f, 32.f, 40.f);
  auto secondBlob = MakeGlyphBlob(surrogateTypeface, static_cast<GlyphID>(1), 1.f, 32.f, 80.f);
  auto thirdBlob = MakeGlyphBlob(outOfRangeTypeface, static_cast<GlyphID>(1), 1.f, 32.f, 120.f);
  auto fourthBlob = MakeGlyphBlob(negativeTypeface, static_cast<GlyphID>(1), 1.f, 32.f, 160.f);
  ASSERT_TRUE(firstBlob != nullptr);
  ASSERT_TRUE(secondBlob != nullptr);
  ASSERT_TRUE(thirdBlob != nullptr);
  ASSERT_TRUE(fourthBlob != nullptr);
  Font textFont(noMappingTypeface, 1.f);
  TextBlobBuilder textBlobBuilder;
  const auto& textBuffer = textBlobBuilder.allocRun(textFont, 1, 32.f, 200.f);
  textBuffer.glyphs[0] = static_cast<GlyphID>(1);
  auto textBlob = textBlobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(firstBlob, 0.f, 0.f, paint);
  canvas->drawTextBlob(secondBlob, 0.f, 0.f, paint);
  canvas->drawTextBlob(thirdBlob, 0.f, 0.f, paint);
  canvas->drawTextBlob(fourthBlob, 0.f, 0.f, paint);
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  EXPECT_EQ(CountOccurrences(pdf, "\nf\n"), 5u);
  EXPECT_EQ(pdf.find("BT\n"), std::string::npos);
  EXPECT_EQ(pdf.find("> Tj"), std::string::npos);
  EXPECT_EQ(pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_EQ(pdf.find("beginbfchar"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3SpaceMapping) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, ' '), static_cast<GlyphID>(2));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(3));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_EQ(typeface->glyphsCount(), static_cast<size_t>(3));

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 3, 32.f, 160.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  buffer.glyphs[2] = static_cast<GlyphID>(3);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Type3 codes count down from the highest source glyph ID, so glyph 1 takes code 02 and glyph 3
  // takes code 00. The CMap carries the space code as U+0020 with no cluster ActualText.
  EXPECT_NE(pdf.find("<020100> Tj"), std::string::npos);
  EXPECT_NE(pdf.find("3 beginbfchar\n<00> <0042>\n<01> <0020>\n<02> <0041>\nendbfchar"),
            std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Span"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3EmptyPathSpaceMapping) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, ' '), static_cast<GlyphID>(1));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_EQ(typeface->glyphsCount(), static_cast<size_t>(1));

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 1, 32.f, 160.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto result = RenderType3Result(context, textBlob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 1u);
  EXPECT_EQ(result->codes[0], 0);
  EXPECT_NE(result->pdf.find("/Subtype /Type3"), std::string::npos);
  EXPECT_NE(result->pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0020"));
  EXPECT_NE(result->pdf.find("/Widths [1.000000]"), std::string::npos);
  EXPECT_NE(result->contentData.find("BT\n"), std::string::npos);
  EXPECT_NE(result->contentData.find("> Tj"), std::string::npos);
  // A pathless space run without cluster metadata still exports selectable text through the
  // typeface's static U+0020 mapping; the metric-only Type3 CharProcs paint no visible fill.
  EXPECT_EQ(result->pdf.find("\nf\n"), std::string::npos);
  EXPECT_EQ(result->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ImageRunUsesTypefaceMapping) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  ImageTypefaceBuilder typefaceBuilder(200);
  auto imageCodec = ImageCodec::MakeFrom(ProjectPath::Absolute("resources/assets/glyph1.png"));
  ASSERT_TRUE(imageCodec != nullptr);
  ASSERT_EQ(typefaceBuilder.addGlyph(std::move(imageCodec), Point::Make(0.f, 0.f), 200.f, 0x1F600),
            static_cast<GlyphID>(1));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_TRUE(typeface->hasColor());

  Font font(typeface, 64.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 1, 64.f, 320.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(512.f, 512.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // The image glyph emits a text layer whose ToUnicode surrogate pair comes from the typeface
  // map; without cluster text no ActualText is written.
  EXPECT_NE(pdf.find("BT\n"), std::string::npos);
  EXPECT_NE(pdf.find("> Tj"), std::string::npos);
  EXPECT_NE(pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_NE(pdf.find("<00> <D83DDE00>"), std::string::npos);
  EXPECT_EQ(pdf.find("<00> <D83CDFCE>"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
  EXPECT_NE(pdf.find("/Subtype /Image"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ImageGlyphScaledTransform) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  ImageTypefaceBuilder typefaceBuilder(200);
  auto imageCodec = ImageCodec::MakeFrom(ProjectPath::Absolute("resources/assets/glyph1.png"));
  ASSERT_TRUE(imageCodec != nullptr);
  ASSERT_EQ(typefaceBuilder.addGlyph(std::move(imageCodec), Point::Make(0.f, 0.f), 200.f, 0x1F600),
            static_cast<GlyphID>(1));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 64.f);

  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 1, 100.f, 160.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  auto blob = blobBuilder.build();
  ASSERT_TRUE(blob != nullptr);

  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(512.f, 512.f);
  ASSERT_TRUE(canvas != nullptr);
  canvas->scale(2.f, 2.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();

  auto scaled = ParseType3Result(stream->readString());
  ASSERT_NE(scaled->content, nullptr);
  float imageMatrix[6] = {};
  ASSERT_TRUE(ReadPDFCmBefore(scaled->contentData, " Do\n", imageMatrix));
  EXPECT_NEAR(imageMatrix[0], 128.f, 0.01f);
  EXPECT_NEAR(imageMatrix[1], 0.f, 0.01f);
  EXPECT_NEAR(imageMatrix[2], 0.f, 0.01f);
  EXPECT_NEAR(imageMatrix[3], -128.f, 0.01f);
  EXPECT_NEAR(imageMatrix[4], 200.f, 0.01f);
  EXPECT_NEAR(imageMatrix[5], 448.f, 0.01f);
  EXPECT_NE(scaled->contentData.find("BT\n"), std::string::npos);
  ASSERT_EQ(scaled->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(scaled->mappings, scaled->codes[0], false, "D83DDE00"));
  EXPECT_EQ(scaled->pdf.find("ActualText"), std::string::npos);
  EXPECT_NE(scaled->pdf.find("/Subtype /Image"), std::string::npos);

  TextBlobBuilder clippedBlobBuilder;
  const auto& clippedBuffer = clippedBlobBuilder.allocRun(font, 1, 100.f, 16.f);
  clippedBuffer.glyphs[0] = static_cast<GlyphID>(1);
  auto clippedBlob = clippedBlobBuilder.build();
  ASSERT_TRUE(clippedBlob != nullptr);

  auto clippedStream = MemoryWriteStream::Make();
  auto clippedDocument = PDFDocument::Make(clippedStream, context, metadata);
  ASSERT_TRUE(clippedDocument != nullptr);
  auto clippedCanvas = clippedDocument->beginPage(150.f, 256.f);
  ASSERT_TRUE(clippedCanvas != nullptr);
  clippedCanvas->scale(2.f, 2.f);
  clippedCanvas->drawTextBlob(clippedBlob, 0.f, 0.f, paint);
  clippedDocument->endPage();
  clippedDocument->close();
  clippedStream->flush();

  auto clipped = ParseType3Result(clippedStream->readString());
  ASSERT_NE(clipped->content, nullptr);
  float clippedImageMatrix[6] = {};
  ASSERT_TRUE(ReadPDFCmBefore(clipped->contentData, " Do\n", clippedImageMatrix));
  EXPECT_NEAR(clippedImageMatrix[4], 200.f, 0.01f);
  EXPECT_NEAR(clippedImageMatrix[5], 160.f, 0.01f);
  EXPECT_GT(clippedImageMatrix[4], 150.f);
  EXPECT_TRUE(clipped->codes.empty());
  EXPECT_TRUE(clipped->mappings.empty());
  EXPECT_EQ(clipped->contentData.find("BT\n"), std::string::npos);
  EXPECT_EQ(clipped->contentData.find("> Tj"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/Subtype /Type3"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3MultiRunSplit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto firstTypeface = MakeSingleGlyphPathTypeface(0x20BB7);
  auto secondTypeface = MakeSingleGlyphPathTypeface('B');
  ASSERT_TRUE(firstTypeface != nullptr);
  ASSERT_TRUE(secondTypeface != nullptr);

  Font firstFont(firstTypeface, 1.f);
  Font secondFont(secondTypeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& firstBuffer = blobBuilder.allocRun(firstFont, 1, 32.f, 160.f);
  firstBuffer.glyphs[0] = static_cast<GlyphID>(1);
  // A supplementary code point followed by a BMP code point exercises multi-byte split boundaries.
  const auto& secondBuffer = blobBuilder.allocRun(secondFont, 1, 132.f, 160.f);
  secondBuffer.glyphs[0] = static_cast<GlyphID>(1);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  size_t runCount = 0;
  for (auto run : *textBlob) {
    EXPECT_EQ(run.glyphCount, 1u);
    EXPECT_EQ(run.runText, nullptr);
    ++runCount;
  }
  EXPECT_EQ(runCount, 2u);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Each run keeps its own Type3 font and ToUnicode map; no blob-wide ActualText or synthetic
  // structure tree is emitted.
  EXPECT_NE(pdf.find("<00> <D842DFB7>"), std::string::npos);
  EXPECT_NE(pdf.find("<00> <0042>"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Document"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Part"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /P\n"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Span"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("EMC\n"), std::string::npos);
  EXPECT_EQ(pdf.find("/Span"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "> Tj"), 2u);
}

TGFX_TEST(PDFExportTest, TextType3DetachSnapshotIsolation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  auto firstTypeface = builder.detach();
  ASSERT_TRUE(firstTypeface != nullptr);
  ASSERT_EQ(firstTypeface->glyphsCount(), static_cast<size_t>(1));

  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  auto secondTypeface = builder.detach();
  ASSERT_TRUE(secondTypeface != nullptr);
  ASSERT_EQ(secondTypeface->glyphsCount(), static_cast<size_t>(2));
  ASSERT_NE(firstTypeface->uniqueID(), secondTypeface->uniqueID());

  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'D'), static_cast<GlyphID>(3));
  ASSERT_EQ(firstTypeface->glyphsCount(), static_cast<size_t>(1));
  ASSERT_EQ(secondTypeface->glyphsCount(), static_cast<size_t>(2));

  PathTypefaceBuilder otherBuilder(100);
  ASSERT_EQ(otherBuilder.addGlyph(glyphPath, 100.f, 'C'), static_cast<GlyphID>(1));
  auto thirdTypeface = otherBuilder.detach();
  ASSERT_TRUE(thirdTypeface != nullptr);
  ASSERT_EQ(thirdTypeface->glyphsCount(), static_cast<size_t>(1));

  auto firstBlob = MakeGlyphBlob(firstTypeface, static_cast<GlyphID>(1), 1.f, 32.f, 40.f);
  auto secondBlob = MakeGlyphBlob(secondTypeface, static_cast<GlyphID>(2), 1.f, 32.f, 80.f);
  auto thirdBlob = MakeGlyphBlob(thirdTypeface, static_cast<GlyphID>(1), 1.f, 32.f, 120.f);
  ASSERT_TRUE(firstBlob != nullptr);
  ASSERT_TRUE(secondBlob != nullptr);
  ASSERT_TRUE(thirdBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(firstBlob, 0.f, 0.f, paint);
  canvas->drawTextBlob(secondBlob, 0.f, 0.f, paint);
  canvas->drawTextBlob(thirdBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Detached snapshots keep their own mappings after later glyph additions and in other builders.
  EXPECT_NE(pdf.find("<00> <0041>"), std::string::npos);
  EXPECT_NE(pdf.find("<00> <0042>"), std::string::npos);
  EXPECT_NE(pdf.find("<00> <0043>"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "<00> <0041>"), 1u);
  EXPECT_EQ(CountOccurrences(pdf, "<00> <0042>"), 1u);
  EXPECT_EQ(CountOccurrences(pdf, "<00> <0043>"), 1u);
  EXPECT_EQ(pdf.find("<00> <0044>"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "> Tj"), 3u);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
}

TGFX_TEST(PDFExportTest, PDFMakeCodeToUnicodeCmapSequences) {
  const std::vector<Unichar> ligature = {'f', 'i'};
  const std::vector<Unichar> mixed = {0x20BB7, 'A', 0x1F600, 'B'};
  const std::vector<Unichar> invalidSurrogate = {0xD800, 'A'};
  const std::vector<Unichar> invalidRange = {0x110000};
  const std::vector<Unichar> invalidZero = {0, 'A'};
  const std::vector<Unichar> trailingInvalid = {'f', -1};
  const std::vector<PDFToUnicodeEntry> entries = {
      {0x0005, {ligature.data(), ligature.size()}},
      {0x0140, {mixed.data(), mixed.size()}},
      {0x0001, {nullptr, 0}},
      {0x0002, {invalidSurrogate.data(), invalidSurrogate.size()}},
      {0x0003, {invalidRange.data(), invalidRange.size()}},
      {0x0004, {invalidZero.data(), invalidZero.size()}},
      {0x0006, {trailingInvalid.data(), trailingInvalid.size()}},
      {0x0005, {mixed.data(), mixed.size()}},
  };
  auto cmapStream = PDFMakeCodeToUnicodeCmap(entries, true);
  ASSERT_TRUE(cmapStream != nullptr);
  ASSERT_GT(cmapStream->size(), 0u);
  std::string cmap(cmapStream->size(), '\0');
  ASSERT_EQ(cmapStream->read(&cmap[0], cmap.size()), cmap.size());
  EXPECT_NE(cmap.find("1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange"),
            std::string::npos);
  EXPECT_NE(cmap.find("2 beginbfchar\n<0005> <00660069>\n"
                      "<0140> <D842DFB70041D83DDE000042>\nendbfchar"),
            std::string::npos);

  const std::vector<PDFToUnicodeEntry> invalidEntries = {
      {0x0001, {nullptr, 0}},
      {0x0002, {invalidSurrogate.data(), invalidSurrogate.size()}}};
  EXPECT_TRUE(PDFMakeCodeToUnicodeCmap(invalidEntries, true) == nullptr);
}

TGFX_TEST(PDFExportTest, TextType3PathGlyphUnicodeSequences) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, std::string_view("A")), static_cast<GlyphID>(1));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, std::string_view("fi")), static_cast<GlyphID>(2));
  auto provider = PathProvider::Wrap(glyphPath);
  ASSERT_TRUE(provider != nullptr);
  ASSERT_EQ(builder.addGlyph(provider, 100.f, std::string_view("𠮷B")), static_cast<GlyphID>(3));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, std::string_view("😀")), static_cast<GlyphID>(4));
  auto firstTypeface = builder.detach();
  ASSERT_TRUE(firstTypeface != nullptr);
  auto firstSequence = firstTypeface->getGlyphUnicodeSequence(2);
  EXPECT_TRUE(SequenceEquals(firstSequence, {'f', 'i'}));
  EXPECT_TRUE(SequenceEquals(firstTypeface->getGlyphUnicodeSequence(3), {0x20BB7, 'B'}));

  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, std::string_view()), static_cast<GlyphID>(5));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, std::string_view("\xE4\xB8")),
            static_cast<GlyphID>(6));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, std::string_view("\xED\xA0\x80")),
            static_cast<GlyphID>(7));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_NE(firstTypeface->uniqueID(), typeface->uniqueID());
  ASSERT_EQ(firstTypeface->glyphsCount(), static_cast<size_t>(4));
  ASSERT_EQ(typeface->glyphsCount(), static_cast<size_t>(7));
  // Borrowed views and detached snapshots stay independent of later builder appends.
  EXPECT_TRUE(SequenceEquals(firstSequence, {'f', 'i'}));
  EXPECT_EQ(firstTypeface->getGlyphUnicodeSequence(5).size, 0u);
  EXPECT_EQ(typeface->getGlyphUnicodeSequence(5).size, 0u);
  EXPECT_EQ(typeface->getGlyphUnicodeSequence(6).size, 0u);
  EXPECT_EQ(typeface->getGlyphUnicodeSequence(7).size, 0u);
  EXPECT_TRUE(SequenceEquals(typeface->getGlyphUnicodeSequence(4), {0x1F600}));

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const GlyphID glyphOrder[] = {2, 3, 1, 4, 5, 6, 7};
  const auto& buffer = blobBuilder.allocRun(font, 7, 32.f, 160.f);
  for (size_t i = 0; i < 7; ++i) {
    buffer.glyphs[i] = glyphOrder[i];
  }
  auto blob = blobBuilder.build();
  ASSERT_TRUE(blob != nullptr);

  auto pdf = RenderBlobToPDF(context, blob);
  ASSERT_FALSE(pdf.empty());
  auto objects = ParsePDFObjects(pdf);
  const auto* fontObject = FindPDFObjectContaining(objects, "/Subtype /Type3");
  ASSERT_NE(fontObject, nullptr);
  const auto* cmapObject = FindToUnicodeObject(objects, *fontObject);
  ASSERT_NE(cmapObject, nullptr);
  auto mappings = ReadCMapMappings(*cmapObject);
  ASSERT_FALSE(mappings.empty());
  const auto* content = FindPageContentObject(objects);
  ASSERT_NE(content, nullptr);
  std::vector<uint16_t> codes;
  ASSERT_TRUE(ReadTjGlyphCodes(content->body, 1, &codes));
  ASSERT_EQ(codes.size(), 4u);
  EXPECT_TRUE(CMapHasEntry(mappings, codes[0], false, "00660069"));
  EXPECT_TRUE(CMapHasEntry(mappings, codes[1], false, "D842DFB70042"));
  EXPECT_TRUE(CMapHasEntry(mappings, codes[2], false, "0041"));
  EXPECT_TRUE(CMapHasEntry(mappings, codes[3], false, "D83DDE00"));
  EXPECT_NE(mappings.find("4 beginbfchar\n"), std::string::npos);
  EXPECT_EQ(mappings.find("bfrange"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ImageGlyphUnicodeSequences) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  ImageTypefaceBuilder builder(200);
  auto imageCodec = ImageCodec::MakeFrom(ProjectPath::Absolute("resources/assets/glyph1.png"));
  ASSERT_TRUE(imageCodec != nullptr);
  ASSERT_EQ(builder.addGlyph(imageCodec, Point::Make(0.f, 0.f), 200.f, std::string_view("A")),
            static_cast<GlyphID>(1));
  ASSERT_EQ(builder.addGlyph(imageCodec, Point::Make(0.f, 0.f), 200.f, std::string_view("fi")),
            static_cast<GlyphID>(2));
  ASSERT_EQ(builder.addGlyph(imageCodec, Point::Make(0.f, 0.f), 200.f, std::string_view("𠮷😀")),
            static_cast<GlyphID>(3));
  ASSERT_EQ(
      builder.addGlyph(imageCodec, Point::Make(0.f, 0.f), 200.f, std::string_view("\xC0\x80")),
      static_cast<GlyphID>(4));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_TRUE(typeface->hasColor());
  EXPECT_TRUE(SequenceEquals(typeface->getGlyphUnicodeSequence(2), {'f', 'i'}));
  EXPECT_EQ(typeface->getGlyphUnicodeSequence(4).size, 0u);

  Font font(typeface, 64.f);
  TextBlobBuilder blobBuilder;
  const GlyphID glyphOrder[] = {2, 3, 1, 4};
  const auto& buffer = blobBuilder.allocRun(font, 4, 64.f, 128.f);
  for (size_t i = 0; i < 4; ++i) {
    buffer.glyphs[i] = glyphOrder[i];
  }
  auto blob = blobBuilder.build();
  ASSERT_TRUE(blob != nullptr);

  auto pdf = RenderBlobToPDF(context, blob);
  ASSERT_FALSE(pdf.empty());
  auto objects = ParsePDFObjects(pdf);
  const auto* fontObject = FindPDFObjectContaining(objects, "/Subtype /Type3");
  ASSERT_NE(fontObject, nullptr);
  const auto* cmapObject = FindToUnicodeObject(objects, *fontObject);
  ASSERT_NE(cmapObject, nullptr);
  auto mappings = ReadCMapMappings(*cmapObject);
  ASSERT_FALSE(mappings.empty());
  const auto* content = FindPageContentObject(objects);
  ASSERT_NE(content, nullptr);
  std::vector<uint16_t> codes;
  ASSERT_TRUE(ReadTjGlyphCodes(content->body, 1, &codes));
  ASSERT_EQ(codes.size(), 3u);
  EXPECT_TRUE(CMapHasEntry(mappings, codes[0], false, "00660069"));
  EXPECT_TRUE(CMapHasEntry(mappings, codes[1], false, "D842DFB7D83DDE00"));
  EXPECT_TRUE(CMapHasEntry(mappings, codes[2], false, "0041"));
  EXPECT_EQ(mappings.find("<00> <"), std::string::npos);
  EXPECT_NE(mappings.find("3 beginbfchar\n"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_NE(pdf.find("/Subtype /Image"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType0RealFontUsesTwoByteCodes) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 24.f);
  auto firstGlyph = font.getGlyphID('A');
  auto secondGlyph = font.getGlyphID(0x4E2D);
  ASSERT_GT(firstGlyph, 0);
  ASSERT_GT(secondGlyph, 0);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 2, 32.f, 64.f);
  buffer.glyphs[0] = firstGlyph;
  buffer.glyphs[1] = secondGlyph;
  auto blob = blobBuilder.build();
  ASSERT_TRUE(blob != nullptr);

  auto pdf = RenderBlobToPDF(context, blob);
  ASSERT_FALSE(pdf.empty());
  auto objects = ParsePDFObjects(pdf);
  const auto* fontObject = FindPDFObjectContaining(objects, "/Subtype /Type0");
  ASSERT_NE(fontObject, nullptr);
  EXPECT_NE(fontObject->body.find("/Encoding /Identity-H"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "/Subtype /Type0"), 1u);
  const auto* cmapObject = FindToUnicodeObject(objects, *fontObject);
  ASSERT_NE(cmapObject, nullptr);
  EXPECT_TRUE(CMapHasEntry(cmapObject->body, firstGlyph, true, "0041"));
  EXPECT_TRUE(CMapHasEntry(cmapObject->body, secondGlyph, true, "4E2D"));
  const auto* content = FindPageContentObject(objects);
  ASSERT_NE(content, nullptr);
  std::vector<uint16_t> codes;
  ASSERT_TRUE(ReadTjGlyphCodes(content->body, 2, &codes));
  ASSERT_EQ(codes.size(), 2u);
  EXPECT_EQ(codes[0], firstGlyph);
  EXPECT_EQ(codes[1], secondGlyph);
}

TGFX_TEST(PDFExportTest, TextType3MultiCodepointOnlyMappingWithoutText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, std::string_view("fi")), static_cast<GlyphID>(1));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);
  ASSERT_EQ(typeface->glyphsCount(), static_cast<size_t>(1));
  EXPECT_TRUE(SequenceEquals(typeface->getGlyphUnicodeSequence(1), {'f', 'i'}));

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 1, 32.f, 160.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  auto blob = blobBuilder.build();
  ASSERT_TRUE(blob != nullptr);
  size_t runCount = 0;
  for (auto glyphRun : *blob) {
    ++runCount;
    EXPECT_EQ(glyphRun.runText, nullptr);
  }
  EXPECT_EQ(runCount, 1u);

  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "00660069"));
  EXPECT_EQ(result->mappings.find("beginbfrange"), std::string::npos);
  EXPECT_NE(result->mappings.find("1 beginbfchar\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "> Tj"), 1u);
  EXPECT_EQ(result->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/Span"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/StructTreeRoot"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterMultiCodepointMapping) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"fi", "A"}, 1.f, {1, 2}, 32.f, 160.f, "fiA", {0, 2});
  ASSERT_TRUE(blob != nullptr);
  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 2u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "00660069"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "0041"));
  EXPECT_EQ(result->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/StructTreeRoot"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterMismatchWrapsOneCluster) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob =
      MakeClusterBlob({"A", "C", "D", "Z"}, 1.f, {1, 2, 3, 4}, 32.f, 160.f, "ABXZ", {0, 2, 2, 3});
  ASSERT_TRUE(blob != nullptr);
  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 4u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0041"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "0043"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[3], false, "005A"));
  EXPECT_EQ(CountOccurrences(result->contentData, "/Span<</ActualText"), 2u);
  EXPECT_EQ(CountOccurrences(result->contentData, "EMC\n"), 2u);
  auto btPosition = result->contentData.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);

  size_t span = 0;
  size_t emc = 0;
  std::string text;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, 0, &span, &emc, &text, &spanCodes));
  EXPECT_LT(btPosition, span);
  EXPECT_EQ(text, "AB");
  ASSERT_EQ(spanCodes.size(), 1u);
  EXPECT_EQ(spanCodes[0], result->codes[0]);
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, emc, &span, &emc, &text, &spanCodes));
  EXPECT_EQ(text, "X");
  ASSERT_EQ(spanCodes.size(), 2u);
  EXPECT_EQ(spanCodes[0], result->codes[1]);
  EXPECT_EQ(spanCodes[1], result->codes[2]);
  auto etPosition = result->contentData.find("ET\n", emc);
  ASSERT_NE(etPosition, std::string::npos);
  EXPECT_LT(emc, etPosition);
  EXPECT_NE(result->contentData.find(FormatPDFCode(result->codes[3], false), emc),
            std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterWhitespaceActualText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"A", "B", "C"}, 1.f, {1, 2, 3}, 32.f, 160.f, "A\tB\nC", {0, 2, 4});
  ASSERT_TRUE(blob != nullptr);
  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 3u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0041"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "0042"));
  EXPECT_EQ(CountOccurrences(result->contentData, "/Span<</ActualText"), 2u);
  EXPECT_EQ(CountOccurrences(result->contentData, "EMC\n"), 2u);
  auto btPosition = result->contentData.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);

  size_t span = 0;
  size_t emc = 0;
  std::string text;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, 0, &span, &emc, &text, &spanCodes));
  EXPECT_LT(btPosition, span);
  EXPECT_EQ(text, "A\t");
  ASSERT_EQ(spanCodes.size(), 1u);
  EXPECT_EQ(spanCodes[0], result->codes[0]);
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, emc, &span, &emc, &text, &spanCodes));
  EXPECT_EQ(text, "B\n");
  ASSERT_EQ(spanCodes.size(), 1u);
  EXPECT_EQ(spanCodes[0], result->codes[1]);
  EXPECT_EQ(result->contentData.find("/Span<</ActualText", emc), std::string::npos);
  auto etPosition = result->contentData.find("ET\n", emc);
  ASSERT_NE(etPosition, std::string::npos);
  EXPECT_LT(emc, etPosition);
  EXPECT_NE(result->contentData.find(FormatPDFCode(result->codes[2], false), emc),
            std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterConsecutiveSpaceBatch) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob =
      MakeClusterBlob({"A", " ", "B"}, 1.f, {1, 2, 2, 3}, 32.f, 160.f, "A  B", {0, 1, 2, 3});
  ASSERT_TRUE(blob != nullptr);
  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 4u);
  EXPECT_EQ(result->codes[1], result->codes[2]);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0041"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "0020"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[2], false, "0020"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[3], false, "0042"));
  EXPECT_EQ(CountOccurrences(result->contentData, "> Tj"), 1u);
  EXPECT_EQ(result->contentData.find("/Span"), std::string::npos);
  EXPECT_EQ(result->pdf.find("ActualText"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterClippingOmitsHiddenText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"D", "S", "C", "Z"}, 10.f, {1, 2, 3, 4}, 32.f, 160.f, "DSECRET",
                              {0, 1, 1, 4});
  ASSERT_TRUE(blob != nullptr);
  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  canvas->clipRect(Rect::MakeXYWH(0.f, 0.f, 46.f, 256.f));
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();

  auto result = ParseType3Result(stream->readString());
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 2u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0044"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "0053"));
  EXPECT_EQ(result->mappings.find("<0043>"), std::string::npos);
  EXPECT_EQ(result->mappings.find("<005A>"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "> Tj"), 1u);
  EXPECT_EQ(result->contentData.find("SEC"), std::string::npos);
  EXPECT_EQ(result->contentData.find("RET"), std::string::npos);
  EXPECT_EQ(result->pdf.find("ActualText"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterFullClippingOmitsTextLayer) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"D", "S", "C", "Z"}, 10.f, {1, 2, 3, 4}, 32.f, 160.f, "DSECRET",
                              {0, 1, 1, 4});
  ASSERT_TRUE(blob != nullptr);
  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  canvas->clipRect(Rect::MakeXYWH(0.f, 0.f, 20.f, 256.f));
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();

  auto result = ParseType3Result(stream->readString());
  ASSERT_NE(result->content, nullptr);
  EXPECT_TRUE(result->codes.empty());
  EXPECT_TRUE(result->mappings.empty());
  EXPECT_EQ(result->contentData.find("BT\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "> Tj"), 0u);
  EXPECT_EQ(result->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/Span"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/Subtype /Type3"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/StructTreeRoot"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ComplexClipOmitsCornerGlyph) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 10.f);
  TextBlobBuilder builder;
  const auto& buffer = builder.allocRunPosH(font, 2, 160.f);
  ASSERT_NE(buffer.runText, nullptr);
  *buffer.runText = RunText{"AX", {0, 1}};
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  buffer.positions[0] = 32.f;
  buffer.positions[1] = 104.f;
  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);

  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  Path clipPath = {};
  clipPath.addOval(Rect::MakeXYWH(16.f, 80.f, 96.f, 96.f));
  canvas->clipPath(clipPath);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();

  auto result = ParseType3Result(stream->readString());
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0041"));
  EXPECT_EQ(result->mappings.find("0042"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "> Tj"), 1u);
  EXPECT_EQ(result->contentData.find("ActualText"), std::string::npos);
  EXPECT_EQ(result->contentData.find("(X)"), std::string::npos);
  EXPECT_EQ(result->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ComplexClipInverseOvalOmitsHoleGlyph) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 10.f);
  TextBlobBuilder builder;
  const auto& buffer = builder.allocRunPos(font, 2);
  ASSERT_NE(buffer.runText, nullptr);
  *buffer.runText = RunText{"OUTSIDEINSIDE", {0, 7}};
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  buffer.positions[0] = 16.f;
  buffer.positions[1] = 16.f;
  buffer.positions[2] = 123.f;
  buffer.positions[3] = 123.f;
  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);

  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  // A lies outside the oval bounds in the page corner, while B lies inside the hole.
  Path clipPath = {};
  clipPath.addOval(Rect::MakeXYWH(64.f, 64.f, 128.f, 128.f));
  clipPath.toggleInverseFillType();
  canvas->clipPath(clipPath);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();

  auto result = ParseType3Result(stream->readString());
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0041"));
  EXPECT_EQ(result->mappings.find("0042"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "> Tj"), 1u);
  EXPECT_NE(result->contentData.find("/Span<</ActualText (OUTSIDE) >> BDC\n"), std::string::npos);
  EXPECT_EQ(result->contentData.find("INSIDE"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->pdf, "ActualText"), 1u);
  EXPECT_NE(result->contentData.find("\nf\n"), std::string::npos);

  // The clip must be the finite page with an even-odd hole, not the oval interior.
  auto clipPosition = result->contentData.find("W* n\n");
  ASSERT_NE(clipPosition, std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "W* n\n"), 1u);
  EXPECT_EQ(result->contentData.find("W n\n"), std::string::npos);
  auto clipStart = result->contentData.rfind("q\n", clipPosition);
  ASSERT_NE(clipStart, std::string::npos);
  auto clipData = result->contentData.substr(clipStart + 2, clipPosition - clipStart - 2);
  EXPECT_EQ(CountOccurrences(clipData, "h\n") + CountOccurrences(clipData, "re\n"), 2u);
  EXPECT_NE(clipData.find("256.000000"), std::string::npos);
  EXPECT_TRUE(clipData.find(" l\n") != std::string::npos ||
              clipData.find(" re\n") != std::string::npos);
  EXPECT_TRUE(clipData.find(" c\n") != std::string::npos ||
              clipData.find(" y\n") != std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterFormXObjectActualText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"中", "文"}, 1.f, {1, 2}, 32.f, 160.f, "中 文", {0, 4});
  ASSERT_TRUE(blob != nullptr);
  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  Paint backgroundPaint;
  backgroundPaint.setColor(Color::White());
  canvas->drawRect(Rect::MakeXYWH(0.f, 0.f, 64.f, 64.f), backgroundPaint);
  Paint paint;
  paint.setColor(Color::Black());
  paint.setBlendMode(BlendMode::SrcOut);
  canvas->drawTextBlob(blob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  stream->flush();

  auto result = ParseType3Result(stream->readString(), false);
  const auto* formObject = FindFormObjectContaining(result->objects, "/Span<</ActualText ");
  ASSERT_NE(formObject, nullptr);
  EXPECT_NE(formObject->body.find("/Subtype /Form"), std::string::npos);
  std::string formContent;
  ASSERT_TRUE(ReadPDFStreamData(*formObject, &formContent));
  size_t span = 0;
  size_t emc = 0;
  std::string text;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(formContent, 0, &span, &emc, &text, &spanCodes));
  EXPECT_EQ(text, "中 ");
  ASSERT_EQ(spanCodes.size(), 1u);
  auto btPosition = formContent.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);
  EXPECT_LT(btPosition, span);
  EXPECT_LT(span, emc);
  EXPECT_EQ(CountOccurrences(formContent, "EMC\n"), 1u);
  EXPECT_EQ(CountOccurrences(result->pdf, "ActualText"), 1u);
  std::vector<uint16_t> codes;
  ASSERT_TRUE(ReadTjGlyphCodes(formContent, 1, &codes));
  ASSERT_EQ(codes.size(), 2u);
  EXPECT_EQ(spanCodes[0], codes[0]);
  EXPECT_NE(formContent.find(FormatPDFCode(codes[1], false), emc), std::string::npos);
  auto etPosition = formContent.find("ET\n", emc);
  ASSERT_NE(etPosition, std::string::npos);
  EXPECT_LT(emc, etPosition);
  EXPECT_TRUE(CMapHasEntry(result->mappings, codes[0], false, "4E2D"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, codes[1], false, "6587"));
  const auto* pageContent = FindPageContentObject(result->objects);
  ASSERT_NE(pageContent, nullptr);
  std::string pageContentData;
  ASSERT_TRUE(ReadPDFStreamData(*pageContent, &pageContentData));
  EXPECT_EQ(pageContentData.find("ActualText"), std::string::npos);
  EXPECT_EQ(pageContentData.find("BT\n"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterReversedEqualOffsets) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"C", "X", "A"}, 1.f, {1, 2, 3}, 32.f, 160.f, "ABC", {2, 2, 0});
  ASSERT_TRUE(blob != nullptr);
  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 3u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0043"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "0058"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[2], false, "0041"));
  EXPECT_EQ(CountOccurrences(result->contentData, "/Span<</ActualText"), 2u);
  EXPECT_EQ(CountOccurrences(result->contentData, "EMC\n"), 2u);
  auto btPosition = result->contentData.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);

  size_t span = 0;
  size_t emc = 0;
  std::string text;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, 0, &span, &emc, &text, &spanCodes));
  EXPECT_LT(btPosition, span);
  EXPECT_EQ(text, "C");
  ASSERT_EQ(spanCodes.size(), 2u);
  EXPECT_EQ(spanCodes[0], result->codes[0]);
  EXPECT_EQ(spanCodes[1], result->codes[1]);
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, emc, &span, &emc, &text, &spanCodes));
  EXPECT_EQ(text, "AB");
  ASSERT_EQ(spanCodes.size(), 1u);
  EXPECT_EQ(spanCodes[0], result->codes[2]);
  EXPECT_EQ(result->contentData.find("/Span<</ActualText", emc), std::string::npos);
  auto etPosition = result->contentData.find("ET\n", emc);
  ASSERT_NE(etPosition, std::string::npos);
  EXPECT_LT(emc, etPosition);
  EXPECT_EQ(result->contentData.find("/ReversedChars"), std::string::npos);
  std::string streamText;
  ASSERT_TRUE(ReadStreamOrderText(*result, &streamText));
  EXPECT_EQ(streamText, "CAB");
}

TGFX_TEST(PDFExportTest, TextType3ClusterNonMonotonicSourceOrder) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"A", " ", "C", "B", " "}, 1.f, {1, 2, 3, 4, 5}, 32.f, 160.f, "A B C",
                              {0, 1, 4, 2, 3});
  ASSERT_TRUE(blob != nullptr);
  auto control =
      MakeClusterBlob({"A", " ", "C", "B", " "}, 1.f, {1, 2, 3, 4, 5}, 32.f, 160.f, "", {});
  ASSERT_TRUE(control != nullptr);

  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 5u);
  const char* expectedChars[] = {"0041", "0020", "0042", "0020", "0043"};
  for (size_t index = 0; index < result->codes.size(); ++index) {
    EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[index], false, expectedChars[index]));
  }
  EXPECT_EQ(result->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "> Tj"), 3u);
  EXPECT_EQ(CountOccurrences(result->contentData, " Td "), 2u);
  // Source order steps the line matrix from x=32 to 35 and back to C's x=34.
  EXPECT_NE(result->contentData.find("3.000000 -0.000000 Td"), std::string::npos);
  EXPECT_NE(result->contentData.find("-1.000000 -0.000000 Td"), std::string::npos);

  size_t runCount = 0;
  for (auto run : *blob) {
    ASSERT_EQ(run.glyphCount, 5u);
    const GlyphID expectedGlyphs[] = {1, 2, 3, 4, 5};
    const float expectedPositions[] = {32.f, 33.f, 34.f, 35.f, 36.f};
    const uint32_t expectedOffsets[] = {0, 1, 4, 2, 3};
    for (size_t index = 0; index < 5; ++index) {
      EXPECT_EQ(run.glyphs[index], expectedGlyphs[index]);
      EXPECT_FLOAT_EQ(run.positions[index], expectedPositions[index]);
    }
    ASSERT_NE(run.runText, nullptr);
    EXPECT_EQ(run.runText->text, "A B C");
    ASSERT_EQ(run.runText->clusters.size(), 5u);
    for (size_t index = 0; index < 5; ++index) {
      EXPECT_EQ(run.runText->clusters[index], expectedOffsets[index]);
    }
    ++runCount;
  }
  EXPECT_EQ(runCount, 1u);

  auto controlResult = RenderType3Result(context, control);
  ASSERT_NE(controlResult->content, nullptr);
  size_t controlRunCount = 0;
  for (auto run : *control) {
    EXPECT_EQ(run.runText, nullptr);
    ++controlRunCount;
  }
  EXPECT_EQ(controlRunCount, 1u);

  auto btPosition = result->contentData.find("BT\n");
  auto controlBtPosition = controlResult->contentData.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);
  ASSERT_NE(controlBtPosition, std::string::npos);
  const auto pathData = result->contentData.substr(0, btPosition);
  const auto controlPathData = controlResult->contentData.substr(0, controlBtPosition);
  EXPECT_EQ(CountOccurrences(pathData, "\nf\n"), 1u);
  EXPECT_EQ(CountOccurrences(controlPathData, "\nf\n"), 1u);
  EXPECT_EQ(pathData, controlPathData);

  auto clipped = ParseType3Result(
      RenderClippedBlobToPDF(context, blob, Rect::MakeXYWH(0.f, 0.f, 33.5f, 256.f)));
  ASSERT_NE(clipped->content, nullptr);
  ASSERT_EQ(clipped->codes.size(), 2u);
  EXPECT_TRUE(CMapHasEntry(clipped->mappings, clipped->codes[0], false, "0041"));
  EXPECT_TRUE(CMapHasEntry(clipped->mappings, clipped->codes[1], false, "0020"));
  EXPECT_EQ(clipped->pdf.find("ActualText"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ComplexTransformTextMatrix) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  FontMetrics metrics = {};
  metrics.leading = 25.f;
  typefaceBuilder.setMetrics(metrics);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 10.f);
  ASSERT_GT(font.getMetrics().leading, 0.f);

  TextBlobBuilder rsxformBuilder;
  const auto& rsxformBuffer = rsxformBuilder.allocRunRSXform(font, 1);
  ASSERT_NE(rsxformBuffer.runText, nullptr);
  ASSERT_NE(rsxformBuffer.positions, nullptr);
  rsxformBuffer.glyphs[0] = static_cast<GlyphID>(1);
  reinterpret_cast<RSXform*>(rsxformBuffer.positions)[0] = RSXform::Make(0.f, 1.f, 100.f, 50.f);
  *rsxformBuffer.runText = RunText{"A", {0}};
  auto rsxformBlob = rsxformBuilder.build();
  ASSERT_TRUE(rsxformBlob != nullptr);

  auto rsxformResult = RenderType3Result(context, rsxformBlob);
  ASSERT_NE(rsxformResult->content, nullptr);
  float rsxformTm[6] = {};
  ASSERT_TRUE(ReadPDFTmValues(rsxformResult->contentData, 0, rsxformTm, nullptr));
  EXPECT_NEAR(rsxformTm[0], 0.f, 0.01f);
  EXPECT_NEAR(rsxformTm[1], 10.f, 0.01f);
  EXPECT_NEAR(rsxformTm[2], 10.f, 0.01f);
  EXPECT_NEAR(rsxformTm[3], 0.f, 0.01f);
  EXPECT_NEAR(rsxformTm[4], 100.f, 0.01f);
  EXPECT_NEAR(rsxformTm[5], 50.f, 0.01f);
  EXPECT_EQ(CountOccurrences(rsxformResult->contentData, " Tm\n"), 1u);
  EXPECT_EQ(CountOccurrences(rsxformResult->contentData, "> Tj"), 1u);
  ASSERT_EQ(rsxformResult->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(rsxformResult->mappings, rsxformResult->codes[0], false, "0041"));
  EXPECT_EQ(rsxformResult->pdf.find("ActualText"), std::string::npos);

  TextBlobBuilder matrixBuilder;
  const auto& matrixBuffer = matrixBuilder.allocRunMatrix(font, 1);
  ASSERT_NE(matrixBuffer.runText, nullptr);
  ASSERT_NE(matrixBuffer.positions, nullptr);
  matrixBuffer.glyphs[0] = static_cast<GlyphID>(1);
  matrixBuffer.positions[0] = 0.f;
  matrixBuffer.positions[1] = -1.f;
  matrixBuffer.positions[2] = 200.f;
  matrixBuffer.positions[3] = 1.f;
  matrixBuffer.positions[4] = 0.f;
  matrixBuffer.positions[5] = 80.f;
  *matrixBuffer.runText = RunText{"A", {0}};
  auto matrixBlob = matrixBuilder.build();
  ASSERT_TRUE(matrixBlob != nullptr);

  auto matrixResult = RenderType3Result(context, matrixBlob);
  ASSERT_NE(matrixResult->content, nullptr);
  float matrixTm[6] = {};
  ASSERT_TRUE(ReadPDFTmValues(matrixResult->contentData, 0, matrixTm, nullptr));
  EXPECT_NEAR(matrixTm[0], 0.f, 0.01f);
  EXPECT_NEAR(matrixTm[1], 10.f, 0.01f);
  EXPECT_NEAR(matrixTm[2], 10.f, 0.01f);
  EXPECT_NEAR(matrixTm[3], 0.f, 0.01f);
  EXPECT_NEAR(matrixTm[4], 200.f, 0.01f);
  EXPECT_NEAR(matrixTm[5], 80.f, 0.01f);
  EXPECT_EQ(CountOccurrences(matrixResult->contentData, " Tm\n"), 1u);
  EXPECT_EQ(CountOccurrences(matrixResult->contentData, "> Tj"), 1u);
  ASSERT_EQ(matrixResult->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(matrixResult->mappings, matrixResult->codes[0], false, "0041"));
  EXPECT_EQ(matrixResult->pdf.find("ActualText"), std::string::npos);

  TextBlobBuilder positionedBuilder;
  const auto& positionedBuffer = positionedBuilder.allocRun(font, 1, 32.f, 140.f);
  ASSERT_NE(positionedBuffer.runText, nullptr);
  positionedBuffer.glyphs[0] = static_cast<GlyphID>(1);
  *positionedBuffer.runText = RunText{"A", {0}};
  auto positionedBlob = positionedBuilder.build();
  ASSERT_TRUE(positionedBlob != nullptr);
  auto positionedResult = RenderType3Result(context, positionedBlob);
  ASSERT_NE(positionedResult->content, nullptr);
  float positionedTm[6] = {};
  ASSERT_TRUE(ReadPDFTmValues(positionedResult->contentData, 0, positionedTm, nullptr));
  EXPECT_NEAR(positionedTm[0], 10.f, 0.01f);
  EXPECT_NEAR(positionedTm[1], 0.f, 0.01f);
  EXPECT_NEAR(positionedTm[2], 0.f, 0.01f);
  EXPECT_NEAR(positionedTm[3], -10.f, 0.01f);
  EXPECT_NEAR(positionedTm[4], 32.f, 0.01f);
  EXPECT_NEAR(positionedTm[5], 140.f, 0.01f);
}

TGFX_TEST(PDFExportTest, TextType3SameTypefaceRepeated) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& firstBuffer = blobBuilder.allocRun(font, 1, 32.f, 60.f);
  ASSERT_NE(firstBuffer.runText, nullptr);
  *firstBuffer.runText = RunText{"Z", {0}};
  firstBuffer.glyphs[0] = static_cast<GlyphID>(1);
  auto firstBlob = blobBuilder.build();
  const auto& secondBuffer = blobBuilder.allocRun(font, 1, 32.f, 140.f);
  ASSERT_NE(secondBuffer.runText, nullptr);
  *secondBuffer.runText = RunText{"Y", {0}};
  secondBuffer.glyphs[0] = static_cast<GlyphID>(2);
  auto secondBlob = blobBuilder.build();
  ASSERT_TRUE(firstBlob != nullptr);
  ASSERT_TRUE(secondBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(firstBlob, 0.f, 0.f, paint);
  canvas->drawTextBlob(secondBlob, 0.f, 0.f, paint);
  canvas->drawTextBlob(firstBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Each draw emits its own inline ActualText for a mismatched cluster; no synthetic structure
  // tree is created.
  EXPECT_EQ(CountOccurrences(pdf, "/Subtype /Type3"), 1u);
  EXPECT_EQ(CountOccurrences(pdf, "/ToUnicode"), 1u);
  EXPECT_NE(pdf.find("2 beginbfchar\n<00> <0042>\n<01> <0041>\nendbfchar"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "<01> Tj"), 2u);
  EXPECT_EQ(CountOccurrences(pdf, "<00> Tj"), 1u);
  EXPECT_EQ(CountOccurrences(pdf, "/Span<</ActualText (Z) >> BDC\n"), 2u);
  EXPECT_EQ(CountOccurrences(pdf, "/Span<</ActualText (Y) >> BDC\n"), 1u);
  EXPECT_EQ(CountOccurrences(pdf, "ActualText"), 3u);
  EXPECT_EQ(CountOccurrences(pdf, "EMC\n"), 3u);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Document"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Part"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /P\n"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Span"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3MappingWithoutRunText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 2, 32.f, 160.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Font-level mapping drives the text layer even when the TextBlob stores no run text.
  EXPECT_NE(pdf.find("\nf\n"), std::string::npos);
  EXPECT_NE(pdf.find("<0100> Tj"), std::string::npos);
  EXPECT_NE(pdf.find("2 beginbfchar\n<00> <0042>\n<01> <0041>\nendbfchar"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClipCullsGlyphs) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRunPos(font, 2);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  buffer.positions[0] = 32.f;
  buffer.positions[1] = 160.f;
  buffer.positions[2] = 180.f;
  buffer.positions[3] = 160.f;
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  canvas->clipRect(Rect::MakeXYWH(0.f, 0.f, 128.f, 256.f));
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  // Glyph 2 lies outside the clip, so only glyph 1 reaches the text layer and the CMap.
  EXPECT_EQ(CountOccurrences(pdf, "> Tj"), 1u);
  EXPECT_NE(pdf.find("<01> Tj"), std::string::npos);
  EXPECT_EQ(pdf.find("<00> Tj"), std::string::npos);
  EXPECT_NE(pdf.find("1 beginbfchar\n<01> <0041>\nendbfchar"), std::string::npos);
  EXPECT_EQ(pdf.find("<0042>"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ActualTextPreservesOriginalText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'C'), static_cast<GlyphID>(2));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'D'), static_cast<GlyphID>(3));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);

  // The original text has more code points than the glyph slots and contains a tab, a newline, and
  // consecutive spaces; per-glyph offsets keep the full text in local ActualText spans.
  const std::string originalText = "A\tB\nC  D";
  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 3, 32.f, 160.f);
  ASSERT_NE(buffer.runText, nullptr);
  *buffer.runText = RunText{originalText, {0, 4, 4}};
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  buffer.glyphs[2] = static_cast<GlyphID>(3);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  auto objects = ParsePDFObjects(pdf);
  ASSERT_FALSE(objects.empty());

  const auto* page = FindPageObject(objects, 0);
  ASSERT_NE(page, nullptr);
  auto contentRef = ReadPDFRefAfterKey(page->body, "/Contents ");
  const auto* content = FindPDFObjectByNumber(objects, contentRef);
  ASSERT_NE(content, nullptr);
  std::string contentData;
  ASSERT_TRUE(ReadPDFStreamData(*content, &contentData));
  EXPECT_EQ(CountOccurrences(contentData, "/Span<</ActualText"), 2u);
  EXPECT_EQ(CountOccurrences(contentData, "EMC\n"), 2u);
  auto btPosition = contentData.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);

  size_t span = 0;
  size_t emc = 0;
  std::string spanText;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(contentData, 0, &span, &emc, &spanText, &spanCodes));
  EXPECT_LT(btPosition, span);
  EXPECT_EQ(spanText, "A\tB\n");
  ASSERT_EQ(spanCodes.size(), 1u);
  const std::string firstSpanText = spanText;
  ASSERT_TRUE(ReadInlineActualTextSpan(contentData, emc, &span, &emc, &spanText, &spanCodes));
  EXPECT_EQ(spanText, "C  D");
  ASSERT_EQ(spanCodes.size(), 2u);
  EXPECT_EQ(firstSpanText + spanText, originalText);
  EXPECT_EQ(contentData.find("/Span<</ActualText", emc), std::string::npos);
  auto etPosition = contentData.find("ET\n", emc);
  ASSERT_NE(etPosition, std::string::npos);
  EXPECT_LT(emc, etPosition);

  // ToUnicode follows the typeface map rather than the original text code points.
  EXPECT_NE(pdf.find("3 beginbfchar\n<00> <0044>\n<01> <0043>\n<02> <0041>\nendbfchar"),
            std::string::npos);
  EXPECT_EQ(pdf.find("<00> <0042>"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "ActualText"), 2u);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Document"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Part"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /P\n"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3StructureTreeMultiPage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto typeface = MakeSingleGlyphPathTypeface('A');
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 1, 32.f, 160.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  for (int pageIndex = 0; pageIndex < 2; ++pageIndex) {
    auto canvas = document->beginPage(256.f, 256.f);
    ASSERT_TRUE(canvas != nullptr);
    Paint paint;
    paint.setColor(Color::Black());
    canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
    document->endPage();
  }
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  auto objects = ParsePDFObjects(pdf);
  ASSERT_FALSE(objects.empty());

  const auto* page0 = FindPageObject(objects, 0);
  const auto* page1 = FindPageObject(objects, 1);
  ASSERT_NE(page0, nullptr);
  ASSERT_NE(page1, nullptr);
  EXPECT_NE(page0->number, page1->number);

  EXPECT_EQ(CountOccurrences(pdf, "/ToUnicode"), 1u);
  EXPECT_NE(pdf.find("<00> <0041>"), std::string::npos);
  EXPECT_EQ(pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/IDTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Document"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Part"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /P\n"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Span"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);

  const PDFTestObject* pages[2] = {page0, page1};
  for (int pageIndex = 0; pageIndex < 2; ++pageIndex) {
    auto contentRef = ReadPDFRefAfterKey(pages[pageIndex]->body, "/Contents ");
    const auto* content = FindPDFObjectByNumber(objects, contentRef);
    ASSERT_NE(content, nullptr);
    std::string contentData;
    ASSERT_TRUE(ReadPDFStreamData(*content, &contentData));
    EXPECT_NE(contentData.find("\nf\n"), std::string::npos);
    EXPECT_EQ(CountOccurrences(contentData, "BT\n"), 1u);
    EXPECT_EQ(CountOccurrences(contentData, "> Tj"), 1u);
    EXPECT_EQ(contentData.find("ActualText"), std::string::npos);
    EXPECT_EQ(contentData.find("/MCID"), std::string::npos);
  }
}

TGFX_TEST(PDFExportTest, TextType3StructureTreePreservesMetadataTree) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PDFStructureElementNode metadataRoot;
  metadataRoot.typeString = "Document";
  metadataRoot.nodeId = 7;
  auto child = std::make_unique<PDFStructureElementNode>();
  child->typeString = "P";
  child->nodeId = 11;
  metadataRoot.children.push_back(std::move(child));
  metadataRoot.children.push_back(nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 2, 32.f, 160.f);
  ASSERT_NE(buffer.runText, nullptr);
  *buffer.runText = RunText{"A B", {0, 0}};
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  // Mark the user P node with its actual node ID; the user metadata tree is emitted without
  // automatic Part/P/Span nodes.
  PDFTagTree tagTree;
  tagTree.init(&metadataRoot, PDFMetadata::Outline::None);
  auto mark = tagTree.createMarkIdForNodeId(11, 0, Point{32.f, 160.f});
  ASSERT_TRUE(static_cast<bool>(mark));
  EXPECT_EQ(mark.id(), 0);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  metadata.structureElementTreeRoot = &metadataRoot;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  auto documentImpl = static_cast<PDFDocumentImpl*>(document.get());
  auto treeRef = tagTree.makeStructTreeRoot(documentImpl);
  ASSERT_GT(treeRef.value, 0);
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  auto objects = ParsePDFObjects(pdf);
  ASSERT_FALSE(objects.empty());
  EXPECT_EQ(CountOccurrences(pdf, "/S /Document"), 1u);
  EXPECT_EQ(pdf.find("/S /Part"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "/S /P\n"), 1u);
  EXPECT_EQ(pdf.find("/S /Span"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "/Type /StructElem"), 2u);
  EXPECT_EQ(CountOccurrences(pdf, "ActualText"), 1u);

  const auto* documentRoot = FindPDFObjectContaining(objects, "/S /Document");
  ASSERT_NE(documentRoot, nullptr);
  std::string documentId;
  ASSERT_TRUE(ExtractPDFStringAfterKey(documentRoot->body, "/ID ", &documentId));
  EXPECT_EQ(documentId, "node00000007");

  const PDFTestObject* metadataChild = nullptr;
  for (const auto& object : objects) {
    if (object.body.find("/Type /StructElem") == std::string::npos ||
        object.body.find("/S /P\n") == std::string::npos) {
      continue;
    }
    std::string id;
    if (ExtractPDFStringAfterKey(object.body, "/ID ", &id) && id == "node00000011") {
      metadataChild = &object;
      break;
    }
  }
  ASSERT_NE(metadataChild, nullptr);
  EXPECT_EQ(ReadPDFRefAfterKey(metadataChild->body, "/P "), documentRoot->number);
  EXPECT_NE(metadataChild->body.find("/MCID 0"), std::string::npos);
  EXPECT_NE(metadataChild->body.find("/Type /MCR"), std::string::npos);
  auto rootChildren = ReadPDFRefArray(documentRoot->body);
  ASSERT_EQ(rootChildren.size(), 1u);
  EXPECT_EQ(rootChildren[0], metadataChild->number);

  std::vector<std::string> structIds;
  for (const auto& object : objects) {
    if (object.body.find("/Type /StructElem") == std::string::npos) {
      continue;
    }
    std::string id;
    if (ExtractPDFStringAfterKey(object.body, "/ID ", &id)) {
      structIds.push_back(id);
    }
  }
  ASSERT_EQ(structIds.size(), 2u);
  EXPECT_NE(structIds[0], structIds[1]);

  const auto* page = FindPageObject(objects, 0);
  ASSERT_NE(page, nullptr);
  int pageObjectNumber = -1;
  auto spanRef = FindParentTreeSpanRef(objects, 0, 0, &pageObjectNumber);
  EXPECT_EQ(spanRef, metadataChild->number);
  EXPECT_EQ(pageObjectNumber, page->number);

  auto contentRef = ReadPDFRefAfterKey(page->body, "/Contents ");
  const auto* content = FindPDFObjectByNumber(objects, contentRef);
  ASSERT_NE(content, nullptr);
  std::string contentData;
  ASSERT_TRUE(ReadPDFStreamData(*content, &contentData));
  EXPECT_NE(contentData.find("/Span<</ActualText (A B) >> BDC\n"), std::string::npos);
  EXPECT_EQ(contentData.find("/Span << /MCID"), std::string::npos);
  EXPECT_EQ(contentData.find("/MCID"), std::string::npos);
  EXPECT_NE(pdf.find("2 beginbfchar\n<00> <0042>\n<01> <0041>\nendbfchar"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ActualTextInlineFallback) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 2, 32.f, 160.f);
  ASSERT_NE(buffer.runText, nullptr);
  *buffer.runText = RunText{"A B", {0, 0}};
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  Paint backgroundPaint;
  backgroundPaint.setColor(Color::White());
  canvas->drawRect(Rect::MakeXYWH(0.f, 0.f, 64.f, 64.f), backgroundPaint);
  Paint paint;
  paint.setColor(Color::Black());
  paint.setBlendMode(BlendMode::SrcOut);
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  auto objects = ParsePDFObjects(pdf);
  ASSERT_FALSE(objects.empty());
  const auto* textObject = FindPDFObjectContaining(objects, "/Span<</ActualText (A B) >> BDC");
  ASSERT_NE(textObject, nullptr);
  EXPECT_NE(textObject->body.find("/Subtype /Form"), std::string::npos);
  auto btPosition = textObject->body.find("BT\n");
  auto bdcPosition = textObject->body.find("/Span<</ActualText (A B) >> BDC", btPosition);
  auto emcPosition = textObject->body.find("EMC\n", bdcPosition);
  auto etPosition = textObject->body.find("ET\n", emcPosition);
  ASSERT_NE(btPosition, std::string::npos);
  ASSERT_NE(bdcPosition, std::string::npos);
  ASSERT_NE(emcPosition, std::string::npos);
  ASSERT_NE(etPosition, std::string::npos);
  EXPECT_LT(btPosition, bdcPosition);
  EXPECT_LT(bdcPosition, emcPosition);
  EXPECT_LT(emcPosition, etPosition);
  EXPECT_EQ(CountOccurrences(pdf, "/Span<</ActualText (A B) >> BDC"), 1u);
  EXPECT_EQ(CountOccurrences(pdf, "ActualText"), 1u);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Span"), std::string::npos);
  EXPECT_NE(pdf.find("2 beginbfchar\n<00> <0042>\n<01> <0041>\nendbfchar"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ActualTextWithoutUnicodeMap) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 1, 32.f, 160.f);
  ASSERT_NE(buffer.runText, nullptr);
  *buffer.runText = RunText{"A", {0}};
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  auto textBlob = blobBuilder.build();
  ASSERT_TRUE(textBlob != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(256.f, 256.f);
  ASSERT_TRUE(canvas != nullptr);
  Paint paint;
  paint.setColor(Color::Black());
  canvas->drawTextBlob(textBlob, 0.f, 0.f, paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  auto data = PDFStream->readData();
  ASSERT_TRUE(data != nullptr);
  auto pdf = std::string(reinterpret_cast<const char*>(data->bytes()), data->size());
  auto objects = ParsePDFObjects(pdf);
  ASSERT_FALSE(objects.empty());
  EXPECT_EQ(CountOccurrences(pdf, "\nf\n"), 1u);
  EXPECT_NE(pdf.find("BT\n"), std::string::npos);
  EXPECT_NE(pdf.find("> Tj"), std::string::npos);
  EXPECT_NE(pdf.find("<00> Tj"), std::string::npos);
  EXPECT_EQ(pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_EQ(pdf.find("beginbfchar"), std::string::npos);

  const auto* page = FindPageObject(objects, 0);
  ASSERT_NE(page, nullptr);
  auto contentRef = ReadPDFRefAfterKey(page->body, "/Contents ");
  const auto* content = FindPDFObjectByNumber(objects, contentRef);
  ASSERT_NE(content, nullptr);
  std::string contentData;
  ASSERT_TRUE(ReadPDFStreamData(*content, &contentData));
  EXPECT_NE(contentData.find("/Span<</ActualText (A) >> BDC\n"), std::string::npos);
  EXPECT_EQ(contentData.find("/MCID"), std::string::npos);
  EXPECT_EQ(CountOccurrences(pdf, "ActualText"), 1u);
  EXPECT_EQ(pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Part"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /P\n"), std::string::npos);
  EXPECT_EQ(pdf.find("/S /Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3ClusterPartialMissingTypefaceMapping) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder builder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(builder.addGlyph(glyphPath, 100.f, 0), static_cast<GlyphID>(2));
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 1.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 2, 32.f, 160.f);
  ASSERT_NE(buffer.runText, nullptr);
  *buffer.runText = RunText{"AB", {0, 1}};
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  buffer.glyphs[1] = static_cast<GlyphID>(2);
  auto blob = blobBuilder.build();
  ASSERT_TRUE(blob != nullptr);

  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 2u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0041"));
  EXPECT_EQ(result->mappings.find(FormatPDFCode(result->codes[1], false)), std::string::npos);
  EXPECT_NE(result->contentData.find("\nf\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "/Span<</ActualText"), 1u);
  EXPECT_EQ(CountOccurrences(result->contentData, "EMC\n"), 1u);
  auto btPosition = result->contentData.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);

  size_t span = 0;
  size_t emc = 0;
  std::string spanText;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, 0, &span, &emc, &spanText, &spanCodes));
  EXPECT_LT(btPosition, span);
  EXPECT_EQ(spanText, "B");
  ASSERT_EQ(spanCodes.size(), 1u);
  EXPECT_EQ(spanCodes[0], result->codes[1]);
  EXPECT_EQ(CountOccurrences(result->pdf, "ActualText"), 1u);
  EXPECT_EQ(result->pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/S /Part"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/S /P\n"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/S /Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3RunOnlySourceText) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"A", "B"}, 10.f, {1, 2}, 32.f, 160.f, "XY", {});
  ASSERT_TRUE(blob != nullptr);
  auto result = ParseType3Result(
      RenderClippedBlobToPDF(context, blob, Rect::MakeXYWH(0.f, 0.f, 100.f, 256.f)));
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 2u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0041"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "0042"));
  EXPECT_NE(result->contentData.find("\nf\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->contentData, "/Span<</ActualText"), 1u);
  EXPECT_EQ(CountOccurrences(result->contentData, "EMC\n"), 1u);
  auto btPosition = result->contentData.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);

  size_t span = 0;
  size_t emc = 0;
  std::string spanText;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, 0, &span, &emc, &spanText, &spanCodes));
  EXPECT_LT(btPosition, span);
  EXPECT_EQ(spanText, "XY");
  ASSERT_EQ(spanCodes.size(), 2u);
  EXPECT_EQ(spanCodes[0], result->codes[0]);
  EXPECT_EQ(spanCodes[1], result->codes[1]);
  EXPECT_EQ(result->contentData.find("/Span<</ActualText", emc), std::string::npos);
  auto etPosition = result->contentData.find("ET\n", emc);
  ASSERT_NE(etPosition, std::string::npos);
  EXPECT_LT(emc, etPosition);
  EXPECT_EQ(CountOccurrences(result->pdf, "ActualText"), 1u);
  EXPECT_EQ(result->pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/S /Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3RunOnlyPartialClip) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"A", "B"}, 10.f, {1, 2}, 32.f, 160.f, "XY", {});
  ASSERT_TRUE(blob != nullptr);

  auto partial = ParseType3Result(
      RenderClippedBlobToPDF(context, blob, Rect::MakeXYWH(0.f, 0.f, 36.f, 256.f)));
  ASSERT_NE(partial->content, nullptr);
  // A glyph that intersects the clip without being fully contained stays visible, but run-only
  // source text is not trusted for the clipped run.
  EXPECT_NE(partial->contentData.find("\nf\n"), std::string::npos);
  EXPECT_NE(partial->contentData.find("BT\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(partial->contentData, "> Tj"), 1u);
  ASSERT_EQ(partial->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(partial->mappings, partial->codes[0], false, "0041"));
  EXPECT_EQ(partial->mappings.find("0042"), std::string::npos);
  EXPECT_EQ(partial->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(partial->contentData.find("XY"), std::string::npos);
  EXPECT_EQ(partial->pdf.find("/Span"), std::string::npos);
  EXPECT_EQ(partial->pdf.find("/StructTreeRoot"), std::string::npos);

  auto clipped = ParseType3Result(
      RenderClippedBlobToPDF(context, blob, Rect::MakeXYWH(0.f, 0.f, 20.f, 256.f)));
  // The fully clipped page may omit its content stream; assert no text operators when present.
  if (clipped->content != nullptr) {
    EXPECT_EQ(clipped->contentData.find("BT\n"), std::string::npos);
    EXPECT_EQ(CountOccurrences(clipped->contentData, "> Tj"), 0u);
  }
  EXPECT_TRUE(clipped->codes.empty());
  EXPECT_TRUE(clipped->mappings.empty());
  EXPECT_EQ(clipped->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/Span"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/Subtype /Type3"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/StructTreeRoot"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3RunOnlyOffPageClip) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"A", "B"}, 10.f, {1, 2}, 268.f, 160.f, "XY", {});
  ASSERT_TRUE(blob != nullptr);

  auto clipped = ParseType3Result(
      RenderClippedBlobToPDF(context, blob, Rect::MakeXYWH(260.f, 128.f, 64.f, 64.f)));
  // The clip lies outside the page and still intersects the run, but no glyph is visible within
  // the page bounds.
  if (clipped->content != nullptr) {
    EXPECT_EQ(clipped->contentData.find("BT\n"), std::string::npos);
    EXPECT_EQ(CountOccurrences(clipped->contentData, "> Tj"), 0u);
  }
  EXPECT_TRUE(clipped->codes.empty());
  EXPECT_TRUE(clipped->mappings.empty());
  EXPECT_EQ(clipped->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/Span"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/Subtype /Type3"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/ToUnicode"), std::string::npos);
  EXPECT_EQ(clipped->pdf.find("/StructTreeRoot"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3RunOnlyClippedStroke) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto blob = MakeClusterBlob({"A"}, 20.f, {1}, 64.f, 160.f, "X", {});
  ASSERT_TRUE(blob != nullptr);

  auto interiorClip = ParseType3Result(RenderClippedBlobToPDF(
      context, blob, Rect::MakeXYWH(0.f, 112.f, 66.f, 96.f), PaintStyle::Stroke, 8.f));
  ASSERT_NE(interiorClip->content, nullptr);
  // The integer clip edge cuts through the glyph fill bounds while the thick stroke extends past
  // the clip; only the typeface mapping may reach the text layer.
  EXPECT_NE(interiorClip->contentData.find("\nf\n"), std::string::npos);
  EXPECT_NE(interiorClip->contentData.find("BT\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(interiorClip->contentData, "> Tj"), 1u);
  ASSERT_EQ(interiorClip->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(interiorClip->mappings, interiorClip->codes[0], false, "0041"));
  EXPECT_EQ(interiorClip->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(interiorClip->contentData.find("(X)"), std::string::npos);
  EXPECT_EQ(interiorClip->pdf.find("/Span"), std::string::npos);
  EXPECT_EQ(interiorClip->pdf.find("/StructTreeRoot"), std::string::npos);

  auto boundaryClip = ParseType3Result(RenderClippedBlobToPDF(
      context, blob, Rect::MakeXYWH(0.f, 112.f, 84.f, 96.f), PaintStyle::Stroke, 8.f));
  ASSERT_NE(boundaryClip->content, nullptr);
  // The clip includes the fill bounds but cuts the thick stroke; run-only source text must not
  // override the static glyph mapping.
  EXPECT_NE(boundaryClip->contentData.find("\nf\n"), std::string::npos);
  EXPECT_NE(boundaryClip->contentData.find("BT\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(boundaryClip->contentData, "> Tj"), 1u);
  ASSERT_EQ(boundaryClip->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(boundaryClip->mappings, boundaryClip->codes[0], false, "0041"));
  EXPECT_EQ(boundaryClip->pdf.find("ActualText"), std::string::npos);
  EXPECT_EQ(boundaryClip->contentData.find("(X)"), std::string::npos);
  EXPECT_EQ(boundaryClip->pdf.find("/Span"), std::string::npos);
  EXPECT_EQ(boundaryClip->pdf.find("/StructTreeRoot"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextType3MixedRunTextSources) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(1));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(2));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'C'), static_cast<GlyphID>(3));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'D'), static_cast<GlyphID>(4));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'Z'), static_cast<GlyphID>(5));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 10.f);
  TextBlobBuilder builder;
  const auto& runOnlyBuffer = builder.allocRun(font, 2, 32.f, 40.f);
  ASSERT_NE(runOnlyBuffer.runText, nullptr);
  *runOnlyBuffer.runText = RunText{"XY", {}};
  runOnlyBuffer.glyphs[0] = static_cast<GlyphID>(1);
  runOnlyBuffer.glyphs[1] = static_cast<GlyphID>(2);

  const auto& clusterBuffer = builder.allocRun(font, 2, 32.f, 80.f);
  ASSERT_NE(clusterBuffer.runText, nullptr);
  *clusterBuffer.runText = RunText{"CE", {0, 1}};
  clusterBuffer.glyphs[0] = static_cast<GlyphID>(3);
  clusterBuffer.glyphs[1] = static_cast<GlyphID>(4);

  const auto& mappedBuffer = builder.allocRun(font, 1, 32.f, 120.f);
  mappedBuffer.glyphs[0] = static_cast<GlyphID>(5);

  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);
  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  EXPECT_EQ(CountOccurrences(result->contentData, "\nf\n"), 3u);
  EXPECT_EQ(CountOccurrences(result->contentData, "/Span<</ActualText"), 2u);
  EXPECT_EQ(CountOccurrences(result->contentData, "EMC\n"), 2u);
  ASSERT_EQ(result->codes.size(), 5u);
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "0041"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "0042"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[2], false, "0043"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[3], false, "0044"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[4], false, "005A"));

  size_t span = 0;
  size_t emc = 0;
  std::string spanText;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, 0, &span, &emc, &spanText, &spanCodes));
  EXPECT_EQ(spanText, "XY");
  ASSERT_EQ(spanCodes.size(), 2u);
  EXPECT_EQ(spanCodes[0], result->codes[0]);
  EXPECT_EQ(spanCodes[1], result->codes[1]);
  ASSERT_TRUE(
      ReadInlineActualTextSpan(result->contentData, emc, &span, &emc, &spanText, &spanCodes));
  EXPECT_EQ(spanText, "E");
  ASSERT_EQ(spanCodes.size(), 1u);
  EXPECT_EQ(spanCodes[0], result->codes[3]);
  EXPECT_EQ(result->contentData.find("/Span<</ActualText", emc), std::string::npos);
  EXPECT_EQ(CountOccurrences(result->pdf, "/Subtype /Type3"), 1u);
  EXPECT_EQ(CountOccurrences(result->pdf, "/ToUnicode"), 1u);
  EXPECT_EQ(CountOccurrences(result->pdf, "ActualText"), 2u);
  EXPECT_EQ(result->pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/S /Span"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextBlobRunTextAndMerge) {
  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 16.f);
  TextBlobBuilder builder;
  const auto& firstBuffer = builder.allocRunPosH(font, 1, 0.f);
  firstBuffer.glyphs[0] = static_cast<GlyphID>(1);
  firstBuffer.positions[0] = 0.f;
  const auto& secondBuffer = builder.allocRunPosH(font, 1, 0.f);
  secondBuffer.glyphs[0] = static_cast<GlyphID>(1);
  secondBuffer.positions[0] = 10.f;
  const auto& thirdBuffer = builder.allocRunPosH(font, 1, 20.f);
  thirdBuffer.glyphs[0] = static_cast<GlyphID>(1);
  thirdBuffer.positions[0] = 0.f;
  const auto& emptyBuffer = builder.allocRun(font, 0, 0.f, 0.f);
  EXPECT_EQ(emptyBuffer.glyphs, nullptr);
  EXPECT_EQ(emptyBuffer.positions, nullptr);
  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);

  size_t runIndex = 0;
  std::vector<size_t> runGlyphCounts;
  for (auto run : *blob) {
    EXPECT_EQ(run.runText, nullptr);
    ASSERT_NE(run.positions, nullptr);
    if (runIndex == 0) {
      ASSERT_EQ(run.glyphCount, 2u);
      EXPECT_FLOAT_EQ(run.positions[0], 0.f);
      EXPECT_FLOAT_EQ(run.positions[1], 10.f);
    } else {
      ASSERT_EQ(runIndex, 1u);
      ASSERT_EQ(run.glyphCount, 1u);
      EXPECT_FLOAT_EQ(run.offsetY, 20.f);
      EXPECT_FLOAT_EQ(run.positions[0], 0.f);
    }
    runGlyphCounts.push_back(run.glyphCount);
    ++runIndex;
  }
  ASSERT_EQ(runGlyphCounts.size(), 2u);
  EXPECT_EQ(runGlyphCounts[0], 2u);
  EXPECT_EQ(runGlyphCounts[1], 1u);

  auto iterator = blob->begin();
  auto copy = iterator;
  ASSERT_TRUE(iterator != blob->end());
  EXPECT_EQ((*copy).glyphCount, 2u);
  ++iterator;
  ASSERT_TRUE(iterator != blob->end());
  EXPECT_EQ((*iterator).glyphCount, 1u);
  EXPECT_EQ((*copy).glyphCount, 2u);
}

TGFX_TEST(PDFExportTest, TextBlobBuilderDiscardsInvalidMetadata) {
  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 16.f);

  struct InvalidCase {
    std::string_view text;
    std::vector<uint32_t> offsets;
    size_t count;
  };
  // Run text must be valid UTF-8; non-empty offsets must match glyphs, stay within the text,
  // start at zero, align to code point boundaries, and keep equal offsets in one contiguous group.
  std::vector<InvalidCase> cases;
  cases.push_back({"", {0, 1}, 2});
  cases.push_back({"AB", {0}, 2});
  cases.push_back({"AB", {0, 2}, 2});
  cases.push_back({"\xE4\xB8", {}, 2});
  cases.push_back({"\xE4\xB8", {0, 1}, 2});
  cases.push_back({"中A", {0, 1}, 2});
  cases.push_back({"ABC", {0, 1, 0}, 3});
  cases.push_back({"ABC", {0, 2, 0}, 3});
  cases.push_back({"ABC", {1, 2, 1}, 3});
  for (const auto& item : cases) {
    TextBlobBuilder builder;
    const auto& buffer = builder.allocRunPosH(font, item.count, 0.f);
    ASSERT_NE(buffer.runText, nullptr);
    *buffer.runText = RunText{std::string(item.text), item.offsets};
    ASSERT_NE(buffer.glyphs, nullptr);
    ASSERT_NE(buffer.positions, nullptr);
    std::fill(buffer.glyphs, buffer.glyphs + item.count, static_cast<GlyphID>(1));
    std::fill(buffer.positions, buffer.positions + item.count, 0.f);
    auto blob = builder.build();
    ASSERT_TRUE(blob != nullptr);
    size_t runCount = 0;
    for (auto run : *blob) {
      ASSERT_EQ(run.glyphCount, item.count);
      ASSERT_NE(run.glyphs, nullptr);
      EXPECT_EQ(run.glyphs[0], static_cast<GlyphID>(1));
      EXPECT_EQ(run.glyphs[run.glyphCount - 1], static_cast<GlyphID>(1));
      EXPECT_EQ(run.runText, nullptr);
      ++runCount;
    }
    EXPECT_EQ(runCount, 1u);
  }

  TextBlobBuilder runOnlyBuilder;
  const auto& runOnlyBuffer = runOnlyBuilder.allocRunPosH(font, 2, 0.f);
  ASSERT_NE(runOnlyBuffer.runText, nullptr);
  *runOnlyBuffer.runText = RunText{"AB", {}};
  std::fill(runOnlyBuffer.glyphs, runOnlyBuffer.glyphs + 2, static_cast<GlyphID>(1));
  std::fill(runOnlyBuffer.positions, runOnlyBuffer.positions + 2, 0.f);
  auto runOnlyBlob = runOnlyBuilder.build();
  ASSERT_TRUE(runOnlyBlob != nullptr);
  size_t runOnlyCount = 0;
  for (auto run : *runOnlyBlob) {
    ASSERT_EQ(run.glyphCount, 2u);
    ASSERT_NE(run.runText, nullptr);
    EXPECT_EQ(run.runText->text, "AB");
    EXPECT_TRUE(run.runText->clusters.empty());
    ++runOnlyCount;
  }
  EXPECT_EQ(runOnlyCount, 1u);
}

TGFX_TEST(PDFExportTest, TextBlobBuilderNonMonotonicMetadata) {
  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 16.f);

  struct RunCase {
    std::vector<uint32_t> offsets;
    bool valid;
  };
  std::vector<RunCase> cases;
  cases.push_back({{0, 2, 1}, true});
  cases.push_back({{0, 1, 2}, true});
  cases.push_back({{2, 2, 0}, true});
  cases.push_back({{1, 0, 0}, true});
  cases.push_back({{0, 1, 0}, false});
  cases.push_back({{1, 2, 1}, false});
  cases.push_back({{0, 2, 0}, false});

  TextBlobBuilder builder;
  for (size_t index = 0; index < cases.size(); ++index) {
    const auto& buffer = builder.allocRun(font, 3, 0.f, static_cast<float>(index * 20));
    ASSERT_NE(buffer.runText, nullptr);
    *buffer.runText = RunText{"ABC", cases[index].offsets};
    std::fill(buffer.glyphs, buffer.glyphs + 3, static_cast<GlyphID>(1));
  }
  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);
  size_t runIndex = 0;
  for (auto run : *blob) {
    ASSERT_LT(runIndex, cases.size());
    ASSERT_EQ(run.glyphCount, 3u);
    if (cases[runIndex].valid) {
      ASSERT_NE(run.runText, nullptr);
      EXPECT_EQ(run.runText->text, "ABC");
      EXPECT_EQ(run.runText->clusters, cases[runIndex].offsets);
    } else {
      EXPECT_EQ(run.runText, nullptr);
    }
    ++runIndex;
  }
  EXPECT_EQ(runIndex, cases.size());
}

TGFX_TEST(PDFExportTest, TextBlobBuilderMetadataPreventsMerge) {
  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 16.f);
  TextBlobBuilder builder;

  const auto& first = builder.allocRunPosH(font, 2, 0.f);
  ASSERT_NE(first.runText, nullptr);
  *first.runText = RunText{"AB", {0, 1}};
  std::fill(first.glyphs, first.glyphs + 2, static_cast<GlyphID>(1));
  std::fill(first.positions, first.positions + 2, 0.f);
  const auto& second = builder.allocRunPosH(font, 2, 0.f);
  ASSERT_NE(second.runText, nullptr);
  *second.runText = RunText{"CD", {0, 1}};
  std::fill(second.glyphs, second.glyphs + 2, static_cast<GlyphID>(1));
  std::fill(second.positions, second.positions + 2, 10.f);
  const auto& third = builder.allocRunPosH(font, 1, 0.f);
  third.glyphs[0] = static_cast<GlyphID>(1);
  third.positions[0] = 20.f;
  const auto& fourth = builder.allocRunPosH(font, 1, 0.f);
  fourth.glyphs[0] = static_cast<GlyphID>(1);
  fourth.positions[0] = 30.f;

  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);
  size_t runCount = 0;
  for (auto run : *blob) {
    if (runCount < 2) {
      ASSERT_EQ(run.glyphCount, 2u);
      ASSERT_NE(run.runText, nullptr);
      EXPECT_EQ(run.runText->text, runCount == 0 ? "AB" : "CD");
      ASSERT_EQ(run.runText->clusters.size(), 2u);
      EXPECT_EQ(run.runText->clusters[0], 0u);
      EXPECT_EQ(run.runText->clusters[1], 1u);
    } else {
      ASSERT_EQ(runCount, 2u);
      ASSERT_EQ(run.glyphCount, 2u);
      ASSERT_NE(run.positions, nullptr);
      EXPECT_FLOAT_EQ(run.positions[0], 20.f);
      EXPECT_FLOAT_EQ(run.positions[1], 30.f);
      EXPECT_EQ(run.runText, nullptr);
    }
    ++runCount;
  }
  EXPECT_EQ(runCount, 3u);
}

TGFX_TEST(PDFExportTest, TextBlobBuilderReuseClearsMetadata) {
  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 16.f);
  TextBlobBuilder builder;

  std::string sourceText = "AB";
  std::vector<uint32_t> sourceOffsets = {0, 1};
  const auto& first = builder.allocRun(font, 2, 0.f, 0.f);
  ASSERT_NE(first.runText, nullptr);
  *first.runText = RunText{sourceText, sourceOffsets};
  std::fill(first.glyphs, first.glyphs + 2, static_cast<GlyphID>(1));
  sourceText.assign("ZZ");
  sourceOffsets.assign(1, 9);
  auto firstBlob = builder.build();
  ASSERT_TRUE(firstBlob != nullptr);

  const auto& second = builder.allocRun(font, 2, 0.f, 0.f);
  std::fill(second.glyphs, second.glyphs + 2, static_cast<GlyphID>(1));
  auto secondBlob = builder.build();
  ASSERT_TRUE(secondBlob != nullptr);

  size_t firstRunCount = 0;
  for (auto run : *firstBlob) {
    ASSERT_EQ(run.glyphCount, 2u);
    ASSERT_NE(run.runText, nullptr);
    EXPECT_EQ(run.runText->text, "AB");
    ASSERT_EQ(run.runText->clusters.size(), 2u);
    EXPECT_EQ(run.runText->clusters[0], 0u);
    EXPECT_EQ(run.runText->clusters[1], 1u);
    ++firstRunCount;
  }
  EXPECT_EQ(firstRunCount, 1u);

  size_t secondRunCount = 0;
  for (auto run : *secondBlob) {
    EXPECT_EQ(run.glyphCount, 2u);
    EXPECT_EQ(run.runText, nullptr);
    ++secondRunCount;
  }
  EXPECT_EQ(secondRunCount, 1u);
}

TGFX_TEST(PDFExportTest, TextType3DefaultAndStrokeStaySelectable) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto typeface = MakeSingleGlyphPathTypeface('A');
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 1.f);
  TextBlobBuilder builder;
  const auto& buffer = builder.allocRun(font, 1, 32.f, 160.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);

  auto fill = ParseType3Result(RenderBlobToPDF(context, blob));
  ASSERT_NE(fill->content, nullptr);
  EXPECT_EQ(CountOccurrences(fill->contentData, "\nf\n"), 1u);
  EXPECT_NE(fill->contentData.find("BT\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(fill->contentData, "> Tj"), 1u);
  ASSERT_EQ(fill->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(fill->mappings, fill->codes[0], false, "0041"));
  EXPECT_EQ(fill->pdf.find("ActualText"), std::string::npos);

  auto stroke = ParseType3Result(RenderBlobToPDF(context, blob, PaintStyle::Stroke));
  ASSERT_NE(stroke->content, nullptr);
  EXPECT_EQ(CountOccurrences(stroke->contentData, "\nf\n"), 1u);
  EXPECT_NE(stroke->contentData.find("BT\n"), std::string::npos);
  EXPECT_EQ(CountOccurrences(stroke->contentData, "> Tj"), 1u);
  ASSERT_EQ(stroke->codes.size(), 1u);
  EXPECT_TRUE(CMapHasEntry(stroke->mappings, stroke->codes[0], false, "0041"));
  EXPECT_EQ(CountOccurrences(stroke->pdf, "/Subtype /Type3"), 1u);
  EXPECT_EQ(stroke->pdf.find("ActualText"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextBlobMakeFromRunText) {
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  ASSERT_TRUE(typeface != nullptr);

  const std::string text = "TGFX 腾讯";
  Font font(typeface, 24.f);
  auto blob = TextBlob::MakeFrom(text, font);
  ASSERT_TRUE(blob != nullptr);

  const std::vector<uint32_t> expectedOffsets = {0, 1, 2, 3, 4, 5, 8};
  size_t runCount = 0;
  for (auto run : *blob) {
    EXPECT_GT(run.glyphCount, 0u);
    ASSERT_NE(run.runText, nullptr);
    EXPECT_EQ(run.runText->text, text);
    ASSERT_EQ(run.runText->clusters.size(), expectedOffsets.size());
    ASSERT_EQ(run.glyphCount, expectedOffsets.size());
    EXPECT_EQ(run.glyphs[0], font.getGlyphID('T'));
    EXPECT_EQ(run.glyphs[4], font.getGlyphID(' '));
    EXPECT_EQ(run.glyphs[5], font.getGlyphID(0x817E));
    EXPECT_EQ(run.glyphs[6], font.getGlyphID(0x8BAF));
    for (size_t index = 0; index < expectedOffsets.size(); ++index) {
      EXPECT_NE(run.glyphs[index], static_cast<GlyphID>(0));
      EXPECT_EQ(run.runText->clusters[index], expectedOffsets[index]);
    }
    EXPECT_EQ(std::string(run.runText->text.substr(run.runText->clusters[5])), "腾讯");
    EXPECT_EQ(std::string(run.runText->text.substr(run.runText->clusters[6])), "讯");
    ++runCount;
  }
  EXPECT_EQ(runCount, 1u);
}

TGFX_TEST(PDFExportTest, TextBlobMakeFromMissingGlyph) {
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 24.f);
  constexpr Unichar kMissing = 0x1F600;
  const auto glyphA = font.getGlyphID('A');
  const auto glyphB = font.getGlyphID('B');
  ASSERT_EQ(font.getGlyphID(kMissing), static_cast<GlyphID>(0));
  ASSERT_GT(glyphA, 0);
  ASSERT_GT(glyphB, 0);
  const float halfAdvance = font.getSize() / 2.0f;

  // Leading and intermediate unmapped code points add half an em but keep byte offsets.
  const std::string text = "😀A😀B";
  auto blob = TextBlob::MakeFrom(text, font);
  ASSERT_TRUE(blob != nullptr);
  EXPECT_EQ(TextBlob::MakeFrom("😀", font), nullptr);

  size_t runCount = 0;
  for (auto run : *blob) {
    EXPECT_EQ(run.glyphCount, 2u);
    ASSERT_NE(run.runText, nullptr);
    EXPECT_EQ(run.runText->text, text);
    ASSERT_EQ(run.runText->clusters.size(), 2u);
    EXPECT_EQ(run.glyphs[0], glyphA);
    EXPECT_EQ(run.glyphs[1], glyphB);
    EXPECT_EQ(run.runText->clusters[0], 0u);
    EXPECT_EQ(run.runText->clusters[1], 9u);
    EXPECT_EQ(run.runText->text[run.runText->clusters[1]], 'B');
    EXPECT_TRUE(run.positioning == GlyphPositioning::Horizontal);
    ASSERT_NE(run.positions, nullptr);
    EXPECT_FLOAT_EQ(run.positions[0], halfAdvance);
    EXPECT_FLOAT_EQ(run.positions[1], halfAdvance + font.getAdvance(glyphA) + halfAdvance);
    ++runCount;
  }
  EXPECT_EQ(runCount, 1u);
}

TGFX_TEST(PDFExportTest, CoreGlyphClusterIteratorHebrewRtl) {
  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 1.f);

  const std::string hebrew = u8"\u05E9\u05B8\u05C1\u05DC\u05D5\u05B9\u05DD";
  const std::vector<uint32_t> offsets = {12, 8, 8, 6, 0, 0, 0};
  TextBlobBuilder builder;
  const auto& buffer = builder.allocRun(font, offsets.size(), 0.f, 0.f);
  ASSERT_NE(buffer.runText, nullptr);
  *buffer.runText = RunText{hebrew, offsets};
  for (size_t index = 0; index < offsets.size(); ++index) {
    buffer.glyphs[index] = static_cast<GlyphID>(1);
  }
  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);
  auto iterator = blob->begin();
  ASSERT_TRUE(iterator != blob->end());
  const auto& run = *iterator;
  ASSERT_NE(run.runText, nullptr);
  ASSERT_EQ(run.runText->clusters.size(), offsets.size());

  GlyphClusterIterator clusterIterator(run);
  struct ExpectedCluster {
    size_t begin;
    size_t end;
    size_t textBegin;
    size_t textLength;
  };
  const ExpectedCluster expected[] = {
      {0, 1, 12, 2},
      {1, 3, 8, 4},
      {3, 4, 6, 2},
      {4, 7, 0, 6},
  };
  GlyphCluster cluster;
  for (const auto& item : expected) {
    ASSERT_TRUE(clusterIterator.next(&cluster));
    EXPECT_EQ(cluster.begin, item.begin);
    EXPECT_EQ(cluster.end, item.end);
    EXPECT_EQ(std::string(cluster.text), hebrew.substr(item.textBegin, item.textLength));
  }
  EXPECT_FALSE(clusterIterator.next(&cluster));
}

TGFX_TEST(PDFExportTest, CoreGlyphClusterIteratorSourceOrder) {
  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 1.f);
  const std::string hebrew = u8"\u05D0\u05D1";

  TextBlobBuilder builder;
  const auto& nonMonotonic = builder.allocRun(font, 3, 0.f, 0.f);
  ASSERT_NE(nonMonotonic.runText, nullptr);
  *nonMonotonic.runText = RunText{"ABC", {2, 0, 1}};
  std::fill(nonMonotonic.glyphs, nonMonotonic.glyphs + 3, static_cast<GlyphID>(1));
  const auto& reversed = builder.allocRun(font, 2, 0.f, 10.f);
  ASSERT_NE(reversed.runText, nullptr);
  *reversed.runText = RunText{"AB", {1, 0}};
  std::fill(reversed.glyphs, reversed.glyphs + 2, static_cast<GlyphID>(1));
  const auto& defaultRtl = builder.allocRun(font, 2, 0.f, 20.f);
  ASSERT_NE(defaultRtl.runText, nullptr);
  *defaultRtl.runText = RunText{hebrew, {2, 0}};
  std::fill(defaultRtl.glyphs, defaultRtl.glyphs + 2, static_cast<GlyphID>(1));
  const auto& groupedRtl = builder.allocRun(font, 3, 0.f, 30.f);
  ASSERT_NE(groupedRtl.runText, nullptr);
  *groupedRtl.runText = RunText{"ABC", {1, 0, 0}};
  std::fill(groupedRtl.glyphs, groupedRtl.glyphs + 3, static_cast<GlyphID>(1));
  const auto& groupedSource = builder.allocRun(font, 4, 0.f, 40.f);
  ASSERT_NE(groupedSource.runText, nullptr);
  *groupedSource.runText = RunText{"ABC", {2, 0, 0, 1}};
  std::fill(groupedSource.glyphs, groupedSource.glyphs + 4, static_cast<GlyphID>(1));
  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);

  auto iterator = blob->begin();
  ASSERT_TRUE(iterator != blob->end());
  const auto& nonMonotonicRun = *iterator;
  ASSERT_NE(nonMonotonicRun.runText, nullptr);
  GlyphClusterIterator nonMonotonicClusters(nonMonotonicRun);
  GlyphCluster cluster = {};
  ASSERT_TRUE(nonMonotonicClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 1u);
  EXPECT_EQ(cluster.end, 2u);
  EXPECT_EQ(std::string(cluster.text), "A");
  ASSERT_TRUE(nonMonotonicClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 2u);
  EXPECT_EQ(cluster.end, 3u);
  EXPECT_EQ(std::string(cluster.text), "B");
  ASSERT_TRUE(nonMonotonicClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 0u);
  EXPECT_EQ(cluster.end, 1u);
  EXPECT_EQ(std::string(cluster.text), "C");
  EXPECT_FALSE(nonMonotonicClusters.next(&cluster));

  ++iterator;
  ASSERT_TRUE(iterator != blob->end());
  const auto& reversedRun = *iterator;
  ASSERT_NE(reversedRun.runText, nullptr);
  GlyphClusterIterator reversedClusters(reversedRun);
  ASSERT_TRUE(reversedClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 0u);
  EXPECT_EQ(cluster.end, 1u);
  EXPECT_EQ(std::string(cluster.text), "B");
  ASSERT_TRUE(reversedClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 1u);
  EXPECT_EQ(cluster.end, 2u);
  EXPECT_EQ(std::string(cluster.text), "A");
  EXPECT_FALSE(reversedClusters.next(&cluster));

  ++iterator;
  ASSERT_TRUE(iterator != blob->end());
  const auto& defaultRtlRun = *iterator;
  ASSERT_NE(defaultRtlRun.runText, nullptr);
  GlyphClusterIterator defaultRtlClusters(defaultRtlRun);
  ASSERT_TRUE(defaultRtlClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 0u);
  EXPECT_EQ(cluster.end, 1u);
  EXPECT_EQ(std::string(cluster.text), u8"\u05D1");
  ASSERT_TRUE(defaultRtlClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 1u);
  EXPECT_EQ(cluster.end, 2u);
  EXPECT_EQ(std::string(cluster.text), u8"\u05D0");
  EXPECT_FALSE(defaultRtlClusters.next(&cluster));

  ++iterator;
  ASSERT_TRUE(iterator != blob->end());
  const auto& groupedRun = *iterator;
  ASSERT_NE(groupedRun.runText, nullptr);
  GlyphClusterIterator groupedClusters(groupedRun);
  ASSERT_TRUE(groupedClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 0u);
  EXPECT_EQ(cluster.end, 1u);
  EXPECT_EQ(std::string(cluster.text), "BC");
  ASSERT_TRUE(groupedClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 1u);
  EXPECT_EQ(cluster.end, 3u);
  EXPECT_EQ(std::string(cluster.text), "A");
  EXPECT_FALSE(groupedClusters.next(&cluster));

  ++iterator;
  ASSERT_TRUE(iterator != blob->end());
  const auto& groupedSourceRun = *iterator;
  ASSERT_NE(groupedSourceRun.runText, nullptr);
  GlyphClusterIterator groupedSourceClusters(groupedSourceRun);
  ASSERT_TRUE(groupedSourceClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 1u);
  EXPECT_EQ(cluster.end, 3u);
  EXPECT_EQ(std::string(cluster.text), "A");
  ASSERT_TRUE(groupedSourceClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 3u);
  EXPECT_EQ(cluster.end, 4u);
  EXPECT_EQ(std::string(cluster.text), "B");
  ASSERT_TRUE(groupedSourceClusters.next(&cluster));
  EXPECT_EQ(cluster.begin, 0u);
  EXPECT_EQ(cluster.end, 1u);
  EXPECT_EQ(std::string(cluster.text), "C");
  EXPECT_FALSE(groupedSourceClusters.next(&cluster));
}

TGFX_TEST(PDFExportTest, TextType3HebrewRtlMixedWithLatin) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  PathTypefaceBuilder typefaceBuilder(100);
  Path glyphPath = {};
  glyphPath.addRect(Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, u8"\u05DD"), static_cast<GlyphID>(1));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, u8"\u05D5"), static_cast<GlyphID>(2));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, u8"\u05B9"), static_cast<GlyphID>(3));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, u8"\u05DC"), static_cast<GlyphID>(4));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, u8"\u05E9"), static_cast<GlyphID>(5));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, u8"\u05B8"), static_cast<GlyphID>(6));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, u8"\u05C1"), static_cast<GlyphID>(7));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'A'), static_cast<GlyphID>(8));
  ASSERT_EQ(typefaceBuilder.addGlyph(glyphPath, 100.f, 'B'), static_cast<GlyphID>(9));
  auto typeface = typefaceBuilder.detach();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 1.f);
  const std::string hebrew = u8"\u05E9\u05B8\u05C1\u05DC\u05D5\u05B9\u05DD";
  TextBlobBuilder builder;
  const auto& rtlBuffer = builder.allocRun(font, 7, 32.f, 160.f);
  ASSERT_NE(rtlBuffer.runText, nullptr);
  *rtlBuffer.runText = RunText{hebrew, {12, 8, 8, 6, 0, 0, 0}};
  rtlBuffer.glyphs[0] = static_cast<GlyphID>(1);
  rtlBuffer.glyphs[1] = static_cast<GlyphID>(2);
  rtlBuffer.glyphs[2] = static_cast<GlyphID>(3);
  rtlBuffer.glyphs[3] = static_cast<GlyphID>(4);
  rtlBuffer.glyphs[4] = static_cast<GlyphID>(5);
  rtlBuffer.glyphs[5] = static_cast<GlyphID>(7);
  rtlBuffer.glyphs[6] = static_cast<GlyphID>(6);
  const auto& latinBuffer = builder.allocRun(font, 2, 32.f, 80.f);
  latinBuffer.glyphs[0] = static_cast<GlyphID>(8);
  latinBuffer.glyphs[1] = static_cast<GlyphID>(9);
  auto blob = builder.build();
  ASSERT_TRUE(blob != nullptr);

  auto result = RenderType3Result(context, blob);
  ASSERT_NE(result->content, nullptr);
  ASSERT_EQ(result->codes.size(), 9u);
  // Glyphs are emitted in the runs' geometric order; ToUnicode entries are checked per emitted
  // code in that order rather than as logical reading-order text.
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[0], false, "05DD"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[1], false, "05D5"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[2], false, "05B9"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[3], false, "05DC"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[4], false, "05E9"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[5], false, "05C1"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[6], false, "05B8"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[7], false, "0041"));
  EXPECT_TRUE(CMapHasEntry(result->mappings, result->codes[8], false, "0042"));
  // The shin cluster's per-glyph mappings differ from its logical UTF-8 text and get inline
  // ActualText; the Latin run has no source text and relies only on ToUnicode.
  EXPECT_EQ(CountOccurrences(result->contentData, "/Span<</ActualText"), 1u);
  EXPECT_EQ(CountOccurrences(result->contentData, "EMC\n"), 1u);
  auto btPosition = result->contentData.find("BT\n");
  ASSERT_NE(btPosition, std::string::npos);

  size_t span = 0;
  size_t emc = 0;
  std::string spanText;
  std::vector<uint16_t> spanCodes;
  ASSERT_TRUE(ReadInlineActualTextSpan(result->contentData, 0, &span, &emc, &spanText, &spanCodes));
  EXPECT_LT(btPosition, span);
  EXPECT_EQ(spanText, u8"\u05E9\u05B8\u05C1");
  ASSERT_EQ(spanCodes.size(), 3u);
  EXPECT_EQ(spanCodes[0], result->codes[4]);
  EXPECT_EQ(spanCodes[1], result->codes[5]);
  EXPECT_EQ(spanCodes[2], result->codes[6]);
  EXPECT_EQ(result->contentData.find("/Span<</ActualText", emc), std::string::npos);
  auto etPosition = result->contentData.find("ET\n", emc);
  ASSERT_NE(etPosition, std::string::npos);
  EXPECT_LT(emc, etPosition);
  EXPECT_EQ(result->contentData.find("ActualText", etPosition), std::string::npos);
  std::vector<uint16_t> latinCodes;
  ASSERT_TRUE(ReadTjGlyphCodes(result->contentData.substr(etPosition), 1, &latinCodes));
  ASSERT_EQ(latinCodes.size(), 2u);
  EXPECT_EQ(latinCodes[0], result->codes[7]);
  EXPECT_EQ(latinCodes[1], result->codes[8]);
  EXPECT_EQ(CountOccurrences(result->pdf, "ActualText"), 1u);
  EXPECT_EQ(CountOccurrences(result->pdf, "/Subtype /Type3"), 1u);
  EXPECT_EQ(CountOccurrences(result->pdf, "/ToUnicode"), 1u);
  EXPECT_EQ(result->pdf.find("/StructTreeRoot"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MarkInfo"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/ParentTree"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/MCID"), std::string::npos);
  EXPECT_EQ(result->pdf.find("/S /Span"), std::string::npos);
  const std::string expectedStreamText =
      std::string(u8"\u05DD\u05D5\u05B9\u05DC") + u8"\u05E9\u05B8\u05C1" + "AB";
  std::string streamText;
  ASSERT_TRUE(ReadStreamOrderText(*result, &streamText));
  EXPECT_EQ(streamText, expectedStreamText);
  EXPECT_EQ(result->contentData.find("/ReversedChars"), std::string::npos);
}

TGFX_TEST(PDFExportTest, TextSetTextBlobNull) {
  auto typeface = MakeSingleGlyphPathTypeface();
  ASSERT_TRUE(typeface != nullptr);

  Font font(typeface, 16.f);
  TextBlobBuilder blobBuilder;
  const auto& buffer = blobBuilder.allocRun(font, 1, 0.f, 0.f);
  buffer.glyphs[0] = static_cast<GlyphID>(1);
  auto blob = blobBuilder.build();
  ASSERT_TRUE(blob != nullptr);

  auto text = Text::Make(blob, {Point{1.f, 2.f}});
  ASSERT_TRUE(text != nullptr);
  ASSERT_EQ(text->textBlob(), blob);
  ASSERT_EQ(text->anchors().size(), static_cast<size_t>(1));

  text->setTextBlob(nullptr);
  EXPECT_EQ(text->textBlob(), nullptr);
  EXPECT_TRUE(text->anchors().empty());

  const auto& replacementBuffer = blobBuilder.allocRun(font, 1, 10.f, 20.f);
  replacementBuffer.glyphs[0] = static_cast<GlyphID>(1);
  auto replacement = blobBuilder.build();
  ASSERT_TRUE(replacement != nullptr);
  text->setTextBlob(replacement, {Point{3.f, 4.f}});
  EXPECT_EQ(text->textBlob(), replacement);
  ASSERT_EQ(text->anchors().size(), static_cast<size_t>(1));
  EXPECT_EQ(text->anchors()[0], (Point{3.f, 4.f}));

  text->setTextBlob(nullptr, {Point{5.f, 6.f}});
  EXPECT_EQ(text->textBlob(), nullptr);
  EXPECT_TRUE(text->anchors().empty());
}

TGFX_TEST(PDFExportTest, EmojiText) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(1500.f, 500.f);
  canvas->translate(40.0, 20.0);
  {
    auto typeface =
        Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoColorEmoji.ttf"));
    Font font(typeface, 150.f);

    Paint paint;
    canvas->drawSimpleText("🏎🗻🧋🧟", 55, 125, font, paint);
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/EmojiText"));
}

TGFX_TEST(PDFExportTest, Image) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(500.f, 500.f);
  {
    canvas->translate(50.f, 50.f);
    auto image = Image::MakeFromFile(ProjectPath::Absolute("resources/assets/glyph1.png"));
    auto shader = Shader::MakeImageShader(image);
    Paint paint;
    paint.setShader(shader);
    canvas->drawRect(Rect::MakeWH(200, 200), paint);
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/Image"));
}

TGFX_TEST(PDFExportTest, ImageShaderClamp) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(500.f, 500.f);
  {
    // The rect spans (-100, -100) to (300, 300) in the 200x200 image space, so all four clamp edges
    // and all four corners are stretched outward.
    canvas->translate(150.f, 150.f);
    auto image = Image::MakeFromFile(ProjectPath::Absolute("resources/assets/glyph1.png"));
    auto shader = Shader::MakeImageShader(image, TileMode::Clamp, TileMode::Clamp);
    Paint paint;
    paint.setShader(shader);
    canvas->drawRect(Rect::MakeXYWH(-100.f, -100.f, 400.f, 400.f), paint);
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/ImageShaderClamp"));
}

TGFX_TEST(PDFExportTest, ImageShaderClampMirror) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(500.f, 500.f);
  {
    // X clamps with the rect sticking out on both sides while Y mirrors, which exercises the
    // mirrored variants of the left and right clamp strips.
    canvas->translate(150.f, 150.f);
    auto image = Image::MakeFromFile(ProjectPath::Absolute("resources/assets/glyph1.png"));
    auto shader = Shader::MakeImageShader(image, TileMode::Clamp, TileMode::Mirror);
    Paint paint;
    paint.setShader(shader);
    canvas->drawRect(Rect::MakeXYWH(-100.f, 0.f, 400.f, 200.f), paint);
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/ImageShaderClampMirror"));
}

TGFX_TEST(PDFExportTest, DrawImageRectSubset) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(500.f, 500.f);
  {
    canvas->translate(50.f, 50.f);
    auto image = Image::MakeFromFile(ProjectPath::Absolute("resources/assets/glyph1.png"));
    canvas->drawImageRect(image, Rect::MakeXYWH(0.f, 0.f, 100.f, 100.f),
                          Rect::MakeWH(400.f, 400.f));
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/DrawImageRectSubset"));
}

TGFX_TEST(PDFExportTest, PendingRasterPlaceholder) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  // A readback whose transfer task has never been flushed has no readback buffer yet, so it reports
  // isReady() == false on every backend, driving a desktop run through the pending raster path.
  auto source = Surface::Make(context, 10, 10);
  EXPECT_TRUE(source != nullptr);
  source->getCanvas()->clear(Color::White());
  auto neverReady = source->asyncReadPixels(Rect::MakeWH(10, 10));
  EXPECT_TRUE(neverReady != nullptr);
  EXPECT_FALSE(neverReady->isReady(context));

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto documentImpl = static_cast<PDFDocumentImpl*>(document.get());
  auto canvas = document->beginPage(100.f, 100.f);
  canvas->clear(Color::Red());
  documentImpl->addPendingRaster({documentImpl->reserveRef(), neverReady, 101, false});
  document->endPage();

  EXPECT_FALSE(document->isReadyToClose());

  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/PendingRasterPlaceholder"));
}

TGFX_TEST(PDFExportTest, PendingRasterFlushOnPoll) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  // A readback that has been locked and unlocked once keeps reporting isReady() == true on desktop
  // backends, so the poll below flushes real pixels into the document instead of a placeholder.
  auto source = Surface::Make(context, 10, 10);
  EXPECT_TRUE(source != nullptr);
  source->getCanvas()->clear(Color::Green());
  auto readback = source->asyncReadPixels(Rect::MakeWH(10, 10));
  EXPECT_TRUE(readback != nullptr);
  EXPECT_TRUE(readback->lockPixels(context) != nullptr);
  readback->unlockPixels(context);
  EXPECT_TRUE(readback->isReady(context));

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto documentImpl = static_cast<PDFDocumentImpl*>(document.get());
  auto canvas = document->beginPage(100.f, 100.f);
  canvas->clear(Color::Red());
  documentImpl->addPendingRaster({documentImpl->reserveRef(), readback, 101, false});
  document->endPage();

  EXPECT_TRUE(document->isReadyToClose());

  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/PendingRasterFlushOnPoll"));
}

TGFX_TEST(PDFExportTest, Complex) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(1000.f, 500.f);
  canvas->translate(40.0, 20.0);

  {
    auto makeStrokePaint = []() -> Paint {
      Paint strokePaint;
      strokePaint.setStyle(PaintStyle::Stroke);
      strokePaint.setColor(Color::Blue());
      Stroke stroke;
      stroke.width = 25.0f;
      strokePaint.setStroke(stroke);
      return strokePaint;
    };

    // T
    auto path = SVGPathParser::FromSVGString("M114.5 206L228.382 8.74997H0.617676L114.5 206Z");
    if (path) {
      Paint paint;
      paint.setColor(Color::Blue());
      canvas->drawPath(*path, paint);

      auto strokePaint = makeStrokePaint();
      strokePaint.setStyle(PaintStyle::Stroke);
      auto gradientShader = tgfx::Shader::MakeLinearGradient(
          tgfx::Point{0.f, 0.f}, tgfx::Point{0.f, 200.f},
          {tgfx::Color::FromRGBA(157, 239, 132), tgfx::Color::FromRGBA(255, 156, 69)}, {});
      strokePaint.setShader(gradientShader);
      auto blurFilter = ImageFilter::Blur(6, 6, TileMode::Decal);
      strokePaint.setImageFilter(blurFilter);
      canvas->drawPath(*path, strokePaint);
    }

    //G
    path = SVGPathParser::FromSVGString(
        "M423 106C423 125.778 417.135 145.112 406.147 161.557C395.159 178.002 379.541 190.819 "
        "361.268 198.388C342.996 205.957 322.889 207.937 303.491 204.078C284.093 200.22 266.275 "
        "190.696 252.289 176.711C238.304 162.725 228.78 144.907 224.921 125.509C221.063 106.111 "
        "223.043 86.0042 230.612 67.7316C238.181 49.459 250.998 33.8411 267.443 22.853C283.888 "
        "11.8649 303.222 5.99997 323 5.99997L323 106H423Z");
    if (path) {
      Paint paint;
      tgfx::Point center{path->getBounds().centerX() + 25.f, path->getBounds().centerY() + 25.f};
      auto gradientShader = tgfx::Shader::MakeRadialGradient(
          center, 75, {tgfx::Color::FromRGBA(69, 151, 247), tgfx::Color::FromRGBA(130, 228, 153)},
          {0, 1.0});
      paint.setShader(gradientShader);
      auto imageFilter = ImageFilter::InnerShadow(20, 20, 9, 9, Color::Red());
      paint.setImageFilter(imageFilter);
      canvas->drawPath(*path, paint);

      auto strokePaint = makeStrokePaint();
      strokePaint.setColor(Color::FromRGBA(232, 133, 133));
      canvas->drawPath(*path, strokePaint);
    }

    //X
    path = SVGPathParser::FromSVGString(
        "M917.168 0.0357666L866.632 106.116L917.228 212.168L811.148 161.632L705.096 "
        "212.228L755.632 106.148L705.036 0.0961968L811.116 50.632L917.168 0.0357666Z");
    if (path) {
      Paint paint;
      paint.setColor(Color::FromRGBA(230, 234, 147));
      auto imageFilter = ImageFilter::DropShadow(30, 30, 13, 13, Color::Blue());
      paint.setImageFilter(imageFilter);
      canvas->drawPath(*path, paint);
    }

    // F
    path = SVGPathParser::FromSVGString("M656 5.99997H456V206H536V86H656V5.99997Z");
    if (path) {
      Paint paint;
      paint.setColor(Color::FromRGBA(230, 234, 147));
      auto imageFilter = ImageFilter::InnerShadow(10, 10, 3, 3, Color::Blue());
      paint.setImageFilter(imageFilter);
      canvas->drawPath(*path, paint);

      auto strokePaint = makeStrokePaint();
      auto gradientShader = tgfx::Shader::MakeLinearGradient(
          tgfx::Point{0.f, 0.f}, tgfx::Point{0.f, 200.f},
          {tgfx::Color::FromRGBA(157, 239, 132), tgfx::Color::FromRGBA(255, 156, 69)}, {});
      strokePaint.setShader(gradientShader);
      canvas->drawPath(*path, strokePaint);
    }
  }

  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/Complex"));
}

TGFX_TEST(PDFExportTest, MD5Test) {
  const char* testString = "The quick brown fox jumps over the lazy dog";
  auto digest = MD5::Calculate(testString, strlen(testString));
  const uint8_t expectedDigest[16] = {0x9e, 0x10, 0x7d, 0x9d, 0x37, 0x2b, 0xb6, 0x82,
                                      0x6b, 0xd8, 0x1d, 0x35, 0x42, 0xa4, 0x19, 0xd6};
  EXPECT_EQ(0, std::memcmp(digest.data(), expectedDigest, 16));
}

TGFX_TEST(PDFExportTest, DstColorSpace) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  PDFMetadata metadata{};
  metadata.targetColorSpace = ColorSpace::DisplayP3();
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  canvas->drawColor(Color::FromRGBA(0, 255, 0, 255, ColorSpace::DisplayP3()));
  document->endPage();
  canvas = document->beginPage(256.f, 256.f);
  canvas->drawColor(Color::FromRGBA(0, 255, 0, 255, ColorSpace::SRGB()));
  document->endPage();
  canvas = document->beginPage(2048.f, 2048.f);
  auto image = MakeImage("resources/apitest/green_p3.png");
  canvas->drawImage(image);
  document->endPage();
  canvas = document->beginPage(2048.f, 2048.f);
  Paint paint{};
  paint.setImageFilter(ImageFilter::DropShadow(500, 500, 10, 10, Color::Green()));
  canvas->drawImage(image, &paint);
  document->endPage();
  document->close();
  PDFStream->flush();
  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/DstColorSpace"));
}

TGFX_TEST(PDFExportTest, AssignColorSpace) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  PDFMetadata metadata{};
  metadata.assignColorSpace = ColorSpace::SRGB();
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  canvas->drawColor(Color::FromRGBA(0, 255, 0, 255, ColorSpace::DisplayP3()));
  document->endPage();
  canvas = document->beginPage(256.f, 256.f);
  canvas->drawColor(Color::FromRGBA(0, 255, 0, 255, ColorSpace::SRGB()));
  document->endPage();
  canvas = document->beginPage(2048.f, 2048.f);
  auto image = MakeImage("resources/apitest/green_p3.png");
  canvas->drawImage(image);
  document->endPage();
  canvas = document->beginPage(2048.f, 2048.f);
  Paint paint{};
  paint.setImageFilter(ImageFilter::DropShadow(500, 500, 10, 10, Color::Green()));
  canvas->drawImage(image, &paint);
  document->endPage();
  document->close();
  PDFStream->flush();
  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/AssignColorSpace"));
}

namespace {
std::shared_ptr<MemoryWriteStream> MakeSinglePagePDF(Context* context, float width, float height,
                                                     void (*drawFunc)(Canvas*)) {
  auto stream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(stream, context, PDFMetadata());
  auto canvas = document->beginPage(width, height);
  drawFunc(canvas);
  document->endPage();
  document->close();
  stream->flush();
  return stream;
}

void DrawInnerShadowTranslate(Canvas* canvas) {
  Paint paint{};
  canvas->translate(50, 50);
  paint.setColor(Color::FromRGBA(100, 200, 255));
  paint.setImageFilter(ImageFilter::InnerShadow(8, 8, 6, 6, Color::FromRGBA(0, 0, 100)));
  canvas->drawRoundRect(Rect::MakeXYWH(0, 0, 100, 100), 15, 15, paint);
}

void DrawInnerShadowTranslateRotateScale(Canvas* canvas) {
  Paint paint{};
  canvas->translate(100, 100);
  canvas->rotate(-30);
  canvas->scale(0.7f, 0.7f);
  paint.setColor(Color::FromRGBA(255, 255, 150));
  paint.setImageFilter(ImageFilter::InnerShadow(8, 8, 6, 6, Color::FromRGBA(100, 100, 0)));
  canvas->drawRoundRect(Rect::MakeXYWH(-50, -50, 100, 100), 15, 15, paint);
}

void DrawInnerShadowOnlyTranslate(Canvas* canvas) {
  Paint paint{};
  canvas->translate(50, 50);
  paint.setColor(Color::FromRGBA(200, 200, 200));
  paint.setImageFilter(ImageFilter::InnerShadowOnly(8, 8, 6, 6, Color::FromRGBA(50, 0, 80)));
  canvas->drawRoundRect(Rect::MakeXYWH(0, 0, 100, 100), 15, 15, paint);
}

void DrawInnerShadowOnlyTranslateRotate(Canvas* canvas) {
  Paint paint{};
  canvas->translate(100, 100);
  canvas->rotate(30);
  paint.setColor(Color::FromRGBA(200, 200, 200));
  paint.setImageFilter(ImageFilter::InnerShadowOnly(8, 8, 6, 6, Color::FromRGBA(80, 50, 0)));
  canvas->drawRoundRect(Rect::MakeXYWH(-50, -50, 100, 100), 15, 15, paint);
}
}  // namespace

TGFX_TEST(PDFExportTest, InnerShadow) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  // 1. InnerShadow with translate only
  EXPECT_TRUE(ComparePDF(MakeSinglePagePDF(context, 200.f, 200.f, DrawInnerShadowTranslate),
                         "PDFTest/InnerShadow_Translate"));

  // 2. InnerShadow with translate + rotate + scale (covers all matrix types)
  EXPECT_TRUE(
      ComparePDF(MakeSinglePagePDF(context, 200.f, 200.f, DrawInnerShadowTranslateRotateScale),
                 "PDFTest/InnerShadow_TranslateRotateScale"));

  // 3. InnerShadowOnly with translate
  EXPECT_TRUE(ComparePDF(MakeSinglePagePDF(context, 200.f, 200.f, DrawInnerShadowOnlyTranslate),
                         "PDFTest/InnerShadowOnly_Translate"));

  // 4. InnerShadowOnly with translate + rotate
  EXPECT_TRUE(
      ComparePDF(MakeSinglePagePDF(context, 200.f, 200.f, DrawInnerShadowOnlyTranslateRotate),
                 "PDFTest/InnerShadowOnly_TranslateRotate"));
}

TGFX_TEST(PDFExportTest, InnerShadowMultipleMatrices) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(600.f, 400.f);
  {
    // Use explicit saveLayer with InnerShadow filter so that multiple draw operations with
    // different matrices are recorded into a single Picture. Each canvas->save/restore pair
    // resets the matrix state, so the recorded SetMatrix values are absolute (e.g.,
    // translate(50,50) then translate(250,50)). In drawLayer, the code tracks currentMatrix
    // by direct assignment from SetMatrix records. If it incorrectly used preConcat instead,
    // the second draw's matrix would become translate(50,50) * translate(250,50), causing
    // wrong shadow offset and blur compensation.
    Paint layerPaint;
    layerPaint.setImageFilter(ImageFilter::InnerShadow(8, 8, 6, 6, Color::FromRGBA(0, 0, 100)));
    canvas->saveLayer(&layerPaint);

    // Draw 1: translate only
    Paint paint;
    paint.setColor(Color::FromRGBA(100, 200, 255));
    canvas->save();
    canvas->translate(50, 50);
    canvas->drawRoundRect(Rect::MakeXYWH(0, 0, 100, 100), 15, 15, paint);
    canvas->restore();

    // Draw 2: different translate — absolute matrix should be translate(250, 50),
    // NOT translate(50,50) * translate(250,50) which preConcat would produce.
    paint.setColor(Color::FromRGBA(255, 180, 100));
    canvas->save();
    canvas->translate(250, 50);
    canvas->drawRoundRect(Rect::MakeXYWH(0, 0, 100, 100), 15, 15, paint);
    canvas->restore();

    // Draw 3: translate + rotate
    paint.setColor(Color::FromRGBA(150, 255, 150));
    canvas->save();
    canvas->translate(450, 100);
    canvas->rotate(45);
    canvas->drawRoundRect(Rect::MakeXYWH(-50, -50, 100, 100), 15, 15, paint);
    canvas->restore();

    // Draw 4: translate + scale
    paint.setColor(Color::FromRGBA(255, 150, 255));
    canvas->save();
    canvas->translate(150, 250);
    canvas->scale(1.5f, 1.5f);
    canvas->drawRoundRect(Rect::MakeXYWH(0, 0, 100, 100), 15, 15, paint);
    canvas->restore();

    canvas->restore();  // end saveLayer
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/InnerShadowMultipleMatrices"));
}

TGFX_TEST(PDFExportTest, DstAssignColorSpace) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();

  PDFMetadata metadata{};
  metadata.targetColorSpace = ColorSpace::DisplayP3();
  metadata.assignColorSpace = ColorSpace::SRGB();
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(256.f, 256.f);
  canvas->drawColor(Color::FromRGBA(0, 255, 0, 255, ColorSpace::DisplayP3()));
  document->endPage();
  canvas = document->beginPage(256.f, 256.f);
  canvas->drawColor(Color::FromRGBA(0, 255, 0, 255, ColorSpace::SRGB()));
  document->endPage();
  canvas = document->beginPage(2048.f, 2048.f);
  auto image = MakeImage("resources/apitest/green_p3.png");
  canvas->drawImage(image);
  document->endPage();
  canvas = document->beginPage(2048.f, 2048.f);
  Paint paint{};
  paint.setImageFilter(ImageFilter::DropShadow(500, 500, 10, 10, Color::Green()));
  canvas->drawImage(image, &paint);
  document->endPage();
  document->close();
  PDFStream->flush();
  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/DstAssignColorSpace"));
}

TGFX_TEST(PDFExportTest, LayerLinearGradient) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto shapeLayer = ShapeLayer::Make();
  Rect rect = Rect::MakeWH(2501.f, 1860.f);
  Path path;
  path.addRect(rect);
  shapeLayer->setPath(path);
  shapeLayer->removeFillStyles();

  // Create vertical linear gradient with matrix wrapping
  auto shader = Shader::MakeLinearGradient(
      Point{0.f, 0.f}, Point{0.f, 1860.f},
      {Color::FromRGBA(227, 136, 136), Color::FromRGBA(140, 210, 183)}, {});
  shader = shader->makeWithMatrix(Matrix::MakeTrans(10.f, 10.f));
  shapeLayer->addFillStyle(ShapeStyle::Make(shader));

  auto layer = Layer::Make();
  layer->addChild(shapeLayer);

  // Draw layer directly to PDF canvas
  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(2501.f, 1860.f);
  layer->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/LayerLinearGradient"));
}

TGFX_TEST(PDFExportTest, LinearGradientWhiteAlpha) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(256.f, 256.f);
  canvas->drawColor(Color::Black());

  auto shader = Shader::MakeLinearGradient(
      Point{0.f, 0.f}, Point{256.f, 0.f},
      {Color::FromRGBA(255, 255, 255, 128), Color::FromRGBA(255, 255, 255, 26)}, {});

  Paint paint;
  paint.setShader(shader);
  canvas->drawRect(Rect::MakeWH(256.f, 256.f), paint);

  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/LinearGradientWhiteAlpha"));
}

TGFX_TEST(PDFExportTest, LayerRadialGradient) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto shapeLayer = ShapeLayer::Make();
  Rect rect = Rect::MakeWH(2501.f, 1860.f);
  Path path;
  path.addRect(rect);
  shapeLayer->setPath(path);
  shapeLayer->removeFillStyles();

  auto shader = Shader::MakeRadialGradient(
      Point{1250.5f, 930.f}, 930.f,
      {Color::FromRGBA(227, 136, 136), Color::FromRGBA(140, 210, 183)}, {});
  shader = shader->makeWithMatrix(Matrix::MakeTrans(10.f, 10.f));
  shapeLayer->addFillStyle(ShapeStyle::Make(shader));

  auto layer = Layer::Make();
  layer->addChild(shapeLayer);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(2501.f, 1860.f);
  layer->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/LayerRadialGradient"));
}

TGFX_TEST(PDFExportTest, LayerConicGradient) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto shapeLayer = ShapeLayer::Make();
  Rect rect = Rect::MakeWH(2501.f, 1860.f);
  Path path;
  path.addRect(rect);
  shapeLayer->setPath(path);
  shapeLayer->removeFillStyles();

  auto shader = Shader::MakeConicGradient(
      Point{1250.5f, 930.f}, 0.f, 360.f,
      {Color::FromRGBA(227, 136, 136), Color::FromRGBA(140, 210, 183)}, {});
  shader = shader->makeWithMatrix(Matrix::MakeTrans(10.f, 10.f));
  shapeLayer->addFillStyle(ShapeStyle::Make(shader));

  auto layer = Layer::Make();
  layer->addChild(shapeLayer);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(2501.f, 1860.f);
  layer->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/LayerConicGradient"));
}

TGFX_TEST(PDFExportTest, LayerConicGradientRotated) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto shapeLayer = ShapeLayer::Make();
  Rect rect = Rect::MakeWH(2501.f, 1860.f);
  Path path;
  path.addRect(rect);
  shapeLayer->setPath(path);
  shapeLayer->removeFillStyles();

  auto shader = Shader::MakeConicGradient(
      Point{1250.5f, 930.f}, 0.f, 360.f,
      {Color::FromRGBA(227, 136, 136), Color::FromRGBA(140, 210, 183)}, {});
  shapeLayer->addFillStyle(ShapeStyle::Make(shader));

  auto layer = Layer::Make();
  layer->addChild(shapeLayer);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(1860.f, 2501.f);
  canvas->translate(1860.f, 0.f);
  canvas->rotate(90.f);
  layer->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/LayerConicGradientRotated"));
}

TGFX_TEST(PDFExportTest, LayerDiamondGradient) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto shapeLayer = ShapeLayer::Make();
  Rect rect = Rect::MakeWH(2501.f, 1860.f);
  Path path;
  path.addRect(rect);
  shapeLayer->setPath(path);
  shapeLayer->removeFillStyles();

  auto shader = Shader::MakeDiamondGradient(
      Point{1250.5f, 930.f}, 930.f,
      {Color::FromRGBA(227, 136, 136), Color::FromRGBA(140, 210, 183)}, {});
  shader = shader->makeWithMatrix(Matrix::MakeTrans(10.f, 10.f));
  shapeLayer->addFillStyle(ShapeStyle::Make(shader));

  auto layer = Layer::Make();
  layer->addChild(shapeLayer);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(2501.f, 1860.f);
  layer->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/LayerDiamondGradient"));
}

TGFX_TEST(PDFExportTest, ImageShaderScaledDown) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  // Page size is much smaller than the source images.
  auto canvas = document->beginPage(400.f, 250.f);
  {
    // JPEG image (1536x1536) rendered into a 150x150 area with shader matrix.
    auto jpegImage = Image::MakeFromFile(ProjectPath::Absolute("resources/assets/bridge.jpg"));
    EXPECT_TRUE(jpegImage != nullptr);
    auto jpegShader = Shader::MakeImageShader(jpegImage);
    float jpegScale = 150.f / 1536.f;
    jpegShader = jpegShader->makeWithMatrix(Matrix::MakeScale(jpegScale));
    Paint paint;
    paint.setShader(jpegShader);
    canvas->save();
    canvas->translate(25.f, 50.f);
    canvas->drawRect(Rect::MakeWH(150.f, 150.f), paint);
    canvas->restore();

    // PNG image (512x512) rendered into a 150x150 area with shader matrix.
    auto pngImage = Image::MakeFromFile(ProjectPath::Absolute("resources/assets/tgfx.png"));
    EXPECT_TRUE(pngImage != nullptr);
    auto pngShader = Shader::MakeImageShader(pngImage);
    float pngScale = 150.f / 512.f;
    pngShader = pngShader->makeWithMatrix(Matrix::MakeScale(pngScale));
    paint.setShader(pngShader);
    canvas->save();
    canvas->translate(225.f, 50.f);
    canvas->drawRect(Rect::MakeWH(150.f, 150.f), paint);
    canvas->restore();
  }
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/ImageShaderScaledDown"));
}

TGFX_TEST(PDFExportTest, BitmapMask) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  // Load a bitmap image with alpha to use as mask (not a PictureImage, so drawPathWithFilter
  // will take the bitmap mask code path instead of the vector Picture path).
  auto maskImage = Image::MakeFromFile(ProjectPath::Absolute("resources/assets/tgfx.png"));
  EXPECT_TRUE(maskImage != nullptr);

  // Create a MaskFilter from the bitmap image shader.
  // Scale the 512x512 image down to 200x200 to fit the page.
  float scale = 200.f / static_cast<float>(maskImage->width());
  auto maskShader = Shader::MakeImageShader(maskImage, TileMode::Decal, TileMode::Decal);
  maskShader = maskShader->makeWithMatrix(Matrix::MakeScale(scale));
  auto maskFilter = MaskFilter::MakeShader(maskShader);

  float pageW = 300.f;
  float pageH = 300.f;

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(pageW, pageH);
  canvas->drawColor(Color::White());
  canvas->translate(50.f, 50.f);
  Paint paint;
  paint.setColor(Color::Red());
  paint.setMaskFilter(maskFilter);
  canvas->drawRect(Rect::MakeWH(200.f, 200.f), paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/BitmapMask"));
}

TGFX_TEST(PDFExportTest, PictureMask) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  // The mask picture draws a rounded rect (pill) at an offset inside a larger coordinate space,
  // and it is cropped into a PictureImage the way layer content is wrapped by ToImageWithOffset.
  // Masking a fill with it should reproduce the pill exactly; when the crop matrix is dropped
  // (the bug this guards) the pill is torn into a hard-edged fragment instead, mirroring the
  // production symptom. BitmapMask covers the bitmap path instead.
  PictureRecorder recorder = {};
  auto recordCanvas = recorder.beginRecording();
  Paint shapePaint = {};
  shapePaint.setColor(Color::White());
  recordCanvas->drawRRect(RRect::MakeRectXY(Rect::MakeXYWH(40.f, 40.f, 120.f, 120.f), 24.f, 24.f),
                          shapePaint);
  auto picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(picture != nullptr);

  // Crop the picture to (40, 40)-(160, 160): the pill lands at image (0, 0) exactly. A dropped
  // crop matrix shifts it by 40 pixels on both axes.
  auto cropMatrix = Matrix::MakeTrans(-40.f, -40.f);
  auto maskImage = Image::MakeFrom(picture, 120, 120, &cropMatrix);
  EXPECT_TRUE(maskImage != nullptr);

  // Mirror the layer style construction: an image shader placed with a matrix, then wrapped in a
  // ShaderMaskFilter.
  auto maskShader = Shader::MakeImageShader(maskImage, TileMode::Decal, TileMode::Decal);
  maskShader = maskShader->makeWithMatrix(Matrix::MakeScale(1.f, 1.f));
  auto maskFilter = MaskFilter::MakeShader(maskShader);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(300.f, 300.f);
  canvas->drawColor(Color::White());
  canvas->translate(50.f, 50.f);
  Paint paint = {};
  paint.setColor(Color::Red());
  paint.setMaskFilter(maskFilter);
  canvas->drawRect(Rect::MakeWH(120.f, 120.f), paint);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/PictureMask"));
}

TGFX_TEST(PDFExportTest, DropShadowLayer) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto root = Layer::Make();

  // Case 1: showBehindLayer=false
  auto layerA = ShapeLayer::Make();
  Path pathA;
  pathA.addRect(Rect::MakeWH(200.f, 200.f));
  layerA->setPath(pathA);
  layerA->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 127)));
  layerA->setPosition(Point{50.f, 50.f});
  layerA->setLayerStyles({DropShadowStyle::Make(20.f, 20.f, 10.f, 10.f, Color::Blue(), false)});
  root->addChild(layerA);

  // Case 2: showBehindLayer=true
  auto layerB = ShapeLayer::Make();
  Path pathB;
  pathB.addRect(Rect::MakeWH(200.f, 200.f));
  layerB->setPath(pathB);
  layerB->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 127)));
  layerB->setPosition(Point{350.f, 50.f});
  layerB->setLayerStyles({DropShadowStyle::Make(20.f, 20.f, 10.f, 10.f, Color::Blue(), true)});
  root->addChild(layerB);

  // Case 3: analytic drop shadow on a rounded rect
  auto layerC = ShapeLayer::Make();
  Path pathC;
  pathC.addRRect(RRect::MakeRectXY(Rect::MakeWH(200.f, 200.f), 20.f, 20.f));
  layerC->setPath(pathC);
  layerC->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 127)));
  layerC->setPosition(Point{650.f, 50.f});
  auto spreadStyle = DropShadowStyle::Make(20.f, 20.f, 10.f, 10.f, Color::Blue(), true);
  spreadStyle->setSpread(10.f);
  layerC->setLayerStyles({spreadStyle});
  root->addChild(layerC);

  // Case 4: analytic inner shadow on a rounded rect
  auto layerD = ShapeLayer::Make();
  Path pathD;
  pathD.addRRect(RRect::MakeRectXY(Rect::MakeWH(200.f, 200.f), 20.f, 20.f));
  layerD->setPath(pathD);
  layerD->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 127)));
  layerD->setPosition(Point{950.f, 50.f});
  auto spreadInnerStyle = InnerShadowStyle::Make(20.f, 20.f, 10.f, 10.f, Color::Blue());
  spreadInnerStyle->setSpread(10.f);
  layerD->setLayerStyles({spreadInnerStyle});
  root->addChild(layerD);

  // Case 5: drop shadow with rotation and non-uniform scale
  auto layerE = ShapeLayer::Make();
  Path pathE;
  pathE.addRect(Rect::MakeWH(100.f, 100.f));
  layerE->setPath(pathE);
  layerE->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 127)));
  auto transformedMatrix = Matrix::MakeTrans(1250.f, 50.f);
  transformedMatrix.preConcat(Matrix::MakeRotate(30.f));
  transformedMatrix.preConcat(Matrix::MakeScale(2.f, 1.5f));
  layerE->setMatrix(transformedMatrix);
  layerE->setLayerStyles({DropShadowStyle::Make(20.f, 20.f, 10.f, 10.f, Color::Blue(), false)});
  root->addChild(layerE);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());

  // Page 1: rectangles
  auto canvas = document->beginPage(1500.f, 400.f);
  canvas->drawColor(Color::FromRGBA(200, 200, 200));
  root->draw(canvas);
  document->endPage();

  // Page 2: circles with the same drop shadow configuration
  auto circleRoot = Layer::Make();

  auto circleA = ShapeLayer::Make();
  Path circlePath1;
  circlePath1.addOval(Rect::MakeWH(200.f, 200.f));
  circleA->setPath(circlePath1);
  circleA->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 127)));
  circleA->setPosition(Point{50.f, 50.f});
  circleA->setLayerStyles({DropShadowStyle::Make(20.f, 20.f, 10.f, 10.f, Color::Blue(), false),
                           DropShadowStyle::Make(-20.f, -20.f, 10.f, 10.f, Color::Green(), false)});
  circleRoot->addChild(circleA);

  auto circleB = ShapeLayer::Make();
  Path circlePath2;
  circlePath2.addOval(Rect::MakeWH(200.f, 200.f));
  circleB->setPath(circlePath2);
  circleB->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 127)));
  circleB->setPosition(Point{350.f, 50.f});
  circleB->setLayerStyles({DropShadowStyle::Make(20.f, 20.f, 10.f, 10.f, Color::Blue(), true),
                           DropShadowStyle::Make(-20.f, -20.f, 10.f, 10.f, Color::Green(), true)});
  circleRoot->addChild(circleB);

  canvas = document->beginPage(650.f, 350.f);
  canvas->drawColor(Color::FromRGBA(200, 200, 200));
  circleRoot->draw(canvas);
  document->endPage();

  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/DropShadowLayer"));
}

TGFX_TEST(PDFExportTest, NonRegularBlendMode) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  ASSERT_TRUE(document != nullptr);

  auto canvas = document->beginPage(200.f, 200.f);
  ASSERT_TRUE(canvas != nullptr);

  Paint paint;
  paint.setColor(Color::Red());
  paint.setBlendMode(BlendMode::Src);
  canvas->drawRect(Rect::MakeXYWH(50, 50, 100, 100), paint);

  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/NonRegularBlendMode"));
}

TGFX_TEST(PDFExportTest, SrcBlendOverlap) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  ASSERT_TRUE(document != nullptr);
  auto canvas = document->beginPage(300.f, 300.f);
  ASSERT_TRUE(canvas != nullptr);

  // Bottom rectangle: blue, drawn with default SrcOver blend mode.
  Paint basePaint;
  basePaint.setColor(Color::Blue());
  canvas->drawRect(Rect::MakeXYWH(50, 50, 150, 150), basePaint);

  // Top rectangle: semi-transparent red, drawn with Src blend mode.
  // Src replaces the destination entirely, so the overlap region should show only the red color
  // (including its alpha), with no blue bleed-through.
  Paint srcPaint;
  srcPaint.setColor(Color::FromRGBA(255, 0, 0, 128));
  srcPaint.setBlendMode(BlendMode::Src);
  canvas->drawRect(Rect::MakeXYWH(100, 100, 150, 150), srcPaint);

  document->endPage();
  document->close();
  PDFStream->flush();
  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/SrcBlendOverlap"));
}

// Verifies that setting encodingQuality <= 100 enables JPEG (DCT) compression for the RGB data of
// images in the exported PDF. The alpha channel should still use FlateDecode.
TGFX_TEST(PDFExportTest, ImageDCTEncode) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto image = Image::MakeFromFile(ProjectPath::Absolute("resources/apitest/mandrill_128.webp"));
  EXPECT_TRUE(image != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.encodingQuality = 85;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(228.f, 228.f);
  ASSERT_TRUE(canvas != nullptr);

  canvas->drawImage(image, 50.f, 50.f);

  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/ImageDCTEncode"));
}

// Verifies that drawing the same image multiple times reuses a single Image XObject in the PDF
// rather than embedding duplicate copies of the image data.
TGFX_TEST(PDFExportTest, ImageDeduplication) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto image = Image::MakeFromFile(ProjectPath::Absolute("resources/apitest/mandrill_128.webp"));
  EXPECT_TRUE(image != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(500.f, 250.f);
  ASSERT_TRUE(canvas != nullptr);

  canvas->drawImage(image, 50.f, 50.f);

  canvas->save();
  canvas->translate(200.f, 0.f);
  canvas->scale(0.5f, 0.5f);
  canvas->drawImage(image, 0.f, 0.f);
  canvas->restore();

  canvas->save();
  canvas->translate(350.f, 50.f);
  canvas->scale(0.25f, 0.25f);
  canvas->drawImage(image, 0.f, 0.f);
  canvas->restore();

  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/ImageDeduplication"));
}

// Verifies that JPEG encoding works correctly for images with alpha channel: RGB data should use
// DCTDecode while the alpha (SMask) should use FlateDecode.
TGFX_TEST(PDFExportTest, ImageDCTEncodeWithAlpha) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto image = Image::MakeFromFile(ProjectPath::Absolute("resources/apitest/imageReplacement.png"));
  EXPECT_TRUE(image != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  PDFMetadata metadata;
  metadata.encodingQuality = 80;
  auto document = PDFDocument::Make(PDFStream, context, metadata);
  auto canvas = document->beginPage(300.f, 300.f);
  ASSERT_TRUE(canvas != nullptr);

  canvas->drawImage(image, 50.f, 50.f);

  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/ImageDCTEncodeWithAlpha"));
}

// Verifies that drawing the same image across multiple pages reuses a single Image XObject
// reference instead of embedding duplicate copies.
TGFX_TEST(PDFExportTest, ImageDeduplicationCrossPage) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto image = Image::MakeFromFile(ProjectPath::Absolute("resources/apitest/mandrill_128.webp"));
  EXPECT_TRUE(image != nullptr);

  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());

  auto canvas = document->beginPage(228.f, 228.f);
  ASSERT_TRUE(canvas != nullptr);
  canvas->drawImage(image, 50.f, 50.f);
  document->endPage();

  canvas = document->beginPage(228.f, 228.f);
  ASSERT_TRUE(canvas != nullptr);
  canvas->drawImage(image, 50.f, 50.f);
  document->endPage();

  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/ImageDeduplicationCrossPage"));
}

// Direct unit-test fixture for PDFStreamOut. Builds a minimal PDFDocumentImpl whose underlying
// WriteStream is a MemoryWriteStream we own, runs PDFStreamOut on the supplied input, and returns
// the raw bytes that were emitted for the single stream object. The fixture does not call
// beginPage / endPage, so the document remains in BetweenPages state and ~PDFDocumentImpl exits
// cleanly via the empty-pages branch in onClose.
namespace {
struct EmittedStream {
  std::shared_ptr<Data> bytes;
  PDFIndirectReference ref;
};

EmittedStream RunPDFStreamOut(const std::string& input,
                              PDFMetadata::CompressionLevel compressionLevel,
                              PDFSteamCompressionEnabled compressFlag) {
  TGFX_PRIVATE_ACCESS(
      auto sink = MemoryWriteStream::Make(); PDFMetadata metadata;
      metadata.compressionLevel = compressionLevel;
      PDFDocumentImpl doc(sink, /*context=*/nullptr, metadata);
      // PDFStreamOut routes through emitStream, which records object offsets via offsetMap. The full
      // PDFDocument pipeline initializes baseOffset inside SerializeHeader during the first
      // onBeginPage call; this fixture skips beginPage entirely, so initialize the offset map here so
      // the DEBUG_ASSERT inside Difference does not fire.
      doc.offsetMap.markStartOfDocument(sink);

      auto inputData = Data::MakeWithCopy(input.data(), input.size());
      auto inputStream = Stream::MakeFromData(inputData);

      auto dict = PDFDictionary::Make();
      PDFIndirectReference ref =
          PDFStreamOut(std::move(dict), std::move(inputStream), &doc, compressFlag);
      return EmittedStream{sink->readData(), ref};)
  return EmittedStream{};
}

// Searches [`start`, `end`) in `bytes` for `needle` and returns its start offset, or
// std::string::npos if not found.
size_t IndexOf(const std::shared_ptr<Data>& bytes, const char* needle, size_t start = 0,
               size_t end = std::string::npos) {
  size_t needleSize = std::strlen(needle);
  if (bytes == nullptr || needleSize == 0 || start > bytes->size()) {
    return std::string::npos;
  }
  const auto* base = static_cast<const uint8_t*>(bytes->data());
  size_t size = bytes->size();
  size_t limit = end < size ? end : size;
  if (limit < start || limit - start < needleSize) {
    return std::string::npos;
  }
  for (size_t i = start; i + needleSize <= limit; ++i) {
    if (memcmp(base + i, needle, needleSize) == 0) {
      return i;
    }
  }
  return std::string::npos;
}

// Parses an unsigned decimal integer starting at `offset` in `bytes`, stopping at the first
// non-digit. Returns the parsed value; sets *consumed to the number of bytes consumed (0 if no
// digit was found).
size_t ParseUnsigned(const std::shared_ptr<Data>& bytes, size_t offset, size_t* consumed) {
  const auto* base = static_cast<const uint8_t*>(bytes->data());
  size_t size = bytes->size();
  size_t value = 0;
  size_t i = offset;
  while (i < size && base[i] >= '0' && base[i] <= '9') {
    value = value * 10 + static_cast<size_t>(base[i] - '0');
    ++i;
  }
  *consumed = i - offset;
  return value;
}

bool ReadDictionaryUnsigned(const std::shared_ptr<Data>& bytes, size_t start, size_t end,
                            const char* key, size_t* value) {
  auto at = IndexOf(bytes, key, start, end);
  if (at == std::string::npos) {
    return false;
  }
  size_t consumed = 0;
  *value = ParseUnsigned(bytes, at + std::strlen(key), &consumed);
  return consumed > 0;
}

// Reads an image payload from the single-layer PDFs exported below with compression disabled.
std::vector<uint8_t> ReadPDFImage(const std::shared_ptr<Data>& bytes, const char* colorSpace,
                                  size_t* width, size_t* height) {
  static constexpr auto imageSubtype = "/Subtype /Image";
  size_t search = 0;
  while ((search = IndexOf(bytes, imageSubtype, search)) != std::string::npos) {
    size_t dictionaryStart = 0;
    size_t scan = 0;
    size_t candidate = 0;
    while ((candidate = IndexOf(bytes, "<<", scan, search)) != std::string::npos) {
      dictionaryStart = candidate;
      scan = candidate + 2;
    }
    auto dictionaryEnd = IndexOf(bytes, ">>", search);
    if (dictionaryEnd != std::string::npos &&
        IndexOf(bytes, colorSpace, dictionaryStart, dictionaryEnd) != std::string::npos) {
      size_t length = 0;
      if (!ReadDictionaryUnsigned(bytes, dictionaryStart, dictionaryEnd, "/Width ", width) ||
          !ReadDictionaryUnsigned(bytes, dictionaryStart, dictionaryEnd, "/Height ", height) ||
          !ReadDictionaryUnsigned(bytes, dictionaryStart, dictionaryEnd, "/Length ", &length)) {
        break;
      }
      auto stream = IndexOf(bytes, "stream\n", dictionaryEnd);
      if (stream == std::string::npos || stream + 7 + length > bytes->size()) {
        break;
      }
      auto begin = static_cast<const uint8_t*>(bytes->data()) + stream + 7;
      return {begin, begin + length};
    }
    search += std::strlen(imageSubtype);
  }
  return {};
}

// Reads "/Length <N>" from the emitted bytes and returns N. Fails the current test if the entry
// is missing or malformed.
size_t ReadDeclaredLength(const std::shared_ptr<Data>& bytes) {
  size_t at = IndexOf(bytes, "/Length ");
  if (at == std::string::npos) {
    ADD_FAILURE() << "Emitted stream does not contain a '/Length ' entry.";
    return 0;
  }
  size_t consumed = 0;
  size_t value = ParseUnsigned(bytes, at + std::strlen("/Length "), &consumed);
  if (consumed == 0) {
    ADD_FAILURE() << "Emitted stream's /Length entry is not followed by a decimal integer.";
    return 0;
  }
  return value;
}

// Returns the byte count between the "stream\n" marker and the "\nendstream" marker — i.e. the
// number of bytes that PDFDocumentImpl::emitStream actually wrote between the keywords. /Length
// must equal this value (ISO 32000-1 §7.3.8.2).
size_t MeasureActualPayload(const std::shared_ptr<Data>& bytes) {
  size_t streamAt = IndexOf(bytes, "stream\n");
  size_t endstreamAt = IndexOf(bytes, "\nendstream");
  if (streamAt == std::string::npos || endstreamAt == std::string::npos ||
      endstreamAt <= streamAt) {
    ADD_FAILURE() << "Emitted bytes do not contain a complete stream/endstream pair.";
    return 0;
  }
  size_t payloadStart = streamAt + std::strlen("stream\n");
  return endstreamAt - payloadStart;
}
}  // namespace

// Bug 1 unit test, compressed branch. Drives PDFStreamOut with input large enough that
// FlateDecode actually saves bytes; expects /Length to equal the compressed payload size, not the
// original input size. This is the case the PR fix targets directly.
TGFX_TEST_PRIVATE(PDFExportTest, PDFStreamOutWritesCompressedLength) {
  TGFX_PRIVATE_ACCESS(
      // Highly redundant input compresses well; the 4096-byte block reliably exceeds MinimumSavings.
      std::string input(4096, 'A');
      auto emitted = RunPDFStreamOut(input, PDFMetadata::CompressionLevel::Default,
                                     PDFSteamCompressionEnabled::Yes);

      EXPECT_NE(IndexOf(emitted.bytes, "/Filter /FlateDecode"), std::string::npos)
      << "Compressed branch should emit /Filter /FlateDecode.";

      size_t declared = ReadDeclaredLength(emitted.bytes);
      size_t actual = MeasureActualPayload(emitted.bytes);

      EXPECT_EQ(declared, actual) << "/Length must match the actual payload bytes (ISO 32000-1 "
                                     "§7.3.8.2). declared="
                                  << declared << " actual=" << actual;
      EXPECT_LT(declared, input.size())
      << "Compressed payload should be smaller than the uncompressed input; otherwise the test "
         "input is not exercising the compression path.";)
}

// Bug 1 unit test, uncompressed branch (compression disabled by metadata). /Length must equal the
// input size and no /Filter entry should be emitted.
TGFX_TEST_PRIVATE(PDFExportTest, PDFStreamOutWritesUncompressedLength) {
  TGFX_PRIVATE_ACCESS(std::string input = "Hello, PDF stream length test.";
                      auto emitted = RunPDFStreamOut(input, PDFMetadata::CompressionLevel::None,
                                                     PDFSteamCompressionEnabled::Yes);

                      EXPECT_EQ(IndexOf(emitted.bytes, "/Filter"), std::string::npos)
                      << "Uncompressed branch must not emit a /Filter entry.";

                      size_t declared = ReadDeclaredLength(emitted.bytes);
                      size_t actual = MeasureActualPayload(emitted.bytes);

                      EXPECT_EQ(declared, actual)
                      << "/Length must match the actual payload bytes. declared=" << declared
                      << " actual=" << actual;
                      EXPECT_EQ(declared, input.size());)
}

// The input is long enough to attempt FlateDecode but not compressible enough to offset the
// /Filter dictionary overhead, so SerializeStream consumes the source stream, rejects compression,
// and must rewind before emitting the raw bytes.
TGFX_TEST_PRIVATE(PDFExportTest, PDFStreamOutFallsBackWhenCompressionDoesNotSave) {
  TGFX_PRIVATE_ACCESS(
      // 51 bytes > MinimumSavings (21), so compression is attempted; zlib cannot shrink this line
      // by more than the 21-byte overhead, forcing the fallback path after consuming the stream.
      std::string input = "0.571000 0 0.000000 -0.083333 0.583333 0.583333 d1\n";
      ASSERT_EQ(input.size(), static_cast<size_t>(51));
      const size_t minimumSavings = std::strlen("/Filter_/FlateDecode_");
      EXPECT_LT(minimumSavings, input.size());

      auto compressed = MemoryWriteStream::Make(); DeflateWriteStream deflateStream(
          compressed.get(), static_cast<int>(PDFMetadata::CompressionLevel::Default));
      deflateStream.write(input.data(), input.size()); deflateStream.finalize();
      EXPECT_LE(input.size(), compressed->bytesWritten() + minimumSavings)
      << "Input must be rejected after compression is attempted; compressed="
      << compressed->bytesWritten();

      auto emitted = RunPDFStreamOut(input, PDFMetadata::CompressionLevel::Default,
                                     PDFSteamCompressionEnabled::Yes);

      EXPECT_EQ(IndexOf(emitted.bytes, "/Filter"), std::string::npos)
      << "Rejected FlateDecode must not emit /Filter.";

      size_t declared = ReadDeclaredLength(emitted.bytes);
      size_t actual = MeasureActualPayload(emitted.bytes);

      EXPECT_EQ(declared, input.size())
      << "Rewound fallback must declare the original input size. declared=" << declared;
      EXPECT_EQ(actual, input.size())
      << "Rewound fallback must emit every original byte. actual=" << actual;
      std::string expected = "stream\n" + input + "\nendstream";
      EXPECT_NE(IndexOf(emitted.bytes, expected.c_str()), std::string::npos)
      << "Fallback must emit the original input bytes verbatim.";)
}

TGFX_TEST(PDFExportTest, NoiseEffects) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto fill = Color::FromRGBA(60, 120, 200);
  constexpr float RectW = 80.f;
  constexpr float RectH = 80.f;
  constexpr float GapX = 20.f;
  constexpr float GapY = 20.f;
  constexpr float Margin = 40.f;
  constexpr int Cols = 3;
  constexpr int Rows = 7;

  auto root = Layer::Make();

  // Helper to create a rect ShapeLayer at (col, row) grid position.
  auto addRect = [&](int col, int row) {
    auto shape = ShapeLayer::Make();
    Path path;
    path.addRect(Rect::MakeWH(RectW, RectH));
    shape->setPath(path);
    shape->setFillStyle(ShapeStyle::Make(fill));
    float x = Margin + static_cast<float>(col) * (RectW + GapX);
    float y = Margin + static_cast<float>(row) * (RectH + GapY);
    shape->setMatrix(Matrix::MakeTrans(x, y));
    root->addChild(shape);
    return shape;
  };

  // Row 1: NoiseFilter only.
  addRect(0, 0)->setFilters({NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                                                   42.0f, BlendMode::SrcOver)});
  addRect(1, 0)->setFilters(
      {NoiseFilter::MakeDuo(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                            Color::FromRGBA(0, 0, 255, 128), 43.0f, BlendMode::SrcOver)});
  addRect(2, 0)->setFilters({NoiseFilter::MakeMulti(8.0f, 0.5f, 0.5f, 44.0f, BlendMode::SrcOver)});

  // Row 2: NoiseStyle only.
  addRect(0, 1)->setLayerStyles(
      {NoiseStyle::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128), 42.0f)});
  addRect(1, 1)->setLayerStyles({NoiseStyle::MakeDuo(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                                                     Color::FromRGBA(0, 0, 255, 128), 43.0f)});
  addRect(2, 1)->setLayerStyles({NoiseStyle::MakeMulti(8.0f, 0.5f, 0.5f, 44.0f)});

  // Row 3: Row 1 filters + BlurFilter / InnerShadowFilter / DropShadowFilter.
  addRect(0, 2)->setFilters({NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                                                   42.0f, BlendMode::SrcOver),
                             BlurFilter::Make(5.0f, 5.0f)});
  addRect(1, 2)->setFilters(
      {NoiseFilter::MakeDuo(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                            Color::FromRGBA(0, 0, 255, 128), 43.0f, BlendMode::SrcOver),
       InnerShadowFilter::Make(5.0f, 5.0f, 5.0f, 5.0f, Color::Black())});
  addRect(2, 2)->setFilters({NoiseFilter::MakeMulti(8.0f, 0.5f, 0.5f, 44.0f, BlendMode::SrcOver),
                             DropShadowFilter::Make(5.0f, 5.0f, 5.0f, 5.0f, Color::Black())});

  // Row 4: Row 2 styles + BlurFilter / InnerShadowFilter / DropShadowFilter.
  auto r4c0 = addRect(0, 3);
  r4c0->setLayerStyles({NoiseStyle::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128), 42.0f)});
  r4c0->setFilters({BlurFilter::Make(5.0f, 5.0f)});

  auto r4c1 = addRect(1, 3);
  r4c1->setLayerStyles({NoiseStyle::MakeDuo(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                                            Color::FromRGBA(0, 0, 255, 128), 43.0f)});
  r4c1->setFilters({InnerShadowFilter::Make(5.0f, 5.0f, 5.0f, 5.0f, Color::Black())});

  auto r4c2 = addRect(2, 3);
  r4c2->setLayerStyles({NoiseStyle::MakeMulti(8.0f, 0.5f, 0.5f, 44.0f)});
  r4c2->setFilters({DropShadowFilter::Make(5.0f, 5.0f, 5.0f, 5.0f, Color::Black())});

  // Row 5: NoiseFilter with different BlendMode.
  addRect(0, 4)->setFilters({NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                                                   42.0f, BlendMode::Multiply)});
  addRect(1, 4)->setFilters(
      {NoiseFilter::MakeDuo(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                            Color::FromRGBA(0, 0, 255, 128), 43.0f, BlendMode::Overlay)});
  addRect(2, 4)->setFilters({NoiseFilter::MakeMulti(8.0f, 0.5f, 0.5f, 44.0f, BlendMode::Screen)});

  // Row 6: NoiseStyle + DropShadowStyle combination.
  auto r6c0 = addRect(0, 5);
  r6c0->setLayerStyles({NoiseStyle::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128), 42.0f),
                        DropShadowStyle::Make(5.0f, 5.0f, 5.0f, 5.0f, Color::Black())});

  auto r6c1 = addRect(1, 5);
  r6c1->setLayerStyles({NoiseStyle::MakeDuo(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                                            Color::FromRGBA(0, 0, 255, 128), 43.0f),
                        DropShadowStyle::Make(5.0f, 5.0f, 5.0f, 5.0f, Color::Black())});

  auto r6c2 = addRect(2, 5);
  r6c2->setLayerStyles({NoiseStyle::MakeMulti(8.0f, 0.5f, 0.5f, 44.0f),
                        DropShadowStyle::Make(5.0f, 5.0f, 5.0f, 5.0f, Color::Black())});

  // Row 7: TextLayer with NoiseFilter / NoiseStyle / both.
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));

  auto addText = [&](int col, int row) {
    auto textLayer = TextLayer::Make();
    textLayer->setText("Noise");
    textLayer->setTextColor(Color::FromRGBA(60, 120, 200));
    textLayer->setFont(Font(typeface, 32.f));
    float x = Margin + static_cast<float>(col) * (RectW + GapX);
    float y = Margin + static_cast<float>(row) * (RectH + GapY) + 20.f;
    textLayer->setMatrix(Matrix::MakeTrans(x, y));
    root->addChild(textLayer);
    return textLayer;
  };

  addText(0, 6)->setFilters({NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                                                   42.0f, BlendMode::SrcOver)});
  addText(1, 6)->setLayerStyles({NoiseStyle::MakeDuo(8.0f, 0.5f, Color::FromRGBA(255, 0, 0, 128),
                                                     Color::FromRGBA(0, 0, 255, 128), 43.0f)});

  auto textBoth = addText(2, 6);
  textBoth->setLayerStyles({NoiseStyle::MakeMulti(8.0f, 0.5f, 0.5f, 44.0f)});
  textBoth->setFilters({BlurFilter::Make(3.0f, 3.0f)});

  // Export PDF with 2x pixel density for noise patterns.
  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  float pageW = Margin * 2 + Cols * RectW + (Cols - 1) * GapX;
  float pageH = Margin * 2 + Rows * RectH + (Rows - 1) * GapY;
  constexpr float pdfDensity = 2.f;
  auto canvas = document->beginPage(pageW * pdfDensity, pageH * pdfDensity);
  canvas->scale(pdfDensity, pdfDensity);
  root->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/NoiseEffects"));

  // Render to surface for webp screenshot.
  auto bounds = root->getBounds(nullptr, true);
  auto surface = Surface::Make(context, static_cast<int>(bounds.width() + 100.f),
                               static_cast<int>(bounds.height() + 100.f));
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear();
  surface->getCanvas()->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(surface->getCanvas());
  EXPECT_TRUE(Baseline::Compare(surface, "PDFExportTest/NoiseEffects"));
}

TGFX_TEST(PDFExportTest, TextureFilterLayerExport) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int ImageWidth = 120;
  constexpr int ImageHeight = 90;
  std::vector<uint8_t> pixels(ImageWidth * ImageHeight * 4);
  for (int y = 0; y < ImageHeight; ++y) {
    for (int x = 0; x < ImageWidth; ++x) {
      auto offset = (static_cast<size_t>(y) * ImageWidth + static_cast<size_t>(x)) * 4;
      auto isRed = ((x / 12) + (y / 12)) % 2 == 0;
      pixels[offset] = isRed ? 235 : 20;
      pixels[offset + 1] = isRed ? 45 : 75;
      pixels[offset + 2] = isRed ? 25 : 225;
      pixels[offset + 3] = 255;
    }
  }
  auto imageInfo =
      ImageInfo::Make(ImageWidth, ImageHeight, ColorType::RGBA_8888, AlphaType::Premultiplied);
  auto image = Image::MakeFrom(imageInfo, Data::MakeWithCopy(pixels.data(), pixels.size()));
  ASSERT_TRUE(image != nullptr);

  auto renderPDF = [&](const std::shared_ptr<Layer>& content) {
    auto PDFStream = MemoryWriteStream::Make();
    PDFMetadata metadata;
    metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
    auto document = PDFDocument::Make(PDFStream, context, metadata);
    auto canvas = document->beginPage(400.0f, 320.0f);
    canvas->clipRect(Rect::MakeWH(400.0f, 320.0f));
    content->draw(canvas);
    document->endPage();
    document->close();
    PDFStream->flush();
    return PDFStream->readData();
  };

  auto makeImageLayer = [&](bool textured, bool preserveInputAlpha = false) {
    auto content = Layer::Make();
    auto layer = ImageLayer::Make();
    layer->setImage(image);
    layer->setMatrix(Matrix::MakeTrans(40.0f, 30.0f));
    if (textured) {
      layer->setFilters({TextureFilter::Make(16.0f, 12.0f, 8.0f, 3491, preserveInputAlpha)});
    }
    content->addChild(layer);
    return content;
  };

  auto originalData = renderPDF(makeImageLayer(false));
  ASSERT_TRUE(originalData != nullptr);
  for (bool preserveInputAlpha : {false, true}) {
    SCOPED_TRACE(preserveInputAlpha);
    auto texturedData = renderPDF(makeImageLayer(true, preserveInputAlpha));
    ASSERT_TRUE(texturedData != nullptr);

    size_t originalWidth = 0;
    size_t originalHeight = 0;
    auto original =
        ReadPDFImage(originalData, "/ColorSpace /DeviceRGB", &originalWidth, &originalHeight);
    size_t texturedWidth = 0;
    size_t texturedHeight = 0;
    auto textured =
        ReadPDFImage(texturedData, "/ColorSpace /DeviceRGB", &texturedWidth, &texturedHeight);
    ASSERT_EQ(originalWidth, static_cast<size_t>(ImageWidth));
    ASSERT_EQ(originalHeight, static_cast<size_t>(ImageHeight));
    ASSERT_EQ(original.size(), originalWidth * originalHeight * 3);
    if (preserveInputAlpha) {
      ASSERT_EQ(texturedWidth, originalWidth);
      ASSERT_EQ(texturedHeight, originalHeight);
    } else {
      ASSERT_GT(texturedWidth, originalWidth);
      ASSERT_GT(texturedHeight, originalHeight);
    }
    ASSERT_EQ(textured.size(), texturedWidth * texturedHeight * 3);

    // The filter bounds are symmetric around the source. Compare the displaced center against the
    // original image with the same content, rather than treating any non-empty image as success.
    auto insetX = static_cast<size_t>((texturedWidth - originalWidth) / 2);
    auto insetY = static_cast<size_t>((texturedHeight - originalHeight) / 2);
    uint64_t originalChannelSum[3] = {};
    uint64_t texturedChannelSum[3] = {};
    uint64_t totalDifference = 0;
    size_t changedPixels = 0;
    int maximumDifference = 0;
    for (size_t y = 0; y < originalHeight; ++y) {
      for (size_t x = 0; x < originalWidth; ++x) {
        auto originalOffset = (y * originalWidth + x) * 3;
        auto texturedOffset = ((y + insetY) * texturedWidth + x + insetX) * 3;
        int pixelDifference = 0;
        for (size_t channel = 0; channel < 3; ++channel) {
          auto originalValue = original[originalOffset + channel];
          auto texturedValue = textured[texturedOffset + channel];
          originalChannelSum[channel] += originalValue;
          texturedChannelSum[channel] += texturedValue;
          auto difference = static_cast<int>(originalValue) - static_cast<int>(texturedValue);
          if (difference < 0) {
            difference = -difference;
          }
          pixelDifference = difference > pixelDifference ? difference : pixelDifference;
          totalDifference += static_cast<uint64_t>(difference);
        }
        if (pixelDifference > 32) {
          ++changedPixels;
        }
        maximumDifference =
            pixelDifference > maximumDifference ? pixelDifference : maximumDifference;
      }
    }
    auto pixelCount = originalWidth * originalHeight;
    EXPECT_GT(maximumDifference, 64);
    EXPECT_GT(changedPixels * 10, pixelCount);
    EXPECT_GT(totalDifference, pixelCount * 3 * 4);
    for (size_t channel = 0; channel < 3; ++channel) {
      auto originalMean = originalChannelSum[channel] / pixelCount;
      auto texturedMean = texturedChannelSum[channel] / pixelCount;
      EXPECT_LT(
          originalMean > texturedMean ? originalMean - texturedMean : texturedMean - originalMean,
          12u);
    }
  }

  auto oversizedContent = Layer::Make();
  auto oversizedLayer = ShapeLayer::Make();
  Path oversizedPath = {};
  oversizedPath.addRect(Rect::MakeXYWH(40.0f, 30.0f, 40000.0f, 90.0f));
  oversizedLayer->setPath(oversizedPath);
  oversizedLayer->setFillStyle(ShapeStyle::Make(Color::Blue()));
  oversizedLayer->setFilters({TextureFilter::Make(16.0f, 12.0f, 8.0f, 3491, false)});
  oversizedContent->addChild(oversizedLayer);
  auto oversizedData = renderPDF(oversizedContent);
  ASSERT_TRUE(oversizedData != nullptr);
  size_t oversizedWidth = 0;
  size_t oversizedHeight = 0;
  auto oversizedRGB =
      ReadPDFImage(oversizedData, "/ColorSpace /DeviceRGB", &oversizedWidth, &oversizedHeight);
  EXPECT_GT(oversizedWidth, 0u);
  // Layer recording retains the reverse-sampling halo before filtering. Its output may extend
  // by one more forward halo; the PDF clip still limits the visible result to the page.
  auto page = Rect::MakeWH(400.0f, 320.0f);
  auto filter = oversizedLayer->filters().front();
  auto sampleBounds = filter->filterBounds(page, 1.0f, MapDirection::Reverse);
  auto outputBounds = filter->filterBounds(sampleBounds, 1.0f);
  EXPECT_LE(oversizedWidth, static_cast<size_t>(outputBounds.width()));
  EXPECT_LE(oversizedHeight, static_cast<size_t>(outputBounds.height()));
  EXPECT_EQ(oversizedRGB.size(), oversizedWidth * oversizedHeight * 3);
}

TGFX_TEST(PDFExportTest, TextLayerStyleAlignment) {
  ContextScope scope;
  auto* context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto root = Layer::Make();
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));

  auto addText = [&](float x, float y) {
    auto textLayer = TextLayer::Make();
    textLayer->setText("Hello");
    textLayer->setTextColor(Color::FromRGBA(60, 120, 200));
    textLayer->setFont(Font(typeface, 40.f));
    textLayer->setMatrix(Matrix::MakeTrans(x, y));
    root->addChild(textLayer);
    return textLayer;
  };

  // Col 0: TextLayer + DropShadowStyle (Below position)
  addText(50.f, 50.f)->setLayerStyles({DropShadowStyle::Make(5.f, 5.f, 3.f, 3.f, Color::Black())});

  // Col 1: TextLayer + InnerShadowStyle (Above position) — positioned so half is outside page.
  addText(350.f, 50.f)
      ->setLayerStyles({InnerShadowStyle::Make(3.f, 3.f, 3.f, 3.f, Color::Black())});

  // Col 2: TextLayer + NoiseStyle (Above position)
  addText(50.f, 150.f)
      ->setLayerStyles({NoiseStyle::MakeMono(8.f, 0.5f, Color::FromRGBA(255, 0, 0, 128), 42.f)});

  // Col 3: TextLayer + DropShadowStyle + NoiseStyle (Below + Above) — half outside page.
  addText(350.f, 150.f)
      ->setLayerStyles({DropShadowStyle::Make(5.f, 5.f, 3.f, 3.f, Color::Black()),
                        NoiseStyle::MakeMono(8.f, 0.5f, Color::FromRGBA(255, 0, 0, 128), 42.f)});

  // Export PDF with fixed page width so right-column text is half inside, half outside.
  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto bounds = root->getBounds(nullptr, true);
  float pageW = 400.f;
  float pageH = bounds.height() + 100.f;
  auto canvas = document->beginPage(pageW, pageH);
  canvas->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/TextLayerStyleAlignment"));

  // Render to surface for webp screenshot, matching page dimensions.
  auto surface = Surface::Make(context, static_cast<int>(pageW), static_cast<int>(pageH));
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear();
  surface->getCanvas()->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(surface->getCanvas());
  EXPECT_TRUE(Baseline::Compare(surface, "PDFExportTest/TextLayerStyleAlignment"));
}

TGFX_TEST(PDFExportTest, TextMultiNoiseTransforms) {
  ContextScope scope;
  auto* context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto root = Layer::Make();
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSerifSC-Regular.otf"));

  auto addText = [&](const std::string& text, const Matrix& matrix) {
    auto textLayer = TextLayer::Make();
    textLayer->setText(text);
    textLayer->setTextColor(Color::FromRGBA(60, 120, 200));
    textLayer->setFont(Font(typeface, 40.f));
    textLayer->setMatrix(matrix);
    textLayer->setAllowsEdgeAntialiasing(false);
    textLayer->setLayerStyles({NoiseStyle::MakeDuo(8.f, 1.f, Color::FromRGBA(200, 50, 50),
                                                   Color::FromRGBA(50, 200, 50), 42.f)});
    root->addChild(textLayer);
    return textLayer;
  };

  // Text 1: normal (translation only).
  addText("Hello", Matrix::MakeTrans(50.f, 50.f));

  // Text 2: rotated 30 degrees around its baseline origin.
  auto rotMatrix = Matrix::MakeTrans(50.f, 150.f);
  rotMatrix.preRotate(30.f, 50.f, 150.f);
  addText("Hello", rotMatrix);

  // Text 3: scaled 1.5x.
  auto scaleMatrix = Matrix::MakeTrans(50.f, 250.f);
  scaleMatrix.preScale(1.5f, 1.5f, 50.f, 250.f);
  addText("Hello", scaleMatrix);

  // Export PDF with 4x pixel density for noise patterns.
  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto bounds = root->getBounds(nullptr, true);
  constexpr float pdfDensity = 4.f;
  float pageW = bounds.width() + 100.f;
  float pageH = bounds.height() + 100.f;
  auto canvas = document->beginPage(pageW * pdfDensity, pageH * pdfDensity);
  canvas->scale(pdfDensity, pdfDensity);
  canvas->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/TextMultiNoiseTransforms"));

  // Render to surface for webp screenshot.
  auto surface = Surface::Make(context, static_cast<int>(bounds.width() + 100.f),
                               static_cast<int>(bounds.height() + 100.f));
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear();
  surface->getCanvas()->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(surface->getCanvas());
  EXPECT_TRUE(Baseline::Compare(surface, "PDFExportTest/TextMultiNoiseTransforms"));

  // Save the DuoNoise content image for a single text layer.
  auto noiseRoot = Layer::Make();
  auto noiseTextLayer = TextLayer::Make();
  noiseTextLayer->setText("Hello");
  noiseTextLayer->setTextColor(Color::White());
  noiseTextLayer->setFont(Font(typeface, 40.f));
  noiseTextLayer->setAllowsEdgeAntialiasing(false);
  noiseTextLayer->setLayerStyles({NoiseStyle::MakeDuo(8.f, 1.f, Color::FromRGBA(200, 50, 50),
                                                      Color::FromRGBA(50, 200, 50), 42.f)});
  noiseRoot->addChild(noiseTextLayer);
  auto noiseBounds = noiseRoot->getBounds(nullptr, true);
  auto noiseSurface = Surface::Make(context, static_cast<int>(noiseBounds.width() + 20.f),
                                    static_cast<int>(noiseBounds.height() + 20.f));
  ASSERT_TRUE(noiseSurface != nullptr);
  noiseSurface->getCanvas()->clear(Color::Black());
  noiseSurface->getCanvas()->translate(-noiseBounds.left + 10.f, -noiseBounds.top + 10.f);
  noiseRoot->draw(noiseSurface->getCanvas());
  EXPECT_TRUE(Baseline::Compare(noiseSurface, "PDFExportTest/DuoNoiseImage"));
}

TGFX_TEST(PDFExportTest, TextInnerShadow) {
  ContextScope scope;
  auto* context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto root = Layer::Make();
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoSansSC-Regular.otf"));
  ASSERT_TRUE(typeface != nullptr);
  Font font(typeface, 60.0f);

  // Text with InnerShadowStyle.
  auto textLayer = TextLayer::Make();
  textLayer->setText("text");
  textLayer->setTextColor(Color::FromRGBA(80, 160, 240));
  textLayer->setFont(font);
  textLayer->setLayerStyles({InnerShadowStyle::Make(3.f, 3.f, 3.f, 3.f, Color::Black())});
  root->addChild(textLayer);

  // Text with DuoNoiseStyle below.
  auto noiseTextLayer = TextLayer::Make();
  noiseTextLayer->setText("text");
  noiseTextLayer->setTextColor(Color::FromRGBA(80, 160, 240));
  noiseTextLayer->setFont(font);
  noiseTextLayer->setMatrix(Matrix::MakeTrans(0.f, 80.f));
  noiseTextLayer->setLayerStyles({NoiseStyle::MakeDuo(8.f, 1.f, Color::FromRGBA(200, 50, 50),
                                                      Color::FromRGBA(50, 200, 50), 42.f)});
  root->addChild(noiseTextLayer);

  auto bounds = root->getBounds(nullptr, true);

  // Export PDF with 4x pixel density.
  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  constexpr float pdfDensity = 4.f;
  float pageW = bounds.width() + 100.f;
  float pageH = bounds.height() + 100.f;
  auto canvas = document->beginPage(pageW * pdfDensity, pageH * pdfDensity);
  canvas->scale(pdfDensity, pdfDensity);
  canvas->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/TextInnerShadow"));

  // Render to surface for webp screenshot.
  auto surface = Surface::Make(context, static_cast<int>(bounds.width() + 100.f),
                               static_cast<int>(bounds.height() + 100.f));
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear();
  surface->getCanvas()->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(surface->getCanvas());
  EXPECT_TRUE(Baseline::Compare(surface, "PDFExportTest/TextInnerShadow"));
}

TGFX_TEST(PDFExportTest, ShapeNoiseStyle) {
  ContextScope scope;
  auto* context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto root = Layer::Make();
  auto noiseStyle = NoiseStyle::MakeMono(8.f, 0.5f, Color::FromRGBA(200, 50, 50, 128), 42.f);
  constexpr float ShapeW = 100.f;
  constexpr float ShapeH = 80.f;
  constexpr float GapX = 30.f;
  constexpr float GapY = 30.f;
  constexpr float Margin = 50.f;

  // Row 0: PathContent (custom bezier path)
  {
    Path path;
    path.moveTo(0, ShapeH * 0.5f);
    path.cubicTo(ShapeW * 0.25f, 0, ShapeW * 0.75f, ShapeH, ShapeW, ShapeH * 0.5f);
    path.close();
    auto layer = ShapeLayer::Make();
    layer->setPath(path);
    layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 160, 240)));
    layer->setMatrix(Matrix::MakeTrans(Margin, Margin));
    layer->setLayerStyles({noiseStyle});
    root->addChild(layer);
  }

  // Row 0 col 1: RectContent (addRect)
  {
    Path path;
    path.addRect(Rect::MakeWH(ShapeW, ShapeH));
    auto layer = ShapeLayer::Make();
    layer->setPath(path);
    layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 160, 240)));
    layer->setMatrix(Matrix::MakeTrans(Margin + static_cast<float>(1) * (ShapeW + GapX), Margin));
    layer->setLayerStyles({noiseStyle});
    root->addChild(layer);
  }

  // Row 0 col 2: RRectContent (addOval)
  {
    Path path;
    path.addOval(Rect::MakeWH(ShapeW, ShapeH));
    auto layer = ShapeLayer::Make();
    layer->setPath(path);
    layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 160, 240)));
    layer->setMatrix(Matrix::MakeTrans(Margin + static_cast<float>(2) * (ShapeW + GapX), Margin));
    layer->setLayerStyles({noiseStyle});
    root->addChild(layer);
  }

  // Row 1 col 0: ShapeContent (Shape::MakeFrom rect)
  {
    Path shapePath;
    shapePath.addRect(Rect::MakeWH(ShapeW, ShapeH));
    auto shape = Shape::MakeFrom(shapePath);
    auto layer = ShapeLayer::Make();
    layer->setShape(shape);
    layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(240, 160, 80)));
    layer->setMatrix(Matrix::MakeTrans(Margin, Margin + static_cast<float>(1) * (ShapeH + GapY)));
    layer->setLayerStyles({noiseStyle});
    root->addChild(layer);
  }

  // Row 1 col 1: ComposeContent (multiple sublayers in a container layer)
  {
    auto container = Layer::Make();
    Path rectPath;
    rectPath.addRect(Rect::MakeWH(ShapeW * 0.4f, ShapeH));
    auto sub1 = ShapeLayer::Make();
    sub1->setPath(rectPath);
    sub1->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 200, 120)));
    container->addChild(sub1);

    Path rectPath2;
    rectPath2.addRect(Rect::MakeXYWH(static_cast<float>(ShapeW * 0.6), 0.f,
                                     static_cast<float>(ShapeW * 0.4), ShapeH));
    auto sub2 = ShapeLayer::Make();
    sub2->setPath(rectPath2);
    sub2->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 200, 120)));
    container->addChild(sub2);

    container->setMatrix(Matrix::MakeTrans(Margin + static_cast<float>(1) * (ShapeW + GapX),
                                           Margin + static_cast<float>(1) * (ShapeH + GapY)));
    container->setLayerStyles({noiseStyle});
    root->addChild(container);
  }

  // Row 1 col 2: MatrixContent (rotated layer)
  {
    Path path;
    path.addRRect(RRect::MakeRectXY(Rect::MakeWH(ShapeW, ShapeH), 10.f, 10.f));
    auto layer = ShapeLayer::Make();
    layer->setPath(path);
    layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(180, 80, 200)));
    auto matrix =
        Matrix::MakeTrans(Margin + static_cast<float>(2) * (ShapeW + GapX) + ShapeW * 0.5f,
                          Margin + static_cast<float>(1) * (ShapeH + GapY) + ShapeH * 0.5f);
    matrix.preRotate(15.f);
    matrix.preTranslate(-ShapeW * 0.5f, -ShapeH * 0.5f);
    layer->setMatrix(matrix);
    layer->setLayerStyles({noiseStyle});
    root->addChild(layer);
  }

  auto bounds = root->getBounds(nullptr, true);

  // Export PDF.
  auto PDFStream = MemoryWriteStream::Make();
  auto document = PDFDocument::Make(PDFStream, context, PDFMetadata());
  auto canvas = document->beginPage(bounds.width() + 100.f, bounds.height() + 100.f);
  canvas->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(canvas);
  document->endPage();
  document->close();
  PDFStream->flush();

  EXPECT_TRUE(ComparePDF(PDFStream, "PDFTest/ShapeNoiseStyle"));

  // Render to surface for webp screenshot.
  auto surface = Surface::Make(context, static_cast<int>(bounds.width() + 100.f),
                               static_cast<int>(bounds.height() + 100.f));
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear();
  surface->getCanvas()->translate(-bounds.left + 50.f, -bounds.top + 50.f);
  root->draw(surface->getCanvas());
  EXPECT_TRUE(Baseline::Compare(surface, "PDFExportTest/ShapeNoiseStyle"));
}

namespace {

static Path ExportRuleTestRing(PathFillType rule) {
  Path path = {};
  path.addRect(Rect::MakeLTRB(0.0f, 0.0f, 100.0f, 100.0f));
  path.addRect(Rect::MakeLTRB(20.0f, 20.0f, 80.0f, 80.0f));
  path.setFillType(rule);
  return path;
}

static std::string ReadTestCharProc(const std::string& pdf, const std::string& glyphName) {
  auto dictionary = pdf.find("/CharProcs");
  if (dictionary == std::string::npos) {
    return {};
  }
  auto reference = pdf.find("/" + glyphName + " ", dictionary);
  if (reference == std::string::npos) {
    return {};
  }
  std::istringstream input(pdf.substr(reference + glyphName.size() + 2));
  int object = 0;
  if (!(input >> object) || object <= 0) {
    return {};
  }
  auto objectStart = pdf.find("\n" + std::to_string(object) + " 0 obj");
  if (objectStart == std::string::npos) {
    return {};
  }
  auto objectEnd = pdf.find("endobj", objectStart);
  auto streamStart = pdf.find("stream\n", objectStart);
  auto streamEnd = pdf.find("endstream", streamStart);
  if (objectEnd == std::string::npos || streamStart == std::string::npos ||
      streamEnd == std::string::npos || streamEnd > objectEnd) {
    return {};
  }
  return pdf.substr(streamStart + 7, streamEnd - streamStart - 7);
}

}  // namespace

TGFX_TEST(PDFExportTest, Type3CharProcUsesActualGlyphFillRule) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  PathTypefaceBuilder builder(100);
  ASSERT_NE(builder.addGlyph(ExportRuleTestRing(PathFillType::Winding), 100.0f, 'A'), 0);
  ASSERT_NE(builder.addGlyph(ExportRuleTestRing(PathFillType::EvenOdd), 100.0f, 'B'), 0);
  ASSERT_NE(builder.addGlyph(ExportRuleTestRing(PathFillType::InverseWinding), 100.0f, 'C'), 0);
  // PDF reserves glyph zero when calculating the resource range. Keep an unused trailing glyph
  // so all requested glyphs lie inside that range for a custom typeface.
  ASSERT_NE(builder.addGlyph(ExportRuleTestRing(PathFillType::Winding), 100.0f, 'D'), 0);
  auto typeface = builder.detach();
  ASSERT_TRUE(typeface != nullptr);
  auto stream = MemoryWriteStream::Make();
  PDFMetadata metadata = {};
  metadata.compressionLevel = PDFMetadata::CompressionLevel::None;
  auto document = PDFDocument::Make(stream, context, metadata);
  ASSERT_TRUE(document != nullptr);
  auto impl = static_cast<PDFDocumentImpl*>(document.get());
  document->beginPage(240.0f, 120.0f);
  auto strike = PDFStrike::Make(impl, Font(typeface, 100.0f));
  ASSERT_TRUE(strike != nullptr);
  auto font = strike->getFontResource(1);
  ASSERT_TRUE(font != nullptr);
  font->noteGlyphUsage(1);
  font->noteGlyphUsage(2);
  font->noteGlyphUsage(3);
  document->endPage();
  document->close();
  auto pdf = stream->readString();
  ASSERT_NE(pdf.find("/Subtype /Type3"), std::string::npos);
  EXPECT_NE(pdf.find("/ToUnicode"), std::string::npos);
  auto winding = ReadTestCharProc(pdf, "g1");
  auto parity = ReadTestCharProc(pdf, "g2");
  auto inverse = ReadTestCharProc(pdf, "g3");
  ASSERT_FALSE(winding.empty());
  ASSERT_FALSE(parity.empty());
  ASSERT_FALSE(inverse.empty());
  EXPECT_NE(winding.find("\nf\n"), std::string::npos);
  EXPECT_EQ(winding.find("\nf*\n"), std::string::npos);
  EXPECT_NE(parity.find("\nf*\n"), std::string::npos);
  EXPECT_NE(inverse.find(" d1\n"), std::string::npos);
  EXPECT_EQ(inverse.find("\nf\n"), std::string::npos);
  EXPECT_EQ(inverse.find("\nf*\n"), std::string::npos);
}

}  // namespace tgfx
