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
#include <utility>

namespace tgfx::evaluation {

// Role of one entry in an ordered vector scope. Hosts classify their existing payload; the rules
// below never inspect geometry content or rendering state.
enum class VectorScopeRole : uint8_t {
  Shape,  // live shape geometry slot
  Text,   // live text geometry slot; shape modifiers still visit it, text modifiers only visit it
  Paint,  // fill/stroke painter bound to earlier geometry
  Group,  // nested ordered scope incorporated into the parent when it closes
  Other,  // non-geometry element carried in the same ordered list
};

// Selection rule shared by shape modifiers, merge inputs and text modifiers. Selection is by role,
// never by geometry content, so a slot emptied by an earlier TrimPath stays selected.
enum class VectorScopeSelection : uint8_t {
  LiveGeometry,  // Shape and Text slots, including empty geometry slots
  TextOnly,      // Text slots only; shape slots never match
};

inline bool VectorScopeSelects(VectorScopeSelection selection, VectorScopeRole role) {
  if (selection == VectorScopeSelection::TextOnly) {
    return role == VectorScopeRole::Text;
  }
  return role == VectorScopeRole::Shape || role == VectorScopeRole::Text;
}

// Maximum nested group scope depth, matching the 256-level modifier resolver depth limit.
constexpr size_t MaxVectorScopeDepth = 256;

// Result of merging a live geometry scope with MergePath. NoGeometry leaves geometry and paints
// untouched; ReplacedEmpty still clears paints and replaces the scope with an empty result.
enum class VectorScopeMergeStatus : uint8_t { NoGeometry, ReplacedEmpty, Replaced, Failed };

enum class VectorScopeSlotMerge : uint8_t { Empty, Merged, Failed };

// Captured range and alpha of live geometry slots for a Fill/Stroke painter. geometryCount counts
// selected slots by role, so an empty Trim slot still counts as captured geometry, and later
// geometry or alpha scope changes cannot alter an existing capture.
struct VectorScopeCapture {
  size_t begin = 0;
  size_t end = 0;
  size_t geometryCount = 0;
  float alpha = 1.0f;

  bool empty() const {
    return geometryCount == 0;
  }
};

// Visits selected top-level slots of one scope in order. Groups are not descended here: callers
// either close child scopes into the parent entry list or keep all entries in one ordered list.
template <typename Entries, typename Host, typename Visitor>
bool VisitVectorScopeSlots(const Entries& entries, size_t begin, VectorScopeSelection selection,
                           Host* host, Visitor* visitor) {
  if (begin >= entries.size()) {
    return true;
  }
  for (size_t index = begin; index < entries.size(); ++index) {
    const auto& entry = entries[index];
    if (!VectorScopeSelects(selection, host->scopeRole(entry))) {
      continue;
    }
    if (!visitor->visit(index, entry)) {
      return false;
    }
  }
  return true;
}

template <typename Host, typename Visitor>
bool VisitVectorScopeGeometryDepth(const typename Host::Entries& entries, size_t begin,
                                   const typename Host::Matrix& parent, Host* host,
                                   Visitor* visitor, size_t depth) {
  if (depth >= MaxVectorScopeDepth) {
    return false;
  }
  if (begin >= entries.size()) {
    return true;
  }
  using Entries = typename Host::Entries;
  for (size_t index = begin; index < entries.size(); ++index) {
    const auto& entry = entries[index];
    const auto role = host->scopeRole(entry);
    if (role == VectorScopeRole::Group) {
      const Entries* children = host->scopeGroupEntries(entry);
      if (children == nullptr) {
        continue;
      }
      const auto childMatrix = host->scopeComposeMatrix(parent, host->scopeGroupMatrix(entry));
      if (!VisitVectorScopeGeometryDepth<Host, Visitor>(*children, 0, childMatrix, host, visitor,
                                                        depth + 1)) {
        return false;
      }
      continue;
    }
    if (!VectorScopeSelects(VectorScopeSelection::LiveGeometry, role)) {
      continue;
    }
    host->scopePrepareEntry(entry);
    const auto entryMatrix = host->scopeComposeMatrix(parent, host->scopeEntryMatrix(entry));
    if (!visitor->visit(entry, entryMatrix)) {
      return false;
    }
  }
  return true;
}

// Visits live geometry slots in order, descending into group entries and composing the enclosing
// group transform before each child. Runtime hosts keep groups already flattened; resolver hosts
// keep nested groups and supply the group's child list and matrix. Each slot is prepared before
// its matrix is read so conversions that absorb geometry matrices are reflected in the transform.
template <typename Host, typename Visitor>
bool VisitVectorScopeGeometry(const typename Host::Entries& entries, size_t begin,
                              const typename Host::Matrix& parent, Host* host, Visitor* visitor) {
  return VisitVectorScopeGeometryDepth<Host, Visitor>(entries, begin, parent, host, visitor, 0);
}

template <typename Host>
bool VisitMutableVectorScopeSlotsDepth(typename Host::Entries* entries, size_t begin,
                                       VectorScopeSelection selection, Host* host, size_t depth) {
  if (depth >= MaxVectorScopeDepth) {
    return false;
  }
  if (entries == nullptr || host == nullptr || begin >= entries->size()) {
    return true;
  }
  for (size_t index = begin; index < entries->size(); ++index) {
    auto& entry = (*entries)[index];
    const auto role = host->scopeRole(entry);
    if (role == VectorScopeRole::Group) {
      if (!host->scopePrepareGroup(entries, index)) {
        return false;
      }
      auto* children = host->scopeMutableGroupEntries((*entries)[index]);
      if (children == nullptr) {
        continue;
      }
      if (!VisitMutableVectorScopeSlotsDepth<Host>(children, 0, selection, host, depth + 1)) {
        return false;
      }
      continue;
    }
    if (!VectorScopeSelects(selection, role)) {
      continue;
    }
    if (!host->scopeVisitSlot(entries, index)) {
      return false;
    }
  }
  return true;
}

// Mutable top-level and nested traversal used by shape modifiers. Groups are prepared (cloned or
// flattened by the host) before their children are visited, and every live geometry slot is
// visited even when its geometry is empty.
template <typename Host>
bool VisitMutableVectorScopeSlots(typename Host::Entries* entries, size_t begin,
                                  VectorScopeSelection selection, Host* host) {
  return VisitMutableVectorScopeSlotsDepth<Host>(entries, begin, selection, host, 0);
}

template <typename Host>
struct VectorScopeMergeVisitor {
  using Entries = typename Host::Entries;
  using Entry = typename Entries::value_type;
  using Matrix = typename Host::Matrix;

  Host* host = nullptr;
  size_t slotCount = 0;
  size_t mergedCount = 0;
  bool failed = false;

  bool visit(const Entry& entry, const Matrix& transform) {
    ++slotCount;
    const auto result = host->scopeMergeSlot(entry, transform);
    if (result == VectorScopeSlotMerge::Failed) {
      failed = true;
      return false;
    }
    if (result == VectorScopeSlotMerge::Merged) {
      ++mergedCount;
    }
    return true;
  }
};

// Merges every live geometry slot in scope order after applying each entry's composed transform.
// A scope with no live geometry slot leaves geometry and paints untouched even if painters exist.
// A non-empty scope always clears paints and replaces its geometry, including when every slot is
// empty or the merge result is legitimately empty. Preparation failures leave the scope untouched;
// commit only runs after the host has built the replacement successfully.
template <typename Host>
VectorScopeMergeStatus MergeVectorScope(Host* host, typename Host::Entries* entries, size_t begin) {
  if (host == nullptr || entries == nullptr) {
    return VectorScopeMergeStatus::NoGeometry;
  }
  VectorScopeMergeVisitor<Host> visitor = {};
  visitor.host = host;
  const auto identity = host->scopeIdentityMatrix();
  if (!VisitVectorScopeGeometry<Host, VectorScopeMergeVisitor<Host>>(*entries, begin, identity,
                                                                     host, &visitor)) {
    return VectorScopeMergeStatus::Failed;
  }
  if (visitor.slotCount == 0) {
    return VectorScopeMergeStatus::NoGeometry;
  }
  if (!host->scopePrepareMerged(visitor.mergedCount > 0)) {
    return VectorScopeMergeStatus::Failed;
  }
  host->scopeClearScope(begin);
  host->scopeAppendMerged(visitor.mergedCount > 0);
  return visitor.mergedCount > 0 ? VectorScopeMergeStatus::Replaced
                                 : VectorScopeMergeStatus::ReplacedEmpty;
}

// Captures the current scope's live geometry range and alpha without examining geometry content.
template <typename Entries, typename Host>
VectorScopeCapture CaptureVectorScope(const Entries& entries, size_t begin, float alpha,
                                      Host* host) {
  VectorScopeCapture capture = {};
  capture.alpha = alpha;
  capture.begin = begin < entries.size() ? begin : entries.size();
  capture.end = entries.size();
  if (host == nullptr) {
    return capture;
  }
  for (size_t index = capture.begin; index < entries.size(); ++index) {
    if (VectorScopeSelects(VectorScopeSelection::LiveGeometry, host->scopeRole(entries[index]))) {
      ++capture.geometryCount;
    }
  }
  return capture;
}

// Frame of one ordered scope. begin is the boundary where the scope's entries start, matrix and
// alpha are inherited by entries created inside the scope. Hosts supply Scope, Matrix,
// scopeBoundary and scopeComposeMatrix so each library keeps its own container and matrix
// multiply.
template <typename Host>
struct VectorScopeFrame {
  using Matrix = typename Host::Matrix;

  size_t begin = 0;
  Matrix matrix = {};
  float alpha = 1.0f;
};

template <typename Host>
VectorScopeFrame<Host> OpenVectorScopeFrame(Host* host, const typename Host::Scope& scope,
                                            const typename Host::Matrix& matrix, float alpha) {
  VectorScopeFrame<Host> frame = {};
  frame.matrix = matrix;
  frame.alpha = alpha;
  if (host != nullptr) {
    frame.begin = host->scopeBoundary(scope);
  }
  return frame;
}

template <typename Host>
VectorScopeFrame<Host> EnterVectorChildScope(Host* host, const typename Host::Scope& parentScope,
                                             const VectorScopeFrame<Host>& parent,
                                             const typename Host::Matrix& groupMatrix,
                                             float groupAlpha) {
  VectorScopeFrame<Host> child = {};
  if (host == nullptr) {
    return child;
  }
  child.begin = host->scopeBoundary(parentScope);
  child.matrix = host->scopeComposeMatrix(parent.matrix, groupMatrix);
  child.alpha = parent.alpha * groupAlpha;
  return child;
}

// Closes a child group scope into its parent: live geometry matrices receive the group matrix
// before moving, while captured painter inner matrices are separate snapshots and stay unchanged;
// the group alpha applies only to painters created inside the child scope. Host traits expose the
// differing geometry and painter payload containers and apply the library-specific matrix math.
template <typename Host>
void CloseVectorGroupScope(Host* host, typename Host::Scope* parent, typename Host::Scope* child,
                           const VectorScopeFrame<Host>& frame) {
  if (host == nullptr || parent == nullptr || child == nullptr) {
    return;
  }
  auto* parentGeometries = host->scopeGeometries(parent);
  auto* childGeometries = host->scopeGeometries(child);
  if (parentGeometries != nullptr && childGeometries != nullptr) {
    for (size_t index = frame.begin; index < childGeometries->size(); ++index) {
      auto& geometry = (*childGeometries)[index];
      host->scopeApplyGroupMatrix(geometry, frame.matrix);
      parentGeometries->push_back(std::move(geometry));
    }
  }
  auto* parentPainters = host->scopePainters(parent);
  auto* childPainters = host->scopePainters(child);
  if (parentPainters != nullptr && childPainters != nullptr) {
    for (size_t index = frame.begin; index < childPainters->size(); ++index) {
      auto& painter = (*childPainters)[index];
      host->scopeApplyGroupAlpha(painter, frame.alpha);
      parentPainters->push_back(std::move(painter));
    }
  }
}

}  // namespace tgfx::evaluation
