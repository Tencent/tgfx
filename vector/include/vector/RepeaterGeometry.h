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

#include <cstddef>
#include <cstdint>

namespace tgfx::evaluation {

// Slot 0 is the bottommost copy in draw order.
enum class RepeaterOrder : uint8_t { BelowOriginal, AboveOriginal };

enum class RepeaterCopiesKind : uint8_t { Invalid, Negative, Zero, Positive };

struct RepeaterCopiesPlan {
  RepeaterCopiesKind kind = RepeaterCopiesKind::Invalid;
  // ceil(copies) when Positive; zero otherwise. Always within the int range.
  int count = 0;
};

// Validates copies and computes ceil(copies) before any caller expands or allocates copies.
RepeaterCopiesPlan ResolveRepeaterCopies(double copies);

struct RepeaterDrawOrder {
  int count = 0;
  int first = 0;
  int step = 1;

  int CopyIndexAt(int slot) const {
    return first + slot * step;
  }
};

RepeaterDrawOrder RepeaterDrawOrderFor(RepeaterOrder order, int count);

enum class RepeaterCopyState : uint8_t {
  // Existing copy with finite transform and alpha.
  Ready,
  // copyIndex >= copies, or zero copies: callers hide it (SVG alpha 0).
  Absent,
  // Negative copies: runtime leaves the unrepeated scope untouched; SVG dynamic tracks reject it.
  NoOp,
  // Non-finite input or derived transform/alpha.
  Invalid,
};

struct RepeaterCopyValues {
  float copies = 3.0f;
  float offset = 0.0f;
  float anchorX = 0.0f;
  float anchorY = 0.0f;
  float positionX = 100.0f;
  float positionY = 100.0f;
  float rotation = 0.0f;
  float scaleX = 1.0f;
  float scaleY = 1.0f;
  float startAlpha = 1.0f;
  float endAlpha = 1.0f;
};

struct RepeaterCopyPose {
  float progress = 0.0f;
  float scaleX = 1.0f;
  float scaleY = 1.0f;
  float rotation = 0.0f;
  // Outer translation: anchor + position * progress.
  float translationX = 0.0f;
  float translationY = 0.0f;
  float anchorX = 0.0f;
  float anchorY = 0.0f;
  // Transform order: translate(translation), rotate(rotation), scale(scale), translate(-anchor).
  float a = 1.0f;
  float b = 0.0f;
  float c = 0.0f;
  float d = 1.0f;
  float tx = 0.0f;
  float ty = 0.0f;
};

struct RepeaterCopyResult {
  RepeaterCopiesPlan copies = {};
  RepeaterCopyState state = RepeaterCopyState::Invalid;
  float alpha = 0.0f;
  RepeaterCopyPose pose = {};
};

bool RepeaterCopyValuesAreFinite(const RepeaterCopyValues& values);
RepeaterCopyResult EvaluateRepeaterCopy(const RepeaterCopyValues& values, size_t copyIndex);

// Evaluates copies in draw order for a validated positive count. Invalid, absent and no-op
// copies are skipped; each Ready copy is delivered to host->visitCopy(copy, copyIndex). The host
// owns allocation, accounting and copy construction.
template <typename Host>
void VisitRepeaterCopies(const RepeaterCopyValues& values, RepeaterOrder order, int count,
                         Host* host) {
  if (host == nullptr || count <= 0) {
    return;
  }
  const RepeaterDrawOrder drawOrder = RepeaterDrawOrderFor(order, count);
  for (int slot = 0; slot < drawOrder.count; ++slot) {
    const int copyIndex = drawOrder.CopyIndexAt(slot);
    const RepeaterCopyResult copy = EvaluateRepeaterCopy(values, static_cast<size_t>(copyIndex));
    if (copy.state != RepeaterCopyState::Ready) {
      continue;
    }
    host->visitCopy(copy, static_cast<size_t>(copyIndex));
  }
}

// Rebinds every source binding through host->rebindBinding(binding, outBindings) into a freshly
// cleared and reserved target list. Returns false without writing further bindings when the host
// or target is null, the source exceeds the target capacity, or the host rejects a binding. Hosts
// that keep unmatched bindings report true and append the original binding unchanged.
template <typename SourceBindings, typename TargetBindings, typename Host>
bool RebindRepeaterCopyBindings(const SourceBindings& source, TargetBindings* target, Host* host) {
  if (host == nullptr || target == nullptr || source.size() > target->max_size()) {
    return false;
  }
  target->clear();
  target->reserve(source.size());
  for (const auto& binding : source) {
    if (!host->rebindBinding(binding, target)) {
      return false;
    }
  }
  return true;
}

struct RepeaterCopyAlphaValues {
  double copies = 3.0;
  double offset = 0.0;
  double startAlpha = 1.0;
  double endAlpha = 1.0;
};

struct RepeaterCopyAlphaResult {
  RepeaterCopiesPlan copies = {};
  RepeaterCopyState state = RepeaterCopyState::Invalid;
  double alpha = 0.0;
};

// Evaluates one copy's normalized alpha factor at a single point. Absent copies yield 0.
RepeaterCopyAlphaResult EvaluateRepeaterCopyAlpha(const RepeaterCopyAlphaValues& values,
                                                  size_t copyIndex);

template <typename Value>
struct RepeaterCopyProgress {
  Value index = static_cast<Value>(0);
  Value progress = static_cast<Value>(0);
};

// Value is a scalar or an expression handle; Ops supplies constant and arithmetic operations.
template <typename Value, typename Ops>
RepeaterCopyProgress<Value> BuildRepeaterCopyProgress(Ops* ops, size_t copyIndex, Value offset) {
  RepeaterCopyProgress<Value> result = {};
  result.index = ops->constant(static_cast<double>(copyIndex));
  result.progress = ops->add(result.index, offset);
  return result;
}

// The single alpha formula shared by scalar evaluation and the SVG expression builder.
template <typename Value, typename Ops>
Value BuildRepeaterCopyAlphaFormula(Ops* ops, Value copies, Value offset, Value startAlpha,
                                    Value endAlpha, size_t copyIndex) {
  RepeaterCopyProgress<Value> progress = BuildRepeaterCopyProgress(ops, copyIndex, offset);
  Value count = ops->ceil(copies);
  Value ratio = ops->divide(progress.progress, count);
  Value delta = ops->subtract(endAlpha, startAlpha);
  Value alpha = ops->add(startAlpha, ops->multiply(delta, ratio));
  Value fractional = ops->multiply(alpha, ops->subtract(copies, progress.index));
  Value nextIndex = ops->constant(static_cast<double>(copyIndex) + 1.0);
  Value lastDistance = ops->abs(ops->subtract(count, nextIndex));
  alpha = ops->select(ops->subtract(ops->constant(0.5), lastDistance), fractional, alpha);
  return ops->select(ops->subtract(progress.index, copies), ops->constant(0.0), alpha);
}

template <typename Value>
struct RepeaterCopyTransformTerms {
  Value translationX = static_cast<Value>(0);
  Value translationY = static_cast<Value>(0);
  Value rotation = static_cast<Value>(0);
  Value scaleX = static_cast<Value>(1);
  Value scaleY = static_cast<Value>(1);
  Value anchorX = static_cast<Value>(0);
  Value anchorY = static_cast<Value>(0);
};

// The single scale/rotation/translation/anchor combination shared by scalar and SVG evaluation.
template <typename Value, typename Ops>
RepeaterCopyTransformTerms<Value> BuildRepeaterCopyTransformTerms(Ops* ops, Value anchorX,
                                                                  Value anchorY, Value positionX,
                                                                  Value positionY, Value rotation,
                                                                  Value scaleX, Value scaleY,
                                                                  Value progress) {
  RepeaterCopyTransformTerms<Value> terms = {};
  terms.translationX = ops->add(ops->multiply(positionX, progress), anchorX);
  terms.translationY = ops->add(ops->multiply(positionY, progress), anchorY);
  terms.rotation = ops->multiply(rotation, progress);
  terms.scaleX = ops->power(scaleX, progress);
  terms.scaleY = ops->power(scaleY, progress);
  terms.anchorX = anchorX;
  terms.anchorY = anchorY;
  return terms;
}

// Emits the transform in its fixed application order through Sink (which supplies translate,
// rotate, scale and negate): translate(translation), rotate(rotation), scale(scale),
// translate(-anchor).
template <typename Value, typename Sink>
void EmitRepeaterCopyTransform(const RepeaterCopyTransformTerms<Value>& terms, Sink* sink) {
  sink->translate(terms.translationX, terms.translationY);
  sink->rotate(terms.rotation);
  sink->scale(terms.scaleX, terms.scaleY);
  Value backX = sink->negate(terms.anchorX);
  Value backY = sink->negate(terms.anchorY);
  sink->translate(backX, backY);
}

}  // namespace tgfx::evaluation
