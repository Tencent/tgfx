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

#include "geometry_evaluation/RepeaterGeometry.h"
#include <cmath>
#include <limits>

namespace tgfx::evaluation {
namespace {

constexpr float FloatNearlyZero = 1.0f / (1 << 12);

template <typename T>
T SnapToZero(T value) {
  return std::fabs(value) <= static_cast<T>(FloatNearlyZero) ? static_cast<T>(0) : value;
}

template <typename T>
struct RepeaterNumericOps {
  T constant(double value) const {
    return static_cast<T>(value);
  }

  T add(T left, T right) const {
    return left + right;
  }

  T subtract(T left, T right) const {
    return left - right;
  }

  T multiply(T left, T right) const {
    return left * right;
  }

  T divide(T left, T right) const {
    return left / right;
  }

  T ceil(T value) const {
    return static_cast<T>(std::ceil(value));
  }

  T abs(T value) const {
    return static_cast<T>(std::fabs(value));
  }

  T power(T base, T exponent) const {
    return static_cast<T>(std::pow(base, exponent));
  }

  T select(T condition, T nonnegative, T negative) const {
    return condition >= static_cast<T>(0) ? nonnegative : negative;
  }
};

template <typename T>
struct RepeaterAffineSink {
  T a = static_cast<T>(1);
  T b = static_cast<T>(0);
  T c = static_cast<T>(0);
  T d = static_cast<T>(1);
  T tx = static_cast<T>(0);
  T ty = static_cast<T>(0);

  T negate(T value) const {
    return -value;
  }

  void setPositionTranslation(T x, T y) {
    positionTranslationX = x;
    positionTranslationY = y;
    hasPositionTranslation = true;
  }

  void translate(T x, T y) {
    if (!hasAnchorTranslation) {
      combinedTranslationX = x;
      combinedTranslationY = y;
      hasAnchorTranslation = true;
      return;
    }
    const T anchorX = negate(x);
    const T anchorY = negate(y);
    a = scaleX * rotationCos;
    b = scaleX * rotationSin;
    c = scaleY * negate(rotationSin);
    d = scaleY * rotationCos;
    const T scaledAnchorX = x * scaleX + static_cast<T>(0);
    const T scaledAnchorY = y * scaleY + static_cast<T>(0);
    T rotatedX = scaledAnchorX * rotationCos + static_cast<T>(0);
    rotatedX += scaledAnchorY * negate(rotationSin);
    T rotatedY = scaledAnchorY * rotationCos + static_cast<T>(0);
    rotatedY += scaledAnchorX * rotationSin;
    if (hasPositionTranslation) {
      // Position and anchor are separate post-translations in the TGFX matrix.
      tx = rotatedX + positionTranslationX;
      tx += anchorX;
      ty = rotatedY + positionTranslationY;
      ty += anchorY;
    } else {
      tx = rotatedX + combinedTranslationX;
      ty = rotatedY + combinedTranslationY;
    }
  }

  void rotate(T degrees) {
    // Match TGFX Matrix::setRotate snapping so right angles keep exact sin/cos values.
    const T radians = degrees * (static_cast<T>(3.14159265358979323846f) / static_cast<T>(180.0f));
    rotationSin = SnapToZero(static_cast<T>(std::sin(radians)));
    rotationCos = SnapToZero(static_cast<T>(std::cos(radians)));
  }

  void scale(T x, T y) {
    scaleX = x;
    scaleY = y;
  }

  T positionTranslationX = static_cast<T>(0);
  T positionTranslationY = static_cast<T>(0);
  T combinedTranslationX = static_cast<T>(0);
  T combinedTranslationY = static_cast<T>(0);
  T rotationCos = static_cast<T>(1);
  T rotationSin = static_cast<T>(0);
  T scaleX = static_cast<T>(1);
  T scaleY = static_cast<T>(1);
  bool hasPositionTranslation = false;
  bool hasAnchorTranslation = false;
};

}  // namespace

RepeaterCopiesPlan ResolveRepeaterCopies(double copies) {
  RepeaterCopiesPlan plan = {};
  if (!std::isfinite(copies)) {
    return plan;
  }
  if (copies < 0.0) {
    plan.kind = RepeaterCopiesKind::Negative;
    return plan;
  }
  if (copies == 0.0) {
    plan.kind = RepeaterCopiesKind::Zero;
    return plan;
  }
  const double count = std::ceil(copies);
  if (!(count > 0.0) || count > static_cast<double>(std::numeric_limits<int>::max())) {
    return plan;
  }
  plan.kind = RepeaterCopiesKind::Positive;
  plan.count = static_cast<int>(count);
  return plan;
}

RepeaterDrawOrder RepeaterDrawOrderFor(RepeaterOrder order, int count) {
  RepeaterDrawOrder result = {};
  if (count <= 0) {
    return result;
  }
  result.count = count;
  if (order == RepeaterOrder::BelowOriginal) {
    result.first = count - 1;
    result.step = -1;
  } else {
    result.first = 0;
    result.step = 1;
  }
  return result;
}

bool RepeaterCopyValuesAreFinite(const RepeaterCopyValues& values) {
  return std::isfinite(values.copies) && std::isfinite(values.offset) &&
         std::isfinite(values.anchorX) && std::isfinite(values.anchorY) &&
         std::isfinite(values.positionX) && std::isfinite(values.positionY) &&
         std::isfinite(values.rotation) && std::isfinite(values.scaleX) &&
         std::isfinite(values.scaleY) && std::isfinite(values.startAlpha) &&
         std::isfinite(values.endAlpha);
}

RepeaterCopyResult EvaluateRepeaterCopy(const RepeaterCopyValues& values, size_t copyIndex) {
  RepeaterCopyResult result = {};
  result.copies = ResolveRepeaterCopies(static_cast<double>(values.copies));
  if (!RepeaterCopyValuesAreFinite(values) || result.copies.kind == RepeaterCopiesKind::Invalid) {
    result.state = RepeaterCopyState::Invalid;
    return result;
  }
  if (result.copies.kind == RepeaterCopiesKind::Negative) {
    result.state = RepeaterCopyState::NoOp;
    return result;
  }
  if (result.copies.kind == RepeaterCopiesKind::Zero ||
      static_cast<double>(copyIndex) >= static_cast<double>(values.copies)) {
    result.state = RepeaterCopyState::Absent;
    return result;
  }
  RepeaterNumericOps<float> ops = {};
  const float alpha = BuildRepeaterCopyAlphaFormula(&ops, values.copies, values.offset,
                                                    values.startAlpha, values.endAlpha, copyIndex);
  const RepeaterCopyProgress<float> progress =
      BuildRepeaterCopyProgress(&ops, copyIndex, values.offset);
  const RepeaterCopyTransformTerms<float> terms = BuildRepeaterCopyTransformTerms(
      &ops, values.anchorX, values.anchorY, values.positionX, values.positionY, values.rotation,
      values.scaleX, values.scaleY, progress.progress);
  RepeaterAffineSink<float> sink = {};
  sink.setPositionTranslation(ops.multiply(values.positionX, progress.progress),
                              ops.multiply(values.positionY, progress.progress));
  EmitRepeaterCopyTransform(terms, &sink);
  if (!std::isfinite(alpha) || !std::isfinite(progress.progress) ||
      !std::isfinite(terms.translationX) || !std::isfinite(terms.translationY) ||
      !std::isfinite(terms.rotation) || !std::isfinite(terms.scaleX) ||
      !std::isfinite(terms.scaleY) || !std::isfinite(sink.a) || !std::isfinite(sink.b) ||
      !std::isfinite(sink.c) || !std::isfinite(sink.d) || !std::isfinite(sink.tx) ||
      !std::isfinite(sink.ty)) {
    result.state = RepeaterCopyState::Invalid;
    return result;
  }
  result.state = RepeaterCopyState::Ready;
  result.alpha = alpha;
  result.pose.progress = progress.progress;
  result.pose.scaleX = terms.scaleX;
  result.pose.scaleY = terms.scaleY;
  result.pose.rotation = terms.rotation;
  result.pose.translationX = terms.translationX;
  result.pose.translationY = terms.translationY;
  result.pose.anchorX = terms.anchorX;
  result.pose.anchorY = terms.anchorY;
  result.pose.a = sink.a;
  result.pose.b = sink.b;
  result.pose.c = sink.c;
  result.pose.d = sink.d;
  result.pose.tx = sink.tx;
  result.pose.ty = sink.ty;
  return result;
}

RepeaterCopyAlphaResult EvaluateRepeaterCopyAlpha(const RepeaterCopyAlphaValues& values,
                                                  size_t copyIndex) {
  RepeaterCopyAlphaResult result = {};
  result.copies = ResolveRepeaterCopies(values.copies);
  if (!std::isfinite(values.copies) || !std::isfinite(values.offset) ||
      !std::isfinite(values.startAlpha) || !std::isfinite(values.endAlpha) ||
      result.copies.kind == RepeaterCopiesKind::Invalid) {
    result.state = RepeaterCopyState::Invalid;
    return result;
  }
  if (result.copies.kind == RepeaterCopiesKind::Negative) {
    result.state = RepeaterCopyState::NoOp;
    return result;
  }
  if (result.copies.kind == RepeaterCopiesKind::Zero ||
      static_cast<double>(copyIndex) >= values.copies) {
    result.state = RepeaterCopyState::Absent;
    return result;
  }
  RepeaterNumericOps<double> ops = {};
  const double alpha = BuildRepeaterCopyAlphaFormula(&ops, values.copies, values.offset,
                                                     values.startAlpha, values.endAlpha, copyIndex);
  if (!std::isfinite(alpha)) {
    result.state = RepeaterCopyState::Invalid;
    return result;
  }
  result.state = RepeaterCopyState::Ready;
  result.alpha = alpha;
  return result;
}

}  // namespace tgfx::evaluation
