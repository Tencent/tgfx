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
#include <memory>
#include <vector>
#include "vector/Matrix.h"
#include "vector/RepeaterGeometry.h"
#include "vector/TrimPathPlan.h"

namespace tgfx::vector {

using GeometryId = uint64_t;
using StyleId = uint64_t;

// Host-provided base opacity, multiplied by enclosing group alpha and repeater copy alpha.
struct StyleToken {
  StyleId styleId = 0;
  float alpha = 1.0f;
};

// One trim modifier recorded on a geometry recipe. Keep leaves input unchanged; Drop yields an
// empty dropped geometry; Apply reverses input when reverseInput is true and keeps
// [localStart, localEnd] normalized to path length.
struct TrimStep {
  uint64_t modifierId = 0;
  evaluation::TrimSlotAction action = evaluation::TrimSlotAction::Apply;
  bool reverseInput = false;
  float localStart = 0.0f;
  float localEnd = 0.0f;
};

enum class TrimKind : uint8_t { Separate, Continuous };

// Role of one live geometry slot. Shape and Text slots are both live geometry; text modifiers
// select only Text slots.
enum class GeometryRole : uint8_t { Shape, Text };

/**
 * Result of one VectorLayout mutation or of the finished layout.
 * Ok accepts the operation. InvalidInput rejects only the current call without changing the scope
 * or status(). InvalidGroup, GroupDepthExceeded, BudgetExceeded, SizeOverflow, InvalidState and
 * EvaluationFailed are structural failures: the failing call has no effect, the layout keeps the
 * first failure, later mutations return that status and finish() returns an empty result with
 * that status.
 */
enum class VectorStatus : uint8_t {
  Ok = 0,
  InvalidInput,
  InvalidGroup,
  GroupDepthExceeded,
  BudgetExceeded,
  SizeOverflow,
  InvalidState,
  EvaluationFailed,
};

/**
 * Allocation limits for one VectorLayout. Counters cover the layout lifetime, including trim
 * wrapper recipes, repeat copies and entries moved by closed groups, and are checked before any
 * allocation or vector growth.
 */
struct VectorBudget {
  // Maximum geometry slots and trim wrapper recipes created across the layout lifetime.
  size_t maxSlotCount = 200000;
  // Maximum styles created by addStyle and repeat copies.
  size_t maxStyleCount = 200000;
  // Maximum style-to-slot bindings created by addStyle and repeat copies.
  size_t maxBindingCount = 1000000;
  // Maximum caller-reported geometry points accepted by addGeometry.
  size_t maxGeometryPointCount = 1000000;
};

// One repeater copy step in a geometry entry's provenance chain, ordered outermost first: a new
// repeat prepends its step.
struct RepeaterCopyStep {
  uint64_t repeaterId = 0;
  size_t copyIndex = 0;
};

struct VectorGeometryEntry {
  uint64_t instanceId = 0;    // unique within result, non-zero
  GeometryId geometryId = 0;  // opaque host geometry reference
  GeometryRole role = GeometryRole::Shape;
  std::vector<TrimStep> trims = {};  // in application order
  bool dropped = false;              // Drop trim or inherited dropped base
  Matrix matrix = {};                // final local->root transform
  std::vector<RepeaterCopyStep> copies = {};
};

struct VectorStyleBinding {
  uint64_t instanceId = 0;
  Matrix bindingMatrix = {};  // slot matrix captured when addStyle ran
  Matrix finalMatrix = {};    // final matrix of referenced instance
};

struct VectorStyleEntry {
  StyleId styleId = 0;
  float opacity = 1.0f;  // token alpha * enclosing group alpha * copy alpha
  std::vector<VectorStyleBinding> bindings = {};
};

struct TrailingRepeat {
  evaluation::RepeaterCopyValues values = {};
  evaluation::RepeaterOrder order = evaluation::RepeaterOrder::AboveOriginal;
  uint64_t repeaterId = 0;
  Matrix rootMatrix = {};
  float rootAlpha = 1.0f;
};

/**
 * Value result of finish(). When hasTrailingRepeat is true, geometries and styles hold the base
 * entries before a root-scope trailing repeat: matrices, binding finalMatrix values and style
 * opacity are in the root scope before the copy and output transforms. Hosts should use
 * VisitVectorLayoutResult to apply these transforms and prepend {repeaterId, copyIndex} to
 * entry.copies. unboundGeometryIndices covers the reported base entries.
 */
struct VectorLayoutResult {
  VectorStatus status = VectorStatus::Ok;
  std::vector<VectorGeometryEntry> geometries = {};
  std::vector<VectorStyleEntry> styles = {};
  std::vector<size_t> unboundGeometryIndices = {};
  bool hasTrailingRepeat = false;
  TrailingRepeat trailingRepeat = {};
  bool ok() const {
    return status == VectorStatus::Ok;
  }
};

/**
 * One copy delivered to VisitVectorLayoutResult. Without a trailing repeat hasRepeat is false,
 * copyMatrix is the identity and copyAlpha is 1. With a trailing repeat hasRepeat is true,
 * copyMatrix is the copy pose matrix and copyAlpha is the copy alpha factor.
 */
struct VectorVisitCopy {
  bool hasRepeat = false;
  uint64_t repeaterId = 0;
  size_t copyIndex = 0;
  Matrix copyMatrix = {};
  float copyAlpha = 1.0f;
  Matrix rootMatrix = {};
  float rootAlpha = 1.0f;

  // Apply the copy in scope space, then move to output space. Binding matrices stay unchanged.
  Matrix mapMatrix(const Matrix& matrix) const {
    return hasRepeat ? ComposeMatrix(rootMatrix, ComposeMatrix(copyMatrix, matrix)) : matrix;
  }

  float mapOpacity(float opacity) const {
    return hasRepeat ? (opacity * copyAlpha) * rootAlpha : opacity;
  }
};

/**
 * Streams finished layout entries to host->visitCopy(copy, geometries, styles) without building
 * an expanded copy list. Without a trailing repeat visitCopy is called once with hasRepeat false
 * and its result is returned. With a trailing repeat Ready copies are visited in draw order using
 * the same copy validation and evaluation as RepeaterGeometry.h; visitCopy returning false stops
 * the traversal immediately and returns false. An unsuccessful result, null host, non-finite
 * trailing values or an invalid copies plan returns false.
 */
template <typename Host>
bool VisitVectorLayoutResult(const VectorLayoutResult& result, Host* host) {
  if (!result.ok() || host == nullptr) {
    return false;
  }
  if (!result.hasTrailingRepeat) {
    const VectorVisitCopy copy = {};
    return host->visitCopy(copy, result.geometries, result.styles);
  }
  const TrailingRepeat& trailing = result.trailingRepeat;
  if (!evaluation::RepeaterCopyValuesAreFinite(trailing.values)) {
    return false;
  }
  const evaluation::RepeaterCopiesPlan plan =
      evaluation::ResolveRepeaterCopies(static_cast<double>(trailing.values.copies));
  if (plan.kind == evaluation::RepeaterCopiesKind::Invalid) {
    return false;
  }
  const evaluation::RepeaterDrawOrder drawOrder =
      evaluation::RepeaterDrawOrderFor(trailing.order, plan.count);
  for (int slot = 0; slot < drawOrder.count; ++slot) {
    const int copyIndex = drawOrder.CopyIndexAt(slot);
    const evaluation::RepeaterCopyResult copy =
        evaluation::EvaluateRepeaterCopy(trailing.values, static_cast<size_t>(copyIndex));
    if (copy.state != evaluation::RepeaterCopyState::Ready) {
      continue;
    }
    VectorVisitCopy visit = {};
    visit.hasRepeat = true;
    visit.repeaterId = trailing.repeaterId;
    visit.copyIndex = static_cast<size_t>(copyIndex);
    visit.copyMatrix = {copy.pose.a, copy.pose.c, copy.pose.tx,
                        copy.pose.b, copy.pose.d, copy.pose.ty};
    visit.copyAlpha = copy.alpha;
    visit.rootMatrix = trailing.rootMatrix;
    visit.rootAlpha = trailing.rootAlpha;
    if (!host->visitCopy(visit, result.geometries, result.styles)) {
      return false;
    }
  }
  return true;
}

/**
 * Host-owned length query for continuous trim. trims are the trim steps already applied to
 * geometryId in application order. Layout calls this at most once per distinct
 * (geometryId, trims) recipe within one continuous trim operation.
 */
class GeometryEvaluator {
 public:
  virtual ~GeometryEvaluator() = default;
  virtual bool measureLength(GeometryId geometryId, const std::vector<TrimStep>& trims,
                             float* outLength) const = 0;
};

/**
 * One live slot passed to a modifier or merge host. trims is a read-only view of the layout-owned
 * trim list valid only during the host callback; matrix is the slot's current matrix.
 */
struct VectorModifierInput {
  uint64_t modifierId = 0;
  uint64_t instanceId = 0;
  GeometryId geometryId = 0;
  GeometryRole role = GeometryRole::Shape;
  const std::vector<TrimStep>* trims = nullptr;
  Matrix matrix = {};
};

enum class VectorModifierSelection : uint8_t { LiveGeometry, TextOnly };
enum class VectorModifierOutcome : uint8_t { Unchanged, Replaced, Removed, Failed };

struct VectorModifierResult {
  VectorModifierOutcome outcome = VectorModifierOutcome::Unchanged;
  GeometryId geometryId = 0;
  GeometryRole role = GeometryRole::Shape;
};

/**
 * Host batch evaluator for applyModifier(). outputs must be resized to inputs.size(); returning
 * false or any Failed or unknown outcome fails the whole call without modifying slots.
 */
class VectorModifierHost {
 public:
  virtual ~VectorModifierHost() = default;
  virtual bool evaluate(const std::vector<VectorModifierInput>& inputs,
                        std::vector<VectorModifierResult>* outputs) const = 0;
};

enum class VectorMergeOutcome : uint8_t { NoGeometry, ReplaceEmpty, Replace };

struct VectorMergeResult {
  VectorMergeOutcome outcome = VectorMergeOutcome::NoGeometry;
  GeometryId geometryId = 0;
  GeometryRole role = GeometryRole::Shape;
};

/**
 * Host evaluator for mergePath(). Receives every live slot of the current scope in slot order and
 * reports how the scope is replaced.
 */
class VectorMergeHost {
 public:
  virtual ~VectorMergeHost() = default;
  virtual bool evaluate(const std::vector<VectorModifierInput>& inputs,
                        VectorMergeResult* result) const = 0;
};

/**
 * Host-independent ordered vector layout. Hosts submit geometry references, style tokens,
 * groups, trims and repeaters in document order; finish() returns geometry and style entries
 * that carry only ids, styles, matrices, trims and provenance. The layout stores no geometry
 * data and performs no path evaluation beyond asking GeometryEvaluator for host lengths on
 * continuous trims.
 *
 * Shared rules:
 * - beginGroup()/endGroup() left-compose the group matrix into child geometry matrices and
 *   multiply the group alpha only into child styles. Style binding matrices captured by addStyle()
 *   stay fixed while binding finalMatrix resolves to the bound geometry's final matrix.
 * - addStyle() captures every geometry slot currently in its scope in slot order; a scope with
 *   no geometry slot is an Ok no-op.
 * - trimPath() records TrimStep entries per slot recipe. Separate trims share one wrapper recipe
 *   per distinct base recipe and charge maxSlotCount once per wrapper. Continuous trims measure
 *   each distinct (geometryId, trims) recipe once and apply PlanContinuousTrim slot plans.
 * - repeat() records a pending repeater and expands copies on the next mutating call or group
 *   close. A root-scope pending repeat at finish() stays unexpanded and is reported through
 *   hasTrailingRepeat and trailingRepeat.
 * - applyModifier() evaluates selected live slots in slot order and commits Unchanged, Replaced
 *   and Removed outcomes atomically. Replaced slots take the new geometry id and role with empty
 *   trims and dropped cleared; Removed slots drop from the scope and from every current-scope
 *   style binding.
 * - mergePath() evaluates every live slot in the current scope. NoGeometry leaves the scope
 *   unchanged, ReplaceEmpty clears current-scope slots and styles, and Replace clears current-scope
 *   slots and styles and adds one identity-matrix slot.
 * - finish(rootMatrix, rootAlpha) applies a root transform and alpha to the value result without
 *   expanding a pending root repeat.
 */
class VectorLayout final {
 public:
  explicit VectorLayout(VectorBudget budget = VectorBudget{});
  ~VectorLayout();
  VectorLayout(const VectorLayout&) = delete;
  VectorLayout& operator=(const VectorLayout&) = delete;

  /**
   * Pushes a child scope. Geometry created inside receives matrix on endGroup() by left
   * multiplication; styles created inside receive alpha on endGroup(). At most
   * evaluation::MaxVectorScopeDepth nested groups are allowed.
   */
  VectorStatus beginGroup(const Matrix& matrix, float alpha);

  /**
   * Closes the innermost open group, applies its matrix to its geometry slots and its alpha to
   * its styles, and appends both to the parent scope in order.
   */
  VectorStatus endGroup();

  // Adds one geometry slot with role to the current scope. pointCount is caller-reported
  // accounting weight for the geometry (0 allowed), used only for
  // VectorBudget::maxGeometryPointCount accounting.
  VectorStatus addGeometry(GeometryId geometryId, const Matrix& matrix, size_t pointCount = 0,
                           GeometryRole role = GeometryRole::Shape);

  // Adds one style to the current scope, capturing every current geometry slot and its matrix.
  // A scope with no geometry slot is an Ok no-op.
  VectorStatus addStyle(const StyleToken& style);

  // Trims every geometry slot in the current scope. offsetDegrees is divided by 360 and added to
  // start and end before range classification. Separate trims append an Apply step per slot and
  // share one wrapper recipe per distinct base recipe. Continuous trims require evaluator, call
  // measureLength once per distinct (geometryId, trims) recipe and append the planned Keep, Drop
  // or Apply step per slot. A scope with no geometry slot is an Ok no-op.
  VectorStatus trimPath(float start, float end, float offsetDegrees, TrimKind kind,
                        uint64_t modifierId, const GeometryEvaluator* evaluator = nullptr);

  /**
   * Records a repeater for the current scope. Negative copies are an Ok no-op that leaves a
   * pending repeat intact; zero copies expand a pending repeat and then clear scope geometries
   * and styles; positive copies on an empty scope are an Ok no-op. Budget and size checks run
   * before the pending repeat is recorded. Copy expansion happens on the next mutating call or
   * group close.
   */
  VectorStatus repeat(const evaluation::RepeaterCopyValues& values, evaluation::RepeaterOrder order,
                      uint64_t repeaterId);

  /**
   * Evaluates live slots selected by selection in the current scope through host and commits the
   * batch atomically. host == nullptr or an unknown selection returns InvalidInput without
   * changing the layout; a scope with no selected slot is an Ok no-op. A host failure, output
   * count mismatch, Failed outcome or unknown outcome fails the layout with EvaluationFailed
   * without modifying slots. Unchanged keeps the slot; Replaced replaces geometryId and role,
   * clears trims and dropped, and keeps instanceId, matrix, copies and order; Removed drops the
   * slot and removes bindings referencing its instanceId from every current-scope style.
   */
  VectorStatus applyModifier(uint64_t modifierId, VectorModifierSelection selection,
                             const VectorModifierHost* host);

  /**
   * Evaluates every live slot in the current scope through host and merges the scope atomically.
   * host == nullptr returns InvalidInput. A scope with no live slot is an Ok no-op that leaves
   * styles unchanged. NoGeometry leaves the scope unchanged; ReplaceEmpty clears current-scope slots
   * and styles; Replace requires one slot of budget and a non-overflowing instance id, then clears
   * current-scope slots and styles and adds one identity-matrix slot with result.geometryId and
   * result.role. Parent scopes are untouched and current-scope group matrix and alpha stay pending
   * for endGroup() or finish().
   */
  VectorStatus mergePath(uint64_t modifierId, const VectorMergeHost* host);

  /**
   * Builds the value result after composing rootMatrix onto geometry matrices and binding
   * finalMatrix values and multiplying rootAlpha into style opacity. With a pending root repeat,
   * these output transforms are deferred until after the copy transform. bindingMatrix always
   * keeps its captured value. Open groups and stored failures
   * behave as finish(). Successful calls do not modify internal slots, so calls are repeatable and
   * independent. Non-finite root inputs or derived values record a sticky SizeOverflow failure and
   * return an empty result; subsequent calls and status() keep returning SizeOverflow.
   */
  VectorLayoutResult finish(const Matrix& rootMatrix, float rootAlpha);

  // Equivalent to finish(identity matrix, 1.0f).
  VectorLayoutResult finish();

  // Returns the first structural failure status stored by the layout, or Ok when none occurred.
  VectorStatus status() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

}  // namespace tgfx::vector
