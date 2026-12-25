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

#include "PDFGraphicStackState.h"
#include "core/ClipStack.h"
#include "core/utils/Log.h"
#include "pdf/PDFUtils.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/PathTypes.h"
#include "tgfx/core/WriteStream.h"

namespace tgfx {

namespace {
void EmitPDFColor(Color color, const std::shared_ptr<WriteStream>& result) {
  DEBUG_ASSERT(color.alpha == 1);  // We handle alpha elsewhere.
  PDFUtils::AppendColorComponent(color.red, result);
  result->writeText(" ");
  PDFUtils::AppendColorComponent(color.green, result);
  result->writeText(" ");
  PDFUtils::AppendColorComponent(color.blue, result);
  result->writeText(" ");
}

void AppendClip(const ClipStack& clip, const Rect& pageRect,
                const std::shared_ptr<MemoryWriteStream>& stream) {
  // PDF does not support anti-aliasing for clipping regions.
  auto clipPath = PDFGraphicStackState::GetClipPath(clip, pageRect);
  if (clipPath.isEmpty()) {
    return;
  }
  if (clipPath.isRect()) {
    auto bound = clipPath.getBounds();
    PDFUtils::AppendRectangle(bound, stream);
    stream->writeText("W* n\n");
  } else {
    PDFUtils::EmitPath(clipPath, false, stream);
    auto clipFill = clipPath.getFillType();
    if (clipFill == PathFillType::EvenOdd) {
      stream->writeText("W* n\n");
    } else {
      stream->writeText("W n\n");
    }
  }
}

Path MakeEmptyClipPath() {
  Path emptyClip = {};
  emptyClip.addRect(Rect::MakeWH(0, 0));
  return emptyClip;
}

}  // namespace

////////////////////////////////////////////////////////////////////////////////

Path PDFGraphicStackState::GetClipPath(const ClipStack& clip, const Rect& pageRect) {
  if (clip.state() == ClipState::WideOpen) {
    return Path();
  }
  if (clip.state() == ClipState::Empty) {
    return MakeEmptyClipPath();
  }
  auto clipPath = clip.getClipPath();
  if (clipPath.isInverseFillType()) {
    // An empty inverse path keeps the whole plane, so it imposes no clipping.
    if (clipPath.isEmpty()) {
      return Path();
    }
    Path restrictedPath = {};
    restrictedPath.addRect(pageRect);
    if (!restrictedPath.addPath(clipPath, PathOp::Intersect) || restrictedPath.isEmpty() ||
        restrictedPath.isInverseFillType()) {
      // W/W* cannot express an inverse or empty keep region, so emit an empty clip.
      return MakeEmptyClipPath();
    }
    return restrictedPath;
  }
  if (clipPath.isEmpty()) {
    return MakeEmptyClipPath();
  }
  return clipPath;
}

void PDFGraphicStackState::updateMatrixClip(const Matrix& matrix, const ClipStack& clip,
                                            const Rect& pageRect) {
  if (clip.state() == ClipState::Empty) {
    return;
  }
  if (currentEntry()->clip.isSame(clip) && currentEntry()->matrix == matrix) {
    return;
  }
  while (stackDepth > 0) {
    pop();
    if (currentEntry()->clip.isSame(clip) && currentEntry()->matrix == matrix) {
      return;
    }
  }

  push();
  this->currentEntry()->clip = clip;
  this->currentEntry()->matrix = matrix;
  AppendClip(clip, pageRect, contentStream);
}

void PDFGraphicStackState::updateEntryMatrix(const Matrix& matrix) {
  if (matrix == currentEntry()->entryMatrix) {
    return;
  }

  if (!currentEntry()->entryMatrix.isIdentity()) {
    DEBUG_ASSERT(stackDepth > 0);
    const auto& currentEntry = entries[stackDepth];
    const auto& previousEntry = entries[stackDepth - 1];
    ASSERT(currentEntry.clip.isSame(previousEntry.clip) &&
           currentEntry.matrix == previousEntry.matrix);
    pop();
    DEBUG_ASSERT(this->currentEntry()->entryMatrix.isIdentity());
  }

  if (matrix.isIdentity()) {
    return;
  }

  push();
  PDFUtils::AppendTransform(matrix, contentStream);
  currentEntry()->entryMatrix = matrix;
}

void PDFGraphicStackState::updateDrawingState(const PDFGraphicStackState::Entry& state,
                                              const PDFIndirectReference& ref) {
  // PDF treats a shader as a color, so we only set one or the other.
  if (state.shaderIndex >= 0) {
    if (state.shaderIndex != currentEntry()->shaderIndex) {
      PDFUtils::ApplyPattern(state.shaderIndex, contentStream);
      currentEntry()->shaderIndex = state.shaderIndex;
    }
  } else if (state.color != currentEntry()->color || currentEntry()->shaderIndex >= 0) {
    if (ref) {
      contentStream->writeText("/CS CS\n");
      EmitPDFColor(state.color, contentStream);
      contentStream->writeText("SC\n");
      contentStream->writeText("/CS cs\n");
      EmitPDFColor(state.color, contentStream);
      contentStream->writeText("sc\n");
    } else {
      EmitPDFColor(state.color, contentStream);
      contentStream->writeText("RG ");
      EmitPDFColor(state.color, contentStream);
      contentStream->writeText("rg\n");
    }
    currentEntry()->color = state.color;
    currentEntry()->shaderIndex = -1;
  }

  if (state.graphicStateIndex != currentEntry()->graphicStateIndex) {
    PDFUtils::ApplyGraphicState(state.graphicStateIndex, contentStream);
    currentEntry()->graphicStateIndex = state.graphicStateIndex;
  }

  if (state.textScaleX != 0) {
    if (state.textScaleX != currentEntry()->textScaleX) {
      float pdfScale = state.textScaleX * 100;
      PDFUtils::AppendFloat(pdfScale, contentStream);
      contentStream->writeText(" Tz\n");
      currentEntry()->textScaleX = state.textScaleX;
    }
  }
}

void PDFGraphicStackState::push() {
  DEBUG_ASSERT(stackDepth < MaxStackDepth);
  contentStream->writeText("q\n");
  ++stackDepth;
  entries[stackDepth] = entries[stackDepth - 1];
}

void PDFGraphicStackState::pop() {
  DEBUG_ASSERT(stackDepth > 0);
  contentStream->writeText("Q\n");
  entries[stackDepth] = PDFGraphicStackState::Entry();
  --stackDepth;
}

void PDFGraphicStackState::drainStack() {
  if (contentStream) {
    while (stackDepth) {
      this->pop();
    }
  }
  DEBUG_ASSERT(stackDepth == 0);
}

}  // namespace tgfx
