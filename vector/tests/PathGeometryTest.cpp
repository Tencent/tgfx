#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <type_traits>
#include <vector>
#include "vector/Matrix.h"
#include "vector/PathAlgorithms.h"
#include "vector/PolystarGeometry.h"
#include "vector/RepeaterGeometry.h"
#include "vector/TextPathGeometry.h"
#include "vector/VectorContext.h"
#include "vector/VectorScope.h"

namespace tgfx::evaluation {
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

void ExpectEllipseOutlineFailure(float centerX, float centerY, float width, float height,
                                 bool reversed, const char* label, const char* file, int line) {
  const PathGeometry sentinel = MakeSentinelGeometry();
  PathGeometry out = sentinel;
  const bool ok = BuildEllipseOutline(centerX, centerY, width, height, reversed, &out);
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

void TestResolveEllipseExtent() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const float minExtent = 5e-3f;

  EllipseExtent extent = {9.0f, 8.0f};
  CHECK_TRUE(!ResolveEllipseExtent(80.0f, 40.0f, nullptr));
  EllipseExtent failed = {9.0f, 8.0f};
  CHECK_TRUE(!ResolveEllipseExtent(nan, 40.0f, &failed));
  CHECK_FLOAT(failed.width, 9.0f);
  CHECK_FLOAT(failed.height, 8.0f);
  CHECK_TRUE(!ResolveEllipseExtent(80.0f, inf, &failed));
  CHECK_FLOAT(failed.width, 9.0f);
  CHECK_FLOAT(failed.height, 8.0f);
  CHECK_TRUE(!ResolveEllipseExtent(-inf, 40.0f, &failed));
  CHECK_FLOAT(failed.width, 9.0f);
  CHECK_FLOAT(failed.height, 8.0f);

  CHECK_TRUE(ResolveEllipseExtent(0.0f, 0.0f, &extent));
  CHECK_FLOAT(extent.width, minExtent);
  CHECK_FLOAT(extent.height, minExtent);
  CHECK_TRUE(ResolveEllipseExtent(80.0f, 40.0f, &extent));
  CHECK_FLOAT(extent.width, 80.0f);
  CHECK_FLOAT(extent.height, 40.0f);
  CHECK_TRUE(ResolveEllipseExtent(0.001f, 40.0f, &extent));
  CHECK_FLOAT(extent.width, minExtent);
  CHECK_FLOAT(extent.height, 40.0f);
  CHECK_TRUE(ResolveEllipseExtent(80.0f, -3.0f, &extent));
  CHECK_FLOAT(extent.width, 80.0f);
  CHECK_FLOAT(extent.height, minExtent);
}

void TestBuildEllipseOutline() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const float conicWeight = 0.707106781f;
  const std::vector<float> fourWeights = {conicWeight, conicWeight, conicWeight, conicWeight};
  const std::vector<PathVerb> ellipseVerbs = {PathVerb::Move,  PathVerb::Conic, PathVerb::Conic,
                                              PathVerb::Conic, PathVerb::Conic, PathVerb::Close};

  const PathGeometry expectedClockwise = MakeGeometry(
      ellipseVerbs,
      {P(100, 60), P(100, 60), P(140, 60), P(140, 100), P(140, 100), P(140, 140), P(100, 140),
       P(100, 140), P(60, 140), P(60, 100), P(60, 100), P(60, 60), P(100, 60)},
      fourWeights, FillRule::Winding);
  PathGeometry clockwise;
  CHECK_TRUE(BuildEllipseOutline(100.0f, 100.0f, 80.0f, 80.0f, false, &clockwise));
  CheckGeometry(clockwise, expectedClockwise, 0.0f, "clockwise ellipse", __FILE__, __LINE__);

  const PathGeometry expectedReversed = MakeGeometry(
      ellipseVerbs,
      {P(100, 60), P(100, 60), P(60, 60), P(60, 100), P(60, 100), P(60, 140), P(100, 140),
       P(100, 140), P(140, 140), P(140, 100), P(140, 100), P(140, 60), P(100, 60)},
      fourWeights, FillRule::Winding);
  PathGeometry reversed;
  CHECK_TRUE(BuildEllipseOutline(100.0f, 100.0f, 80.0f, 80.0f, true, &reversed));
  CheckGeometry(reversed, expectedReversed, 0.0f, "reversed ellipse", __FILE__, __LINE__);

  const float half = 5e-3f * 0.5f;
  const PathGeometry expectedDegenerate = MakeGeometry(
      ellipseVerbs,
      {P(0, -half), P(0, -half), P(half, -half), P(half, 0), P(half, 0), P(half, half), P(0, half),
       P(0, half), P(-half, half), P(-half, 0), P(-half, 0), P(-half, -half), P(0, -half)},
      fourWeights, FillRule::Winding);
  PathGeometry zeroAxes;
  CHECK_TRUE(BuildEllipseOutline(0.0f, 0.0f, 0.0f, 0.0f, false, &zeroAxes));
  CheckGeometry(zeroAxes, expectedDegenerate, 1e-7f, "zero axes ellipse", __FILE__, __LINE__);
  const PathGeometry expectedDegenerateReversed = MakeGeometry(
      ellipseVerbs,
      {P(0, -half), P(0, -half), P(-half, -half), P(-half, 0), P(-half, 0), P(-half, half),
       P(0, half), P(0, half), P(half, half), P(half, 0), P(half, 0), P(half, -half), P(0, -half)},
      fourWeights, FillRule::Winding);
  PathGeometry negativeAxes;
  CHECK_TRUE(BuildEllipseOutline(0.0f, 0.0f, -10.0f, 0.0f, true, &negativeAxes));
  CheckGeometry(negativeAxes, expectedDegenerateReversed, 1e-7f, "reversed negative axes ellipse",
                __FILE__, __LINE__);

  float clockwiseLength = -1.0f;
  float reversedLength = -1.0f;
  float degenerateLength = -1.0f;
  float degenerateReversedLength = -1.0f;
  CHECK_TRUE(MeasureTrimLength(clockwise, &clockwiseLength));
  CHECK_TRUE(MeasureTrimLength(reversed, &reversedLength));
  CHECK_TRUE(MeasureTrimLength(zeroAxes, &degenerateLength));
  CHECK_TRUE(MeasureTrimLength(negativeAxes, &degenerateReversedLength));
  CHECK_TRUE(std::isfinite(clockwiseLength) && clockwiseLength > 200.0f &&
             clockwiseLength < 300.0f);
  CHECK_TRUE(std::fabs(reversedLength - clockwiseLength) <= clockwiseLength * 1e-4f + 1e-5f);
  CHECK_TRUE(std::isfinite(degenerateLength) && degenerateLength > 0.0f &&
             degenerateLength < 0.05f);
  CHECK_TRUE(std::fabs(degenerateReversedLength - degenerateLength) <=
             degenerateLength * 1e-4f + 1e-9f);

  ExpectEllipseOutlineFailure(nan, 100.0f, 80.0f, 80.0f, false, "nan ellipse center x", __FILE__,
                              __LINE__);
  ExpectEllipseOutlineFailure(100.0f, inf, 80.0f, 80.0f, false, "inf ellipse center y", __FILE__,
                              __LINE__);
  ExpectEllipseOutlineFailure(100.0f, 100.0f, nan, 80.0f, false, "nan ellipse width", __FILE__,
                              __LINE__);
  ExpectEllipseOutlineFailure(100.0f, 100.0f, 80.0f, inf, false, "inf ellipse height", __FILE__,
                              __LINE__);
  ExpectEllipseOutlineFailure(1.0e20f, 0.0f, 80.0f, 80.0f, false, "collapsed ellipse bounds",
                              __FILE__, __LINE__);
  ExpectEllipseOutlineFailure(3.0e38f, 0.0f, 3.0e38f, 80.0f, false, "overflow ellipse bounds",
                              __FILE__, __LINE__);
  CHECK_TRUE(!BuildEllipseOutline(100.0f, 100.0f, 80.0f, 80.0f, false, nullptr));
}

void CheckDashIntervals(const std::vector<float>& actual, const std::vector<float>& expected,
                        const char* label, const char* file, int line) {
  ++gCheckCount;
  if (actual == expected) {
    return;
  }
  char message[256];
  std::snprintf(message, sizeof(message), "%s: dash interval count expected %zu, got %zu", label,
                expected.size(), actual.size());
  ReportFailure(file, line, message);
}

void ExpectDashInvalid(const std::vector<float>& dashes, float strokeWidth, bool squareCap,
                       bool adaptive, const char* label, const char* file, int line) {
  DashPattern out = {};
  out.intervals = {7.0f, 8.0f};
  out.mode = DashMode::Adaptive;
  const auto result = ResolveDashPattern(dashes, strokeWidth, squareCap, adaptive, &out);
  ++gCheckCount;
  if (result != DashPatternResult::Invalid || out.intervals != std::vector<float>({7.0f, 8.0f}) ||
      out.mode != DashMode::Adaptive) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: expected Invalid with unchanged output", label);
    ReportFailure(file, line, message);
  }
}

void TestResolveDashPattern() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  DashPattern pattern = {};
  pattern.intervals = {9.0f};
  pattern.mode = DashMode::Adaptive;
  CHECK_TRUE(ResolveDashPattern({}, 2.0f, true, true, &pattern) == DashPatternResult::NoDash);
  CHECK_TRUE(pattern.intervals.empty());
  CHECK_TRUE(pattern.mode == DashMode::None);
  CHECK_TRUE(ResolveDashPattern({5.0f}, 2.0f, false, false, nullptr) == DashPatternResult::Invalid);

  CHECK_TRUE(ResolveDashPattern({5.0f}, 2.0f, false, false, &pattern) ==
             DashPatternResult::Pattern);
  CheckDashIntervals(pattern.intervals, {5.0f, 5.0f}, "single odd dash", __FILE__, __LINE__);
  CHECK_TRUE(pattern.mode == DashMode::Fixed);
  CHECK_TRUE(ResolveDashPattern({4.0f, 1.0f, 5.0f}, 2.0f, false, true, &pattern) ==
             DashPatternResult::Pattern);
  CheckDashIntervals(pattern.intervals, {4.0f, 1.0f, 5.0f, 4.0f, 1.0f, 5.0f}, "odd dash triple",
                     __FILE__, __LINE__);
  CHECK_TRUE(pattern.mode == DashMode::Adaptive);

  CHECK_TRUE(ResolveDashPattern({4.0f, 1.0f, 4.0f, 5.0f}, 2.0f, true, false, &pattern) ==
             DashPatternResult::Pattern);
  CheckDashIntervals(pattern.intervals, {9.0f, 5.0f}, "square merge 4,1,4,5", __FILE__, __LINE__);
  CHECK_TRUE(pattern.mode == DashMode::Fixed);
  CHECK_TRUE(ResolveDashPattern({4.0f, 3.0f, 4.0f, 5.0f}, 2.0f, true, true, &pattern) ==
             DashPatternResult::Pattern);
  CheckDashIntervals(pattern.intervals, {4.0f, 3.0f, 4.0f, 5.0f}, "square keeps long gaps",
                     __FILE__, __LINE__);
  CHECK_TRUE(pattern.mode == DashMode::Adaptive);
  CHECK_TRUE(ResolveDashPattern({4.0f, 5.0f, 4.0f, 1.0f}, 2.0f, true, false, &pattern) ==
             DashPatternResult::Pattern);
  CheckDashIntervals(pattern.intervals, {4.0f, 5.0f, 4.0f, 1.0f}, "square tail merge fixed",
                     __FILE__, __LINE__);
  CHECK_TRUE(pattern.mode == DashMode::Fixed);
  CHECK_TRUE(ResolveDashPattern({4.0f, 5.0f, 4.0f, 1.0f}, 2.0f, true, true, &pattern) ==
             DashPatternResult::Pattern);
  CheckDashIntervals(pattern.intervals, {4.0f, 5.0f, 4.0f, 1.0f}, "square tail merge adaptive",
                     __FILE__, __LINE__);
  CHECK_TRUE(pattern.mode == DashMode::Adaptive);
  CHECK_TRUE(ResolveDashPattern({4.0f, 5.0f, 4.0f, 2.0f}, 2.0f, true, false, &pattern) ==
             DashPatternResult::Pattern);
  CheckDashIntervals(pattern.intervals, {4.0f, 5.0f, 4.0f, 2.0f}, "square tail merge equal gap",
                     __FILE__, __LINE__);
  CHECK_TRUE(ResolveDashPattern({4.0f, 1.0f, 4.0f, 2.0f}, 2.0f, true, false, &pattern) ==
             DashPatternResult::NoCutout);
  CHECK_TRUE(pattern.intervals.empty());
  CHECK_TRUE(pattern.mode == DashMode::None);
  CHECK_TRUE(ResolveDashPattern({10.0f, 1.0f}, 2.0f, true, false, &pattern) ==
             DashPatternResult::NoCutout);
  CHECK_TRUE(pattern.intervals.empty());
  CHECK_TRUE(pattern.mode == DashMode::None);
  CHECK_TRUE(ResolveDashPattern({10.0f, 2.0f}, 2.0f, true, true, &pattern) ==
             DashPatternResult::NoCutout);
  CHECK_TRUE(pattern.intervals.empty());
  CHECK_TRUE(pattern.mode == DashMode::None);

  ExpectDashInvalid({-1.0f, 2.0f}, 2.0f, false, false, "negative dash", __FILE__, __LINE__);
  ExpectDashInvalid({nan, 2.0f}, 2.0f, false, false, "nan dash", __FILE__, __LINE__);
  ExpectDashInvalid({inf, 2.0f}, 2.0f, false, false, "inf dash", __FILE__, __LINE__);
  ExpectDashInvalid({1.0f, 2.0f}, nan, false, false, "nan width", __FILE__, __LINE__);
  ExpectDashInvalid({1.0f, 2.0f}, inf, false, false, "inf width", __FILE__, __LINE__);
  ExpectDashInvalid({0.0f, 0.0f}, 2.0f, false, false, "zero total", __FILE__, __LINE__);
  ExpectDashInvalid({std::numeric_limits<float>::max(), std::numeric_limits<float>::max()}, 2.0f,
                    false, false, "overflow total", __FILE__, __LINE__);
  ExpectDashInvalid(
      {std::numeric_limits<float>::max(), 0.0f, std::numeric_limits<float>::max(), 0.0f}, 2.0f,
      true, true, "overflow accumulation", __FILE__, __LINE__);
  ExpectDashInvalid({std::numeric_limits<float>::max()}, 2.0f, false, true,
                    "odd expansion overflow", __FILE__, __LINE__);
  ExpectDashInvalid({1.0f, std::numeric_limits<float>::max(), 1.0f}, 2.0f, false, false,
                    "odd derived overflow", __FILE__, __LINE__);
  ExpectDashInvalid({1.0f, std::numeric_limits<float>::max(), 1.0f}, 2.0f, true, true,
                    "square odd derived overflow", __FILE__, __LINE__);
}

void TestPlanStrokeAlignment() {
  StrokeAlignmentPlan plan = {};
  plan.widthScale = 7.0f;
  plan.coverage = StrokeCoverageOp::DifferenceOriginal;
  plan.clipMode = StrokeClipMode::ClipInverseOriginal;
  CHECK_TRUE(!PlanStrokeAlignment(2.0f, StrokeAlignMode::Center, nullptr));
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK_TRUE(!PlanStrokeAlignment(nan, StrokeAlignMode::Center, &plan));
  CHECK_FLOAT(plan.widthScale, 7.0f);
  CHECK_TRUE(plan.coverage == StrokeCoverageOp::DifferenceOriginal);
  CHECK_TRUE(plan.clipMode == StrokeClipMode::ClipInverseOriginal);
  CHECK_TRUE(!PlanStrokeAlignment(inf, StrokeAlignMode::Inside, &plan));
  CHECK_TRUE(!PlanStrokeAlignment(-inf, StrokeAlignMode::Outside, &plan));
  CHECK_FLOAT(plan.widthScale, 7.0f);

  CHECK_TRUE(PlanStrokeAlignment(0.0f, StrokeAlignMode::Inside, &plan));
  CHECK_FLOAT(plan.widthScale, 0.0f);
  CHECK_TRUE(plan.coverage == StrokeCoverageOp::None);
  CHECK_TRUE(plan.clipMode == StrokeClipMode::None);
  CHECK_TRUE(PlanStrokeAlignment(-2.0f, StrokeAlignMode::Outside, &plan));
  CHECK_FLOAT(plan.widthScale, 0.0f);
  CHECK_TRUE(plan.coverage == StrokeCoverageOp::None);
  CHECK_TRUE(plan.clipMode == StrokeClipMode::None);

  CHECK_TRUE(PlanStrokeAlignment(2.0f, StrokeAlignMode::Center, &plan));
  CHECK_FLOAT(plan.widthScale, 1.0f);
  CHECK_TRUE(plan.coverage == StrokeCoverageOp::None);
  CHECK_TRUE(plan.clipMode == StrokeClipMode::None);
  CHECK_TRUE(PlanStrokeAlignment(2.0f, StrokeAlignMode::Inside, &plan));
  CHECK_FLOAT(plan.widthScale, 2.0f);
  CHECK_TRUE(plan.coverage == StrokeCoverageOp::IntersectOriginal);
  CHECK_TRUE(plan.clipMode == StrokeClipMode::ClipOriginal);
  CHECK_TRUE(PlanStrokeAlignment(2.0f, StrokeAlignMode::Outside, &plan));
  CHECK_FLOAT(plan.widthScale, 2.0f);
  CHECK_TRUE(plan.coverage == StrokeCoverageOp::DifferenceOriginal);
  CHECK_TRUE(plan.clipMode == StrokeClipMode::ClipInverseOriginal);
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

void CheckPathPointNear(const PathPoint& actual, const PathPoint& expected, float tolerance,
                        const char* label, const char* file, int line) {
  ++gCheckCount;
  const bool xOk = std::fabs(actual.x - expected.x) <= tolerance;
  const bool yOk = std::fabs(actual.y - expected.y) <= tolerance;
  if (!xOk || !yOk) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: point expected (%.9g, %.9g), got (%.9g, %.9g)",
                  label, static_cast<double>(expected.x), static_cast<double>(expected.y),
                  static_cast<double>(actual.x), static_cast<double>(actual.y));
    ReportFailure(file, line, message);
  }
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

float DistanceFromPoint(const PathPoint& point, const PathPoint& center) {
  return std::hypot(point.x - center.x, point.y - center.y);
}

float NormalizedAngleDelta(const PathPoint& from, const PathPoint& to, const PathPoint& center) {
  const float pi = 3.14159265358979323846f;
  float delta = std::atan2(to.y - center.y, to.x - center.x) -
                std::atan2(from.y - center.y, from.x - center.x);
  while (delta <= -pi) {
    delta += 2.0f * pi;
  }
  while (delta > pi) {
    delta -= 2.0f * pi;
  }
  return delta;
}

struct PolystarCommandRecord {
  enum class Kind { Move, Line, Cubic, Close };
  Kind kind = Kind::Close;
  PathPoint p0 = {};
  PathPoint p1 = {};
  PathPoint p2 = {};
};

class RecordingPolystarWriter : public PolystarPathWriter {
 public:
  std::vector<PolystarCommandRecord> commands;

  void moveTo(float x, float y) override {
    PolystarCommandRecord record;
    record.kind = PolystarCommandRecord::Kind::Move;
    record.p0 = P(x, y);
    commands.push_back(record);
  }

  void lineTo(float x, float y) override {
    PolystarCommandRecord record;
    record.kind = PolystarCommandRecord::Kind::Line;
    record.p0 = P(x, y);
    commands.push_back(record);
  }

  void cubicTo(float controlX1, float controlY1, float controlX2, float controlY2, float x,
               float y) override {
    PolystarCommandRecord record;
    record.kind = PolystarCommandRecord::Kind::Cubic;
    record.p0 = P(controlX1, controlY1);
    record.p1 = P(controlX2, controlY2);
    record.p2 = P(x, y);
    commands.push_back(record);
  }

  void close() override {
    PolystarCommandRecord record;
    record.kind = PolystarCommandRecord::Kind::Close;
    commands.push_back(record);
  }
};

int CountPolystarCommands(const RecordingPolystarWriter& writer, PolystarCommandRecord::Kind kind) {
  int count = 0;
  for (size_t i = 0; i < writer.commands.size(); ++i) {
    if (writer.commands[i].kind == kind) {
      ++count;
    }
  }
  return count;
}

void CheckPolystarCommandCounts(const RecordingPolystarWriter& writer, int expectedMove,
                                int expectedLine, int expectedCubic, int expectedClose,
                                const char* label, const char* file, int line) {
  const int moveCount = CountPolystarCommands(writer, PolystarCommandRecord::Kind::Move);
  const int lineCount = CountPolystarCommands(writer, PolystarCommandRecord::Kind::Line);
  const int cubicCount = CountPolystarCommands(writer, PolystarCommandRecord::Kind::Cubic);
  const int closeCount = CountPolystarCommands(writer, PolystarCommandRecord::Kind::Close);
  ++gCheckCount;
  if (moveCount != expectedMove || lineCount != expectedLine || cubicCount != expectedCubic ||
      closeCount != expectedClose) {
    char message[256];
    std::snprintf(message, sizeof(message),
                  "%s: commands move/line/cubic/close expected %d/%d/%d/%d, got %d/%d/%d/%d", label,
                  expectedMove, expectedLine, expectedCubic, expectedClose, moveCount, lineCount,
                  cubicCount, closeCount);
    ReportFailure(file, line, message);
  }
}

void ExpectPolystarFailure(const PolystarGeometry& geometry, const char* label, const char* file,
                           int line) {
  RecordingPolystarWriter writer;
  const bool ok = BuildPolystarOutline(geometry, &writer);
  ++gCheckCount;
  if (ok || !writer.commands.empty()) {
    char message[256];
    std::snprintf(message, sizeof(message),
                  "%s: expected false with no commands, returned %s with %zu commands", label,
                  ok ? "true" : "false", writer.commands.size());
    ReportFailure(file, line, message);
  }
}

void ExpectPolystarEmptySuccess(const PolystarGeometry& geometry, const char* label,
                                const char* file, int line) {
  RecordingPolystarWriter writer;
  const bool ok = BuildPolystarOutline(geometry, &writer);
  ++gCheckCount;
  if (!ok || !writer.commands.empty()) {
    char message[256];
    std::snprintf(message, sizeof(message),
                  "%s: expected true with no commands, returned %s with %zu commands", label,
                  ok ? "true" : "false", writer.commands.size());
    ReportFailure(file, line, message);
  }
}

void TestPolystarFractionalReversedStar() {
  const float pi = 3.14159265358979323846f;
  PolystarGeometry geometry;
  geometry.polygon = false;
  geometry.pointCount = 5.5f;
  geometry.rotation = 0.0f;
  geometry.outerRadius = 100.0f;
  geometry.outerRoundness = 0.0f;
  geometry.innerRadius = 50.0f;
  geometry.innerRoundness = 0.0f;
  geometry.reversed = true;
  geometry.center = P(10.0f, 20.0f);
  geometry.scale = 1.0f;
  geometry.forceCurves = false;

  RecordingPolystarWriter writer;
  CHECK_TRUE(BuildPolystarOutline(geometry, &writer));
  CheckPolystarCommandCounts(writer, 1, 12, 0, 1, "5.5 reversed star", __FILE__, __LINE__);
  if (!CHECK_TRUE(writer.commands.size() == 14)) {
    return;
  }
  CHECK_TRUE(writer.commands[0].kind == PolystarCommandRecord::Kind::Move);
  CHECK_TRUE(writer.commands[13].kind == PolystarCommandRecord::Kind::Close);
  std::vector<PathPoint> vertices;
  vertices.push_back(writer.commands[0].p0);
  for (size_t i = 1; i <= 12; ++i) {
    CHECK_TRUE(writer.commands[i].kind == PolystarCommandRecord::Kind::Line);
    vertices.push_back(writer.commands[i].p0);
  }
  const float expectedRadii[13] = {100.0f, 50.0f,  100.0f, 50.0f, 100.0f, 50.0f, 100.0f,
                                   50.0f,  100.0f, 50.0f,  75.0f, 50.0f,  100.0f};
  for (size_t i = 0; i < 13; ++i) {
    CheckFloatNear(DistanceFromPoint(vertices[i], geometry.center), expectedRadii[i], 1e-3f,
                   "5.5 reversed star radius", __FILE__, __LINE__);
  }
  CheckPathPointNear(vertices[12], vertices[0], 1e-4f, "5.5 reversed star close", __FILE__,
                     __LINE__);
  const float angleStep = pi / 5.5f;
  for (size_t i = 0; i < 12; ++i) {
    float expectedDelta = -angleStep;
    if (i == 9 || i == 10) {
      expectedDelta = -angleStep * 0.5f;
    }
    CheckFloatNear(NormalizedAngleDelta(vertices[i], vertices[i + 1], geometry.center),
                   expectedDelta, 1e-3f, "5.5 reversed star angle delta", __FILE__, __LINE__);
  }
}

void TestPolystarForceCurves() {
  PolystarGeometry polygon;
  polygon.polygon = true;
  polygon.pointCount = 4.0f;
  polygon.rotation = 0.0f;
  polygon.outerRadius = 10.0f;
  polygon.outerRoundness = 0.0f;
  polygon.forceCurves = true;

  RecordingPolystarWriter polygonWriter;
  CHECK_TRUE(BuildPolystarOutline(polygon, &polygonWriter));
  CheckPolystarCommandCounts(polygonWriter, 1, 0, 4, 1, "zero roundness polygon force curves",
                             __FILE__, __LINE__);
  if (CHECK_TRUE(polygonWriter.commands.size() == 6)) {
    CHECK_TRUE(polygonWriter.commands[0].kind == PolystarCommandRecord::Kind::Move);
    CHECK_TRUE(polygonWriter.commands[5].kind == PolystarCommandRecord::Kind::Close);
    PathPoint previous = polygonWriter.commands[0].p0;
    for (size_t i = 1; i <= 4; ++i) {
      const PolystarCommandRecord& command = polygonWriter.commands[i];
      CHECK_TRUE(command.kind == PolystarCommandRecord::Kind::Cubic);
      CheckPathPointNear(command.p0, previous, 1e-5f, "polygon force curve control1", __FILE__,
                         __LINE__);
      CheckPathPointNear(command.p1, command.p2, 1e-5f, "polygon force curve control2", __FILE__,
                         __LINE__);
      previous = command.p2;
    }
    CheckPathPointNear(polygonWriter.commands[4].p2, polygonWriter.commands[0].p0, 1e-5f,
                       "polygon force curve close point", __FILE__, __LINE__);
  }

  PolystarGeometry star;
  star.pointCount = 5.0f;
  star.outerRadius = 10.0f;
  star.innerRadius = 4.0f;
  star.outerRoundness = 0.0f;
  star.innerRoundness = 0.0f;
  star.reversed = true;
  star.forceCurves = true;

  RecordingPolystarWriter starWriter;
  CHECK_TRUE(BuildPolystarOutline(star, &starWriter));
  CheckPolystarCommandCounts(starWriter, 1, 0, 10, 1, "zero roundness star force curves", __FILE__,
                             __LINE__);
  if (CHECK_TRUE(starWriter.commands.size() == 12)) {
    CHECK_TRUE(starWriter.commands[0].kind == PolystarCommandRecord::Kind::Move);
    CHECK_TRUE(starWriter.commands[11].kind == PolystarCommandRecord::Kind::Close);
    PathPoint previous = starWriter.commands[0].p0;
    for (size_t i = 1; i <= 10; ++i) {
      const PolystarCommandRecord& command = starWriter.commands[i];
      CHECK_TRUE(command.kind == PolystarCommandRecord::Kind::Cubic);
      CheckPathPointNear(command.p0, previous, 1e-5f, "star force curve control1", __FILE__,
                         __LINE__);
      CheckPathPointNear(command.p1, command.p2, 1e-5f, "star force curve control2", __FILE__,
                         __LINE__);
      previous = command.p2;
    }
    CheckPathPointNear(starWriter.commands[10].p2, starWriter.commands[0].p0, 1e-5f,
                       "star force curve close point", __FILE__, __LINE__);
  }

  star.forceCurves = false;
  RecordingPolystarWriter lineWriter;
  CHECK_TRUE(BuildPolystarOutline(star, &lineWriter));
  CheckPolystarCommandCounts(lineWriter, 1, 10, 0, 1, "star without force curves", __FILE__,
                             __LINE__);
}

void TestPolystarDegenerate() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();

  CHECK_FLOAT_NEAR(ResolvePolystarRadius(2.0f, 3.0f), 6.0f, 1e-6f);
  CHECK_FLOAT_NEAR(ResolvePolystarRadius(0.0f, 1.0f), 5e-3f, 1e-7f);
  CHECK_FLOAT_NEAR(ResolvePolystarRadius(4.0f, -2.0f), 5e-3f, 1e-7f);

  PolystarGeometry baseStar;
  baseStar.pointCount = 5.0f;
  baseStar.outerRadius = 10.0f;
  baseStar.innerRadius = 5.0f;

  PolystarGeometry zeroStar = baseStar;
  zeroStar.pointCount = 0.0f;
  ExpectPolystarEmptySuccess(zeroStar, "zero point star", __FILE__, __LINE__);
  PolystarGeometry negativeStar = baseStar;
  negativeStar.pointCount = -2.0f;
  ExpectPolystarEmptySuccess(negativeStar, "negative point star", __FILE__, __LINE__);
  PolystarGeometry zeroPolygon = baseStar;
  zeroPolygon.polygon = true;
  zeroPolygon.pointCount = 0.0f;
  ExpectPolystarEmptySuccess(zeroPolygon, "zero point polygon", __FILE__, __LINE__);
  PolystarGeometry negativePolygon = baseStar;
  negativePolygon.polygon = true;
  negativePolygon.pointCount = -3.0f;
  ExpectPolystarEmptySuccess(negativePolygon, "negative point polygon", __FILE__, __LINE__);
  PolystarGeometry belowThree = baseStar;
  belowThree.polygon = true;
  belowThree.pointCount = 2.999f;
  ExpectPolystarEmptySuccess(belowThree, "polygon below three", __FILE__, __LINE__);

  PolystarGeometry floorPolygon = baseStar;
  floorPolygon.polygon = true;
  floorPolygon.pointCount = 3.9f;
  RecordingPolystarWriter floorWriter;
  CHECK_TRUE(BuildPolystarOutline(floorPolygon, &floorWriter));
  CheckPolystarCommandCounts(floorWriter, 1, 3, 0, 1, "polygon floor count", __FILE__, __LINE__);

  PolystarGeometry minExtent = baseStar;
  minExtent.polygon = true;
  minExtent.pointCount = 3.0f;
  minExtent.outerRadius = 0.0f;
  minExtent.center = P(7.0f, 8.0f);
  RecordingPolystarWriter minExtentWriter;
  CHECK_TRUE(BuildPolystarOutline(minExtent, &minExtentWriter));
  CheckPolystarCommandCounts(minExtentWriter, 1, 3, 0, 1, "min extent polygon", __FILE__, __LINE__);
  if (!minExtentWriter.commands.empty()) {
    CheckFloatNear(DistanceFromPoint(minExtentWriter.commands[0].p0, minExtent.center), 5e-3f,
                   1e-6f, "min extent radius", __FILE__, __LINE__);
  }

  CHECK_TRUE(!BuildPolystarOutline(baseStar, nullptr));
  {
    PolystarGeometry geometry = baseStar;
    geometry.pointCount = nan;
    ExpectPolystarFailure(geometry, "nan point count", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.rotation = inf;
    ExpectPolystarFailure(geometry, "inf rotation", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.outerRadius = nan;
    ExpectPolystarFailure(geometry, "nan outer radius", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.innerRadius = inf;
    ExpectPolystarFailure(geometry, "inf inner radius", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.outerRoundness = nan;
    ExpectPolystarFailure(geometry, "nan outer roundness", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.innerRoundness = inf;
    ExpectPolystarFailure(geometry, "inf inner roundness", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.center = P(nan, 20.0f);
    ExpectPolystarFailure(geometry, "nan center x", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.center = P(10.0f, inf);
    ExpectPolystarFailure(geometry, "inf center y", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.scale = inf;
    ExpectPolystarFailure(geometry, "inf scale", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.outerRadius = 3.0e38f;
    geometry.scale = 10.0f;
    ExpectPolystarFailure(geometry, "outer radius overflow", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.innerRadius = 3.0e38f;
    geometry.scale = 10.0f;
    ExpectPolystarFailure(geometry, "inner radius overflow", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.pointCount = 2.0e9f;
    ExpectPolystarFailure(geometry, "star point count too large", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.polygon = true;
    geometry.pointCount = 3.0e9f;
    ExpectPolystarFailure(geometry, "polygon point count too large", __FILE__, __LINE__);
  }
  {
    PolystarGeometry geometry = baseStar;
    geometry.rotation = 90.0f;
    geometry.outerRadius = 2.0e38f;
    geometry.innerRadius = 1.0f;
    geometry.center = P(2.0e38f, 0.0f);
    ExpectPolystarFailure(geometry, "derived coordinate overflow", __FILE__, __LINE__);
  }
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

struct LinearTextPathContext {
  float startX = 0.0f;
  float startY = 0.0f;
  float directionX = 1.0f;
  float directionY = 0.0f;
};

bool SampleLinearTextPath(void* context, float distance, TextPathPoint* position,
                          TextPathPoint* tangent) {
  const auto* path = static_cast<const LinearTextPathContext*>(context);
  if (path == nullptr || position == nullptr || tangent == nullptr) {
    return false;
  }
  position->x = path->startX + path->directionX * distance;
  position->y = path->startY + path->directionY * distance;
  tangent->x = path->directionX;
  tangent->y = path->directionY;
  return true;
}

TextPathMeasure MakeLinearTextPathMeasure(LinearTextPathContext* context, float length,
                                          bool closed) {
  TextPathMeasure measure;
  measure.length = length;
  measure.closed = closed;
  measure.context = context;
  measure.getPosTan = &SampleLinearTextPath;
  return measure;
}

TextPathPoint MakeTextPathPoint(float x, float y) {
  TextPathPoint point;
  point.x = x;
  point.y = y;
  return point;
}

TextPathMatrix MakeTextPathMatrix(float scaleX, float skewX, float translateX, float skewY,
                                  float scaleY, float translateY) {
  TextPathMatrix matrix;
  matrix.scaleX = scaleX;
  matrix.skewX = skewX;
  matrix.translateX = translateX;
  matrix.skewY = skewY;
  matrix.scaleY = scaleY;
  matrix.translateY = translateY;
  return matrix;
}

TextPathMatrix MakeIdentityTextPathMatrix() {
  return MakeTextPathMatrix(1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
}

TextPathGlyph MakeTextPathGlyph(const TextPathMatrix& matrix, const TextPathMatrix& parentMatrix,
                                const TextPathMatrix& inverseParentMatrix,
                                const TextPathPoint& anchor, float advance) {
  TextPathGlyph glyph;
  glyph.matrix = matrix;
  glyph.parentMatrix = parentMatrix;
  glyph.inverseParentMatrix = inverseParentMatrix;
  glyph.anchor = anchor;
  glyph.advance = advance;
  return glyph;
}

void CheckTextPathMatrix(const TextPathMatrix& actual, const TextPathMatrix& expected,
                         float tolerance, const char* label, const char* file, int line) {
  ++gCheckCount;
  const bool ok = std::fabs(actual.scaleX - expected.scaleX) <= tolerance &&
                  std::fabs(actual.skewX - expected.skewX) <= tolerance &&
                  std::fabs(actual.translateX - expected.translateX) <= tolerance &&
                  std::fabs(actual.skewY - expected.skewY) <= tolerance &&
                  std::fabs(actual.scaleY - expected.scaleY) <= tolerance &&
                  std::fabs(actual.translateY - expected.translateY) <= tolerance;
  if (!ok) {
    char message[512];
    std::snprintf(message, sizeof(message),
                  "%s: matrix expected (%.9g, %.9g, %.9g, %.9g, %.9g, %.9g), got (%.9g, %.9g, "
                  "%.9g, %.9g, %.9g, %.9g)",
                  label, static_cast<double>(expected.scaleX), static_cast<double>(expected.skewX),
                  static_cast<double>(expected.translateX), static_cast<double>(expected.skewY),
                  static_cast<double>(expected.scaleY), static_cast<double>(expected.translateY),
                  static_cast<double>(actual.scaleX), static_cast<double>(actual.skewX),
                  static_cast<double>(actual.translateX), static_cast<double>(actual.skewY),
                  static_cast<double>(actual.scaleY), static_cast<double>(actual.translateY));
    ReportFailure(file, line, message);
  }
}

void CheckTextPathMatrices(const TextPathMeasure& measure, const TextPathOptions& options,
                           const std::vector<TextPathGlyph>& glyphs,
                           const std::vector<TextPathMatrix>& expected, float tolerance,
                           const char* label, const char* file, int line) {
  std::vector<TextPathMatrix> out;
  out.push_back(MakeTextPathMatrix(9.0f, 8.0f, 7.0f, 6.0f, 5.0f, 4.0f));
  const bool ok = EvaluateTextPath(measure, options, glyphs, &out);
  ++gCheckCount;
  if (!ok) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: EvaluateTextPath returned false", label);
    ReportFailure(file, line, message);
    return;
  }
  if (out.size() != expected.size()) {
    char message[256];
    std::snprintf(message, sizeof(message), "%s: matrix count expected %zu, got %zu", label,
                  expected.size(), out.size());
    ReportFailure(file, line, message);
    return;
  }
  for (size_t i = 0; i < expected.size(); ++i) {
    char itemLabel[128];
    std::snprintf(itemLabel, sizeof(itemLabel), "%s[%zu]", label, i);
    CheckTextPathMatrix(out[i], expected[i], tolerance, itemLabel, file, line);
  }
}

void ExpectTextPathMeasureRejected(const TextPathMeasure& measure, const TextPathOptions& options,
                                   const std::vector<TextPathGlyph>& glyphs, const char* label,
                                   const char* file, int line) {
  std::vector<TextPathMatrix> out;
  out.push_back(MakeTextPathMatrix(9.0f, 8.0f, 7.0f, 6.0f, 5.0f, 4.0f));
  const bool ok = EvaluateTextPath(measure, options, glyphs, &out);
  ++gCheckCount;
  if (ok || !out.empty()) {
    char message[256];
    std::snprintf(message, sizeof(message),
                  "%s: expected false with cleared output, returned %s with %zu matrices", label,
                  ok ? "true" : "false", out.size());
    ReportFailure(file, line, message);
  }
}

void TestTextPathForceAlignment() {
  LinearTextPathContext context;
  const TextPathMeasure measure = MakeLinearTextPathMeasure(&context, 100.0f, false);
  TextPathOptions options;
  options.forceAlignment = true;
  options.firstMargin = 10.0f;
  options.lastMargin = 10.0f;

  const TextPathMatrix identity = MakeIdentityTextPathMatrix();
  std::vector<TextPathGlyph> glyphs;
  glyphs.push_back(
      MakeTextPathGlyph(identity, identity, identity, MakeTextPathPoint(0.0f, 0.0f), 10.0f));
  glyphs.push_back(
      MakeTextPathGlyph(identity, identity, identity, MakeTextPathPoint(0.0f, 0.0f), 20.0f));
  glyphs.push_back(
      MakeTextPathGlyph(identity, identity, identity, MakeTextPathPoint(0.0f, 0.0f), 30.0f));

  std::vector<TextPathMatrix> expected;
  expected.push_back(MakeTextPathMatrix(1.0f, 0.0f, 15.0f, 0.0f, 1.0f, 0.0f));
  expected.push_back(MakeTextPathMatrix(1.0f, 0.0f, 50.0f, 0.0f, 1.0f, 0.0f));
  expected.push_back(MakeTextPathMatrix(1.0f, 0.0f, 95.0f, 0.0f, 1.0f, 0.0f));
  CheckTextPathMatrices(measure, options, glyphs, expected, 1e-5f, "force alignment straight",
                        __FILE__, __LINE__);
}

void TestTextPathClosedWrapAndOpenExtrapolation() {
  LinearTextPathContext context;
  const TextPathMatrix identity = MakeIdentityTextPathMatrix();
  std::vector<TextPathGlyph> glyphs;
  glyphs.push_back(
      MakeTextPathGlyph(identity, identity, identity, MakeTextPathPoint(0.0f, 0.0f), 0.0f));

  const TextPathMeasure closedMeasure = MakeLinearTextPathMeasure(&context, 100.0f, true);
  TextPathOptions closedOptions;
  closedOptions.firstMargin = 120.0f;
  std::vector<TextPathMatrix> expectedWrap;
  expectedWrap.push_back(MakeTextPathMatrix(1.0f, 0.0f, 20.0f, 0.0f, 1.0f, 0.0f));
  CheckTextPathMatrices(closedMeasure, closedOptions, glyphs, expectedWrap, 1e-5f,
                        "closed wrap over length", __FILE__, __LINE__);

  closedOptions.firstMargin = -15.0f;
  std::vector<TextPathMatrix> expectedNegativeWrap;
  expectedNegativeWrap.push_back(MakeTextPathMatrix(1.0f, 0.0f, 85.0f, 0.0f, 1.0f, 0.0f));
  CheckTextPathMatrices(closedMeasure, closedOptions, glyphs, expectedNegativeWrap, 1e-5f,
                        "closed wrap negative offset", __FILE__, __LINE__);

  closedOptions.firstMargin = 120.0f;
  closedOptions.reversed = true;
  std::vector<TextPathMatrix> expectedReversedWrap;
  expectedReversedWrap.push_back(MakeTextPathMatrix(-1.0f, 0.0f, 80.0f, 0.0f, -1.0f, 0.0f));
  CheckTextPathMatrices(closedMeasure, closedOptions, glyphs, expectedReversedWrap, 1e-5f,
                        "closed reversed wrap", __FILE__, __LINE__);

  const TextPathMeasure openMeasure = MakeLinearTextPathMeasure(&context, 100.0f, false);
  TextPathOptions openOptions;
  openOptions.firstMargin = 120.0f;
  std::vector<TextPathMatrix> expectedOpenOver;
  expectedOpenOver.push_back(MakeTextPathMatrix(1.0f, 0.0f, 120.0f, 0.0f, 1.0f, 0.0f));
  CheckTextPathMatrices(openMeasure, openOptions, glyphs, expectedOpenOver, 1e-5f,
                        "open extrapolate past end", __FILE__, __LINE__);

  openOptions.firstMargin = -15.0f;
  std::vector<TextPathMatrix> expectedOpenUnder;
  expectedOpenUnder.push_back(MakeTextPathMatrix(1.0f, 0.0f, -15.0f, 0.0f, 1.0f, 0.0f));
  CheckTextPathMatrices(openMeasure, openOptions, glyphs, expectedOpenUnder, 1e-5f,
                        "open extrapolate before start", __FILE__, __LINE__);

  TextPathOptions forceOptions;
  forceOptions.forceAlignment = true;
  forceOptions.firstMargin = 100.0f;
  std::vector<TextPathGlyph> forceGlyphs;
  forceGlyphs.push_back(
      MakeTextPathGlyph(identity, identity, identity, MakeTextPathPoint(0.0f, 0.0f), 10.0f));
  std::vector<TextPathMatrix> expectedForceOver;
  expectedForceOver.push_back(MakeTextPathMatrix(1.0f, 0.0f, 105.0f, 0.0f, 1.0f, 0.0f));
  CheckTextPathMatrices(openMeasure, forceOptions, forceGlyphs, expectedForceOver, 1e-5f,
                        "open force alignment past end", __FILE__, __LINE__);
}

void TestTextPathNonUnitParentInverse() {
  LinearTextPathContext context;
  const TextPathMatrix identity = MakeIdentityTextPathMatrix();
  const TextPathMatrix parent = MakeTextPathMatrix(2.0f, 0.0f, 10.0f, 0.0f, 4.0f, 20.0f);
  const TextPathMatrix inverse = MakeTextPathMatrix(0.5f, 0.0f, -5.0f, 0.0f, 0.25f, -5.0f);

  const TextPathMeasure forceMeasure = MakeLinearTextPathMeasure(&context, 100.0f, false);
  TextPathOptions forceOptions;
  forceOptions.forceAlignment = true;
  std::vector<TextPathGlyph> forceGlyphs;
  forceGlyphs.push_back(
      MakeTextPathGlyph(identity, parent, inverse, MakeTextPathPoint(0.0f, 0.0f), 10.0f));
  std::vector<TextPathMatrix> expectedForce;
  expectedForce.push_back(MakeTextPathMatrix(0.5f, 0.0f, -2.5f, 0.0f, 0.25f, -5.0f));
  CheckTextPathMatrices(forceMeasure, forceOptions, forceGlyphs, expectedForce, 1e-4f,
                        "non-unit inverse parent force", __FILE__, __LINE__);

  const TextPathMeasure layoutMeasure = MakeLinearTextPathMeasure(&context, 200.0f, false);
  TextPathOptions layoutOptions;
  layoutOptions.firstMargin = 0.0f;
  const TextPathMatrix local = MakeTextPathMatrix(2.0f, 1.0f, 5.0f, 0.0f, 3.0f, -4.0f);
  std::vector<TextPathGlyph> layoutGlyphs;
  layoutGlyphs.push_back(
      MakeTextPathGlyph(local, parent, inverse, MakeTextPathPoint(2.0f, 3.0f), 0.0f));
  std::vector<TextPathMatrix> expectedLayout;
  expectedLayout.push_back(MakeTextPathMatrix(1.0f, 0.5f, 8.5f, 0.0f, 0.75f, 2.75f));
  CheckTextPathMatrices(layoutMeasure, layoutOptions, layoutGlyphs, expectedLayout, 1e-4f,
                        "non-unit parent inverse layout", __FILE__, __LINE__);
}

void TestTextPathValidation() {
  LinearTextPathContext context;
  const TextPathMeasure valid = MakeLinearTextPathMeasure(&context, 100.0f, false);
  const TextPathOptions options;
  const std::vector<TextPathGlyph> glyphs;
  CHECK_TRUE(!EvaluateTextPath(valid, options, glyphs, nullptr));

  TextPathMeasure noSampler = valid;
  noSampler.getPosTan = nullptr;
  ExpectTextPathMeasureRejected(noSampler, options, glyphs, "missing sampler", __FILE__, __LINE__);
  TextPathMeasure zeroLength = valid;
  zeroLength.length = 0.0f;
  ExpectTextPathMeasureRejected(zeroLength, options, glyphs, "zero length", __FILE__, __LINE__);
  TextPathMeasure negativeLength = valid;
  negativeLength.length = -1.0f;
  ExpectTextPathMeasureRejected(negativeLength, options, glyphs, "negative length", __FILE__,
                                __LINE__);
  TextPathMeasure nanLength = valid;
  nanLength.length = std::numeric_limits<float>::quiet_NaN();
  ExpectTextPathMeasureRejected(nanLength, options, glyphs, "nan length", __FILE__, __LINE__);
  TextPathMeasure infLength = valid;
  infLength.length = std::numeric_limits<float>::infinity();
  ExpectTextPathMeasureRejected(infLength, options, glyphs, "inf length", __FILE__, __LINE__);

  std::vector<TextPathMatrix> out;
  out.push_back(MakeTextPathMatrix(9.0f, 8.0f, 7.0f, 6.0f, 5.0f, 4.0f));
  CHECK_TRUE(EvaluateTextPath(valid, options, glyphs, &out));
  CHECK_TRUE(out.empty());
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

static_assert(std::is_same<tgfx::vector::Matrix, TextPathMatrix>::value,
              "TextPathMatrix must remain an alias of the neutral vector matrix");

bool NearlyEquals(float actual, float expected, float tolerance = 1e-4f) {
  return std::fabs(actual - expected) <= tolerance;
}

bool MatricesNearlyEqual(const tgfx::vector::Matrix& actual, const tgfx::vector::Matrix& expected,
                         float tolerance = 1e-4f) {
  return NearlyEquals(actual.scaleX, expected.scaleX, tolerance) &&
         NearlyEquals(actual.skewX, expected.skewX, tolerance) &&
         NearlyEquals(actual.translateX, expected.translateX, tolerance) &&
         NearlyEquals(actual.skewY, expected.skewY, tolerance) &&
         NearlyEquals(actual.scaleY, expected.scaleY, tolerance) &&
         NearlyEquals(actual.translateY, expected.translateY, tolerance);
}

tgfx::vector::Matrix MakeTranslate(float x, float y) {
  tgfx::vector::Matrix matrix = {};
  matrix.translateX = x;
  matrix.translateY = y;
  return matrix;
}

tgfx::vector::Matrix MakeScale(float x, float y) {
  tgfx::vector::Matrix matrix = {};
  matrix.scaleX = x;
  matrix.scaleY = y;
  return matrix;
}

PathGeometry MakeLinePath(float length, FillRule fillRule = FillRule::Winding) {
  return MakeGeometry({PathVerb::Move, PathVerb::Line}, {P(0, 0), P(0, 0), P(length, 0)}, {},
                      fillRule);
}

tgfx::vector::PaintToken MakeFillToken(uint64_t sourceId, float alpha = 1.0f) {
  tgfx::vector::PaintToken token = {};
  token.sourceId = sourceId;
  token.kind = tgfx::vector::PaintKind::Fill;
  token.alpha = alpha;
  return token;
}

tgfx::evaluation::RepeaterCopyValues MakeRepeaterValues(float copies, float positionX,
                                                        float endAlpha = 1.0f) {
  tgfx::evaluation::RepeaterCopyValues values = {};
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

void TestVectorMatrixCompose() {
  const tgfx::vector::Matrix identity = {};
  CHECK_TRUE(identity.scaleX == 1.0f && identity.scaleY == 1.0f);
  CHECK_TRUE(identity.skewX == 0.0f && identity.skewY == 0.0f);
  CHECK_TRUE(identity.translateX == 0.0f && identity.translateY == 0.0f);

  const auto translate = MakeTranslate(10.0f, 20.0f);
  const auto scale = MakeScale(2.0f, 3.0f);
  const auto scaledThenTranslated = tgfx::vector::ComposeMatrix(translate, scale);
  CHECK_TRUE(scaledThenTranslated.scaleX == 2.0f);
  CHECK_TRUE(scaledThenTranslated.scaleY == 3.0f);
  CHECK_TRUE(scaledThenTranslated.translateX == 10.0f);
  CHECK_TRUE(scaledThenTranslated.translateY == 20.0f);

  const auto translatedThenScaled = tgfx::vector::ComposeMatrix(scale, translate);
  CHECK_TRUE(translatedThenScaled.translateX == 20.0f);
  CHECK_TRUE(translatedThenScaled.translateY == 60.0f);

  tgfx::vector::Matrix quarterTurn = {};
  quarterTurn.scaleX = 0.0f;
  quarterTurn.skewX = -1.0f;
  quarterTurn.skewY = 1.0f;
  quarterTurn.scaleY = 0.0f;
  const auto rotatedAndTranslated = tgfx::vector::ComposeMatrix(translate, quarterTurn);
  CHECK_TRUE(rotatedAndTranslated.scaleX == 0.0f);
  CHECK_TRUE(rotatedAndTranslated.skewX == -1.0f);
  CHECK_TRUE(rotatedAndTranslated.skewY == 1.0f);
  CHECK_TRUE(rotatedAndTranslated.scaleY == 0.0f);
  CHECK_TRUE(rotatedAndTranslated.translateX == 10.0f);
  CHECK_TRUE(rotatedAndTranslated.translateY == 20.0f);
}

void TestVectorGeometryValidationAndMaterialization() {
  const tgfx::vector::Matrix identity = {};
  const float nan = std::numeric_limits<float>::quiet_NaN();
  PathGeometry valid = MakeLinePath(10.0f, FillRule::EvenOdd);
  CHECK_TRUE(ValidatePathGeometry(valid));
  CHECK_TRUE(ValidatePathGeometry(MakeEmptyGeometry(FillRule::InverseEvenOdd)));
  CHECK_TRUE(!ValidatePathGeometry(
      MakeGeometry({PathVerb::Line}, {P(0, 0), P(1, 1)}, {}, FillRule::Winding)));
  CHECK_TRUE(!ValidatePathGeometry(
      MakeGeometry({PathVerb::Move}, {P(0, 0), P(1, 1)}, {}, FillRule::Winding)));
  CHECK_TRUE(
      !ValidatePathGeometry(MakeGeometry({PathVerb::Move}, {P(nan, 0)}, {}, FillRule::Winding)));

  PathGeometry reversed = MakeSentinelGeometry();
  CHECK_TRUE(ReversePathGeometry(valid, &reversed));
  CHECK_TRUE(reversed.fillRule == FillRule::EvenOdd);
  CHECK_TRUE(reversed.verbs.size() == 2);
  CHECK_TRUE(reversed.points.size() == 3);
  CHECK_TRUE(NearlyEquals(reversed.points.front().x, 10.0f));
  CHECK_TRUE(NearlyEquals(reversed.points.back().x, 0.0f));
  PathGeometry unchanged = MakeSentinelGeometry();
  CHECK_TRUE(!ReversePathGeometry(
      MakeGeometry({PathVerb::Move}, {P(0, 0), P(1, 1)}, {}, FillRule::Winding), &unchanged));
  CHECK_TRUE(GeometryExactEqual(unchanged, MakeSentinelGeometry()));

  PolystarGeometry star = {};
  CHECK_TRUE(ValidatePolystarGeometry(star));
  star.pointCount = nan;
  CHECK_TRUE(!ValidatePolystarGeometry(star));

  tgfx::vector::VectorContext context;
  CHECK_TRUE(context.addGeometry(valid, MakeTranslate(5.0f, 6.0f), 42) ==
             tgfx::vector::VectorStatus::Ok);
  auto result = context.finish();
  CHECK_TRUE(result.ok());
  if (CHECK_TRUE(result.geometries.size() == 1)) {
    const auto& entry = result.geometries[0];
    CHECK_TRUE(entry.slotId != 0);
    if (CHECK_TRUE(entry.geometry != nullptr)) {
      CHECK_TRUE(entry.geometry->sourceId() == 42);
      CHECK_TRUE(entry.geometry->trimIds().empty());
      CHECK_TRUE(MatricesNearlyEqual(entry.matrix, MakeTranslate(5.0f, 6.0f)));
      CHECK_TRUE(entry.copies.empty());
      CHECK_TRUE(!entry.geometry->materialized());
      CHECK_TRUE(entry.geometry->fillType() == FillRule::EvenOdd);
      const auto sourceBounds = entry.geometry->bounds();
      CHECK_TRUE(sourceBounds.left == 0.0f && sourceBounds.top == 0.0f);
      CHECK_TRUE(sourceBounds.right == 10.0f && sourceBounds.bottom == 0.0f);
      CHECK_TRUE(!entry.geometry->failed());
      CHECK_TRUE(!entry.geometry->materialized());
      auto path = entry.geometry->pathGeometry();
      if (CHECK_TRUE(path != nullptr)) {
        CHECK_TRUE(entry.geometry->materialized());
        CHECK_TRUE(GeometryExactEqual(*path, valid));
        CHECK_TRUE(entry.geometry->fillType() == FillRule::EvenOdd);
        CHECK_TRUE(!entry.geometry->failed());
        CHECK_TRUE(entry.geometry->pathGeometry().get() == path.get());
        const auto bounds = entry.geometry->bounds();
        CHECK_TRUE(bounds.left == 0.0f && bounds.top == 0.0f);
        CHECK_TRUE(bounds.right == 10.0f && bounds.bottom == 0.0f);
      }
    }
  }
  if (CHECK_TRUE(result.unboundGeometryIndices.size() == 1)) {
    CHECK_TRUE(result.unboundGeometryIndices[0] == 0);
  }

  tgfx::vector::VectorContext emptyContext;
  CHECK_TRUE(emptyContext.addGeometry(MakeEmptyGeometry(FillRule::InverseEvenOdd), identity, 7) ==
             tgfx::vector::VectorStatus::Ok);
  auto emptyResult = emptyContext.finish();
  if (CHECK_TRUE(emptyResult.geometries.size() == 1 &&
                 emptyResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *emptyResult.geometries[0].geometry;
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(!geometry.failed());
    CHECK_TRUE(geometry.fillType() == FillRule::InverseEvenOdd);
    const auto conservativeBounds = geometry.bounds();
    CHECK_TRUE(conservativeBounds.left == 0.0f && conservativeBounds.top == 0.0f &&
               conservativeBounds.right == 0.0f && conservativeBounds.bottom == 0.0f);
    CHECK_TRUE(!geometry.materialized());
    auto path = geometry.pathGeometry();
    if (CHECK_TRUE(path != nullptr)) {
      CHECK_TRUE(geometry.materialized());
      CHECK_TRUE(path->empty());
      CHECK_TRUE(geometry.fillType() == FillRule::InverseEvenOdd);
    }
    const auto bounds = geometry.bounds();
    CHECK_TRUE(bounds.left == 0.0f && bounds.top == 0.0f && bounds.right == 0.0f &&
               bounds.bottom == 0.0f);
    CHECK_TRUE(!geometry.failed());
  }

  tgfx::vector::VectorContext invalidContext;
  CHECK_TRUE(invalidContext.addGeometry(
                 MakeGeometry({PathVerb::Move}, {P(0, 0), P(1, 1)}, {}, FillRule::Winding),
                 identity, 1) == tgfx::vector::VectorStatus::InvalidInput);
  CHECK_TRUE(invalidContext.status() == tgfx::vector::VectorStatus::Ok);
  tgfx::vector::Matrix badMatrix = identity;
  badMatrix.translateX = std::numeric_limits<float>::infinity();
  CHECK_TRUE(invalidContext.addGeometry(valid, badMatrix, 1) ==
             tgfx::vector::VectorStatus::InvalidInput);
  CHECK_TRUE(invalidContext.status() == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(invalidContext.addGeometry(valid, identity, 1) == tgfx::vector::VectorStatus::Ok);
  auto invalidResult = invalidContext.finish();
  CHECK_TRUE(invalidResult.ok());
  CHECK_TRUE(invalidResult.geometries.size() == 1);
}

void TestVectorPolystarMaterialization() {
  const tgfx::vector::Matrix identity = {};
  PolystarGeometry star = {};
  star.pointCount = 4.0f;
  star.outerRadius = 10.0f;
  star.innerRadius = 5.0f;
  star.center = {0.0f, 0.0f};
  star.scale = 1.0f;

  tgfx::vector::VectorContext context;
  CHECK_TRUE(context.addPolystar(star, identity, 77) == tgfx::vector::VectorStatus::Ok);
  auto result = context.finish();
  CHECK_TRUE(result.ok());
  if (CHECK_TRUE(result.geometries.size() == 1 && result.geometries[0].geometry != nullptr)) {
    const auto& geometry = *result.geometries[0].geometry;
    CHECK_TRUE(geometry.sourceId() == 77);
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(!geometry.failed());
    CHECK_TRUE(geometry.fillType() == FillRule::Winding);
    const auto parameterBounds = geometry.bounds();
    CHECK_TRUE(NearlyEquals(parameterBounds.left, -10.0f, 1e-3f));
    CHECK_TRUE(NearlyEquals(parameterBounds.right, 10.0f, 1e-3f));
    CHECK_TRUE(NearlyEquals(parameterBounds.top, -10.0f, 1e-3f));
    CHECK_TRUE(NearlyEquals(parameterBounds.bottom, 10.0f, 1e-3f));
    CHECK_TRUE(!geometry.materialized());
    auto path = geometry.pathGeometry();
    if (CHECK_TRUE(path != nullptr)) {
      CHECK_TRUE(geometry.materialized());
      CHECK_TRUE(path->verbs.size() == 10);
      CHECK_TRUE(path->verbs.front() == PathVerb::Move);
      CHECK_TRUE(path->verbs.back() == PathVerb::Close);
      CHECK_TRUE(path->points.size() == 17);
      CHECK_TRUE(path->fillRule == FillRule::Winding);
      CHECK_TRUE(NearlyEquals(path->points[0].x, 0.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(path->points[0].y, -10.0f, 1e-3f));
      CHECK_TRUE(geometry.pathGeometry().get() == path.get());
      CHECK_TRUE(!geometry.failed());
      CHECK_TRUE(geometry.fillType() == FillRule::Winding);
      const auto bounds = geometry.bounds();
      CHECK_TRUE(NearlyEquals(bounds.left, -10.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(bounds.right, 10.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(bounds.top, -10.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(bounds.bottom, 10.0f, 1e-3f));
    }
  }

  tgfx::vector::VectorContext curveContext;
  PolystarGeometry curved = star;
  curved.outerRoundness = 0.25f;
  curved.innerRoundness = 0.1f;
  curved.center = {2.0f, 3.0f};
  curved.scale = 2.0f;
  CHECK_TRUE(curveContext.addPolystar(curved, identity, 78) == tgfx::vector::VectorStatus::Ok);
  auto curveResult = curveContext.finish();
  if (CHECK_TRUE(curveResult.geometries.size() == 1 &&
                 curveResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *curveResult.geometries[0].geometry;
    const auto parameterBounds = geometry.bounds();
    CHECK_TRUE(NearlyEquals(parameterBounds.left, -18.0f, 1e-3f));
    CHECK_TRUE(NearlyEquals(parameterBounds.right, 22.0f, 1e-3f));
    CHECK_TRUE(NearlyEquals(parameterBounds.top, -17.0f, 1e-3f));
    CHECK_TRUE(NearlyEquals(parameterBounds.bottom, 23.0f, 1e-3f));
    CHECK_TRUE(!geometry.materialized());
    auto path = geometry.pathGeometry();
    if (CHECK_TRUE(path != nullptr)) {
      CHECK_TRUE(path->verbs.size() == 10);
      CHECK_TRUE(path->points.size() == 33);
      CHECK_TRUE(path->verbs[1] == PathVerb::Cubic);
      const auto bounds = geometry.bounds();
      CHECK_TRUE(NearlyEquals(bounds.left, -18.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(bounds.right, 22.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(bounds.top, -17.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(bounds.bottom, 23.0f, 1e-3f));
    }
  }

  tgfx::vector::VectorContext polygonContext;
  PolystarGeometry polygon = {};
  polygon.polygon = true;
  polygon.pointCount = 3.9f;
  polygon.outerRadius = 10.0f;
  CHECK_TRUE(polygonContext.addPolystar(polygon, identity, 79) == tgfx::vector::VectorStatus::Ok);
  auto polygonResult = polygonContext.finish();
  if (CHECK_TRUE(polygonResult.geometries.size() == 1 &&
                 polygonResult.geometries[0].geometry != nullptr)) {
    auto path = polygonResult.geometries[0].geometry->pathGeometry();
    if (CHECK_TRUE(path != nullptr)) {
      CHECK_TRUE(path->verbs.size() == 5);
      CHECK_TRUE(path->points.size() == 7);
      CHECK_TRUE(path->verbs[1] == PathVerb::Line);
    }
  }

  tgfx::vector::VectorContext forcedCurveContext;
  PolystarGeometry forced = polygon;
  forced.pointCount = 4.0f;
  forced.forceCurves = true;
  CHECK_TRUE(forcedCurveContext.addPolystar(forced, identity, 80) ==
             tgfx::vector::VectorStatus::Ok);
  auto forcedResult = forcedCurveContext.finish();
  if (CHECK_TRUE(forcedResult.geometries.size() == 1 &&
                 forcedResult.geometries[0].geometry != nullptr)) {
    auto path = forcedResult.geometries[0].geometry->pathGeometry();
    if (CHECK_TRUE(path != nullptr)) {
      CHECK_TRUE(path->verbs.size() == 6);
      CHECK_TRUE(path->points.size() == 17);
      CHECK_TRUE(path->verbs[1] == PathVerb::Cubic);
    }
  }

  tgfx::vector::VectorContext invalidContext;
  PolystarGeometry invalid = star;
  invalid.outerRadius = std::numeric_limits<float>::quiet_NaN();
  CHECK_TRUE(invalidContext.addPolystar(invalid, identity, 1) ==
             tgfx::vector::VectorStatus::InvalidInput);
  CHECK_TRUE(invalidContext.status() == tgfx::vector::VectorStatus::Ok);

  PolystarGeometry overflow = star;
  overflow.outerRadius = 1e38f;
  overflow.outerRoundness = 1e38f;
  overflow.innerRoundness = 1e38f;
  CHECK_TRUE(invalidContext.addPolystar(overflow, identity, 2) == tgfx::vector::VectorStatus::Ok);
  auto overflowResult = invalidContext.finish();
  CHECK_TRUE(overflowResult.ok());
  if (CHECK_TRUE(overflowResult.geometries.size() == 1 &&
                 overflowResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *overflowResult.geometries[0].geometry;
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(geometry.failed());
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(geometry.fillType() == FillRule::Winding);
    const auto bounds = geometry.bounds();
    CHECK_TRUE(bounds.left == 0.0f && bounds.top == 0.0f && bounds.right == 0.0f &&
               bounds.bottom == 0.0f);
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(geometry.pathGeometry() == nullptr);
    CHECK_TRUE(geometry.materialized());
  }

  tgfx::vector::VectorContext emptyStarContext;
  PolystarGeometry emptyStar = star;
  emptyStar.pointCount = 0.0f;
  CHECK_TRUE(emptyStarContext.addPolystar(emptyStar, identity, 81) ==
             tgfx::vector::VectorStatus::Ok);
  auto emptyStarResult = emptyStarContext.finish();
  CHECK_TRUE(emptyStarResult.ok());
  if (CHECK_TRUE(emptyStarResult.geometries.size() == 1 &&
                 emptyStarResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *emptyStarResult.geometries[0].geometry;
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(!geometry.failed());
    const auto bounds = geometry.bounds();
    CHECK_TRUE(bounds.left == 0.0f && bounds.top == 0.0f && bounds.right == 0.0f &&
               bounds.bottom == 0.0f);
    CHECK_TRUE(!geometry.materialized());
    auto path = geometry.pathGeometry();
    if (CHECK_TRUE(path != nullptr)) {
      CHECK_TRUE(geometry.materialized());
      CHECK_TRUE(path->empty());
      CHECK_TRUE(!geometry.failed());
    }
  }

  PolystarGeometry huge = star;
  huge.pointCount = 1e10f;
  tgfx::vector::VectorContext hugeContext;
  CHECK_TRUE(hugeContext.addPolystar(huge, identity, 3) ==
             tgfx::vector::VectorStatus::SizeOverflow);
  CHECK_TRUE(hugeContext.status() == tgfx::vector::VectorStatus::SizeOverflow);
  auto hugeResult = hugeContext.finish();
  CHECK_TRUE(hugeResult.status == tgfx::vector::VectorStatus::SizeOverflow);
  CHECK_TRUE(hugeResult.geometries.empty() && hugeResult.paints.empty());
}

void TestVectorContextCaptureAndGroup() {
  const tgfx::vector::Matrix identity = {};
  const PathGeometry line = MakeLinePath(10.0f, FillRule::Winding);
  const PathGeometry second = MakeLinePath(20.0f, FillRule::EvenOdd);

  tgfx::vector::VectorContext context;
  CHECK_TRUE(context.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(context.addGeometry(line, MakeTranslate(10.0f, 0.0f), 11) ==
             tgfx::vector::VectorStatus::Ok);
  tgfx::vector::PaintToken innerPaint = {};
  innerPaint.sourceId = 501;
  innerPaint.kind = tgfx::vector::PaintKind::Stroke;
  innerPaint.alpha = 0.8f;
  innerPaint.strokeWidth = 3.0f;
  innerPaint.strokeAlign = StrokeAlignMode::Inside;
  innerPaint.fillRule = FillRule::EvenOdd;
  CHECK_TRUE(context.addFill(innerPaint) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(context.endGroup() == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(context.addFill(MakeFillToken(502, 0.4f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(context.addGeometry(second, MakeTranslate(5.0f, 6.0f), 12) ==
             tgfx::vector::VectorStatus::Ok);
  auto result = context.finish();
  CHECK_TRUE(result.ok());
  CHECK_TRUE(result.geometries.size() == 2);
  CHECK_TRUE(result.paints.size() == 2);
  if (CHECK_TRUE(result.geometries.size() == 2 && result.paints.size() == 2)) {
    CHECK_TRUE(result.geometries[0].slotId != result.geometries[1].slotId);
    CHECK_TRUE(MatricesNearlyEqual(result.geometries[0].matrix, MakeTranslate(110.0f, 0.0f)));
    CHECK_TRUE(MatricesNearlyEqual(result.geometries[1].matrix, MakeTranslate(5.0f, 6.0f)));
    const auto& firstPaint = result.paints[0];
    CHECK_TRUE(firstPaint.paint.sourceId == 501);
    CHECK_TRUE(firstPaint.paint.kind == tgfx::vector::PaintKind::Stroke);
    CHECK_TRUE(firstPaint.paint.strokeWidth == 3.0f);
    CHECK_TRUE(firstPaint.paint.strokeAlign == StrokeAlignMode::Inside);
    CHECK_TRUE(firstPaint.paint.fillRule == FillRule::EvenOdd);
    CHECK_TRUE(NearlyEquals(firstPaint.alpha, 0.4f));
    if (CHECK_TRUE(firstPaint.bindings.size() == 1)) {
      CHECK_TRUE(firstPaint.bindings[0].slotId == result.geometries[0].slotId);
      CHECK_TRUE(
          MatricesNearlyEqual(firstPaint.bindings[0].capturedMatrix, MakeTranslate(10.0f, 0.0f)));
      CHECK_TRUE(
          MatricesNearlyEqual(firstPaint.bindings[0].finalMatrix, MakeTranslate(110.0f, 0.0f)));
    }
    const auto& secondPaint = result.paints[1];
    CHECK_TRUE(secondPaint.paint.sourceId == 502);
    CHECK_TRUE(secondPaint.paint.kind == tgfx::vector::PaintKind::Fill);
    CHECK_TRUE(NearlyEquals(secondPaint.alpha, 0.4f));
    if (CHECK_TRUE(secondPaint.bindings.size() == 1)) {
      CHECK_TRUE(secondPaint.bindings[0].slotId == result.geometries[0].slotId);
      CHECK_TRUE(
          MatricesNearlyEqual(secondPaint.bindings[0].capturedMatrix, MakeTranslate(110.0f, 0.0f)));
      CHECK_TRUE(
          MatricesNearlyEqual(secondPaint.bindings[0].finalMatrix, MakeTranslate(110.0f, 0.0f)));
    }
    if (CHECK_TRUE(result.unboundGeometryIndices.size() == 1)) {
      CHECK_TRUE(result.unboundGeometryIndices[0] == 1);
    }
  }

  tgfx::vector::VectorContext nested;
  CHECK_TRUE(nested.beginGroup(MakeTranslate(100.0f, 0.0f), 0.5f) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(nested.beginGroup(MakeScale(2.0f, 2.0f), 0.5f) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(nested.addGeometry(line, MakeTranslate(10.0f, 0.0f), 1) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(nested.addFill(MakeFillToken(1, 0.8f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(nested.endGroup() == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(nested.addFill(MakeFillToken(2, 0.4f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(nested.endGroup() == tgfx::vector::VectorStatus::Ok);
  auto nestedResult = nested.finish();
  CHECK_TRUE(nestedResult.ok());
  tgfx::vector::Matrix expectedFinal = MakeScale(2.0f, 2.0f);
  expectedFinal.translateX = 120.0f;
  tgfx::vector::Matrix expectedCaptured = MakeScale(2.0f, 2.0f);
  expectedCaptured.translateX = 20.0f;
  if (CHECK_TRUE(nestedResult.geometries.size() == 1 && nestedResult.paints.size() == 2)) {
    CHECK_TRUE(MatricesNearlyEqual(nestedResult.geometries[0].matrix, expectedFinal));
    CHECK_TRUE(NearlyEquals(nestedResult.paints[0].alpha, 0.2f));
    CHECK_TRUE(NearlyEquals(nestedResult.paints[1].alpha, 0.2f));
    if (CHECK_TRUE(nestedResult.paints[0].bindings.size() == 1 &&
                   nestedResult.paints[1].bindings.size() == 1)) {
      CHECK_TRUE(MatricesNearlyEqual(nestedResult.paints[0].bindings[0].capturedMatrix,
                                     MakeTranslate(10.0f, 0.0f)));
      CHECK_TRUE(
          MatricesNearlyEqual(nestedResult.paints[0].bindings[0].finalMatrix, expectedFinal));
      CHECK_TRUE(
          MatricesNearlyEqual(nestedResult.paints[1].bindings[0].capturedMatrix, expectedCaptured));
      CHECK_TRUE(
          MatricesNearlyEqual(nestedResult.paints[1].bindings[0].finalMatrix, expectedFinal));
    }
  }

  tgfx::vector::VectorContext multi;
  CHECK_TRUE(multi.addGeometry(line, MakeTranslate(1.0f, 0.0f), 1) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(multi.addGeometry(second, MakeTranslate(2.0f, 0.0f), 2) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(multi.addFill(MakeFillToken(50, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  auto multiResult = multi.finish();
  if (CHECK_TRUE(multiResult.geometries.size() == 2 && multiResult.paints.size() == 1)) {
    const auto& bindings = multiResult.paints[0].bindings;
    if (CHECK_TRUE(bindings.size() == 2)) {
      CHECK_TRUE(bindings[0].slotId == multiResult.geometries[0].slotId);
      CHECK_TRUE(bindings[1].slotId == multiResult.geometries[1].slotId);
      CHECK_TRUE(MatricesNearlyEqual(bindings[0].capturedMatrix, MakeTranslate(1.0f, 0.0f)));
      CHECK_TRUE(MatricesNearlyEqual(bindings[1].capturedMatrix, MakeTranslate(2.0f, 0.0f)));
    }
    CHECK_TRUE(multiResult.unboundGeometryIndices.empty());
  }

  tgfx::vector::VectorContext emptyChild;
  CHECK_TRUE(emptyChild.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(emptyChild.beginGroup(identity, 0.25f) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(emptyChild.addFill(MakeFillToken(60, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(emptyChild.addGeometry(line, identity, 2) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(emptyChild.endGroup() == tgfx::vector::VectorStatus::Ok);
  auto emptyChildResult = emptyChild.finish();
  CHECK_TRUE(emptyChildResult.ok());
  CHECK_TRUE(emptyChildResult.geometries.size() == 2);
  CHECK_TRUE(emptyChildResult.paints.empty());
  if (CHECK_TRUE(emptyChildResult.unboundGeometryIndices.size() == 2)) {
    CHECK_TRUE(emptyChildResult.unboundGeometryIndices[0] == 0);
    CHECK_TRUE(emptyChildResult.unboundGeometryIndices[1] == 1);
  }
}

void TestVectorContextTrim() {
  const tgfx::vector::Matrix identity = {};
  const PathGeometry line = MakeLinePath(10.0f);

  tgfx::vector::VectorContext separate;
  CHECK_TRUE(separate.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(separate.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(separate.trimPath(0.5f, 1.0f, 0.0f, tgfx::vector::TrimKind::Separate, 900) ==
             tgfx::vector::VectorStatus::Ok);
  auto result = separate.finish();
  CHECK_TRUE(result.ok());
  if (CHECK_TRUE(result.geometries.size() == 1 && result.paints.size() == 1)) {
    const auto& geometry = *result.geometries[0].geometry;
    CHECK_TRUE(geometry.sourceId() == 1);
    CHECK_TRUE(!geometry.isTrimDropped());
    CHECK_TRUE(!geometry.materialized());
    if (CHECK_TRUE(geometry.trimIds().size() == 1)) {
      CHECK_TRUE(geometry.trimIds()[0] == 900);
    }
    auto path = geometry.pathGeometry();
    if (CHECK_TRUE(path != nullptr)) {
      const auto bounds = geometry.bounds();
      CHECK_TRUE(NearlyEquals(bounds.left, 5.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(bounds.right, 10.0f, 1e-3f));
    }
    CHECK_TRUE(!geometry.isTrimDropped());
    if (CHECK_TRUE(result.paints[0].bindings.size() == 1)) {
      CHECK_TRUE(result.paints[0].bindings[0].slotId == result.geometries[0].slotId);
      CHECK_TRUE(MatricesNearlyEqual(result.paints[0].bindings[0].capturedMatrix, identity));
      CHECK_TRUE(MatricesNearlyEqual(result.paints[0].bindings[0].finalMatrix, identity));
    }
  }

  tgfx::vector::VectorContext offsetContext;
  CHECK_TRUE(offsetContext.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(offsetContext.trimPath(0.0f, 0.5f, 180.0f, tgfx::vector::TrimKind::Separate, 901) ==
             tgfx::vector::VectorStatus::Ok);
  auto offsetResult = offsetContext.finish();
  if (CHECK_TRUE(offsetResult.geometries.size() == 1 &&
                 offsetResult.geometries[0].geometry != nullptr)) {
    const auto bounds = offsetResult.geometries[0].geometry->bounds();
    CHECK_TRUE(NearlyEquals(bounds.left, 5.0f, 1e-3f));
    CHECK_TRUE(NearlyEquals(bounds.right, 10.0f, 1e-3f));
  }

  tgfx::vector::VectorContext reversedContext;
  CHECK_TRUE(reversedContext.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(reversedContext.trimPath(1.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Separate, 902) ==
             tgfx::vector::VectorStatus::Ok);
  auto reversedResult = reversedContext.finish();
  if (CHECK_TRUE(reversedResult.geometries.size() == 1 &&
                 reversedResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *reversedResult.geometries[0].geometry;
    auto path = geometry.pathGeometry();
    if (CHECK_TRUE(path != nullptr && path->points.size() == 3)) {
      CHECK_TRUE(NearlyEquals(path->points[0].x, 10.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(path->points[2].x, 5.0f, 1e-3f));
    }
  }

  tgfx::vector::VectorContext wrapContext;
  CHECK_TRUE(wrapContext.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(wrapContext.trimPath(0.9f, 1.1f, 0.0f, tgfx::vector::TrimKind::Separate, 903) ==
             tgfx::vector::VectorStatus::Ok);
  auto wrapResult = wrapContext.finish();
  CHECK_TRUE(wrapResult.ok());
  if (CHECK_TRUE(wrapResult.geometries.size() == 1 &&
                 wrapResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *wrapResult.geometries[0].geometry;
    CHECK_TRUE(geometry.trimIds().size() == 1);
    auto path = geometry.pathGeometry();
    if (CHECK_TRUE(path != nullptr)) {
      CHECK_TRUE(path->points.size() > line.points.size());
      CHECK_TRUE(path->verbs.size() == 4);
      const auto bounds = geometry.bounds();
      CHECK_TRUE(NearlyEquals(bounds.left, 0.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(bounds.right, 10.0f, 1e-3f));
    }
  }

  tgfx::vector::VectorContext continuous;
  const PathGeometry line30 = MakeLinePath(30.0f);
  CHECK_TRUE(continuous.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(continuous.addGeometry(line30, identity, 2) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(continuous.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Continuous, 950) ==
             tgfx::vector::VectorStatus::Ok);
  auto continuousResult = continuous.finish();
  CHECK_TRUE(continuousResult.ok());
  if (CHECK_TRUE(continuousResult.geometries.size() == 2)) {
    const auto& first = continuousResult.geometries[0];
    const auto& second = continuousResult.geometries[1];
    if (CHECK_TRUE(first.geometry != nullptr && second.geometry != nullptr)) {
      CHECK_TRUE(!first.geometry->materialized());
      CHECK_TRUE(!second.geometry->materialized());
      CHECK_TRUE(first.geometry->trimIds().size() == 1 && first.geometry->trimIds()[0] == 950);
      CHECK_TRUE(second.geometry->trimIds().size() == 1 && second.geometry->trimIds()[0] == 950);
      CHECK_TRUE(!first.geometry->failed());
      CHECK_TRUE(!second.geometry->failed());
      CHECK_TRUE(!first.geometry->isTrimDropped());
      CHECK_TRUE(!second.geometry->isTrimDropped());
      CHECK_TRUE(!first.geometry->materialized());
      CHECK_TRUE(!second.geometry->materialized());
      CHECK_TRUE(first.geometry->fillType() == FillRule::Winding);
      const auto firstPath = first.geometry->pathGeometry();
      CHECK_TRUE(firstPath != nullptr && GeometryExactEqual(*firstPath, line));
      CHECK_TRUE(first.geometry->materialized());
      CHECK_TRUE(first.geometry->pathGeometry().get() == firstPath.get());
      CHECK_TRUE(!second.geometry->materialized());
      const auto firstBounds = first.geometry->bounds();
      const auto secondBounds = second.geometry->bounds();
      CHECK_TRUE(NearlyEquals(firstBounds.left, 0.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(firstBounds.right, 10.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(secondBounds.left, 0.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(secondBounds.right, 10.0f, 1e-3f));
      CHECK_TRUE(second.geometry->materialized());
      const auto secondPath = second.geometry->pathGeometry();
      CHECK_TRUE(secondPath != nullptr);
      CHECK_TRUE(second.geometry->pathGeometry().get() == secondPath.get());
      CHECK_TRUE(!first.geometry->isTrimDropped());
      CHECK_TRUE(!second.geometry->isTrimDropped());
    }
  }

  tgfx::vector::VectorContext continuousKeep;
  CHECK_TRUE(continuousKeep.addGeometry(MakeEmptyGeometry(FillRule::EvenOdd), identity, 1) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(continuousKeep.addGeometry(line, identity, 2) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(continuousKeep.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Continuous, 953) ==
             tgfx::vector::VectorStatus::Ok);
  auto continuousKeepResult = continuousKeep.finish();
  CHECK_TRUE(continuousKeepResult.ok());
  if (CHECK_TRUE(continuousKeepResult.geometries.size() == 2)) {
    const auto& first = continuousKeepResult.geometries[0].geometry;
    const auto& second = continuousKeepResult.geometries[1].geometry;
    if (CHECK_TRUE(first != nullptr && second != nullptr)) {
      CHECK_TRUE(first->trimIds().size() == 1 && first->trimIds()[0] == 953);
      CHECK_TRUE(!first->materialized());
      CHECK_TRUE(!first->failed());
      CHECK_TRUE(!first->isTrimDropped());
      CHECK_TRUE(!first->materialized());
      CHECK_TRUE(first->fillType() == FillRule::EvenOdd);
      auto firstPath = first->pathGeometry();
      CHECK_TRUE(firstPath != nullptr && firstPath->empty());
      CHECK_TRUE(first->materialized());
      CHECK_TRUE(!first->isTrimDropped());
      CHECK_TRUE(first->fillType() == FillRule::EvenOdd);
      const auto firstBounds = first->bounds();
      CHECK_TRUE(firstBounds.left == 0.0f && firstBounds.top == 0.0f && firstBounds.right == 0.0f &&
                 firstBounds.bottom == 0.0f);
      CHECK_TRUE(second->trimIds().size() == 1 && second->trimIds()[0] == 953);
      const auto secondBounds = second->bounds();
      CHECK_TRUE(NearlyEquals(secondBounds.left, 0.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(secondBounds.right, 5.0f, 1e-3f));
      CHECK_TRUE(!second->isTrimDropped());
    }
  }

  tgfx::vector::VectorContext continuousDrop;
  CHECK_TRUE(continuousDrop.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(continuousDrop.trimPath(0.0f, 0.0f, 0.0f, tgfx::vector::TrimKind::Continuous, 954) ==
             tgfx::vector::VectorStatus::Ok);
  auto continuousDropResult = continuousDrop.finish();
  CHECK_TRUE(continuousDropResult.ok());
  if (CHECK_TRUE(continuousDropResult.geometries.size() == 1 &&
                 continuousDropResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *continuousDropResult.geometries[0].geometry;
    CHECK_TRUE(geometry.trimIds().size() == 1 && geometry.trimIds()[0] == 954);
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(!geometry.failed());
    CHECK_TRUE(!geometry.isTrimDropped());
    CHECK_TRUE(!geometry.materialized());
    auto path = geometry.pathGeometry();
    CHECK_TRUE(path != nullptr && path->empty());
    CHECK_TRUE(geometry.materialized());
    CHECK_TRUE(!geometry.failed());
    CHECK_TRUE(geometry.isTrimDropped());
    const auto bounds = geometry.bounds();
    CHECK_TRUE(bounds.left == 0.0f && bounds.top == 0.0f && bounds.right == 0.0f &&
               bounds.bottom == 0.0f);
  }

  tgfx::vector::VectorContext separateEmpty;
  CHECK_TRUE(separateEmpty.addGeometry(MakeEmptyGeometry(FillRule::EvenOdd), identity, 1) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(separateEmpty.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Separate, 955) ==
             tgfx::vector::VectorStatus::Ok);
  auto separateEmptyResult = separateEmpty.finish();
  CHECK_TRUE(separateEmptyResult.ok());
  if (CHECK_TRUE(separateEmptyResult.geometries.size() == 1 &&
                 separateEmptyResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *separateEmptyResult.geometries[0].geometry;
    CHECK_TRUE(!geometry.isTrimDropped());
    CHECK_TRUE(!geometry.materialized());
    auto path = geometry.pathGeometry();
    CHECK_TRUE(path != nullptr && path->empty());
    CHECK_TRUE(!geometry.isTrimDropped());
  }

  tgfx::vector::VectorContext nestedContinuousDropped;
  CHECK_TRUE(nestedContinuousDropped.addGeometry(line, identity, 1) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(nestedContinuousDropped.trimPath(0.0f, 0.0f, 0.0f, tgfx::vector::TrimKind::Continuous,
                                              956) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(nestedContinuousDropped.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Continuous,
                                              957) == tgfx::vector::VectorStatus::Ok);
  auto nestedContinuousResult = nestedContinuousDropped.finish();
  CHECK_TRUE(nestedContinuousResult.ok());
  if (CHECK_TRUE(nestedContinuousResult.geometries.size() == 1 &&
                 nestedContinuousResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *nestedContinuousResult.geometries[0].geometry;
    CHECK_TRUE(!geometry.isTrimDropped());
    auto path = geometry.pathGeometry();
    CHECK_TRUE(path != nullptr && path->empty());
    CHECK_TRUE(geometry.materialized());
    CHECK_TRUE(!geometry.failed());
    CHECK_TRUE(geometry.isTrimDropped());
  }

  tgfx::vector::VectorContext separateOverDropped;
  CHECK_TRUE(separateOverDropped.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(separateOverDropped.trimPath(0.0f, 0.0f, 0.0f, tgfx::vector::TrimKind::Continuous,
                                          958) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(separateOverDropped.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Separate,
                                          959) == tgfx::vector::VectorStatus::Ok);
  auto separateOverDroppedResult = separateOverDropped.finish();
  CHECK_TRUE(separateOverDroppedResult.ok());
  if (CHECK_TRUE(separateOverDroppedResult.geometries.size() == 1 &&
                 separateOverDroppedResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *separateOverDroppedResult.geometries[0].geometry;
    CHECK_TRUE(!geometry.isTrimDropped());
    auto path = geometry.pathGeometry();
    CHECK_TRUE(path != nullptr && path->empty());
    CHECK_TRUE(geometry.materialized());
    CHECK_TRUE(!geometry.failed());
    CHECK_TRUE(geometry.isTrimDropped());
  }

  tgfx::vector::VectorContext continuousReversed;
  CHECK_TRUE(continuousReversed.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(continuousReversed.trimPath(0.3f, 0.1f, 0.0f, tgfx::vector::TrimKind::Continuous,
                                         951) == tgfx::vector::VectorStatus::Ok);
  auto continuousReversedResult = continuousReversed.finish();
  if (CHECK_TRUE(continuousReversedResult.geometries.size() == 1 &&
                 continuousReversedResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *continuousReversedResult.geometries[0].geometry;
    const auto bounds = geometry.bounds();
    CHECK_TRUE(NearlyEquals(bounds.left, 1.0f, 1e-3f));
    CHECK_TRUE(NearlyEquals(bounds.right, 3.0f, 1e-3f));
    auto path = geometry.pathGeometry();
    if (CHECK_TRUE(path != nullptr && path->points.size() == 3)) {
      CHECK_TRUE(NearlyEquals(path->points[0].x, 3.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(path->points[2].x, 1.0f, 1e-3f));
    }
  }

  tgfx::vector::VectorContext fullReversed;
  CHECK_TRUE(fullReversed.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(fullReversed.trimPath(1.0f, 0.0f, 0.0f, tgfx::vector::TrimKind::Continuous, 952) ==
             tgfx::vector::VectorStatus::Ok);
  auto fullReversedResult = fullReversed.finish();
  if (CHECK_TRUE(fullReversedResult.geometries.size() == 1 &&
                 fullReversedResult.geometries[0].geometry != nullptr)) {
    auto path = fullReversedResult.geometries[0].geometry->pathGeometry();
    if (CHECK_TRUE(path != nullptr && path->points.size() == 3)) {
      CHECK_TRUE(NearlyEquals(path->points[0].x, 10.0f, 1e-3f));
      CHECK_TRUE(NearlyEquals(path->points[2].x, 0.0f, 1e-3f));
    }
  }

  tgfx::vector::VectorContext invalidTrim;
  CHECK_TRUE(invalidTrim.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(invalidTrim.trimPath(std::numeric_limits<float>::quiet_NaN(), 0.5f, 0.0f,
                                  tgfx::vector::TrimKind::Separate,
                                  1) == tgfx::vector::VectorStatus::InvalidInput);
  CHECK_TRUE(invalidTrim.trimPath(0.0f, 0.5f, std::numeric_limits<float>::infinity(),
                                  tgfx::vector::TrimKind::Separate,
                                  2) == tgfx::vector::VectorStatus::InvalidInput);
  CHECK_TRUE(invalidTrim.status() == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(invalidTrim.trimPath(0.0f, 1.0f, 0.0f, tgfx::vector::TrimKind::Separate, 3) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(invalidTrim.trimPath(0.0f, 1.5f, 0.0f, tgfx::vector::TrimKind::Continuous, 4) ==
             tgfx::vector::VectorStatus::Ok);
  auto invalidTrimResult = invalidTrim.finish();
  CHECK_TRUE(invalidTrimResult.ok());
  if (CHECK_TRUE(invalidTrimResult.geometries.size() == 1 &&
                 invalidTrimResult.geometries[0].geometry != nullptr)) {
    CHECK_TRUE(invalidTrimResult.geometries[0].geometry->trimIds().empty());
    CHECK_TRUE(
        NearlyEquals(invalidTrimResult.geometries[0].geometry->bounds().right, 10.0f, 1e-3f));
  }

  tgfx::vector::VectorContext noGeometry;
  CHECK_TRUE(noGeometry.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Separate, 1) ==
             tgfx::vector::VectorStatus::Ok);

  PolystarGeometry broken = {};
  broken.pointCount = 4.0f;
  broken.outerRadius = 1e38f;
  broken.innerRadius = 5.0f;
  broken.outerRoundness = 1e38f;
  broken.innerRoundness = 1e38f;

  tgfx::vector::VectorContext failedContinuous;
  CHECK_TRUE(failedContinuous.addPolystar(broken, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(failedContinuous.addGeometry(line, identity, 2) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(failedContinuous.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Continuous, 960) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(failedContinuous.status() == tgfx::vector::VectorStatus::Ok);
  auto failedContinuousResult = failedContinuous.finish();
  CHECK_TRUE(failedContinuousResult.ok());
  if (CHECK_TRUE(failedContinuousResult.geometries.size() == 2)) {
    const auto& first = failedContinuousResult.geometries[0].geometry;
    const auto& second = failedContinuousResult.geometries[1].geometry;
    if (CHECK_TRUE(first != nullptr && second != nullptr)) {
      CHECK_TRUE(first->trimIds().size() == 1 && first->trimIds()[0] == 960);
      CHECK_TRUE(second->trimIds().size() == 1 && second->trimIds()[0] == 960);
      CHECK_TRUE(!first->materialized());
      CHECK_TRUE(first->failed());
      CHECK_TRUE(!first->materialized());
      CHECK_TRUE(first->fillType() == FillRule::Winding);
      CHECK_TRUE(first->pathGeometry() == nullptr);
      CHECK_TRUE(first->materialized());
      const auto firstBounds = first->bounds();
      CHECK_TRUE(firstBounds.left == 0.0f && firstBounds.top == 0.0f && firstBounds.right == 0.0f &&
                 firstBounds.bottom == 0.0f);
      CHECK_TRUE(!second->materialized());
      CHECK_TRUE(second->failed());
      CHECK_TRUE(!second->materialized());
      CHECK_TRUE(second->pathGeometry() == nullptr);
      CHECK_TRUE(second->materialized());
      const auto secondBounds = second->bounds();
      CHECK_TRUE(secondBounds.left == 0.0f && secondBounds.top == 0.0f &&
                 secondBounds.right == 0.0f && secondBounds.bottom == 0.0f);
    }
  }

  tgfx::vector::VectorContext failedSeparate;
  CHECK_TRUE(failedSeparate.addPolystar(broken, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(failedSeparate.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Separate, 961) ==
             tgfx::vector::VectorStatus::Ok);
  auto failedSeparateResult = failedSeparate.finish();
  if (CHECK_TRUE(failedSeparateResult.geometries.size() == 1 &&
                 failedSeparateResult.geometries[0].geometry != nullptr)) {
    const auto& geometry = *failedSeparateResult.geometries[0].geometry;
    CHECK_TRUE(geometry.trimIds().size() == 1 && geometry.trimIds()[0] == 961);
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(geometry.failed());
    CHECK_TRUE(!geometry.materialized());
    CHECK_TRUE(geometry.pathGeometry() == nullptr);
    CHECK_TRUE(geometry.materialized());
  }

  tgfx::vector::VectorContext depthContext;
  CHECK_TRUE(depthContext.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  for (size_t depth = 0; depth < MaxVectorScopeDepth; ++depth) {
    CHECK_TRUE(depthContext.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Separate,
                                     2000 + depth) == tgfx::vector::VectorStatus::Ok);
  }
  CHECK_TRUE(depthContext.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Separate, 3000) ==
             tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(depthContext.status() == tgfx::vector::VectorStatus::BudgetExceeded);
  auto depthResult = depthContext.finish();
  CHECK_TRUE(depthResult.status == tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(depthResult.geometries.empty());

  tgfx::vector::VectorBudget continuousBudget = {};
  continuousBudget.maxSlotCount = 1;
  continuousBudget.maxGeometryPointCount = 100;
  tgfx::vector::VectorContext budgetContinuous(continuousBudget);
  CHECK_TRUE(budgetContinuous.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(budgetContinuous.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Continuous, 962) ==
             tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(budgetContinuous.status() == tgfx::vector::VectorStatus::BudgetExceeded);
  auto budgetContinuousResult = budgetContinuous.finish();
  CHECK_TRUE(budgetContinuousResult.status == tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(budgetContinuousResult.geometries.empty());

  tgfx::vector::VectorContext continuousDepth;
  CHECK_TRUE(continuousDepth.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  for (size_t depth = 0; depth < MaxVectorScopeDepth; ++depth) {
    CHECK_TRUE(continuousDepth.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Continuous,
                                        5000 + depth) == tgfx::vector::VectorStatus::Ok);
  }
  CHECK_TRUE(continuousDepth.trimPath(0.0f, 0.5f, 0.0f, tgfx::vector::TrimKind::Continuous, 6000) ==
             tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(continuousDepth.status() == tgfx::vector::VectorStatus::BudgetExceeded);
  auto continuousDepthResult = continuousDepth.finish();
  CHECK_TRUE(continuousDepthResult.status == tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(continuousDepthResult.geometries.empty());
}

void TestVectorContextRepeater() {
  const tgfx::vector::Matrix identity = {};
  const PathGeometry line = MakeLinePath(10.0f);
  const auto values = MakeRepeaterValues(2.5f, 100.0f, 0.0f);

  tgfx::vector::VectorContext context;
  CHECK_TRUE(context.addGeometry(line, MakeTranslate(10.0f, 0.0f), 1) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(context.addFill(MakeFillToken(50, 0.9f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(context.repeat(values, RepeaterOrder::BelowOriginal, 7) ==
             tgfx::vector::VectorStatus::Ok);
  auto result = context.finish();
  CHECK_TRUE(result.ok());
  if (CHECK_TRUE(result.geometries.size() == 3 && result.paints.size() == 3)) {
    const size_t expectedCopies[3] = {2, 1, 0};
    const float expectedTranslations[3] = {210.0f, 110.0f, 10.0f};
    const float expectedAlphas[3] = {0.15f, 0.6f, 0.9f};
    for (size_t index = 0; index < 3; ++index) {
      const auto& entry = result.geometries[index];
      CHECK_TRUE(entry.geometry != nullptr && entry.geometry->sourceId() == 1);
      CHECK_TRUE(MatricesNearlyEqual(entry.matrix, MakeTranslate(expectedTranslations[index], 0.0f),
                                     1e-3f));
      if (CHECK_TRUE(entry.copies.size() == 1)) {
        CHECK_TRUE(entry.copies[0].repeaterId == 7);
        CHECK_TRUE(entry.copies[0].copyIndex == expectedCopies[index]);
      }
      const auto& paint = result.paints[index];
      CHECK_TRUE(paint.paint.sourceId == 50);
      CHECK_TRUE(NearlyEquals(paint.alpha, expectedAlphas[index], 1e-4f));
      if (CHECK_TRUE(paint.bindings.size() == 1)) {
        CHECK_TRUE(paint.bindings[0].slotId == entry.slotId);
        CHECK_TRUE(
            MatricesNearlyEqual(paint.bindings[0].capturedMatrix, MakeTranslate(10.0f, 0.0f)));
        CHECK_TRUE(MatricesNearlyEqual(paint.bindings[0].finalMatrix, entry.matrix, 1e-3f));
      }
    }
    CHECK_TRUE(result.geometries[0].geometry.get() == result.geometries[1].geometry.get());
    CHECK_TRUE(result.geometries[1].geometry.get() == result.geometries[2].geometry.get());
    CHECK_TRUE(result.unboundGeometryIndices.empty());
  }

  tgfx::vector::VectorContext ascending;
  CHECK_TRUE(ascending.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(ascending.addFill(MakeFillToken(51, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(ascending.repeat(MakeRepeaterValues(2.0f, 50.0f, 0.0f), RepeaterOrder::AboveOriginal,
                              8) == tgfx::vector::VectorStatus::Ok);
  auto ascendingResult = ascending.finish();
  if (CHECK_TRUE(ascendingResult.geometries.size() == 2 && ascendingResult.paints.size() == 2)) {
    CHECK_TRUE(ascendingResult.geometries[0].copies.size() == 1 &&
               ascendingResult.geometries[0].copies[0].copyIndex == 0);
    CHECK_TRUE(ascendingResult.geometries[1].copies.size() == 1 &&
               ascendingResult.geometries[1].copies[0].copyIndex == 1);
    CHECK_TRUE(MatricesNearlyEqual(ascendingResult.geometries[0].matrix, identity));
    CHECK_TRUE(MatricesNearlyEqual(ascendingResult.geometries[1].matrix, MakeTranslate(50.0f, 0.0f),
                                   1e-3f));
    CHECK_TRUE(NearlyEquals(ascendingResult.paints[0].alpha, 1.0f));
    CHECK_TRUE(NearlyEquals(ascendingResult.paints[1].alpha, 0.5f));
  }

  tgfx::vector::VectorContext zero;
  CHECK_TRUE(zero.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(zero.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(zero.repeat(MakeRepeaterValues(0.0f, 10.0f, 0.0f), RepeaterOrder::BelowOriginal, 9) ==
             tgfx::vector::VectorStatus::Ok);
  auto zeroResult = zero.finish();
  CHECK_TRUE(zeroResult.ok() && zeroResult.geometries.empty() && zeroResult.paints.empty());
  CHECK_TRUE(zeroResult.unboundGeometryIndices.empty());

  tgfx::vector::VectorContext negative;
  CHECK_TRUE(negative.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(negative.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(negative.repeat(MakeRepeaterValues(-2.0f, 10.0f, 0.0f), RepeaterOrder::BelowOriginal,
                             9) == tgfx::vector::VectorStatus::Ok);
  auto negativeResult = negative.finish();
  CHECK_TRUE(negativeResult.ok());
  CHECK_TRUE(negativeResult.geometries.size() == 1 && negativeResult.paints.size() == 1);

  tgfx::vector::VectorContext invalid;
  CHECK_TRUE(invalid.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(invalid.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  auto badValues = MakeRepeaterValues(2.0f, 10.0f, 1.0f);
  badValues.positionX = std::numeric_limits<float>::quiet_NaN();
  CHECK_TRUE(invalid.repeat(badValues, RepeaterOrder::BelowOriginal, 9) ==
             tgfx::vector::VectorStatus::InvalidInput);
  badValues = MakeRepeaterValues(2.0f, 10.0f, 1.0f);
  badValues.copies = std::numeric_limits<float>::quiet_NaN();
  CHECK_TRUE(invalid.repeat(badValues, RepeaterOrder::BelowOriginal, 9) ==
             tgfx::vector::VectorStatus::InvalidInput);
  CHECK_TRUE(invalid.status() == tgfx::vector::VectorStatus::Ok);
  auto invalidResult = invalid.finish();
  CHECK_TRUE(invalidResult.ok());
  CHECK_TRUE(invalidResult.geometries.size() == 1 && invalidResult.paints.size() == 1);

  tgfx::vector::VectorContext overflow;
  CHECK_TRUE(overflow.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(overflow.repeat(MakeRepeaterValues(3000000000.0f, 10.0f, 1.0f),
                             RepeaterOrder::BelowOriginal,
                             9) == tgfx::vector::VectorStatus::SizeOverflow);
  CHECK_TRUE(overflow.status() == tgfx::vector::VectorStatus::SizeOverflow);
  auto overflowResult = overflow.finish();
  CHECK_TRUE(overflowResult.status == tgfx::vector::VectorStatus::SizeOverflow);
  CHECK_TRUE(overflowResult.geometries.empty() && overflowResult.paints.empty());

  tgfx::vector::VectorBudget budget = {};
  budget.maxSlotCount = 3;
  budget.maxPaintCount = 10;
  budget.maxBindingCount = 10;
  budget.maxGeometryPointCount = 100;
  tgfx::vector::VectorContext bounded(budget);
  CHECK_TRUE(bounded.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(bounded.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(bounded.repeat(MakeRepeaterValues(3.0f, 10.0f, 1.0f), RepeaterOrder::BelowOriginal,
                            1) == tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(bounded.status() == tgfx::vector::VectorStatus::BudgetExceeded);
  auto boundedResult = bounded.finish();
  CHECK_TRUE(boundedResult.status == tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(boundedResult.geometries.empty());

  tgfx::vector::VectorContext chained;
  CHECK_TRUE(chained.addGeometry(line, MakeTranslate(1.0f, 0.0f), 1) ==
             tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(chained.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(chained.repeat(MakeRepeaterValues(2.0f, 10.0f, 1.0f), RepeaterOrder::AboveOriginal,
                            100) == tgfx::vector::VectorStatus::Ok);
  auto secondValues = MakeRepeaterValues(1.0f, 100.0f, 1.0f);
  secondValues.offset = 1.0f;
  CHECK_TRUE(chained.repeat(secondValues, RepeaterOrder::AboveOriginal, 200) ==
             tgfx::vector::VectorStatus::Ok);
  auto chainedResult = chained.finish();
  CHECK_TRUE(chainedResult.ok());
  if (CHECK_TRUE(chainedResult.geometries.size() == 2 && chainedResult.paints.size() == 2)) {
    for (size_t index = 0; index < 2; ++index) {
      const auto& entry = chainedResult.geometries[index];
      CHECK_TRUE(MatricesNearlyEqual(entry.matrix,
                                     MakeTranslate(index == 0 ? 101.0f : 111.0f, 0.0f), 1e-3f));
      if (CHECK_TRUE(entry.copies.size() == 2)) {
        CHECK_TRUE(entry.copies[0].repeaterId == 200 && entry.copies[0].copyIndex == 0);
        CHECK_TRUE(entry.copies[1].repeaterId == 100 && entry.copies[1].copyIndex == index);
      }
      if (CHECK_TRUE(chainedResult.paints[index].bindings.size() == 1)) {
        CHECK_TRUE(MatricesNearlyEqual(chainedResult.paints[index].bindings[0].capturedMatrix,
                                       MakeTranslate(1.0f, 0.0f)));
      }
    }
  }

  tgfx::vector::VectorContext chainDepth;
  CHECK_TRUE(chainDepth.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(chainDepth.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  for (size_t depth = 0; depth < MaxVectorScopeDepth; ++depth) {
    CHECK_TRUE(chainDepth.repeat(MakeRepeaterValues(1.0f, 0.0f, 1.0f), RepeaterOrder::AboveOriginal,
                                 4000 + depth) == tgfx::vector::VectorStatus::Ok);
  }
  CHECK_TRUE(chainDepth.repeat(MakeRepeaterValues(1.0f, 0.0f, 1.0f), RepeaterOrder::AboveOriginal,
                               5000) == tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(chainDepth.status() == tgfx::vector::VectorStatus::BudgetExceeded);
  auto chainDepthResult = chainDepth.finish();
  CHECK_TRUE(chainDepthResult.status == tgfx::vector::VectorStatus::BudgetExceeded);
}

void TestVectorContextValidationAndBudget() {
  const tgfx::vector::Matrix identity = {};
  const PathGeometry line = MakeLinePath(10.0f);

  tgfx::vector::VectorContext unbalanced;
  CHECK_TRUE(unbalanced.endGroup() == tgfx::vector::VectorStatus::InvalidGroup);
  CHECK_TRUE(unbalanced.status() == tgfx::vector::VectorStatus::InvalidGroup);
  CHECK_TRUE(unbalanced.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::InvalidGroup);
  auto unbalancedResult = unbalanced.finish();
  CHECK_TRUE(unbalancedResult.status == tgfx::vector::VectorStatus::InvalidGroup);
  CHECK_TRUE(unbalancedResult.geometries.empty());

  tgfx::vector::VectorContext open;
  CHECK_TRUE(open.beginGroup(identity, 1.0f) == tgfx::vector::VectorStatus::Ok);
  auto openResult = open.finish();
  CHECK_TRUE(openResult.status == tgfx::vector::VectorStatus::InvalidGroup);
  CHECK_TRUE(openResult.geometries.empty());

  tgfx::vector::VectorContext filters;
  CHECK_TRUE(filters.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(filters.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  tgfx::vector::PaintToken zeroStroke = {};
  zeroStroke.sourceId = 2;
  zeroStroke.kind = tgfx::vector::PaintKind::Stroke;
  zeroStroke.strokeWidth = 0.0f;
  CHECK_TRUE(filters.addFill(zeroStroke) == tgfx::vector::VectorStatus::Ok);
  tgfx::vector::PaintToken badStroke = zeroStroke;
  badStroke.strokeWidth = std::numeric_limits<float>::quiet_NaN();
  CHECK_TRUE(filters.addFill(badStroke) == tgfx::vector::VectorStatus::InvalidInput);
  tgfx::vector::PaintToken badAlpha = MakeFillToken(3, 1.0f);
  badAlpha.alpha = std::numeric_limits<float>::infinity();
  CHECK_TRUE(filters.addFill(badAlpha) == tgfx::vector::VectorStatus::InvalidInput);
  tgfx::vector::Matrix badMatrix = identity;
  badMatrix.scaleX = std::numeric_limits<float>::quiet_NaN();
  CHECK_TRUE(filters.beginGroup(badMatrix, 1.0f) == tgfx::vector::VectorStatus::InvalidInput);
  CHECK_TRUE(filters.beginGroup(identity, std::numeric_limits<float>::infinity()) ==
             tgfx::vector::VectorStatus::InvalidInput);
  CHECK_TRUE(filters.status() == tgfx::vector::VectorStatus::Ok);
  auto filterResult = filters.finish();
  CHECK_TRUE(filterResult.ok());
  CHECK_TRUE(filterResult.paints.empty());
  CHECK_TRUE(filterResult.geometries.size() == 1);
  CHECK_TRUE(filterResult.unboundGeometryIndices.size() == 1);

  tgfx::vector::VectorBudget pointBudget = {};
  pointBudget.maxGeometryPointCount = 2;
  tgfx::vector::VectorContext overPoints(pointBudget);
  CHECK_TRUE(overPoints.addGeometry(line, identity, 1) ==
             tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(overPoints.status() == tgfx::vector::VectorStatus::BudgetExceeded);
  auto overPointsResult = overPoints.finish();
  CHECK_TRUE(overPointsResult.status == tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(overPointsResult.geometries.empty());

  tgfx::vector::VectorBudget slotBudget = {};
  slotBudget.maxSlotCount = 1;
  slotBudget.maxGeometryPointCount = 100;
  tgfx::vector::VectorContext overSlots(slotBudget);
  CHECK_TRUE(overSlots.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(overSlots.addGeometry(line, identity, 2) ==
             tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(overSlots.status() == tgfx::vector::VectorStatus::BudgetExceeded);

  tgfx::vector::VectorBudget bindingBudget = {};
  bindingBudget.maxSlotCount = 10;
  bindingBudget.maxGeometryPointCount = 100;
  bindingBudget.maxPaintCount = 10;
  bindingBudget.maxBindingCount = 1;
  tgfx::vector::VectorContext overBindings(bindingBudget);
  CHECK_TRUE(overBindings.addGeometry(line, identity, 1) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(overBindings.addFill(MakeFillToken(1, 1.0f)) == tgfx::vector::VectorStatus::Ok);
  CHECK_TRUE(overBindings.addFill(MakeFillToken(2, 1.0f)) ==
             tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(overBindings.status() == tgfx::vector::VectorStatus::BudgetExceeded);

  tgfx::vector::VectorBudget polystarBudget = {};
  polystarBudget.maxGeometryPointCount = 16;
  tgfx::vector::VectorContext overPointsStar(polystarBudget);
  PolystarGeometry star = {};
  star.pointCount = 4.0f;
  star.outerRadius = 10.0f;
  star.innerRadius = 5.0f;
  CHECK_TRUE(overPointsStar.addPolystar(star, identity, 1) ==
             tgfx::vector::VectorStatus::BudgetExceeded);
  CHECK_TRUE(overPointsStar.status() == tgfx::vector::VectorStatus::BudgetExceeded);

  tgfx::vector::VectorContext depthContext;
  for (size_t depth = 0; depth < MaxVectorScopeDepth; ++depth) {
    CHECK_TRUE(depthContext.beginGroup(identity, 1.0f) == tgfx::vector::VectorStatus::Ok);
  }
  CHECK_TRUE(depthContext.beginGroup(identity, 1.0f) ==
             tgfx::vector::VectorStatus::GroupDepthExceeded);
  CHECK_TRUE(depthContext.status() == tgfx::vector::VectorStatus::GroupDepthExceeded);
  auto depthResult = depthContext.finish();
  CHECK_TRUE(depthResult.status == tgfx::vector::VectorStatus::GroupDepthExceeded);
  CHECK_TRUE(depthResult.geometries.empty());
}

}  // namespace

int RunTests() {
  TestPathGeometryBasics();
  TestNormalizeRRectRadii();
  TestBuildRectangleOutline();
  TestResolveEllipseExtent();
  TestBuildEllipseOutline();
  TestResolveDashPattern();
  TestPlanStrokeAlignment();
  TestMeasureTrimLength();
  TestClassifyTrimRange();
  TestTrimPathByLength();
  TestPlanContinuousTrim();
  TestApplyContinuousTrimHost();
  TestPolystarFractionalReversedStar();
  TestPolystarForceCurves();
  TestPolystarDegenerate();
  TestRepeaterDrawOrder();
  TestRepeaterFractionalCopies();
  TestRepeaterAnchorTransform();
  TestRepeaterZeroNegativeNonFinite();
  TestVisitRepeaterCopiesHost();
  TestTextPathForceAlignment();
  TestTextPathClosedWrapAndOpenExtrapolation();
  TestTextPathNonUnitParentInverse();
  TestTextPathValidation();
  TestVectorScopeCaptureSelectionAndPostCaptureSnapshot();
  TestVectorScopeGroupCloseTransformsLiveMatrixAndChildAlphaOnly();
  TestVectorScopeMergeSelectsInOrderClearsPaintAndKeepsEmptyScopes();
  TestVectorScopeMergeRejectsDeepNestedGroupsAtomically();
  TestVectorMatrixCompose();
  TestVectorGeometryValidationAndMaterialization();
  TestVectorPolystarMaterialization();
  TestVectorContextCaptureAndGroup();
  TestVectorContextTrim();
  TestVectorContextRepeater();
  TestVectorContextValidationAndBudget();
  if (gFailureCount != 0) {
    std::fprintf(stderr, "tgfx-vector-test: %d of %d checks failed\n", gFailureCount, gCheckCount);
    return 1;
  }
  std::printf("tgfx-vector-test: %d checks passed\n", gCheckCount);
  return 0;
}

}  // namespace tgfx::evaluation

int main() {
  return tgfx::evaluation::RunTests();
}
