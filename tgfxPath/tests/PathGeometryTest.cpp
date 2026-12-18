#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <vector>
#include "tgfxPath/PathGeometry.h"

namespace tgfxPath {
namespace {

int gCheckCount = 0;
int gFailureCount = 0;

PathPoint P(float x, float y) {
  PathPoint point;
  point.x = x;
  point.y = y;
  return point;
}

PathGeometry MakeGeometry(const std::vector<PathVerb>& verbs, const std::vector<PathPoint>& points,
                          const std::vector<float>& conicWeights, FillRule fillRule) {
  PathGeometry geometry;
  geometry.verbs = verbs;
  geometry.points = points;
  geometry.conicWeights = conicWeights;
  geometry.fillRule = fillRule;
  return geometry;
}

PathGeometry MakeEmptyGeometry(FillRule fillRule) {
  PathGeometry geometry;
  geometry.fillRule = fillRule;
  return geometry;
}

PathGeometry MakeSentinelGeometry() {
  PathGeometry geometry;
  geometry.verbs = {PathVerb::Move, PathVerb::Line};
  geometry.points = {P(9, 8), P(9, 8), P(11, 12)};
  geometry.fillRule = FillRule::InverseEvenOdd;
  return geometry;
}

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

bool PointsEqualExact(const std::vector<PathPoint>& a, const std::vector<PathPoint>& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].x != b[i].x || a[i].y != b[i].y) {
      return false;
    }
  }
  return true;
}

bool WeightsEqualExact(const std::vector<float>& a, const std::vector<float>& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i] != b[i]) {
      return false;
    }
  }
  return true;
}

bool GeometryExactEqual(const PathGeometry& a, const PathGeometry& b) {
  return a.verbs == b.verbs && PointsEqualExact(a.points, b.points) &&
         WeightsEqualExact(a.conicWeights, b.conicWeights) && a.fillRule == b.fillRule;
}

bool RadiiExactEqual(const CornerRadii& a, const CornerRadii& b) {
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].x != b[i].x || a[i].y != b[i].y) {
      return false;
    }
  }
  return true;
}

void CheckVerbs(const std::vector<PathVerb>& actual, const std::vector<PathVerb>& expected,
                const char* label, const char* file, int line) {
  ++gCheckCount;
  if (actual == expected) {
    return;
  }
  char message[256];
  std::snprintf(message, sizeof(message), "%s: verbs differ (expected %zu, got %zu)", label,
                expected.size(), actual.size());
  ReportFailure(file, line, message);
}

void CheckPoints(const std::vector<PathPoint>& actual, const std::vector<PathPoint>& expected,
                 float tolerance, const char* label, const char* file, int line) {
  ++gCheckCount;
  if (actual.size() != expected.size()) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: point count expected %zu, got %zu", label,
                  expected.size(), actual.size());
    ReportFailure(file, line, message);
    return;
  }
  for (size_t i = 0; i < actual.size(); ++i) {
    const bool xOk = std::fabs(actual[i].x - expected[i].x) <= tolerance;
    const bool yOk = std::fabs(actual[i].y - expected[i].y) <= tolerance;
    if (!xOk || !yOk) {
      char message[256];
      std::snprintf(message, sizeof(message),
                    "%s: point %zu expected (%.9g, %.9g), got (%.9g, %.9g)", label, i,
                    static_cast<double>(expected[i].x), static_cast<double>(expected[i].y),
                    static_cast<double>(actual[i].x), static_cast<double>(actual[i].y));
      ReportFailure(file, line, message);
      return;
    }
  }
}

void CheckWeights(const std::vector<float>& actual, const std::vector<float>& expected,
                  float tolerance, const char* label, const char* file, int line) {
  ++gCheckCount;
  if (actual.size() != expected.size()) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: conic weight count expected %zu, got %zu", label,
                  expected.size(), actual.size());
    ReportFailure(file, line, message);
    return;
  }
  for (size_t i = 0; i < actual.size(); ++i) {
    if (!(std::fabs(actual[i] - expected[i]) <= tolerance)) {
      char message[256];
      std::snprintf(message, sizeof(message), "%s: weight %zu expected %.9g, got %.9g", label, i,
                    static_cast<double>(expected[i]), static_cast<double>(actual[i]));
      ReportFailure(file, line, message);
      return;
    }
  }
}

void CheckFillRule(FillRule actual, FillRule expected, const char* label, const char* file,
                   int line) {
  ++gCheckCount;
  if (actual != expected) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: fillRule expected %d, got %d", label,
                  static_cast<int>(expected), static_cast<int>(actual));
    ReportFailure(file, line, message);
  }
}

void CheckGeometry(const PathGeometry& actual, const PathGeometry& expected, float tolerance,
                   const char* label, const char* file, int line) {
  CheckVerbs(actual.verbs, expected.verbs, label, file, line);
  CheckPoints(actual.points, expected.points, tolerance, label, file, line);
  CheckWeights(actual.conicWeights, expected.conicWeights, tolerance, label, file, line);
  CheckFillRule(actual.fillRule, expected.fillRule, label, file, line);
}

void CheckRadii(const CornerRadii& actual, const CornerRadii& expected, float tolerance,
                const char* label, const char* file, int line) {
  ++gCheckCount;
  for (size_t i = 0; i < actual.size(); ++i) {
    const bool xOk = std::fabs(actual[i].x - expected[i].x) <= tolerance;
    const bool yOk = std::fabs(actual[i].y - expected[i].y) <= tolerance;
    if (!xOk || !yOk) {
      char message[256];
      std::snprintf(message, sizeof(message),
                    "%s: corner %zu expected (%.9g, %.9g), got (%.9g, %.9g)", label, i,
                    static_cast<double>(expected[i].x), static_cast<double>(expected[i].y),
                    static_cast<double>(actual[i].x), static_cast<double>(actual[i].y));
      ReportFailure(file, line, message);
      return;
    }
  }
}

void CheckNormalizeSuccess(const PathBounds& bounds, const CornerRadii& input,
                           const CornerRadii& expected, float tolerance, const char* label,
                           const char* file, int line) {
  CornerRadii out = {P(9, 8), P(7, 6), P(5, 4), P(3, 2)};
  const bool ok = NormalizeRRectRadii(bounds, input, &out);
  ++gCheckCount;
  if (!ok) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: NormalizeRRectRadii returned false", label);
    ReportFailure(file, line, message);
    return;
  }
  CheckRadii(out, expected, tolerance, label, file, line);
}

void CheckNormalizeFailure(const PathBounds& bounds, const CornerRadii& input, const char* label,
                           const char* file, int line) {
  CornerRadii out = {P(9, 8), P(7, 6), P(5, 4), P(3, 2)};
  const CornerRadii before = out;
  const bool ok = NormalizeRRectRadii(bounds, input, &out);
  ++gCheckCount;
  if (ok || !RadiiExactEqual(out, before)) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: expected false with unchanged output, returned %s",
                  label, ok ? "true" : "false");
    ReportFailure(file, line, message);
  }
}

void CheckRectangleOutline(float centerX, float centerY, float width, float height,
                           const CornerRoundness& cornerRoundness, bool reversed,
                           const PathGeometry& expected, float tolerance, const char* label,
                           const char* file, int line) {
  PathGeometry out = MakeSentinelGeometry();
  const bool ok =
      BuildRectangleOutline(centerX, centerY, width, height, cornerRoundness, reversed, &out);
  ++gCheckCount;
  if (!ok) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: BuildRectangleOutline returned false", label);
    ReportFailure(file, line, message);
    return;
  }
  CheckGeometry(out, expected, tolerance, label, file, line);
}

void ExpectBuildFailure(float centerX, float centerY, float width, float height,
                        const CornerRoundness& cornerRoundness, bool reversed, const char* label,
                        const char* file, int line) {
  const PathGeometry sentinel = MakeSentinelGeometry();
  PathGeometry out = sentinel;
  const bool ok =
      BuildRectangleOutline(centerX, centerY, width, height, cornerRoundness, reversed, &out);
  ++gCheckCount;
  if (ok || !GeometryExactEqual(out, sentinel)) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: expected false with unchanged output, returned %s",
                  label, ok ? "true" : "false");
    ReportFailure(file, line, message);
  }
}

void ExpectMeasureFailure(const PathGeometry& geometry, const char* label, const char* file,
                          int line) {
  float length = 42.5f;
  const bool ok = MeasureTrimLength(geometry, &length);
  ++gCheckCount;
  if (ok || length != 42.5f) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: expected false with unchanged length, returned %s",
                  label, ok ? "true" : "false");
    ReportFailure(file, line, message);
  }
}

void ExpectTrimInvalid(const PathGeometry& path, float start, float end,
                       const PathGeometry& sentinel, const char* label, const char* file,
                       int line) {
  PathGeometry out = sentinel;
  const TrimPathResult result = TrimPathByLength(path, start, end, &out);
  ++gCheckCount;
  if (result != TrimPathResult::Invalid || !GeometryExactEqual(out, sentinel)) {
    char message[256];
    std::snprintf(message, sizeof(message),
                  "%s: expected Invalid with unchanged output, got result %d", label,
                  static_cast<int>(result));
    ReportFailure(file, line, message);
  }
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

void TestPathGeometryBasics() {
  PathGeometry geometry;
  CHECK_TRUE(geometry.empty());
  CHECK_TRUE(geometry.verbs.empty());
  CHECK_TRUE(geometry.points.empty());
  CHECK_TRUE(geometry.conicWeights.empty());
  CHECK_TRUE(geometry.fillRule == FillRule::Winding);

  geometry.verbs.push_back(PathVerb::Move);
  geometry.points.push_back(P(1, 2));
  geometry.fillRule = FillRule::EvenOdd;
  CHECK_TRUE(!geometry.empty());
  geometry.clear();
  CHECK_TRUE(geometry.empty());
  CHECK_TRUE(geometry.verbs.empty());
  CHECK_TRUE(geometry.points.empty());
  CHECK_TRUE(geometry.conicWeights.empty());
  CHECK_TRUE(geometry.fillRule == FillRule::Winding);
}

void TestNormalizeRRectRadii() {
  const PathBounds bounds = {0.0f, 0.0f, 100.0f, 100.0f};
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();

  {
    const CornerRadii input = {P(10, 20), P(10, 20), P(10, 20), P(10, 20)};
    const CornerRadii expected = input;
    CheckNormalizeSuccess(bounds, input, expected, 0.0f, "uniform", __FILE__, __LINE__);
  }
  {
    const CornerRadii input = {P(5, 6), P(7, 8), P(9, 10), P(11, 12)};
    const CornerRadii expected = input;
    CheckNormalizeSuccess(bounds, input, expected, 0.0f, "distinct corners", __FILE__, __LINE__);
  }
  {
    const PathBounds narrowWidth = {0.0f, 0.0f, 20.0f, 100.0f};
    const CornerRadii input = {P(15, 5), P(15, 5), P(15, 5), P(15, 5)};
    const float scaledX = static_cast<float>(15.0 * (20.0 / 30.0));
    const float scaledY = static_cast<float>(5.0 * (20.0 / 30.0));
    const CornerRadii expected = {P(scaledX, scaledY), P(scaledX, scaledY), P(scaledX, scaledY),
                                  P(scaledX, scaledY)};
    CheckNormalizeSuccess(narrowWidth, input, expected, 1e-6f, "width scaling", __FILE__, __LINE__);
  }
  {
    const PathBounds narrowHeight = {0.0f, 0.0f, 100.0f, 20.0f};
    const CornerRadii input = {P(5, 15), P(5, 15), P(5, 15), P(5, 15)};
    const float scaledX = static_cast<float>(5.0 * (20.0 / 30.0));
    const float scaledY = static_cast<float>(15.0 * (20.0 / 30.0));
    const CornerRadii expected = {P(scaledX, scaledY), P(scaledX, scaledY), P(scaledX, scaledY),
                                  P(scaledX, scaledY)};
    CheckNormalizeSuccess(narrowHeight, input, expected, 1e-6f, "height scaling", __FILE__,
                          __LINE__);
  }
  {
    const PathBounds smallBoth = {0.0f, 0.0f, 20.0f, 10.0f};
    const CornerRadii input = {P(12, 6), P(12, 6), P(12, 6), P(12, 6)};
    const CornerRadii expected = {P(10, 5), P(10, 5), P(10, 5), P(10, 5)};
    CheckNormalizeSuccess(smallBoth, input, expected, 1e-6f, "min scale", __FILE__, __LINE__);
  }
  {
    const CornerRadii input = {P(-1, 10), P(10, -2), P(8, 8), P(4, 4)};
    const CornerRadii expected = {P(0, 0), P(0, 0), P(8, 8), P(4, 4)};
    CheckNormalizeSuccess(bounds, input, expected, 0.0f, "negative component", __FILE__, __LINE__);
  }
  {
    const CornerRadii input = {P(1, 1), P(1e-8f, 1e-8f), P(0.5f, 0.5f), P(0.25f, 0.25f)};
    const CornerRadii expected = {P(1, 1), P(0, 0), P(0.5f, 0.5f), P(0.25f, 0.25f)};
    CheckNormalizeSuccess(bounds, input, expected, 0.0f, "flush to zero", __FILE__, __LINE__);
  }
  {
    const CornerRadii input = {P(10, 0), P(8, 8), P(6, 6), P(4, 4)};
    const CornerRadii expected = {P(0, 0), P(8, 8), P(6, 6), P(4, 4)};
    CheckNormalizeSuccess(bounds, input, expected, 0.0f, "zero clears corner", __FILE__, __LINE__);
  }
  {
    const PathBounds zeroWidth = {0.0f, 0.0f, 0.0f, 10.0f};
    const CornerRadii input = {P(5, 5), P(5, 5), P(5, 5), P(5, 5)};
    const CornerRadii expected = {P(0, 0), P(0, 0), P(0, 0), P(0, 0)};
    CheckNormalizeSuccess(zeroWidth, input, expected, 0.0f, "zero width", __FILE__, __LINE__);
  }
  {
    const PathBounds aliasBounds = {0.0f, 0.0f, 30.0f, 30.0f};
    CornerRadii radii = {P(20, 5), P(20, 5), P(20, 5), P(20, 5)};
    const CornerRadii expected = {P(15, 3.75f), P(15, 3.75f), P(15, 3.75f), P(15, 3.75f)};
    const bool ok = NormalizeRRectRadii(aliasBounds, radii, &radii);
    ++gCheckCount;
    if (!ok) {
      ReportFailure(__FILE__, __LINE__, "alias: NormalizeRRectRadii returned false");
    } else {
      CheckRadii(radii, expected, 0.0f, "alias", __FILE__, __LINE__);
    }
  }

  {
    CornerRadii radii = {P(1, 1), P(1, 1), P(1, 1), P(1, 1)};
    CHECK_TRUE(!NormalizeRRectRadii(bounds, radii, nullptr));
  }
  {
    const CornerRadii input = {P(nan, 5), P(5, 5), P(5, 5), P(5, 5)};
    CheckNormalizeFailure(bounds, input, "nan radius", __FILE__, __LINE__);
  }
  {
    const CornerRadii input = {P(5, inf), P(5, 5), P(5, 5), P(5, 5)};
    CheckNormalizeFailure(bounds, input, "inf radius", __FILE__, __LINE__);
  }
  {
    const CornerRadii input = {P(5, 5), P(5, 5), P(5, 5), P(5, 5)};
    const PathBounds nanBounds = {nan, 0.0f, 100.0f, 100.0f};
    CheckNormalizeFailure(nanBounds, input, "nan bounds", __FILE__, __LINE__);
    const PathBounds infBounds = {0.0f, 0.0f, 100.0f, inf};
    CheckNormalizeFailure(infBounds, input, "inf bounds", __FILE__, __LINE__);
    const PathBounds unsortedWidth = {10.0f, 0.0f, 5.0f, 10.0f};
    CheckNormalizeFailure(unsortedWidth, input, "negative width", __FILE__, __LINE__);
    const PathBounds unsortedHeight = {0.0f, 10.0f, 10.0f, 5.0f};
    CheckNormalizeFailure(unsortedHeight, input, "negative height", __FILE__, __LINE__);
    const PathBounds widthOverflow = {-3.0e38f, 0.0f, 3.0e38f, 10.0f};
    CheckNormalizeFailure(widthOverflow, input, "width overflow", __FILE__, __LINE__);
    const PathBounds heightOverflow = {0.0f, -3.0e38f, 10.0f, 3.0e38f};
    CheckNormalizeFailure(heightOverflow, input, "height overflow", __FILE__, __LINE__);
  }
}

void TestBuildRectangleOutline() {
  const CornerRoundness squareRoundness = {0.0f, 0.0f, 0.0f, 0.0f};
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const float conicWeight = 0.707106781f;

  const PathGeometry expectedSquare = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line, PathVerb::Close},
      {P(140, 60), P(140, 60), P(140, 140), P(140, 140), P(60, 140), P(60, 140), P(60, 60)}, {},
      FillRule::Winding);
  CheckRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, squareRoundness, false, expectedSquare, 0.0f,
                        "square", __FILE__, __LINE__);

  const PathGeometry expectedReversedSquare = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line, PathVerb::Close},
      {P(140, 60), P(140, 60), P(60, 60), P(60, 60), P(60, 140), P(60, 140), P(140, 140)}, {},
      FillRule::Winding);
  CheckRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, squareRoundness, true, expectedReversedSquare,
                        0.0f, "reversed square", __FILE__, __LINE__);

  const PathGeometry expectedNonSquare = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line, PathVerb::Close},
      {P(50, 0), P(50, 0), P(50, 40), P(50, 40), P(-30, 40), P(-30, 40), P(-30, 0)}, {},
      FillRule::Winding);
  CheckRectangleOutline(10.0f, 20.0f, 80.0f, 40.0f, squareRoundness, false, expectedNonSquare, 0.0f,
                        "non square", __FILE__, __LINE__);

  const CornerRoundness roundedRoundness = {10.0f, 10.0f, 10.0f, 10.0f};
  const std::vector<float> fourWeights = {conicWeight, conicWeight, conicWeight, conicWeight};
  const PathGeometry expectedRounded = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Conic, PathVerb::Line, PathVerb::Conic,
       PathVerb::Line, PathVerb::Conic, PathVerb::Line, PathVerb::Conic, PathVerb::Close},
      {P(140, 70), P(140, 70), P(140, 130), P(140, 130), P(140, 140), P(130, 140), P(130, 140),
       P(70, 140), P(70, 140), P(60, 140),  P(60, 130),  P(60, 130),  P(60, 70),   P(60, 70),
       P(60, 60),  P(70, 60),  P(70, 60),   P(130, 60),  P(130, 60),  P(140, 60),  P(140, 70)},
      fourWeights, FillRule::Winding);
  CheckRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, roundedRoundness, false, expectedRounded,
                        0.0f, "rounded", __FILE__, __LINE__);

  const PathGeometry expectedReversedRounded = MakeGeometry(
      {PathVerb::Move, PathVerb::Conic, PathVerb::Line, PathVerb::Conic, PathVerb::Line,
       PathVerb::Conic, PathVerb::Line, PathVerb::Conic, PathVerb::Close},
      {P(140, 70), P(140, 70), P(140, 60), P(130, 60), P(130, 60), P(70, 60), P(70, 60), P(60, 60),
       P(60, 70), P(60, 70), P(60, 130), P(60, 130), P(60, 140), P(70, 140), P(70, 140),
       P(130, 140), P(130, 140), P(140, 140), P(140, 130)},
      fourWeights, FillRule::Winding);
  CheckRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, roundedRoundness, true,
                        expectedReversedRounded, 0.0f, "reversed rounded", __FILE__, __LINE__);

  const CornerRoundness clampedRoundness = {50.0f, 50.0f, 30.0f, 30.0f};
  const PathGeometry expectedClamped = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Conic, PathVerb::Line, PathVerb::Conic,
       PathVerb::Line, PathVerb::Conic, PathVerb::Line, PathVerb::Conic, PathVerb::Close},
      {P(140, 100), P(140, 100), P(140, 116), P(140, 116), P(140, 140), P(116, 140), P(116, 140),
       P(84, 140),  P(84, 140),  P(60, 140),  P(60, 116),  P(60, 116),  P(60, 100),  P(60, 100),
       P(60, 60),   P(100, 60),  P(100, 60),  P(100, 60),  P(100, 60),  P(140, 60),  P(140, 100)},
      fourWeights, FillRule::Winding);
  CheckRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, clampedRoundness, false, expectedClamped,
                        0.0f, "clamped corners", __FILE__, __LINE__);

  const CornerRoundness ovalRoundness = {60.0f, 60.0f, 60.0f, 60.0f};
  const PathGeometry expectedOval = MakeGeometry(
      {PathVerb::Move, PathVerb::Conic, PathVerb::Conic, PathVerb::Conic, PathVerb::Conic,
       PathVerb::Close},
      {P(140, 100), P(140, 100), P(140, 140), P(100, 140), P(100, 140), P(60, 140), P(60, 100),
       P(60, 100), P(60, 60), P(100, 60), P(100, 60), P(140, 60), P(140, 100)},
      fourWeights, FillRule::Winding);
  CheckRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, ovalRoundness, false, expectedOval, 0.0f,
                        "oval clamp", __FILE__, __LINE__);

  const CornerRoundness negativeRoundness = {10.0f, -5.0f, 10.0f, 10.0f};
  const PathGeometry expectedNegativeCorner = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Conic, PathVerb::Line, PathVerb::Conic,
       PathVerb::Line, PathVerb::Conic, PathVerb::Line, PathVerb::Conic, PathVerb::Close},
      {P(140, 60), P(140, 60), P(140, 130), P(140, 130), P(140, 140), P(130, 140), P(130, 140),
       P(70, 140), P(70, 140), P(60, 140),  P(60, 130),  P(60, 130),  P(60, 70),   P(60, 70),
       P(60, 60),  P(70, 60),  P(70, 60),   P(140, 60),  P(140, 60),  P(140, 60),  P(140, 60)},
      fourWeights, FillRule::Winding);
  CheckRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, negativeRoundness, false,
                        expectedNegativeCorner, 0.0f, "negative corner", __FILE__, __LINE__);

  {
    const float minExtent = 5e-3f;
    const float half = minExtent * 0.5f;
    const float left = 100.0f - half;
    const float right = left + minExtent;
    const float top = 100.0f - half;
    const float bottom = top + minExtent;
    const PathGeometry expectedClampedDims = MakeGeometry(
        {PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line, PathVerb::Close},
        {P(right, top), P(right, top), P(right, bottom), P(right, bottom), P(left, bottom),
         P(left, bottom), P(left, top)},
        {}, FillRule::Winding);
    CheckRectangleOutline(100.0f, 100.0f, 0.0f, 0.0f, squareRoundness, false, expectedClampedDims,
                          1e-6f, "zero dimensions", __FILE__, __LINE__);
  }
  {
    const PathGeometry expectedNegativeDimensions = MakeGeometry(
        {PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line, PathVerb::Close},
        {P(0.0025f, -0.0025f), P(0.0025f, -0.0025f), P(0.0025f, 0.0025f), P(0.0025f, 0.0025f),
         P(-0.0025f, 0.0025f), P(-0.0025f, 0.0025f), P(-0.0025f, -0.0025f)},
        {}, FillRule::Winding);
    CheckRectangleOutline(0.0f, 0.0f, 0.001f, -3.0f, squareRoundness, false,
                          expectedNegativeDimensions, 1e-7f, "negative dimensions", __FILE__,
                          __LINE__);
  }

  ExpectBuildFailure(nan, 100.0f, 80.0f, 80.0f, squareRoundness, false, "nan center x", __FILE__,
                     __LINE__);
  ExpectBuildFailure(100.0f, inf, 80.0f, 80.0f, squareRoundness, false, "inf center y", __FILE__,
                     __LINE__);
  ExpectBuildFailure(100.0f, 100.0f, nan, 80.0f, squareRoundness, false, "nan width", __FILE__,
                     __LINE__);
  ExpectBuildFailure(100.0f, 100.0f, 80.0f, inf, squareRoundness, false, "inf height", __FILE__,
                     __LINE__);
  const CornerRoundness nanRoundness = {0.0f, 0.0f, nan, 0.0f};
  const CornerRoundness infRoundness = {inf, 0.0f, 0.0f, 0.0f};
  ExpectBuildFailure(100.0f, 100.0f, 80.0f, 80.0f, nanRoundness, false, "nan roundness", __FILE__,
                     __LINE__);
  ExpectBuildFailure(100.0f, 100.0f, 80.0f, 80.0f, infRoundness, false, "inf roundness", __FILE__,
                     __LINE__);
  ExpectBuildFailure(3.0e38f, 100.0f, 3.0e38f, 80.0f, squareRoundness, false, "overflow bounds",
                     __FILE__, __LINE__);
  CHECK_TRUE(!BuildRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, squareRoundness, false, nullptr));
}

void TestMeasureTrimLength() {
  const CornerRoundness squareRoundness = {0.0f, 0.0f, 0.0f, 0.0f};
  PathGeometry rect;
  if (!CHECK_TRUE(
          BuildRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, squareRoundness, false, &rect))) {
    return;
  }

  float length = -123.0f;
  CHECK_TRUE(MeasureTrimLength(rect, &length));
  CHECK_FLOAT(length, 320.0f);

  PathGeometry evenOddRect = rect;
  evenOddRect.fillRule = FillRule::EvenOdd;
  length = -123.0f;
  CHECK_TRUE(MeasureTrimLength(evenOddRect, &length));
  CHECK_FLOAT(length, 320.0f);

  const PathGeometry twoContours = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Move, PathVerb::Line, PathVerb::Line,
       PathVerb::Close},
      {P(0, 0), P(0, 0), P(3, 4), P(10, 10), P(10, 10), P(13, 14), P(13, 14), P(10, 14)}, {},
      FillRule::Winding);
  length = -123.0f;
  CHECK_TRUE(MeasureTrimLength(twoContours, &length));
  CHECK_FLOAT(length, 17.0f);

  PathGeometry empty;
  length = -123.0f;
  CHECK_TRUE(MeasureTrimLength(empty, &length));
  CHECK_FLOAT(length, 0.0f);

  const PathGeometry moveOnly = MakeGeometry({PathVerb::Move}, {P(5, 5)}, {}, FillRule::Winding);
  length = -123.0f;
  CHECK_TRUE(MeasureTrimLength(moveOnly, &length));
  CHECK_FLOAT(length, 0.0f);

  CHECK_TRUE(!MeasureTrimLength(rect, nullptr));

  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const float huge = 3.0e38f;
  const PathGeometry hugeContours = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Move, PathVerb::Line},
      {P(0, 0), P(0, 0), P(0, huge), P(0, 0), P(0, 0), P(0, huge)}, {}, FillRule::Winding);
  ExpectMeasureFailure(hugeContours, "length sum overflow", __FILE__, __LINE__);
  const PathGeometry singleOverflowContour =
      MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line},
                   {P(0, 0), P(0, 0), P(0, huge), P(0, huge), P(0, 0)}, {}, FillRule::Winding);
  ExpectMeasureFailure(singleOverflowContour, "single contour length overflow", __FILE__, __LINE__);
  const PathGeometry overflowThenNormal = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Move, PathVerb::Line},
      {P(0, 0), P(0, 0), P(0, huge), P(0, huge), P(0, 0), P(10, 10), P(10, 10), P(13, 14)}, {},
      FillRule::Winding);
  ExpectMeasureFailure(overflowThenNormal, "overflow contour before normal contour", __FILE__,
                       __LINE__);
  const PathGeometry hugeConicWeight =
      MakeGeometry({PathVerb::Move, PathVerb::Conic}, {P(0, 0), P(0, 0), P(5, 5), P(10, 0)}, {huge},
                   FillRule::Winding);
  ExpectMeasureFailure(hugeConicWeight, "conic weight overflow", __FILE__, __LINE__);
  const PathGeometry conicWeightNine =
      MakeGeometry({PathVerb::Move, PathVerb::Conic}, {P(0, 0), P(0, 0), P(5, 5), P(10, 0)}, {9.0f},
                   FillRule::Winding);
  length = -123.0f;
  CHECK_TRUE(MeasureTrimLength(conicWeightNine, &length));
  CHECK_TRUE(std::isfinite(length) && length > 0.0f);
  ExpectMeasureFailure(MakeGeometry({PathVerb::Move}, {P(0, 0), P(1, 1)}, {}, FillRule::Winding),
                       "extra point", __FILE__, __LINE__);
  ExpectMeasureFailure(MakeGeometry({PathVerb::Line}, {P(0, 0), P(1, 1)}, {}, FillRule::Winding),
                       "line without move", __FILE__, __LINE__);
  ExpectMeasureFailure(MakeGeometry({static_cast<PathVerb>(42)}, {}, {}, FillRule::Winding),
                       "unknown verb", __FILE__, __LINE__);
  ExpectMeasureFailure(MakeGeometry({PathVerb::Close}, {}, {}, FillRule::Winding),
                       "close without move", __FILE__, __LINE__);
  ExpectMeasureFailure(MakeGeometry({PathVerb::Move, PathVerb::Conic},
                                    {P(0, 0), P(0, 0), P(5, 5), P(10, 0)}, {}, FillRule::Winding),
                       "missing conic weight", __FILE__, __LINE__);
  ExpectMeasureFailure(MakeGeometry({PathVerb::Move}, {P(0, 0)}, {0.5f}, FillRule::Winding),
                       "extra conic weight", __FILE__, __LINE__);
  ExpectMeasureFailure(MakeGeometry({PathVerb::Move, PathVerb::Line}, {P(0, 0), P(0, 0), P(nan, 0)},
                                    {}, FillRule::Winding),
                       "nan point", __FILE__, __LINE__);
  ExpectMeasureFailure(MakeGeometry({PathVerb::Move, PathVerb::Line}, {P(0, 0), P(0, 0), P(1, inf)},
                                    {}, FillRule::Winding),
                       "inf point", __FILE__, __LINE__);
  ExpectMeasureFailure(
      MakeGeometry({PathVerb::Move, PathVerb::Conic}, {P(0, 0), P(0, 0), P(5, 5), P(10, 0)}, {nan},
                   FillRule::Winding),
      "nan conic weight", __FILE__, __LINE__);
  ExpectMeasureFailure(
      MakeGeometry({PathVerb::Move, PathVerb::Conic}, {P(0, 0), P(0, 0), P(5, 5), P(10, 0)}, {inf},
                   FillRule::Winding),
      "inf conic weight", __FILE__, __LINE__);
  PathGeometry badFillRule = rect;
  badFillRule.fillRule = static_cast<FillRule>(99);
  ExpectMeasureFailure(badFillRule, "invalid fill rule", __FILE__, __LINE__);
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

void TestTrimPathByLength() {
  const CornerRoundness squareRoundness = {0.0f, 0.0f, 0.0f, 0.0f};
  PathGeometry rect;
  if (!CHECK_TRUE(
          BuildRectangleOutline(100.0f, 100.0f, 80.0f, 80.0f, squareRoundness, false, &rect))) {
    return;
  }
  const PathGeometry rectCopy = rect;
  const PathGeometry sentinel = MakeSentinelGeometry();
  const PathGeometry expectedEmpty = MakeEmptyGeometry(FillRule::Winding);
  PathGeometry out;
  TrimPathResult result;

  out = sentinel;
  result = TrimPathByLength(rect, 0.0f, 0.0f, &out);
  CHECK_TRUE(result == TrimPathResult::Empty);
  CHECK_TRUE(out.empty());
  CheckGeometry(out, expectedEmpty, 0.0f, "trim 0..0", __FILE__, __LINE__);

  PathGeometry inverseRect = rect;
  inverseRect.fillRule = FillRule::InverseEvenOdd;
  const PathGeometry inverseRectCopy = inverseRect;
  out = sentinel;
  result = TrimPathByLength(inverseRect, 0.5f, 0.5f, &out);
  CHECK_TRUE(result == TrimPathResult::Empty);
  CheckGeometry(out, expectedEmpty, 0.0f, "trim equal resets fill rule", __FILE__, __LINE__);
  CheckGeometry(inverseRect, inverseRectCopy, 0.0f, "inverse rect unchanged after equal trim",
                __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 0.0f, 0.25f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line},
                             {P(140, 60), P(140, 60), P(140, 140)}, {}, FillRule::Winding),
                0.0f, "trim 0..0.25", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 0.0f, 0.5f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line},
                             {P(140, 60), P(140, 60), P(140, 140), P(140, 140), P(60, 140)}, {},
                             FillRule::Winding),
                0.0f, "trim 0..0.5", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 0.0f, 0.75f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line},
                             {P(140, 60), P(140, 60), P(140, 140), P(140, 140), P(60, 140),
                              P(60, 140), P(60, 60)},
                             {}, FillRule::Winding),
                0.0f, "trim 0..0.75", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 0.0f, 1.0f, &out);
  CHECK_TRUE(result == TrimPathResult::Unchanged);
  CheckGeometry(out, sentinel, 0.0f, "trim 0..1 unchanged", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 0.0f, 0.999f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(
      out,
      MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line, PathVerb::Line},
                   {P(140, 60), P(140, 60), P(140, 140), P(140, 140), P(60, 140), P(60, 140),
                    P(60, 60), P(60, 60), P(139.68f, 60)},
                   {}, FillRule::Winding),
      1e-3f, "trim near 1 stays open", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 0.0f, std::nextafter(1.0f, 0.0f), &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line,
                              PathVerb::Line, PathVerb::Close},
                             {P(140, 60), P(140, 60), P(140, 140), P(140, 140), P(60, 140),
                              P(60, 140), P(60, 60), P(60, 60), P(140, 60)},
                             {}, FillRule::Winding),
                1e-4f, "trim closing threshold", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 1.0f, 0.0f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line,
                              PathVerb::Line, PathVerb::Close},
                             {P(140, 60), P(140, 60), P(60, 60), P(60, 60), P(60, 140), P(60, 140),
                              P(140, 140), P(140, 140), P(140, 60)},
                             {}, FillRule::Winding),
                0.0f, "trim 1..0", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 0.25f, 0.75f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line},
                             {P(140, 140), P(140, 140), P(140, 140), P(140, 140), P(60, 140),
                              P(60, 140), P(60, 60)},
                             {}, FillRule::Winding),
                0.0f, "trim 0.25..0.75", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(rect, 0.75f, 1.25f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Line},
                             {P(60, 60), P(60, 60), P(60, 60), P(60, 60), P(140, 60), P(140, 60),
                              P(140, 140)},
                             {}, FillRule::Winding),
                0.0f, "trim wrap 0.75..1.25", __FILE__, __LINE__);

  const PathGeometry twoContours = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Move, PathVerb::Line},
      {P(0, 0), P(0, 0), P(10, 0), P(0, 10), P(0, 10), P(0, 15)}, {}, FillRule::Winding);
  out = sentinel;
  result = TrimPathByLength(twoContours, 0.75f, 1.25f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Move, PathVerb::Line},
                             {P(0, 0), P(0, 0), P(3.75f, 0), P(0, 11.25f), P(0, 11.25f), P(0, 15)},
                             {}, FillRule::Winding),
                0.0f, "two contours wrap", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(twoContours, 1.0f, 0.0f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Move, PathVerb::Line},
                             {P(0, 15), P(0, 15), P(0, 10), P(10, 0), P(10, 0), P(0, 0)}, {},
                             FillRule::Winding),
                0.0f, "two contours reversed", __FILE__, __LINE__);

  PathGeometry evenOddRect = rect;
  evenOddRect.fillRule = FillRule::EvenOdd;
  const PathGeometry evenOddRectCopy = evenOddRect;
  out = sentinel;
  result = TrimPathByLength(evenOddRect, 0.0f, 0.25f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line},
                             {P(140, 60), P(140, 60), P(140, 140)}, {}, FillRule::EvenOdd),
                0.0f, "even odd trim", __FILE__, __LINE__);

  out = sentinel;
  result = TrimPathByLength(inverseRect, 0.0f, 0.5f, &out);
  CHECK_TRUE(result == TrimPathResult::Path);
  CheckGeometry(out,
                MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line},
                             {P(140, 60), P(140, 60), P(140, 140), P(140, 140), P(60, 140)}, {},
                             FillRule::InverseEvenOdd),
                0.0f, "inverse fill rule trim", __FILE__, __LINE__);

  const PathGeometry emptyEvenOdd = MakeEmptyGeometry(FillRule::EvenOdd);
  const PathGeometry emptyEvenOddCopy = emptyEvenOdd;
  out = sentinel;
  result = TrimPathByLength(emptyEvenOdd, 0.0f, 0.5f, &out);
  CHECK_TRUE(result == TrimPathResult::Empty);
  CheckGeometry(out, expectedEmpty, 0.0f, "empty input resets fill rule", __FILE__, __LINE__);
  CheckGeometry(emptyEvenOdd, emptyEvenOddCopy, 0.0f, "empty input unchanged", __FILE__, __LINE__);

  const PathGeometry zeroLength = MakeGeometry({PathVerb::Move, PathVerb::Line},
                                               {P(5, 5), P(5, 5), P(5, 5)}, {}, FillRule::EvenOdd);
  out = sentinel;
  result = TrimPathByLength(zeroLength, 0.0f, 0.5f, &out);
  CHECK_TRUE(result == TrimPathResult::Empty);
  CheckGeometry(out, expectedEmpty, 0.0f, "zero length resets fill rule", __FILE__, __LINE__);

  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const PathGeometry invalidCount =
      MakeGeometry({PathVerb::Move, PathVerb::Line}, {P(0, 0)}, {}, FillRule::Winding);
  ExpectTrimInvalid(invalidCount, 0.0f, 0.25f, sentinel, "invalid geometry", __FILE__, __LINE__);
  ExpectTrimInvalid(invalidCount, 0.0f, 1.0f, sentinel, "invalid geometry full range", __FILE__,
                    __LINE__);
  const float huge = 3.0e38f;
  const PathGeometry hugeContours = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Move, PathVerb::Line},
      {P(0, 0), P(0, 0), P(0, huge), P(0, 0), P(0, 0), P(0, huge)}, {}, FillRule::Winding);
  ExpectTrimInvalid(hugeContours, 0.0f, 0.5f, sentinel, "length sum overflow", __FILE__, __LINE__);
  const PathGeometry singleOverflowContour =
      MakeGeometry({PathVerb::Move, PathVerb::Line, PathVerb::Line},
                   {P(0, 0), P(0, 0), P(0, huge), P(0, huge), P(0, 0)}, {}, FillRule::Winding);
  ExpectTrimInvalid(singleOverflowContour, 0.0f, 0.5f, sentinel, "single contour length overflow",
                    __FILE__, __LINE__);
  const PathGeometry overflowThenNormal = MakeGeometry(
      {PathVerb::Move, PathVerb::Line, PathVerb::Line, PathVerb::Move, PathVerb::Line},
      {P(0, 0), P(0, 0), P(0, huge), P(0, huge), P(0, 0), P(10, 10), P(10, 10), P(13, 14)}, {},
      FillRule::Winding);
  ExpectTrimInvalid(overflowThenNormal, 0.0f, 0.5f, sentinel,
                    "overflow contour before normal contour", __FILE__, __LINE__);
  const PathGeometry hugeConicWeight =
      MakeGeometry({PathVerb::Move, PathVerb::Conic}, {P(0, 0), P(0, 0), P(5, 5), P(10, 0)}, {huge},
                   FillRule::Winding);
  ExpectTrimInvalid(hugeConicWeight, 0.0f, 0.5f, sentinel, "conic weight overflow", __FILE__,
                    __LINE__);
  {
    const PathGeometry conicWeightNine =
        MakeGeometry({PathVerb::Move, PathVerb::Conic}, {P(0, 0), P(0, 0), P(5, 5), P(10, 0)},
                     {9.0f}, FillRule::Winding);
    out = sentinel;
    result = TrimPathByLength(conicWeightNine, 0.0f, 0.5f, &out);
    CHECK_TRUE(result == TrimPathResult::Path);
    CHECK_TRUE(!out.empty());
  }

  {
    const PathGeometry lengthThree = MakeGeometry(
        {PathVerb::Move, PathVerb::Line}, {P(0, 0), P(0, 0), P(3, 0)}, {}, FillRule::Winding);
    const float firstTrim = std::nextafter(std::nextafter(0.75f, 1.0f), 1.0f);
    const float secondTrim = std::nextafter(firstTrim, 1.0f);
    CHECK_TRUE(firstTrim * 3.0f == secondTrim * 3.0f);
    out = sentinel;
    result = TrimPathByLength(lengthThree, firstTrim, secondTrim, &out);
    CHECK_TRUE(result == TrimPathResult::Path);
    const float roundedDistance = firstTrim * 3.0f;
    CheckGeometry(
        out,
        MakeGeometry({PathVerb::Move, PathVerb::Line},
                     {P(roundedDistance, 0), P(roundedDistance, 0), P(roundedDistance, 0)}, {},
                     FillRule::Winding),
        1e-4f, "equal rounded distances keep zero line", __FILE__, __LINE__);
  }
  ExpectTrimInvalid(rect, nan, 0.25f, sentinel, "nan start", __FILE__, __LINE__);
  ExpectTrimInvalid(rect, 0.0f, nan, sentinel, "nan end", __FILE__, __LINE__);
  ExpectTrimInvalid(rect, inf, 0.25f, sentinel, "inf start", __FILE__, __LINE__);
  ExpectTrimInvalid(rect, 0.0f, -inf, sentinel, "-inf end", __FILE__, __LINE__);
  ExpectTrimInvalid(rect, -3.0e38f, 3.0e38f, sentinel, "range overflow", __FILE__, __LINE__);
  CHECK_TRUE(TrimPathByLength(rect, 0.0f, 0.25f, nullptr) == TrimPathResult::Invalid);

  CheckGeometry(rect, rectCopy, 0.0f, "rect input unchanged", __FILE__, __LINE__);
  CheckGeometry(evenOddRect, evenOddRectCopy, 0.0f, "even odd rect unchanged", __FILE__, __LINE__);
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

}  // namespace

int RunTests() {
  TestPathGeometryBasics();
  TestNormalizeRRectRadii();
  TestBuildRectangleOutline();
  TestMeasureTrimLength();
  TestClassifyTrimRange();
  TestTrimPathByLength();
  TestPlanContinuousTrim();
  if (gFailureCount != 0) {
    std::fprintf(stderr, "tgfxPathTests: %d of %d checks failed\n", gFailureCount, gCheckCount);
    return 1;
  }
  std::printf("tgfxPathTests: %d checks passed\n", gCheckCount);
  return 0;
}

}  // namespace tgfxPath

int main() {
  return tgfxPath::RunTests();
}
