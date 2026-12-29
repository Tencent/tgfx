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

#include <deque>
#include "D3D12Util.h"

namespace tgfx {

/**
 * Shader-visible descriptor heap used as a fence-tracked ring buffer.
 *
 * Rationale:
 *   - D3D12 shader-visible descriptor heaps are expensive to create (they reserve a GPU virtual
 *     address range and the runtime caps total live shader-visible descriptors per heap type).
 *   - The naive "create one heap per render pass" pattern hits driver limits and burns CPU on
 *     every submission. The standard D3D12 idiom is one large heap per heap type, sub-allocated
 *     linearly with fence-based reclamation.
 *
 * Allocation model:
 *   - allocate(count) hands out a contiguous slot range from a monotonic head pointer.
 *   - commit(fenceValue) snapshots head: every slot allocated since the last commit is now
 *     "owned" by `fenceValue` and will be reclaimed once the GPU signals it.
 *   - retire(completedFenceValue) advances tail past every committed range whose fence has
 *     completed, freeing those slots for re-allocation.
 *   - When head wraps around back near tail, allocate() returns an invalid Range; the caller
 *     must treat that as a hard failure (capacity should be sized to make this unreachable in
 *     normal use).
 *
 * Non-shader-visible RTV/DSV descriptors use fixed scratch heaps on D3D12GPU instead: their CPU
 * handles are consumed while recording commands, so they do not need fence reclamation.
 *
 * Thread safety: not thread-safe. Caller must serialise all access. Matches tgfx's overall
 * single-threaded D3D12 backend usage.
 */
class D3D12DescriptorRing {
 public:
  struct Range {
    D3D12_CPU_DESCRIPTOR_HANDLE cpuStart = {};
    D3D12_GPU_DESCRIPTOR_HANDLE gpuStart = {};
    uint32_t count = 0;
    bool valid() const {
      return count > 0;
    }
  };

  D3D12DescriptorRing() = default;

  /**
   * Creates a shader-visible descriptor heap of type `type` with `capacity` slots.
   */
  bool init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t capacity);

  /**
   * Sub-allocates `count` consecutive slots. Returns an invalid Range if the ring cannot satisfy
   * the request without overrunning still-in-flight slots.
   */
  Range allocate(uint32_t count);

  /**
   * Marks every slot allocated since the previous commit() as belonging to `fenceValue`. Those
   * slots become reclaimable only after the GPU advances the fence past `fenceValue`.
   */
  void commit(uint64_t fenceValue);

  /**
   * Reclaims slots whose owning fence value is at or below `completedFenceValue`. Cheap;
   * intended to be called from the same place as the existing inflight-submission polling.
   */
  void retire(uint64_t completedFenceValue);

  /**
   * Drops every inflight range and resets the ring head/tail/outstanding bookkeeping while
   * keeping the underlying ID3D12DescriptorHeap allocated. Intended for the context-lost
   * recovery path: once D3D12GPU has decided the device is gone, the fences associated with
   * those inflight ranges will never advance, so retire() would never reclaim them. Without
   * this reset their slots stay billed against outstandingSlots and the ring would refuse
   * every subsequent allocation forever, even if the application keeps the GPU instance
   * around for diagnostics.
   */
  void resetForContextLost();

  ID3D12DescriptorHeap* heap() const {
    return _heap.Get();
  }

  uint32_t descriptorSize() const {
    return _descriptorSize;
  }

#ifdef TGFX_D3D12_TEST_HOOKS
  uint32_t outstandingSlotsForTesting() const {
    return outstandingSlots;
  }
#endif

 private:
  // head is the slot index modulo capacity at which the next allocate() will start writing.
  // The classic (head, tail) pair would also be needed to ask "how full is the ring?", but
  // that pair cannot disambiguate "empty" from "full" once an allocation pushes head back onto
  // tail; we maintain an explicit outstandingSlots counter instead — allocate() bumps it,
  // retire() drains it. Without that counter an allocation that spans the entire capacity (or
  // a sequence whose head wraps right onto where tail used to be) would convince the next
  // allocate() that the ring is empty and hand back slots the GPU is still reading.
  uint32_t head = 0;
  // Snapshot of head at the last commit() call. Slots in [committedHead, head) are part of the
  // current pending submission; slots before that have already been associated with a fence.
  uint32_t committedHead = 0;
  // Slots currently held by either an as-yet-uncommitted allocation or an inflight commit
  // waiting on its fence. allocate() rejects the request when needed > capacity - outstanding.
  uint32_t outstandingSlots = 0;
  // Set by allocate(), cleared by commit(). Distinguishes "nothing was allocated since the last
  // commit" from "an allocation exactly filled the ring and wrapped head onto committedHead"
  // — both would otherwise produce the ambiguous head == committedHead condition inside
  // commit() and cause the whole-capacity fallback to run when it should not.
  bool dirtySinceCommit = false;

  struct InflightRange {
    uint64_t fenceValue = 0;
    // Slots consumed between the previous commit() and this one (including any wrap-around
    // skip), returned to outstandingSlots when retire() reaches this entry.
    uint32_t slots = 0;
  };
  std::deque<InflightRange> inflight;

  ComPtr<ID3D12DescriptorHeap> _heap = nullptr;
  uint32_t _capacity = 0;
  uint32_t _descriptorSize = 0;
  D3D12_CPU_DESCRIPTOR_HANDLE cpuBase = {};
  D3D12_GPU_DESCRIPTOR_HANDLE gpuBase = {};
};

}  // namespace tgfx
