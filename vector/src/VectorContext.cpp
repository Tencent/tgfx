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

#include "vector/VectorContext.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "vector/VectorScope.h"

namespace tgfx::vector {
namespace {

constexpr float TrimDegreesPerCycle = 360.0f;

bool IsFiniteMatrix(const Matrix& matrix) {
  return std::isfinite(matrix.scaleX) && std::isfinite(matrix.skewX) &&
         std::isfinite(matrix.translateX) && std::isfinite(matrix.skewY) &&
         std::isfinite(matrix.scaleY) && std::isfinite(matrix.translateY);
}

bool IsValidFillRule(evaluation::FillRule fillRule) {
  switch (fillRule) {
    case evaluation::FillRule::Winding:
    case evaluation::FillRule::EvenOdd:
    case evaluation::FillRule::InverseWinding:
    case evaluation::FillRule::InverseEvenOdd:
      return true;
  }
  return false;
}

bool IsValidStrokeAlign(evaluation::StrokeAlignMode align) {
  switch (align) {
    case evaluation::StrokeAlignMode::Center:
    case evaluation::StrokeAlignMode::Inside:
    case evaluation::StrokeAlignMode::Outside:
      return true;
  }
  return false;
}

bool IsValidPaintKind(PaintKind kind) {
  switch (kind) {
    case PaintKind::Fill:
    case PaintKind::Stroke:
      return true;
  }
  return false;
}

bool IsValidTrimKind(TrimKind kind) {
  switch (kind) {
    case TrimKind::Separate:
    case TrimKind::Continuous:
      return true;
  }
  return false;
}

bool IsValidRepeaterOrder(evaluation::RepeaterOrder order) {
  switch (order) {
    case evaluation::RepeaterOrder::BelowOriginal:
    case evaluation::RepeaterOrder::AboveOriginal:
      return true;
  }
  return false;
}

bool CanConsume(size_t used, size_t amount, size_t limit) {
  return used <= limit && amount <= limit - used;
}

bool AddChecked(size_t left, size_t right, size_t* outValue) {
  if (left > std::numeric_limits<size_t>::max() - right) {
    return false;
  }
  *outValue = left + right;
  return true;
}

bool MultiplyChecked(size_t left, size_t right, size_t* outValue) {
  if (left != 0 && right > std::numeric_limits<size_t>::max() / left) {
    return false;
  }
  *outValue = left * right;
  return true;
}

evaluation::PathBounds ComputeBounds(const evaluation::PathGeometry& geometry) {
  evaluation::PathBounds bounds = {};
  const auto& points = geometry.points;
  if (points.empty()) {
    return bounds;
  }
  bounds.left = points.front().x;
  bounds.right = points.front().x;
  bounds.top = points.front().y;
  bounds.bottom = points.front().y;
  for (size_t index = 1; index < points.size(); ++index) {
    const auto& point = points[index];
    bounds.left = std::min(bounds.left, point.x);
    bounds.right = std::max(bounds.right, point.x);
    bounds.top = std::min(bounds.top, point.y);
    bounds.bottom = std::max(bounds.bottom, point.y);
  }
  return bounds;
}

VectorStatus ComputePolystarPointUpperBound(const evaluation::PolystarGeometry& polystar,
                                            size_t* outPointCount) {
  *outPointCount = 0;
  if (!(polystar.pointCount > 0.0f)) {
    return VectorStatus::Ok;
  }
  const float outerRadius = evaluation::ResolvePolystarRadius(polystar.outerRadius, polystar.scale);
  if (!std::isfinite(outerRadius)) {
    return VectorStatus::SizeOverflow;
  }
  if (!polystar.polygon) {
    const float innerRadius =
        evaluation::ResolvePolystarRadius(polystar.innerRadius, polystar.scale);
    if (!std::isfinite(innerRadius)) {
      return VectorStatus::SizeOverflow;
    }
  }
  uint64_t numPoints = 0;
  bool useCurves = false;
  if (polystar.polygon) {
    const double floorCount = std::floor(static_cast<double>(polystar.pointCount));
    if (!std::isfinite(floorCount)) {
      return VectorStatus::SizeOverflow;
    }
    if (floorCount > static_cast<double>(std::numeric_limits<int>::max())) {
      return VectorStatus::SizeOverflow;
    }
    const auto pointFloor = static_cast<int>(floorCount);
    if (pointFloor < 3) {
      return VectorStatus::Ok;
    }
    numPoints = static_cast<uint64_t>(pointFloor);
    useCurves = polystar.outerRoundness != 0.0f || polystar.forceCurves;
  } else {
    const double ceilCount = std::ceil(static_cast<double>(polystar.pointCount));
    if (!std::isfinite(ceilCount) ||
        ceilCount > static_cast<double>(std::numeric_limits<int>::max() / 2)) {
      return VectorStatus::SizeOverflow;
    }
    numPoints = static_cast<uint64_t>(static_cast<int>(ceilCount)) * 2;
    useCurves =
        polystar.outerRoundness != 0.0f || polystar.innerRoundness != 0.0f || polystar.forceCurves;
  }
  const uint64_t pointsPerSegment = useCurves ? 4 : 2;
  if (numPoints > (std::numeric_limits<uint64_t>::max() - 1) / pointsPerSegment) {
    return VectorStatus::SizeOverflow;
  }
  const uint64_t totalPoints = 1 + numPoints * pointsPerSegment;
  if (totalPoints > static_cast<uint64_t>(std::numeric_limits<size_t>::max())) {
    return VectorStatus::SizeOverflow;
  }
  *outPointCount = static_cast<size_t>(totalPoints);
  return VectorStatus::Ok;
}

class PolystarPathGeometryWriter final : public evaluation::PolystarPathWriter {
 public:
  explicit PolystarPathGeometryWriter(size_t limit) : pointLimit(limit) {
  }

  void moveTo(float x, float y) override {
    if (!StartVerb(evaluation::PathVerb::Move, 1)) {
      return;
    }
    path.points.push_back({x, y});
    current = {x, y};
    hasCurrent = true;
  }

  void lineTo(float x, float y) override {
    if (!hasCurrent) {
      invalid = true;
      return;
    }
    if (!StartVerb(evaluation::PathVerb::Line, 2)) {
      return;
    }
    path.points.push_back(current);
    path.points.push_back({x, y});
    current = {x, y};
  }

  void cubicTo(float controlX1, float controlY1, float controlX2, float controlY2, float x,
               float y) override {
    if (!hasCurrent) {
      invalid = true;
      return;
    }
    if (!StartVerb(evaluation::PathVerb::Cubic, 4)) {
      return;
    }
    path.points.push_back(current);
    path.points.push_back({controlX1, controlY1});
    path.points.push_back({controlX2, controlY2});
    path.points.push_back({x, y});
    current = {x, y};
  }

  void close() override {
    if (!hasCurrent) {
      invalid = true;
      return;
    }
    if (!StartVerb(evaluation::PathVerb::Close, 0)) {
      return;
    }
    hasCurrent = false;
  }

  bool ok() const {
    return !overflow && !invalid;
  }

  evaluation::PathGeometry path = {};

 private:
  bool StartVerb(evaluation::PathVerb verb, size_t pointCount) {
    if (overflow || invalid) {
      return false;
    }
    if (path.verbs.size() >= path.verbs.max_size() || pointCount > pointLimit ||
        path.points.size() > pointLimit - pointCount) {
      overflow = true;
      return false;
    }
    path.verbs.push_back(verb);
    return true;
  }

  size_t pointLimit = 0;
  evaluation::PathPoint current = {};
  bool hasCurrent = false;
  bool overflow = false;
  bool invalid = false;
};

}  // namespace

struct Geometry::Impl {
  enum class Kind : uint8_t { Path, Polystar, Trim };

  Kind kind = Kind::Path;
  uint64_t sourceId = 0;
  std::vector<uint64_t> trimIds = {};
  size_t trimDepth = 0;
  size_t pointLimit = 0;
  std::shared_ptr<const evaluation::PathGeometry> sourcePath = nullptr;
  evaluation::PolystarGeometry polystar = {};
  std::shared_ptr<const Geometry> trimBase = nullptr;
  float trimStart = 0.0f;
  float trimEnd = 0.0f;
  bool reverseBase = false;

  std::mutex mutex = {};
  bool materialized = false;
  std::shared_ptr<const evaluation::PathGeometry> path = nullptr;
  evaluation::PathBounds cachedBounds = {};
};

Geometry::Geometry(std::shared_ptr<Impl> state) : impl(std::move(state)) {
}

Geometry::~Geometry() = default;

uint64_t Geometry::sourceId() const {
  return impl->sourceId;
}

const std::vector<uint64_t>& Geometry::trimIds() const {
  return impl->trimIds;
}

std::shared_ptr<const evaluation::PathGeometry> Geometry::pathGeometry() const {
  std::lock_guard<std::mutex> lock(impl->mutex);
  if (impl->materialized) {
    return impl->path;
  }
  std::shared_ptr<const evaluation::PathGeometry> result = nullptr;
  switch (impl->kind) {
    case Impl::Kind::Path:
      result = impl->sourcePath;
      break;
    case Impl::Kind::Polystar: {
      PolystarPathGeometryWriter writer(impl->pointLimit);
      if (evaluation::BuildPolystarOutline(impl->polystar, &writer) && writer.ok()) {
        result = std::make_shared<evaluation::PathGeometry>(std::move(writer.path));
      }
      break;
    }
    case Impl::Kind::Trim: {
      auto basePath = impl->trimBase->pathGeometry();
      if (basePath == nullptr) {
        break;
      }
      auto sourcePath = basePath;
      if (impl->reverseBase) {
        evaluation::PathGeometry reversed = {};
        if (!evaluation::ReversePathGeometry(*basePath, &reversed)) {
          break;
        }
        sourcePath = std::make_shared<evaluation::PathGeometry>(std::move(reversed));
      }
      evaluation::PathGeometry trimmed = {};
      const auto trimResult =
          evaluation::TrimPathByLength(*sourcePath, impl->trimStart, impl->trimEnd, &trimmed);
      if (trimResult == evaluation::TrimPathResult::Unchanged) {
        result = sourcePath;
        break;
      }
      if (trimResult == evaluation::TrimPathResult::Empty ||
          trimResult == evaluation::TrimPathResult::Path) {
        result = std::make_shared<evaluation::PathGeometry>(std::move(trimmed));
      }
      break;
    }
  }
  impl->path = std::move(result);
  impl->cachedBounds =
      impl->path != nullptr ? ComputeBounds(*impl->path) : evaluation::PathBounds{};
  impl->materialized = true;
  return impl->path;
}

evaluation::PathBounds Geometry::bounds() const {
  pathGeometry();
  std::lock_guard<std::mutex> lock(impl->mutex);
  return impl->cachedBounds;
}

evaluation::FillRule Geometry::fillType() const {
  const auto path = pathGeometry();
  return path != nullptr ? path->fillRule : evaluation::FillRule::Winding;
}

bool Geometry::failed() const {
  return pathGeometry() == nullptr;
}

struct GeometryAccess {
  static std::shared_ptr<const Geometry> MakePath(uint64_t sourceId,
                                                  evaluation::PathGeometry geometry) {
    const auto pointLimit = geometry.points.size();
    auto state = std::make_shared<Geometry::Impl>();
    state->kind = Geometry::Impl::Kind::Path;
    state->sourceId = sourceId;
    state->pointLimit = pointLimit;
    state->sourcePath = std::make_shared<evaluation::PathGeometry>(std::move(geometry));
    return std::shared_ptr<const Geometry>(new Geometry(std::move(state)));
  }

  static std::shared_ptr<const Geometry> MakePolystar(uint64_t sourceId,
                                                      const evaluation::PolystarGeometry& polystar,
                                                      size_t pointLimit) {
    auto state = std::make_shared<Geometry::Impl>();
    state->kind = Geometry::Impl::Kind::Polystar;
    state->sourceId = sourceId;
    state->pointLimit = pointLimit;
    state->polystar = polystar;
    return std::shared_ptr<const Geometry>(new Geometry(std::move(state)));
  }

  static std::shared_ptr<const Geometry> MakeTrim(std::shared_ptr<const Geometry> base, float start,
                                                  float end, uint64_t trimId, bool reverseBase) {
    if (base == nullptr) {
      return nullptr;
    }
    auto state = std::make_shared<Geometry::Impl>();
    state->kind = Geometry::Impl::Kind::Trim;
    state->sourceId = base->sourceId();
    state->trimIds = base->trimIds();
    state->trimIds.push_back(trimId);
    state->trimDepth = base->impl->trimDepth + 1;
    state->trimBase = std::move(base);
    state->trimStart = start;
    state->trimEnd = end;
    state->reverseBase = reverseBase;
    return std::shared_ptr<const Geometry>(new Geometry(std::move(state)));
  }

  static size_t TrimDepth(const Geometry& geometry) {
    return geometry.impl->trimDepth;
  }
};

struct VectorContext::Impl {
  struct Slot {
    uint64_t id = 0;
    std::shared_ptr<const Geometry> geometry = nullptr;
    Matrix matrix = {};
    std::vector<RepeaterCopyStep> copies = {};
  };

  struct Binding {
    uint64_t slotId = 0;
    Matrix capturedMatrix = {};
  };

  struct Paint {
    PaintToken token = {};
    float alpha = 1.0f;
    std::vector<Binding> bindings = {};
  };

  struct Frame {
    Matrix matrix = {};
    float alpha = 1.0f;
    std::vector<Slot> slots = {};
    std::vector<Paint> paints = {};
  };

  VectorBudget budget = {};
  VectorStatus error = VectorStatus::Ok;
  uint64_t nextSlotId = 1;
  size_t usedSlots = 0;
  size_t usedPaints = 0;
  size_t usedBindings = 0;
  size_t usedGeometryPoints = 0;
  std::vector<Frame> frames = {Frame{}};

  bool Failed() const {
    return error != VectorStatus::Ok;
  }

  VectorStatus Fail(VectorStatus status) {
    if (error == VectorStatus::Ok) {
      error = status;
    }
    return error;
  }

  struct RepeatCopyHost {
    const std::vector<Slot>* originals = nullptr;
    const std::vector<Paint>* originalPaints = nullptr;
    const std::unordered_map<uint64_t, size_t>* slotIndex = nullptr;
    std::vector<Slot>* newSlots = nullptr;
    std::vector<Paint>* newPaints = nullptr;
    uint64_t firstNewSlotId = 0;
    uint64_t repeaterId = 0;
    size_t createdSlots = 0;
    size_t createdPaints = 0;
    size_t createdBindings = 0;
    bool failed = false;

    void visitCopy(const evaluation::RepeaterCopyResult& copy, size_t copyIndex) {
      if (failed) {
        return;
      }
      const Matrix repeatMatrix = {copy.pose.a, copy.pose.c, copy.pose.tx,
                                   copy.pose.b, copy.pose.d, copy.pose.ty};
      const uint64_t baseSlotId = firstNewSlotId + createdSlots;
      const auto copySlotCount = originals->size();
      for (size_t index = 0; index < copySlotCount; ++index) {
        const auto& original = (*originals)[index];
        const Matrix composed = ComposeMatrix(repeatMatrix, original.matrix);
        if (!IsFiniteMatrix(composed)) {
          failed = true;
          return;
        }
        Slot slot = {};
        slot.id = baseSlotId + static_cast<uint64_t>(index);
        slot.geometry = original.geometry;
        slot.matrix = composed;
        slot.copies.reserve(original.copies.size() + 1);
        slot.copies.push_back({repeaterId, copyIndex});
        slot.copies.insert(slot.copies.end(), original.copies.begin(), original.copies.end());
        newSlots->push_back(std::move(slot));
      }
      for (const auto& original : *originalPaints) {
        const float alpha = original.alpha * copy.alpha;
        if (!std::isfinite(alpha)) {
          failed = true;
          return;
        }
        Paint paint = {};
        paint.token = original.token;
        paint.alpha = alpha;
        paint.bindings.reserve(original.bindings.size());
        for (const auto& binding : original.bindings) {
          auto found = slotIndex->find(binding.slotId);
          if (found == slotIndex->end()) {
            failed = true;
            return;
          }
          Binding bound = {};
          bound.slotId = baseSlotId + static_cast<uint64_t>(found->second);
          bound.capturedMatrix = binding.capturedMatrix;
          paint.bindings.push_back(bound);
        }
        newPaints->push_back(std::move(paint));
      }
      for (const auto& original : *originalPaints) {
        createdBindings += original.bindings.size();
      }
      createdSlots += copySlotCount;
      createdPaints += originalPaints->size();
    }
  };
};

namespace {

struct TrimWrapperKey {
  const Geometry* base = nullptr;
  float start = 0.0f;
  float end = 0.0f;
  bool reverseBase = false;

  bool operator<(const TrimWrapperKey& other) const {
    const std::less<const Geometry*> less = {};
    if (less(base, other.base)) {
      return true;
    }
    if (less(other.base, base)) {
      return false;
    }
    if (start < other.start) {
      return true;
    }
    if (other.start < start) {
      return false;
    }
    if (end < other.end) {
      return true;
    }
    if (other.end < end) {
      return false;
    }
    return reverseBase < other.reverseBase;
  }
};

class ContinuousTrimHost {
 public:
  ContinuousTrimHost(std::vector<std::shared_ptr<const Geometry>> bases, uint64_t trimSourceId)
      : updated(std::move(bases)), reversed(updated.size(), false), sourceId(trimSourceId) {
  }

  size_t slotCount() const {
    return updated.size();
  }

  bool measure(size_t index, float* outLength) {
    if (index >= updated.size() || outLength == nullptr) {
      return false;
    }
    const auto path = updated[index]->pathGeometry();
    if (path == nullptr) {
      return false;
    }
    return evaluation::MeasureTrimLength(*path, outLength);
  }

  bool drop(size_t index) {
    return Replace(index, 0.0f, 0.0f, false);
  }

  bool reverse(size_t index) {
    if (index >= reversed.size()) {
      return false;
    }
    reversed[index] = true;
    return true;
  }

  bool apply(size_t index, float localStart, float localEnd) {
    if (index >= reversed.size()) {
      return false;
    }
    return Replace(index, localStart, localEnd, reversed[index]);
  }

  std::vector<std::shared_ptr<const Geometry>> updated = {};
  size_t createdWrappers = 0;

 private:
  bool Replace(size_t index, float start, float end, bool reverseBase) {
    if (index >= updated.size() || updated[index] == nullptr) {
      return false;
    }
    const auto base = updated[index];
    const TrimWrapperKey key = {base.get(), start, end, reverseBase};
    auto found = wrappers.find(key);
    if (found != wrappers.end()) {
      updated[index] = found->second;
      return true;
    }
    auto wrapper = GeometryAccess::MakeTrim(base, start, end, sourceId, reverseBase);
    if (wrapper == nullptr) {
      return false;
    }
    wrappers.emplace(key, wrapper);
    updated[index] = std::move(wrapper);
    ++createdWrappers;
    return true;
  }

  uint64_t sourceId = 0;
  std::vector<bool> reversed = {};
  std::map<TrimWrapperKey, std::shared_ptr<const Geometry>> wrappers = {};
};

}  // namespace

VectorContext::VectorContext(VectorBudget budget) : impl(std::make_unique<Impl>()) {
  impl->budget = budget;
}

VectorContext::~VectorContext() = default;

VectorStatus VectorContext::beginGroup(const Matrix& matrix, float alpha) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!IsFiniteMatrix(matrix) || !std::isfinite(alpha)) {
    return VectorStatus::InvalidInput;
  }
  if (state.frames.size() - 1 >= evaluation::MaxVectorScopeDepth) {
    return state.Fail(VectorStatus::GroupDepthExceeded);
  }
  Impl::Frame frame = {};
  frame.matrix = matrix;
  frame.alpha = alpha;
  state.frames.push_back(std::move(frame));
  return VectorStatus::Ok;
}

VectorStatus VectorContext::endGroup() {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (state.frames.size() <= 1) {
    return state.Fail(VectorStatus::InvalidGroup);
  }
  Impl::Frame child = std::move(state.frames.back());
  state.frames.pop_back();
  for (auto& slot : child.slots) {
    const Matrix composed = ComposeMatrix(child.matrix, slot.matrix);
    if (!IsFiniteMatrix(composed)) {
      return state.Fail(VectorStatus::SizeOverflow);
    }
    slot.matrix = composed;
  }
  for (auto& paint : child.paints) {
    const float alpha = paint.alpha * child.alpha;
    if (!std::isfinite(alpha)) {
      return state.Fail(VectorStatus::SizeOverflow);
    }
    paint.alpha = alpha;
  }
  auto& parent = state.frames.back();
  if (!child.slots.empty()) {
    parent.slots.insert(parent.slots.end(), std::make_move_iterator(child.slots.begin()),
                        std::make_move_iterator(child.slots.end()));
  }
  if (!child.paints.empty()) {
    parent.paints.insert(parent.paints.end(), std::make_move_iterator(child.paints.begin()),
                         std::make_move_iterator(child.paints.end()));
  }
  return VectorStatus::Ok;
}

VectorStatus VectorContext::addGeometry(evaluation::PathGeometry geometry, const Matrix& matrix,
                                        uint64_t sourceId) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!IsFiniteMatrix(matrix) || !evaluation::ValidatePathGeometry(geometry)) {
    return VectorStatus::InvalidInput;
  }
  const auto pointCount = geometry.points.size();
  if (!CanConsume(state.usedGeometryPoints, pointCount, state.budget.maxGeometryPointCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  if (!CanConsume(state.usedSlots, 1, state.budget.maxSlotCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  if (state.nextSlotId == std::numeric_limits<uint64_t>::max()) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  auto created = GeometryAccess::MakePath(sourceId, std::move(geometry));
  Impl::Slot slot = {};
  slot.id = state.nextSlotId;
  slot.geometry = std::move(created);
  slot.matrix = matrix;
  state.nextSlotId += 1;
  state.usedSlots += 1;
  state.usedGeometryPoints += pointCount;
  state.frames.back().slots.push_back(std::move(slot));
  return VectorStatus::Ok;
}

VectorStatus VectorContext::addPolystar(const evaluation::PolystarGeometry& polystar,
                                        const Matrix& matrix, uint64_t sourceId) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!IsFiniteMatrix(matrix) || !evaluation::ValidatePolystarGeometry(polystar)) {
    return VectorStatus::InvalidInput;
  }
  size_t pointUpperBound = 0;
  const auto boundStatus = ComputePolystarPointUpperBound(polystar, &pointUpperBound);
  if (boundStatus != VectorStatus::Ok) {
    return state.Fail(boundStatus);
  }
  if (!CanConsume(state.usedGeometryPoints, pointUpperBound, state.budget.maxGeometryPointCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  if (!CanConsume(state.usedSlots, 1, state.budget.maxSlotCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  if (state.nextSlotId == std::numeric_limits<uint64_t>::max()) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  auto created = GeometryAccess::MakePolystar(sourceId, polystar, pointUpperBound);
  Impl::Slot slot = {};
  slot.id = state.nextSlotId;
  slot.geometry = std::move(created);
  slot.matrix = matrix;
  state.nextSlotId += 1;
  state.usedSlots += 1;
  state.usedGeometryPoints += pointUpperBound;
  state.frames.back().slots.push_back(std::move(slot));
  return VectorStatus::Ok;
}

VectorStatus VectorContext::addFill(const PaintToken& paint) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!std::isfinite(paint.alpha) || !IsValidPaintKind(paint.kind) ||
      !IsValidFillRule(paint.fillRule) || !IsValidStrokeAlign(paint.strokeAlign)) {
    return VectorStatus::InvalidInput;
  }
  if (paint.kind == PaintKind::Stroke) {
    if (!std::isfinite(paint.strokeWidth)) {
      return VectorStatus::InvalidInput;
    }
    if (paint.strokeWidth <= 0.0f) {
      return VectorStatus::Ok;
    }
  }
  auto& frame = state.frames.back();
  if (frame.slots.empty()) {
    return VectorStatus::Ok;
  }
  const auto bindingCount = frame.slots.size();
  if (!CanConsume(state.usedPaints, 1, state.budget.maxPaintCount) ||
      !CanConsume(state.usedBindings, bindingCount, state.budget.maxBindingCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  Impl::Paint created = {};
  created.token = paint;
  created.alpha = paint.alpha;
  created.bindings.reserve(bindingCount);
  for (const auto& slot : frame.slots) {
    Impl::Binding binding = {};
    binding.slotId = slot.id;
    binding.capturedMatrix = slot.matrix;
    created.bindings.push_back(binding);
  }
  frame.paints.push_back(std::move(created));
  state.usedPaints += 1;
  state.usedBindings += bindingCount;
  return VectorStatus::Ok;
}

VectorStatus VectorContext::trimPath(float start, float end, float offsetDegrees, TrimKind kind,
                                     uint64_t sourceId) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!IsValidTrimKind(kind)) {
    return VectorStatus::InvalidInput;
  }
  auto& frame = state.frames.back();
  if (frame.slots.empty()) {
    return VectorStatus::Ok;
  }
  const float offset = offsetDegrees / TrimDegreesPerCycle;
  const float trimStart = start + offset;
  const float trimEnd = end + offset;
  if (!std::isfinite(offset) || !std::isfinite(trimStart) || !std::isfinite(trimEnd)) {
    return VectorStatus::InvalidInput;
  }
  const auto rangeClass = evaluation::ClassifyTrimRange(trimStart, trimEnd);
  if (rangeClass == evaluation::TrimRangeClass::Invalid) {
    return VectorStatus::InvalidInput;
  }
  if (rangeClass == evaluation::TrimRangeClass::Unchanged) {
    return VectorStatus::Ok;
  }
  for (const auto& slot : frame.slots) {
    if (GeometryAccess::TrimDepth(*slot.geometry) >= evaluation::MaxVectorScopeDepth) {
      return state.Fail(VectorStatus::BudgetExceeded);
    }
  }
  if (!CanConsume(state.usedSlots, frame.slots.size(), state.budget.maxSlotCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  if (kind == TrimKind::Continuous) {
    std::vector<std::shared_ptr<const Geometry>> bases = {};
    bases.reserve(frame.slots.size());
    for (const auto& slot : frame.slots) {
      bases.push_back(slot.geometry);
    }
    ContinuousTrimHost host(std::move(bases), sourceId);
    if (!evaluation::ApplyContinuousTrim(&host, trimStart, trimEnd)) {
      return VectorStatus::InvalidInput;
    }
    for (size_t index = 0; index < frame.slots.size(); ++index) {
      frame.slots[index].geometry = std::move(host.updated[index]);
    }
    state.usedSlots += host.createdWrappers;
    return VectorStatus::Ok;
  }
  std::unordered_map<const Geometry*, std::shared_ptr<const Geometry>> wrappers = {};
  wrappers.reserve(frame.slots.size());
  size_t createdWrappers = 0;
  for (auto& slot : frame.slots) {
    const Geometry* base = slot.geometry.get();
    auto found = wrappers.find(base);
    if (found != wrappers.end()) {
      slot.geometry = found->second;
      continue;
    }
    auto wrapper = GeometryAccess::MakeTrim(slot.geometry, trimStart, trimEnd, sourceId, false);
    wrappers.emplace(base, wrapper);
    slot.geometry = std::move(wrapper);
    ++createdWrappers;
  }
  state.usedSlots += createdWrappers;
  return VectorStatus::Ok;
}

VectorStatus VectorContext::repeat(const evaluation::RepeaterCopyValues& values,
                                   evaluation::RepeaterOrder order, uint64_t sourceId) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!IsValidRepeaterOrder(order) || !evaluation::RepeaterCopyValuesAreFinite(values)) {
    return VectorStatus::InvalidInput;
  }
  const auto copies = evaluation::ResolveRepeaterCopies(static_cast<double>(values.copies));
  if (copies.kind == evaluation::RepeaterCopiesKind::Invalid) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  if (copies.kind == evaluation::RepeaterCopiesKind::Negative) {
    return VectorStatus::Ok;
  }
  auto& frame = state.frames.back();
  if (copies.kind == evaluation::RepeaterCopiesKind::Zero) {
    frame.slots.clear();
    frame.paints.clear();
    return VectorStatus::Ok;
  }
  if (frame.slots.empty() && frame.paints.empty()) {
    return VectorStatus::Ok;
  }
  for (const auto& slot : frame.slots) {
    if (slot.copies.size() >= evaluation::MaxVectorScopeDepth) {
      return state.Fail(VectorStatus::BudgetExceeded);
    }
  }
  const auto copyCount = static_cast<size_t>(copies.count);
  size_t slotsNeeded = 0;
  size_t paintsNeeded = 0;
  size_t bindingsPerCopy = 0;
  size_t bindingsNeeded = 0;
  if (!MultiplyChecked(frame.slots.size(), copyCount, &slotsNeeded) ||
      !MultiplyChecked(frame.paints.size(), copyCount, &paintsNeeded)) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  for (const auto& paint : frame.paints) {
    if (!AddChecked(bindingsPerCopy, paint.bindings.size(), &bindingsPerCopy)) {
      return state.Fail(VectorStatus::SizeOverflow);
    }
  }
  if (!MultiplyChecked(bindingsPerCopy, copyCount, &bindingsNeeded)) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  if (!CanConsume(state.usedSlots, slotsNeeded, state.budget.maxSlotCount) ||
      !CanConsume(state.usedPaints, paintsNeeded, state.budget.maxPaintCount) ||
      !CanConsume(state.usedBindings, bindingsNeeded, state.budget.maxBindingCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  const auto maxSlotId = std::numeric_limits<uint64_t>::max();
  if (slotsNeeded > maxSlotId - state.nextSlotId) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  std::unordered_map<uint64_t, size_t> slotIndex = {};
  slotIndex.reserve(frame.slots.size());
  for (size_t index = 0; index < frame.slots.size(); ++index) {
    slotIndex.emplace(frame.slots[index].id, index);
  }
  std::vector<Impl::Slot> newSlots = {};
  std::vector<Impl::Paint> newPaints = {};
  newSlots.reserve(slotsNeeded);
  newPaints.reserve(paintsNeeded);
  Impl::RepeatCopyHost host = {};
  host.originals = &frame.slots;
  host.originalPaints = &frame.paints;
  host.slotIndex = &slotIndex;
  host.newSlots = &newSlots;
  host.newPaints = &newPaints;
  host.firstNewSlotId = state.nextSlotId;
  host.repeaterId = sourceId;
  evaluation::VisitRepeaterCopies(values, order, copies.count, &host);
  if (host.failed) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  frame.slots = std::move(newSlots);
  frame.paints = std::move(newPaints);
  state.nextSlotId += host.createdSlots;
  state.usedSlots += host.createdSlots;
  state.usedPaints += host.createdPaints;
  state.usedBindings += host.createdBindings;
  return VectorStatus::Ok;
}

VectorResult VectorContext::finish() {
  VectorResult result = {};
  auto& state = *impl;
  if (state.Failed()) {
    result.status = state.error;
    return result;
  }
  if (state.frames.size() != 1) {
    result.status = state.Fail(VectorStatus::InvalidGroup);
    return result;
  }
  auto& root = state.frames.back();
  std::unordered_map<uint64_t, size_t> geometryIndex = {};
  geometryIndex.reserve(root.slots.size());
  result.geometries.reserve(root.slots.size());
  for (const auto& slot : root.slots) {
    VectorGeometryEntry entry = {};
    entry.slotId = slot.id;
    entry.geometry = slot.geometry;
    entry.matrix = slot.matrix;
    entry.copies = slot.copies;
    geometryIndex.emplace(slot.id, result.geometries.size());
    result.geometries.push_back(std::move(entry));
  }
  std::vector<bool> bound(result.geometries.size(), false);
  result.paints.reserve(root.paints.size());
  for (const auto& paint : root.paints) {
    VectorPaintEntry entry = {};
    entry.paint = paint.token;
    entry.alpha = paint.alpha;
    entry.bindings.reserve(paint.bindings.size());
    for (const auto& binding : paint.bindings) {
      auto found = geometryIndex.find(binding.slotId);
      if (found == geometryIndex.end()) {
        result = VectorResult{};
        result.status = state.Fail(VectorStatus::InvalidState);
        return result;
      }
      const auto& geometryEntry = result.geometries[found->second];
      VectorPaintBinding boundBinding = {};
      boundBinding.slotId = binding.slotId;
      boundBinding.capturedMatrix = binding.capturedMatrix;
      boundBinding.finalMatrix = geometryEntry.matrix;
      entry.bindings.push_back(boundBinding);
      bound[found->second] = true;
    }
    result.paints.push_back(std::move(entry));
  }
  for (size_t index = 0; index < bound.size(); ++index) {
    if (!bound[index]) {
      result.unboundGeometryIndices.push_back(index);
    }
  }
  result.status = VectorStatus::Ok;
  return result;
}

VectorStatus VectorContext::status() const {
  return impl->error;
}

}  // namespace tgfx::vector
