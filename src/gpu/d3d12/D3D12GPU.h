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

#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "D3D12CommandListPool.h"
#include "D3D12Defines.h"
#include "D3D12DescriptorRing.h"
#include "D3D12FrameSession.h"
#include "D3D12UploadHeap.h"
#include "D3D12Util.h"
#include "core/utils/ReturnQueue.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {

class D3D12CommandQueue;
class D3D12MipmapGenerator;
class D3D12Resource;
class D3D12Semaphore;
class D3D12ShaderModule;
class D3D12Texture;

/**
 * D3D12 GPU implementation.
 */
class D3D12GPU : public GPU {
 public:
  static std::unique_ptr<D3D12GPU> Make(ComPtr<ID3D12Device> device);

  /** Takes ownership after the Context has been destroyed, deferring release if work is in flight. */
  static void Retire(std::unique_ptr<D3D12GPU> gpu);

  ~D3D12GPU();

  ID3D12Device* device() const {
    return d3d12Device.Get();
  }

  ComPtr<ID3D12Fence> frameFence() const {
    return _frameFence;
  }

  uint64_t lastSignalledFenceValue() const {
    return _lastSignalledFenceValue;
  }

#ifdef TGFX_D3D12_TEST_HOOKS
  /** Forces the next internal fence signal to fail without removing the device. */
  void failNextFrameFenceSignalForTesting() {
    failNextFrameFenceSignal = true;
  }

  /** Forces the next external semaphore signal to fail without removing the device. */
  void failNextExternalSemaphoreSignalForTesting() {
    failNextExternalSemaphoreSignal = true;
  }
#endif

  const GPUInfo* info() const override {
    return &_info;
  }

  const GPUFeatures* features() const override {
    return &_features;
  }

  const GPULimits* limits() const override {
    return &_limits;
  }

  CommandQueue* queue() const override;

  unsigned getDXGIFormat(PixelFormat format) const {
    return PixelFormatToDXGIFormat(format);
  }

  bool isFormatRenderable(PixelFormat format) const override;

  std::shared_ptr<GPUBuffer> createBuffer(size_t size, uint32_t usage) override;

  std::shared_ptr<Texture> createTexture(const TextureDescriptor& descriptor) override;

  std::shared_ptr<Sampler> createSampler(const SamplerDescriptor& descriptor) override;

  std::shared_ptr<ShaderModule> createShaderModule(
      const ShaderModuleDescriptor& descriptor) override;

  std::shared_ptr<RenderPipeline> createRenderPipeline(
      const RenderPipelineDescriptor& descriptor) override;

  std::shared_ptr<CommandEncoder> createCommandEncoder() override;

  int getSampleCount(int requestedCount, PixelFormat pixelFormat) const override;

  std::vector<std::shared_ptr<Texture>> importHardwareTextures(HardwareBufferRef hardwareBuffer,
                                                               uint32_t usage) override;

  std::shared_ptr<Texture> importBackendTexture(const BackendTexture& backendTexture,
                                                uint32_t usage, bool adopted = false) override;

  std::shared_ptr<Texture> importBackendRenderTarget(
      const BackendRenderTarget& backendRenderTarget) override;

  std::shared_ptr<Semaphore> importBackendSemaphore(const BackendSemaphore& semaphore) override;

  BackendSemaphore stealBackendSemaphore(std::shared_ptr<Semaphore> semaphore) override;

  template <typename T, typename... Args>
  std::shared_ptr<T> makeResource(Args&&... args) {
    static_assert(std::is_base_of_v<D3D12Resource, T>, "T must be a subclass of D3D12Resource!");
    auto resource = new T(std::forward<Args>(args)...);
    return std::static_pointer_cast<T>(addResource(resource));
  }

  void processUnreferencedResources();

  /** Restores the tracked texture states of a session that was never submitted. */
  static void ReclaimAbandonedSession(D3D12FrameSession session);

  // -- Submission lifecycle -------------------------------------------------------------------
  // The D3D12 backend mirrors the Vulkan FrameSession + InflightSubmission ownership model:
  // each successful submit() moves a session into the inflight queue, where it is held alive
  // until its fence value is signalled by the GPU. A staging upload buffer used by writeTexture
  // is also tracked here so it can be safely released after the same fence signals.

  struct PendingUpload {
    ComPtr<ID3D12Resource> stagingBuffer;
    std::shared_ptr<D3D12Texture> texture;
  };

  struct SubmitRequest {
    D3D12FrameSession session;
    std::vector<PendingUpload> uploads;
    // Every inserted signal semaphore belongs to this submission; an empty vector means no signal.
    std::vector<std::shared_ptr<D3D12Semaphore>> signalSemaphores;
    std::vector<std::shared_ptr<D3D12Semaphore>> waitSemaphores;
    // Timestamp captured by D3D12CommandQueue::submit at the moment it hands the request to
    // executeSubmission(). The GPU stamps the matching InflightSubmission with this value and,
    // when the fence later signals, publishes it as _lastFenceSignalTime so the resource cache
    // can identify scratch resources that are safe to reuse.
    std::chrono::steady_clock::time_point frameTime = {};
  };

  /**
   * Executes a complete submission: optional cross-queue waitSemaphore, ExecuteCommandLists for
   * the recorded command list, every optional signal semaphore, then the internal frame fence. Moves
   * session/uploads into the inflight queue. Polls completed submissions before submitting and
   * applies backpressure if more than MAX_FRAMES_IN_FLIGHT submissions are outstanding.
   */
  CommandQueue::SubmitResult executeSubmission(SubmitRequest request);

  /**
   * Waits for outstanding submissions and reclaims only work known to have finished.
   */
  void waitAllInflightSubmissions();

  /**
   * Returns the steady_clock::time_point at which the most recently completed inflight
   * submission was first submitted. Mirrors VulkanGPU::lastFenceSignalTime() and is used by
   * D3D12CommandQueue::completedFrameTime() to gate scratch-resource reuse — without this,
   * ResourceCache::findScratchResource() would happily hand back vertex/uniform buffers that
   * the GPU is still reading, producing torn frames when CPU recording races ahead of GPU
   * execution (see RecordingTest.MultipleRecordingsInOrder).
   */
  std::chrono::steady_clock::time_point lastFenceSignalTime() const;

  /**
   * Returns true once the context can no longer accept submissions. Existing submissions may
   * still need to be drained if the device itself has not been removed.
   */
  bool isContextLost() const {
    return contextLost;
  }

  /**
   * If the device has been removed and DRED was enabled at device creation, queries
   * ID3D12DeviceRemovedExtendedData and logs the auto-breadcrumb history (the command list
   * operations the GPU had completed and was about to execute when it died) plus any page-fault
   * information. Each (HRESULT-failing) call site that detects context loss should invoke this
   * helper exactly once so the diagnostic appears next to the failure that triggered it. No-op on
   * builds without DRED enabled or when GetDeviceRemovedReason() reports success.
   */
  void dumpDeviceRemovedExtendedData(const char* tag);

  /**
   * Drains the D3D12 debug-layer ID3D12InfoQueue and forwards every queued message to LOGE
   * tagged with `tag`. Call sites should invoke this whenever a D3D12 API returns a failure
   * (especially DEVICE_REMOVED) so the underlying validation error appears next to the failing
   * call instead of being lost inside the runtime queue. No-op on builds without
   * TGFX_D3D12_DEBUG_LAYER (and outside Debug builds), where the InfoQueue is not populated.
   */
  void drainDebugMessages(const char* tag);

  /**
   * Returns the singleton compute-shader mipmap generator, creating it on first use. The
   * generator is owned by the GPU because its root signature and pipeline state can be reused
   * across every D3D12CommandEncoder that asks to generate mipmaps. Returns nullptr if compute
   * shader compilation or pipeline creation failed.
   */
  D3D12MipmapGenerator* mipmapGenerator();

  /**
   * Process-wide shader-visible CBV/SRV/UAV ring backing every D3D12RenderPass binding. One large
   * heap is created once at GPU construction; render passes sub-allocate slots out of it and the
   * descriptors are reclaimed as soon as the owning fence signals. Avoids the per-pass
   * CreateDescriptorHeap call and the associated GPU-VA churn.
   */
  const D3D12DescriptorRing& srvRing() const {
    return _srvRing;
  }

  // Encoders created before a failed queue signal may still be recording.
  D3D12DescriptorRing::Range allocateSrvRange(uint32_t count) {
    if (isContextLost()) return {};
    return _srvRing.allocate(count);
  }

  /**
   * Returns the CPU descriptor handle of transient RTV slot `slot`. Non-shader-visible RTV
   * descriptors are consumed by the driver while recording ClearRenderTargetView /
   * OMSetRenderTargets, so each render pass overwrites the same scratch slots instead of waiting
   * for fence reclamation. Returns an uninitialised handle when `slot` is out of range.
   */
  D3D12_CPU_DESCRIPTOR_HANDLE rtvDescriptorHandle(uint32_t slot) const {
    if (_rtvHeap == nullptr || slot >= RTV_SCRATCH_CAPACITY) {
      return {};
    }
    D3D12_CPU_DESCRIPTOR_HANDLE handle = _rtvScratchBase;
    handle.ptr += static_cast<SIZE_T>(slot) * _rtvScratchDescriptorSize;
    return handle;
  }

  /**
   * Returns the CPU descriptor handle of the single transient DSV slot used while recording a
   * render pass.
   */
  D3D12_CPU_DESCRIPTOR_HANDLE dsvDescriptorHandle() const {
    return _dsvScratchBase;
  }

  /**
   * Allocates a GPU descriptor handle in the process-wide shader-visible Sampler heap and writes
   * `desc` into it. The slot is never freed; the sampler heap is bounded by D3D12's hard 2048
   * limit and every distinct SamplerDescriptor is created at most once via D3D12GPU's sampler
   * cache, so the heap effectively acts as an append-only descriptor table. Returns an
   * uninitialised handle (.ptr == 0) if the heap is exhausted.
   */
  D3D12_GPU_DESCRIPTOR_HANDLE allocatePermanentSamplerSlot(const D3D12_SAMPLER_DESC& desc);

  /**
   * Returns the underlying shader-visible Sampler heap. Used by D3D12CommandEncoder when binding
   * heaps onto a fresh command list (D3D12 requires SetDescriptorHeaps once per list).
   */
  ID3D12DescriptorHeap* samplerHeap() const {
    return _samplerHeap.Get();
  }

  /**
   * Pool of (ID3D12CommandAllocator, ID3D12GraphicsCommandList) pairs reused across
   * encoders/queue uploads. Avoids the per-submission CreateCommandAllocator/CreateCommandList
   * overhead. Pairs are returned to the pool by reclaimSubmission once their fence signals.
   */
  D3D12CommandListPool& commandListPool() {
    return _commandListPool;
  }

  /**
   * Returns a shared root signature matching `shapeKey`, or null if not cached. Pipelines query
   * the cache before serialising/creating their own root signature; on a hit they reuse the
   * existing object (incrementing its ComPtr refcount), avoiding the cost of
   * D3D12SerializeRootSignature + ID3D12Device::CreateRootSignature on every PSO build.
   */
  ComPtr<ID3D12RootSignature> findRootSignature(const std::vector<uint8_t>& shapeKey);

  /**
   * Inserts a freshly-built root signature under `shapeKey`. Subsequent pipelines with the same
   * binding shape will hit the cache. The shape key is a compact serialisation of the binding
   * layout (uniform-block count + visibilities, sampler count) generated by D3D12RenderPipeline.
   */
  void cacheRootSignature(std::vector<uint8_t> shapeKey, ComPtr<ID3D12RootSignature> rootSignature);

  /**
   * Process-wide UPLOAD-heap ring used to stage texture pixel uploads (and other CPU-to-GPU
   * data). Sub-allocations live until the owning fence signals; callers fall back to a one-off
   * CreateCommittedResource only if a single allocation exceeds the ring's capacity or the
   * ring is fully in flight.
   */
  D3D12UploadHeap& uploadHeap() {
    return _uploadHeap;
  }

 private:
  void markContextLost(const char* tag);
  explicit D3D12GPU(ComPtr<ID3D12Device> device, ComPtr<IDXGIAdapter1> adapter);

  struct ResourceDeleter {
    std::weak_ptr<ReturnQueue> queue;
    void operator()(D3D12Resource* resource) const;
  };

  std::shared_ptr<D3D12Resource> addResource(D3D12Resource* resource);

  static uint32_t MakeSamplerKey(const SamplerDescriptor& descriptor);

  void initInfo();
  void initFeatures();
  void initLimits();

  ComPtr<ID3D12Device> d3d12Device = nullptr;
  ComPtr<IDXGIAdapter1> dxgiAdapter = nullptr;
  GPUInfo _info = {};
  GPUFeatures _features = {};
  GPULimits _limits = {};
  std::unique_ptr<D3D12CommandQueue> commandQueue = nullptr;
  std::shared_ptr<ReturnQueue> returnQueue = ReturnQueue::Make();
  std::unordered_map<uint32_t, std::shared_ptr<Sampler>> samplerCache = {};

  // Cache compiled shader modules. The upper layer's Program cache does not deduplicate
  // individual vertex/fragment stages, so unrelated programs sharing one stage would otherwise
  // repeat the HLSL compile / DXBC copy on every build. The key covers every payload field:
  // DXBC modules carry their code in binaryData with an empty code string, so a stage+code key
  // would collide across distinct binaries.
  struct ShaderCacheKey {
    uint32_t stage = 0;
    uint32_t format = 0;
    std::string code;
    std::string binary;
    std::map<std::string, unsigned> uniformSlots;
    bool operator==(const ShaderCacheKey& other) const {
      return stage == other.stage && format == other.format && code == other.code &&
             binary == other.binary && uniformSlots == other.uniformSlots;
    }
  };
  struct ShaderCacheKeyHash {
    size_t operator()(const ShaderCacheKey& k) const noexcept {
      size_t hash = std::hash<std::string>{}(k.code);
      hash ^=
          std::hash<std::string>{}(k.binary) + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
      hash ^= static_cast<size_t>(k.stage) * 0x9E3779B97F4A7C15ull;
      hash ^= static_cast<size_t>(k.format) * 0xC2B2AE3D27D4EB4Full;
      for (const auto& entry : k.uniformSlots) {
        hash ^= std::hash<std::string>{}(entry.first) * 0x9E3779B97F4A7C15ull;
        hash ^= static_cast<size_t>(entry.second) * 0xC2B2AE3D27D4EB4Full;
      }
      return hash;
    }
  };
  std::unordered_map<ShaderCacheKey, std::shared_ptr<D3D12ShaderModule>, ShaderCacheKeyHash>
      shaderModuleCache;

  // Process-wide cache of root signatures keyed by their binding-layout shape (uniform-block
  // count + visibilities, sampler count). Almost every pipeline in tgfx falls into one of a
  // handful of shapes, so this turns the SerializeRootSignature + CreateRootSignature pair
  // (combined ~30-100 us per call on first hit) into an unordered_map lookup for the steady
  // state. Keys are arbitrary-length byte strings rather than a fixed integer to leave room
  // for additional layout metadata without introducing hash collisions.
  struct ShapeKeyHash {
    size_t operator()(const std::vector<uint8_t>& key) const noexcept {
      // FNV-1a 64-bit, sufficient for the small distinct-shape population we see in practice.
      size_t hash = 1469598103934665603ull;
      for (auto byte : key) {
        hash ^= static_cast<size_t>(byte);
        hash *= 1099511628211ull;
      }
      return hash;
    }
  };
  std::unordered_map<std::vector<uint8_t>, ComPtr<ID3D12RootSignature>, ShapeKeyHash>
      rootSignatureCache;
  // Lazily-initialised compute pipeline used by D3D12CommandEncoder::generateMipmapsForTexture.
  // Built on first use so backends that never request mipmaps don't pay the shader-compile cost.
  std::unique_ptr<D3D12MipmapGenerator> _mipmapGenerator = nullptr;

  // Process-wide shader-visible descriptor heaps used by render passes. The CBV/SRV/UAV ring is
  // sized for thousands of unique bindings per frame and is recycled per-fence. The Sampler heap
  // is append-only (capped at D3D12's 2048 limit; one entry per unique SamplerDescriptor for the
  // life of the GPU instance) and therefore does not need a ring tail pointer.
  static constexpr uint32_t SRV_RING_CAPACITY = 64 * 1024;
  static constexpr uint32_t SAMPLER_HEAP_CAPACITY = 2048;
  // RTV / DSV descriptors are non-shader-visible CPU handles that the driver copies while
  // recording the render pass clear/bind commands, so they do not need to stay valid until GPU
  // execution. Each render pass overwrites the same scratch slots instead of waiting for fence
  // reclamation: a single pass uses at most D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT color views
  // and one depth-stencil view.
  static constexpr uint32_t RTV_SCRATCH_CAPACITY =
      static_cast<uint32_t>(D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT);
  static constexpr uint32_t DSV_SCRATCH_CAPACITY = 1;
  D3D12DescriptorRing _srvRing;
  ComPtr<ID3D12DescriptorHeap> _rtvHeap = nullptr;
  ComPtr<ID3D12DescriptorHeap> _dsvHeap = nullptr;
  D3D12_CPU_DESCRIPTOR_HANDLE _rtvScratchBase = {};
  D3D12_CPU_DESCRIPTOR_HANDLE _dsvScratchBase = {};
  uint32_t _rtvScratchDescriptorSize = 0;
  ComPtr<ID3D12DescriptorHeap> _samplerHeap = nullptr;
  uint32_t _samplerHeapSize = 0;
  uint32_t _samplerHeapCapacity = 0;
  uint32_t _samplerDescriptorIncrement = 0;

  // Pool of recycled command allocator + graphics command list pairs. Populated by
  // reclaimSubmission once a submission's fence signals; consumed by D3D12CommandEncoder::Make
  // and the transient upload-list paths inside D3D12CommandQueue.
  D3D12CommandListPool _commandListPool;

  // Process-wide UPLOAD ring used by D3D12CommandQueue::writeTexture / writeBuffer. Initial
  // capacity is sized for typical glyph atlas / blur seed traffic; oversize allocations or a
  // saturated ring fall back to per-call CreateCommittedResource so behaviour stays correct
  // even when the steady-state fast path can't satisfy the request.
  static constexpr size_t UPLOAD_HEAP_CAPACITY = 64 * 1024 * 1024;
  D3D12UploadHeap _uploadHeap;

  // Submission state. Following the Vulkan model, the GPU owns the frame fence and the inflight
  // queue; D3D12CommandQueue is a thin coordination layer that builds a SubmitRequest and hands
  // it to executeSubmission(). Frame-fence values are monotonically increasing.
  static constexpr size_t MAX_FRAMES_IN_FLIGHT = 2;

  struct InflightSubmission {
    uint64_t fenceValue = 0;
    // Steady_clock timestamp recorded at submit() time. When the matching fence value is
    // reached, this value gets published to _lastFenceSignalTime so the ResourceCache can
    // tell which scratch resources the GPU is definitely done reading.
    std::chrono::steady_clock::time_point frameTime = {};
    D3D12FrameSession session;
    std::vector<PendingUpload> uploads;
  };

  CommandQueue::SubmitResult trackSubmission(SubmitRequest& request, bool externalSignalFailed);
  void reclaimSubmission(InflightSubmission& submission);
  void pollCompletedSubmissions();
  HRESULT signalExternalSemaphore(ID3D12Fence* fence, uint64_t value);
  HRESULT signalFrameFence();
  HRESULT retryCompletionSignal();
  bool waitForFrameFence(uint64_t fenceValue);
  bool pollRetirement();
  void waitForRetirement();
  static void CALLBACK CompleteRetirement(PTP_CALLBACK_INSTANCE callback, void* data,
                                          PTP_TIMER timer);
  void releaseAll();

  /**
   * Acquires every IDXGIKeyedMutex the session touched. If a mutex is still held by an earlier
   * inflight submission, waits precisely for that submission's fence and drives
   * reclaimSubmission() to release the mutex before re-acquiring, avoiding the self-deadlock
   * that would otherwise happen on the AcquireSync timeout. On failure, any mutexes already
   * acquired inside this call are released; the caller must abandon the submission.
   */
  bool acquireSessionMutexes(D3D12FrameSession& session);

  void releasePartiallyAcquiredMutexes(const D3D12FrameSession& session, size_t acquiredCount);

  ComPtr<ID3D12Fence> _frameFence = nullptr;
  HANDLE _frameFenceEvent = nullptr;
  uint64_t _lastSignalledFenceValue = 0;
  // Timestamp of the most recently completed (fence-signalled) inflight submission. Stored as
  // int64 ticks so it can be loaded/stored atomically. Updated from the same thread that owns
  // the GPU, but exposed via std::atomic so a future readback thread (if any) sees a coherent
  // value without taking the GPU lock.
  std::atomic<int64_t> _lastFenceSignalTime = {0};
  std::deque<InflightSubmission> inflightSubmissions;
  // Fence value under which each keyed mutex was last acquired, so acquireSessionMutexes can wait
  // on the correct predecessor when the same shared surface is sampled across frames. Entries are
  // erased in reclaimSubmission only when the recorded fence matches the reclaimed submission — a
  // later acquire may have overwritten the entry with a higher fence, which must be preserved.
  std::unordered_map<IDXGIKeyedMutex*, uint64_t> mutexAcquireFenceValues;
  bool contextLost = false;
  bool retiring = false;
  // Closing the context does not retire work already accepted by a live device.
  bool completionSignalMissing = false;
#ifdef TGFX_D3D12_TEST_HOOKS
  bool failNextFrameFenceSignal = false;
  bool failNextExternalSemaphoreSignal = false;
#endif
  std::atomic<HMODULE> retirementModule{nullptr};
  ULONGLONG retirementWarningTime = 0;
};

}  // namespace tgfx
