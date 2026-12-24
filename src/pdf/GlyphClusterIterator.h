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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>
#include "tgfx/core/GlyphRun.h"

namespace tgfx {

struct GlyphCluster {
  size_t begin = 0;
  size_t end = 0;
  std::string_view text = {};
};

class GlyphClusterIterator {
 public:
  explicit GlyphClusterIterator(const GlyphRun& glyphRun, bool allowSourceOrder = true)
      : glyphCount(glyphRun.glyphCount), runText(glyphRun.runText) {
    if (runText == nullptr || runText->text.empty()) {
      runText = nullptr;
      return;
    }
    if (!runText->clusters.empty() && runText->clusters.size() != glyphCount) {
      runText = nullptr;
      return;
    }
    if (runText->clusters.empty() || !runText->emitClustersInSourceOrder) {
      return;
    }
    const auto& clusters = runText->clusters;
    if (std::is_sorted(clusters.begin(), clusters.end())) {
      return;
    }
    if (!allowSourceOrder) {
      if (!std::is_sorted(clusters.rbegin(), clusters.rend())) {
        mode = Mode::StaticMappingOnly;
      }
      return;
    }
    prepareSourceOrder();
  }

  bool next(GlyphCluster* cluster) {
    if (cluster == nullptr) {
      return false;
    }
    if (mode == Mode::SourceOrder) {
      if (index >= sourceOrderSpans.size()) {
        return false;
      }
      const auto& span = sourceOrderSpans[index];
      const auto offset = static_cast<size_t>(span.offset);
      const auto textEnd = index + 1 < sourceOrderSpans.size()
                               ? static_cast<size_t>(sourceOrderSpans[index + 1].offset)
                               : runText->text.size();
      ++index;
      const auto* textData = runText->text.data() + offset;
      *cluster = {span.begin, span.end, std::string_view(textData, textEnd - offset)};
      return true;
    }
    if (index >= glyphCount) {
      return false;
    }
    if (mode == Mode::StaticMappingOnly) {
      const auto begin = index;
      index = clusterGroupEnd(index);
      *cluster = {begin, index, {}};
      return true;
    }
    if (runText == nullptr) {
      *cluster = {index, index + 1, {}};
      ++index;
      return true;
    }
    if (runText->clusters.empty()) {
      *cluster = {index, glyphCount, runText->text};
      index = glyphCount;
      return true;
    }
    const auto offset = runText->clusters[index];
    const auto begin = index;
    const auto end = clusterGroupEnd(index);
    const auto textSize = runText->text.size();
    size_t textEnd = textSize;
    if (end < glyphCount && runText->clusters[end] > offset) {
      textEnd = runText->clusters[end];
    } else if (index > 0 && runText->clusters[index - 1] > offset) {
      textEnd = runText->clusters[index - 1];
    }
    index = end;
    std::string_view text = {};
    if (offset < textSize && textEnd <= textSize && textEnd > offset) {
      text = std::string_view(runText->text.data() + offset, textEnd - offset);
    }
    *cluster = {begin, end, text};
    return true;
  }

 private:
  enum class Mode {
    Default,
    SourceOrder,
    StaticMappingOnly,
  };

  struct SourceSpan {
    size_t begin = 0;
    size_t end = 0;
    uint32_t offset = 0;

    bool operator<(const SourceSpan& other) const {
      return offset < other.offset;
    }
  };

  size_t clusterGroupEnd(size_t begin) const {
    const auto offset = runText->clusters[begin];
    size_t end = begin + 1;
    while (end < glyphCount && runText->clusters[end] == offset) {
      ++end;
    }
    return end;
  }

  void prepareSourceOrder() {
    std::vector<SourceSpan> spans;
    for (size_t glyphIndex = 0; glyphIndex < glyphCount;) {
      const auto end = clusterGroupEnd(glyphIndex);
      spans.push_back({glyphIndex, end, runText->clusters[glyphIndex]});
      glyphIndex = end;
    }
    std::sort(spans.begin(), spans.end());
    sourceOrderSpans = std::move(spans);
    mode = Mode::SourceOrder;
  }

  size_t glyphCount = 0;
  const RunText* runText = nullptr;
  size_t index = 0;
  Mode mode = Mode::Default;
  std::vector<SourceSpan> sourceOrderSpans = {};
};

}  // namespace tgfx
