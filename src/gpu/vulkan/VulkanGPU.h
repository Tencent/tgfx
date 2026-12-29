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
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>
#include "core/utils/ReturnQueue.h"
#include "gpu/CompletionCallback.h"
#include "gpu/CompletionWatcher.h"
#include "gpu/vulkan/VulkanAPI.h"
#include "gpu/vulkan/VulkanCaps.h"
#include "gpu/vulkan/VulkanExtensions.h"
#include "gpu/vulkan/VulkanFrameSession.h"
#include "gpu/vulkan/VulkanPresentationState.h"
#include "tgfx/gpu/GPU.h"

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaAllocation)

namespace tgfx {

class VulkanCommandQueue;
class VulkanSemaphore;
class VulkanTexture;

/**
 * Vulkan GPU implementation. Owns the VkDevice and all device-scoped state.
 *
 * Three responsibilities:
 *   1. Resource factory — creates textures, buffers, pipelines, samplers, encoders.
 *   2. Device access — exposes VkDevice/VkQueue/VmaAllocator to internal Vulkan classes.
 *   3. Frame submission lifecycle — manages the fence pool, in-flight submission queue, and
 *      resource reclamation. This is the single authority that determines when GPU resources
 *      can be safely destroyed (via fence signal).
 *
 * Resource ownership model:
 *   - Long-lived resources (VkBuffer, VkImage, VkPipeline) are wrapped in VulkanResource
 *     subclasses and tracked via shared_ptr + ReturnQueue. When refcount reaches zero, they
 *     enter the ReturnQueue; processUnreferencedResources() calls onRelease() on the GPU thread.
 *   - Per-frame resources (VkCommandPool, VkRenderPass, VkFramebuffer, VkDescriptorPool,
 *     staging buffers) are aggregated in a FrameSession and held by an InflightSubmission.
 *     reclaimSubmission() destroys them after the fence signals.
 *   - The InflightSubmission also holds shared_ptr references (retainedResources) to prevent
 *     long-lived resources from being destroyed while the GPU is still reading them.
 *
 * Shutdown ordering (releaseAll):
 *   waitAllInflightSubmissions -> commandQueue -> fencePool -> caches -> resources -> VMA -> Device
 */
class VulkanGPU : public GPU {
 public:
  static std::unique_ptr<VulkanGPU> Make();

  static std::unique_ptr<VulkanGPU> MakeFrom(VkInstance instance, VkPhysicalDevice physicalDevice,
                                             VkDevice device, VkQueue queue,
                                             uint32_t queueFamilyIndex);

  ~VulkanGPU() override;

  // GPU interface implementation
  const GPUInfo* info() const override {
    return caps->info();
  }

  const GPUFeatures* features() const override {
    return caps->features();
  }

  const GPULimits* limits() const override {
    return caps->limits();
  }

  CommandQueue* queue() const override;

  bool isFormatRenderable(PixelFormat format) const override {
    return caps->isFormatRenderable(format);
  }

  /**
   * Whether a fatal device error (e.g. VK_ERROR_DEVICE_LOST) was observed. Once set, the device
   * never submits again, so the caches holding pipelines must be dropped.
   */
  bool isContextLost() const {
    return contextLost;
  }

  // Called on the device thread to stop submissions and discard pending uploads.
  void markContextLost();

  int getSampleCount(int requestedCount, PixelFormat pixelFormat) const override;
  std::shared_ptr<GPUBuffer> createBuffer(size_t size, uint32_t usage) override;
  std::shared_ptr<Texture> createTexture(const TextureDescriptor& descriptor) override;
  std::shared_ptr<Sampler> createSampler(const SamplerDescriptor& descriptor) override;

  /// The device-wide 1x1 transparent image view and default sampler used to complete a descriptor
  /// set whose declared sampler is intentionally unbound for this draw.
  std::pair<VkImageView, VkSampler> placeholderBindings();
  std::shared_ptr<ShaderModule> createShaderModule(
      const ShaderModuleDescriptor& descriptor) override;

  /// Creates a module from SPIR-V words the caller already owns, so the program route skips the byte
  /// round trip the public descriptor needs.
  std::shared_ptr<ShaderModule> createShaderModuleFromWords(
      ShaderStage stage, const std::vector<uint32_t>& words,
      const std::map<std::string, unsigned>& uniformSlots);

  std::shared_ptr<RenderPipeline> createRenderPipeline(
      const RenderPipelineDescriptor& descriptor) override;
  std::shared_ptr<CommandEncoder> createCommandEncoder() override;
  std::vector<std::shared_ptr<Texture>> importHardwareTextures(HardwareBufferRef hardwareBuffer,
                                                               uint32_t usage) override;
  std::shared_ptr<Texture> importBackendTexture(const BackendTexture& backendTexture,
                                                uint32_t usage, bool adopted = false) override;
  std::shared_ptr<Texture> importBackendRenderTarget(
      const BackendRenderTarget& backendRenderTarget) override;
  std::shared_ptr<Semaphore> importBackendSemaphore(const BackendSemaphore& semaphore) override;
  BackendSemaphore stealBackendSemaphore(std::shared_ptr<Semaphore> semaphore) override;

  // Vulkan handle accessors
  VkInstance instance() const {
    return vulkanInstance;
  }

  VkPhysicalDevice physicalDevice() const {
    return vulkanPhysicalDevice;
  }

  VkDevice device() const {
    return vulkanDevice;
  }

  VkQueue graphicsQueue() const {
    return vulkanQueue;
  }

  uint32_t graphicsQueueIndex() const {
    return queueFamilyIndex;
  }

  VmaAllocator allocator() const {
    return vmaAllocator;
  }

  VkPipelineCache pipelineCache() const {
    return vulkanPipelineCache;
  }

  const VulkanCaps* vulkanCaps() const {
    return caps.get();
  }

  const VulkanExtensions& extensions() const {
    return _extensions;
  }

  VkFormat vertexFormat(VertexFormat format) const {
    return caps->vertexFormat(format);
  }

  VkFormat getVkFormat(PixelFormat format) const {
    return caps->getVkFormat(format);
  }

  // Resource management (used by all internal Vulkan classes)
  // Long-lived resources are tracked via shared_ptr + ReturnQueue. When refcount reaches zero,
  // processUnreferencedResources() calls onRelease() on the GPU thread.
  template <typename T, typename... Args>
  std::shared_ptr<T> makeResource(Args&&... args) {
    static_assert(std::is_base_of_v<VulkanResource, T>, "T must be a subclass of VulkanResource!");
    auto resource = new T(std::forward<Args>(args)...);
    return std::static_pointer_cast<T>(addResource(resource));
  }

  void processUnreferencedResources();

  /** Attempts shutdown, retaining resources whose GPU use cannot be confirmed to have ended. */
  bool releaseAll();

  // Submission (used by VulkanCommandQueue)
  // VulkanCommandQueue assembles a SubmitRequest from pending uploads, render commands, and
  // semaphores, then hands it to executeSubmission(). The GPU manages fence allocation,
  // backpressure, vkQueueSubmit, inflight tracking, and resource reclamation after fence signal.
  static constexpr size_t MAX_FRAMES_IN_FLIGHT = 2;

  /**
   * Holds a VkFence shared with a completion waiter. The fence returns to the fence pool when the
   * last lease is released, so a submission cannot reset or recycle it while a waiter is using it.
   */
  struct FenceLease {
    VkFence fence = VK_NULL_HANDLE;
    VulkanGPU* gpu = nullptr;

    ~FenceLease();
  };

  // Snapshot of a writeTexture() call. Staging buffer holds CPU-side pixel data; the GPU copy
  // is recorded at submit() time. Destroyed via reclaimSubmission() after fence signals.
  struct PendingUpload {
    VkBuffer stagingBuffer = VK_NULL_HANDLE;
    VmaAllocation stagingAlloc = VK_NULL_HANDLE;
    std::shared_ptr<VulkanTexture> texture;
    VkBufferImageCopy region = {};
  };

  // All parameters for a single vkQueueSubmit + optional vkQueuePresentKHR. After consumption,
  // move-only fields (session, uploads, semaphores) are transferred into InflightSubmission.
  // Every inserted signal semaphore belongs to this submission; an empty vector means no signal.
  struct SubmitRequest {
    FrameSession session;
    std::vector<PendingUpload> uploads;
    std::vector<VkCommandBuffer> commandBuffers;
    std::vector<std::shared_ptr<VulkanSemaphore>> signalSemaphores;
    std::vector<std::shared_ptr<VulkanSemaphore>> waitSemaphores;
    CompletionCallback completion;
    std::chrono::steady_clock::time_point frameTime = {};

    // A swapchain frame of this submission: either an acquire wait or a presentation, never both.
    struct PresentInfo {
      VkSwapchainKHR swapchain = VK_NULL_HANDLE;
      uint32_t imageIndex = 0;
      VkImage image = VK_NULL_HANDLE;
      VulkanAcquireSync acquire;
      VkSemaphore presentSemaphore = VK_NULL_HANDLE;
      std::shared_ptr<VkImageLayout> layout;
      std::shared_ptr<bool> outOfDate;
      bool presents = false;
    };
    std::vector<PresentInfo> presents;
  };

  /** Submits the request, taking its resources only if the queue accepts it. */
  bool executeSubmission(SubmitRequest& request);
  void waitAllInflightSubmissions();

  /** Defers window destruction until the GPU can drain submissions on the context thread. */
  void deferSwapchainRelease(VkSwapchainKHR swapchain, VkSurfaceKHR surface,
                             std::vector<std::shared_ptr<VulkanSwapchainImageState>> images);

  /** Reclaims swapchains retired by windows, on the context thread. */
  bool reclaimRetiredSwapchains();

  /** Drains submitted work and unconsumed acquisitions before changing a swapchain. */
  bool drainForSwapchainChange();

  std::chrono::steady_clock::time_point lastFenceSignalTime() const;

  void reclaimAbandonedSession(FrameSession session);

  /** Makes a semaphore and a fence for a single swapchain acquisition. */
  VulkanAcquireSync makeAcquireSync();

  /** Releases the synchronization objects after the acquire has finished, if it succeeded. */
  void releaseAcquireSync(VulkanAcquireSync acquire, bool acquired);

  /** Releases acquisitions and invalidates presentations that were not submitted. */
  void abandonPresents(std::vector<SubmitRequest::PresentInfo>& presents);

  VkDescriptorPool acquireDescriptorPool();
  void releaseDescriptorPool(VkDescriptorPool pool);

 private:
  VulkanGPU();

  // Initialization
  bool initVulkan();
  bool createInstance();
  void installDebugMessenger();
  bool pickPhysicalDevice();
  bool createDevice();
  bool createAllocator(uint32_t apiVersion);
  /// Creates the device-wide placeholder texture and sampler ahead of any render pass recording,
  /// so completing an unbound sampler descriptor never allocates GPU resources inside a pass.
  void createPlaceholderResources();

  // Device handles (immutable after init; when adopted==true, caller owns device and instance)
  VkInstance vulkanInstance = VK_NULL_HANDLE;
  VkPhysicalDevice vulkanPhysicalDevice = VK_NULL_HANDLE;
  VkDevice vulkanDevice = VK_NULL_HANDLE;
  VkQueue vulkanQueue = VK_NULL_HANDLE;
  uint32_t queueFamilyIndex = 0;
  VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
  bool debugUtilsEnabled = false;
  VmaAllocator vmaAllocator = VK_NULL_HANDLE;
  VkPipelineCache vulkanPipelineCache = VK_NULL_HANDLE;
  VulkanExtensions _extensions;
  bool adopted = false;

  // Subsystems
  std::unique_ptr<VulkanCaps> caps;
  std::unique_ptr<VulkanCommandQueue> commandQueue;

  // Resource tracking (resources list + ReturnQueue for deferred destruction)
  std::shared_ptr<VulkanResource> addResource(VulkanResource* resource);
  static uint32_t MakeSamplerKey(const SamplerDescriptor& descriptor);

  std::list<VulkanResource*> resources = {};
  std::shared_ptr<ReturnQueue> returnQueue = ReturnQueue::Make();
  std::unordered_map<uint32_t, std::shared_ptr<Sampler>> samplerCache = {};
  std::shared_ptr<Texture> placeholderTexture = nullptr;
  std::shared_ptr<Sampler> placeholderSampler = nullptr;
  std::vector<VkDescriptorPool> descriptorPoolCache = {};

  // Submission state (fence pool and inflight queue)
  // InflightSubmission holds per-frame resources until the fence confirms GPU completion.
  struct InflightSubmission {
    VkFence fence = VK_NULL_HANDLE;
    std::shared_ptr<FenceLease> fenceLease = nullptr;
    std::chrono::steady_clock::time_point frameTime = {};
    FrameSession session;
    std::vector<PendingUpload> uploads;
    std::vector<VulkanAcquireSync> acquisitions;
  };

  void reclaimSubmission(InflightSubmission& submission);
  void pollCompletedSubmissions();
  bool reclaimDeferredAcquisitions(bool wait);
  VkFence acquireFence();
  void recycleFence(VkFence fence);

  std::deque<InflightSubmission> inflightSubmissions;
  std::mutex acquireMutex;
  std::vector<VulkanAcquireSync> deferredAcquisitions;
  struct RetiredSwapchain {
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    std::vector<std::shared_ptr<VulkanSwapchainImageState>> images;
  };
  std::mutex retiredSwapchainMutex;
  std::vector<RetiredSwapchain> retiredSwapchains;
  std::mutex fencePoolMutex;
  std::vector<VkFence> fencePool;
  CompletionWatcher completionWatcher;
  std::atomic<int64_t> _lastFenceSignalTime = {0};

  std::atomic<bool> contextLost = false;
};

}  // namespace tgfx
