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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "GlassHeightField.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <list>
#include <vector>
#include "gpu/DrawingManager.h"
#include "gpu/ProxyProvider.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "layers/processors/GlassHeightFieldBlurFragmentProcessor.h"
#include "layers/processors/GlassHeightFieldFragmentProcessor.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/SamplingOptions.h"
#include "tgfx/gpu/Context.h"

namespace tgfx {
namespace {

std::shared_ptr<RenderTargetProxy> MakeFieldTarget(Context* context, int width, int height) {
  return RenderTargetProxy::Make(context, width, height, false, 1, false, ImageOrigin::TopLeft,
                                 BackingFit::Exact);
}

PlacementPtr<FragmentProcessor> MakeCoverageProcessor(Context* context,
                                                      const std::shared_ptr<Image>& coverage,
                                                      const Matrix& matrix, int outputWidth,
                                                      int outputHeight) {
  SamplingArgs samplingArgs = {TileMode::Decal, TileMode::Decal,
                               SamplingOptions(FilterMode::Nearest), SrcRectConstraint::Fast};
  FPArgs sourceArgs = FPArgs(
      context, 0, Rect::MakeWH(static_cast<float>(outputWidth), static_cast<float>(outputHeight)));
  return FragmentProcessor::Make(coverage, sourceArgs, samplingArgs, &matrix);
}

PlacementPtr<FragmentProcessor> MakeSeedProcessor(Context* context,
                                                  const std::shared_ptr<Image>& coverage,
                                                  const Matrix& matrix, int outputWidth,
                                                  int outputHeight,
                                                  const GlassHeightFieldProcessorParams& params) {
  auto allocator = context->drawingAllocator();
  std::array<PlacementPtr<FragmentProcessor>, 9> coverageProcessors = {};
  for (auto& coverageProcessor : coverageProcessors) {
    coverageProcessor = MakeCoverageProcessor(context, coverage, matrix, outputWidth, outputHeight);
  }
  return MakeGlassHeightFieldSeedProcessor(allocator, std::move(coverageProcessors), params);
}

PlacementPtr<FragmentProcessor> MakeJumpProcessor(Context* context,
                                                  const std::shared_ptr<TextureProxy>& seeds,
                                                  const GlassHeightFieldProcessorParams& params) {
  auto allocator = context->drawingAllocator();
  SamplingArgs samplingArgs = {TileMode::Decal, TileMode::Decal,
                               SamplingOptions(FilterMode::Nearest), SrcRectConstraint::Fast};
  std::array<PlacementPtr<FragmentProcessor>, 9> seedProcessors = {};
  for (auto& seedProcessor : seedProcessors) {
    seedProcessor = TiledTextureEffect::Make(allocator, seeds, samplingArgs, nullptr, false);
  }
  return MakeGlassHeightFieldJumpProcessor(allocator, std::move(seedProcessors), params);
}

PlacementPtr<FragmentProcessor> MakeResolveProcessor(
    Context* context, const std::shared_ptr<TextureProxy>& seeds,
    const std::shared_ptr<Image>& coverage, const Matrix& matrix, int outputWidth, int outputHeight,
    const GlassHeightFieldProcessorParams& params) {
  auto allocator = context->drawingAllocator();
  SamplingArgs samplingArgs = {TileMode::Decal, TileMode::Decal,
                               SamplingOptions(FilterMode::Nearest), SrcRectConstraint::Fast};
  auto seedProcessor = TiledTextureEffect::Make(allocator, seeds, samplingArgs, nullptr, false);
  auto coverageProcessor =
      MakeCoverageProcessor(context, coverage, matrix, outputWidth, outputHeight);
  return MakeGlassHeightFieldResolveProcessor(allocator, std::move(seedProcessor),
                                              std::move(coverageProcessor), params);
}

int InitialJumpStep(int width, int height) {
  int maxDimension = std::max(width, height);
  int step = 1;
  while (step * 2 < maxDimension) {
    step *= 2;
  }
  return step;
}

Point ClosestPointOnSegment(const Point& point, const Point& start, const Point& end) {
  Point segment = {end.x - start.x, end.y - start.y};
  auto lengthSquared = segment.x * segment.x + segment.y * segment.y;
  auto projection =
      lengthSquared > 0.0f
          ? ((point.x - start.x) * segment.x + (point.y - start.y) * segment.y) / lengthSquared
          : 0.0f;
  projection = std::clamp(projection, 0.0f, 1.0f);
  return {start.x + segment.x * projection, start.y + segment.y * projection};
}

float DistanceSquaredToSegment(const Point& point, const Point& start, const Point& end,
                               const Point& pixelToLayer) {
  auto closest = ClosestPointOnSegment(point, start, end);
  auto deltaX = (closest.x - point.x) * pixelToLayer.x;
  auto deltaY = (closest.y - point.y) * pixelToLayer.y;
  return deltaX * deltaX + deltaY * deltaY;
}

uint32_t PackSeedUV(const Point& uv) {
  auto encode = [](float value) {
    value = std::clamp(value, 1.0f / 65535.0f, 1.0f - 1.0f / 65535.0f);
    auto high = value - std::floor(value);
    auto scaled = 255.0f * value;
    auto low = scaled - std::floor(scaled);
    high -= low / 255.0f;
    return std::array<uint8_t, 2>{
        static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(high * 255.0f)), 0, 255)),
        static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(low * 255.0f)), 0, 255))};
  };
  auto encodedX = encode(uv.x);
  auto encodedY = encode(uv.y);
  return static_cast<uint32_t>(encodedX[0]) | (static_cast<uint32_t>(encodedX[1]) << 8) |
         (static_cast<uint32_t>(encodedY[0]) << 16) | (static_cast<uint32_t>(encodedY[1]) << 24);
}

// The exact seed reads the path itself, so its boundary does not inherit the A8 threshold of the
// raster coverage. Curves are subdivided at about one grid texel, which keeps the chord error far
// below the sub-texel precision the seed needs.
static constexpr float SeedCurveStepTexels = 1.0f;
static constexpr int MaxSeedCurveSteps = 256;

struct SeedEdge {
  Point start = {};
  Point end = {};
};

// A point where a scanline meets the boundary. The direction is the winding step of the edge.
struct SeedCrossing {
  float position = 0.0f;
  int direction = 0;
};

// The flattened edges bucketed by the integer rows they span, so one scanline only visits the
// edges of its own row instead of the whole path.
struct SeedRowIndex {
  int firstRow = 0;
  std::vector<std::vector<SeedEdge>> rows = {};
};

struct SeedCellSegment {
  Point start = {};
  Point end = {};
};

struct SeedCellBoundary {
  std::array<SeedCellSegment, 2> segments = {};
  size_t count = 0;
};

float SeedControlPolygonLength(const Point* points, int count) {
  float length = 0.0f;
  for (int index = 1; index < count; index++) {
    length +=
        std::hypot(points[index].x - points[index - 1].x, points[index].y - points[index - 1].y);
  }
  return length;
}

int SeedCurveSteps(const Point* points, int count) {
  auto steps =
      static_cast<int>(std::ceil(SeedControlPolygonLength(points, count) / SeedCurveStepTexels));
  return std::clamp(steps, 2, MaxSeedCurveSteps);
}

void AppendQuadSeedEdges(std::vector<SeedEdge>* edges, const Point* points) {
  auto steps = SeedCurveSteps(points, 3);
  auto previous = points[0];
  for (int step = 1; step <= steps; step++) {
    auto t = static_cast<float>(step) / static_cast<float>(steps);
    auto u = 1.0f - t;
    Point next = {u * u * points[0].x + 2.0f * u * t * points[1].x + t * t * points[2].x,
                  u * u * points[0].y + 2.0f * u * t * points[1].y + t * t * points[2].y};
    edges->push_back({previous, next});
    previous = next;
  }
}

void AppendConicSeedEdges(std::vector<SeedEdge>* edges, const Point* points, float weight) {
  auto steps = SeedCurveSteps(points, 3);
  auto previous = points[0];
  for (int step = 1; step <= steps; step++) {
    auto t = static_cast<float>(step) / static_cast<float>(steps);
    auto u = 1.0f - t;
    auto weight0 = u * u;
    auto weight1 = 2.0f * u * t * weight;
    auto weight2 = t * t;
    auto denominator = weight0 + weight1 + weight2;
    Point next = {
        (weight0 * points[0].x + weight1 * points[1].x + weight2 * points[2].x) / denominator,
        (weight0 * points[0].y + weight1 * points[1].y + weight2 * points[2].y) / denominator};
    edges->push_back({previous, next});
    previous = next;
  }
}

void AppendCubicSeedEdges(std::vector<SeedEdge>* edges, const Point* points) {
  auto steps = SeedCurveSteps(points, 4);
  auto previous = points[0];
  for (int step = 1; step <= steps; step++) {
    auto t = static_cast<float>(step) / static_cast<float>(steps);
    auto u = 1.0f - t;
    auto weight0 = u * u * u;
    auto weight1 = 3.0f * u * u * t;
    auto weight2 = 3.0f * u * t * t;
    auto weight3 = t * t * t;
    Point next = {weight0 * points[0].x + weight1 * points[1].x + weight2 * points[2].x +
                      weight3 * points[3].x,
                  weight0 * points[0].y + weight1 * points[1].y + weight2 * points[2].y +
                      weight3 * points[3].y};
    edges->push_back({previous, next});
    previous = next;
  }
}

void AppendClosingSeedEdge(std::vector<SeedEdge>* edges, const Point& current,
                           const Point& contourStart) {
  if (current.x != contourStart.x || current.y != contourStart.y) {
    edges->push_back({current, contourStart});
  }
}

// Fill closes every contour implicitly, so the closing edge of an open contour belongs to the seed.
std::vector<SeedEdge> FlattenSeedPath(const Path& path) {
  std::vector<SeedEdge> edges = {};
  Point contourStart = {};
  Point current = {};
  for (const auto& segment : path) {
    switch (segment.verb) {
      case PathVerb::Move:
        AppendClosingSeedEdge(&edges, current, contourStart);
        contourStart = segment.points[0];
        current = contourStart;
        break;
      case PathVerb::Line:
        edges.push_back({segment.points[0], segment.points[1]});
        current = segment.points[1];
        break;
      case PathVerb::Quad:
        AppendQuadSeedEdges(&edges, segment.points);
        current = segment.points[2];
        break;
      case PathVerb::Conic:
        AppendConicSeedEdges(&edges, segment.points, segment.conicWeight);
        current = segment.points[2];
        break;
      case PathVerb::Cubic:
        AppendCubicSeedEdges(&edges, segment.points);
        current = segment.points[3];
        break;
      case PathVerb::Close:
        AppendClosingSeedEdge(&edges, current, contourStart);
        current = contourStart;
        break;
      default:
        break;
    }
  }
  AppendClosingSeedEdge(&edges, current, contourStart);
  return edges;
}

std::vector<SeedEdge> SwapSeedEdgeAxes(const std::vector<SeedEdge>& edges) {
  std::vector<SeedEdge> swapped = {};
  swapped.reserve(edges.size());
  for (const auto& edge : edges) {
    swapped.push_back({{edge.start.y, edge.start.x}, {edge.end.y, edge.end.x}});
  }
  return swapped;
}

SeedRowIndex MakeSeedRowIndex(const std::vector<SeedEdge>& edges, int firstRow, int rowCount) {
  SeedRowIndex index = {};
  index.firstRow = firstRow;
  index.rows.resize(static_cast<size_t>(rowCount));
  auto lastRow = firstRow + rowCount - 1;
  for (const auto& edge : edges) {
    auto low = std::min(edge.start.y, edge.end.y);
    auto high = std::max(edge.start.y, edge.end.y);
    auto first = std::max(firstRow, static_cast<int>(std::floor(low)));
    auto last = std::min(lastRow, static_cast<int>(std::floor(high)));
    for (auto row = first; row <= last; row++) {
      index.rows[static_cast<size_t>(row - firstRow)].push_back(edge);
    }
  }
  return index;
}

bool SeedCrossingBefore(const SeedCrossing& first, const SeedCrossing& second) {
  return first.position < second.position;
}

bool SeedValueBeforeCrossing(float value, const SeedCrossing& crossing) {
  return value < crossing.position;
}

// Writes the crossings of the scanline at lineCoordinate along the bucketed axis, sorted by their
// position along the other axis. Edges that touch the line only at an endpoint count on one side.
void CollectSeedCrossings(const SeedRowIndex& index, float lineCoordinate,
                          std::vector<SeedCrossing>* crossings) {
  crossings->clear();
  auto row = static_cast<int>(std::floor(lineCoordinate)) - index.firstRow;
  if (row < 0 || row >= static_cast<int>(index.rows.size())) {
    return;
  }
  for (const auto& edge : index.rows[static_cast<size_t>(row)]) {
    if ((edge.start.y <= lineCoordinate) == (edge.end.y <= lineCoordinate)) {
      continue;
    }
    auto t = (lineCoordinate - edge.start.y) / (edge.end.y - edge.start.y);
    auto position = edge.start.x + t * (edge.end.x - edge.start.x);
    crossings->push_back({position, edge.end.y > edge.start.y ? 1 : -1});
  }
  std::sort(crossings->begin(), crossings->end(), SeedCrossingBefore);
}

// Returns the first crossing strictly between from and to. The midpoint is only a fallback for a
// numerical case where the sign change has no crossing inside its own interval.
float FindSeedCrossing(const std::vector<SeedCrossing>& crossings, float from, float to) {
  auto it = std::upper_bound(crossings.begin(), crossings.end(), from, SeedValueBeforeCrossing);
  if (it != crossings.end() && it->position < to) {
    return it->position;
  }
  return (from + to) * 0.5f;
}

float SampleCoordinate(float origin, int localIndex) {
  return origin + static_cast<float>(localIndex) + 0.5f;
}

// Boundary samples of a path on the seed grid. Samples sit at texel centers and cover one extra row
// and column on each side, and cells sit between them. Every boundary crossing is read from the
// sorted crossings of its grid line, so the seed never evaluates the path per texel.
class PathSeedGrid {
 public:
  PathSeedGrid(const Path& path, const Rect& bevelRect, int textureWidth, int textureHeight)
      : left(bevelRect.left), top(bevelRect.top), sampleColumns(textureWidth + 2),
        sampleRows(textureHeight + 2), evenOdd(path.getFillType() == PathFillType::EvenOdd) {
    auto edges = FlattenSeedPath(path);
    auto rowFirst = static_cast<int>(std::floor(bevelRect.top)) - 2;
    auto rowCount = static_cast<int>(std::ceil(bevelRect.bottom)) - rowFirst + 2;
    auto columnFirst = static_cast<int>(std::floor(bevelRect.left)) - 2;
    auto columnCount = static_cast<int>(std::ceil(bevelRect.right)) - columnFirst + 2;
    auto rowIndex = MakeSeedRowIndex(edges, rowFirst, rowCount);
    auto columnIndex = MakeSeedRowIndex(SwapSeedEdgeAxes(edges), columnFirst, columnCount);

    rowCrossings.resize(static_cast<size_t>(sampleRows));
    rowWindingPrefix.resize(static_cast<size_t>(sampleRows));
    rowTotalWinding.resize(static_cast<size_t>(sampleRows));
    for (int localY = -1; localY <= textureHeight; localY++) {
      auto& crossings = rowCrossings[static_cast<size_t>(localY + 1)];
      CollectSeedCrossings(rowIndex, SampleCoordinate(top, localY), &crossings);
      BuildWinding(crossings, &rowWindingPrefix[static_cast<size_t>(localY + 1)],
                   &rowTotalWinding[static_cast<size_t>(localY + 1)]);
    }
    columnCrossings.resize(static_cast<size_t>(sampleColumns));
    for (int localX = -1; localX <= textureWidth; localX++) {
      CollectSeedCrossings(columnIndex, SampleCoordinate(left, localX),
                           &columnCrossings[static_cast<size_t>(localX + 1)]);
    }
    centerCrossings.resize(static_cast<size_t>(textureHeight + 1));
    centerWindingPrefix.resize(static_cast<size_t>(textureHeight + 1));
    centerTotalWinding.resize(static_cast<size_t>(textureHeight + 1));
    for (int cellY = -1; cellY < textureHeight; cellY++) {
      auto& crossings = centerCrossings[static_cast<size_t>(cellY + 1)];
      CollectSeedCrossings(rowIndex, SampleCoordinate(top, cellY) + 0.5f, &crossings);
      BuildWinding(crossings, &centerWindingPrefix[static_cast<size_t>(cellY + 1)],
                   &centerTotalWinding[static_cast<size_t>(cellY + 1)]);
    }

    // Only cells that a boundary crossing can touch produce marching-squares segments. Deriving
    // that candidate set from the crossings keeps cell construction proportional to the boundary
    // length instead of the window area.
    cellCandidatesRows.resize(static_cast<size_t>(textureHeight + 1));
    auto addCandidate = [&](int cellY, int cellX) {
      if (cellY < -1 || cellY > textureHeight - 1 || cellX < -1 || cellX > textureWidth - 1) {
        return;
      }
      cellCandidatesRows[static_cast<size_t>(cellY + 1)].push_back(cellX);
    };
    for (int localY = -1; localY <= textureHeight; localY++) {
      for (const auto& crossing : rowCrossings[static_cast<size_t>(localY + 1)]) {
        auto cellX = static_cast<int>(std::floor(crossing.position - left - 0.5f));
        for (int offset = -1; offset <= 1; offset++) {
          addCandidate(localY - 1, cellX + offset);
          addCandidate(localY, cellX + offset);
        }
      }
    }
    for (int localX = -1; localX <= textureWidth; localX++) {
      for (const auto& crossing : columnCrossings[static_cast<size_t>(localX + 1)]) {
        auto cellY = static_cast<int>(std::floor(crossing.position - top - 0.5f));
        for (int offset = -1; offset <= 1; offset++) {
          addCandidate(cellY + offset, localX - 1);
          addCandidate(cellY + offset, localX);
        }
      }
    }
    for (auto& candidates : cellCandidatesRows) {
      std::sort(candidates.begin(), candidates.end());
      candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
    }
  }

  bool insideSample(int localX, int localY) const {
    return InsideAt(rowCrossings[static_cast<size_t>(localY + 1)],
                    rowWindingPrefix[static_cast<size_t>(localY + 1)],
                    rowTotalWinding[static_cast<size_t>(localY + 1)],
                    SampleCoordinate(left, localX));
  }

  bool insideCellCenter(int cellX, int cellY) const {
    return InsideAt(centerCrossings[static_cast<size_t>(cellY + 1)],
                    centerWindingPrefix[static_cast<size_t>(cellY + 1)],
                    centerTotalWinding[static_cast<size_t>(cellY + 1)],
                    SampleCoordinate(left, cellX) + 0.5f);
  }

  const std::vector<int>& cellCandidates(int cellY) const {
    return cellCandidatesRows[static_cast<size_t>(cellY + 1)];
  }

  // The boundary crossing on the sample row localY between the samples of cellX and cellX + 1.
  Point horizontalCrossing(int cellX, int localY) const {
    auto x = FindSeedCrossing(rowCrossings[static_cast<size_t>(localY + 1)],
                              SampleCoordinate(left, cellX), SampleCoordinate(left, cellX + 1));
    return {x, SampleCoordinate(top, localY)};
  }

  // The boundary crossing on the sample column localX between the samples of cellY and cellY + 1.
  Point verticalCrossing(int localX, int cellY) const {
    auto y = FindSeedCrossing(columnCrossings[static_cast<size_t>(localX + 1)],
                              SampleCoordinate(top, cellY), SampleCoordinate(top, cellY + 1));
    return {SampleCoordinate(left, localX), y};
  }

 private:
  static void BuildWinding(const std::vector<SeedCrossing>& crossings, std::vector<int>* prefix,
                           int* total) {
    prefix->resize(crossings.size());
    auto sum = 0;
    for (size_t index = 0; index < crossings.size(); index++) {
      sum += crossings[index].direction;
      (*prefix)[index] = sum;
    }
    *total = sum;
  }

  // A point is inside when the crossings to its right have a nonzero winding, or an odd count for
  // the even-odd rule. Same result as walking the sorted crossings, without materializing a mask.
  bool InsideAt(const std::vector<SeedCrossing>& crossings, const std::vector<int>& prefix,
                int totalWinding, float x) const {
    auto it = std::upper_bound(crossings.begin(), crossings.end(), x, SeedValueBeforeCrossing);
    auto passed = static_cast<size_t>(it - crossings.begin());
    if (evenOdd) {
      return ((crossings.size() - passed) & 1u) != 0;
    }
    auto passedWinding = passed == 0 ? 0 : prefix[passed - 1];
    return totalWinding - passedWinding != 0;
  }

  float left = 0.0f;
  float top = 0.0f;
  int sampleColumns = 0;
  int sampleRows = 0;
  bool evenOdd = false;
  std::vector<std::vector<SeedCrossing>> rowCrossings = {};
  std::vector<std::vector<int>> rowWindingPrefix = {};
  std::vector<int> rowTotalWinding = {};
  std::vector<std::vector<SeedCrossing>> columnCrossings = {};
  std::vector<std::vector<SeedCrossing>> centerCrossings = {};
  std::vector<std::vector<int>> centerWindingPrefix = {};
  std::vector<int> centerTotalWinding = {};
  std::vector<std::vector<int>> cellCandidatesRows = {};
};

void AddSeedCellSegment(SeedCellBoundary* cell, const Point& start, const Point& end) {
  cell->segments[cell->count] = {start, end};
  cell->count++;
}

// The marching-squares segments of the cell whose top-left sample is (cellX, cellY).
SeedCellBoundary MakeSeedCellBoundary(const PathSeedGrid& grid, int cellX, int cellY) {
  auto topLeftInside = grid.insideSample(cellX, cellY);
  auto topRightInside = grid.insideSample(cellX + 1, cellY);
  auto bottomRightInside = grid.insideSample(cellX + 1, cellY + 1);
  auto bottomLeftInside = grid.insideSample(cellX, cellY + 1);
  Point topCrossing = {};
  Point rightCrossing = {};
  Point bottomCrossing = {};
  Point leftCrossing = {};
  if (topLeftInside != topRightInside) {
    topCrossing = grid.horizontalCrossing(cellX, cellY);
  }
  if (topRightInside != bottomRightInside) {
    rightCrossing = grid.verticalCrossing(cellX + 1, cellY);
  }
  if (bottomLeftInside != bottomRightInside) {
    bottomCrossing = grid.horizontalCrossing(cellX, cellY + 1);
  }
  if (topLeftInside != bottomLeftInside) {
    leftCrossing = grid.verticalCrossing(cellX, cellY);
  }
  SeedCellBoundary result = {};
  auto cellIndex = (topLeftInside ? 1 : 0) | (topRightInside ? 2 : 0) |
                   (bottomRightInside ? 4 : 0) | (bottomLeftInside ? 8 : 0);
  switch (cellIndex) {
    case 1:
    case 14:
      AddSeedCellSegment(&result, topCrossing, leftCrossing);
      break;
    case 2:
    case 13:
      AddSeedCellSegment(&result, topCrossing, rightCrossing);
      break;
    case 3:
    case 12:
      AddSeedCellSegment(&result, leftCrossing, rightCrossing);
      break;
    case 4:
    case 11:
      AddSeedCellSegment(&result, rightCrossing, bottomCrossing);
      break;
    case 6:
    case 9:
      AddSeedCellSegment(&result, topCrossing, bottomCrossing);
      break;
    case 7:
      AddSeedCellSegment(&result, leftCrossing, bottomCrossing);
      break;
    case 8:
      AddSeedCellSegment(&result, bottomCrossing, leftCrossing);
      break;
    case 5:
      if (grid.insideCellCenter(cellX, cellY)) {
        AddSeedCellSegment(&result, topCrossing, rightCrossing);
        AddSeedCellSegment(&result, bottomCrossing, leftCrossing);
      } else {
        AddSeedCellSegment(&result, topCrossing, leftCrossing);
        AddSeedCellSegment(&result, bottomCrossing, rightCrossing);
      }
      break;
    case 10:
      if (grid.insideCellCenter(cellX, cellY)) {
        AddSeedCellSegment(&result, topCrossing, leftCrossing);
        AddSeedCellSegment(&result, bottomCrossing, rightCrossing);
      } else {
        AddSeedCellSegment(&result, topCrossing, rightCrossing);
        AddSeedCellSegment(&result, bottomCrossing, leftCrossing);
      }
      break;
    default:
      break;
  }
  return result;
}

// One row of marched cells; index i holds the cell whose left sample is column i - 1. Only the
// candidate cells of the row are evaluated, and only those are cleared before the next rebuild.
struct SeedCellRow {
  std::vector<SeedCellBoundary> cells = {};
  std::vector<int> filled = {};

  void build(const PathSeedGrid& grid, int cellY) {
    for (int cellX : filled) {
      cells[static_cast<size_t>(cellX + 1)] = {};
    }
    filled = grid.cellCandidates(cellY);
    for (int cellX : filled) {
      cells[static_cast<size_t>(cellX + 1)] = MakeSeedCellBoundary(grid, cellX, cellY);
    }
  }
};

std::shared_ptr<Image> MakePathSeedImage(const Path& path, const Rect& bevelRect, int textureWidth,
                                         int textureHeight, const Point& pixelToLayer) {
  if (textureWidth <= 0 || textureHeight <= 0) {
    return nullptr;
  }
  PathSeedGrid grid(path, bevelRect, textureWidth, textureHeight);
  SeedCellRow upperRow = {};
  upperRow.cells.resize(static_cast<size_t>(textureWidth + 1));
  SeedCellRow lowerRow = {};
  lowerRow.cells.resize(static_cast<size_t>(textureWidth + 1));
  upperRow.build(grid, -1);
  lowerRow.build(grid, 0);

  std::vector<uint32_t> pixels(static_cast<size_t>(textureWidth) *
                               static_cast<size_t>(textureHeight));
  std::vector<std::pair<int, int>> bands = {};
  std::vector<std::pair<int, int>> mergedBands = {};
  for (int localY = 0; localY < textureHeight; localY++) {
    auto processTexel = [&](int localX) {
      auto fieldPixel =
          Point{SampleCoordinate(bevelRect.left, localX), SampleCoordinate(bevelRect.top, localY)};
      auto column = static_cast<size_t>(localX);
      const SeedCellBoundary* cells[4] = {&upperRow.cells[column], &upperRow.cells[column + 1],
                                          &lowerRow.cells[column + 1], &lowerRow.cells[column]};
      bool found = false;
      float bestDistanceSquared = std::numeric_limits<float>::max();
      Point bestBoundary = {};
      for (const auto* cell : cells) {
        for (size_t index = 0; index < cell->count; index++) {
          const auto& segment = cell->segments[index];
          auto distanceSquared =
              DistanceSquaredToSegment(fieldPixel, segment.start, segment.end, pixelToLayer);
          if (distanceSquared < bestDistanceSquared) {
            bestDistanceSquared = distanceSquared;
            bestBoundary = ClosestPointOnSegment(fieldPixel, segment.start, segment.end);
            found = true;
          }
        }
      }
      if (found) {
        auto index = static_cast<size_t>(localY) * static_cast<size_t>(textureWidth) + column;
        pixels[index] =
            PackSeedUV(Point{(bestBoundary.x - bevelRect.left) / static_cast<float>(textureWidth),
                             (bestBoundary.y - bevelRect.top) / static_cast<float>(textureHeight)});
      }
    };
    bands.clear();
    auto addBands = [&](const std::vector<int>& candidates) {
      for (int cellX : candidates) {
        auto first = std::max(0, cellX);
        auto last = std::min(textureWidth - 1, cellX + 1);
        if (first <= last) {
          bands.emplace_back(first, last);
        }
      }
    };
    addBands(upperRow.filled);
    addBands(lowerRow.filled);
    std::sort(bands.begin(), bands.end());
    mergedBands.clear();
    for (const auto& band : bands) {
      if (!mergedBands.empty() && band.first <= mergedBands.back().second + 1) {
        mergedBands.back().second = std::max(mergedBands.back().second, band.second);
      } else {
        mergedBands.push_back(band);
      }
    }
    for (const auto& band : mergedBands) {
      for (int localX = band.first; localX <= band.second; localX++) {
        processTexel(localX);
      }
    }
    if (localY + 1 < textureHeight) {
      std::swap(upperRow, lowerRow);
      lowerRow.build(grid, localY + 1);
    }
  }
  auto info =
      ImageInfo::Make(textureWidth, textureHeight, ColorType::RGBA_8888, AlphaType::Premultiplied);
  auto image =
      Image::MakeFrom(info, Data::MakeWithCopy(pixels.data(), pixels.size() * sizeof(uint32_t)));
  return image;
}

PlacementPtr<FragmentProcessor> MakePathSeedProcessor(Context* context,
                                                      const std::shared_ptr<Image>& seedImage,
                                                      int outputWidth, int outputHeight) {
  SamplingArgs samplingArgs = {TileMode::Decal, TileMode::Decal,
                               SamplingOptions(FilterMode::Nearest), SrcRectConstraint::Fast};
  FPArgs sourceArgs = FPArgs(
      context, 0, Rect::MakeWH(static_cast<float>(outputWidth), static_cast<float>(outputHeight)));
  return FragmentProcessor::Make(seedImage, sourceArgs, samplingArgs, nullptr);
}

bool GenerateBevelDistance(Context* context, const GlassHeightFieldRequest& request,
                           GlassHeightField* result) {
  constexpr float MaxBevelDimension = 4096.0f;
  constexpr float MaxBevelArea = 2048.0f * 2048.0f;
  auto layerWidth = static_cast<float>(request.width) * request.pixelToLayerPixel.x;
  auto layerHeight = static_cast<float>(request.height) * request.pixelToLayerPixel.y;
  auto maxDimension = std::min(MaxBevelDimension,
                               static_cast<float>(context->gpu()->limits()->maxTextureDimension2D));
  auto targetDensity = std::max(1.0f, request.bevelTexelsPerLayerPixel);
  auto dimensionDensity = (maxDimension - 8.0f) / std::max(layerWidth, layerHeight);
  // Long thin layers such as wide text lines have a small texture area even at full bevel
  // density. Bound the texel area instead of only the longest axis so the 0.7 layer-pixel bevel
  // ramp keeps several texels on wide shapes while square shapes keep the earlier budget.
  auto areaDensity = std::sqrt(MaxBevelArea / std::max(layerWidth * layerHeight, 1.0f));
  auto density = std::min(targetDensity, std::min(dimensionDensity, areaDensity));
  if (!(density > 0.0f)) {
    return false;
  }
  auto width = std::max(1, static_cast<int>(std::round(layerWidth * density)));
  auto height = std::max(1, static_cast<int>(std::round(layerHeight * density)));
  Point pixelToLayer = {layerWidth / static_cast<float>(width),
                        layerHeight / static_cast<float>(height)};
  auto source = request.bevelSource != nullptr ? request.bevelSource : request.source;
  // The shader samples the bevel over the core [0, width] x [0, height] only. Starting from the
  // core instead of the height-field window keeps the transparent height blur halo out of the
  // bevel texture. The exact outline seeds the bevel distance; rasterizing it through the source
  // frame can place the outline a fraction of a texel outside the core rectangle, and a sharp edge
  // whose seed is clipped loses its whole inside distance band, which drops the edge highlight.
  // Cover the transformed outline as well, bounded by the texture budget.
  auto coreRect = Rect::MakeWH(static_cast<float>(width), static_cast<float>(height));
  auto bevelRect = coreRect;
  std::optional<Path> seedPath = std::nullopt;
  if (request.bevelPath.has_value()) {
    seedPath = *request.bevelPath;
    seedPath->transform(
        Matrix::MakeScale(static_cast<float>(width) / static_cast<float>(source->width()),
                          static_cast<float>(height) / static_cast<float>(source->height())));
    auto outlineBounds = seedPath->computeTightBounds();
    if (outlineBounds.isEmpty()) {
      seedPath.reset();
    } else {
      bevelRect.left = std::min(bevelRect.left, outlineBounds.left);
      bevelRect.top = std::min(bevelRect.top, outlineBounds.top);
      bevelRect.right = std::max(bevelRect.right, outlineBounds.right);
      bevelRect.bottom = std::max(bevelRect.bottom, outlineBounds.bottom);
    }
  }
  // roundOut() can grow each side by up to one texel and the final outset adds two more, so leave
  // eight texels of budget instead of four to guarantee the texture stays within the limit.
  auto maxOutsetX = std::max(0.0f, (maxDimension - static_cast<float>(width) - 8.0f) * 0.5f);
  auto maxOutsetY = std::max(0.0f, (maxDimension - static_cast<float>(height) - 8.0f) * 0.5f);
  auto allowedRect = coreRect.makeOutset(maxOutsetX, maxOutsetY);
  if (!bevelRect.intersect(allowedRect)) {
    return false;
  }
  bevelRect.roundOut();
  bevelRect.outset(2.0f, 2.0f);
  auto textureWidth = static_cast<int>(bevelRect.width());
  auto textureHeight = static_cast<int>(bevelRect.height());
  constexpr float MaxBevelAreaTolerance = 1.25f;
  if (textureWidth <= 0 || textureHeight <= 0 || static_cast<float>(textureWidth) > maxDimension ||
      static_cast<float>(textureHeight) > maxDimension ||
      static_cast<float>(textureWidth) * static_cast<float>(textureHeight) >
          MaxBevelArea * MaxBevelAreaTolerance) {
    return false;
  }

  auto coverage = source->makeScaled(width, height, SamplingOptions(FilterMode::Linear));
  auto sourceRect = bevelRect.makeOutset(1.0f, 1.0f);
  if (coverage == nullptr ||
      !sourceRect.intersect(Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)))) {
    return false;
  }
  coverage = coverage->makeSubset(sourceRect);
  coverage = coverage == nullptr ? nullptr : coverage->makeRasterized();
  if (coverage == nullptr) {
    return false;
  }
  auto sourceMatrix =
      Matrix::MakeTrans(bevelRect.left - sourceRect.left, bevelRect.top - sourceRect.top);
  GlassHeightFieldProcessorParams params = {};
  // Seed coordinates are normalized to the bevel window so an exact outline slightly outside the
  // core rectangle still decodes to its true core-space position.
  params.width = textureWidth;
  params.height = textureHeight;
  params.fieldOrigin = {bevelRect.left, bevelRect.top};
  params.pixelToLayerPixel = pixelToLayer;
  params.distanceOnly = true;
  // The captured bevel ramp reaches full inside at 0.7 * bevelSize. Encode the signed distance
  // over that interval so the shader's alpha-to-[-1, 1] mapping reproduces the captured transition.
  params.distanceRangeLayerPixels = 0.7f * request.bevelWidthLayerPixels;
  std::array<std::shared_ptr<RenderTargetProxy>, 2> targets = {
      MakeFieldTarget(context, textureWidth, textureHeight),
      MakeFieldTarget(context, textureWidth, textureHeight)};
  if (targets[0] == nullptr || targets[1] == nullptr) {
    return false;
  }
  PlacementPtr<FragmentProcessor> processor = nullptr;
  if (seedPath.has_value()) {
    auto seedImage =
        MakePathSeedImage(*seedPath, bevelRect, textureWidth, textureHeight, pixelToLayer);
    if (seedImage != nullptr) {
      processor = MakePathSeedProcessor(context, seedImage, textureWidth, textureHeight);
    }
  }
  if (processor == nullptr) {
    // Keep the seed source uniform across the whole window. Mixing exact path seeds with raster
    // marching seeds would create discontinuities where the CPU path could not be evaluated.
    processor =
        MakeSeedProcessor(context, coverage, sourceMatrix, textureWidth, textureHeight, params);
  }
  if (processor == nullptr ||
      !context->drawingManager()->fillRTWithFP(targets[0], std::move(processor), 0)) {
    return false;
  }
  auto proxy = targets[0]->asTextureProxy();
  if (proxy == nullptr) {
    return false;
  }
  size_t current = 0;
  // Only the narrow distance interval is consumed. Beyond it an absent seed resolves to the
  // correct inside/outside saturation, so there is no need to flood the full layer interior.
  auto reach = static_cast<int>(std::ceil(params.distanceRangeLayerPixels /
                                          std::min(pixelToLayer.x, pixelToLayer.y))) +
               2;
  for (int step = InitialJumpStep(reach, reach); step >= 1; step /= 2) {
    params.jumpStep = static_cast<float>(step);
    auto next = 1 - current;
    processor = MakeJumpProcessor(context, proxy, params);
    if (processor == nullptr ||
        !context->drawingManager()->fillRTWithFP(targets[next], std::move(processor), 0)) {
      return false;
    }
    proxy = targets[next]->asTextureProxy();
    if (proxy == nullptr) {
      return false;
    }
    current = next;
  }
  auto target = MakeFieldTarget(context, textureWidth, textureHeight);
  processor = MakeResolveProcessor(context, proxy, coverage, sourceMatrix, textureWidth,
                                   textureHeight, params);
  if (target == nullptr || processor == nullptr ||
      !context->drawingManager()->fillRTWithFP(target, std::move(processor), 0)) {
    return false;
  }
  result->bevelTexture = target->asTextureProxy();
  result->bevelTextureRect = bevelRect;
  result->bevelFullWidth = width;
  result->bevelFullHeight = height;
  return result->bevelTexture != nullptr;
}

GlassHeightField GenerateUncachedGlassHeightField(Context* context,
                                                  const GlassHeightFieldRequest& request) {
  GlassHeightField result = {};
  result.pixelToLayerPixel = request.pixelToLayerPixel;
  if (context == nullptr || !request.isValid()) {
    return result;
  }

  auto effectiveRequest = request;
  if (request.pathOutline.has_value()) {
    PictureRecorder recorder;
    auto* canvas = recorder.beginRecording();
    canvas->concat(request.pathMatrix);
    Paint paint = {};
    paint.setColor(Color::White());
    canvas->drawPath(*request.pathOutline, paint);
    auto picture = recorder.finishRecordingAsPicture();
    auto pathRaster =
        Image::MakeFrom(std::move(picture), request.pathRasterWidth, request.pathRasterHeight);
    if (pathRaster == nullptr) {
      return result;
    }
    Path bevelPath = *request.pathOutline;
    bevelPath.transform(request.pathMatrix);
    effectiveRequest.source = std::move(pathRaster);
    effectiveRequest.bevelPath = std::move(bevelPath);
    effectiveRequest.pathOutline.reset();
  }
  if (!request.sourceCrop.isEmpty() && request.source != nullptr &&
      request.sourceCrop.width() > 0.0f && request.sourceCrop.height() > 0.0f) {
    // The conservative content raster covers the full node frame while the field core covers the
    // exact shape bounds. Remap the cropped region onto the core at generation time so cache hits
    // never record a temporary picture.
    auto crop = request.sourceCrop;
    auto scaleX = static_cast<float>(request.width) / crop.width();
    auto scaleY = static_cast<float>(request.height) / crop.height();
    auto cropMatrix = Matrix::MakeScale(scaleX, scaleY);
    cropMatrix.postTranslate(-crop.left * scaleX, -crop.top * scaleY);
    PictureRecorder recorder;
    auto* canvas = recorder.beginRecording();
    canvas->concat(cropMatrix);
    canvas->drawImage(request.source);
    auto picture = recorder.finishRecordingAsPicture();
    auto croppedSource = Image::MakeFrom(std::move(picture), request.width, request.height, nullptr,
                                         request.source->colorSpace());
    if (croppedSource == nullptr) {
      return result;
    }
    effectiveRequest.source = std::move(croppedSource);
    effectiveRequest.sourceCrop = {};
  }
  auto coreCoverage = effectiveRequest.source->makeScaled(request.width, request.height,
                                                          SamplingOptions(FilterMode::Linear));
  if (coreCoverage == nullptr) {
    return result;
  }
  coreCoverage = coreCoverage->makeRasterized();
  if (coreCoverage == nullptr) {
    return result;
  }
  auto textureRect = request.textureRect;
  if (textureRect.isEmpty()) {
    textureRect =
        Rect::MakeWH(static_cast<float>(request.width), static_cast<float>(request.height));
  }
  textureRect.roundOut();
  // Coverage outside its bounds is transparent, not a repeated edge texel. Keep the requested
  // optical halo so tent taps and central differences can straddle the shape's bounding box.
  auto haloX = std::ceil(request.smoothingRadiusLayerPixels / request.pixelToLayerPixel.x) +
               std::ceil(MaxHeightFieldGradientReach / request.pixelToLayerPixel.x) + 2.0f;
  auto haloY = std::ceil(request.smoothingRadiusLayerPixels / request.pixelToLayerPixel.y) +
               std::ceil(MaxHeightFieldGradientReach / request.pixelToLayerPixel.y) + 2.0f;
  auto fieldBounds =
      Rect::MakeWH(static_cast<float>(request.width), static_cast<float>(request.height))
          .makeOutset(haloX, haloY);
  if (!textureRect.intersect(fieldBounds)) {
    return result;
  }
  auto textureWidth = static_cast<int>(std::round(textureRect.width()));
  auto textureHeight = static_cast<int>(std::round(textureRect.height()));
  if (textureWidth <= 0 || textureHeight <= 0) {
    return result;
  }

  auto sourceRect = textureRect.makeOutset(1.0f, 1.0f);
  sourceRect.roundOut();
  if (!sourceRect.intersect(
          Rect::MakeWH(static_cast<float>(request.width), static_cast<float>(request.height)))) {
    return result;
  }
  auto coreWindow = coreCoverage->makeSubset(sourceRect);
  if (coreWindow == nullptr) {
    return result;
  }
  auto sourceMatrix =
      Matrix::MakeTrans(textureRect.left - sourceRect.left, textureRect.top - sourceRect.top);

  GlassHeightFieldProcessorParams params = {};
  params.width = request.width;
  params.height = request.height;
  params.fieldOrigin = {textureRect.left, textureRect.top};
  params.pixelToLayerPixel = request.pixelToLayerPixel;
  auto resolveTarget = MakeFieldTarget(context, textureWidth, textureHeight);
  auto resolveProcessor = MakeResolveProcessor(context, nullptr, coreWindow, sourceMatrix,
                                               textureWidth, textureHeight, params);
  if (resolveTarget == nullptr || resolveProcessor == nullptr ||
      !context->drawingManager()->fillRTWithFP(resolveTarget, std::move(resolveProcessor), 0)) {
    return result;
  }
  auto resolvedProxy = resolveTarget->asTextureProxy();
  if (resolvedProxy == nullptr) {
    return result;
  }
  auto allocator = context->drawingAllocator();
  SamplingArgs blurSamplingArgs = {TileMode::Clamp, TileMode::Clamp,
                                   SamplingOptions(FilterMode::Linear), SrcRectConstraint::Fast};
  Point smoothingRadius = {
      std::clamp(request.smoothingRadiusLayerPixels / request.pixelToLayerPixel.x, 1.0f,
                 static_cast<float>(MaxHeightFieldBlurRadius)),
      std::clamp(request.smoothingRadiusLayerPixels / request.pixelToLayerPixel.y, 1.0f,
                 static_cast<float>(MaxHeightFieldBlurRadius))};
  auto horizontalTarget = MakeFieldTarget(context, textureWidth, textureHeight);
  auto horizontalSource =
      TiledTextureEffect::Make(allocator, resolvedProxy, blurSamplingArgs, nullptr, false);
  auto horizontalBlur = GlassHeightFieldBlurFragmentProcessor::Make(
      allocator, std::move(horizontalSource), smoothingRadius.x,
      GlassHeightFieldBlurDirection::Horizontal, MaxHeightFieldBlurRadius);
  if (horizontalTarget == nullptr || horizontalBlur == nullptr ||
      !context->drawingManager()->fillRTWithFP(horizontalTarget, std::move(horizontalBlur), 0)) {
    return result;
  }

  auto horizontalProxy = horizontalTarget->asTextureProxy();
  auto verticalTarget = MakeFieldTarget(context, textureWidth, textureHeight);
  auto verticalSource =
      TiledTextureEffect::Make(allocator, horizontalProxy, blurSamplingArgs, nullptr, false);
  auto verticalBlur = GlassHeightFieldBlurFragmentProcessor::Make(
      allocator, std::move(verticalSource), smoothingRadius.y,
      GlassHeightFieldBlurDirection::Vertical, MaxHeightFieldBlurRadius);
  if (verticalTarget == nullptr || verticalBlur == nullptr ||
      !context->drawingManager()->fillRTWithFP(verticalTarget, std::move(verticalBlur), 0)) {
    return result;
  }
  result.texture = verticalTarget->asTextureProxy();
  result.textureRect = textureRect;
  result.fullWidth = request.width;
  result.fullHeight = request.height;
  if (!GenerateBevelDistance(context, effectiveRequest, &result)) {
    return {};
  }
  return result;
}

uint32_t FloatBits(float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

// Distinguishes the two textures a cache entry owns, so each carries its own unique key.
constexpr uint32_t HeightFieldKeyTag = 1;
constexpr uint32_t BevelFieldKeyTag = 2;

}  // namespace

bool GlassHeightFieldRequest::isValid() const {
  // bevelSource is a raster of the same content extent and may use a different pixel resolution
  // than source (for example when the field path raster is capped by the texture limit).
  if (pathOutline.has_value()) {
    if (source != nullptr || bevelSource != nullptr || bevelPath.has_value() ||
        !sourceCrop.isEmpty() || pathOutline->isEmpty() || pathRasterWidth <= 0 ||
        pathRasterHeight <= 0 || !std::isfinite(pathMatrix.getScaleX()) ||
        !std::isfinite(pathMatrix.getSkewX()) || !std::isfinite(pathMatrix.getScaleY()) ||
        !std::isfinite(pathMatrix.getSkewY()) || !std::isfinite(pathMatrix.getTranslateX()) ||
        !std::isfinite(pathMatrix.getTranslateY()) || pathMatrix.hasPerspective()) {
      return false;
    }
  } else if (source == nullptr) {
    return false;
  }
  if (!sourceCrop.isEmpty()) {
    if (bevelSource != nullptr || !std::isfinite(sourceCrop.left) ||
        !std::isfinite(sourceCrop.top) || !std::isfinite(sourceCrop.right) ||
        !std::isfinite(sourceCrop.bottom) || !(sourceCrop.width() > 0.0f) ||
        !(sourceCrop.height() > 0.0f)) {
      return false;
    }
  }
  return (pathOutline.has_value() || source != nullptr) && width > 0 && height > 0 &&
         (bevelSource == nullptr || (bevelSource->width() > 0 && bevelSource->height() > 0)) &&
         (!bevelPath.has_value() || (bevelSource != nullptr && !bevelPath->isEmpty())) &&
         std::isfinite(smoothingRadiusLayerPixels) && smoothingRadiusLayerPixels > 0.0f &&
         std::isfinite(bevelWidthLayerPixels) && bevelWidthLayerPixels > 0.0f &&
         std::isfinite(bevelTexelsPerLayerPixel) && bevelTexelsPerLayerPixel > 0.0f &&
         pixelToLayerPixel.x > 0.0f && pixelToLayerPixel.y > 0.0f &&
         std::isfinite(pixelToLayerPixel.x) && std::isfinite(pixelToLayerPixel.y);
}

GlassHeightFieldCache::GlassHeightFieldCache(uint64_t geometryVersion)
    : _geometryVersion(geometryVersion) {
}

std::shared_ptr<GlassHeightFieldCache> GetGlassHeightFieldCache(uint64_t geometryVersion) {
  if (geometryVersion == 0) {
    return nullptr;
  }
  // Bounded so long editing sessions that touch many layers do not grow without limit. The entries
  // hold only parameter keys; the field textures themselves are owned by the GPU resource cache.
  static constexpr size_t MaxCachedVersions = 256;
  static std::mutex registryMutex = {};
  static std::unordered_map<uint64_t, std::shared_ptr<GlassHeightFieldCache>> registry = {};
  static std::list<uint64_t> registryOrder = {};
  std::lock_guard<std::mutex> lock(registryMutex);
  auto it = registry.find(geometryVersion);
  if (it != registry.end()) {
    registryOrder.remove(geometryVersion);
    registryOrder.push_front(geometryVersion);
    return it->second;
  }
  if (registry.size() >= MaxCachedVersions) {
    // Evict the least recently used version that no live filter or caller still holds; if every
    // version is in use, fall back to the least recently used one.
    auto victim = registryOrder.end();
    for (auto candidate = registryOrder.end(); candidate != registryOrder.begin();) {
      --candidate;
      auto found = registry.find(*candidate);
      if (found != registry.end() && found->second.use_count() <= 1) {
        victim = candidate;
        break;
      }
    }
    if (victim == registryOrder.end() && !registryOrder.empty()) {
      victim = std::prev(registryOrder.end());
    }
    if (victim != registryOrder.end()) {
      registry.erase(*victim);
      registryOrder.erase(victim);
    }
  }
  auto cache = std::make_shared<GlassHeightFieldCache>(geometryVersion);
  registry[geometryVersion] = cache;
  registryOrder.push_front(geometryVersion);
  return cache;
}

UniqueKey GlassHeightFieldCache::makeEntryKey(const GlassHeightFieldRequest& request,
                                              float maxTextureDimension) const {
  // The source raster itself and its sourceCrop framing are not part of the key: they are a
  // resampling of the same layer geometry, and their resolution varies with zoom. The bevel source
  // is keyed because its path raster is sized from the field density alone, so it is stable within
  // one density level.
  const auto& rect = request.textureRect;
  auto bevelWidth = 0u;
  auto bevelHeight = 0u;
  if (request.bevelSource != nullptr) {
    bevelWidth = static_cast<uint32_t>(request.bevelSource->width());
    bevelHeight = static_cast<uint32_t>(request.bevelSource->height());
  } else if (request.pathOutline.has_value()) {
    bevelWidth = static_cast<uint32_t>(request.pathRasterWidth);
    bevelHeight = static_cast<uint32_t>(request.pathRasterHeight);
  }
  auto hasBevelPath = request.bevelPath.has_value() || request.pathOutline.has_value();
  uint32_t data[] = {
      static_cast<uint32_t>(request.width), static_cast<uint32_t>(request.height),
      FloatBits(rect.left), FloatBits(rect.top), FloatBits(rect.right), FloatBits(rect.bottom),
      FloatBits(request.smoothingRadiusLayerPixels), FloatBits(request.bevelWidthLayerPixels),
      FloatBits(request.bevelTexelsPerLayerPixel), FloatBits(request.pixelToLayerPixel.x),
      FloatBits(request.pixelToLayerPixel.y), hasBevelPath ? 1u : 0u, bevelWidth, bevelHeight,
      // GenerateBevelDistance caps the bevel density by the same device texture limit
      // up to 4096, so the key must not fold larger limits together below that cap.
      FloatBits(std::min(4096.0f, maxTextureDimension))};
  return UniqueKey::Append(_uniqueKey, data, sizeof(data) / sizeof(data[0]));
}

GlassHeightField GlassHeightFieldCache::find(Context* context,
                                             const GlassHeightFieldRequest& request) {
  if (context == nullptr) {
    return {};
  }
  auto maxTextureDimension = static_cast<float>(context->gpu()->limits()->maxTextureDimension2D);
  auto entryKey = makeEntryKey(request, maxTextureDimension);
  GlassHeightField field = {};
  UniqueKey heightKey = {};
  UniqueKey bevelKey = {};
  {
    std::lock_guard<std::mutex> lock(_entriesMutex);
    auto it = _entries.find(entryKey);
    if (it == _entries.end()) {
      return {};
    }
    field = it->second.field;
    heightKey = it->second.heightKey;
    bevelKey = it->second.bevelKey;
  }
  auto proxyProvider = context->proxyProvider();
  auto texture = proxyProvider->findOrWrapTextureProxy(heightKey);
  auto bevelTexture = proxyProvider->findOrWrapTextureProxy(bevelKey);
  if (texture == nullptr || bevelTexture == nullptr) {
    return {};
  }
  field.texture = std::move(texture);
  field.bevelTexture = std::move(bevelTexture);
  return field;
}

void GlassHeightFieldCache::add(Context* context, const GlassHeightFieldRequest& request,
                                const GlassHeightField& field) {
  if (context == nullptr || !field.isValid()) {
    return;
  }
  auto maxTextureDimension = static_cast<float>(context->gpu()->limits()->maxTextureDimension2D);
  auto entryKey = makeEntryKey(request, maxTextureDimension);
  Entry entry = {};
  entry.heightKey = UniqueKey::Append(entryKey, &HeightFieldKeyTag, 1);
  entry.bevelKey = UniqueKey::Append(entryKey, &BevelFieldKeyTag, 1);
  // The entry keeps only the parameters. The textures stay owned by the GPU resource cache, which
  // finds them again by their unique keys.
  entry.field = field;
  entry.field.texture = nullptr;
  entry.field.bevelTexture = nullptr;
  auto proxyProvider = context->proxyProvider();
  proxyProvider->assignProxyUniqueKey(field.texture, entry.heightKey);
  field.texture->assignUniqueKey(entry.heightKey);
  proxyProvider->assignProxyUniqueKey(field.bevelTexture, entry.bevelKey);
  field.bevelTexture->assignUniqueKey(entry.bevelKey);
  std::lock_guard<std::mutex> lock(_entriesMutex);
  _entries[entryKey] = std::move(entry);
}

GlassHeightField GenerateGlassHeightField(Context* context,
                                          const GlassHeightFieldRequest& request) {
  if (context == nullptr || !request.isValid()) {
    return {};
  }
  if (request.cache != nullptr) {
    auto cached = request.cache->find(context, request);
    if (cached.isValid()) {
      return cached;
    }
  }
  auto field = GenerateUncachedGlassHeightField(context, request);
  if (request.cache != nullptr && field.isValid()) {
    request.cache->add(context, request, field);
  }
  return field;
}

}  // namespace tgfx
