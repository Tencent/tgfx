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
#include "vector/PathAlgorithms.h"
#include "vector/PolystarGeometry.h"
#include "vector/RepeaterGeometry.h"

namespace tgfx::vector {

// Matrix is the neutral six-value affine transform from vector/Matrix.h. Composition follows
// ComposeMatrix(outer, inner), which applies inner first and then outer.

/**
 * Paint operation kind carried by a neutral PaintToken.
 */
enum class PaintKind : uint8_t {
  Fill,
  Stroke,
};

/**
 * Caller-owned paint description captured by VectorContext::addFill. The context stores only this
 * neutral token, the captured slot bindings and the accumulated alpha; color sources, shaders,
 * blend modes, placement, dash effects and stroke expansion remain with the host identified by
 * sourceId.
 */
struct PaintToken {
  /** Stable numeric identity of the host paint node; the context never dereferences it. */
  uint64_t sourceId = 0;
  /** Whether the host draws the captured geometry as a fill or a stroke. */
  PaintKind kind = PaintKind::Fill;
  /** Base opacity; enclosing group alpha and repeater copy alpha multiply into VectorPaintEntry::alpha. */
  float alpha = 1.0f;
  /**
   * Stroke width in the geometry's local coordinate space. Only read for PaintKind::Stroke;
   * non-positive values make the token a valid no-op, matching the TGFX runtime.
   */
  float strokeWidth = 0.0f;
  /**
   * Stroke alignment metadata preserved for the host. The context never expands or clips strokes;
   * hosts keep their existing center/inside/outside clip or coverage pipelines.
   */
  evaluation::StrokeAlignMode strokeAlign = evaluation::StrokeAlignMode::Center;
  /** Fill rule metadata for PaintKind::Fill; a geometry keeps its own materialized fill rule. */
  evaluation::FillRule fillRule = evaluation::FillRule::Winding;
};

/**
 * How a trim operation distributes its range across the live geometry slots of the current scope.
 */
enum class TrimKind : uint8_t {
  /** Trim every live slot independently with the same normalized range. */
  Separate,
  /** Measure all live slots and trim them as one continuous path in slot order. */
  Continuous,
};

/**
 * Result of one VectorContext mutation or of the finished context.
 *
 * Ok accepts the operation. InvalidInput rejects only the current call without changing the
 * scope and without poisoning the context. InvalidGroup, GroupDepthExceeded, BudgetExceeded,
 * SizeOverflow and InvalidState are structural failures: the failing call has no effect, the
 * context keeps the first failure and later mutations return that status while finish() returns
 * an empty result with that status.
 */
enum class VectorStatus : uint8_t {
  /** The operation completed, including documented no-op cases. */
  Ok = 0,
  /** Non-finite, malformed or otherwise rejected input for this operation only. */
  InvalidInput,
  /** Mismatched beginGroup/endGroup, or finish() called with an open group. */
  InvalidGroup,
  /** beginGroup() exceeded evaluation::MaxVectorScopeDepth nested groups. */
  GroupDepthExceeded,
  /** Allocating the operation would exceed a VectorBudget limit; checked before any growth. */
  BudgetExceeded,
  /** Slot, copy, point or id arithmetic would overflow its width; checked before any growth. */
  SizeOverflow,
  /** finish() found a paint binding whose slotId does not exist in the built slot table. */
  InvalidState,
};

/**
 * Allocation limits for one VectorContext. All counters cover the context lifetime, including
 * repeat copies and paints/slots moved by closed groups, and are checked before any allocation
 * or vector reserve. A host may pass smaller limits for bounded hosts or larger limits for dense
 * vector layers.
 */
struct VectorBudget {
  /**
   * Maximum geometry slots and trim wrapper records created across the context lifetime,
   * including repeat copies. Trim wrappers share the limit so long modifier chains stay bounded.
   */
  size_t maxSlotCount = 200000;
  /** Maximum paints created by addFill and repeat copies. */
  size_t maxPaintCount = 200000;
  /** Maximum paint-to-slot bindings created by addFill and repeat copies. */
  size_t maxBindingCount = 1000000;
  /**
   * Maximum outline points accepted by addGeometry and reserved for a polystar outline. Trim
   * wrappers reuse the accepted source outline and are not charged again.
   */
  size_t maxGeometryPointCount = 1000000;
};

/**
 * One repeater copy step in a slot's provenance chain. Steps are ordered from the outermost
 * repeater to the innermost: a new repeat prepends its step, so nested repeats read outermost
 * first and sequential repeats read the later repeat first.
 */
struct RepeaterCopyStep {
  /** Stable numeric identity supplied to VectorContext::repeat. */
  uint64_t repeaterId = 0;
  /** Zero-based copy index selected by RepeaterGeometry's draw-order evaluation. */
  size_t copyIndex = 0;
};

/**
 * Immutable, thread-safe outline source shared by geometry slots. A Geometry is created by
 * VectorContext and is never mutated. pathGeometry() materializes the outline at most once and
 * caches the result behind a synchronized implementation block, so callers on different threads
 * may request pathGeometry(), bounds(), fillType(), failed() or materialized() concurrently.
 * Parameter-derived queries such as bounds(), fillType(), failed() and materialized() do not
 * trigger outline generation.
 */
class Geometry final {
 public:
  Geometry(const Geometry&) = delete;
  Geometry& operator=(const Geometry&) = delete;
  ~Geometry();

  /**
   * Returns the stable numeric identity of the source shape supplied to addGeometry or
   * addPolystar. Trim wrappers keep the source identity of the geometry they trim.
   */
  uint64_t sourceId() const;

  /**
   * Returns trim modifier identities applied to this geometry in application order. The returned
   * reference is immutable for the lifetime of the Geometry.
   */
  const std::vector<uint64_t>& trimIds() const;

  /**
   * Materializes and caches the outline in the geometry's local coordinate space. Returns null
   * when the source cannot be materialized because of non-finite derived values, conversion
   * points exceeding MaxPathGeometryPointCount, a failed base outline or trim evaluation failure.
   * A legal empty outline is non-null with empty verbs and points.
   */
  std::shared_ptr<const evaluation::PathGeometry> pathGeometry() const;

  /**
   * Returns whether pathGeometry() has already run for this geometry without triggering it.
   * Failed and legal empty outlines count as materialized.
   */
  bool materialized() const;

  /**
   * Returns control-point bounds in local coordinates. Path geometries derive bounds from their
   * source control points and polystar geometries derive conservative parameter bounds without
   * materializing; trim geometries materialize once and return their exact cached bounds. Returns
   * zero bounds for an empty, invalid or failed geometry.
   */
  evaluation::PathBounds bounds() const;

  /**
   * Returns the fill rule without materializing. Path geometries return their source fill rule,
   * polystar geometries return FillRule::Winding and unmaterialized trim wrappers return their
   * base geometry's fillType() without materializing it. Materialized trim wrappers return the
   * resulting outline's fill rule, or FillRule::Winding when materialization failed.
   */
  evaluation::FillRule fillType() const;

  /**
   * Returns true when the parameters already determine a materialization failure or when
   * materialization was attempted and failed. Does not materialize the geometry.
   */
  bool failed() const;

  /**
   * Returns true when a continuous trim slot plan drops this geometry or when this trim wrapper's
   * base geometry was already trim-dropped. The flag is known only after pathGeometry()
   * materializes the geometry; unmaterialized, failed and non-trim geometries return false.
   * Querying does not materialize.
   */
  bool isTrimDropped() const;

 private:
  friend class VectorContext;
  friend struct GeometryAccess;
  struct Impl;
  explicit Geometry(std::shared_ptr<Impl> impl);
  std::shared_ptr<Impl> impl = nullptr;
};

/**
 * One live geometry slot in the finished result. Slots are stable for the lifetime of a scope;
 * trim replaces the slot's Geometry target, and repeat creates new slots with new slotIds while
 * preserving the source identity inside Geometry.
 */
struct VectorGeometryEntry {
  /** Stable slot identity assigned by the context; unique within this result. */
  uint64_t slotId = 0;
  /** Immutable outline source; never null. Empty or failed outlines remain explicit. */
  std::shared_ptr<const Geometry> geometry = nullptr;
  /**
   * Final transform from geometry local coordinates to the root scope, not the paint captured
   * snapshot. It includes enclosing group matrices and every repeater copy matrix, and matches
   * VectorPaintBinding::finalMatrix for paints that captured this slot.
   */
  Matrix matrix = {};
  /** Repeater copy chain from outermost to innermost; empty when the slot was never repeated. */
  std::vector<RepeaterCopyStep> copies = {};
};

/**
 * Binding from a paint to one captured geometry slot.
 */
struct VectorPaintBinding {
  /** Stable slotId of the referenced VectorGeometryEntry. */
  uint64_t slotId = 0;
  /**
   * Geometry matrix snapshot taken when addFill captured the slot. Later group closes and repeat
   * copies never modify this snapshot; hosts compute outer = finalMatrix * inverse(capturedMatrix)
   * for shader or shading space.
   */
  Matrix capturedMatrix = {};
  /** Final matrix of the referenced slot after all group closes and repeat copies. */
  Matrix finalMatrix = {};
};

/**
 * One paint in drawing order, including its neutral token, accumulated alpha and geometry bindings.
 */
struct VectorPaintEntry {
  /** Neutral paint token supplied to addFill, including the caller paint sourceId. */
  PaintToken paint = {};
  /** Token alpha multiplied by enclosing group alpha and repeater copy alpha in application order. */
  float alpha = 1.0f;
  /** Captured slots in original capture order; repeat copies rebind each copy to its own slots. */
  std::vector<VectorPaintBinding> bindings = {};
};

/**
 * Immutable value result returned by VectorContext::finish. It does not reference host runtime
 * objects: source node identities are numeric, and all matrices and provenance are copied values.
 */
struct VectorResult {
  /** Ok when the context completed without structural failure; otherwise the first failure. */
  VectorStatus status = VectorStatus::Ok;
  /** Live geometry slots in final drawing order, including slots no paint captured. */
  std::vector<VectorGeometryEntry> geometries = {};
  /** Paints in final drawing order. */
  std::vector<VectorPaintEntry> paints = {};
  /**
   * Indices into geometries for live slots not referenced by any paint binding, in geometry order.
   * Hosts draw these unpainted geometries after the paints, matching the TGFX runtime.
   */
  std::vector<size_t> unboundGeometryIndices = {};

  /** Returns true when status is VectorStatus::Ok. */
  bool ok() const {
    return status == VectorStatus::Ok;
  }
};

/**
 * Ordered shared vector execution scope. Hosts submit geometry, paints, groups, trim and repeat
 * operations in document order, then consume the immutable VectorResult returned by finish().
 *
 * Semantics follow the existing TGFX VectorContext/Painter/VectorGroup rules for the supported
 * operations:
 * - beginGroup() pushes a scope; endGroup() left-multiplies every slot matrix created in the child
 *   scope by the group matrix and multiplies alpha only into paints created in the child scope.
 *   Paint captured matrices stay untouched so enclosing group transforms appear in the outer part
 *   of the paint matrix.
 * - addFill() captures every live slot currently in its own scope in slot order and snapshots each
 *   slot matrix without copying outlines. Capture selection and counting use the shared
 *   VectorScope.h rules. Later trim replaces the slot's Geometry target and the captured paint
 *   observes the new outline; later groups and repeat copies change the slot matrix but not the
 *   captured matrix.
 * - trimPath() replaces slot Geometry targets with lazy trim wrappers, preserves slot identity and
 *   never touches paint captured matrices. Separate trims each live slot independently. Continuous
 *   wraps every live slot in a lazy wrapper that shares one plan; measuring the base outlines and
 *   planning run at most once when a wrapper materializes, and any planning or base failure makes
 *   every wrapper materialize to null. A scope with no live geometry is an Ok no-op.
 * - repeat() follows RepeaterGeometry copy order, transforms each copied slot by the copy pose,
 *   rebinds every copied paint to the matching copy's slots and multiplies copy alpha into the
 *   copied paint alpha. Copy binding rebinding uses the shared RepeaterGeometry.h rule. Copies
 *   whose derived transform or alpha is invalid are skipped by VisitRepeaterCopies.
 *
 * Group close, scope capture and repeater copy binding rebinding use the shared VectorScope.h and
 * RepeaterGeometry.h templates so both runtimes apply identical scope and copy rules.
 */
class VectorContext final {
 public:
  /**
   * Creates an empty root scope. The budget is copied and bounds every allocation performed by
   * this context before the allocation happens.
   */
  explicit VectorContext(VectorBudget budget = VectorBudget{});
  ~VectorContext();
  VectorContext(const VectorContext&) = delete;
  VectorContext& operator=(const VectorContext&) = delete;

  /**
   * Pushes a child scope. Geometry added inside receives matrix on endGroup() by left
   * multiplication; paints added inside receive alpha on endGroup(). At most
   * evaluation::MaxVectorScopeDepth nested groups are allowed.
   * @param matrix finite affine transform from the child scope to its parent scope.
   * @param alpha finite opacity multiplier applied only to paints created in the child scope.
   * @return Ok, InvalidInput for non-finite input, or a structural failure status.
   */
  VectorStatus beginGroup(const Matrix& matrix, float alpha);

  /**
   * Closes the innermost open group, applies its matrix to its geometry slots and its alpha to its
   * paints, and appends both to the parent scope in order.
   * @return Ok, InvalidGroup when no group is open, or a structural failure status.
   */
  VectorStatus endGroup();

  /**
   * Adds one path geometry slot to the current scope in slot order. The geometry is validated
   * before any allocation; the slot matrix is stored as supplied and later group closes or repeat
   * copies multiply it.
   * @param geometry valid outline geometry in its local coordinate space; moved into the context.
   * @param matrix finite transform from geometry local space to the current scope.
   * @param sourceId stable numeric identity of the source shape for provenance.
   * @return Ok, InvalidInput for malformed or non-finite geometry or matrix, or a structural
   * failure status when the point or slot budget would be exceeded.
   */
  VectorStatus addGeometry(evaluation::PathGeometry geometry, const Matrix& matrix,
                           uint64_t sourceId);

  /**
   * Adds one lazily materialized polystar slot to the current scope in slot order. Parameters are
   * validated and the worst-case outline point count is reserved against the budget before the
   * slot is allocated; parameter-derived coordinate finiteness is recorded for failed() and the
   * actual outline is built by BuildPolystarOutline only when materialized.
   * @param polystar finite star or polygon parameters in output coordinates.
   * @param matrix finite transform from geometry local space to the current scope.
   * @param sourceId stable numeric identity of the source shape for provenance.
   * @return Ok, InvalidInput for non-finite fields, SizeOverflow for unsafe vertex/radius
   * arithmetic, or BudgetExceeded when the slot or point budget would be exceeded.
   */
  VectorStatus addPolystar(const evaluation::PolystarGeometry& polystar, const Matrix& matrix,
                           uint64_t sourceId);

  /**
   * Adds a paint to the current scope, capturing every live slot currently in that scope in slot
   * order together with each slot's current matrix. Adds nothing and returns Ok when the scope has
   * no live geometry. Stroke tokens with non-positive width are valid no-ops.
   * @param paint neutral paint token; copied into the result.
   * @return Ok, InvalidInput for non-finite alpha/width or invalid enum values, or a structural
   * failure status when the paint or binding budget would be exceeded.
   */
  VectorStatus addFill(const PaintToken& paint);

  /**
   * Trims every live slot currently in the current scope. offsetDegrees is converted by dividing
   * by 360 and added to start and end, matching the TGFX runtime. A non-finite or invalid range is
   * InvalidInput and leaves the scope unchanged; a range classifying as Unchanged or a scope with
   * no live geometry is an Ok no-op.
   * @param start normalized trim start before offset, in path-length cycles.
   * @param end normalized trim end before offset, in path-length cycles; may be less than start.
   * @param offsetDegrees trim offset in degrees, where 360 equals one full path cycle.
   * @param kind Selects independent per-slot trim or continuous trim across slots in slot order.
   * Continuous trim defers measuring live slots and planning to the first outline materialization;
   * every wrapper shares that plan and materializes to null when any base outline or planning
   * fails.
   * @param sourceId stable numeric trim modifier identity recorded on replaced Geometry targets.
   * A slot whose trim ancestry already reaches evaluation::MaxVectorScopeDepth is rejected with
   * BudgetExceeded before any wrapper is created.
   * @return Ok, InvalidInput for an invalid trim range or kind, or a structural failure status.
   */
  VectorStatus trimPath(float start, float end, float offsetDegrees, TrimKind kind,
                        uint64_t sourceId);
  /**
   * Expands the current scope's accumulated slots and paints into repeater copies in draw order.
   * Every copied slot gets the composition of the copy pose matrix and its current matrix, and
   * every copied paint is rebound to that copy's slot identities with copy alpha multiplied into
   * its alpha. Negative copies are an Ok no-op; zero copies clear slots and paints; an empty scope
   * with valid values is an Ok no-op. A slot copy chain already at evaluation::MaxVectorScopeDepth
   * is rejected with BudgetExceeded before copying.
   * @param values finite repeater parameters evaluated by RepeaterGeometry.
   * @param order copy draw order; BelowOriginal draws descending copy indices, AboveOriginal
   * ascending.
   * @param sourceId stable numeric repeater identity stored at the front of each slot copy chain.
   * @return Ok, InvalidInput for non-finite values, SizeOverflow for copy count or size arithmetic
   * overflow, or BudgetExceeded when copies would exceed the slot, paint or binding budget; budget
   * and overflow checks happen before any slot or paint is created.
   */
  VectorStatus repeat(const evaluation::RepeaterCopyValues& values, evaluation::RepeaterOrder order,
                      uint64_t sourceId);

  /**
   * Returns the immutable result of the context. All open groups must be closed first; otherwise
   * the returned result has status InvalidGroup and empty geometry and paint lists. A failed
   * context returns its stored structural failure status and empty lists.
   */
  VectorResult finish();

  /**
   * Returns the first structural failure status stored by the context, or Ok when none occurred.
   * InvalidInput rejections do not change this status.
   */
  VectorStatus status() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

}  // namespace tgfx::vector
