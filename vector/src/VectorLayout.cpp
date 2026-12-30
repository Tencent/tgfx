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

#include "vector/VectorLayout.h"
#include <cmath>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>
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

bool IsValidTrimKind(TrimKind kind) {
  switch (kind) {
    case TrimKind::Separate:
    case TrimKind::Continuous:
      return true;
  }
  return false;
}

bool IsValidGeometryRole(GeometryRole role) {
  switch (role) {
    case GeometryRole::Shape:
    case GeometryRole::Text:
      return true;
  }
  return false;
}

bool IsValidModifierSelection(VectorModifierSelection selection) {
  switch (selection) {
    case VectorModifierSelection::LiveGeometry:
    case VectorModifierSelection::TextOnly:
      return true;
  }
  return false;
}

bool ModifierSelectionSelects(VectorModifierSelection selection, GeometryRole role) {
  if (selection == VectorModifierSelection::TextOnly) {
    return role == GeometryRole::Text;
  }
  return role == GeometryRole::Shape || role == GeometryRole::Text;
}

bool IsAcceptedModifierOutcome(VectorModifierOutcome outcome) {
  switch (outcome) {
    case VectorModifierOutcome::Unchanged:
    case VectorModifierOutcome::Replaced:
    case VectorModifierOutcome::Removed:
      return true;
    case VectorModifierOutcome::Failed:
      return false;
  }
  return false;
}

bool IsValidMergeOutcome(VectorMergeOutcome outcome) {
  switch (outcome) {
    case VectorMergeOutcome::NoGeometry:
    case VectorMergeOutcome::ReplaceEmpty:
    case VectorMergeOutcome::Replace:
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

size_t HashCombine(size_t seed, size_t value) {
  return seed ^ (value + static_cast<size_t>(0x9e3779b97f4a7c15ULL) + (seed << 6) + (seed >> 2));
}

size_t HashFloat(float value) {
  const float normalized = value == 0.0f ? 0.0f : value;
  return std::hash<float>{}(normalized);
}

bool TrimStepFieldsEqual(const TrimStep& left, const TrimStep& right) {
  return left.modifierId == right.modifierId && left.action == right.action &&
         left.reverseInput == right.reverseInput && left.localStart == right.localStart &&
         left.localEnd == right.localEnd;
}

// Recipe identity is (geometryId, trims) with content equality; trims points at a slot-owned
// vector that stays alive while the lookup container is in use.
struct RecipeKey {
  GeometryId geometryId = 0;
  const std::vector<TrimStep>* trims = nullptr;

  bool operator==(const RecipeKey& other) const {
    if (geometryId != other.geometryId) {
      return false;
    }
    if (trims == other.trims) {
      return true;
    }
    if (trims == nullptr || other.trims == nullptr || trims->size() != other.trims->size()) {
      return false;
    }
    for (size_t index = 0; index < trims->size(); ++index) {
      if (!TrimStepFieldsEqual((*trims)[index], (*other.trims)[index])) {
        return false;
      }
    }
    return true;
  }
};

struct RecipeKeyHash {
  size_t operator()(const RecipeKey& key) const {
    size_t seed = std::hash<GeometryId>{}(key.geometryId);
    if (key.trims == nullptr) {
      return seed;
    }
    for (const auto& step : *key.trims) {
      seed = HashCombine(seed, std::hash<uint64_t>{}(step.modifierId));
      seed = HashCombine(seed, std::hash<unsigned int>{}(static_cast<unsigned int>(step.action)));
      seed = HashCombine(seed, std::hash<bool>{}(step.reverseInput));
      seed = HashCombine(seed, HashFloat(step.localStart));
      seed = HashCombine(seed, HashFloat(step.localEnd));
    }
    return seed;
  }
};

}  // namespace

struct VectorLayout::Impl {
  struct Slot {
    uint64_t instanceId = 0;
    GeometryId geometryId = 0;
    GeometryRole role = GeometryRole::Shape;
    std::vector<TrimStep> trims = {};
    bool dropped = false;
    Matrix matrix = {};
    std::vector<RepeaterCopyStep> copies = {};
  };

  struct Binding {
    uint64_t instanceId = 0;
    Matrix bindingMatrix = {};
  };

  struct Style {
    StyleId styleId = 0;
    float opacity = 1.0f;
    std::vector<Binding> bindings = {};
  };

  struct PendingRepeat {
    bool active = false;
    evaluation::RepeaterCopyValues values = {};
    evaluation::RepeaterOrder order = evaluation::RepeaterOrder::AboveOriginal;
    uint64_t repeaterId = 0;
    int copyCount = 0;
    size_t slotsNeeded = 0;
    size_t stylesNeeded = 0;
    size_t bindingsNeeded = 0;
  };

  struct Frame {
    Matrix matrix = {};
    float alpha = 1.0f;
    std::vector<Slot> slots = {};
    std::vector<Style> styles = {};
    PendingRepeat pending = {};
  };

  struct RepeatBindingHost {
    const std::unordered_map<uint64_t, size_t>* slotIndex = nullptr;
    uint64_t baseInstanceId = 0;

    bool rebindBinding(const Binding& source, std::vector<Binding>* out) const {
      if (slotIndex == nullptr || out == nullptr) {
        return false;
      }
      const auto found = slotIndex->find(source.instanceId);
      if (found == slotIndex->end()) {
        return false;
      }
      Binding bound = {};
      bound.instanceId = baseInstanceId + static_cast<uint64_t>(found->second);
      bound.bindingMatrix = source.bindingMatrix;
      out->push_back(bound);
      return true;
    }
  };

  struct RepeatCopyHost {
    const std::vector<Slot>* originals = nullptr;
    const std::vector<Style>* originalStyles = nullptr;
    const std::unordered_map<uint64_t, size_t>* slotIndex = nullptr;
    std::vector<Slot>* newSlots = nullptr;
    std::vector<Style>* newStyles = nullptr;
    uint64_t firstNewInstanceId = 0;
    uint64_t repeaterId = 0;
    size_t createdSlots = 0;
    size_t createdStyles = 0;
    size_t createdBindings = 0;
    bool failed = false;

    void visitCopy(const evaluation::RepeaterCopyResult& copy, size_t copyIndex) {
      if (failed) {
        return;
      }
      const Matrix repeatMatrix = {copy.pose.a, copy.pose.c, copy.pose.tx,
                                   copy.pose.b, copy.pose.d, copy.pose.ty};
      const size_t copySlotCount = originals->size();
      const uint64_t baseInstanceId = firstNewInstanceId + static_cast<uint64_t>(createdSlots);
      for (size_t index = 0; index < copySlotCount; ++index) {
        const auto& original = (*originals)[index];
        const Matrix composed = ComposeMatrix(repeatMatrix, original.matrix);
        if (!IsFiniteMatrix(composed)) {
          failed = true;
          return;
        }
        Slot slot = {};
        slot.instanceId = baseInstanceId + static_cast<uint64_t>(index);
        slot.geometryId = original.geometryId;
        slot.role = original.role;
        slot.trims = original.trims;
        slot.dropped = original.dropped;
        slot.matrix = composed;
        slot.copies.reserve(original.copies.size() + 1);
        slot.copies.push_back({repeaterId, copyIndex});
        slot.copies.insert(slot.copies.end(), original.copies.begin(), original.copies.end());
        newSlots->push_back(std::move(slot));
      }
      for (const auto& original : *originalStyles) {
        const float opacity = original.opacity * copy.alpha;
        if (!std::isfinite(opacity)) {
          failed = true;
          return;
        }
        Style style = {};
        style.styleId = original.styleId;
        style.opacity = opacity;
        RepeatBindingHost binder = {};
        binder.slotIndex = slotIndex;
        binder.baseInstanceId = baseInstanceId;
        if (!evaluation::RebindRepeaterCopyBindings(original.bindings, &style.bindings, &binder)) {
          failed = true;
          return;
        }
        newStyles->push_back(std::move(style));
      }
      createdSlots += copySlotCount;
      createdStyles += originalStyles->size();
      for (const auto& original : *originalStyles) {
        createdBindings += original.bindings.size();
      }
    }
  };

  VectorBudget budget = {};
  VectorStatus error = VectorStatus::Ok;
  uint64_t nextInstanceId = 1;
  size_t usedSlots = 0;
  size_t usedStyleCount = 0;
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

  VectorStatus FlushPending(Frame& frame);
  VectorStatus CloseGroup();
  VectorStatus ApplySeparateTrim(Frame& frame, float trimStart, float trimEnd, uint64_t modifierId);
  VectorStatus ApplyContinuousTrim(Frame& frame, float trimStart, float trimEnd,
                                   uint64_t modifierId, const GeometryEvaluator* evaluator);
  VectorStatus ApplyModifier(uint64_t modifierId, VectorModifierSelection selection,
                             const VectorModifierHost* host);
  VectorStatus MergePath(uint64_t modifierId, const VectorMergeHost* host);
  static VectorModifierInput MakeModifierInput(const Slot& slot, uint64_t modifierId);
  static void CommitModifierResults(Frame& frame, const std::vector<size_t>& selectedIndices,
                                    const std::vector<VectorModifierResult>& outputs);
};

VectorStatus VectorLayout::Impl::FlushPending(Frame& frame) {
  if (!frame.pending.active) {
    return VectorStatus::Ok;
  }
  const PendingRepeat pending = frame.pending;
  if (pending.slotsNeeded > std::numeric_limits<uint64_t>::max() - nextInstanceId) {
    frame.pending = {};
    return Fail(VectorStatus::SizeOverflow);
  }
  std::unordered_map<uint64_t, size_t> slotIndex = {};
  slotIndex.reserve(frame.slots.size());
  for (size_t index = 0; index < frame.slots.size(); ++index) {
    slotIndex.emplace(frame.slots[index].instanceId, index);
  }
  std::vector<Slot> newSlots = {};
  std::vector<Style> newStyles = {};
  newSlots.reserve(pending.slotsNeeded);
  newStyles.reserve(pending.stylesNeeded);
  RepeatCopyHost host = {};
  host.originals = &frame.slots;
  host.originalStyles = &frame.styles;
  host.slotIndex = &slotIndex;
  host.newSlots = &newSlots;
  host.newStyles = &newStyles;
  host.firstNewInstanceId = nextInstanceId;
  host.repeaterId = pending.repeaterId;
  evaluation::VisitRepeaterCopies(pending.values, pending.order, pending.copyCount, &host);
  if (host.failed) {
    frame.pending = {};
    return Fail(VectorStatus::SizeOverflow);
  }
  frame.slots = std::move(newSlots);
  frame.styles = std::move(newStyles);
  frame.pending = {};
  nextInstanceId += host.createdSlots;
  usedSlots += host.createdSlots;
  usedStyleCount += host.createdStyles;
  usedBindings += host.createdBindings;
  return VectorStatus::Ok;
}

VectorStatus VectorLayout::Impl::CloseGroup() {
  Frame& child = frames.back();
  for (auto& slot : child.slots) {
    const Matrix composed = ComposeMatrix(child.matrix, slot.matrix);
    if (!IsFiniteMatrix(composed)) {
      return Fail(VectorStatus::SizeOverflow);
    }
    slot.matrix = composed;
  }
  for (auto& style : child.styles) {
    const float opacity = style.opacity * child.alpha;
    if (!std::isfinite(opacity)) {
      return Fail(VectorStatus::SizeOverflow);
    }
    style.opacity = opacity;
  }
  Frame closed = std::move(frames.back());
  frames.pop_back();
  Frame& parent = frames.back();
  parent.slots.reserve(parent.slots.size() + closed.slots.size());
  for (auto& slot : closed.slots) {
    parent.slots.push_back(std::move(slot));
  }
  parent.styles.reserve(parent.styles.size() + closed.styles.size());
  for (auto& style : closed.styles) {
    parent.styles.push_back(std::move(style));
  }
  return VectorStatus::Ok;
}

VectorStatus VectorLayout::Impl::ApplySeparateTrim(Frame& frame, float trimStart, float trimEnd,
                                                   uint64_t modifierId) {
  for (const auto& slot : frame.slots) {
    if (slot.trims.size() >= evaluation::MaxVectorScopeDepth) {
      return Fail(VectorStatus::BudgetExceeded);
    }
  }
  std::unordered_set<RecipeKey, RecipeKeyHash> uniqueRecipes = {};
  uniqueRecipes.reserve(frame.slots.size());
  for (const auto& slot : frame.slots) {
    uniqueRecipes.insert(RecipeKey{slot.geometryId, &slot.trims});
  }
  const size_t createdWrappers = uniqueRecipes.size();
  if (!CanConsume(usedSlots, createdWrappers, budget.maxSlotCount)) {
    return Fail(VectorStatus::BudgetExceeded);
  }
  const TrimStep step = {modifierId, evaluation::TrimSlotAction::Apply, false, trimStart, trimEnd};
  for (auto& slot : frame.slots) {
    slot.trims.push_back(step);
  }
  usedSlots += createdWrappers;
  return VectorStatus::Ok;
}

VectorStatus VectorLayout::Impl::ApplyContinuousTrim(Frame& frame, float trimStart, float trimEnd,
                                                     uint64_t modifierId,
                                                     const GeometryEvaluator* evaluator) {
  for (const auto& slot : frame.slots) {
    if (slot.trims.size() >= evaluation::MaxVectorScopeDepth) {
      return Fail(VectorStatus::BudgetExceeded);
    }
  }
  const size_t slotCount = frame.slots.size();
  if (!CanConsume(usedSlots, slotCount, budget.maxSlotCount)) {
    return Fail(VectorStatus::BudgetExceeded);
  }
  if (evaluator == nullptr) {
    return Fail(VectorStatus::EvaluationFailed);
  }
  std::unordered_map<RecipeKey, size_t, RecipeKeyHash> recipeIndex = {};
  recipeIndex.reserve(slotCount);
  std::vector<float> uniqueLengths = {};
  uniqueLengths.reserve(slotCount);
  std::vector<float> orderedLengths(slotCount, 0.0f);
  for (size_t index = 0; index < slotCount; ++index) {
    const auto& slot = frame.slots[index];
    const RecipeKey key = {slot.geometryId, &slot.trims};
    const auto found = recipeIndex.find(key);
    size_t recipeSlot = 0;
    if (found == recipeIndex.end()) {
      float length = 0.0f;
      if (!evaluator->measureLength(slot.geometryId, slot.trims, &length) ||
          !std::isfinite(length) || length < 0.0f) {
        return Fail(VectorStatus::EvaluationFailed);
      }
      recipeSlot = uniqueLengths.size();
      uniqueLengths.push_back(length);
      recipeIndex.emplace(key, recipeSlot);
    } else {
      recipeSlot = found->second;
    }
    orderedLengths[index] = uniqueLengths[recipeSlot];
  }
  std::vector<evaluation::TrimSlotPlan> plans = {};
  if (!evaluation::PlanContinuousTrim(orderedLengths, trimStart, trimEnd, &plans) ||
      plans.size() != slotCount) {
    return Fail(VectorStatus::EvaluationFailed);
  }
  for (size_t index = 0; index < slotCount; ++index) {
    const auto& plan = plans[index];
    TrimStep step = {};
    step.modifierId = modifierId;
    step.action = plan.action;
    step.reverseInput = plan.reverseInput;
    step.localStart = plan.localStart;
    step.localEnd = plan.localEnd;
    auto& slot = frame.slots[index];
    slot.trims.push_back(step);
    if (plan.action == evaluation::TrimSlotAction::Drop) {
      slot.dropped = true;
    }
  }
  usedSlots += slotCount;
  return VectorStatus::Ok;
}

VectorModifierInput VectorLayout::Impl::MakeModifierInput(const Slot& slot, uint64_t modifierId) {
  VectorModifierInput input = {};
  input.modifierId = modifierId;
  input.instanceId = slot.instanceId;
  input.geometryId = slot.geometryId;
  input.role = slot.role;
  input.trims = &slot.trims;
  input.matrix = slot.matrix;
  return input;
}

void VectorLayout::Impl::CommitModifierResults(Frame& frame,
                                               const std::vector<size_t>& selectedIndices,
                                               const std::vector<VectorModifierResult>& outputs) {
  std::unordered_set<uint64_t> removedInstanceIds = {};
  bool hasRemoved = false;
  for (size_t position = 0; position < selectedIndices.size(); ++position) {
    const size_t slotIndex = selectedIndices[position];
    const VectorModifierResult& output = outputs[position];
    if (output.outcome == VectorModifierOutcome::Replaced) {
      Slot& slot = frame.slots[slotIndex];
      slot.geometryId = output.geometryId;
      slot.role = output.role;
      slot.trims.clear();
      slot.dropped = false;
      continue;
    }
    if (output.outcome == VectorModifierOutcome::Removed) {
      removedInstanceIds.insert(frame.slots[slotIndex].instanceId);
      hasRemoved = true;
    }
  }
  if (!hasRemoved) {
    return;
  }
  std::vector<Slot> remainingSlots = {};
  remainingSlots.reserve(frame.slots.size() - removedInstanceIds.size());
  for (auto& slot : frame.slots) {
    if (removedInstanceIds.find(slot.instanceId) == removedInstanceIds.end()) {
      remainingSlots.push_back(std::move(slot));
    }
  }
  frame.slots = std::move(remainingSlots);
  for (auto& style : frame.styles) {
    std::vector<Binding> remainingBindings = {};
    remainingBindings.reserve(style.bindings.size());
    for (auto& binding : style.bindings) {
      if (removedInstanceIds.find(binding.instanceId) == removedInstanceIds.end()) {
        remainingBindings.push_back(std::move(binding));
      }
    }
    style.bindings = std::move(remainingBindings);
  }
}

VectorStatus VectorLayout::Impl::ApplyModifier(uint64_t modifierId,
                                               VectorModifierSelection selection,
                                               const VectorModifierHost* host) {
  Frame& frame = frames.back();
  bool hasSelectedSlot = false;
  for (const auto& slot : frame.slots) {
    if (ModifierSelectionSelects(selection, slot.role)) {
      hasSelectedSlot = true;
      break;
    }
  }
  if (!hasSelectedSlot) {
    return VectorStatus::Ok;
  }
  const VectorStatus flushStatus = FlushPending(frame);
  if (flushStatus != VectorStatus::Ok) {
    return flushStatus;
  }
  std::vector<size_t> selectedIndices = {};
  selectedIndices.reserve(frame.slots.size());
  for (size_t index = 0; index < frame.slots.size(); ++index) {
    if (ModifierSelectionSelects(selection, frame.slots[index].role)) {
      selectedIndices.push_back(index);
    }
  }
  if (selectedIndices.empty()) {
    return VectorStatus::Ok;
  }
  std::vector<VectorModifierInput> inputs = {};
  inputs.reserve(selectedIndices.size());
  for (const auto slotIndex : selectedIndices) {
    inputs.push_back(MakeModifierInput(frame.slots[slotIndex], modifierId));
  }
  std::vector<VectorModifierResult> outputs = {};
  if (!host->evaluate(inputs, &outputs) || outputs.size() != inputs.size()) {
    return Fail(VectorStatus::EvaluationFailed);
  }
  for (const auto& output : outputs) {
    if (!IsAcceptedModifierOutcome(output.outcome)) {
      return Fail(VectorStatus::EvaluationFailed);
    }
    if (output.outcome == VectorModifierOutcome::Replaced && !IsValidGeometryRole(output.role)) {
      return Fail(VectorStatus::EvaluationFailed);
    }
  }
  CommitModifierResults(frame, selectedIndices, outputs);
  return VectorStatus::Ok;
}

VectorStatus VectorLayout::Impl::MergePath(uint64_t modifierId, const VectorMergeHost* host) {
  Frame& frame = frames.back();
  bool hasLiveSlot = false;
  for (const auto& slot : frame.slots) {
    if (ModifierSelectionSelects(VectorModifierSelection::LiveGeometry, slot.role)) {
      hasLiveSlot = true;
      break;
    }
  }
  if (!hasLiveSlot) {
    return VectorStatus::Ok;
  }
  const VectorStatus flushStatus = FlushPending(frame);
  if (flushStatus != VectorStatus::Ok) {
    return flushStatus;
  }
  std::vector<VectorModifierInput> inputs = {};
  inputs.reserve(frame.slots.size());
  for (const auto& slot : frame.slots) {
    if (ModifierSelectionSelects(VectorModifierSelection::LiveGeometry, slot.role)) {
      inputs.push_back(MakeModifierInput(slot, modifierId));
    }
  }
  if (inputs.empty()) {
    return VectorStatus::Ok;
  }
  VectorMergeResult result = {};
  if (!host->evaluate(inputs, &result)) {
    return Fail(VectorStatus::EvaluationFailed);
  }
  if (!IsValidMergeOutcome(result.outcome)) {
    return Fail(VectorStatus::EvaluationFailed);
  }
  if (result.outcome == VectorMergeOutcome::Replace && !IsValidGeometryRole(result.role)) {
    return Fail(VectorStatus::EvaluationFailed);
  }
  if (result.outcome == VectorMergeOutcome::NoGeometry) {
    return VectorStatus::Ok;
  }
  if (result.outcome == VectorMergeOutcome::ReplaceEmpty) {
    frame.slots.clear();
    frame.styles.clear();
    frame.pending = {};
    return VectorStatus::Ok;
  }
  if (!CanConsume(usedSlots, 1, budget.maxSlotCount)) {
    return Fail(VectorStatus::BudgetExceeded);
  }
  if (nextInstanceId == std::numeric_limits<uint64_t>::max()) {
    return Fail(VectorStatus::SizeOverflow);
  }
  Slot slot = {};
  slot.instanceId = nextInstanceId;
  slot.geometryId = result.geometryId;
  slot.role = result.role;
  slot.matrix = Matrix{};
  frame.slots.clear();
  frame.styles.clear();
  frame.pending = {};
  frame.slots.push_back(std::move(slot));
  nextInstanceId += 1;
  usedSlots += 1;
  return VectorStatus::Ok;
}

VectorLayout::VectorLayout(VectorBudget budget) : impl(std::make_unique<Impl>()) {
  impl->budget = budget;
}

VectorLayout::~VectorLayout() = default;

VectorStatus VectorLayout::beginGroup(const Matrix& matrix, float alpha) {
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
  const VectorStatus flushStatus = state.FlushPending(state.frames.back());
  if (flushStatus != VectorStatus::Ok) {
    return flushStatus;
  }
  Impl::Frame frame = {};
  frame.matrix = matrix;
  frame.alpha = alpha;
  state.frames.push_back(std::move(frame));
  return VectorStatus::Ok;
}

VectorStatus VectorLayout::endGroup() {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (state.frames.size() <= 1) {
    return state.Fail(VectorStatus::InvalidGroup);
  }
  const VectorStatus flushStatus = state.FlushPending(state.frames.back());
  if (flushStatus != VectorStatus::Ok) {
    return flushStatus;
  }
  return state.CloseGroup();
}

VectorStatus VectorLayout::addGeometry(GeometryId geometryId, const Matrix& matrix,
                                       size_t pointCount, GeometryRole role) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!IsFiniteMatrix(matrix) || !IsValidGeometryRole(role)) {
    return VectorStatus::InvalidInput;
  }
  Impl::Frame& frame = state.frames.back();
  const VectorStatus flushStatus = state.FlushPending(frame);
  if (flushStatus != VectorStatus::Ok) {
    return flushStatus;
  }
  if (!CanConsume(state.usedGeometryPoints, pointCount, state.budget.maxGeometryPointCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  if (!CanConsume(state.usedSlots, 1, state.budget.maxSlotCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  if (state.nextInstanceId == std::numeric_limits<uint64_t>::max()) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  Impl::Slot slot = {};
  slot.instanceId = state.nextInstanceId;
  slot.geometryId = geometryId;
  slot.role = role;
  slot.matrix = matrix;
  state.nextInstanceId += 1;
  state.usedSlots += 1;
  state.usedGeometryPoints += pointCount;
  frame.slots.push_back(std::move(slot));
  return VectorStatus::Ok;
}

VectorStatus VectorLayout::addStyle(const StyleToken& style) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!std::isfinite(style.alpha)) {
    return VectorStatus::InvalidInput;
  }
  Impl::Frame& frame = state.frames.back();
  const VectorStatus flushStatus = state.FlushPending(frame);
  if (flushStatus != VectorStatus::Ok) {
    return flushStatus;
  }
  if (frame.slots.empty()) {
    return VectorStatus::Ok;
  }
  const size_t bindingCount = frame.slots.size();
  if (!CanConsume(state.usedStyleCount, 1, state.budget.maxStyleCount) ||
      !CanConsume(state.usedBindings, bindingCount, state.budget.maxBindingCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  Impl::Style created = {};
  created.styleId = style.styleId;
  created.opacity = style.alpha;
  created.bindings.reserve(bindingCount);
  for (const auto& slot : frame.slots) {
    Impl::Binding binding = {};
    binding.instanceId = slot.instanceId;
    binding.bindingMatrix = slot.matrix;
    created.bindings.push_back(binding);
  }
  frame.styles.push_back(std::move(created));
  state.usedStyleCount += 1;
  state.usedBindings += bindingCount;
  return VectorStatus::Ok;
}

VectorStatus VectorLayout::trimPath(float start, float end, float offsetDegrees, TrimKind kind,
                                    uint64_t modifierId, const GeometryEvaluator* evaluator) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (!IsValidTrimKind(kind)) {
    return VectorStatus::InvalidInput;
  }
  Impl::Frame& frame = state.frames.back();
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
  const VectorStatus flushStatus = state.FlushPending(frame);
  if (flushStatus != VectorStatus::Ok) {
    return flushStatus;
  }
  if (kind == TrimKind::Continuous) {
    return state.ApplyContinuousTrim(frame, trimStart, trimEnd, modifierId, evaluator);
  }
  return state.ApplySeparateTrim(frame, trimStart, trimEnd, modifierId);
}

VectorStatus VectorLayout::repeat(const evaluation::RepeaterCopyValues& values,
                                  evaluation::RepeaterOrder order, uint64_t repeaterId) {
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
  Impl::Frame& frame = state.frames.back();
  if (copies.kind == evaluation::RepeaterCopiesKind::Zero) {
    const VectorStatus flushStatus = state.FlushPending(frame);
    if (flushStatus != VectorStatus::Ok) {
      return flushStatus;
    }
    frame.slots.clear();
    frame.styles.clear();
    frame.pending = {};
    return VectorStatus::Ok;
  }
  const VectorStatus flushStatus = state.FlushPending(frame);
  if (flushStatus != VectorStatus::Ok) {
    return flushStatus;
  }
  if (frame.slots.empty() && frame.styles.empty()) {
    return VectorStatus::Ok;
  }
  for (const auto& slot : frame.slots) {
    if (slot.copies.size() >= evaluation::MaxVectorScopeDepth) {
      return state.Fail(VectorStatus::BudgetExceeded);
    }
  }
  const auto copyCount = static_cast<size_t>(copies.count);
  size_t slotsNeeded = 0;
  size_t stylesNeeded = 0;
  size_t bindingsPerCopy = 0;
  size_t bindingsNeeded = 0;
  if (!MultiplyChecked(frame.slots.size(), copyCount, &slotsNeeded) ||
      !MultiplyChecked(frame.styles.size(), copyCount, &stylesNeeded)) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  for (const auto& style : frame.styles) {
    if (!AddChecked(bindingsPerCopy, style.bindings.size(), &bindingsPerCopy)) {
      return state.Fail(VectorStatus::SizeOverflow);
    }
  }
  if (!MultiplyChecked(bindingsPerCopy, copyCount, &bindingsNeeded)) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  if (!CanConsume(state.usedSlots, slotsNeeded, state.budget.maxSlotCount) ||
      !CanConsume(state.usedStyleCount, stylesNeeded, state.budget.maxStyleCount) ||
      !CanConsume(state.usedBindings, bindingsNeeded, state.budget.maxBindingCount)) {
    return state.Fail(VectorStatus::BudgetExceeded);
  }
  if (slotsNeeded > std::numeric_limits<uint64_t>::max() - state.nextInstanceId) {
    return state.Fail(VectorStatus::SizeOverflow);
  }
  Impl::PendingRepeat pending = {};
  pending.active = true;
  pending.values = values;
  pending.order = order;
  pending.repeaterId = repeaterId;
  pending.copyCount = copies.count;
  pending.slotsNeeded = slotsNeeded;
  pending.stylesNeeded = stylesNeeded;
  pending.bindingsNeeded = bindingsNeeded;
  frame.pending = pending;
  return VectorStatus::Ok;
}

VectorStatus VectorLayout::applyModifier(uint64_t modifierId, VectorModifierSelection selection,
                                         const VectorModifierHost* host) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (host == nullptr || !IsValidModifierSelection(selection)) {
    return VectorStatus::InvalidInput;
  }
  return state.ApplyModifier(modifierId, selection, host);
}

VectorStatus VectorLayout::mergePath(uint64_t modifierId, const VectorMergeHost* host) {
  auto& state = *impl;
  if (state.Failed()) {
    return state.error;
  }
  if (host == nullptr) {
    return VectorStatus::InvalidInput;
  }
  return state.MergePath(modifierId, host);
}

VectorLayoutResult VectorLayout::finish(const Matrix& rootMatrix, float rootAlpha) {
  VectorLayoutResult result = {};
  auto& state = *impl;
  if (state.Failed()) {
    result.status = state.error;
    return result;
  }
  if (!IsFiniteMatrix(rootMatrix) || !std::isfinite(rootAlpha)) {
    result.status = state.Fail(VectorStatus::SizeOverflow);
    return result;
  }
  if (state.frames.size() != 1) {
    result.status = state.Fail(VectorStatus::InvalidGroup);
    return result;
  }
  const Impl::Frame& root = state.frames.back();
  result.hasTrailingRepeat = root.pending.active;
  if (root.pending.active) {
    result.trailingRepeat.values = root.pending.values;
    result.trailingRepeat.order = root.pending.order;
    result.trailingRepeat.repeaterId = root.pending.repeaterId;
    result.trailingRepeat.rootMatrix = rootMatrix;
    result.trailingRepeat.rootAlpha = rootAlpha;
  }
  std::unordered_map<uint64_t, size_t> instanceIndex = {};
  instanceIndex.reserve(root.slots.size());
  result.geometries.reserve(root.slots.size());
  for (const auto& slot : root.slots) {
    const Matrix composed = root.pending.active ? slot.matrix : ComposeMatrix(rootMatrix, slot.matrix);
    if (!IsFiniteMatrix(composed)) {
      result = VectorLayoutResult{};
      result.status = state.Fail(VectorStatus::SizeOverflow);
      return result;
    }
    VectorGeometryEntry entry = {};
    entry.instanceId = slot.instanceId;
    entry.geometryId = slot.geometryId;
    entry.role = slot.role;
    entry.trims = slot.trims;
    entry.dropped = slot.dropped;
    entry.matrix = composed;
    entry.copies = slot.copies;
    instanceIndex.emplace(slot.instanceId, result.geometries.size());
    result.geometries.push_back(std::move(entry));
  }
  std::vector<bool> bound(result.geometries.size(), false);
  result.styles.reserve(root.styles.size());
  for (const auto& style : root.styles) {
    const float opacity = root.pending.active ? style.opacity : style.opacity * rootAlpha;
    if (!std::isfinite(opacity)) {
      result = VectorLayoutResult{};
      result.status = state.Fail(VectorStatus::SizeOverflow);
      return result;
    }
    VectorStyleEntry entry = {};
    entry.styleId = style.styleId;
    entry.opacity = opacity;
    entry.bindings.reserve(style.bindings.size());
    for (const auto& binding : style.bindings) {
      const auto found = instanceIndex.find(binding.instanceId);
      if (found == instanceIndex.end()) {
        result = VectorLayoutResult{};
        result.status = state.Fail(VectorStatus::InvalidState);
        return result;
      }
      VectorStyleBinding boundEntry = {};
      boundEntry.instanceId = binding.instanceId;
      boundEntry.bindingMatrix = binding.bindingMatrix;
      boundEntry.finalMatrix = result.geometries[found->second].matrix;
      entry.bindings.push_back(boundEntry);
      bound[found->second] = true;
    }
    result.styles.push_back(std::move(entry));
  }
  for (size_t index = 0; index < bound.size(); ++index) {
    if (!bound[index]) {
      result.unboundGeometryIndices.push_back(index);
    }
  }
  result.status = VectorStatus::Ok;
  return result;
}

VectorLayoutResult VectorLayout::finish() {
  return finish(Matrix{}, 1.0f);
}

VectorStatus VectorLayout::status() const {
  return impl->error;
}

}  // namespace tgfx::vector
