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

#include "tgfx/core/TextBlobBuilder.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_set>
#include <utility>
#include "core/GlyphTransform.h"
#include "core/RunRecord.h"
#include "core/utils/StrictUTF8.h"
#include "tgfx/core/TextBlob.h"

namespace tgfx {

static size_t AlignedBlobHeaderSize() {
  size_t size = sizeof(TextBlob);
  size_t alignment = alignof(RunRecord);
  return (size + alignment - 1) & ~(alignment - 1);
}

static bool ValidateRunText(const RunText& runText, size_t glyphCount) {
  const auto& text = runText.text;
  const auto& clusters = runText.clusters;
  if (text.empty() || static_cast<uint64_t>(text.size()) > UINT32_MAX) {
    return false;
  }
  const char* cursor = text.data();
  const char* end = cursor + text.size();
  while (cursor < end) {
    if (NextStrictUTF8(&cursor, end) < 0) {
      return false;
    }
  }
  if (clusters.empty()) {
    return !runText.emitClustersInSourceOrder;
  }
  if (clusters.size() != glyphCount) {
    return false;
  }
  bool nonDecreasing = true;
  bool nonIncreasing = true;
  uint32_t minOffset = UINT32_MAX;
  for (size_t i = 0; i < clusters.size(); i++) {
    const auto offset = clusters[i];
    if (static_cast<size_t>(offset) >= text.size()) {
      return false;
    }
    if ((static_cast<uint8_t>(text[offset]) & 0xC0) == 0x80) {
      return false;
    }
    if (offset < minOffset) {
      minOffset = offset;
    }
    if (i > 0) {
      const auto previous = clusters[i - 1];
      if (offset < previous) {
        nonDecreasing = false;
      } else if (offset > previous) {
        nonIncreasing = false;
      }
    }
  }
  if (minOffset != 0) {
    return false;
  }
  if (nonDecreasing || nonIncreasing) {
    return true;
  }
  if (!runText.emitClustersInSourceOrder) {
    return false;
  }
  // Arbitrary cluster order is valid only when each offset forms one contiguous glyph group.
  std::unordered_set<uint32_t> endedOffsets;
  for (size_t i = 1; i < clusters.size(); i++) {
    const auto offset = clusters[i];
    const auto previous = clusters[i - 1];
    if (offset == previous) {
      continue;
    }
    endedOffsets.insert(previous);
    if (endedOffsets.find(offset) != endedOffsets.end()) {
      return false;
    }
  }
  return true;
}

TextBlobBuilder::TextBlobBuilder() = default;

TextBlobBuilder::~TextBlobBuilder() {
  freeStorage();
}

void TextBlobBuilder::reset() {
  storage = nullptr;
  storageSize = 0;
  storageUsed = 0;
  runCount = 0;
  lastRunOffset = 0;
  previousRunOffset = 0;
  currentBuffer = {};
  delete userBounds;
  userBounds = nullptr;
  runTextData.clear();
  pendingRunText.text.clear();
  pendingRunText.clusters.clear();
  pendingRunText.emitClustersInSourceOrder = false;
  pendingRunTextActive = false;
  mergeGlyphs.clear();
  mergePositions.clear();
}

void TextBlobBuilder::freeStorage() {
  if (storage) {
    auto headerSize = AlignedBlobHeaderSize();
    auto* ptr = storage + headerSize;
    for (size_t i = 0; i < runCount; i++) {
      auto* run = reinterpret_cast<RunRecord*>(ptr);
      size_t runSize = run->storageSize();
      run->~RunRecord();
      ptr += runSize;
    }
    free(storage);
  }
  reset();
}

void TextBlobBuilder::reserve(size_t size) {
  if (storageUsed + size <= storageSize) {
    return;
  }
  if (runCount == 0 && storageUsed == 0) {
    storageUsed = AlignedBlobHeaderSize();
  }
  size_t newSize = storageSize == 0 ? 128 : storageSize;
  while (newSize < storageUsed + size) {
    newSize *= 2;
  }
  auto* newStorage = static_cast<uint8_t*>(realloc(storage, newSize));
  storage = newStorage;
  storageSize = newSize;
}

RunRecord* TextBlobBuilder::lastRun() {
  if (lastRunOffset == 0 && runCount == 0) {
    return nullptr;
  }
  return reinterpret_cast<RunRecord*>(storage + lastRunOffset);
}

void TextBlobBuilder::DeleteTextBlob(TextBlob* blob) {
  blob->~TextBlob();
  TextBlob::operator delete(blob);
}

bool TextBlobBuilder::tryMergeLastRun() {
  if (runCount < 2 || previousRunOffset == 0) {
    return false;
  }
  if (!runTextData.empty() &&
      (!runTextData[runCount - 1].text.empty() || !runTextData[runCount - 2].text.empty())) {
    return false;
  }
  auto* run = lastRun();
  auto* previous = reinterpret_cast<RunRecord*>(storage + previousRunOffset);
  if (previous->font != run->font || previous->positioning != run->positioning) {
    return false;
  }
  // Default positioning cannot be merged (different x starting positions)
  if (run->positioning == GlyphPositioning::Default) {
    return false;
  }
  if (run->positioning == GlyphPositioning::Horizontal && previous->offset.y != run->offset.y) {
    return false;
  }
  if (run->glyphCount > UINT32_MAX - previous->glyphCount) {
    return false;
  }
  const auto glyphCount = run->glyphCount;
  const auto previousGlyphCount = previous->glyphCount;
  const auto scalars = ScalarsPerGlyph(run->positioning);
  const auto previousOffset = previousRunOffset;
  const size_t mergedSize = RunRecord::StorageSize(
      static_cast<size_t>(previousGlyphCount) + glyphCount, previous->positioning);
  if (mergedSize > storageUsed - previousOffset) {
    return false;
  }
  mergeGlyphs.assign(run->glyphBuffer(), run->glyphBuffer() + glyphCount);
  if (scalars > 0) {
    mergePositions.assign(run->posBuffer(),
                          run->posBuffer() + static_cast<size_t>(glyphCount) * scalars);
  } else {
    mergePositions.clear();
  }
  // The expanded previous run overlaps the trailing record, so preserve its arrays and destroy
  // its Font before growing the previous record in place.
  run->~RunRecord();
  previous->grow(glyphCount);
  memcpy(previous->glyphBuffer() + previousGlyphCount, mergeGlyphs.data(),
         static_cast<size_t>(glyphCount) * sizeof(GlyphID));
  if (scalars > 0) {
    memcpy(previous->posBuffer() + static_cast<size_t>(previousGlyphCount) * scalars,
           mergePositions.data(), static_cast<size_t>(glyphCount) * scalars * sizeof(float));
  }
  storageUsed = previousOffset + mergedSize;
  lastRunOffset = previousOffset;
  previousRunOffset = 0;
  runCount--;
  if (!runTextData.empty()) {
    runTextData.pop_back();
  }
  return true;
}

void TextBlobBuilder::commitPendingRunText() {
  if (!pendingRunTextActive) {
    return;
  }
  pendingRunTextActive = false;
  auto* run = lastRun();
  if (ValidateRunText(pendingRunText, run->glyphCount)) {
    if (runTextData.size() != runCount) {
      runTextData.resize(runCount);
    }
    auto& target = runTextData.back();
    target = std::move(pendingRunText);
    pendingRunText.text.clear();
    pendingRunText.clusters.clear();
    pendingRunText.emitClustersInSourceOrder = false;
    return;
  }
  pendingRunText.text.clear();
  pendingRunText.clusters.clear();
  pendingRunText.emitClustersInSourceOrder = false;
  tryMergeLastRun();
}

const TextBlobBuilder::RunBuffer& TextBlobBuilder::allocRunInternal(const Font& font,
                                                                    size_t glyphCount,
                                                                    GlyphPositioning positioning,
                                                                    Point offset) {
  commitPendingRunText();
  if (glyphCount == 0) {
    currentBuffer = {};
    return currentBuffer;
  }
  size_t runSize = RunRecord::StorageSize(glyphCount, positioning);
  reserve(runSize);
  previousRunOffset = runCount == 0 ? 0 : lastRunOffset;
  lastRunOffset = storageUsed;
  auto* run = new (storage + storageUsed)
      RunRecord{font, positioning, static_cast<uint32_t>(glyphCount), offset};
  storageUsed += runSize;
  runCount++;
  if (!runTextData.empty()) {
    runTextData.emplace_back();
  }
  currentBuffer.glyphs = run->glyphBuffer();
  auto scalars = ScalarsPerGlyph(positioning);
  if (scalars > 0) {
    currentBuffer.positions = run->posBuffer();
  } else {
    currentBuffer.positions = nullptr;
  }
  pendingRunText.text.clear();
  pendingRunText.clusters.clear();
  pendingRunText.emitClustersInSourceOrder = false;
  pendingRunTextActive = true;
  currentBuffer.runText = &pendingRunText;
  return currentBuffer;
}

const TextBlobBuilder::RunBuffer& TextBlobBuilder::allocRun(const Font& font, size_t glyphCount,
                                                            float x, float y) {
  return allocRunInternal(font, glyphCount, GlyphPositioning::Default, Point::Make(x, y));
}

const TextBlobBuilder::RunBuffer& TextBlobBuilder::allocRunPosH(const Font& font, size_t glyphCount,
                                                                float y) {
  return allocRunInternal(font, glyphCount, GlyphPositioning::Horizontal, Point::Make(0.0f, y));
}

const TextBlobBuilder::RunBuffer& TextBlobBuilder::allocRunPos(const Font& font,
                                                               size_t glyphCount) {
  return allocRunInternal(font, glyphCount, GlyphPositioning::Point, Point::Zero());
}

const TextBlobBuilder::RunBuffer& TextBlobBuilder::allocRunRSXform(const Font& font,
                                                                   size_t glyphCount) {
  return allocRunInternal(font, glyphCount, GlyphPositioning::RSXform, Point::Zero());
}

const TextBlobBuilder::RunBuffer& TextBlobBuilder::allocRunMatrix(const Font& font,
                                                                  size_t glyphCount) {
  return allocRunInternal(font, glyphCount, GlyphPositioning::Matrix, Point::Zero());
}

void TextBlobBuilder::setBounds(const Rect& bounds) {
  if (userBounds == nullptr) {
    userBounds = new Rect(bounds);
  } else {
    *userBounds = bounds;
  }
}

std::shared_ptr<TextBlob> TextBlobBuilder::build() {
  commitPendingRunText();
  if (runCount == 0 || storageUsed == 0) {
    freeStorage();
    return nullptr;
  }

  lastRun()->setLast();

  TextBlob* blob = nullptr;
  if (userBounds != nullptr) {
    blob = new (storage) TextBlob(runCount, *userBounds);
  } else {
    blob = new (storage) TextBlob(runCount);
  }

  auto result = std::shared_ptr<TextBlob>(blob, DeleteTextBlob);

  if (!runTextData.empty()) {
    if (runTextData.size() != runCount) {
      runTextData.resize(runCount);
    }
    blob->runTextData = std::move(runTextData);
  }

  reset();

  return result;
}

}  // namespace tgfx
