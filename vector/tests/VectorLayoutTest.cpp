#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>
#include "vector/Matrix.h"
#include "vector/RepeaterGeometry.h"
#include "vector/TrimPathPlan.h"
#include "vector/VectorLayout.h"
#include "vector/VectorScope.h"

namespace {

using namespace tgfx::vector;
using namespace tgfx::evaluation;

int gCheckCount = 0;
int gFailureCount = 0;

void ReportFailure(const char* file, int line, const char* message) {
  ++gFailureCount;
  std::fprintf(stderr, "%s:%d: %s\n", file, line, message);
}

bool CheckCondition(bool condition, const char* expression, const char* file, int line) {
  ++gCheckCount;
  if (!condition) {
    ReportFailure(file, line, expression);
  }
  return condition;
}

#define CHECK_TRUE(expression) \
  CheckCondition(static_cast<bool>(expression), #expression, __FILE__, __LINE__)

void CheckFloatExact(float actual, float expected, const char* label, const char* file, int line) {
  ++gCheckCount;
  if (actual != expected) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: expected %.9g, got %.9g", label,
                  static_cast<double>(expected), static_cast<double>(actual));
    ReportFailure(file, line, message);
  }
}

#define CHECK_FLOAT(actual, expected) \
  CheckFloatExact((actual), (expected), #actual, __FILE__, __LINE__)

void CheckFloatNear(float actual, float expected, float tolerance, const char* label,
                    const char* file, int line) {
  ++gCheckCount;
  if (!(std::fabs(actual - expected) <= tolerance)) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: expected %.9g, got %.9g", label,
                  static_cast<double>(expected), static_cast<double>(actual));
    ReportFailure(file, line, message);
  }
}

#define CHECK_FLOAT_NEAR(actual, expected, tolerance) \
  CheckFloatNear((actual), (expected), (tolerance), #actual, __FILE__, __LINE__)

void CheckDoubleNear(double actual, double expected, double tolerance, const char* label,
                     const char* file, int line) {
  ++gCheckCount;
  if (!(std::fabs(actual - expected) <= tolerance)) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: expected %.17g, got %.17g", label, expected,
                  actual);
    ReportFailure(file, line, message);
  }
}

bool NearlyEquals(float actual, float expected, float tolerance = 1e-4f) {
  return std::fabs(actual - expected) <= tolerance;
}

bool MatricesEqual(const Matrix& actual, const Matrix& expected, float tolerance = 1e-4f) {
  return NearlyEquals(actual.scaleX, expected.scaleX, tolerance) &&
         NearlyEquals(actual.skewX, expected.skewX, tolerance) &&
         NearlyEquals(actual.translateX, expected.translateX, tolerance) &&
         NearlyEquals(actual.skewY, expected.skewY, tolerance) &&
         NearlyEquals(actual.scaleY, expected.scaleY, tolerance) &&
         NearlyEquals(actual.translateY, expected.translateY, tolerance);
}

Matrix MakeTranslate(float x, float y) {
  Matrix matrix = {};
  matrix.translateX = x;
  matrix.translateY = y;
  return matrix;
}

Matrix MakeScale(float x, float y) {
  Matrix matrix = {};
  matrix.scaleX = x;
  matrix.scaleY = y;
  return matrix;
}

void TestVectorMatrixCompose() {
  const Matrix identity = {};
  CHECK_TRUE(identity.scaleX == 1.0f && identity.scaleY == 1.0f);
  CHECK_TRUE(identity.skewX == 0.0f && identity.skewY == 0.0f);
  CHECK_TRUE(identity.translateX == 0.0f && identity.translateY == 0.0f);

  const auto translate = MakeTranslate(10.0f, 20.0f);
  const auto scale = MakeScale(2.0f, 3.0f);
  const auto scaledThenTranslated = ComposeMatrix(translate, scale);
  CHECK_TRUE(scaledThenTranslated.scaleX == 2.0f);
  CHECK_TRUE(scaledThenTranslated.scaleY == 3.0f);
  CHECK_TRUE(scaledThenTranslated.translateX == 10.0f);
  CHECK_TRUE(scaledThenTranslated.translateY == 20.0f);

  const auto translatedThenScaled = ComposeMatrix(scale, translate);
  CHECK_TRUE(translatedThenScaled.translateX == 20.0f);
  CHECK_TRUE(translatedThenScaled.translateY == 60.0f);

  Matrix quarterTurn = {};
  quarterTurn.scaleX = 0.0f;
  quarterTurn.skewX = -1.0f;
  quarterTurn.skewY = 1.0f;
  quarterTurn.scaleY = 0.0f;
  const auto rotatedAndTranslated = ComposeMatrix(translate, quarterTurn);
  CHECK_TRUE(rotatedAndTranslated.scaleX == 0.0f);
  CHECK_TRUE(rotatedAndTranslated.skewX == -1.0f);
  CHECK_TRUE(rotatedAndTranslated.skewY == 1.0f);
  CHECK_TRUE(rotatedAndTranslated.scaleY == 0.0f);
  CHECK_TRUE(rotatedAndTranslated.translateX == 10.0f);
  CHECK_TRUE(rotatedAndTranslated.translateY == 20.0f);
}

void CheckRepeaterCopyPose(const RepeaterCopyResult& result, float expectedProgress,
                           float expectedAlpha, float expectedTranslationX,
                           float expectedTranslationY, float tolerance, const char* label,
                           const char* file, int line) {
  CheckFloatNear(result.pose.progress, expectedProgress, tolerance, label, file, line);
  CheckFloatNear(result.alpha, expectedAlpha, tolerance, label, file, line);
  CheckFloatNear(result.pose.translationX, expectedTranslationX, tolerance, label, file, line);
  CheckFloatNear(result.pose.translationY, expectedTranslationY, tolerance, label, file, line);
}

void ExpectRepeaterNonFiniteInvalid(const RepeaterCopyValues& values, const char* label,
                                    const char* file, int line) {
  const RepeaterCopyResult result = EvaluateRepeaterCopy(values, 0);
  ++gCheckCount;
  if (RepeaterCopyValuesAreFinite(values) || result.state != RepeaterCopyState::Invalid ||
      result.alpha != 0.0f) {
    char message[256];
    std::snprintf(message, sizeof(message),
                  "%s: expected non-finite input with Invalid state and zero alpha, got finite=%s "
                  "state=%d alpha=%.9g",
                  label, RepeaterCopyValuesAreFinite(values) ? "true" : "false",
                  static_cast<int>(result.state), static_cast<double>(result.alpha));
    ReportFailure(file, line, message);
  }
}

void TestRepeaterDrawOrder() {
  const RepeaterDrawOrder above = RepeaterDrawOrderFor(RepeaterOrder::AboveOriginal, 3);
  CHECK_TRUE(above.count == 3);
  CHECK_TRUE(above.first == 0);
  CHECK_TRUE(above.step == 1);
  CHECK_TRUE(above.CopyIndexAt(0) == 0);
  CHECK_TRUE(above.CopyIndexAt(1) == 1);
  CHECK_TRUE(above.CopyIndexAt(2) == 2);

  const RepeaterDrawOrder below = RepeaterDrawOrderFor(RepeaterOrder::BelowOriginal, 3);
  CHECK_TRUE(below.count == 3);
  CHECK_TRUE(below.first == 2);
  CHECK_TRUE(below.step == -1);
  CHECK_TRUE(below.CopyIndexAt(0) == 2);
  CHECK_TRUE(below.CopyIndexAt(1) == 1);
  CHECK_TRUE(below.CopyIndexAt(2) == 0);

  const RepeaterDrawOrder singleAbove = RepeaterDrawOrderFor(RepeaterOrder::AboveOriginal, 1);
  const RepeaterDrawOrder singleBelow = RepeaterDrawOrderFor(RepeaterOrder::BelowOriginal, 1);
  CHECK_TRUE(singleAbove.count == 1 && singleAbove.CopyIndexAt(0) == 0);
  CHECK_TRUE(singleBelow.count == 1 && singleBelow.CopyIndexAt(0) == 0);

  const RepeaterDrawOrder zeroAbove = RepeaterDrawOrderFor(RepeaterOrder::AboveOriginal, 0);
  const RepeaterDrawOrder zeroBelow = RepeaterDrawOrderFor(RepeaterOrder::BelowOriginal, 0);
  const RepeaterDrawOrder negative = RepeaterDrawOrderFor(RepeaterOrder::BelowOriginal, -2);
  CHECK_TRUE(zeroAbove.count == 0 && zeroAbove.first == 0 && zeroAbove.step == 1);
  CHECK_TRUE(zeroBelow.count == 0 && zeroBelow.first == 0 && zeroBelow.step == 1);
  CHECK_TRUE(negative.count == 0 && negative.first == 0 && negative.step == 1);
}

void TestRepeaterFractionalCopies() {
  const RepeaterCopiesPlan plan = ResolveRepeaterCopies(2.5);
  CHECK_TRUE(plan.kind == RepeaterCopiesKind::Positive);
  CHECK_TRUE(plan.count == 3);

  RepeaterCopyValues values;
  values.copies = 2.5f;
  values.offset = 0.0f;
  values.anchorX = 5.0f;
  values.anchorY = -7.0f;
  values.positionX = 30.0f;
  values.positionY = 40.0f;
  values.rotation = 0.0f;
  values.scaleX = 1.0f;
  values.scaleY = 1.0f;
  values.startAlpha = 1.0f;
  values.endAlpha = 0.0f;

  const float expectedAlpha[3] = {1.0f, 2.0f / 3.0f, 1.0f / 6.0f};
  const float expectedTranslationX[3] = {5.0f, 35.0f, 65.0f};
  const float expectedTranslationY[3] = {-7.0f, 33.0f, 73.0f};
  for (size_t i = 0; i < 3; ++i) {
    const RepeaterCopyResult result = EvaluateRepeaterCopy(values, i);
    CHECK_TRUE(result.state == RepeaterCopyState::Ready);
    CHECK_TRUE(result.copies.kind == RepeaterCopiesKind::Positive && result.copies.count == 3);
    CheckRepeaterCopyPose(result, static_cast<float>(i), expectedAlpha[i], expectedTranslationX[i],
                          expectedTranslationY[i], 1e-5f, "fractional copy", __FILE__, __LINE__);
    CheckFloatNear(result.pose.tx, static_cast<float>(i) * 30.0f, 1e-5f, "fractional copy tx",
                   __FILE__, __LINE__);
    CheckFloatNear(result.pose.ty, static_cast<float>(i) * 40.0f, 1e-5f, "fractional copy ty",
                   __FILE__, __LINE__);
  }
  const RepeaterCopyResult absent = EvaluateRepeaterCopy(values, 3);
  CHECK_TRUE(absent.state == RepeaterCopyState::Absent);
  CHECK_TRUE(absent.copies.kind == RepeaterCopiesKind::Positive && absent.copies.count == 3);
  CHECK_FLOAT(absent.alpha, 0.0f);

  RepeaterCopyAlphaValues alphaValues;
  alphaValues.copies = 2.5;
  alphaValues.offset = 0.0;
  alphaValues.startAlpha = 1.0;
  alphaValues.endAlpha = 0.0;
  const double expectedDoubleAlpha[3] = {1.0, 2.0 / 3.0, 1.0 / 6.0};
  for (size_t i = 0; i < 3; ++i) {
    const RepeaterCopyAlphaResult result = EvaluateRepeaterCopyAlpha(alphaValues, i);
    CHECK_TRUE(result.state == RepeaterCopyState::Ready);
    CHECK_TRUE(result.copies.kind == RepeaterCopiesKind::Positive && result.copies.count == 3);
    CheckDoubleNear(result.alpha, expectedDoubleAlpha[i], 1e-9, "fractional alpha", __FILE__,
                    __LINE__);
  }
  const RepeaterCopyAlphaResult absentAlpha = EvaluateRepeaterCopyAlpha(alphaValues, 3);
  CHECK_TRUE(absentAlpha.state == RepeaterCopyState::Absent);
  CHECK_TRUE(absentAlpha.alpha == 0.0);
}

void TestRepeaterAnchorTransform() {
  RepeaterCopyValues values;
  values.copies = 3.0f;
  values.offset = 0.0f;
  values.anchorX = 10.0f;
  values.anchorY = 20.0f;
  values.positionX = 100.0f;
  values.positionY = 50.0f;
  values.rotation = 90.0f;
  values.scaleX = 2.0f;
  values.scaleY = 2.0f;
  values.startAlpha = 1.0f;
  values.endAlpha = 1.0f;

  const RepeaterCopyResult result = EvaluateRepeaterCopy(values, 1);
  CHECK_TRUE(result.state == RepeaterCopyState::Ready);
  CheckFloatNear(result.pose.progress, 1.0f, 1e-6f, "anchor progress", __FILE__, __LINE__);
  CheckFloatNear(result.pose.rotation, 90.0f, 1e-6f, "anchor rotation", __FILE__, __LINE__);
  CheckFloatNear(result.pose.scaleX, 2.0f, 1e-6f, "anchor scale x", __FILE__, __LINE__);
  CheckFloatNear(result.pose.scaleY, 2.0f, 1e-6f, "anchor scale y", __FILE__, __LINE__);
  CheckFloatNear(result.pose.anchorX, 10.0f, 1e-6f, "anchor x", __FILE__, __LINE__);
  CheckFloatNear(result.pose.anchorY, 20.0f, 1e-6f, "anchor y", __FILE__, __LINE__);
  CheckFloatNear(result.pose.translationX, 110.0f, 1e-4f, "anchor translation x", __FILE__,
                 __LINE__);
  CheckFloatNear(result.pose.translationY, 70.0f, 1e-4f, "anchor translation y", __FILE__,
                 __LINE__);
  CheckFloatNear(result.pose.a, 0.0f, 1e-3f, "anchor matrix a", __FILE__, __LINE__);
  CheckFloatNear(result.pose.b, 2.0f, 1e-3f, "anchor matrix b", __FILE__, __LINE__);
  CheckFloatNear(result.pose.c, -2.0f, 1e-3f, "anchor matrix c", __FILE__, __LINE__);
  CheckFloatNear(result.pose.d, 0.0f, 1e-3f, "anchor matrix d", __FILE__, __LINE__);
  CheckFloatNear(result.pose.tx, 150.0f, 1e-3f, "anchor matrix tx", __FILE__, __LINE__);
  CheckFloatNear(result.pose.ty, 50.0f, 1e-3f, "anchor matrix ty", __FILE__, __LINE__);
  const float mappedAnchorX =
      result.pose.a * result.pose.anchorX + result.pose.c * result.pose.anchorY + result.pose.tx;
  const float mappedAnchorY =
      result.pose.b * result.pose.anchorX + result.pose.d * result.pose.anchorY + result.pose.ty;
  CheckFloatNear(mappedAnchorX, result.pose.translationX, 1e-3f, "anchor mapped x", __FILE__,
                 __LINE__);
  CheckFloatNear(mappedAnchorY, result.pose.translationY, 1e-3f, "anchor mapped y", __FILE__,
                 __LINE__);
}

void TestRepeaterZeroNegativeNonFinite() {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  const float nanFloat = std::numeric_limits<float>::quiet_NaN();
  const float infFloat = std::numeric_limits<float>::infinity();

  const RepeaterCopiesPlan zeroPlan = ResolveRepeaterCopies(0.0);
  CHECK_TRUE(zeroPlan.kind == RepeaterCopiesKind::Zero);
  CHECK_TRUE(zeroPlan.count == 0);
  const RepeaterCopiesPlan negativePlan = ResolveRepeaterCopies(-1.5);
  CHECK_TRUE(negativePlan.kind == RepeaterCopiesKind::Negative);
  CHECK_TRUE(negativePlan.count == 0);
  const RepeaterCopiesPlan nanPlan = ResolveRepeaterCopies(nan);
  CHECK_TRUE(nanPlan.kind == RepeaterCopiesKind::Invalid);
  CHECK_TRUE(nanPlan.count == 0);
  const RepeaterCopiesPlan infPlan = ResolveRepeaterCopies(inf);
  CHECK_TRUE(infPlan.kind == RepeaterCopiesKind::Invalid);
  CHECK_TRUE(infPlan.count == 0);
  const RepeaterCopiesPlan negativeInfPlan = ResolveRepeaterCopies(-inf);
  CHECK_TRUE(negativeInfPlan.kind == RepeaterCopiesKind::Invalid);
  CHECK_TRUE(negativeInfPlan.count == 0);
  const RepeaterCopiesPlan hugePlan = ResolveRepeaterCopies(1.0e20);
  CHECK_TRUE(hugePlan.kind == RepeaterCopiesKind::Invalid);
  CHECK_TRUE(hugePlan.count == 0);

  RepeaterCopyValues baseValues;
  CHECK_TRUE(RepeaterCopyValuesAreFinite(baseValues));

  RepeaterCopyValues zeroValues = baseValues;
  zeroValues.copies = 0.0f;
  const RepeaterCopyResult zeroResult = EvaluateRepeaterCopy(zeroValues, 0);
  CHECK_TRUE(zeroResult.state == RepeaterCopyState::Absent);
  CHECK_TRUE(zeroResult.copies.kind == RepeaterCopiesKind::Zero);
  CHECK_FLOAT(zeroResult.alpha, 0.0f);

  RepeaterCopyValues negativeValues = baseValues;
  negativeValues.copies = -1.5f;
  const RepeaterCopyResult negativeResult = EvaluateRepeaterCopy(negativeValues, 0);
  CHECK_TRUE(negativeResult.state == RepeaterCopyState::NoOp);
  CHECK_TRUE(negativeResult.copies.kind == RepeaterCopiesKind::Negative);
  CHECK_FLOAT(negativeResult.alpha, 0.0f);

  RepeaterCopyValues nanCopies = baseValues;
  nanCopies.copies = nanFloat;
  ExpectRepeaterNonFiniteInvalid(nanCopies, "nan copies", __FILE__, __LINE__);
  RepeaterCopyValues infCopies = baseValues;
  infCopies.copies = infFloat;
  ExpectRepeaterNonFiniteInvalid(infCopies, "inf copies", __FILE__, __LINE__);
  RepeaterCopyValues infOffset = baseValues;
  infOffset.offset = infFloat;
  ExpectRepeaterNonFiniteInvalid(infOffset, "inf offset", __FILE__, __LINE__);
  RepeaterCopyValues nanAnchorX = baseValues;
  nanAnchorX.anchorX = nanFloat;
  ExpectRepeaterNonFiniteInvalid(nanAnchorX, "nan anchor x", __FILE__, __LINE__);
  RepeaterCopyValues infAnchorY = baseValues;
  infAnchorY.anchorY = infFloat;
  ExpectRepeaterNonFiniteInvalid(infAnchorY, "inf anchor y", __FILE__, __LINE__);
  RepeaterCopyValues nanPositionX = baseValues;
  nanPositionX.positionX = nanFloat;
  ExpectRepeaterNonFiniteInvalid(nanPositionX, "nan position x", __FILE__, __LINE__);
  RepeaterCopyValues infPositionY = baseValues;
  infPositionY.positionY = infFloat;
  ExpectRepeaterNonFiniteInvalid(infPositionY, "inf position y", __FILE__, __LINE__);
  RepeaterCopyValues nanRotation = baseValues;
  nanRotation.rotation = nanFloat;
  ExpectRepeaterNonFiniteInvalid(nanRotation, "nan rotation", __FILE__, __LINE__);
  RepeaterCopyValues infScaleX = baseValues;
  infScaleX.scaleX = infFloat;
  ExpectRepeaterNonFiniteInvalid(infScaleX, "inf scale x", __FILE__, __LINE__);
  RepeaterCopyValues nanScaleY = baseValues;
  nanScaleY.scaleY = nanFloat;
  ExpectRepeaterNonFiniteInvalid(nanScaleY, "nan scale y", __FILE__, __LINE__);
  RepeaterCopyValues infStartAlpha = baseValues;
  infStartAlpha.startAlpha = infFloat;
  ExpectRepeaterNonFiniteInvalid(infStartAlpha, "inf start alpha", __FILE__, __LINE__);
  RepeaterCopyValues nanEndAlpha = baseValues;
  nanEndAlpha.endAlpha = nanFloat;
  ExpectRepeaterNonFiniteInvalid(nanEndAlpha, "nan end alpha", __FILE__, __LINE__);

  RepeaterCopyValues hugeCopies = baseValues;
  hugeCopies.copies = 1.0e20f;
  const RepeaterCopyResult hugeCopiesResult = EvaluateRepeaterCopy(hugeCopies, 0);
  CHECK_TRUE(hugeCopiesResult.state == RepeaterCopyState::Invalid);
  CHECK_TRUE(hugeCopiesResult.copies.kind == RepeaterCopiesKind::Invalid);
  CHECK_FLOAT(hugeCopiesResult.alpha, 0.0f);

  RepeaterCopyValues positionOverflow = baseValues;
  positionOverflow.positionX = 3.0e38f;
  const RepeaterCopyResult positionOverflowResult = EvaluateRepeaterCopy(positionOverflow, 2);
  CHECK_TRUE(positionOverflowResult.state == RepeaterCopyState::Invalid);
  CHECK_FLOAT(positionOverflowResult.alpha, 0.0f);
  RepeaterCopyValues scaleOverflow = baseValues;
  scaleOverflow.scaleX = 1.0e30f;
  const RepeaterCopyResult scaleOverflowResult = EvaluateRepeaterCopy(scaleOverflow, 2);
  CHECK_TRUE(scaleOverflowResult.state == RepeaterCopyState::Invalid);
  CHECK_FLOAT(scaleOverflowResult.alpha, 0.0f);

  RepeaterCopyAlphaValues alphaValues;
  alphaValues.copies = 0.0;
  const RepeaterCopyAlphaResult alphaZero = EvaluateRepeaterCopyAlpha(alphaValues, 0);
  CHECK_TRUE(alphaZero.state == RepeaterCopyState::Absent);
  CHECK_TRUE(alphaZero.alpha == 0.0);
  alphaValues.copies = -1.0;
  const RepeaterCopyAlphaResult alphaNegative = EvaluateRepeaterCopyAlpha(alphaValues, 0);
  CHECK_TRUE(alphaNegative.state == RepeaterCopyState::NoOp);
  CHECK_TRUE(alphaNegative.alpha == 0.0);
  alphaValues.copies = nan;
  const RepeaterCopyAlphaResult alphaNan = EvaluateRepeaterCopyAlpha(alphaValues, 0);
  CHECK_TRUE(alphaNan.state == RepeaterCopyState::Invalid);
  CHECK_TRUE(alphaNan.alpha == 0.0);
  alphaValues.copies = inf;
  const RepeaterCopyAlphaResult alphaInf = EvaluateRepeaterCopyAlpha(alphaValues, 0);
  CHECK_TRUE(alphaInf.state == RepeaterCopyState::Invalid);
  CHECK_TRUE(alphaInf.alpha == 0.0);
  alphaValues.copies = 3.0;
  alphaValues.offset = inf;
  const RepeaterCopyAlphaResult alphaOffsetInf = EvaluateRepeaterCopyAlpha(alphaValues, 0);
  CHECK_TRUE(alphaOffsetInf.state == RepeaterCopyState::Invalid);
  CHECK_TRUE(alphaOffsetInf.alpha == 0.0);
  alphaValues.offset = 0.0;
  alphaValues.startAlpha = nan;
  const RepeaterCopyAlphaResult alphaStartNan = EvaluateRepeaterCopyAlpha(alphaValues, 0);
  CHECK_TRUE(alphaStartNan.state == RepeaterCopyState::Invalid);
  CHECK_TRUE(alphaStartNan.alpha == 0.0);
  alphaValues.startAlpha = 1.0;
  alphaValues.endAlpha = inf;
  const RepeaterCopyAlphaResult alphaEndInf = EvaluateRepeaterCopyAlpha(alphaValues, 0);
  CHECK_TRUE(alphaEndInf.state == RepeaterCopyState::Invalid);
  CHECK_TRUE(alphaEndInf.alpha == 0.0);
  RepeaterCopyAlphaValues hugeAlphaValues;
  hugeAlphaValues.copies = 1.0e20;
  const RepeaterCopyAlphaResult alphaHuge = EvaluateRepeaterCopyAlpha(hugeAlphaValues, 0);
  CHECK_TRUE(alphaHuge.state == RepeaterCopyState::Invalid);
  CHECK_TRUE(alphaHuge.alpha == 0.0);
}

struct RepeaterVisitTestHost {
  std::vector<size_t> indices = {};
  std::vector<float> alphas = {};
  bool accessed = false;

  void visitCopy(const RepeaterCopyResult& copy, size_t copyIndex) {
    accessed = true;
    indices.push_back(copyIndex);
    alphas.push_back(copy.alpha);
  }
};

void TestVisitRepeaterCopiesHost() {
  RepeaterCopyValues values;
  values.copies = 2.5f;
  values.offset = 0.0f;
  values.startAlpha = 1.0f;
  values.endAlpha = 0.0f;
  RepeaterVisitTestHost belowHost;
  VisitRepeaterCopies(values, RepeaterOrder::BelowOriginal, 3, &belowHost);
  const std::vector<size_t> expectedIndices = {2u, 1u, 0u};
  const std::vector<float> expectedAlphas = {1.0f / 6.0f, 2.0f / 3.0f, 1.0f};
  if (CHECK_TRUE(belowHost.indices.size() == expectedIndices.size())) {
    CHECK_TRUE(belowHost.alphas.size() == expectedAlphas.size());
    for (size_t i = 0; i < expectedIndices.size(); ++i) {
      CHECK_TRUE(belowHost.indices[i] == expectedIndices[i]);
      CHECK_FLOAT_NEAR(belowHost.alphas[i], expectedAlphas[i], 1e-5f);
    }
  }
  CHECK_TRUE(belowHost.accessed);

  RepeaterCopyValues invalidValues = values;
  invalidValues.offset = 0.5f;
  invalidValues.scaleX = -1.2f;
  CHECK_TRUE(EvaluateRepeaterCopy(invalidValues, 0).state == RepeaterCopyState::Invalid);
  CHECK_TRUE(EvaluateRepeaterCopy(invalidValues, 1).state == RepeaterCopyState::Invalid);
  CHECK_TRUE(EvaluateRepeaterCopy(invalidValues, 2).state == RepeaterCopyState::Invalid);
  RepeaterVisitTestHost invalidHost;
  VisitRepeaterCopies(invalidValues, RepeaterOrder::BelowOriginal, 3, &invalidHost);
  CHECK_TRUE(!invalidHost.accessed);
  CHECK_TRUE(invalidHost.indices.empty());
  CHECK_TRUE(invalidHost.alphas.empty());
}

TrimSlotPlan MakeSlot(TrimSlotAction action, bool reverseInput, float localStart, float localEnd) {
  TrimSlotPlan slot;
  slot.action = action;
  slot.reverseInput = reverseInput;
  slot.localStart = localStart;
  slot.localEnd = localEnd;
  return slot;
}

bool SlotsExactEqual(const std::vector<TrimSlotPlan>& a, const std::vector<TrimSlotPlan>& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].action != b[i].action || a[i].reverseInput != b[i].reverseInput ||
        a[i].localStart != b[i].localStart || a[i].localEnd != b[i].localEnd) {
      return false;
    }
  }
  return true;
}

void CheckPlan(const std::vector<float>& lengths, float start, float end,
               const std::vector<TrimSlotPlan>& expected, const char* label, const char* file,
               int line) {
  std::vector<TrimSlotPlan> slots;
  slots.push_back(MakeSlot(TrimSlotAction::Drop, true, 0.5f, 0.25f));
  const bool ok = PlanContinuousTrim(lengths, start, end, &slots);
  ++gCheckCount;
  if (!ok) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: PlanContinuousTrim returned false", label);
    ReportFailure(file, line, message);
    return;
  }
  if (slots.size() != expected.size()) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: slot count expected %zu, got %zu", label,
                  expected.size(), slots.size());
    ReportFailure(file, line, message);
    return;
  }
  for (size_t i = 0; i < slots.size(); ++i) {
    const TrimSlotPlan& actual = slots[i];
    const TrimSlotPlan& want = expected[i];
    const bool same = actual.action == want.action && actual.reverseInput == want.reverseInput &&
                      std::fabs(actual.localStart - want.localStart) <= 1e-6f &&
                      std::fabs(actual.localEnd - want.localEnd) <= 1e-6f;
    if (!same) {
      char message[256];
      std::snprintf(message, sizeof(message),
                    "%s: slot %zu expected action %d reverse %d local (%.9g, %.9g), got action %d "
                    "reverse %d local (%.9g, %.9g)",
                    label, i, static_cast<int>(want.action), static_cast<int>(want.reverseInput),
                    static_cast<double>(want.localStart), static_cast<double>(want.localEnd),
                    static_cast<int>(actual.action), static_cast<int>(actual.reverseInput),
                    static_cast<double>(actual.localStart), static_cast<double>(actual.localEnd));
      ReportFailure(file, line, message);
      return;
    }
  }
}

void ExpectPlanFailure(const std::vector<float>& lengths, float start, float end,
                       const std::vector<TrimSlotPlan>& before, const char* label, const char* file,
                       int line) {
  std::vector<TrimSlotPlan> slots = before;
  const bool ok = PlanContinuousTrim(lengths, start, end, &slots);
  ++gCheckCount;
  if (ok || !SlotsExactEqual(slots, before)) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: expected false with unchanged slots, returned %s",
                  label, ok ? "true" : "false");
    ReportFailure(file, line, message);
  }
}

void TestClassifyTrimRange() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();

  CHECK_TRUE(ClassifyTrimRange(0.0f, 1.0f) == TrimRangeClass::Unchanged);
  CHECK_TRUE(ClassifyTrimRange(0.5f, 1.5f) == TrimRangeClass::Unchanged);
  CHECK_TRUE(ClassifyTrimRange(0.25f, 1.25f) == TrimRangeClass::Unchanged);
  CHECK_TRUE(ClassifyTrimRange(-1.0f, 0.0f) == TrimRangeClass::Unchanged);
  CHECK_TRUE(ClassifyTrimRange(2.0f, 3.0f) == TrimRangeClass::Unchanged);
  CHECK_TRUE(ClassifyTrimRange(1.0f, 0.0f) == TrimRangeClass::NeedsEvaluation);
  CHECK_TRUE(ClassifyTrimRange(0.25f, 0.25f) == TrimRangeClass::NeedsEvaluation);
  CHECK_TRUE(ClassifyTrimRange(0.0f, 0.0f) == TrimRangeClass::NeedsEvaluation);
  CHECK_TRUE(ClassifyTrimRange(0.75f, 0.25f) == TrimRangeClass::NeedsEvaluation);
  CHECK_TRUE(ClassifyTrimRange(0.0f, 0.999f) == TrimRangeClass::NeedsEvaluation);

  CHECK_TRUE(ClassifyTrimRange(nan, 1.0f) == TrimRangeClass::Invalid);
  CHECK_TRUE(ClassifyTrimRange(0.0f, nan) == TrimRangeClass::Invalid);
  CHECK_TRUE(ClassifyTrimRange(inf, 1.0f) == TrimRangeClass::Invalid);
  CHECK_TRUE(ClassifyTrimRange(0.0f, -inf) == TrimRangeClass::Invalid);
  CHECK_TRUE(ClassifyTrimRange(-3.0e38f, 3.0e38f) == TrimRangeClass::Invalid);
  CHECK_TRUE(ClassifyTrimRange(3.0e38f, -3.0e38f) == TrimRangeClass::Invalid);
}

void TestPlanContinuousTrim() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const float maxFloat = std::numeric_limits<float>::max();

  std::vector<TrimSlotPlan> sentinelSlots;
  sentinelSlots.push_back(MakeSlot(TrimSlotAction::Apply, true, 0.25f, 0.75f));
  sentinelSlots.push_back(MakeSlot(TrimSlotAction::Drop, false, 0.0f, 0.0f));

  CheckPlan({100.0f, 300.0f}, 0.0f, 0.5f,
            {MakeSlot(TrimSlotAction::Apply, false, 0.0f, 1.0f),
             MakeSlot(TrimSlotAction::Apply, false, 0.0f, 100.0f / 300.0f)},
            "front half", __FILE__, __LINE__);

  CheckPlan({100.0f, 300.0f}, 0.5f, 0.0f,
            {MakeSlot(TrimSlotAction::Apply, true, 0.0f, 1.0f),
             MakeSlot(TrimSlotAction::Apply, true, 200.0f / 300.0f, 1.0f)},
            "reversed to zero", __FILE__, __LINE__);

  CheckPlan({100.0f, 300.0f}, 0.75f, 0.25f,
            {MakeSlot(TrimSlotAction::Drop, false, 0.0f, 0.0f),
             MakeSlot(TrimSlotAction::Apply, true, 100.0f / 300.0f, 1.0f)},
            "reversed boundary", __FILE__, __LINE__);

  CheckPlan({100.0f, 300.0f}, 1.0f, 0.0f,
            {MakeSlot(TrimSlotAction::Apply, true, 0.0f, 1.0f),
             MakeSlot(TrimSlotAction::Apply, true, 0.0f, 1.0f)},
            "reversed full", __FILE__, __LINE__);

  CheckPlan({100.0f, 300.0f}, 0.75f, 1.25f,
            {MakeSlot(TrimSlotAction::Apply, false, 0.0f, 1.0f),
             MakeSlot(TrimSlotAction::Apply, false, 200.0f / 300.0f, 1.0f)},
            "wrap across slots", __FILE__, __LINE__);

  CheckPlan({100.0f}, 0.75f, 1.25f, {MakeSlot(TrimSlotAction::Apply, false, 0.75f, 1.25f)},
            "wrap within slot", __FILE__, __LINE__);

  CheckPlan({100.0f, 0.0f, 300.0f}, 0.0f, 0.5f,
            {MakeSlot(TrimSlotAction::Apply, false, 0.0f, 1.0f),
             MakeSlot(TrimSlotAction::Keep, false, 0.0f, 0.0f),
             MakeSlot(TrimSlotAction::Apply, false, 0.0f, 100.0f / 300.0f)},
            "zero slot middle", __FILE__, __LINE__);

  CheckPlan({0.0f, 100.0f, 300.0f}, 0.0f, 0.5f,
            {MakeSlot(TrimSlotAction::Keep, false, 0.0f, 0.0f),
             MakeSlot(TrimSlotAction::Apply, false, 0.0f, 1.0f),
             MakeSlot(TrimSlotAction::Apply, false, 0.0f, 100.0f / 300.0f)},
            "zero slot leading", __FILE__, __LINE__);

  CheckPlan({0.0f, 0.0f}, 0.0f, 0.5f,
            {MakeSlot(TrimSlotAction::Keep, false, 0.0f, 0.0f),
             MakeSlot(TrimSlotAction::Keep, false, 0.0f, 0.0f)},
            "all zero slots", __FILE__, __LINE__);

  CheckPlan({}, 0.0f, 0.5f, {}, "empty slots", __FILE__, __LINE__);

  CheckPlan({100.0f, 300.0f}, 0.5f, 0.75f,
            {MakeSlot(TrimSlotAction::Drop, false, 0.0f, 0.0f),
             MakeSlot(TrimSlotAction::Apply, false, 100.0f / 300.0f, 200.0f / 300.0f)},
            "drop first slot", __FILE__, __LINE__);

  CheckPlan({100.0f, 300.0f}, 0.25f, 0.75f,
            {MakeSlot(TrimSlotAction::Drop, false, 0.0f, 0.0f),
             MakeSlot(TrimSlotAction::Apply, false, 0.0f, 200.0f / 300.0f)},
            "drop boundary slot", __FILE__, __LINE__);

  CheckPlan({100.0f, 200.0f, 300.0f}, 0.5f, 0.25f,
            {MakeSlot(TrimSlotAction::Drop, false, 0.0f, 0.0f),
             MakeSlot(TrimSlotAction::Apply, true, 0.0f, 0.75f),
             MakeSlot(TrimSlotAction::Drop, false, 0.0f, 0.0f)},
            "reversed original slot order", __FILE__, __LINE__);

  CheckPlan({100.0f}, 0.0f, 1.0f, {MakeSlot(TrimSlotAction::Apply, false, 0.0f, 1.0f)},
            "full forward range", __FILE__, __LINE__);

  const std::vector<float> baseLengths = {100.0f, 300.0f};
  const std::vector<float> negativeFirst = {-1.0f, 100.0f};
  const std::vector<float> negativeSecond = {100.0f, -0.5f};
  const std::vector<float> nanLength = {100.0f, nan};
  const std::vector<float> infLength = {100.0f, inf};
  const std::vector<float> negInfLength = {100.0f, -inf};
  const std::vector<float> overflowTotal = {maxFloat, maxFloat};
  const std::vector<float> singleLength = {100.0f};

  ExpectPlanFailure(negativeFirst, 0.0f, 0.5f, sentinelSlots, "negative first length", __FILE__,
                    __LINE__);
  ExpectPlanFailure(negativeSecond, 0.0f, 0.5f, sentinelSlots, "negative second length", __FILE__,
                    __LINE__);
  ExpectPlanFailure(nanLength, 0.0f, 0.5f, sentinelSlots, "nan length", __FILE__, __LINE__);
  ExpectPlanFailure(infLength, 0.0f, 0.5f, sentinelSlots, "inf length", __FILE__, __LINE__);
  ExpectPlanFailure(negInfLength, 0.0f, 0.5f, sentinelSlots, "neg inf length", __FILE__, __LINE__);
  ExpectPlanFailure(overflowTotal, 0.0f, 0.5f, sentinelSlots, "total length overflow", __FILE__,
                    __LINE__);
  ExpectPlanFailure(singleLength, 0.0f, 1.0e38f, sentinelSlots, "trim end overflow", __FILE__,
                    __LINE__);
  ExpectPlanFailure(baseLengths, nan, 0.5f, sentinelSlots, "nan start", __FILE__, __LINE__);
  ExpectPlanFailure(baseLengths, 0.0f, nan, sentinelSlots, "nan end", __FILE__, __LINE__);
  ExpectPlanFailure(baseLengths, inf, 0.5f, sentinelSlots, "inf start", __FILE__, __LINE__);
  ExpectPlanFailure(baseLengths, 0.0f, -inf, sentinelSlots, "neg inf end", __FILE__, __LINE__);
  CHECK_TRUE(!PlanContinuousTrim({100.0f}, 0.0f, 0.5f, nullptr));
}

struct ContinuousTrimTestCall {
  enum class Kind { Drop, Reverse, Apply };
  Kind kind = Kind::Drop;
  size_t index = 0;
  float localStart = 0.0f;
  float localEnd = 0.0f;
};

ContinuousTrimTestCall MakeTrimCall(ContinuousTrimTestCall::Kind kind, size_t index,
                                    float localStart, float localEnd) {
  ContinuousTrimTestCall call;
  call.kind = kind;
  call.index = index;
  call.localStart = localStart;
  call.localEnd = localEnd;
  return call;
}

struct ContinuousTrimTestHost {
  std::vector<float> lengths = {};
  int failMeasureIndex = -1;
  size_t measureCount = 0;
  std::vector<ContinuousTrimTestCall> calls = {};

  size_t slotCount() const {
    return lengths.size();
  }

  bool measure(size_t index, float* outLength) {
    ++measureCount;
    if (failMeasureIndex >= 0 && index == static_cast<size_t>(failMeasureIndex)) {
      return false;
    }
    *outLength = lengths[index];
    return true;
  }

  bool drop(size_t index) {
    ContinuousTrimTestCall call;
    call.kind = ContinuousTrimTestCall::Kind::Drop;
    call.index = index;
    calls.push_back(call);
    return true;
  }

  bool reverse(size_t index) {
    ContinuousTrimTestCall call;
    call.kind = ContinuousTrimTestCall::Kind::Reverse;
    call.index = index;
    calls.push_back(call);
    return true;
  }

  bool apply(size_t index, float localStart, float localEnd) {
    ContinuousTrimTestCall call;
    call.kind = ContinuousTrimTestCall::Kind::Apply;
    call.index = index;
    call.localStart = localStart;
    call.localEnd = localEnd;
    calls.push_back(call);
    return true;
  }
};

void TestApplyContinuousTrimHost() {
  {
    ContinuousTrimTestHost host;
    host.lengths = {100.0f, 100.0f, 100.0f, 100.0f};
    CHECK_TRUE(ApplyContinuousTrim(&host, 0.25f, 0.625f));
    CHECK_TRUE(host.measureCount == 4u);
    const std::vector<ContinuousTrimTestCall> expected = {
        MakeTrimCall(ContinuousTrimTestCall::Kind::Drop, 0, 0.0f, 0.0f),
        MakeTrimCall(ContinuousTrimTestCall::Kind::Apply, 1, 0.0f, 1.0f),
        MakeTrimCall(ContinuousTrimTestCall::Kind::Apply, 2, 0.0f, 0.5f),
        MakeTrimCall(ContinuousTrimTestCall::Kind::Drop, 3, 0.0f, 0.0f)};
    if (CHECK_TRUE(host.calls.size() == expected.size())) {
      for (size_t i = 0; i < expected.size(); ++i) {
        CHECK_TRUE(host.calls[i].kind == expected[i].kind);
        CHECK_TRUE(host.calls[i].index == expected[i].index);
        CHECK_FLOAT_NEAR(host.calls[i].localStart, expected[i].localStart, 1e-6f);
        CHECK_FLOAT_NEAR(host.calls[i].localEnd, expected[i].localEnd, 1e-6f);
      }
    }
  }
  {
    ContinuousTrimTestHost host;
    host.lengths = {100.0f, 0.0f, 200.0f, 100.0f};
    CHECK_TRUE(ApplyContinuousTrim(&host, 0.25f, 0.625f));
    CHECK_TRUE(host.measureCount == 4u);
    const std::vector<ContinuousTrimTestCall> expected = {
        MakeTrimCall(ContinuousTrimTestCall::Kind::Drop, 0, 0.0f, 0.0f),
        MakeTrimCall(ContinuousTrimTestCall::Kind::Apply, 2, 0.0f, 0.75f),
        MakeTrimCall(ContinuousTrimTestCall::Kind::Drop, 3, 0.0f, 0.0f)};
    if (CHECK_TRUE(host.calls.size() == expected.size())) {
      for (size_t i = 0; i < expected.size(); ++i) {
        CHECK_TRUE(host.calls[i].kind == expected[i].kind);
        CHECK_TRUE(host.calls[i].index == expected[i].index);
        CHECK_FLOAT_NEAR(host.calls[i].localStart, expected[i].localStart, 1e-6f);
        CHECK_FLOAT_NEAR(host.calls[i].localEnd, expected[i].localEnd, 1e-6f);
      }
    }
  }
  {
    ContinuousTrimTestHost host;
    host.lengths = {100.0f, 300.0f};
    CHECK_TRUE(ApplyContinuousTrim(&host, 0.75f, 0.25f));
    CHECK_TRUE(host.measureCount == 2u);
    const std::vector<ContinuousTrimTestCall> expected = {
        MakeTrimCall(ContinuousTrimTestCall::Kind::Drop, 0, 0.0f, 0.0f),
        MakeTrimCall(ContinuousTrimTestCall::Kind::Reverse, 1, 0.0f, 0.0f),
        MakeTrimCall(ContinuousTrimTestCall::Kind::Apply, 1, 100.0f / 300.0f, 1.0f)};
    if (CHECK_TRUE(host.calls.size() == expected.size())) {
      for (size_t i = 0; i < expected.size(); ++i) {
        CHECK_TRUE(host.calls[i].kind == expected[i].kind);
        CHECK_TRUE(host.calls[i].index == expected[i].index);
        CHECK_FLOAT_NEAR(host.calls[i].localStart, expected[i].localStart, 1e-6f);
        CHECK_FLOAT_NEAR(host.calls[i].localEnd, expected[i].localEnd, 1e-6f);
      }
    }
  }
  {
    ContinuousTrimTestHost host;
    host.lengths = {100.0f, 300.0f};
    host.failMeasureIndex = 1;
    CHECK_TRUE(!ApplyContinuousTrim(&host, 0.0f, 0.5f));
    CHECK_TRUE(host.measureCount == 2u);
    CHECK_TRUE(host.calls.empty());
  }
}

struct VectorScopeTestAffine {
  float tx = 0.0f;
  float scale = 1.0f;

  VectorScopeTestAffine operator*(const VectorScopeTestAffine& inner) const {
    VectorScopeTestAffine result;
    result.tx = scale * inner.tx + tx;
    result.scale = scale * inner.scale;
    return result;
  }

  void postConcat(const VectorScopeTestAffine& matrix) {
    *this = matrix * *this;
  }
};

VectorScopeTestAffine MakeVectorScopeAffine(float tx, float scale) {
  VectorScopeTestAffine matrix;
  matrix.tx = tx;
  matrix.scale = scale;
  return matrix;
}

struct VectorScopeCaptureTestEntry {
  VectorScopeRole role = VectorScopeRole::Other;
};

struct VectorScopeCaptureTestHost {
  VectorScopeRole scopeRole(const VectorScopeCaptureTestEntry& entry) const {
    return entry.role;
  }
};

struct VectorScopeTestIndexCollector {
  std::vector<size_t> indices = {};

  bool visit(size_t index, const VectorScopeCaptureTestEntry&) {
    indices.push_back(index);
    return true;
  }
};

struct VectorScopeTestGeometry {
  VectorScopeTestAffine matrix = {};
};

struct VectorScopeTestPainter {
  float alpha = 1.0f;
  VectorScopeTestAffine innerMatrix = {};
};

struct VectorScopeTestGroup {
  std::vector<VectorScopeTestGeometry> geometries = {};
  std::vector<VectorScopeTestPainter> painters = {};
};

struct VectorScopeTestGroupHost {
  using Scope = VectorScopeTestGroup;
  using Matrix = VectorScopeTestAffine;

  std::vector<VectorScopeTestGeometry>* scopeGeometries(Scope* scope) const {
    return scope != nullptr ? &scope->geometries : nullptr;
  }

  std::vector<VectorScopeTestPainter>* scopePainters(Scope* scope) const {
    return scope != nullptr ? &scope->painters : nullptr;
  }

  size_t scopeBoundary(const Scope& scope) const {
    return scope.geometries.size();
  }

  Matrix scopeComposeMatrix(const Matrix& outer, const Matrix& inner) const {
    return outer * inner;
  }

  void scopeApplyGroupMatrix(VectorScopeTestGeometry& geometry, const Matrix& matrix) const {
    geometry.matrix.postConcat(matrix);
  }

  void scopeApplyGroupAlpha(VectorScopeTestPainter& painter, float alpha) const {
    painter.alpha *= alpha;
  }
};

struct VectorScopeMergeTestEntry {
  VectorScopeRole role = VectorScopeRole::Other;
  int value = 0;
  bool empty = false;
  bool fail = false;
  VectorScopeTestAffine matrix = {};
  VectorScopeTestAffine groupMatrix = {};
  std::vector<VectorScopeMergeTestEntry> children = {};
};

struct VectorScopeMergeTestHost {
  using Entries = std::vector<VectorScopeMergeTestEntry>;
  using Matrix = VectorScopeTestAffine;

  Entries* entries = nullptr;
  std::vector<int> mergedValues = {};
  std::vector<Matrix> mergedTransforms = {};
  bool prepareCalled = false;
  bool prepareHasGeometry = false;
  bool prepareResult = true;
  bool clearCalled = false;
  size_t clearBegin = 0;
  bool appendCalled = false;
  bool appendHasGeometry = false;

  VectorScopeRole scopeRole(const VectorScopeMergeTestEntry& entry) const {
    return entry.role;
  }

  void scopePrepareEntry(const VectorScopeMergeTestEntry&) const {
  }

  const Entries* scopeGroupEntries(const VectorScopeMergeTestEntry& entry) const {
    return entry.role == VectorScopeRole::Group ? &entry.children : nullptr;
  }

  Matrix scopeIdentityMatrix() const {
    return Matrix();
  }

  Matrix scopeComposeMatrix(const Matrix& outer, const Matrix& inner) const {
    return outer * inner;
  }

  Matrix scopeGroupMatrix(const VectorScopeMergeTestEntry& entry) const {
    return entry.groupMatrix;
  }

  Matrix scopeEntryMatrix(const VectorScopeMergeTestEntry& entry) const {
    return entry.matrix;
  }

  VectorScopeSlotMerge scopeMergeSlot(const VectorScopeMergeTestEntry& entry,
                                      const Matrix& transform) {
    if (entry.role != VectorScopeRole::Shape && entry.role != VectorScopeRole::Text) {
      return VectorScopeSlotMerge::Empty;
    }
    if (entry.empty) {
      return VectorScopeSlotMerge::Empty;
    }
    if (entry.fail) {
      return VectorScopeSlotMerge::Failed;
    }
    mergedValues.push_back(entry.value);
    mergedTransforms.push_back(transform);
    return VectorScopeSlotMerge::Merged;
  }

  void scopeClearScope(size_t begin) {
    clearCalled = true;
    clearBegin = begin;
    if (entries != nullptr && begin < entries->size()) {
      entries->resize(begin);
    }
  }

  bool scopePrepareMerged(bool hasMergedGeometry) {
    prepareCalled = true;
    prepareHasGeometry = hasMergedGeometry;
    return prepareResult;
  }

  void scopeAppendMerged(bool hasMergedGeometry) {
    appendCalled = true;
    appendHasGeometry = hasMergedGeometry;
    if (entries != nullptr) {
      VectorScopeMergeTestEntry merged = {};
      merged.role = VectorScopeRole::Shape;
      merged.value = -1;
      entries->push_back(merged);
    }
  }
};

void TestVectorScopeCaptureSelectionAndPostCaptureSnapshot() {
  CHECK_TRUE(VectorScopeSelects(VectorScopeSelection::LiveGeometry, VectorScopeRole::Shape));
  CHECK_TRUE(VectorScopeSelects(VectorScopeSelection::LiveGeometry, VectorScopeRole::Text));
  CHECK_TRUE(!VectorScopeSelects(VectorScopeSelection::LiveGeometry, VectorScopeRole::Paint));
  CHECK_TRUE(!VectorScopeSelects(VectorScopeSelection::TextOnly, VectorScopeRole::Shape));
  CHECK_TRUE(VectorScopeSelects(VectorScopeSelection::TextOnly, VectorScopeRole::Text));

  std::vector<VectorScopeCaptureTestEntry> entries = {{VectorScopeRole::Shape},
                                                      {VectorScopeRole::Text},
                                                      {VectorScopeRole::Paint},
                                                      {VectorScopeRole::Shape}};
  VectorScopeCaptureTestHost host = {};
  const auto capture = CaptureVectorScope(entries, 0, 0.5f, &host);
  CHECK_TRUE(capture.begin == 0u);
  CHECK_TRUE(capture.end == 4u);
  CHECK_TRUE(capture.geometryCount == 3u);
  CHECK_FLOAT(capture.alpha, 0.5f);
  CHECK_TRUE(!capture.empty());

  VectorScopeTestIndexCollector textCollector = {};
  CHECK_TRUE(
      VisitVectorScopeSlots(entries, 0, VectorScopeSelection::TextOnly, &host, &textCollector));
  if (CHECK_TRUE(textCollector.indices.size() == 1u)) {
    CHECK_TRUE(textCollector.indices[0] == 1u);
  }

  entries.push_back({VectorScopeRole::Shape});
  entries[3].role = VectorScopeRole::Other;
  CHECK_TRUE(capture.end == 4u);
  CHECK_TRUE(capture.geometryCount == 3u);
  CHECK_FLOAT(capture.alpha, 0.5f);
}

void TestVectorScopeGroupCloseTransformsLiveMatrixAndChildAlphaOnly() {
  VectorScopeTestGroup parent = {};
  VectorScopeTestGroup child = {};
  VectorScopeTestGroupHost host = {};
  const auto parentFrame = OpenVectorScopeFrame(&host, child, VectorScopeTestAffine(), 1.0f);
  const auto childFrame =
      EnterVectorChildScope(&host, child, parentFrame, MakeVectorScopeAffine(10.0f, 1.0f), 0.5f);
  CHECK_TRUE(parentFrame.begin == 0u);
  CHECK_TRUE(childFrame.begin == 0u);
  CHECK_FLOAT(childFrame.matrix.tx, 10.0f);
  CHECK_FLOAT(childFrame.matrix.scale, 1.0f);
  CHECK_FLOAT(childFrame.alpha, 0.5f);
  VectorScopeTestGeometry geometry = {};
  geometry.matrix = MakeVectorScopeAffine(3.0f, 2.0f);
  child.geometries.push_back(geometry);
  VectorScopeTestPainter childPainter = {};
  childPainter.innerMatrix = geometry.matrix;
  child.painters.push_back(childPainter);
  VectorScopeTestPainter parentPainter = {};
  parentPainter.alpha = 0.25f;
  parent.painters.push_back(parentPainter);

  CloseVectorGroupScope<VectorScopeTestGroupHost>(&host, &parent, &child, childFrame);
  if (CHECK_TRUE(parent.geometries.size() == 1u)) {
    CHECK_FLOAT(parent.geometries[0].matrix.tx, 13.0f);
    CHECK_FLOAT(parent.geometries[0].matrix.scale, 2.0f);
  }
  if (CHECK_TRUE(parent.painters.size() == 2u)) {
    CHECK_FLOAT(parent.painters[0].alpha, 0.25f);
    CHECK_FLOAT(parent.painters[1].alpha, 0.5f);
    CHECK_FLOAT(parent.painters[1].innerMatrix.tx, 3.0f);
    CHECK_FLOAT(parent.painters[1].innerMatrix.scale, 2.0f);
  }
}

void TestVectorScopeMergeSelectsInOrderClearsPaintAndKeepsEmptyScopes() {
  VectorScopeMergeTestHost host = {};
  VectorScopeMergeTestHost::Entries entries = {};
  VectorScopeMergeTestEntry paint = {};
  paint.role = VectorScopeRole::Paint;
  entries.push_back(paint);
  VectorScopeMergeTestEntry first = {};
  first.role = VectorScopeRole::Shape;
  first.value = 7;
  first.matrix = MakeVectorScopeAffine(5.0f, 2.0f);
  entries.push_back(first);
  VectorScopeMergeTestEntry group = {};
  group.role = VectorScopeRole::Group;
  group.groupMatrix = MakeVectorScopeAffine(9.0f, 1.0f);
  VectorScopeMergeTestEntry child = {};
  child.role = VectorScopeRole::Shape;
  child.value = 11;
  child.matrix = MakeVectorScopeAffine(0.0f, 2.0f);
  group.children.push_back(child);
  entries.push_back(group);
  host.entries = &entries;
  auto status = MergeVectorScope<VectorScopeMergeTestHost>(&host, &entries, 0);
  CHECK_TRUE(status == VectorScopeMergeStatus::Replaced);
  CHECK_TRUE(host.prepareCalled);
  CHECK_TRUE(host.prepareHasGeometry);
  CHECK_TRUE(host.clearCalled);
  CHECK_TRUE(host.clearBegin == 0u);
  CHECK_TRUE(host.appendCalled);
  CHECK_TRUE(host.appendHasGeometry);
  if (CHECK_TRUE(host.mergedValues.size() == 2u)) {
    CHECK_TRUE(host.mergedValues[0] == 7);
    CHECK_TRUE(host.mergedValues[1] == 11);
  }
  if (CHECK_TRUE(host.mergedTransforms.size() == 2u)) {
    CHECK_FLOAT(host.mergedTransforms[0].tx, 5.0f);
    CHECK_FLOAT(host.mergedTransforms[0].scale, 2.0f);
    CHECK_FLOAT(host.mergedTransforms[1].tx, 9.0f);
    CHECK_FLOAT(host.mergedTransforms[1].scale, 2.0f);
  }
  if (CHECK_TRUE(entries.size() == 1u)) {
    CHECK_TRUE(entries[0].value == -1);
  }

  VectorScopeMergeTestHost paintOnlyHost = {};
  VectorScopeMergeTestHost::Entries paintOnly = {paint};
  paintOnlyHost.entries = &paintOnly;
  status = MergeVectorScope<VectorScopeMergeTestHost>(&paintOnlyHost, &paintOnly, 0);
  CHECK_TRUE(status == VectorScopeMergeStatus::NoGeometry);
  CHECK_TRUE(!paintOnlyHost.prepareCalled);
  CHECK_TRUE(!paintOnlyHost.clearCalled);
  CHECK_TRUE(!paintOnlyHost.appendCalled);
  if (CHECK_TRUE(paintOnly.size() == 1u)) {
    CHECK_TRUE(paintOnly[0].role == VectorScopeRole::Paint);
  }

  VectorScopeMergeTestHost emptyHost = {};
  VectorScopeMergeTestHost::Entries emptyScope = {paint};
  VectorScopeMergeTestEntry emptied = {};
  emptied.role = VectorScopeRole::Shape;
  emptied.empty = true;
  emptyScope.push_back(emptied);
  emptyHost.entries = &emptyScope;
  status = MergeVectorScope<VectorScopeMergeTestHost>(&emptyHost, &emptyScope, 0);
  CHECK_TRUE(status == VectorScopeMergeStatus::ReplacedEmpty);
  CHECK_TRUE(emptyHost.prepareCalled);
  CHECK_TRUE(!emptyHost.prepareHasGeometry);
  CHECK_TRUE(emptyHost.clearCalled);
  CHECK_TRUE(emptyHost.appendCalled);
  CHECK_TRUE(!emptyHost.appendHasGeometry);
  CHECK_TRUE(emptyHost.mergedValues.empty());
  if (CHECK_TRUE(emptyScope.size() == 1u)) {
    CHECK_TRUE(emptyScope[0].value == -1);
  }

  VectorScopeMergeTestHost failHost = {};
  VectorScopeMergeTestHost::Entries failScope = {paint};
  VectorScopeMergeTestEntry failing = {};
  failing.role = VectorScopeRole::Shape;
  failing.fail = true;
  failScope.push_back(failing);
  failHost.entries = &failScope;
  status = MergeVectorScope<VectorScopeMergeTestHost>(&failHost, &failScope, 0);
  CHECK_TRUE(status == VectorScopeMergeStatus::Failed);
  CHECK_TRUE(!failHost.prepareCalled);
  CHECK_TRUE(!failHost.clearCalled);
  CHECK_TRUE(!failHost.appendCalled);
  CHECK_TRUE(failScope.size() == 2u);

  VectorScopeMergeTestHost prepareFailHost = {};
  VectorScopeMergeTestHost::Entries prepareFailScope = {paint};
  VectorScopeMergeTestEntry prepared = {};
  prepared.role = VectorScopeRole::Shape;
  prepared.value = 3;
  prepareFailScope.push_back(prepared);
  prepareFailHost.entries = &prepareFailScope;
  prepareFailHost.prepareResult = false;
  status = MergeVectorScope<VectorScopeMergeTestHost>(&prepareFailHost, &prepareFailScope, 0);
  CHECK_TRUE(status == VectorScopeMergeStatus::Failed);
  CHECK_TRUE(prepareFailHost.prepareCalled);
  CHECK_TRUE(prepareFailHost.prepareHasGeometry);
  CHECK_TRUE(!prepareFailHost.clearCalled);
  CHECK_TRUE(!prepareFailHost.appendCalled);
  if (CHECK_TRUE(prepareFailScope.size() == 2u)) {
    CHECK_TRUE(prepareFailScope[1].value == 3);
  }
}

void TestVectorScopeMergeRejectsDeepNestedGroupsAtomically() {
  VectorScopeMergeTestHost host = {};
  VectorScopeMergeTestHost::Entries entries(1);
  entries[0].role = VectorScopeRole::Group;
  VectorScopeMergeTestEntry* current = &entries[0];
  for (size_t depth = 0; depth < MaxVectorScopeDepth; ++depth) {
    VectorScopeMergeTestEntry group = {};
    group.role = VectorScopeRole::Group;
    current->children.push_back(group);
    current = &current->children.back();
  }
  VectorScopeMergeTestEntry leaf = {};
  leaf.role = VectorScopeRole::Shape;
  leaf.value = 1;
  current->children.push_back(leaf);
  host.entries = &entries;
  const auto status = MergeVectorScope<VectorScopeMergeTestHost>(&host, &entries, 0);
  CHECK_TRUE(status == VectorScopeMergeStatus::Failed);
  CHECK_TRUE(!host.prepareCalled);
  CHECK_TRUE(!host.clearCalled);
  if (CHECK_TRUE(entries.size() == 1u)) {
    CHECK_TRUE(entries[0].role == VectorScopeRole::Group);
  }
}

TrimStep MakeTrimStep(uint64_t modifierId, TrimSlotAction action, bool reverseInput,
                      float localStart, float localEnd) {
  TrimStep step = {};
  step.modifierId = modifierId;
  step.action = action;
  step.reverseInput = reverseInput;
  step.localStart = localStart;
  step.localEnd = localEnd;
  return step;
}

bool TrimStepEqual(const TrimStep& actual, const TrimStep& expected, float tolerance = 1e-6f) {
  return actual.modifierId == expected.modifierId && actual.action == expected.action &&
         actual.reverseInput == expected.reverseInput &&
         std::fabs(actual.localStart - expected.localStart) <= tolerance &&
         std::fabs(actual.localEnd - expected.localEnd) <= tolerance;
}

bool TrimStepsEqual(const std::vector<TrimStep>& actual, const std::vector<TrimStep>& expected,
                    float tolerance = 1e-6f) {
  if (actual.size() != expected.size()) {
    return false;
  }
  for (size_t index = 0; index < actual.size(); ++index) {
    if (!TrimStepEqual(actual[index], expected[index], tolerance)) {
      return false;
    }
  }
  return true;
}

void CheckTrimSteps(const std::vector<TrimStep>& actual, const std::vector<TrimStep>& expected,
                    const char* file, int line, const char* label = "trim steps") {
  ++gCheckCount;
  if (!TrimStepsEqual(actual, expected)) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: trim steps differ (expected %zu, got %zu)", label,
                  expected.size(), actual.size());
    ReportFailure(file, line, message);
  }
}

RepeaterCopyValues MakeRepeaterValues(float copies, float positionX, float endAlpha = 1.0f) {
  RepeaterCopyValues values = {};
  values.copies = copies;
  values.offset = 0.0f;
  values.anchorX = 0.0f;
  values.anchorY = 0.0f;
  values.positionX = positionX;
  values.positionY = 0.0f;
  values.rotation = 0.0f;
  values.scaleX = 1.0f;
  values.scaleY = 1.0f;
  values.startAlpha = 1.0f;
  values.endAlpha = endAlpha;
  return values;
}

struct EvaluatorCall {
  GeometryId geometryId = 0;
  std::vector<TrimStep> trims = {};
};

struct TestGeometryEvaluator final : GeometryEvaluator {
  std::unordered_map<GeometryId, float> lengths = {};
  bool failAll = false;
  bool failGeometry = false;
  GeometryId failGeometryId = 0;
  mutable std::vector<EvaluatorCall> calls = {};

  bool measureLength(GeometryId geometryId, const std::vector<TrimStep>& trims,
                     float* outLength) const override {
    calls.push_back(EvaluatorCall{geometryId, trims});
    if (outLength == nullptr || failAll) {
      return false;
    }
    if (failGeometry && geometryId == failGeometryId) {
      return false;
    }
    const auto found = lengths.find(geometryId);
    *outLength = found != lengths.end() ? found->second : 0.0f;
    return true;
  }
};

VectorStatus FlushPendingForTest(VectorLayout* layout) {
  const Matrix identity = {};
  const VectorStatus beginStatus = layout->beginGroup(identity, 1.0f);
  if (beginStatus != VectorStatus::Ok) {
    return beginStatus;
  }
  return layout->endGroup();
}

bool RepeatValuesNearlyEqual(const RepeaterCopyValues& actual, const RepeaterCopyValues& expected) {
  return NearlyEquals(actual.copies, expected.copies, 1e-5f) &&
         NearlyEquals(actual.offset, expected.offset, 1e-5f) &&
         NearlyEquals(actual.anchorX, expected.anchorX, 1e-5f) &&
         NearlyEquals(actual.anchorY, expected.anchorY, 1e-5f) &&
         NearlyEquals(actual.positionX, expected.positionX, 1e-5f) &&
         NearlyEquals(actual.positionY, expected.positionY, 1e-5f) &&
         NearlyEquals(actual.rotation, expected.rotation, 1e-5f) &&
         NearlyEquals(actual.scaleX, expected.scaleX, 1e-5f) &&
         NearlyEquals(actual.scaleY, expected.scaleY, 1e-5f) &&
         NearlyEquals(actual.startAlpha, expected.startAlpha, 1e-5f) &&
         NearlyEquals(actual.endAlpha, expected.endAlpha, 1e-5f);
}

bool LayoutResultsEqual(const VectorLayoutResult& actual, const VectorLayoutResult& expected) {
  if (actual.status != expected.status || actual.hasTrailingRepeat != expected.hasTrailingRepeat ||
      actual.unboundGeometryIndices != expected.unboundGeometryIndices) {
    return false;
  }
  if (actual.hasTrailingRepeat) {
    if (!RepeatValuesNearlyEqual(actual.trailingRepeat.values, expected.trailingRepeat.values) ||
        actual.trailingRepeat.order != expected.trailingRepeat.order ||
        actual.trailingRepeat.repeaterId != expected.trailingRepeat.repeaterId ||
        !MatricesEqual(actual.trailingRepeat.rootMatrix, expected.trailingRepeat.rootMatrix) ||
        actual.trailingRepeat.rootAlpha != expected.trailingRepeat.rootAlpha) {
      return false;
    }
  }
  if (actual.geometries.size() != expected.geometries.size() ||
      actual.styles.size() != expected.styles.size()) {
    return false;
  }
  for (size_t index = 0; index < actual.geometries.size(); ++index) {
    const auto& left = actual.geometries[index];
    const auto& right = expected.geometries[index];
    if (left.instanceId != right.instanceId || left.geometryId != right.geometryId ||
        left.role != right.role || left.dropped != right.dropped ||
        !TrimStepsEqual(left.trims, right.trims, 1e-3f) ||
        !MatricesEqual(left.matrix, right.matrix, 1e-3f) ||
        left.copies.size() != right.copies.size()) {
      return false;
    }
    for (size_t copy = 0; copy < left.copies.size(); ++copy) {
      if (left.copies[copy].repeaterId != right.copies[copy].repeaterId ||
          left.copies[copy].copyIndex != right.copies[copy].copyIndex) {
        return false;
      }
    }
  }
  for (size_t index = 0; index < actual.styles.size(); ++index) {
    const auto& left = actual.styles[index];
    const auto& right = expected.styles[index];
    if (left.styleId != right.styleId || !NearlyEquals(left.opacity, right.opacity, 1e-4f) ||
        left.bindings.size() != right.bindings.size()) {
      return false;
    }
    for (size_t bindingIndex = 0; bindingIndex < left.bindings.size(); ++bindingIndex) {
      const auto& leftBinding = left.bindings[bindingIndex];
      const auto& rightBinding = right.bindings[bindingIndex];
      if (leftBinding.instanceId != rightBinding.instanceId ||
          !MatricesEqual(leftBinding.bindingMatrix, rightBinding.bindingMatrix, 1e-3f) ||
          !MatricesEqual(leftBinding.finalMatrix, rightBinding.finalMatrix, 1e-3f)) {
        return false;
      }
    }
  }
  return true;
}

VectorLayoutResult ExpandTrailingRepeatHost(const VectorLayoutResult& result) {
  if (result.status != VectorStatus::Ok || !result.hasTrailingRepeat) {
    return result;
  }
  const TrailingRepeat& trailing = result.trailingRepeat;
  const RepeaterCopiesPlan plan =
      ResolveRepeaterCopies(static_cast<double>(trailing.values.copies));
  if (plan.kind != RepeaterCopiesKind::Positive) {
    return result;
  }
  std::unordered_map<uint64_t, size_t> baseIndex = {};
  uint64_t nextInstanceId = 1;
  for (size_t index = 0; index < result.geometries.size(); ++index) {
    baseIndex[result.geometries[index].instanceId] = index;
    if (result.geometries[index].instanceId >= nextInstanceId) {
      nextInstanceId = result.geometries[index].instanceId + 1;
    }
  }
  VectorLayoutResult expanded = {};
  expanded.status = result.status;
  const RepeaterDrawOrder drawOrder = RepeaterDrawOrderFor(trailing.order, plan.count);
  for (int slot = 0; slot < drawOrder.count; ++slot) {
    const int copyIndex = drawOrder.CopyIndexAt(slot);
    const RepeaterCopyResult copy =
        EvaluateRepeaterCopy(trailing.values, static_cast<size_t>(copyIndex));
    if (copy.state != RepeaterCopyState::Ready) {
      continue;
    }
    const Matrix pose = {copy.pose.a, copy.pose.c, copy.pose.tx,
                         copy.pose.b, copy.pose.d, copy.pose.ty};
    std::vector<size_t> copySlotForBase(result.geometries.size(), 0);
    for (size_t index = 0; index < result.geometries.size(); ++index) {
      const auto& base = result.geometries[index];
      VectorGeometryEntry entry = {};
      entry.instanceId = nextInstanceId;
      nextInstanceId += 1;
      entry.geometryId = base.geometryId;
      entry.role = base.role;
      entry.trims = base.trims;
      entry.dropped = base.dropped;
      entry.matrix = ComposeMatrix(trailing.rootMatrix, ComposeMatrix(pose, base.matrix));
      entry.copies.reserve(base.copies.size() + 1);
      entry.copies.push_back({trailing.repeaterId, static_cast<size_t>(copyIndex)});
      entry.copies.insert(entry.copies.end(), base.copies.begin(), base.copies.end());
      copySlotForBase[index] = expanded.geometries.size();
      expanded.geometries.push_back(std::move(entry));
    }
    for (const auto& style : result.styles) {
      VectorStyleEntry entry = {};
      entry.styleId = style.styleId;
      entry.opacity = (style.opacity * copy.alpha) * trailing.rootAlpha;
      entry.bindings.reserve(style.bindings.size());
      for (const auto& binding : style.bindings) {
        const auto found = baseIndex.find(binding.instanceId);
        if (found == baseIndex.end()) {
          continue;
        }
        const size_t newIndex = copySlotForBase[found->second];
        VectorStyleBinding bound = {};
        bound.instanceId = expanded.geometries[newIndex].instanceId;
        bound.bindingMatrix = binding.bindingMatrix;
        bound.finalMatrix = expanded.geometries[newIndex].matrix;
        entry.bindings.push_back(bound);
      }
      expanded.styles.push_back(std::move(entry));
    }
  }
  std::unordered_map<uint64_t, size_t> expandedIndex = {};
  expandedIndex.reserve(expanded.geometries.size());
  for (size_t index = 0; index < expanded.geometries.size(); ++index) {
    expandedIndex[expanded.geometries[index].instanceId] = index;
  }
  std::vector<bool> bound(expanded.geometries.size(), false);
  for (const auto& style : expanded.styles) {
    for (const auto& binding : style.bindings) {
      const auto found = expandedIndex.find(binding.instanceId);
      if (found != expandedIndex.end()) {
        bound[found->second] = true;
      }
    }
  }
  for (size_t index = 0; index < bound.size(); ++index) {
    if (!bound[index]) {
      expanded.unboundGeometryIndices.push_back(index);
    }
  }
  return expanded;
}

void BuildPendingLayout(VectorLayout* layout) {
  CHECK_TRUE(layout->addGeometry(10, MakeTranslate(10.0f, 0.0f)) == VectorStatus::Ok);
  CHECK_TRUE(layout->addStyle({5, 0.9f}) == VectorStatus::Ok);
  CHECK_TRUE(layout->repeat(MakeRepeaterValues(2.0f, 100.0f, 0.0f), RepeaterOrder::AboveOriginal,
                            7) == VectorStatus::Ok);
}

void TestVectorLayoutBasicCapture() {
  const Matrix identity = {};
  VectorLayout layout;
  CHECK_TRUE(layout.addGeometry(10, MakeTranslate(10.0f, 0.0f), 4) == VectorStatus::Ok);
  CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 3.0f)) == VectorStatus::Ok);
  CHECK_TRUE(layout.addStyle({100, 0.5f}) == VectorStatus::Ok);
  CHECK_TRUE(layout.addGeometry(30, MakeTranslate(4.0f, 5.0f)) == VectorStatus::Ok);
  auto result = layout.finish();
  CHECK_TRUE(result.ok());
  CHECK_TRUE(!result.hasTrailingRepeat);
  CHECK_TRUE(result.geometries.size() == 3);
  CHECK_TRUE(result.styles.size() == 1);
  if (CHECK_TRUE(result.geometries.size() == 3 && result.styles.size() == 1)) {
    CHECK_TRUE(result.geometries[0].instanceId == 1);
    CHECK_TRUE(result.geometries[1].instanceId == 2);
    CHECK_TRUE(result.geometries[2].instanceId == 3);
    CHECK_TRUE(result.geometries[0].geometryId == 10);
    CHECK_TRUE(result.geometries[1].geometryId == 20);
    CHECK_TRUE(result.geometries[2].geometryId == 30);
    CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, MakeTranslate(10.0f, 0.0f)));
    CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(2.0f, 3.0f)));
    CHECK_TRUE(MatricesEqual(result.geometries[2].matrix, MakeTranslate(4.0f, 5.0f)));
    CHECK_TRUE(result.geometries[0].trims.empty());
    CHECK_TRUE(!result.geometries[0].dropped);
    CHECK_TRUE(result.geometries[0].copies.empty());
    const auto& style = result.styles[0];
    CHECK_TRUE(style.styleId == 100);
    CHECK_FLOAT_NEAR(style.opacity, 0.5f, 1e-6f);
    if (CHECK_TRUE(style.bindings.size() == 2)) {
      CHECK_TRUE(style.bindings[0].instanceId == 1);
      CHECK_TRUE(MatricesEqual(style.bindings[0].bindingMatrix, MakeTranslate(10.0f, 0.0f)));
      CHECK_TRUE(MatricesEqual(style.bindings[0].finalMatrix, MakeTranslate(10.0f, 0.0f)));
      CHECK_TRUE(style.bindings[1].instanceId == 2);
      CHECK_TRUE(MatricesEqual(style.bindings[1].bindingMatrix, MakeTranslate(2.0f, 3.0f)));
      CHECK_TRUE(MatricesEqual(style.bindings[1].finalMatrix, MakeTranslate(2.0f, 3.0f)));
    }
  }
  if (CHECK_TRUE(result.unboundGeometryIndices.size() == 1)) {
    CHECK_TRUE(result.unboundGeometryIndices[0] == 2);
  }

  VectorLayout noGeometry;
  CHECK_TRUE(noGeometry.addStyle({1, 0.5f}) == VectorStatus::Ok);
  auto noGeometryResult = noGeometry.finish();
  CHECK_TRUE(noGeometryResult.ok());
  CHECK_TRUE(noGeometryResult.styles.empty());
  CHECK_TRUE(noGeometryResult.geometries.empty());

  VectorLayout styleBeforeGeometry;
  CHECK_TRUE(styleBeforeGeometry.addStyle({2, 0.5f}) == VectorStatus::Ok);
  CHECK_TRUE(styleBeforeGeometry.addGeometry(40, identity) == VectorStatus::Ok);
  auto styleBeforeResult = styleBeforeGeometry.finish();
  CHECK_TRUE(styleBeforeResult.ok());
  CHECK_TRUE(styleBeforeResult.styles.empty());
  CHECK_TRUE(styleBeforeResult.unboundGeometryIndices.size() == 1);
  if (styleBeforeResult.unboundGeometryIndices.size() == 1) {
    CHECK_TRUE(styleBeforeResult.unboundGeometryIndices[0] == 0);
  }

  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  Matrix badMatrix = identity;
  badMatrix.scaleX = nan;
  Matrix badMatrix2 = identity;
  badMatrix2.translateY = inf;
  VectorLayout invalidInputs;
  CHECK_TRUE(invalidInputs.addGeometry(1, badMatrix) == VectorStatus::InvalidInput);
  CHECK_TRUE(invalidInputs.addGeometry(1, badMatrix2) == VectorStatus::InvalidInput);
  CHECK_TRUE(invalidInputs.addStyle({1, nan}) == VectorStatus::InvalidInput);
  CHECK_TRUE(invalidInputs.addStyle({1, inf}) == VectorStatus::InvalidInput);
  CHECK_TRUE(invalidInputs.beginGroup(badMatrix, 1.0f) == VectorStatus::InvalidInput);
  CHECK_TRUE(invalidInputs.beginGroup(identity, nan) == VectorStatus::InvalidInput);
  CHECK_TRUE(invalidInputs.status() == VectorStatus::Ok);
  auto invalidResult = invalidInputs.finish();
  CHECK_TRUE(invalidResult.ok());
  CHECK_TRUE(invalidResult.geometries.empty());
  CHECK_TRUE(invalidResult.styles.empty());

  VectorLayout badBeginGroup;
  CHECK_TRUE(badBeginGroup.beginGroup(badMatrix, 1.0f) == VectorStatus::InvalidInput);
  CHECK_TRUE(badBeginGroup.addGeometry(5, identity) == VectorStatus::Ok);
  CHECK_TRUE(badBeginGroup.status() == VectorStatus::Ok);
  auto badBeginResult = badBeginGroup.finish();
  CHECK_TRUE(badBeginResult.ok());
  CHECK_TRUE(badBeginResult.geometries.size() == 1);
}

void TestVectorLayoutGroupScopes() {
  const Matrix identity = {};
  {
    VectorLayout layout;
    CHECK_TRUE(layout.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(11, MakeTranslate(10.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({501, 0.8f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.endGroup() == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({502, 0.4f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(12, MakeTranslate(5.0f, 6.0f)) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    CHECK_TRUE(result.styles.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 2)) {
      CHECK_TRUE(result.geometries[0].instanceId == 1);
      CHECK_TRUE(result.geometries[1].instanceId == 2);
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, MakeTranslate(110.0f, 0.0f)));
      CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(5.0f, 6.0f)));
      CHECK_TRUE(result.styles[0].styleId == 501);
      CHECK_FLOAT_NEAR(result.styles[0].opacity, 0.4f, 1e-5f);
      CHECK_TRUE(result.styles[1].styleId == 502);
      CHECK_FLOAT_NEAR(result.styles[1].opacity, 0.4f, 1e-5f);
      if (CHECK_TRUE(result.styles[0].bindings.size() == 1 &&
                     result.styles[1].bindings.size() == 1)) {
        CHECK_TRUE(
            MatricesEqual(result.styles[0].bindings[0].bindingMatrix, MakeTranslate(10.0f, 0.0f)));
        CHECK_TRUE(
            MatricesEqual(result.styles[0].bindings[0].finalMatrix, MakeTranslate(110.0f, 0.0f)));
        CHECK_TRUE(
            MatricesEqual(result.styles[1].bindings[0].bindingMatrix, MakeTranslate(110.0f, 0.0f)));
        CHECK_TRUE(
            MatricesEqual(result.styles[1].bindings[0].finalMatrix, MakeTranslate(110.0f, 0.0f)));
      }
    }
    if (CHECK_TRUE(result.unboundGeometryIndices.size() == 1)) {
      CHECK_TRUE(result.unboundGeometryIndices[0] == 1);
    }
  }
  {
    VectorLayout nested;
    CHECK_TRUE(nested.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(nested.beginGroup(MakeScale(2.0f, 2.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(nested.addGeometry(1, MakeTranslate(10.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(nested.addStyle({1, 0.8f}) == VectorStatus::Ok);
    CHECK_TRUE(nested.endGroup() == VectorStatus::Ok);
    CHECK_TRUE(nested.addStyle({2, 0.4f}) == VectorStatus::Ok);
    CHECK_TRUE(nested.endGroup() == VectorStatus::Ok);
    auto result = nested.finish();
    CHECK_TRUE(result.ok());
    Matrix expectedFinal = MakeScale(2.0f, 2.0f);
    expectedFinal.translateX = 120.0f;
    Matrix expectedCaptured = MakeScale(2.0f, 2.0f);
    expectedCaptured.translateX = 20.0f;
    CHECK_TRUE(result.geometries.size() == 1);
    CHECK_TRUE(result.styles.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 1 && result.styles.size() == 2)) {
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, expectedFinal));
      CHECK_FLOAT_NEAR(result.styles[0].opacity, 0.2f, 1e-5f);
      CHECK_FLOAT_NEAR(result.styles[1].opacity, 0.2f, 1e-5f);
      if (CHECK_TRUE(result.styles[0].bindings.size() == 1 &&
                     result.styles[1].bindings.size() == 1)) {
        CHECK_TRUE(
            MatricesEqual(result.styles[0].bindings[0].bindingMatrix, MakeTranslate(10.0f, 0.0f)));
        CHECK_TRUE(MatricesEqual(result.styles[0].bindings[0].finalMatrix, expectedFinal));
        CHECK_TRUE(MatricesEqual(result.styles[1].bindings[0].bindingMatrix, expectedCaptured));
        CHECK_TRUE(MatricesEqual(result.styles[1].bindings[0].finalMatrix, expectedFinal));
      }
    }
  }
  {
    VectorLayout ordered;
    CHECK_TRUE(ordered.addGeometry(21, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(ordered.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(ordered.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(ordered.addGeometry(22, MakeTranslate(2.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(ordered.addStyle({2, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(ordered.endGroup() == VectorStatus::Ok);
    CHECK_TRUE(ordered.addGeometry(23, MakeTranslate(3.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(ordered.addStyle({3, 1.0f}) == VectorStatus::Ok);
    auto result = ordered.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 3);
    CHECK_TRUE(result.styles.size() == 3);
    if (CHECK_TRUE(result.geometries.size() == 3 && result.styles.size() == 3)) {
      CHECK_TRUE(result.geometries[0].geometryId == 21);
      CHECK_TRUE(result.geometries[1].geometryId == 22);
      CHECK_TRUE(result.geometries[2].geometryId == 23);
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, MakeTranslate(1.0f, 0.0f)));
      CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(102.0f, 0.0f)));
      CHECK_TRUE(MatricesEqual(result.geometries[2].matrix, MakeTranslate(3.0f, 0.0f)));
      CHECK_TRUE(result.styles[0].styleId == 1);
      CHECK_TRUE(result.styles[1].styleId == 2);
      CHECK_TRUE(result.styles[2].styleId == 3);
      CHECK_FLOAT_NEAR(result.styles[1].opacity, 0.5f, 1e-5f);
      CHECK_FLOAT_NEAR(result.styles[2].opacity, 1.0f, 1e-5f);
      if (CHECK_TRUE(result.styles[1].bindings.size() == 1)) {
        CHECK_TRUE(result.styles[1].bindings[0].instanceId == result.geometries[1].instanceId);
        CHECK_TRUE(
            MatricesEqual(result.styles[1].bindings[0].bindingMatrix, MakeTranslate(2.0f, 0.0f)));
        CHECK_TRUE(
            MatricesEqual(result.styles[1].bindings[0].finalMatrix, MakeTranslate(102.0f, 0.0f)));
      }
      if (CHECK_TRUE(result.styles[2].bindings.size() == 3)) {
        CHECK_TRUE(
            MatricesEqual(result.styles[2].bindings[0].bindingMatrix, MakeTranslate(1.0f, 0.0f)));
        CHECK_TRUE(
            MatricesEqual(result.styles[2].bindings[1].bindingMatrix, MakeTranslate(102.0f, 0.0f)));
        CHECK_TRUE(
            MatricesEqual(result.styles[2].bindings[2].bindingMatrix, MakeTranslate(3.0f, 0.0f)));
      }
    }
  }
  {
    VectorLayout emptyChild;
    CHECK_TRUE(emptyChild.addGeometry(1, identity) == VectorStatus::Ok);
    CHECK_TRUE(emptyChild.beginGroup(identity, 0.25f) == VectorStatus::Ok);
    CHECK_TRUE(emptyChild.addStyle({60, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(emptyChild.addGeometry(2, identity) == VectorStatus::Ok);
    CHECK_TRUE(emptyChild.endGroup() == VectorStatus::Ok);
    auto result = emptyChild.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    CHECK_TRUE(result.styles.empty());
    if (CHECK_TRUE(result.unboundGeometryIndices.size() == 2)) {
      CHECK_TRUE(result.unboundGeometryIndices[0] == 0);
      CHECK_TRUE(result.unboundGeometryIndices[1] == 1);
    }
  }
  {
    VectorLayout groupOverflow;
    CHECK_TRUE(groupOverflow.beginGroup(MakeScale(3.0e38f, 1.0f), 1.0f) == VectorStatus::Ok);
    CHECK_TRUE(groupOverflow.addGeometry(1, MakeTranslate(3.0e38f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(groupOverflow.endGroup() == VectorStatus::SizeOverflow);
    CHECK_TRUE(groupOverflow.status() == VectorStatus::SizeOverflow);
    auto result = groupOverflow.finish();
    CHECK_TRUE(result.status == VectorStatus::SizeOverflow);
    CHECK_TRUE(result.geometries.empty());
    CHECK_TRUE(groupOverflow.addGeometry(2, identity) == VectorStatus::SizeOverflow);
  }
  {
    VectorLayout alphaOverflow;
    CHECK_TRUE(alphaOverflow.beginGroup(identity, 3.0e38f) == VectorStatus::Ok);
    CHECK_TRUE(alphaOverflow.addGeometry(1, identity) == VectorStatus::Ok);
    CHECK_TRUE(alphaOverflow.addStyle({1, 3.0e38f}) == VectorStatus::Ok);
    CHECK_TRUE(alphaOverflow.endGroup() == VectorStatus::SizeOverflow);
    CHECK_TRUE(alphaOverflow.status() == VectorStatus::SizeOverflow);
  }
  {
    VectorLayout deep;
    for (size_t depth = 0; depth < MaxVectorScopeDepth; ++depth) {
      CHECK_TRUE(deep.beginGroup(identity, 1.0f) == VectorStatus::Ok);
    }
    CHECK_TRUE(deep.beginGroup(identity, 1.0f) == VectorStatus::GroupDepthExceeded);
    CHECK_TRUE(deep.status() == VectorStatus::GroupDepthExceeded);
    auto result = deep.finish();
    CHECK_TRUE(result.status == VectorStatus::GroupDepthExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout openGroup;
    CHECK_TRUE(openGroup.beginGroup(identity, 1.0f) == VectorStatus::Ok);
    CHECK_TRUE(openGroup.addGeometry(1, identity) == VectorStatus::Ok);
    auto result = openGroup.finish();
    CHECK_TRUE(result.status == VectorStatus::InvalidGroup);
    CHECK_TRUE(result.geometries.empty());
    CHECK_TRUE(openGroup.status() == VectorStatus::InvalidGroup);
    CHECK_TRUE(openGroup.addGeometry(2, identity) == VectorStatus::InvalidGroup);
    CHECK_TRUE(openGroup.finish().status == VectorStatus::InvalidGroup);
  }
  {
    VectorLayout extraEnd;
    CHECK_TRUE(extraEnd.endGroup() == VectorStatus::InvalidGroup);
    CHECK_TRUE(extraEnd.status() == VectorStatus::InvalidGroup);
    CHECK_TRUE(extraEnd.addGeometry(1, identity) == VectorStatus::InvalidGroup);
    CHECK_TRUE(extraEnd.finish().geometries.empty());
  }
}

void TestVectorLayoutSeparateTrim() {
  const Matrix identity = {};
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  {
    VectorLayout basic;
    CHECK_TRUE(basic.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(basic.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 900) == VectorStatus::Ok);
    auto result = basic.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      const auto& geometry = result.geometries[0];
      CHECK_TRUE(geometry.geometryId == 10);
      CHECK_TRUE(!geometry.dropped);
      CheckTrimSteps(geometry.trims, {MakeTrimStep(900, TrimSlotAction::Apply, false, 0.5f, 1.0f)},
                     __FILE__, __LINE__);
    }
  }
  {
    VectorLayout offset;
    CHECK_TRUE(offset.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(offset.trimPath(0.0f, 0.5f, 180.0f, TrimKind::Separate, 901) == VectorStatus::Ok);
    CHECK_TRUE(offset.trimPath(0.75f, 0.25f, 90.0f, TrimKind::Separate, 902) == VectorStatus::Ok);
    auto result = offset.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(901, TrimSlotAction::Apply, false, 0.5f, 1.0f),
                      MakeTrimStep(902, TrimSlotAction::Apply, false, 1.0f, 0.5f)},
                     __FILE__, __LINE__);
      CHECK_TRUE(!result.geometries[0].dropped);
    }
  }
  {
    VectorLayout unchanged;
    CHECK_TRUE(unchanged.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(unchanged.trimPath(0.0f, 1.0f, 0.0f, TrimKind::Separate, 1) == VectorStatus::Ok);
    CHECK_TRUE(unchanged.trimPath(0.25f, 1.25f, 0.0f, TrimKind::Separate, 2) == VectorStatus::Ok);
    CHECK_TRUE(unchanged.trimPath(0.0f, 1.0f, 180.0f, TrimKind::Separate, 3) == VectorStatus::Ok);
    CHECK_TRUE(unchanged.trimPath(0.0f, 1.0f, 0.0f, TrimKind::Continuous, 4, nullptr) ==
               VectorStatus::Ok);
    auto result = unchanged.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CHECK_TRUE(result.geometries[0].trims.empty());
      CHECK_TRUE(!result.geometries[0].dropped);
    }
  }
  {
    VectorLayout noSlots;
    CHECK_TRUE(noSlots.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Separate, 1) == VectorStatus::Ok);
    CHECK_TRUE(noSlots.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 2, nullptr) ==
               VectorStatus::Ok);
    CHECK_TRUE(noSlots.status() == VectorStatus::Ok);
    CHECK_TRUE(noSlots.trimPath(0.0f, 0.5f, 0.0f, static_cast<TrimKind>(8), 3) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(noSlots.status() == VectorStatus::Ok);
  }
  {
    VectorLayout chain;
    CHECK_TRUE(chain.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(chain.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 1) == VectorStatus::Ok);
    CHECK_TRUE(chain.trimPath(0.25f, 0.75f, 0.0f, TrimKind::Separate, 2) == VectorStatus::Ok);
    auto result = chain.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CHECK_TRUE(result.geometries[0].geometryId == 10);
      CHECK_TRUE(!result.geometries[0].dropped);
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(1, TrimSlotAction::Apply, false, 0.5f, 1.0f),
                      MakeTrimStep(2, TrimSlotAction::Apply, false, 0.25f, 0.75f)},
                     __FILE__, __LINE__);
    }
  }
  {
    VectorLayout droppedChain;
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}};
    CHECK_TRUE(droppedChain.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(droppedChain.trimPath(0.0f, 0.0f, 0.0f, TrimKind::Continuous, 5, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(droppedChain.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 6) == VectorStatus::Ok);
    auto result = droppedChain.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CHECK_TRUE(result.geometries[0].dropped);
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(5, TrimSlotAction::Drop, false, 0.0f, 0.0f),
                      MakeTrimStep(6, TrimSlotAction::Apply, false, 0.5f, 1.0f)},
                     __FILE__, __LINE__);
    }
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 3;
    VectorLayout shared(budget);
    CHECK_TRUE(shared.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(shared.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(shared.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 1) == VectorStatus::Ok);
    auto sharedResult = shared.finish();
    CHECK_TRUE(sharedResult.ok());
    CHECK_TRUE(sharedResult.geometries.size() == 2);
    for (const auto& entry : sharedResult.geometries) {
      CHECK_TRUE(
          TrimStepsEqual(entry.trims, {MakeTrimStep(1, TrimSlotAction::Apply, false, 0.5f, 1.0f)}));
    }
    CHECK_TRUE(shared.addGeometry(20, identity) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(shared.status() == VectorStatus::BudgetExceeded);
    auto failedResult = shared.finish();
    CHECK_TRUE(failedResult.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(failedResult.geometries.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 3;
    VectorLayout distinct(budget);
    CHECK_TRUE(distinct.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(distinct.addGeometry(11, identity) == VectorStatus::Ok);
    CHECK_TRUE(distinct.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 1) ==
               VectorStatus::BudgetExceeded);
    CHECK_TRUE(distinct.status() == VectorStatus::BudgetExceeded);
    auto result = distinct.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 4;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             7) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 9) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2)) {
      for (size_t index = 0; index < 2; ++index) {
        const auto& geometry = result.geometries[index];
        CHECK_TRUE(geometry.geometryId == 10);
        CHECK_TRUE(MatricesEqual(
            geometry.matrix, MakeTranslate(1.0f + 10.0f * static_cast<float>(index), 0.0f), 1e-3f));
        CheckTrimSteps(geometry.trims, {MakeTrimStep(9, TrimSlotAction::Apply, false, 0.5f, 1.0f)},
                       __FILE__, __LINE__);
        if (CHECK_TRUE(geometry.copies.size() == 1)) {
          CHECK_TRUE(geometry.copies[0].repeaterId == 7);
          CHECK_TRUE(geometry.copies[0].copyIndex == index);
        }
      }
    }
  }
  {
    VectorLayout depth;
    CHECK_TRUE(depth.addGeometry(10, identity) == VectorStatus::Ok);
    for (size_t index = 0; index < MaxVectorScopeDepth; ++index) {
      CHECK_TRUE(depth.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 2000 + index) ==
                 VectorStatus::Ok);
    }
    CHECK_TRUE(depth.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 3000) ==
               VectorStatus::BudgetExceeded);
    CHECK_TRUE(depth.status() == VectorStatus::BudgetExceeded);
    auto result = depth.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    TestGeometryEvaluator evaluator;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Separate, 1, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(evaluator.calls.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(nan, 0.5f, 0.0f, TrimKind::Separate, 1) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, inf, TrimKind::Separate, 2) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(layout.trimPath(-3.0e38f, 3.0e38f, 0.0f, TrimKind::Separate, 3) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, static_cast<TrimKind>(7), 4) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CHECK_TRUE(result.geometries[0].trims.empty());
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             7) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(nan, 0.5f, 0.0f, TrimKind::Separate, 1) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(layout.trimPath(0.0f, 1.0f, 0.0f, TrimKind::Separate, 2) == VectorStatus::Ok);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CHECK_TRUE(result.geometries[0].copies.empty());
      CHECK_TRUE(result.geometries[0].trims.empty());
    }
  }
}

void TestVectorLayoutContinuousTrim() {
  const Matrix identity = {};
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f)) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}, {20, 300.0f}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 950, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(evaluator.calls.size() == 2);
    if (CHECK_TRUE(evaluator.calls.size() == 2)) {
      CHECK_TRUE(evaluator.calls[0].geometryId == 10);
      CHECK_TRUE(evaluator.calls[0].trims.empty());
      CHECK_TRUE(evaluator.calls[1].geometryId == 20);
      CHECK_TRUE(evaluator.calls[1].trims.empty());
    }
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2)) {
      const auto& first = result.geometries[0];
      const auto& second = result.geometries[1];
      CHECK_TRUE(first.geometryId == 10);
      CHECK_TRUE(second.geometryId == 20);
      CheckTrimSteps(first.trims, {MakeTrimStep(950, TrimSlotAction::Apply, false, 0.0f, 1.0f)},
                     __FILE__, __LINE__);
      CheckTrimSteps(second.trims,
                     {MakeTrimStep(950, TrimSlotAction::Apply, false, 0.0f, 100.0f / 300.0f)},
                     __FILE__, __LINE__);
      CHECK_TRUE(!first.dropped);
      CHECK_TRUE(!second.dropped);
      CHECK_TRUE(MatricesEqual(first.matrix, MakeTranslate(1.0f, 0.0f)));
      CHECK_TRUE(MatricesEqual(second.matrix, MakeTranslate(2.0f, 0.0f)));
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}, {20, 300.0f}};
    CHECK_TRUE(layout.trimPath(0.5f, 0.0f, 0.0f, TrimKind::Continuous, 951, &evaluator) ==
               VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2)) {
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(951, TrimSlotAction::Apply, true, 0.0f, 1.0f)}, __FILE__,
                     __LINE__);
      CheckTrimSteps(result.geometries[1].trims,
                     {MakeTrimStep(951, TrimSlotAction::Apply, true, 200.0f / 300.0f, 1.0f)},
                     __FILE__, __LINE__);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}, {20, 300.0f}};
    CHECK_TRUE(layout.trimPath(0.5f, 0.75f, 0.0f, TrimKind::Continuous, 952, &evaluator) ==
               VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2)) {
      CHECK_TRUE(result.geometries[0].dropped);
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(952, TrimSlotAction::Drop, false, 0.0f, 0.0f)}, __FILE__,
                     __LINE__);
      CHECK_TRUE(!result.geometries[1].dropped);
      CheckTrimSteps(
          result.geometries[1].trims,
          {MakeTrimStep(952, TrimSlotAction::Apply, false, 100.0f / 300.0f, 200.0f / 300.0f)},
          __FILE__, __LINE__);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(30, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}, {20, 0.0f}, {30, 300.0f}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 953, &evaluator) ==
               VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.size() == 3);
    if (CHECK_TRUE(result.geometries.size() == 3)) {
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(953, TrimSlotAction::Apply, false, 0.0f, 1.0f)}, __FILE__,
                     __LINE__);
      CheckTrimSteps(result.geometries[1].trims,
                     {MakeTrimStep(953, TrimSlotAction::Keep, false, 0.0f, 0.0f)}, __FILE__,
                     __LINE__);
      CHECK_TRUE(!result.geometries[1].dropped);
      CheckTrimSteps(result.geometries[2].trims,
                     {MakeTrimStep(953, TrimSlotAction::Apply, false, 0.0f, 100.0f / 300.0f)},
                     __FILE__, __LINE__);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}, {20, 300.0f}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 180.0f, TrimKind::Continuous, 954, &evaluator) ==
               VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2)) {
      CHECK_TRUE(result.geometries[0].dropped);
      CheckTrimSteps(result.geometries[1].trims,
                     {MakeTrimStep(954, TrimSlotAction::Apply, false, 100.0f / 300.0f, 1.0f)},
                     __FILE__, __LINE__);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.0f, 0.0f, TrimKind::Continuous, 955, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 956, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(evaluator.calls.size() == 2);
    if (CHECK_TRUE(evaluator.calls.size() == 2)) {
      CheckTrimSteps(evaluator.calls[1].trims,
                     {MakeTrimStep(955, TrimSlotAction::Drop, false, 0.0f, 0.0f)}, __FILE__,
                     __LINE__);
    }
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CHECK_TRUE(result.geometries[0].dropped);
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(955, TrimSlotAction::Drop, false, 0.0f, 0.0f),
                      MakeTrimStep(956, TrimSlotAction::Apply, false, 0.0f, 0.5f)},
                     __FILE__, __LINE__);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 957, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(evaluator.calls.size() == 1);
    if (CHECK_TRUE(evaluator.calls.size() == 1)) {
      CHECK_TRUE(evaluator.calls[0].geometryId == 10);
      CHECK_TRUE(evaluator.calls[0].trims.empty());
    }
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2)) {
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(957, TrimSlotAction::Apply, false, 0.0f, 1.0f)}, __FILE__,
                     __LINE__);
      CHECK_TRUE(result.geometries[1].dropped);
      CheckTrimSteps(result.geometries[1].trims,
                     {MakeTrimStep(957, TrimSlotAction::Drop, false, 0.0f, 0.0f)}, __FILE__,
                     __LINE__);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(100.0f, 1.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             5) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}};
    CHECK_TRUE(layout.trimPath(0.25f, 0.5f, 0.0f, TrimKind::Continuous, 77, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(evaluator.calls.size() == 1);
    if (CHECK_TRUE(evaluator.calls.size() == 1)) {
      CHECK_TRUE(evaluator.calls[0].geometryId == 10);
      CHECK_TRUE(evaluator.calls[0].trims.empty());
    }
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 100);
    if (CHECK_TRUE(result.geometries.size() == 100)) {
      for (size_t index = 0; index < 100; ++index) {
        const auto& entry = result.geometries[index];
        if (CHECK_TRUE(entry.copies.size() == 1)) {
          CHECK_TRUE(entry.copies[0].repeaterId == 5);
          CHECK_TRUE(entry.copies[0].copyIndex == index);
        }
        CHECK_TRUE(
            MatricesEqual(entry.matrix, MakeTranslate(static_cast<float>(index), 0.0f), 1e-3f));
        if (CHECK_TRUE(entry.trims.size() == 1)) {
          CHECK_TRUE(entry.trims[0].modifierId == 77);
          if (index <= 24 || index >= 50) {
            CHECK_TRUE(entry.trims[0].action == TrimSlotAction::Drop);
            CHECK_TRUE(entry.dropped);
          } else {
            CHECK_TRUE(entry.trims[0].action == TrimSlotAction::Apply);
            CHECK_TRUE(!entry.dropped);
            CHECK_FLOAT_NEAR(entry.trims[0].localStart, 0.0f, 1e-6f);
            CHECK_FLOAT_NEAR(entry.trims[0].localEnd, 1.0f, 1e-6f);
          }
        }
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 77) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 88, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(evaluator.calls.size() == 1);
    if (CHECK_TRUE(evaluator.calls.size() == 1)) {
      CHECK_TRUE(evaluator.calls[0].geometryId == 10);
      CheckTrimSteps(evaluator.calls[0].trims,
                     {MakeTrimStep(77, TrimSlotAction::Apply, false, 0.5f, 1.0f)}, __FILE__,
                     __LINE__);
    }
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2)) {
      CheckTrimSteps(result.geometries[0].trims,
                     {MakeTrimStep(77, TrimSlotAction::Apply, false, 0.5f, 1.0f),
                      MakeTrimStep(88, TrimSlotAction::Apply, false, 0.0f, 1.0f)},
                     __FILE__, __LINE__);
      CHECK_TRUE(result.geometries[1].dropped);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 1, nullptr) ==
               VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::EvaluationFailed);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::EvaluationFailed);
    CHECK_TRUE(result.geometries.empty());
    CHECK_TRUE(result.styles.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(11, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}, {11, 100.0f}};
    evaluator.failGeometry = true;
    evaluator.failGeometryId = 11;
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 1, &evaluator) ==
               VectorStatus::EvaluationFailed);
    CHECK_TRUE(evaluator.calls.size() == 2);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::EvaluationFailed);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float invalidLengths[3] = {nan, inf, -1.0f};
    for (float invalidLength : invalidLengths) {
      VectorLayout layout;
      CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
      TestGeometryEvaluator evaluator;
      evaluator.lengths = {{10, invalidLength}};
      CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 1, &evaluator) ==
                 VectorStatus::EvaluationFailed);
      CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
      auto result = layout.finish();
      CHECK_TRUE(result.status == VectorStatus::EvaluationFailed);
      CHECK_TRUE(result.geometries.empty());
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(11, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, std::numeric_limits<float>::max()},
                         {11, std::numeric_limits<float>::max()}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 1, &evaluator) ==
               VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::EvaluationFailed);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 1;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 1, &evaluator) ==
               VectorStatus::BudgetExceeded);
    CHECK_TRUE(evaluator.calls.empty());
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}};
    for (size_t index = 0; index < MaxVectorScopeDepth; ++index) {
      CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 5000 + index,
                                 &evaluator) == VectorStatus::Ok);
    }
    CHECK_TRUE(evaluator.calls.size() == MaxVectorScopeDepth);
    CHECK_TRUE(layout.trimPath(0.0f, 0.5f, 0.0f, TrimKind::Continuous, 6000, &evaluator) ==
               VectorStatus::BudgetExceeded);
    CHECK_TRUE(evaluator.calls.size() == MaxVectorScopeDepth);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
  }
}

void TestVectorLayoutRepeat() {
  const Matrix identity = {};
  const Matrix translate10 = MakeTranslate(10.0f, 0.0f);
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, translate10) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({50, 0.9f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.5f, 100.0f, 0.0f), RepeaterOrder::BelowOriginal,
                             7) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&layout) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(!result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 3);
    CHECK_TRUE(result.styles.size() == 3);
    if (CHECK_TRUE(result.geometries.size() == 3 && result.styles.size() == 3)) {
      const size_t expectedCopies[3] = {2, 1, 0};
      const float expectedTranslations[3] = {210.0f, 110.0f, 10.0f};
      const float expectedAlphas[3] = {0.15f, 0.6f, 0.9f};
      for (size_t index = 0; index < 3; ++index) {
        const auto& geometry = result.geometries[index];
        CHECK_TRUE(geometry.geometryId == 10);
        CHECK_TRUE(MatricesEqual(geometry.matrix, MakeTranslate(expectedTranslations[index], 0.0f),
                                 1e-3f));
        if (CHECK_TRUE(geometry.copies.size() == 1)) {
          CHECK_TRUE(geometry.copies[0].repeaterId == 7);
          CHECK_TRUE(geometry.copies[0].copyIndex == expectedCopies[index]);
        }
        const auto& style = result.styles[index];
        CHECK_TRUE(style.styleId == 50);
        CHECK_FLOAT_NEAR(style.opacity, expectedAlphas[index], 1e-4f);
        if (CHECK_TRUE(style.bindings.size() == 1)) {
          CHECK_TRUE(style.bindings[0].instanceId == geometry.instanceId);
          CHECK_TRUE(MatricesEqual(style.bindings[0].bindingMatrix, translate10, 1e-3f));
          CHECK_TRUE(MatricesEqual(style.bindings[0].finalMatrix, geometry.matrix, 1e-3f));
        }
      }
      CHECK_TRUE(result.geometries[0].instanceId != result.geometries[1].instanceId);
      CHECK_TRUE(result.geometries[1].instanceId != result.geometries[2].instanceId);
      CHECK_TRUE(result.geometries[2].instanceId != result.geometries[0].instanceId);
      CHECK_TRUE(result.geometries[0].instanceId != 0);
      CHECK_TRUE(result.geometries[1].instanceId != 0);
      CHECK_TRUE(result.geometries[2].instanceId != 0);
    }
    CHECK_TRUE(result.unboundGeometryIndices.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({51, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 50.0f, 0.0f), RepeaterOrder::AboveOriginal,
                             8) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&layout) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 2)) {
      CHECK_TRUE(result.geometries[0].copies.size() == 1 &&
                 result.geometries[0].copies[0].copyIndex == 0);
      CHECK_TRUE(result.geometries[1].copies.size() == 1 &&
                 result.geometries[1].copies[0].copyIndex == 1);
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, identity));
      CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(50.0f, 0.0f), 1e-3f));
      CHECK_TRUE(NearlyEquals(result.styles[0].opacity, 1.0f));
      CHECK_TRUE(NearlyEquals(result.styles[1].opacity, 0.5f));
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(1, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(2, MakeTranslate(2.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({100, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(3, MakeTranslate(3.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({200, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             5) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&layout) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 6);
    CHECK_TRUE(result.styles.size() == 4);
    if (CHECK_TRUE(result.geometries.size() == 6 && result.styles.size() == 4)) {
      const float expectedX[6] = {1.0f, 2.0f, 3.0f, 11.0f, 12.0f, 13.0f};
      for (size_t index = 0; index < 6; ++index) {
        CHECK_TRUE(result.geometries[index].geometryId == index % 3 + 1);
        CHECK_TRUE(MatricesEqual(result.geometries[index].matrix,
                                 MakeTranslate(expectedX[index], 0.0f), 1e-3f));
        if (CHECK_TRUE(result.geometries[index].copies.size() == 1)) {
          CHECK_TRUE(result.geometries[index].copies[0].copyIndex == index / 3);
        }
      }
      for (size_t copy = 0; copy < 2; ++copy) {
        const auto& style0 = result.styles[copy * 2];
        const auto& style1 = result.styles[copy * 2 + 1];
        CHECK_TRUE(style0.styleId == 100);
        CHECK_TRUE(NearlyEquals(style0.opacity, 1.0f));
        CHECK_TRUE(style1.styleId == 200);
        CHECK_TRUE(NearlyEquals(style1.opacity, 0.5f));
        if (CHECK_TRUE(style0.bindings.size() == 2 && style1.bindings.size() == 3)) {
          for (size_t bindingIndex = 0; bindingIndex < 2; ++bindingIndex) {
            CHECK_TRUE(style0.bindings[bindingIndex].instanceId ==
                       result.geometries[copy * 3 + bindingIndex].instanceId);
            CHECK_TRUE(MatricesEqual(style0.bindings[bindingIndex].bindingMatrix,
                                     MakeTranslate(static_cast<float>(bindingIndex + 1), 0.0f)));
            CHECK_TRUE(MatricesEqual(style0.bindings[bindingIndex].finalMatrix,
                                     result.geometries[copy * 3 + bindingIndex].matrix, 1e-3f));
          }
          for (size_t bindingIndex = 0; bindingIndex < 3; ++bindingIndex) {
            CHECK_TRUE(style1.bindings[bindingIndex].instanceId ==
                       result.geometries[copy * 3 + bindingIndex].instanceId);
            CHECK_TRUE(MatricesEqual(style1.bindings[bindingIndex].bindingMatrix,
                                     MakeTranslate(static_cast<float>(bindingIndex + 1), 0.0f)));
            CHECK_TRUE(MatricesEqual(style1.bindings[bindingIndex].finalMatrix,
                                     result.geometries[copy * 3 + bindingIndex].matrix, 1e-3f));
          }
        }
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(1, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             100) == VectorStatus::Ok);
    RepeaterCopyValues second = MakeRepeaterValues(1.0f, 100.0f, 1.0f);
    second.offset = 1.0f;
    CHECK_TRUE(layout.repeat(second, RepeaterOrder::AboveOriginal, 200) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&layout) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 2)) {
      for (size_t index = 0; index < 2; ++index) {
        const auto& entry = result.geometries[index];
        CHECK_TRUE(
            MatricesEqual(entry.matrix, MakeTranslate(index == 0 ? 101.0f : 111.0f, 0.0f), 1e-3f));
        if (CHECK_TRUE(entry.copies.size() == 2)) {
          CHECK_TRUE(entry.copies[0].repeaterId == 200 && entry.copies[0].copyIndex == 0);
          CHECK_TRUE(entry.copies[1].repeaterId == 100 && entry.copies[1].copyIndex == index);
        }
        if (CHECK_TRUE(result.styles[index].bindings.size() == 1)) {
          CHECK_TRUE(MatricesEqual(result.styles[index].bindings[0].bindingMatrix,
                                   MakeTranslate(1.0f, 0.0f), 1e-3f));
          CHECK_TRUE(
              MatricesEqual(result.styles[index].bindings[0].finalMatrix, entry.matrix, 1e-3f));
        }
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({5, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             8) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 77) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(!result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 2)) {
      for (size_t index = 0; index < 2; ++index) {
        const auto& geometry = result.geometries[index];
        const auto& style = result.styles[index];
        CHECK_TRUE(MatricesEqual(geometry.matrix,
                                 MakeTranslate(10.0f * static_cast<float>(index), 0.0f), 1e-3f));
        CheckTrimSteps(geometry.trims, {MakeTrimStep(77, TrimSlotAction::Apply, false, 0.5f, 1.0f)},
                       __FILE__, __LINE__);
        if (CHECK_TRUE(geometry.copies.size() == 1)) {
          CHECK_TRUE(geometry.copies[0].repeaterId == 8);
          CHECK_TRUE(geometry.copies[0].copyIndex == index);
        }
        CHECK_TRUE(NearlyEquals(style.opacity, 1.0f));
        if (CHECK_TRUE(style.bindings.size() == 1)) {
          CHECK_TRUE(style.bindings[0].instanceId == geometry.instanceId);
          CHECK_TRUE(MatricesEqual(style.bindings[0].bindingMatrix, identity));
          CHECK_TRUE(MatricesEqual(style.bindings[0].finalMatrix, geometry.matrix, 1e-3f));
        }
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             8) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({9, 0.5f}) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 1)) {
      const auto& style = result.styles[0];
      CHECK_TRUE(style.styleId == 9);
      CHECK_FLOAT_NEAR(style.opacity, 0.5f, 1e-6f);
      if (CHECK_TRUE(style.bindings.size() == 2)) {
        CHECK_TRUE(style.bindings[0].instanceId == result.geometries[0].instanceId);
        CHECK_TRUE(MatricesEqual(style.bindings[0].bindingMatrix, identity));
        CHECK_TRUE(style.bindings[1].instanceId == result.geometries[1].instanceId);
        CHECK_TRUE(
            MatricesEqual(style.bindings[1].bindingMatrix, MakeTranslate(10.0f, 0.0f), 1e-3f));
        CHECK_TRUE(MatricesEqual(style.bindings[1].finalMatrix, MakeTranslate(10.0f, 0.0f), 1e-3f));
      }
    }
    CHECK_TRUE(result.unboundGeometryIndices.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             8) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(5.0f, 0.0f)) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 3);
    if (CHECK_TRUE(result.geometries.size() == 3)) {
      CHECK_TRUE(result.geometries[0].geometryId == 10);
      CHECK_TRUE(result.geometries[0].copies.size() == 1);
      CHECK_TRUE(result.geometries[1].geometryId == 10);
      CHECK_TRUE(result.geometries[1].copies.size() == 1);
      CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(10.0f, 0.0f), 1e-3f));
      CHECK_TRUE(result.geometries[2].geometryId == 20);
      CHECK_TRUE(result.geometries[2].copies.empty());
      CHECK_TRUE(MatricesEqual(result.geometries[2].matrix, MakeTranslate(5.0f, 0.0f)));
    }
    CHECK_TRUE(result.unboundGeometryIndices.size() == 3);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             8) == VectorStatus::Ok);
    CHECK_TRUE(layout.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({4, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.endGroup() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 3 && result.styles.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 3 && result.styles.size() == 1)) {
      CHECK_TRUE(result.geometries[0].geometryId == 10);
      CHECK_TRUE(result.geometries[0].copies.size() == 1);
      CHECK_TRUE(result.geometries[1].geometryId == 10);
      CHECK_TRUE(result.geometries[1].copies.size() == 1);
      CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(10.0f, 0.0f), 1e-3f));
      CHECK_TRUE(result.geometries[2].geometryId == 20);
      CHECK_TRUE(MatricesEqual(result.geometries[2].matrix, MakeTranslate(100.0f, 0.0f), 1e-3f));
      const auto& style = result.styles[0];
      CHECK_FLOAT_NEAR(style.opacity, 0.5f, 1e-6f);
      if (CHECK_TRUE(style.bindings.size() == 1)) {
        CHECK_TRUE(style.bindings[0].instanceId == result.geometries[2].instanceId);
        CHECK_TRUE(MatricesEqual(style.bindings[0].bindingMatrix, identity));
        CHECK_TRUE(
            MatricesEqual(style.bindings[0].finalMatrix, MakeTranslate(100.0f, 0.0f), 1e-3f));
      }
    }
    CHECK_TRUE(result.unboundGeometryIndices.size() == 2);
    if (result.unboundGeometryIndices.size() == 2) {
      CHECK_TRUE(result.unboundGeometryIndices[0] == 0);
      CHECK_TRUE(result.unboundGeometryIndices[1] == 1);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             8) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(0.0f, 10.0f, 1.0f), RepeaterOrder::BelowOriginal,
                             9) == VectorStatus::Ok);
    auto zeroResult = layout.finish();
    CHECK_TRUE(zeroResult.ok());
    CHECK_TRUE(zeroResult.geometries.empty());
    CHECK_TRUE(zeroResult.styles.empty());
    CHECK_TRUE(zeroResult.unboundGeometryIndices.empty());
    CHECK_TRUE(!zeroResult.hasTrailingRepeat);
    CHECK_TRUE(layout.addGeometry(99, identity) == VectorStatus::Ok);
    auto afterZero = layout.finish();
    CHECK_TRUE(afterZero.geometries.size() == 1);
    if (CHECK_TRUE(afterZero.geometries.size() == 1)) {
      CHECK_TRUE(afterZero.geometries[0].instanceId == 4);
      CHECK_TRUE(afterZero.geometries[0].geometryId == 99);
    }
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 3;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             8) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(0.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             9) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(99, identity) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(-2.0f, 10.0f, 1.0f), RepeaterOrder::BelowOriginal,
                             9) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(!result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 1 && result.styles.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1 && result.styles.size() == 1)) {
      CHECK_TRUE(result.geometries[0].instanceId == 1);
      CHECK_TRUE(result.geometries[0].copies.empty());
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, MakeTranslate(1.0f, 0.0f)));
      CHECK_TRUE(NearlyEquals(result.styles[0].opacity, 0.5f));
      if (CHECK_TRUE(result.styles[0].bindings.size() == 1)) {
        CHECK_TRUE(
            MatricesEqual(result.styles[0].bindings[0].finalMatrix, MakeTranslate(1.0f, 0.0f)));
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             1) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(-1.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             2) == VectorStatus::Ok);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.hasTrailingRepeat);
    CHECK_TRUE(result.trailingRepeat.repeaterId == 1);
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CHECK_TRUE(result.geometries[0].copies.empty());
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             1) == VectorStatus::Ok);
    RepeaterCopyValues badValues = MakeRepeaterValues(2.0f, 10.0f, 1.0f);
    badValues.positionX = std::numeric_limits<float>::quiet_NaN();
    CHECK_TRUE(layout.repeat(badValues, RepeaterOrder::AboveOriginal, 2) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), static_cast<RepeaterOrder>(5),
                             3) == VectorStatus::InvalidInput);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.hasTrailingRepeat);
    CHECK_TRUE(result.trailingRepeat.repeaterId == 1);
    CHECK_TRUE(result.geometries.size() == 1);
  }
  {
    VectorLayout layout;
    RepeaterCopyValues nanValues = MakeRepeaterValues(2.0f, 10.0f, 1.0f);
    nanValues.copies = std::numeric_limits<float>::quiet_NaN();
    CHECK_TRUE(layout.repeat(nanValues, RepeaterOrder::BelowOriginal, 1) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(!result.hasTrailingRepeat);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(3.0e9f, 10.0f, 1.0f), RepeaterOrder::BelowOriginal,
                             9) == VectorStatus::SizeOverflow);
    CHECK_TRUE(layout.status() == VectorStatus::SizeOverflow);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::SizeOverflow);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(3.0e38f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 3.0e38f, 1.0f), RepeaterOrder::AboveOriginal,
                             1) == VectorStatus::Ok);
    CHECK_TRUE(layout.beginGroup(identity, 1.0f) == VectorStatus::SizeOverflow);
    CHECK_TRUE(layout.status() == VectorStatus::SizeOverflow);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::SizeOverflow);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 3.0e38f}) == VectorStatus::Ok);
    RepeaterCopyValues values = MakeRepeaterValues(1.0f, 0.0f, 3.0e38f);
    values.startAlpha = 3.0e38f;
    CHECK_TRUE(layout.repeat(values, RepeaterOrder::AboveOriginal, 1) == VectorStatus::Ok);
    CHECK_TRUE(layout.beginGroup(identity, 1.0f) == VectorStatus::SizeOverflow);
    CHECK_TRUE(layout.status() == VectorStatus::SizeOverflow);
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             1) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxStyleCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             1) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.styles.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxBindingCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             1) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
  }
  {
    VectorBudget budget = {};
    budget.maxBindingCount = 5;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(11, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             1) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    for (size_t depth = 0; depth < MaxVectorScopeDepth; ++depth) {
      CHECK_TRUE(layout.repeat(MakeRepeaterValues(1.0f, 0.0f, 1.0f), RepeaterOrder::AboveOriginal,
                               1000 + depth) == VectorStatus::Ok);
    }
    CHECK_TRUE(FlushPendingForTest(&layout) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (CHECK_TRUE(result.geometries.size() == 1)) {
      CHECK_TRUE(result.geometries[0].copies.size() == MaxVectorScopeDepth);
      if (result.geometries[0].copies.size() == MaxVectorScopeDepth) {
        CHECK_TRUE(result.geometries[0].copies[0].repeaterId == 1000 + MaxVectorScopeDepth - 1);
        CHECK_TRUE(result.geometries[0].copies[MaxVectorScopeDepth - 1].repeaterId == 1000);
      }
    }
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(1.0f, 0.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             5000) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto failedResult = layout.finish();
    CHECK_TRUE(failedResult.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(failedResult.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             1) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(0.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             2) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(!result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    RepeaterCopyValues values = MakeRepeaterValues(3.0f, 0.0f, 1.0f);
    values.scaleX = 1.0e30f;
    values.scaleY = 1.0e30f;
    CHECK_TRUE(layout.repeat(values, RepeaterOrder::AboveOriginal, 1) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&layout) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2)) {
      CHECK_TRUE(result.geometries[0].copies.size() == 1 &&
                 result.geometries[0].copies[0].copyIndex == 0);
      CHECK_TRUE(result.geometries[1].copies.size() == 1 &&
                 result.geometries[1].copies[0].copyIndex == 1);
    }
  }
}

void TestVectorLayoutRepeatCreatedBudgetAccounting() {
  const Matrix identity = {};
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 4;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(1, identity) == VectorStatus::Ok);
    RepeaterCopyValues values = MakeRepeaterValues(3.0f, 10.0f, 1.0f);
    values.scaleX = 1.0e30f;
    values.scaleY = 1.0e30f;
    CHECK_TRUE(layout.repeat(values, RepeaterOrder::AboveOriginal, 1) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(2, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 3);
    if (CHECK_TRUE(result.geometries.size() == 3)) {
      CHECK_TRUE(result.geometries[0].geometryId == 1);
      CHECK_TRUE(result.geometries[0].copies.size() == 1 &&
                 result.geometries[0].copies[0].copyIndex == 0);
      CHECK_TRUE(result.geometries[1].geometryId == 1);
      CHECK_TRUE(result.geometries[1].copies.size() == 1 &&
                 result.geometries[1].copies[0].copyIndex == 1);
      CHECK_TRUE(result.geometries[2].geometryId == 2);
      CHECK_TRUE(result.geometries[2].copies.empty());
    }
  }
  {
    VectorBudget budget = {};
    budget.maxStyleCount = 4;
    budget.maxBindingCount = 5;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(1, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    RepeaterCopyValues values = MakeRepeaterValues(3.0f, 10.0f, 1.0f);
    values.scaleX = 1.0e30f;
    values.scaleY = 1.0e30f;
    CHECK_TRUE(layout.repeat(values, RepeaterOrder::AboveOriginal, 1) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({2, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    CHECK_TRUE(result.styles.size() == 3);
  }
}

void TestVectorLayoutTrailingRepeat() {
  const Matrix identity = {};
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(10.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({50, 0.9f}) == VectorStatus::Ok);
    const RepeaterCopyValues values = MakeRepeaterValues(2.5f, 100.0f, 0.0f);
    CHECK_TRUE(layout.repeat(values, RepeaterOrder::BelowOriginal, 7) == VectorStatus::Ok);
    auto first = layout.finish();
    CHECK_TRUE(first.ok());
    CHECK_TRUE(first.hasTrailingRepeat);
    CHECK_TRUE(first.trailingRepeat.repeaterId == 7);
    CHECK_TRUE(first.trailingRepeat.order == RepeaterOrder::BelowOriginal);
    CHECK_TRUE(RepeatValuesNearlyEqual(first.trailingRepeat.values, values));
    CHECK_TRUE(first.geometries.size() == 1);
    CHECK_TRUE(first.styles.size() == 1);
    if (CHECK_TRUE(first.geometries.size() == 1 && first.styles.size() == 1)) {
      const auto& geometry = first.geometries[0];
      CHECK_TRUE(geometry.instanceId == 1);
      CHECK_TRUE(geometry.geometryId == 10);
      CHECK_TRUE(MatricesEqual(geometry.matrix, MakeTranslate(10.0f, 0.0f)));
      CHECK_TRUE(geometry.copies.empty());
      const auto& style = first.styles[0];
      CHECK_FLOAT_NEAR(style.opacity, 0.9f, 1e-6f);
      if (CHECK_TRUE(style.bindings.size() == 1)) {
        CHECK_TRUE(style.bindings[0].instanceId == 1);
        CHECK_TRUE(MatricesEqual(style.bindings[0].bindingMatrix, MakeTranslate(10.0f, 0.0f)));
        CHECK_TRUE(MatricesEqual(style.bindings[0].finalMatrix, MakeTranslate(10.0f, 0.0f)));
      }
    }
    CHECK_TRUE(first.unboundGeometryIndices.empty());

    auto second = layout.finish();
    CHECK_TRUE(LayoutResultsEqual(first, second));

    VectorLayout expandedLayout;
    CHECK_TRUE(expandedLayout.addGeometry(10, MakeTranslate(10.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(expandedLayout.addStyle({50, 0.9f}) == VectorStatus::Ok);
    CHECK_TRUE(expandedLayout.repeat(values, RepeaterOrder::BelowOriginal, 7) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&expandedLayout) == VectorStatus::Ok);
    auto expanded = expandedLayout.finish();
    auto hostExpanded = ExpandTrailingRepeatHost(first);
    CHECK_TRUE(LayoutResultsEqual(hostExpanded, expanded));

    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    auto third = layout.finish();
    CHECK_TRUE(third.ok());
    CHECK_TRUE(!third.hasTrailingRepeat);
    if (CHECK_TRUE(third.geometries.size() == 4)) {
      CHECK_TRUE(third.geometries[0].geometryId == 10);
      CHECK_TRUE(third.geometries[1].geometryId == 10);
      CHECK_TRUE(third.geometries[2].geometryId == 10);
      CHECK_TRUE(third.geometries[3].geometryId == 20);
      CHECK_TRUE(third.geometries[0].copies.size() == 1 &&
                 third.geometries[0].copies[0].copyIndex == 2);
      CHECK_TRUE(third.geometries[1].copies.size() == 1 &&
                 third.geometries[1].copies[0].copyIndex == 1);
      CHECK_TRUE(third.geometries[2].copies.size() == 1 &&
                 third.geometries[2].copies[0].copyIndex == 0);
      CHECK_TRUE(third.geometries[3].copies.empty());
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({5, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(30, MakeTranslate(2.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             6) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 3);
    CHECK_TRUE(result.styles.size() == 1);
    CHECK_TRUE(result.unboundGeometryIndices.size() == 1);
    if (result.unboundGeometryIndices.size() == 1) {
      CHECK_TRUE(result.unboundGeometryIndices[0] == 2);
    }
    if (CHECK_TRUE(result.styles.size() == 1)) {
      CHECK_TRUE(result.styles[0].bindings.size() == 2);
      if (result.styles[0].bindings.size() == 2) {
        CHECK_TRUE(MatricesEqual(result.styles[0].bindings[0].finalMatrix, identity));
        CHECK_TRUE(
            MatricesEqual(result.styles[0].bindings[1].finalMatrix, MakeTranslate(1.0f, 0.0f)));
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(10.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({5, 0.8f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 100.0f, 0.0f), RepeaterOrder::AboveOriginal,
                             8) == VectorStatus::Ok);
    CHECK_TRUE(layout.endGroup() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(!result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 2);
    CHECK_TRUE(result.styles.size() == 2);
    if (CHECK_TRUE(result.geometries.size() == 2 && result.styles.size() == 2)) {
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, MakeTranslate(110.0f, 0.0f), 1e-3f));
      CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(210.0f, 0.0f), 1e-3f));
      CHECK_TRUE(result.geometries[0].copies.size() == 1 &&
                 result.geometries[0].copies[0].copyIndex == 0);
      CHECK_TRUE(result.geometries[1].copies.size() == 1 &&
                 result.geometries[1].copies[0].copyIndex == 1);
      CHECK_FLOAT_NEAR(result.styles[0].opacity, 0.4f, 1e-5f);
      CHECK_FLOAT_NEAR(result.styles[1].opacity, 0.2f, 1e-5f);
      if (CHECK_TRUE(result.styles[0].bindings.size() == 1 &&
                     result.styles[1].bindings.size() == 1)) {
        CHECK_TRUE(
            MatricesEqual(result.styles[0].bindings[0].bindingMatrix, MakeTranslate(10.0f, 0.0f)));
        CHECK_TRUE(MatricesEqual(result.styles[0].bindings[0].finalMatrix,
                                 MakeTranslate(110.0f, 0.0f), 1e-3f));
        CHECK_TRUE(
            MatricesEqual(result.styles[1].bindings[0].bindingMatrix, MakeTranslate(10.0f, 0.0f)));
        CHECK_TRUE(MatricesEqual(result.styles[1].bindings[0].finalMatrix,
                                 MakeTranslate(210.0f, 0.0f), 1e-3f));
      }
    }
  }
  {
    VectorLayout lazy;
    CHECK_TRUE(lazy.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(lazy.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(lazy.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                           100) == VectorStatus::Ok);
    CHECK_TRUE(lazy.repeat(MakeRepeaterValues(2.0f, 100.0f, 1.0f), RepeaterOrder::AboveOriginal,
                           200) == VectorStatus::Ok);
    auto lazyResult = lazy.finish();
    CHECK_TRUE(lazyResult.ok());
    CHECK_TRUE(lazyResult.hasTrailingRepeat);
    CHECK_TRUE(lazyResult.trailingRepeat.repeaterId == 200);
    CHECK_TRUE(lazyResult.trailingRepeat.order == RepeaterOrder::AboveOriginal);
    CHECK_TRUE(lazyResult.trailingRepeat.values.copies == 2.0f);
    CHECK_TRUE(lazyResult.trailingRepeat.values.positionX == 100.0f);
    CHECK_TRUE(lazyResult.geometries.size() == 2);
    CHECK_TRUE(lazyResult.styles.size() == 2);
    if (CHECK_TRUE(lazyResult.geometries.size() == 2)) {
      CHECK_TRUE(MatricesEqual(lazyResult.geometries[0].matrix, MakeTranslate(1.0f, 0.0f), 1e-3f));
      CHECK_TRUE(MatricesEqual(lazyResult.geometries[1].matrix, MakeTranslate(11.0f, 0.0f), 1e-3f));
      CHECK_TRUE(lazyResult.geometries[0].copies.size() == 1);
      CHECK_TRUE(lazyResult.geometries[1].copies.size() == 1);
    }
    VectorLayout immediate;
    CHECK_TRUE(immediate.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(immediate.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(immediate.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                                100) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(immediate.repeat(MakeRepeaterValues(2.0f, 100.0f, 1.0f),
                                RepeaterOrder::AboveOriginal, 200) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    auto immediateResult = immediate.finish();
    CHECK_TRUE(LayoutResultsEqual(ExpandTrailingRepeatHost(lazyResult), immediateResult));
  }
  {
    VectorLayout lazy;
    BuildPendingLayout(&lazy);
    CHECK_TRUE(lazy.addGeometry(20, MakeTranslate(3.0f, 0.0f)) == VectorStatus::Ok);
    VectorLayout immediate;
    BuildPendingLayout(&immediate);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(immediate.addGeometry(20, MakeTranslate(3.0f, 0.0f)) == VectorStatus::Ok);
    auto lazyResult = lazy.finish();
    auto immediateResult = immediate.finish();
    CHECK_TRUE(!lazyResult.hasTrailingRepeat);
    CHECK_TRUE(LayoutResultsEqual(lazyResult, immediateResult));
  }
  {
    VectorLayout lazy;
    BuildPendingLayout(&lazy);
    CHECK_TRUE(lazy.addStyle({6, 0.5f}) == VectorStatus::Ok);
    VectorLayout immediate;
    BuildPendingLayout(&immediate);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(immediate.addStyle({6, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(LayoutResultsEqual(lazy.finish(), immediate.finish()));
  }
  {
    VectorLayout lazy;
    BuildPendingLayout(&lazy);
    CHECK_TRUE(lazy.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 9) == VectorStatus::Ok);
    VectorLayout immediate;
    BuildPendingLayout(&immediate);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(immediate.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 9) == VectorStatus::Ok);
    auto lazyResult = lazy.finish();
    auto immediateResult = immediate.finish();
    CHECK_TRUE(LayoutResultsEqual(lazyResult, immediateResult));
    CHECK_TRUE(lazyResult.geometries.size() == 2);
    if (CHECK_TRUE(lazyResult.geometries.size() == 2)) {
      for (const auto& entry : lazyResult.geometries) {
        CHECK_TRUE(entry.trims.size() == 1);
        CHECK_TRUE(entry.copies.size() == 1);
      }
    }
  }
  {
    VectorLayout lazy;
    BuildPendingLayout(&lazy);
    CHECK_TRUE(lazy.beginGroup(MakeTranslate(50.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(lazy.addGeometry(20, identity) == VectorStatus::Ok);
    CHECK_TRUE(lazy.addStyle({6, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(lazy.endGroup() == VectorStatus::Ok);
    VectorLayout immediate;
    BuildPendingLayout(&immediate);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(immediate.beginGroup(MakeTranslate(50.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(immediate.addGeometry(20, identity) == VectorStatus::Ok);
    CHECK_TRUE(immediate.addStyle({6, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(immediate.endGroup() == VectorStatus::Ok);
    CHECK_TRUE(LayoutResultsEqual(lazy.finish(), immediate.finish()));
  }
  {
    VectorLayout lazy;
    BuildPendingLayout(&lazy);
    CHECK_TRUE(lazy.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::BelowOriginal,
                           8) == VectorStatus::Ok);
    VectorLayout immediate;
    BuildPendingLayout(&immediate);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(immediate.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::BelowOriginal,
                                8) == VectorStatus::Ok);
    auto lazyResult = lazy.finish();
    auto immediateResult = immediate.finish();
    CHECK_TRUE(lazyResult.hasTrailingRepeat && lazyResult.trailingRepeat.repeaterId == 8);
    CHECK_TRUE(LayoutResultsEqual(lazyResult, immediateResult));
    CHECK_TRUE(FlushPendingForTest(&lazy) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(LayoutResultsEqual(lazy.finish(), immediate.finish()));
  }
  {
    VectorLayout lazy;
    BuildPendingLayout(&lazy);
    CHECK_TRUE(lazy.repeat(MakeRepeaterValues(0.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                           8) == VectorStatus::Ok);
    VectorLayout immediate;
    BuildPendingLayout(&immediate);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(immediate.repeat(MakeRepeaterValues(0.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                                8) == VectorStatus::Ok);
    auto lazyResult = lazy.finish();
    auto immediateResult = immediate.finish();
    CHECK_TRUE(lazyResult.ok());
    CHECK_TRUE(lazyResult.geometries.empty());
    CHECK_TRUE(lazyResult.styles.empty());
    CHECK_TRUE(LayoutResultsEqual(lazyResult, immediateResult));
  }
  {
    VectorLayout lazy;
    CHECK_TRUE(lazy.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(lazy.addGeometry(10, MakeTranslate(10.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(lazy.addStyle({5, 0.8f}) == VectorStatus::Ok);
    CHECK_TRUE(lazy.repeat(MakeRepeaterValues(2.0f, 100.0f, 0.0f), RepeaterOrder::AboveOriginal,
                           8) == VectorStatus::Ok);
    CHECK_TRUE(lazy.endGroup() == VectorStatus::Ok);
    VectorLayout immediate;
    CHECK_TRUE(immediate.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(immediate.addGeometry(10, MakeTranslate(10.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(immediate.addStyle({5, 0.8f}) == VectorStatus::Ok);
    CHECK_TRUE(immediate.repeat(MakeRepeaterValues(2.0f, 100.0f, 0.0f),
                                RepeaterOrder::AboveOriginal, 8) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&immediate) == VectorStatus::Ok);
    CHECK_TRUE(immediate.endGroup() == VectorStatus::Ok);
    auto lazyResult = lazy.finish();
    auto immediateResult = immediate.finish();
    CHECK_TRUE(!lazyResult.hasTrailingRepeat);
    CHECK_TRUE(LayoutResultsEqual(lazyResult, immediateResult));
  }
}

void TestVectorLayoutValidationAndBudget() {
  const Matrix identity = {};
  {
    VectorLayout unbalanced;
    CHECK_TRUE(unbalanced.endGroup() == VectorStatus::InvalidGroup);
    CHECK_TRUE(unbalanced.status() == VectorStatus::InvalidGroup);
    CHECK_TRUE(unbalanced.addGeometry(1, identity) == VectorStatus::InvalidGroup);
    auto result = unbalanced.finish();
    CHECK_TRUE(result.status == VectorStatus::InvalidGroup);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxGeometryPointCount = 5;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(1, identity, 4) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(2, identity, 1) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(3, identity, 1) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxGeometryPointCount = 0;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(1, identity, 0) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(2, identity, 1) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(1, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(2, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(3, identity) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxStyleCount = 1;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(1, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({2, 1.0f}) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.styles.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxBindingCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(1, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({2, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({3, 1.0f}) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
  }
  {
    VectorBudget budget = {};
    budget.maxBindingCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(1, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(2, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({2, 1.0f}) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
  }
}

VectorModifierResult MakeModifierResult(VectorModifierOutcome outcome, GeometryId geometryId = 0,
                                        GeometryRole role = GeometryRole::Shape) {
  VectorModifierResult result = {};
  result.outcome = outcome;
  result.geometryId = geometryId;
  result.role = role;
  return result;
}

VectorMergeResult MakeMergeResult(VectorMergeOutcome outcome, GeometryId geometryId = 0,
                                  GeometryRole role = GeometryRole::Shape) {
  VectorMergeResult result = {};
  result.outcome = outcome;
  result.geometryId = geometryId;
  result.role = role;
  return result;
}

struct RecordedModifierInput {
  uint64_t modifierId = 0;
  uint64_t instanceId = 0;
  GeometryId geometryId = 0;
  GeometryRole role = GeometryRole::Shape;
  std::vector<TrimStep> trims = {};
  Matrix matrix = {};
  bool hasTrimsView = false;
};

void RecordModifierInputs(const std::vector<VectorModifierInput>& inputs,
                          std::vector<RecordedModifierInput>* recorded) {
  recorded->clear();
  recorded->reserve(inputs.size());
  for (const auto& input : inputs) {
    RecordedModifierInput entry = {};
    entry.modifierId = input.modifierId;
    entry.instanceId = input.instanceId;
    entry.geometryId = input.geometryId;
    entry.role = input.role;
    entry.matrix = input.matrix;
    entry.hasTrimsView = input.trims != nullptr;
    if (input.trims != nullptr) {
      entry.trims = *input.trims;
    }
    recorded->push_back(std::move(entry));
  }
}

struct ModifierTestHost final : VectorModifierHost {
  bool evaluateResult = true;
  bool resizeOutputs = true;
  std::vector<VectorModifierResult> results = {};
  mutable int callCount = 0;
  mutable std::vector<RecordedModifierInput> inputs = {};

  bool evaluate(const std::vector<VectorModifierInput>& in,
                std::vector<VectorModifierResult>* out) const override {
    ++callCount;
    RecordModifierInputs(in, &inputs);
    if (out == nullptr) {
      return false;
    }
    if (resizeOutputs) {
      *out = results;
    }
    return evaluateResult;
  }
};

struct MergeTestHost final : VectorMergeHost {
  bool evaluateResult = true;
  VectorMergeResult result = {};
  mutable int callCount = 0;
  mutable std::vector<RecordedModifierInput> inputs = {};

  bool evaluate(const std::vector<VectorModifierInput>& in, VectorMergeResult* out) const override {
    ++callCount;
    RecordModifierInputs(in, &inputs);
    if (out == nullptr) {
      return false;
    }
    if (evaluateResult) {
      *out = result;
    }
    return evaluateResult;
  }
};

struct VisitCopyRecord {
  VectorVisitCopy copy = {};
  size_t geometryCount = 0;
  size_t styleCount = 0;
  GeometryId firstGeometryId = 0;
  GeometryRole firstRole = GeometryRole::Shape;
  uint64_t firstInstanceId = 0;
  Matrix firstGeometryMatrix = {};
  Matrix firstBindingMatrix = {};
  Matrix firstBindingFinalMatrix = {};
  float firstStyleOpacity = 1.0f;
  bool hasBinding = false;
};

struct VisitLayoutTestHost {
  std::vector<VisitCopyRecord> calls = {};
  int failAtCall = -1;

  bool visitCopy(const VectorVisitCopy& copy, const std::vector<VectorGeometryEntry>& geometries,
                 const std::vector<VectorStyleEntry>& styles) {
    VisitCopyRecord record = {};
    record.copy = copy;
    record.geometryCount = geometries.size();
    record.styleCount = styles.size();
    if (!geometries.empty()) {
      record.firstGeometryId = geometries[0].geometryId;
      record.firstRole = geometries[0].role;
      record.firstInstanceId = geometries[0].instanceId;
      record.firstGeometryMatrix = geometries[0].matrix;
    }
    if (!styles.empty()) {
      record.firstStyleOpacity = styles[0].opacity;
      if (!styles[0].bindings.empty()) {
        record.hasBinding = true;
        record.firstBindingMatrix = styles[0].bindings[0].bindingMatrix;
        record.firstBindingFinalMatrix = styles[0].bindings[0].finalMatrix;
      }
    }
    calls.push_back(record);
    if (failAtCall >= 0 && calls.size() == static_cast<size_t>(failAtCall + 1)) {
      return false;
    }
    return true;
  }
};

void TestVectorLayoutGeometryRole() {
  const Matrix identity = {};
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f), 3, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(30, MakeTranslate(3.0f, 0.0f), 0, static_cast<GeometryRole>(9)) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 4) == VectorStatus::Ok);
    CHECK_TRUE(layout.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(40, identity, 0, GeometryRole::Text) == VectorStatus::Ok);
    CHECK_TRUE(layout.endGroup() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 3);
    if (result.geometries.size() == 3) {
      CHECK_TRUE(result.geometries[0].role == GeometryRole::Shape);
      CHECK_TRUE(result.geometries[1].role == GeometryRole::Text);
      CHECK_TRUE(result.geometries[2].role == GeometryRole::Text);
      CHECK_TRUE(result.geometries[1].trims.size() == 1);
      CHECK_TRUE(result.geometries[2].trims.empty());
    }
  }
  {
    VectorLayout repeated;
    CHECK_TRUE(repeated.addGeometry(10, identity, 0, GeometryRole::Text) == VectorStatus::Ok);
    CHECK_TRUE(repeated.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                               3) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&repeated) == VectorStatus::Ok);
    auto result = repeated.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    for (const auto& entry : result.geometries) {
      CHECK_TRUE(entry.role == GeometryRole::Text);
      CHECK_TRUE(entry.copies.size() == 1);
    }
  }
  {
    VectorLayout trailing;
    CHECK_TRUE(trailing.addGeometry(10, identity, 0, GeometryRole::Text) == VectorStatus::Ok);
    CHECK_TRUE(trailing.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                               3) == VectorStatus::Ok);
    auto result = trailing.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 1);
    if (result.geometries.size() == 1) {
      CHECK_TRUE(result.geometries[0].role == GeometryRole::Text);
    }
    auto transformed = trailing.finish(MakeTranslate(5.0f, 0.0f), 0.5f);
    CHECK_TRUE(transformed.ok());
    CHECK_TRUE(transformed.hasTrailingRepeat);
    if (transformed.geometries.size() == 1) {
      CHECK_TRUE(transformed.geometries[0].role == GeometryRole::Text);
    }
  }
  {
    VectorBudget budget = {};
    budget.maxGeometryPointCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(1, identity, 1, GeometryRole::Text) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(2, identity, 2, GeometryRole::Shape) ==
               VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
  }
}

void TestVectorLayoutApplyModifier() {
  const Matrix identity = {};
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f), 0, GeometryRole::Shape) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(30, MakeTranslate(3.0f, 0.0f), 0, GeometryRole::Shape) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(40, MakeTranslate(4.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.25f, 0.75f, 0.0f, TrimKind::Separate, 5) == VectorStatus::Ok);

    ModifierTestHost textHost;
    textHost.results = {MakeModifierResult(VectorModifierOutcome::Unchanged),
                        MakeModifierResult(VectorModifierOutcome::Unchanged)};
    CHECK_TRUE(layout.applyModifier(9, VectorModifierSelection::TextOnly, &textHost) ==
               VectorStatus::Ok);
    CHECK_TRUE(textHost.callCount == 1);
    CHECK_TRUE(textHost.inputs.size() == 2);
    if (textHost.inputs.size() == 2) {
      CHECK_TRUE(textHost.inputs[0].modifierId == 9);
      CHECK_TRUE(textHost.inputs[0].instanceId == 2);
      CHECK_TRUE(textHost.inputs[0].geometryId == 20);
      CHECK_TRUE(textHost.inputs[0].role == GeometryRole::Text);
      CHECK_TRUE(MatricesEqual(textHost.inputs[0].matrix, MakeTranslate(2.0f, 0.0f)));
      CHECK_TRUE(textHost.inputs[0].hasTrimsView);
      CHECK_TRUE(textHost.inputs[0].trims.size() == 1);
      if (textHost.inputs[0].trims.size() == 1) {
        CHECK_TRUE(textHost.inputs[0].trims[0].modifierId == 5);
      }
      CHECK_TRUE(textHost.inputs[1].instanceId == 4);
      CHECK_TRUE(textHost.inputs[1].geometryId == 40);
      CHECK_TRUE(textHost.inputs[1].role == GeometryRole::Text);
    }

    ModifierTestHost liveHost;
    liveHost.results.resize(4);
    CHECK_TRUE(layout.applyModifier(11, VectorModifierSelection::LiveGeometry, &liveHost) ==
               VectorStatus::Ok);
    CHECK_TRUE(liveHost.callCount == 1);
    CHECK_TRUE(liveHost.inputs.size() == 4);
    if (liveHost.inputs.size() == 4) {
      const GeometryRole expectedRoles[4] = {GeometryRole::Shape, GeometryRole::Text,
                                             GeometryRole::Shape, GeometryRole::Text};
      const GeometryId expectedIds[4] = {10, 20, 30, 40};
      for (size_t index = 0; index < 4; ++index) {
        CHECK_TRUE(liveHost.inputs[index].modifierId == 11);
        CHECK_TRUE(liveHost.inputs[index].instanceId == index + 1);
        CHECK_TRUE(liveHost.inputs[index].geometryId == expectedIds[index]);
        CHECK_TRUE(liveHost.inputs[index].role == expectedRoles[index]);
        CHECK_TRUE(liveHost.inputs[index].trims.size() == 1);
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity, 0, GeometryRole::Shape) == VectorStatus::Ok);
    ModifierTestHost host;
    CHECK_TRUE(layout.applyModifier(1, VectorModifierSelection::TextOnly, &host) ==
               VectorStatus::Ok);
    CHECK_TRUE(host.callCount == 0);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (result.geometries.size() == 1) {
      CHECK_TRUE(result.geometries[0].geometryId == 10);
      CHECK_TRUE(result.geometries[0].role == GeometryRole::Shape);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.applyModifier(1, VectorModifierSelection::LiveGeometry, nullptr) ==
               VectorStatus::InvalidInput);
    ModifierTestHost host;
    CHECK_TRUE(layout.applyModifier(1, static_cast<VectorModifierSelection>(7), &host) ==
               VectorStatus::InvalidInput);
    CHECK_TRUE(host.callCount == 0);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    ModifierTestHost host;
    host.evaluateResult = false;
    host.results = {MakeModifierResult(VectorModifierOutcome::Replaced, 99)};
    CHECK_TRUE(layout.applyModifier(1, VectorModifierSelection::LiveGeometry, &host) ==
               VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::EvaluationFailed);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::EvaluationFailed);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    ModifierTestHost host;
    host.results = {MakeModifierResult(VectorModifierOutcome::Unchanged),
                    MakeModifierResult(VectorModifierOutcome::Failed)};
    CHECK_TRUE(layout.applyModifier(1, VectorModifierSelection::LiveGeometry, &host) ==
               VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::EvaluationFailed);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    ModifierTestHost host;
    host.results = {MakeModifierResult(static_cast<VectorModifierOutcome>(9))};
    CHECK_TRUE(layout.applyModifier(1, VectorModifierSelection::LiveGeometry, &host) ==
               VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    ModifierTestHost host;
    CHECK_TRUE(layout.applyModifier(1, VectorModifierSelection::LiveGeometry, &host) ==
               VectorStatus::EvaluationFailed);
    CHECK_TRUE(host.callCount == 1);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f), 0, GeometryRole::Shape) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             5) == VectorStatus::Ok);
    CHECK_TRUE(FlushPendingForTest(&layout) == VectorStatus::Ok);
    TestGeometryEvaluator evaluator;
    evaluator.lengths = {{10, 100.0f}, {20, 100.0f}};
    CHECK_TRUE(layout.trimPath(0.0f, 0.0f, 0.0f, TrimKind::Continuous, 6, &evaluator) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({70, 0.8f}) == VectorStatus::Ok);
    ModifierTestHost host;
    host.results = {MakeModifierResult(VectorModifierOutcome::Replaced, 101, GeometryRole::Text),
                    MakeModifierResult(VectorModifierOutcome::Unchanged),
                    MakeModifierResult(VectorModifierOutcome::Replaced, 202, GeometryRole::Shape),
                    MakeModifierResult(VectorModifierOutcome::Unchanged)};
    CHECK_TRUE(layout.applyModifier(12, VectorModifierSelection::LiveGeometry, &host) ==
               VectorStatus::Ok);
    CHECK_TRUE(host.callCount == 1);
    CHECK_TRUE(host.inputs.size() == 4);
    if (host.inputs.size() == 4) {
      CHECK_TRUE(host.inputs[0].trims.size() == 1);
      CHECK_TRUE(host.inputs[1].trims.size() == 1);
    }
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 4);
    CHECK_TRUE(result.styles.size() == 1);
    if (result.geometries.size() == 4 && host.inputs.size() == 4) {
      for (size_t index = 0; index < 4; ++index) {
        const auto id = result.geometries[index].instanceId;
        CHECK_TRUE(id != 0 && id == host.inputs[index].instanceId);
        for (size_t prior = 0; prior < index; ++prior) {
          CHECK_TRUE(id != result.geometries[prior].instanceId);
        }
      }
      CHECK_TRUE(result.geometries[0].geometryId == 101);
      CHECK_TRUE(result.geometries[0].role == GeometryRole::Text);
      CHECK_TRUE(result.geometries[0].trims.empty());
      CHECK_TRUE(!result.geometries[0].dropped);
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, MakeTranslate(1.0f, 0.0f)));
      CHECK_TRUE(result.geometries[0].copies.size() == 1);
      if (result.geometries[0].copies.size() == 1) {
        CHECK_TRUE(result.geometries[0].copies[0].copyIndex == 0);
      }
      CHECK_TRUE(result.geometries[1].geometryId == 20);
      CHECK_TRUE(result.geometries[1].role == GeometryRole::Text);
      CHECK_TRUE(result.geometries[1].trims.size() == 1);
      CHECK_TRUE(result.geometries[1].dropped);
      CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(2.0f, 0.0f)));
      CHECK_TRUE(result.geometries[2].geometryId == 202);
      CHECK_TRUE(result.geometries[2].role == GeometryRole::Shape);
      CHECK_TRUE(result.geometries[2].trims.empty());
      CHECK_TRUE(!result.geometries[2].dropped);
      CHECK_TRUE(MatricesEqual(result.geometries[2].matrix, MakeTranslate(11.0f, 0.0f)));
      CHECK_TRUE(result.geometries[2].copies.size() == 1);
      if (result.geometries[2].copies.size() == 1) {
        CHECK_TRUE(result.geometries[2].copies[0].copyIndex == 1);
      }
      CHECK_TRUE(result.geometries[3].geometryId == 20);
      CHECK_TRUE(result.geometries[3].trims.size() == 1);
      CHECK_TRUE(result.geometries[3].dropped);
    }
    if (result.styles.size() == 1) {
      CHECK_TRUE(result.styles[0].styleId == 70);
      CHECK_TRUE(result.styles[0].bindings.size() == 4);
      if (result.styles[0].bindings.size() == 4 && result.geometries.size() == 4) {
        const float expectedX[4] = {1.0f, 2.0f, 11.0f, 12.0f};
        for (size_t index = 0; index < 4; ++index) {
          const auto& binding = result.styles[0].bindings[index];
          CHECK_TRUE(binding.instanceId == result.geometries[index].instanceId);
          CHECK_TRUE(
              MatricesEqual(binding.bindingMatrix, MakeTranslate(expectedX[index], 0.0f), 1e-3f));
          CHECK_TRUE(
              MatricesEqual(binding.finalMatrix, MakeTranslate(expectedX[index], 0.0f), 1e-3f));
        }
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f), 0, GeometryRole::Shape) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({50, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({51, 0.75f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(30, MakeTranslate(3.0f, 0.0f), 0, GeometryRole::Shape) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({52, 1.0f}) == VectorStatus::Ok);
    ModifierTestHost host;
    host.results = {MakeModifierResult(VectorModifierOutcome::Removed),
                    MakeModifierResult(VectorModifierOutcome::Unchanged),
                    MakeModifierResult(VectorModifierOutcome::Removed)};
    CHECK_TRUE(layout.applyModifier(21, VectorModifierSelection::LiveGeometry, &host) ==
               VectorStatus::Ok);
    CHECK_TRUE(host.inputs.size() == 3);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (result.geometries.size() == 1) {
      CHECK_TRUE(result.geometries[0].instanceId == 2);
      CHECK_TRUE(result.geometries[0].geometryId == 20);
      CHECK_TRUE(result.geometries[0].role == GeometryRole::Text);
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, MakeTranslate(2.0f, 0.0f)));
    }
    CHECK_TRUE(result.styles.size() == 3);
    if (result.styles.size() == 3) {
      CHECK_TRUE(result.styles[0].styleId == 50);
      CHECK_FLOAT_NEAR(result.styles[0].opacity, 0.5f, 1e-6f);
      CHECK_TRUE(result.styles[0].bindings.empty());
      CHECK_TRUE(result.styles[1].styleId == 51);
      CHECK_TRUE(result.styles[1].bindings.size() == 1);
      if (result.styles[1].bindings.size() == 1) {
        CHECK_TRUE(result.styles[1].bindings[0].instanceId == 2);
        CHECK_TRUE(
            MatricesEqual(result.styles[1].bindings[0].bindingMatrix, MakeTranslate(2.0f, 0.0f)));
        CHECK_TRUE(
            MatricesEqual(result.styles[1].bindings[0].finalMatrix, MakeTranslate(2.0f, 0.0f)));
      }
      CHECK_TRUE(result.styles[2].styleId == 52);
      CHECK_TRUE(result.styles[2].bindings.size() == 1);
      if (result.styles[2].bindings.size() == 1) {
        CHECK_TRUE(result.styles[2].bindings[0].instanceId == 2);
      }
    }
    CHECK_TRUE(result.unboundGeometryIndices.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             3) == VectorStatus::Ok);
    ModifierTestHost host;
    host.results = {MakeModifierResult(VectorModifierOutcome::Replaced, 99, GeometryRole::Text),
                    MakeModifierResult(VectorModifierOutcome::Replaced, 99, GeometryRole::Text)};
    CHECK_TRUE(layout.applyModifier(4, VectorModifierSelection::LiveGeometry, &host) ==
               VectorStatus::Ok);
    CHECK_TRUE(host.inputs.size() == 2);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(!result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 2);
    for (const auto& entry : result.geometries) {
      CHECK_TRUE(entry.geometryId == 99);
      CHECK_TRUE(entry.role == GeometryRole::Text);
      CHECK_TRUE(entry.copies.size() == 1);
    }
  }
}

void TestVectorLayoutMergePath() {
  const Matrix identity = {};
  {
    VectorLayout layout;
    CHECK_TRUE(layout.mergePath(1, nullptr) == VectorStatus::InvalidInput);
    CHECK_TRUE(layout.status() == VectorStatus::Ok);
    MergeTestHost host;
    CHECK_TRUE(layout.mergePath(2, &host) == VectorStatus::Ok);
    CHECK_TRUE(host.callCount == 0);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.empty());
    CHECK_TRUE(result.styles.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    ModifierTestHost modifier;
    modifier.results = {MakeModifierResult(VectorModifierOutcome::Removed)};
    CHECK_TRUE(layout.applyModifier(1, VectorModifierSelection::LiveGeometry, &modifier) ==
               VectorStatus::Ok);
    MergeTestHost merge;
    CHECK_TRUE(layout.mergePath(2, &merge) == VectorStatus::Ok);
    CHECK_TRUE(merge.callCount == 0);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.empty());
    CHECK_TRUE(result.styles.size() == 1);
    if (result.styles.size() == 1) {
      CHECK_TRUE(result.styles[0].bindings.empty());
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f), 0, GeometryRole::Shape) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({5, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.25f, 0.75f, 0.0f, TrimKind::Separate, 6) == VectorStatus::Ok);
    MergeTestHost host;
    host.result = MakeMergeResult(VectorMergeOutcome::NoGeometry);
    CHECK_TRUE(layout.mergePath(7, &host) == VectorStatus::Ok);
    CHECK_TRUE(host.callCount == 1);
    CHECK_TRUE(host.inputs.size() == 2);
    if (host.inputs.size() == 2) {
      CHECK_TRUE(host.inputs[0].modifierId == 7);
      CHECK_TRUE(host.inputs[0].instanceId == 1);
      CHECK_TRUE(host.inputs[0].geometryId == 10);
      CHECK_TRUE(host.inputs[0].role == GeometryRole::Shape);
      CHECK_TRUE(host.inputs[0].trims.size() == 1);
      CHECK_TRUE(MatricesEqual(host.inputs[0].matrix, MakeTranslate(1.0f, 0.0f)));
      CHECK_TRUE(host.inputs[1].geometryId == 20);
      CHECK_TRUE(host.inputs[1].role == GeometryRole::Text);
      CHECK_TRUE(host.inputs[1].trims.size() == 1);
    }
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    CHECK_TRUE(result.styles.size() == 1);
    if (result.geometries.size() == 2) {
      CHECK_TRUE(result.geometries[0].trims.size() == 1);
      CHECK_TRUE(result.geometries[1].role == GeometryRole::Text);
    }
    if (result.styles.size() == 1) {
      CHECK_TRUE(result.styles[0].bindings.size() == 2);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(1, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({10, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(2, MakeTranslate(2.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({20, 0.8f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(3, MakeTranslate(3.0f, 0.0f)) == VectorStatus::Ok);
    MergeTestHost host;
    host.result = MakeMergeResult(VectorMergeOutcome::ReplaceEmpty);
    CHECK_TRUE(layout.mergePath(8, &host) == VectorStatus::Ok);
    CHECK_TRUE(host.callCount == 1);
    CHECK_TRUE(host.inputs.size() == 2);
    if (host.inputs.size() == 2) {
      CHECK_TRUE(host.inputs[0].modifierId == 8);
      CHECK_TRUE(host.inputs[0].instanceId == 2);
      CHECK_TRUE(host.inputs[0].geometryId == 2);
      CHECK_TRUE(host.inputs[0].role == GeometryRole::Text);
      CHECK_TRUE(MatricesEqual(host.inputs[0].matrix, MakeTranslate(2.0f, 0.0f)));
      CHECK_TRUE(host.inputs[1].instanceId == 3);
      CHECK_TRUE(host.inputs[1].geometryId == 3);
      CHECK_TRUE(host.inputs[1].role == GeometryRole::Shape);
      CHECK_TRUE(MatricesEqual(host.inputs[1].matrix, MakeTranslate(3.0f, 0.0f)));
    }
    CHECK_TRUE(layout.endGroup() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (result.geometries.size() == 1) {
      CHECK_TRUE(result.geometries[0].instanceId == 1);
      CHECK_TRUE(result.geometries[0].geometryId == 1);
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, MakeTranslate(1.0f, 0.0f)));
    }
    CHECK_TRUE(result.styles.size() == 1);
    if (result.styles.size() == 1) {
      CHECK_TRUE(result.styles[0].styleId == 10);
      CHECK_TRUE(result.styles[0].bindings.size() == 1);
      if (result.styles[0].bindings.size() == 1) {
        CHECK_TRUE(result.styles[0].bindings[0].instanceId == 1);
      }
    }
    CHECK_TRUE(result.unboundGeometryIndices.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(50, MakeTranslate(5.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({40, 0.4f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({60, 0.9f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.trimPath(0.5f, 1.0f, 0.0f, TrimKind::Separate, 7) == VectorStatus::Ok);
    MergeTestHost host;
    host.result = MakeMergeResult(VectorMergeOutcome::Replace, 999, GeometryRole::Text);
    CHECK_TRUE(layout.mergePath(9, &host) == VectorStatus::Ok);
    CHECK_TRUE(host.callCount == 1);
    CHECK_TRUE(host.inputs.size() == 2);
    CHECK_TRUE(layout.endGroup() == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 2);
    CHECK_TRUE(result.styles.size() == 1);
    if (result.geometries.size() == 2) {
      CHECK_TRUE(result.geometries[0].geometryId == 50);
      CHECK_TRUE(result.geometries[1].geometryId == 999);
      CHECK_TRUE(result.geometries[1].role == GeometryRole::Text);
      CHECK_TRUE(result.geometries[1].instanceId == 4);
      CHECK_TRUE(result.geometries[1].trims.empty());
      CHECK_TRUE(result.geometries[1].copies.empty());
      CHECK_TRUE(!result.geometries[1].dropped);
      CHECK_TRUE(MatricesEqual(result.geometries[1].matrix, MakeTranslate(100.0f, 0.0f)));
    }
    if (result.styles.size() == 1) {
      CHECK_TRUE(result.styles[0].styleId == 40);
      CHECK_TRUE(result.styles[0].bindings.size() == 1);
      if (result.styles[0].bindings.size() == 1) {
        CHECK_TRUE(result.styles[0].bindings[0].instanceId == 1);
        CHECK_TRUE(
            MatricesEqual(result.styles[0].bindings[0].bindingMatrix, MakeTranslate(5.0f, 0.0f)));
        CHECK_TRUE(
            MatricesEqual(result.styles[0].bindings[0].finalMatrix, MakeTranslate(5.0f, 0.0f)));
      }
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 0.5f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f)) == VectorStatus::Ok);
    MergeTestHost host;
    host.result = MakeMergeResult(VectorMergeOutcome::Replace, 77, GeometryRole::Shape);
    CHECK_TRUE(layout.mergePath(3, &host) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.size() == 1);
    if (result.geometries.size() == 1) {
      CHECK_TRUE(result.geometries[0].instanceId == 3);
      CHECK_TRUE(result.geometries[0].geometryId == 77);
      CHECK_TRUE(result.geometries[0].role == GeometryRole::Shape);
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, Matrix{}));
      CHECK_TRUE(result.geometries[0].trims.empty());
      CHECK_TRUE(result.geometries[0].copies.empty());
      CHECK_TRUE(!result.geometries[0].dropped);
    }
    CHECK_TRUE(result.styles.empty());
    CHECK_TRUE(result.unboundGeometryIndices.size() == 1);
    if (result.unboundGeometryIndices.size() == 1) {
      CHECK_TRUE(result.unboundGeometryIndices[0] == 0);
    }
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    MergeTestHost host;
    host.result = MakeMergeResult(VectorMergeOutcome::Replace, 30, GeometryRole::Shape);
    CHECK_TRUE(layout.mergePath(1, &host) == VectorStatus::BudgetExceeded);
    CHECK_TRUE(layout.status() == VectorStatus::BudgetExceeded);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::BudgetExceeded);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorBudget budget = {};
    budget.maxSlotCount = 2;
    VectorLayout layout(budget);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, identity) == VectorStatus::Ok);
    MergeTestHost host;
    host.result = MakeMergeResult(VectorMergeOutcome::ReplaceEmpty);
    CHECK_TRUE(layout.mergePath(1, &host) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.geometries.empty());
    CHECK_TRUE(result.styles.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    MergeTestHost host;
    host.evaluateResult = false;
    CHECK_TRUE(layout.mergePath(1, &host) == VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
    auto result = layout.finish();
    CHECK_TRUE(result.status == VectorStatus::EvaluationFailed);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 1.0f}) == VectorStatus::Ok);
    MergeTestHost host;
    host.result.outcome = static_cast<VectorMergeOutcome>(9);
    CHECK_TRUE(layout.mergePath(1, &host) == VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    MergeTestHost host;
    host.result = MakeMergeResult(VectorMergeOutcome::Replace, 5, static_cast<GeometryRole>(7));
    CHECK_TRUE(layout.mergePath(1, &host) == VectorStatus::EvaluationFailed);
    CHECK_TRUE(layout.status() == VectorStatus::EvaluationFailed);
    auto result = layout.finish();
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             3) == VectorStatus::Ok);
    MergeTestHost host;
    host.result = MakeMergeResult(VectorMergeOutcome::Replace, 88, GeometryRole::Shape);
    CHECK_TRUE(layout.mergePath(4, &host) == VectorStatus::Ok);
    CHECK_TRUE(host.inputs.size() == 2);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(!result.hasTrailingRepeat);
    CHECK_TRUE(result.geometries.size() == 1);
    if (result.geometries.size() == 1) {
      CHECK_TRUE(result.geometries[0].geometryId == 88);
      CHECK_TRUE(MatricesEqual(result.geometries[0].matrix, Matrix{}));
    }
  }
}

void TestVectorLayoutFinishRootTransform() {
  const Matrix identity = {};
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({100, 0.8f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(20, MakeTranslate(2.0f, 0.0f)) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({101, 1.0f}) == VectorStatus::Ok);
    CHECK_TRUE(layout.endGroup() == VectorStatus::Ok);
    const Matrix rootMatrix = MakeScale(2.0f, 3.0f);
    const Matrix expectedFirst = ComposeMatrix(rootMatrix, MakeTranslate(1.0f, 0.0f));
    const Matrix expectedSecond = ComposeMatrix(rootMatrix, MakeTranslate(102.0f, 0.0f));
    auto transformed = layout.finish(rootMatrix, 0.5f);
    CHECK_TRUE(transformed.ok());
    CHECK_TRUE(!transformed.hasTrailingRepeat);
    CHECK_TRUE(transformed.geometries.size() == 2);
    CHECK_TRUE(transformed.styles.size() == 2);
    if (transformed.geometries.size() == 2 && transformed.styles.size() == 2) {
      CHECK_TRUE(MatricesEqual(transformed.geometries[0].matrix, expectedFirst));
      CHECK_TRUE(MatricesEqual(transformed.geometries[1].matrix, expectedSecond));
      CHECK_FLOAT_NEAR(transformed.styles[0].opacity, 0.4f, 1e-5f);
      CHECK_FLOAT_NEAR(transformed.styles[1].opacity, 0.25f, 1e-5f);
      if (transformed.styles[0].bindings.size() == 1) {
        CHECK_TRUE(MatricesEqual(transformed.styles[0].bindings[0].bindingMatrix,
                                 MakeTranslate(1.0f, 0.0f)));
        CHECK_TRUE(MatricesEqual(transformed.styles[0].bindings[0].finalMatrix, expectedFirst));
      }
      if (transformed.styles[1].bindings.size() == 1) {
        CHECK_TRUE(MatricesEqual(transformed.styles[1].bindings[0].bindingMatrix,
                                 MakeTranslate(2.0f, 0.0f)));
        CHECK_TRUE(MatricesEqual(transformed.styles[1].bindings[0].finalMatrix, expectedSecond));
      }
    }
    CHECK_TRUE(transformed.unboundGeometryIndices.empty());
    auto repeated = layout.finish(rootMatrix, 0.5f);
    CHECK_TRUE(LayoutResultsEqual(transformed, repeated));
    auto plain = layout.finish();
    CHECK_TRUE(plain.ok());
    if (plain.geometries.size() == 2 && plain.styles.size() == 2) {
      CHECK_TRUE(MatricesEqual(plain.geometries[0].matrix, MakeTranslate(1.0f, 0.0f)));
      CHECK_TRUE(MatricesEqual(plain.geometries[1].matrix, MakeTranslate(102.0f, 0.0f)));
      CHECK_FLOAT_NEAR(plain.styles[0].opacity, 0.8f, 1e-5f);
      CHECK_FLOAT_NEAR(plain.styles[1].opacity, 0.5f, 1e-5f);
    }
    auto identityFinish = layout.finish(identity, 1.0f);
    CHECK_TRUE(LayoutResultsEqual(identityFinish, plain));
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(10.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({50, 0.9f}) == VectorStatus::Ok);
    const RepeaterCopyValues values = MakeRepeaterValues(2.0f, 100.0f, 0.0f);
    CHECK_TRUE(layout.repeat(values, RepeaterOrder::BelowOriginal, 7) == VectorStatus::Ok);
    const Matrix rootMatrix = MakeTranslate(50.0f, 0.0f);
    auto transformed = layout.finish(rootMatrix, 0.5f);
    CHECK_TRUE(transformed.ok());
    CHECK_TRUE(transformed.hasTrailingRepeat);
    CHECK_TRUE(transformed.trailingRepeat.repeaterId == 7);
    CHECK_TRUE(transformed.trailingRepeat.order == RepeaterOrder::BelowOriginal);
    CHECK_TRUE(transformed.geometries.size() == 1);
    CHECK_TRUE(transformed.styles.size() == 1);
    if (transformed.geometries.size() == 1) {
      CHECK_TRUE(transformed.geometries[0].role == GeometryRole::Text);
      CHECK_TRUE(transformed.geometries[0].copies.empty());
      CHECK_TRUE(MatricesEqual(transformed.geometries[0].matrix, MakeTranslate(10.0f, 0.0f)));
    }
    if (transformed.styles.size() == 1) {
      CHECK_FLOAT_NEAR(transformed.styles[0].opacity, 0.9f, 1e-5f);
      if (transformed.styles[0].bindings.size() == 1) {
        CHECK_TRUE(MatricesEqual(transformed.styles[0].bindings[0].bindingMatrix,
                                 MakeTranslate(10.0f, 0.0f)));
        CHECK_TRUE(MatricesEqual(transformed.styles[0].bindings[0].finalMatrix,
                                 MakeTranslate(10.0f, 0.0f)));
      }
    }
    auto plain = layout.finish();
    CHECK_TRUE(plain.ok());
    CHECK_TRUE(plain.hasTrailingRepeat);
    if (plain.geometries.size() == 1) {
      CHECK_TRUE(MatricesEqual(plain.geometries[0].matrix, MakeTranslate(10.0f, 0.0f)));
      CHECK_TRUE(plain.geometries[0].copies.empty());
    }
    if (plain.styles.size() == 1) {
      CHECK_FLOAT_NEAR(plain.styles[0].opacity, 0.9f, 1e-6f);
    }
    auto again = layout.finish(rootMatrix, 0.5f);
    CHECK_TRUE(LayoutResultsEqual(transformed, again));
  }
  {
    Matrix badMatrix = identity;
    badMatrix.translateX = nan;
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(1.0f, 0.0f)) == VectorStatus::Ok);
    auto result = layout.finish(badMatrix, 1.0f);
    CHECK_TRUE(result.status == VectorStatus::SizeOverflow);
    CHECK_TRUE(result.geometries.empty());
    CHECK_TRUE(result.styles.empty());
    CHECK_TRUE(layout.status() == VectorStatus::SizeOverflow);
    auto after = layout.finish();
    CHECK_TRUE(after.status == VectorStatus::SizeOverflow);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 0.5f}) == VectorStatus::Ok);
    auto infAlpha = layout.finish(identity, inf);
    CHECK_TRUE(infAlpha.status == VectorStatus::SizeOverflow);
    CHECK_TRUE(infAlpha.geometries.empty());
    CHECK_TRUE(infAlpha.styles.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    auto nanAlpha = layout.finish(identity, nan);
    CHECK_TRUE(nanAlpha.status == VectorStatus::SizeOverflow);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(3.0e38f, 0.0f)) == VectorStatus::Ok);
    auto result = layout.finish(MakeTranslate(3.0e38f, 0.0f), 1.0f);
    CHECK_TRUE(result.status == VectorStatus::SizeOverflow);
    CHECK_TRUE(result.geometries.empty());
    CHECK_TRUE(layout.status() == VectorStatus::SizeOverflow);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({1, 3.0e38f}) == VectorStatus::Ok);
    auto result = layout.finish(identity, 3.0e38f);
    CHECK_TRUE(result.status == VectorStatus::SizeOverflow);
    CHECK_TRUE(result.styles.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.beginGroup(identity, 1.0f) == VectorStatus::Ok);
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    auto result = layout.finish(identity, 1.0f);
    CHECK_TRUE(result.status == VectorStatus::InvalidGroup);
    CHECK_TRUE(result.geometries.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.endGroup() == VectorStatus::InvalidGroup);
    auto result = layout.finish(identity, 1.0f);
    CHECK_TRUE(result.status == VectorStatus::InvalidGroup);
    CHECK_TRUE(result.geometries.empty());
  }
}

void TestVisitVectorLayoutResult() {
  const Matrix identity = {};
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(3.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({4, 0.5f}) == VectorStatus::Ok);
    auto result = layout.finish();
    VisitLayoutTestHost host;
    CHECK_TRUE(VisitVectorLayoutResult(result, &host));
    CHECK_TRUE(host.calls.size() == 1);
    if (host.calls.size() == 1) {
      const auto& record = host.calls[0];
      CHECK_TRUE(!record.copy.hasRepeat);
      CHECK_TRUE(record.copy.repeaterId == 0);
      CHECK_TRUE(record.copy.copyIndex == 0);
      CHECK_TRUE(MatricesEqual(record.copy.copyMatrix, Matrix{}));
      CHECK_FLOAT(record.copy.copyAlpha, 1.0f);
      CHECK_TRUE(record.geometryCount == 1);
      CHECK_TRUE(record.styleCount == 1);
      CHECK_TRUE(record.firstGeometryId == 10);
      CHECK_TRUE(record.firstRole == GeometryRole::Text);
      CHECK_TRUE(record.firstInstanceId == 1);
      CHECK_TRUE(MatricesEqual(record.firstGeometryMatrix, MakeTranslate(3.0f, 0.0f)));
      CHECK_FLOAT_NEAR(record.firstStyleOpacity, 0.5f, 1e-6f);
      CHECK_TRUE(record.hasBinding);
      CHECK_TRUE(MatricesEqual(record.firstBindingMatrix, MakeTranslate(3.0f, 0.0f)));
    }
    VisitLayoutTestHost stopHost;
    stopHost.failAtCall = 0;
    CHECK_TRUE(!VisitVectorLayoutResult(result, &stopHost));
    CHECK_TRUE(stopHost.calls.size() == 1);
    CHECK_TRUE(!VisitVectorLayoutResult<VisitLayoutTestHost>(result, nullptr));
    VisitLayoutTestHost emptyHost;
    VectorLayoutResult failed = {};
    failed.status = VectorStatus::EvaluationFailed;
    CHECK_TRUE(!VisitVectorLayoutResult(failed, &emptyHost));
    CHECK_TRUE(emptyHost.calls.empty());
    VectorLayoutResult emptyResult = {};
    CHECK_TRUE(VisitVectorLayoutResult(emptyResult, &emptyHost));
    CHECK_TRUE(emptyHost.calls.size() == 1);
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, MakeTranslate(10.0f, 0.0f), 0, GeometryRole::Text) ==
               VectorStatus::Ok);
    CHECK_TRUE(layout.addStyle({50, 0.9f}) == VectorStatus::Ok);
    const RepeaterCopyValues values = MakeRepeaterValues(2.5f, 100.0f, 0.0f);
    CHECK_TRUE(layout.repeat(values, RepeaterOrder::BelowOriginal, 7) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    CHECK_TRUE(result.hasTrailingRepeat);
    VisitLayoutTestHost host;
    CHECK_TRUE(VisitVectorLayoutResult(result, &host));
    CHECK_TRUE(host.calls.size() == 3);
    const size_t expectedIndices[3] = {2, 1, 0};
    if (host.calls.size() == 3) {
      for (size_t slot = 0; slot < 3; ++slot) {
        const size_t copyIndex = expectedIndices[slot];
        const RepeaterCopyResult expected = EvaluateRepeaterCopy(values, copyIndex);
        CHECK_TRUE(expected.state == RepeaterCopyState::Ready);
        const auto& record = host.calls[slot];
        CHECK_TRUE(record.copy.hasRepeat);
        CHECK_TRUE(record.copy.repeaterId == 7);
        CHECK_TRUE(record.copy.copyIndex == copyIndex);
        CHECK_FLOAT_NEAR(record.copy.copyAlpha, expected.alpha, 1e-6f);
        CHECK_TRUE(NearlyEquals(record.copy.copyMatrix.scaleX, expected.pose.a, 1e-4f));
        CHECK_TRUE(NearlyEquals(record.copy.copyMatrix.skewX, expected.pose.c, 1e-4f));
        CHECK_TRUE(NearlyEquals(record.copy.copyMatrix.translateX, expected.pose.tx, 1e-3f));
        CHECK_TRUE(NearlyEquals(record.copy.copyMatrix.skewY, expected.pose.b, 1e-4f));
        CHECK_TRUE(NearlyEquals(record.copy.copyMatrix.scaleY, expected.pose.d, 1e-4f));
        CHECK_TRUE(NearlyEquals(record.copy.copyMatrix.translateY, expected.pose.ty, 1e-3f));
        CHECK_TRUE(record.geometryCount == 1);
        CHECK_TRUE(record.styleCount == 1);
        CHECK_TRUE(record.firstGeometryId == 10);
        CHECK_TRUE(record.firstRole == GeometryRole::Text);
        CHECK_TRUE(record.firstInstanceId == 1);
        CHECK_TRUE(MatricesEqual(record.firstGeometryMatrix, MakeTranslate(10.0f, 0.0f)));
        CHECK_FLOAT_NEAR(record.firstStyleOpacity, 0.9f, 1e-6f);
        CHECK_TRUE(record.hasBinding);
        CHECK_TRUE(MatricesEqual(record.firstBindingMatrix, MakeTranslate(10.0f, 0.0f)));
        CHECK_TRUE(MatricesEqual(record.firstBindingFinalMatrix, MakeTranslate(10.0f, 0.0f)));
      }
    }
    const Matrix rootMatrix = MakeScale(2.0f, 3.0f);
    auto rootResult = layout.finish(rootMatrix, 0.5f);
    CHECK_TRUE(FlushPendingForTest(&layout) == VectorStatus::Ok);
    const auto expanded = layout.finish(rootMatrix, 0.5f);
    VisitLayoutTestHost rootHost;
    CHECK_TRUE(VisitVectorLayoutResult(rootResult, &rootHost));
    CHECK_TRUE(rootHost.calls.size() == 3);
    if (CHECK_TRUE(expanded.ok() && expanded.geometries.size() == 3 &&
                   expanded.styles.size() == 3) && rootHost.calls.size() == 3) {
      for (size_t index = 0; index < 3; ++index) {
        const auto& record = rootHost.calls[index];
        CHECK_TRUE(MatricesEqual(record.copy.mapMatrix(record.firstGeometryMatrix),
                                 expanded.geometries[index].matrix));
        CHECK_FLOAT_NEAR(record.copy.mapOpacity(record.firstStyleOpacity),
                         expanded.styles[index].opacity, 1e-5f);
        if (CHECK_TRUE(expanded.styles[index].bindings.size() == 1)) {
          const auto& binding = expanded.styles[index].bindings[0];
          CHECK_TRUE(MatricesEqual(record.firstBindingMatrix, binding.bindingMatrix));
          CHECK_TRUE(MatricesEqual(record.copy.mapMatrix(record.firstBindingFinalMatrix),
                                   binding.finalMatrix));
        }
      }
    }
    VisitLayoutTestHost stopHost;
    stopHost.failAtCall = 1;
    CHECK_TRUE(!VisitVectorLayoutResult(rootResult, &stopHost));
    CHECK_TRUE(stopHost.calls.size() == 2);
    if (stopHost.calls.size() == 2) {
      CHECK_TRUE(stopHost.calls[0].copy.copyIndex == 2);
      CHECK_TRUE(stopHost.calls[1].copy.copyIndex == 1);
    }
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    CHECK_TRUE(layout.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                             3) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.hasTrailingRepeat);
    VisitLayoutTestHost host;
    VectorLayoutResult invalidCopies = result;
    invalidCopies.trailingRepeat.values.copies = nan;
    CHECK_TRUE(!VisitVectorLayoutResult(invalidCopies, &host));
    CHECK_TRUE(host.calls.empty());
    VectorLayoutResult invalidPosition = result;
    invalidPosition.trailingRepeat.values.positionX = inf;
    CHECK_TRUE(!VisitVectorLayoutResult(invalidPosition, &host));
    CHECK_TRUE(host.calls.empty());
    VectorLayoutResult invalidPlan = result;
    invalidPlan.trailingRepeat.values.copies = 3.0e9f;
    CHECK_TRUE(!VisitVectorLayoutResult(invalidPlan, &host));
    CHECK_TRUE(host.calls.empty());
    VectorLayoutResult failedResult = result;
    failedResult.status = VectorStatus::EvaluationFailed;
    CHECK_TRUE(!VisitVectorLayoutResult(failedResult, &host));
    CHECK_TRUE(host.calls.empty());
  }
  {
    VectorLayout layout;
    CHECK_TRUE(layout.addGeometry(10, identity) == VectorStatus::Ok);
    const RepeaterCopyValues values = MakeRepeaterValues(3.0f, 3.0e38f, 1.0f);
    CHECK_TRUE(layout.repeat(values, RepeaterOrder::AboveOriginal, 9) == VectorStatus::Ok);
    auto result = layout.finish();
    CHECK_TRUE(result.ok());
    VisitLayoutTestHost host;
    CHECK_TRUE(VisitVectorLayoutResult(result, &host));
    CHECK_TRUE(host.calls.size() == 2);
    if (host.calls.size() == 2) {
      CHECK_TRUE(host.calls[0].copy.copyIndex == 0);
      CHECK_TRUE(host.calls[1].copy.copyIndex == 1);
    }
  }
}

int RunTests() {
  TestVectorMatrixCompose();
  TestRepeaterDrawOrder();
  TestRepeaterFractionalCopies();
  TestRepeaterAnchorTransform();
  TestRepeaterZeroNegativeNonFinite();
  TestVisitRepeaterCopiesHost();
  TestClassifyTrimRange();
  TestPlanContinuousTrim();
  TestApplyContinuousTrimHost();
  TestVectorScopeCaptureSelectionAndPostCaptureSnapshot();
  TestVectorScopeGroupCloseTransformsLiveMatrixAndChildAlphaOnly();
  TestVectorScopeMergeSelectsInOrderClearsPaintAndKeepsEmptyScopes();
  TestVectorScopeMergeRejectsDeepNestedGroupsAtomically();
  TestVectorLayoutBasicCapture();
  TestVectorLayoutGroupScopes();
  TestVectorLayoutSeparateTrim();
  TestVectorLayoutContinuousTrim();
  TestVectorLayoutRepeat();
  TestVectorLayoutRepeatCreatedBudgetAccounting();
  TestVectorLayoutTrailingRepeat();
  TestVectorLayoutValidationAndBudget();
  TestVectorLayoutGeometryRole();
  TestVectorLayoutApplyModifier();
  TestVectorLayoutMergePath();
  TestVectorLayoutFinishRootTransform();
  TestVisitVectorLayoutResult();
  if (gFailureCount != 0) {
    std::fprintf(stderr, "tgfx-vector-test: %d of %d checks failed\n", gFailureCount, gCheckCount);
    return 1;
  }
  std::printf("tgfx-vector-test: %d checks passed\n", gCheckCount);
  return 0;
}

}  // namespace

int main() {
  return RunTests();
}
