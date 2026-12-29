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

#include "D3D12GPU.h"
#include <dxgi1_4.h>
#include <algorithm>
#include <string>
#include <utility>
#include <vector>
#include "D3D12Buffer.h"
#include "D3D12CommandEncoder.h"
#include "D3D12CommandQueue.h"
#include "D3D12HardwareTexture.h"
#include "D3D12MipmapGenerator.h"
#include "D3D12RenderPipeline.h"
#include "D3D12Resource.h"
#include "D3D12Sampler.h"
#include "D3D12Semaphore.h"
#include "D3D12ShaderModule.h"
#include "D3D12Texture.h"
#include "core/utils/Log.h"
#include "gpu/ShaderDump.h"
#include "gpu/TextureBindingValidation.h"

namespace tgfx {

// Maximum time in milliseconds to wait for a fence to signal before declaring the context lost.
// Sized generously so slow CI runners running the WARP software rasterizer can still finish a
// heavy render frame before the wait aborts, while still guarding against a genuine device hang.
static constexpr DWORD FENCE_WAIT_TIMEOUT_MS = 60000;

// Give a finishing frame a short chance to drain without delaying destruction behind an
// external fence. Pending work then stays alive independently of the Context.
static constexpr DWORD SHUTDOWN_WAIT_TIMEOUT_MS = 100;
static constexpr DWORD RETIREMENT_POLL_INTERVAL_MS = 250;

// AcquireSync timeout. Self-contention is resolved via fence wait in acquireSessionMutexes, so
// this only bounds external producers. 5s tolerates legitimate GPU-composition jitter while still
// bounding a genuine hang.
static constexpr DWORD KEYED_MUTEX_ACQUIRE_TIMEOUT_MS = 5000;

bool HardwareBufferAvailable() {
  return true;
}

#ifdef TGFX_D3D12_DEBUG_LAYER
void D3D12GPU::drainDebugMessages(const char* tag) {
  if (d3d12Device == nullptr) {
    return;
  }
  ComPtr<ID3D12InfoQueue> infoQueue = nullptr;
  if (FAILED(d3d12Device->QueryInterface(IID_PPV_ARGS(&infoQueue)))) {
    return;
  }
  auto count = infoQueue->GetNumStoredMessages();
  for (UINT64 i = 0; i < count; i++) {
    SIZE_T msgLen = 0;
    infoQueue->GetMessage(i, nullptr, &msgLen);
    std::vector<char> buf(msgLen);
    auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
    if (SUCCEEDED(infoQueue->GetMessage(i, msg, &msgLen))) {
      LOGE("[D3D12 debug @ %s] %.*s", tag, static_cast<int>(msg->DescriptionByteLength),
           msg->pDescription);
    }
  }
  if (count > 0) {
    infoQueue->ClearStoredMessages();
  }
}
#else
void D3D12GPU::drainDebugMessages(const char*) {
}
#endif

static ComPtr<IDXGIAdapter1> FindAdapter(ID3D12Device* device) {
  ComPtr<IDXGIFactory4> factory = nullptr;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
    return nullptr;
  }
  LUID luid = device->GetAdapterLuid();
  ComPtr<IDXGIAdapter1> adapter = nullptr;
  for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
    DXGI_ADAPTER_DESC1 desc = {};
    adapter->GetDesc1(&desc);
    if (desc.AdapterLuid.LowPart == luid.LowPart && desc.AdapterLuid.HighPart == luid.HighPart) {
      return adapter;
    }
    adapter = nullptr;
  }
  return nullptr;
}

std::unique_ptr<D3D12GPU> D3D12GPU::Make(ComPtr<ID3D12Device> device) {
  if (device == nullptr) {
    return nullptr;
  }
  auto adapter = FindAdapter(device.Get());
  auto gpu = std::unique_ptr<D3D12GPU>(new D3D12GPU(std::move(device), std::move(adapter)));
  if (gpu->commandQueue == nullptr || gpu->commandQueue->d3d12CommandQueue() == nullptr ||
      gpu->_frameFence == nullptr || gpu->_frameFenceEvent == nullptr ||
      gpu->_srvRing.heap() == nullptr || gpu->_rtvHeap == nullptr || gpu->_dsvHeap == nullptr ||
      gpu->_samplerHeap == nullptr || gpu->_uploadHeap.capacity() == 0) {
    return nullptr;
  }
  return gpu;
}

D3D12GPU::D3D12GPU(ComPtr<ID3D12Device> device, ComPtr<IDXGIAdapter1> adapter)
    : d3d12Device(std::move(device)), dxgiAdapter(std::move(adapter)) {
  initInfo();
  initFeatures();
  initLimits();
  // Create the per-frame fence and its waitable event before the command queue, since the queue
  // uses these handles when scheduling Signal/Wait operations.
  if (FAILED(d3d12Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_frameFence)))) {
    LOGE("D3D12GPU: failed to create frame fence.");
    return;
  }
  _frameFenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (_frameFenceEvent == nullptr) {
    LOGE("D3D12GPU: failed to create frame fence event.");
    _frameFence = nullptr;
    return;
  }
  // Allocate the process-wide shader-visible CBV/SRV/UAV ring up front. Failure here means we
  // cannot satisfy any subsequent render-pass binding, so propagate it through to Make() via the
  // null-heap check rather than letting the GPU come up half-initialised.
  if (!_srvRing.init(d3d12Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                     SRV_RING_CAPACITY)) {
    LOGE("D3D12GPU: failed to initialise CBV/SRV/UAV descriptor ring.");
    return;
  }
  // Allocate the process-wide shader-visible Sampler heap. Append-only, capped at D3D12's hard
  // 2048-descriptor limit. Each unique SamplerDescriptor consumes one slot for the lifetime of
  // the GPU instance.
  D3D12_DESCRIPTOR_HEAP_DESC samplerDesc = {};
  samplerDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
  samplerDesc.NumDescriptors = SAMPLER_HEAP_CAPACITY;
  samplerDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  if (FAILED(d3d12Device->CreateDescriptorHeap(&samplerDesc, IID_PPV_ARGS(&_samplerHeap)))) {
    LOGE("D3D12GPU: failed to create shader-visible Sampler heap.");
    return;
  }
  _samplerHeapCapacity = SAMPLER_HEAP_CAPACITY;
  _samplerDescriptorIncrement =
      d3d12Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
  // Allocate the process-wide UPLOAD ring used to stage CPU-to-GPU pixel/buffer data. Failure
  // is surfaced through the capacity-zero check in Make() so the GPU does not come up with a
  // partially-functional upload path.
  if (!_uploadHeap.init(d3d12Device.Get(), UPLOAD_HEAP_CAPACITY)) {
    LOGE("D3D12GPU: failed to initialise UPLOAD heap.");
    return;
  }
  // Non-shader-visible RTV / DSV scratch heaps hold only the descriptors for the render pass
  // currently being recorded: the driver copies the views while recording Clear* and
  // OMSetRenderTargets, so each pass can overwrite the same slots without a fence wait.
  D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
  rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
  rtvDesc.NumDescriptors = RTV_SCRATCH_CAPACITY;
  rtvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
  if (FAILED(d3d12Device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&_rtvHeap)))) {
    LOGE("D3D12GPU: failed to create RTV descriptor scratch heap.");
    return;
  }
  _rtvScratchBase = _rtvHeap->GetCPUDescriptorHandleForHeapStart();
  _rtvScratchDescriptorSize =
      d3d12Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

  D3D12_DESCRIPTOR_HEAP_DESC dsvDesc = {};
  dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
  dsvDesc.NumDescriptors = DSV_SCRATCH_CAPACITY;
  dsvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
  if (FAILED(d3d12Device->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&_dsvHeap)))) {
    LOGE("D3D12GPU: failed to create DSV descriptor scratch heap.");
    return;
  }
  _dsvScratchBase = _dsvHeap->GetCPUDescriptorHandleForHeapStart();
  commandQueue = std::make_unique<D3D12CommandQueue>(this);
}

D3D12_GPU_DESCRIPTOR_HANDLE D3D12GPU::allocatePermanentSamplerSlot(const D3D12_SAMPLER_DESC& desc) {
  D3D12_GPU_DESCRIPTOR_HANDLE invalid = {};
  if (_samplerHeap == nullptr || _samplerHeapSize >= _samplerHeapCapacity) {
    LOGE("D3D12GPU::allocatePermanentSamplerSlot: sampler heap exhausted (%u/%u).",
         _samplerHeapSize, _samplerHeapCapacity);
    return invalid;
  }
  auto slot = _samplerHeapSize++;
  D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle = _samplerHeap->GetCPUDescriptorHandleForHeapStart();
  cpuHandle.ptr += static_cast<SIZE_T>(slot) * _samplerDescriptorIncrement;
  d3d12Device->CreateSampler(&desc, cpuHandle);
  D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle = _samplerHeap->GetGPUDescriptorHandleForHeapStart();
  gpuHandle.ptr += static_cast<UINT64>(slot) * _samplerDescriptorIncrement;
  return gpuHandle;
}

static HMODULE RetainRetirementModule() {
  static const wchar_t ModuleAnchor = 0;
  HMODULE module = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, &ModuleAnchor, &module);
  return module;
}

static void ScheduleRetirement(PTP_TIMER timer) {
  LARGE_INTEGER delay = {};
  delay.QuadPart = -10000LL * RETIREMENT_POLL_INTERVAL_MS;
  FILETIME dueTime = {delay.LowPart, static_cast<DWORD>(delay.HighPart)};
  SetThreadpoolTimer(timer, &dueTime, 0, 0);
}

void D3D12GPU::Retire(std::unique_ptr<D3D12GPU> gpu) {
  if (gpu == nullptr) {
    return;
  }
  gpu->retiring = true;
  if (gpu->inflightSubmissions.empty()) {
    return;
  }
  gpu->pollCompletedSubmissions();
  if (gpu->inflightSubmissions.empty()) {
    return;
  }
  if (SUCCEEDED(gpu->retryCompletionSignal()) &&
      SUCCEEDED(gpu->_frameFence->SetEventOnCompletion(gpu->inflightSubmissions.back().fenceValue,
                                                       gpu->_frameFenceEvent))) {
    WaitForSingleObject(gpu->_frameFenceEvent, SHUTDOWN_WAIT_TIMEOUT_MS);
  }
  gpu->pollCompletedSubmissions();
  if (gpu->inflightSubmissions.empty()) {
    return;
  }

  gpu->retirementWarningTime = GetTickCount64() + FENCE_WAIT_TIMEOUT_MS;
  // Keep the module loaded from the first scheduled callback until the last one returns.
  if (auto module = RetainRetirementModule()) {
    if (auto timer = CreateThreadpoolTimer(CompleteRetirement, gpu.get(), nullptr)) {
      auto* pendingGPU = gpu.release();
      pendingGPU->retirementModule.store(module, std::memory_order_release);
      ScheduleRetirement(timer);
      return;
    }
    FreeLibrary(module);
  }
  LOGE("D3D12GPU::Retire: could not schedule retirement; waiting on the calling thread.");
}

void CALLBACK D3D12GPU::CompleteRetirement(PTP_CALLBACK_INSTANCE callback, void* data,
                                           PTP_TIMER timer) {
  auto* gpu = static_cast<D3D12GPU*>(data);
  auto module = gpu->retirementModule.exchange(nullptr, std::memory_order_acquire);
  DEBUG_ASSERT(module != nullptr);
  if (!gpu->pollRetirement()) {
    // Publish the GPU state and a new module reference before handing off to the next callback.
    if (auto nextModule = RetainRetirementModule()) {
      gpu->retirementModule.store(nextModule, std::memory_order_release);
      FreeLibraryWhenCallbackReturns(callback, module);
      ScheduleRetirement(timer);
      return;
    }
    LOGE("D3D12GPU::Retire: could not reschedule retirement; waiting in the callback.");
  }
  // The one-shot timer is not rearmed on this path. Earlier callbacks no longer access the GPU.
  SetThreadpoolTimer(timer, nullptr, 0, 0);
  CloseThreadpoolTimer(timer);
  CallbackMayRunLong(callback);
  delete gpu;
  FreeLibraryWhenCallbackReturns(callback, module);
}

bool D3D12GPU::pollRetirement() {
  pollCompletedSubmissions();
  if (inflightSubmissions.empty()) {
    return true;
  }
  auto hr = retryCompletionSignal();
  auto now = GetTickCount64();
  if (retirementWarningTime != 0 && now >= retirementWarningTime) {
    if (FAILED(hr)) {
      LOGE("D3D12GPU::Retire: frame signal retry failed (HRESULT=0x%08X); retaining resources.",
           static_cast<unsigned>(hr));
      retirementWarningTime = now + FENCE_WAIT_TIMEOUT_MS;
    } else {
      LOGE("D3D12GPU::Retire: queue is still busy; retaining its resources.");
      retirementWarningTime = 0;
    }
  }
  return false;
}

void D3D12GPU::waitForRetirement() {
  while (!inflightSubmissions.empty() && !pollRetirement()) {
    Sleep(RETIREMENT_POLL_INTERVAL_MS);
  }
}

D3D12GPU::~D3D12GPU() {
  releaseAll();
  if (_frameFenceEvent != nullptr) {
    CloseHandle(_frameFenceEvent);
    _frameFenceEvent = nullptr;
  }
}

void D3D12GPU::initInfo() {
  _info.backend = Backend::D3D12;
  _info.version = "Direct3D 12";
  if (dxgiAdapter != nullptr) {
    DXGI_ADAPTER_DESC1 desc = {};
    dxgiAdapter->GetDesc1(&desc);
    std::wstring wRenderer(desc.Description);
    int sizeNeeded =
        WideCharToMultiByte(CP_UTF8, 0, wRenderer.data(), static_cast<int>(wRenderer.size()),
                            nullptr, 0, nullptr, nullptr);
    _info.renderer.resize(static_cast<size_t>(sizeNeeded));
    WideCharToMultiByte(CP_UTF8, 0, wRenderer.data(), static_cast<int>(wRenderer.size()),
                        _info.renderer.data(), sizeNeeded, nullptr, nullptr);
    if (desc.VendorId == 0x10DE) {
      _info.vendor = "NVIDIA";
    } else if (desc.VendorId == 0x1002) {
      _info.vendor = "AMD";
    } else if (desc.VendorId == 0x8086) {
      _info.vendor = "Intel";
    } else if (desc.VendorId == 0x1414) {
      _info.vendor = "Microsoft";
    } else {
      _info.vendor = "Unknown";
    }
  } else {
    _info.renderer = "Unknown D3D12 Device";
    _info.vendor = "Unknown";
  }
}

// True when the D3D12 device advertises DEPTH_STENCIL support for the given DXGI format. Mirrors
// VulkanCaps::checkFormat's VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT probe: caps are only
// advertised for formats the runtime actually accepts as a depth-stencil attachment.
static bool IsDepthStencilFormatRenderable(ID3D12Device* device, DXGI_FORMAT format) {
  D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
  support.Format = format;
  if (FAILED(
          device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)))) {
    return false;
  }
  return (support.Support1 & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL) != 0;
}

void D3D12GPU::initFeatures() {
  _features.semaphore = true;
  _features.clampToBorder = true;
  // D3D12 has no glTextureBarrier() equivalent: a resource cannot be in RENDER_TARGET and
  // PIXEL_SHADER_RESOURCE state simultaneously, so the renderer cannot bind the current RTV
  // as an SRV inside the same render pass. Mirror VulkanCaps and disable this feature so
  // OpsCompositor::makeDstTextureInfo falls back to the copy-to-temp-texture path whenever an
  // advanced blend mode (Lighten / Darken / etc.) needs to read the destination.
  _features.textureBarrier = false;

  // Advertise stencil attachment support only when the device actually accepts a packed
  // depth-stencil format as a depth-stencil attachment. Prefer D24_UNORM_S8_UINT (Feature
  // Level 11.0 guarantees it) and fall back to D32_FLOAT_S8X24_UINT for the rare adapter
  // that reports the D24 variant as unsupported. Mirrors VulkanCaps::initFormatTable so the
  // stencil-and-cover path never activates on a device that would silently drop the DSV.
  _features.stencilAttachmentSupported =
      IsDepthStencilFormatRenderable(d3d12Device.Get(),
                                     static_cast<DXGI_FORMAT>(DXGI_FORMAT_D24_UNORM_S8_UINT)) ||
      IsDepthStencilFormatRenderable(d3d12Device.Get(),
                                     static_cast<DXGI_FORMAT>(DXGI_FORMAT_D32_FLOAT_S8X24_UINT));
}

void D3D12GPU::initLimits() {
  D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
  if (SUCCEEDED(d3d12Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options,
                                                 sizeof(options)))) {
    // Tier 1 hardware caps samplers at 16 per stage. Higher tiers are limited by the
    // root-signature DWORD budget instead: 64 total - 2 root CBVs * 2 DWORD (vertex/fragment
    // UBOs) leaves 60 DWORD, and each sampler consumes 2 DWORD (SRV + Sampler descriptor
    // tables in D3D12RenderPipeline::createRootSignature), yielding 30.
    switch (options.ResourceBindingTier) {
      case D3D12_RESOURCE_BINDING_TIER_1:
        _limits.maxSamplersPerShaderStage = 16;
        break;
      case D3D12_RESOURCE_BINDING_TIER_2:
      case D3D12_RESOURCE_BINDING_TIER_3:
      default:
        _limits.maxSamplersPerShaderStage = 30;
        break;
    }
  } else {
    _limits.maxSamplersPerShaderStage = 16;
  }
  _limits.maxTextureDimension2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
  _limits.maxUniformBufferBindingSize = D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16;
  _limits.minUniformBufferOffsetAlignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
}

CommandQueue* D3D12GPU::queue() const {
  return commandQueue.get();
}

bool D3D12GPU::isFormatRenderable(PixelFormat format) const {
  auto dxgiFormat = PixelFormatToDXGIFormat(format);
  if (dxgiFormat == DXGI_FORMAT_UNKNOWN) {
    return false;
  }
  D3D12_FEATURE_DATA_FORMAT_SUPPORT formatSupport = {};
  formatSupport.Format = static_cast<DXGI_FORMAT>(dxgiFormat);
  if (FAILED(d3d12Device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &formatSupport,
                                              sizeof(formatSupport)))) {
    return false;
  }
  // Vulkan/Metal back-ends report any colour or depth-stencil attachment format as renderable.
  // Match that language so callers using a backend-agnostic gate (e.g. createTexture's
  // RENDER_ATTACHMENT pre-check) work uniformly when the format happens to be depth-stencil.
  constexpr UINT attachmentMask =
      D3D12_FORMAT_SUPPORT1_RENDER_TARGET | D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL;
  return (formatSupport.Support1 & attachmentMask) != 0;
}

std::shared_ptr<GPUBuffer> D3D12GPU::createBuffer(size_t size, uint32_t usage) {
  if (size == 0) {
    return nullptr;
  }
  return D3D12Buffer::Make(this, size, usage);
}

std::shared_ptr<Texture> D3D12GPU::createTexture(const TextureDescriptor& descriptor) {
  if (descriptor.width <= 0 || descriptor.height <= 0) {
    LOGE("D3D12GPU::createTexture() invalid dimensions: %dx%d", descriptor.width,
         descriptor.height);
    return nullptr;
  }
  if (!isFormatRenderable(descriptor.format) &&
      (descriptor.usage & TextureUsage::RENDER_ATTACHMENT)) {
    LOGE("D3D12GPU::createTexture() format not renderable for render attachment");
    return nullptr;
  }
  auto texture = D3D12Texture::Make(this, descriptor);
  if (texture == nullptr) {
    LOGE("D3D12GPU::createTexture() D3D12Texture::Make failed for %dx%d format=%d",
         descriptor.width, descriptor.height, static_cast<int>(descriptor.format));
  }
  return texture;
}

std::shared_ptr<Sampler> D3D12GPU::createSampler(const SamplerDescriptor& descriptor) {
  auto key = MakeSamplerKey(descriptor);
  auto iter = samplerCache.find(key);
  if (iter != samplerCache.end()) {
    return iter->second;
  }
  auto sampler = D3D12Sampler::Make(this, descriptor);
  // Cache the result even when Make returned nullptr. The total number of distinct
  // SamplerDescriptor values is bounded by the AddressMode/FilterMode/MipmapMode enums
  // (currently 4 x 4 x 2 x 2 x 3 = 192), so the sampler heap (2048 slots) should never run
  // out, but memoising the failure protects the hot path: a repeated failing key would
  // otherwise retry CreateSampler + log the error on every draw call that needs a sampler.
  samplerCache[key] = sampler;
  return sampler;
}

ComPtr<ID3D12RootSignature> D3D12GPU::findRootSignature(const std::vector<uint8_t>& shapeKey) {
  auto iter = rootSignatureCache.find(shapeKey);
  if (iter == rootSignatureCache.end()) {
    return nullptr;
  }
  return iter->second;
}

void D3D12GPU::cacheRootSignature(std::vector<uint8_t> shapeKey,
                                  ComPtr<ID3D12RootSignature> rootSignature) {
  if (rootSignature == nullptr) {
    return;
  }
  rootSignatureCache.emplace(std::move(shapeKey), std::move(rootSignature));
}

uint32_t D3D12GPU::MakeSamplerKey(const SamplerDescriptor& descriptor) {
  uint32_t key = 0;
  key |= static_cast<uint32_t>(descriptor.addressModeX);
  key |= static_cast<uint32_t>(descriptor.addressModeY) << 3;
  key |= static_cast<uint32_t>(descriptor.minFilter) << 6;
  key |= static_cast<uint32_t>(descriptor.magFilter) << 8;
  key |= static_cast<uint32_t>(descriptor.mipmapMode) << 10;
  return key;
}

std::shared_ptr<ShaderModule> D3D12GPU::createShaderModule(
    const ShaderModuleDescriptor& descriptor) {
  DumpShaderModule(descriptor);
  ShaderCacheKey key = {};
  key.stage = static_cast<uint32_t>(descriptor.stage);
  key.format = static_cast<uint32_t>(descriptor.format);
  key.code = descriptor.code;
  key.binary.assign(descriptor.binaryData.begin(), descriptor.binaryData.end());
  key.uniformSlots = descriptor.uniformSlots;
  if (auto it = shaderModuleCache.find(key); it != shaderModuleCache.end()) {
    return it->second;
  }
  auto module = D3D12ShaderModule::Make(this, descriptor);
  if (module != nullptr) {
    shaderModuleCache.emplace(std::move(key), module);
  }
  return module;
}

std::shared_ptr<RenderPipeline> D3D12GPU::createRenderPipeline(
    const RenderPipelineDescriptor& descriptor) {
  if (!ValidateTextureBindings(descriptor.layout)) return nullptr;
  return D3D12RenderPipeline::Make(this, descriptor);
}

std::shared_ptr<CommandEncoder> D3D12GPU::createCommandEncoder() {
  if (contextLost) {
    return nullptr;
  }
  processUnreferencedResources();
  return D3D12CommandEncoder::Make(this);
}

D3D12MipmapGenerator* D3D12GPU::mipmapGenerator() {
  if (_mipmapGenerator == nullptr) {
    _mipmapGenerator = std::unique_ptr<D3D12MipmapGenerator>(new D3D12MipmapGenerator(this));
    if (!_mipmapGenerator->isReady()) {
      _mipmapGenerator = nullptr;
    }
  }
  return _mipmapGenerator.get();
}

int D3D12GPU::getSampleCount(int requestedCount, PixelFormat pixelFormat) const {
  if (requestedCount <= 1) {
    return 1;
  }
  auto dxgiFormat = PixelFormatToDXGIFormat(pixelFormat);
  if (dxgiFormat == DXGI_FORMAT_UNKNOWN) {
    return 1;
  }
  for (int sampleCount = requestedCount; sampleCount <= D3D12_MAX_MULTISAMPLE_SAMPLE_COUNT;
       sampleCount++) {
    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS qualityLevels = {};
    qualityLevels.Format = static_cast<DXGI_FORMAT>(dxgiFormat);
    qualityLevels.SampleCount = static_cast<UINT>(sampleCount);
    if (SUCCEEDED(d3d12Device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,
                                                   &qualityLevels, sizeof(qualityLevels))) &&
        qualityLevels.NumQualityLevels > 0) {
      return sampleCount;
    }
  }
  return 1;
}

std::vector<std::shared_ptr<Texture>> D3D12GPU::importHardwareTextures(
    HardwareBufferRef hardwareBuffer, uint32_t usage) {
  auto texture = D3D12HardwareTexture::MakeFrom(this, hardwareBuffer, usage);
  if (texture == nullptr) {
    return {};
  }
  return {std::move(texture)};
}

std::shared_ptr<Texture> D3D12GPU::importBackendTexture(const BackendTexture& backendTexture,
                                                        uint32_t usage, bool adopted) {
  if (backendTexture.backend() != Backend::D3D12) {
    return nullptr;
  }
  D3D12TextureInfo d3d12Info = {};
  if (!backendTexture.getD3D12TextureInfo(&d3d12Info) || d3d12Info.resource == nullptr) {
    return nullptr;
  }
  auto d3d12Resource =
      const_cast<ID3D12Resource*>(static_cast<const ID3D12Resource*>(d3d12Info.resource));
  ComPtr<ID3D12Resource> resource = nullptr;
  d3d12Resource->QueryInterface(IID_PPV_ARGS(&resource));
  if (resource == nullptr) {
    return nullptr;
  }
  // QueryInterface added a new reference; if the caller handed off ownership, drop the
  // original reference so the runtime destroys the resource once tgfx releases its ComPtr.
  if (adopted) {
    d3d12Resource->Release();
  }
  return D3D12Texture::MakeFrom(this, std::move(resource), d3d12Info.format, backendTexture.width(),
                                backendTexture.height(), usage);
}

std::shared_ptr<Texture> D3D12GPU::importBackendRenderTarget(
    const BackendRenderTarget& backendRenderTarget) {
  if (backendRenderTarget.backend() != Backend::D3D12) {
    return nullptr;
  }
  D3D12TextureInfo d3d12Info = {};
  if (!backendRenderTarget.getD3D12TextureInfo(&d3d12Info) || d3d12Info.resource == nullptr) {
    return nullptr;
  }
  auto format = backendRenderTarget.format();
  if (!isFormatRenderable(format)) {
    return nullptr;
  }
  auto d3d12Resource =
      const_cast<ID3D12Resource*>(static_cast<const ID3D12Resource*>(d3d12Info.resource));
  ComPtr<ID3D12Resource> resource = nullptr;
  d3d12Resource->QueryInterface(IID_PPV_ARGS(&resource));
  if (resource == nullptr) {
    return nullptr;
  }
  return D3D12Texture::MakeFrom(this, std::move(resource), d3d12Info.format,
                                backendRenderTarget.width(), backendRenderTarget.height(),
                                TextureUsage::RENDER_ATTACHMENT);
}

std::shared_ptr<Semaphore> D3D12GPU::importBackendSemaphore(const BackendSemaphore& semaphore) {
  if (semaphore.backend() != Backend::D3D12) {
    return nullptr;
  }
  D3D12SyncInfo info = {};
  if (!semaphore.getD3D12Sync(&info) || info.fence == nullptr) {
    return nullptr;
  }
  auto rawFence = const_cast<ID3D12Fence*>(static_cast<const ID3D12Fence*>(info.fence));
  ComPtr<ID3D12Fence> fence = nullptr;
  rawFence->QueryInterface(IID_PPV_ARGS(&fence));
  if (fence == nullptr) {
    return nullptr;
  }
  return D3D12Semaphore::MakeFrom(this, std::move(fence), info.value);
}

BackendSemaphore D3D12GPU::stealBackendSemaphore(std::shared_ptr<Semaphore> semaphore) {
  if (semaphore == nullptr || semaphore.use_count() > 2) {
    return {};
  }
  // The submission keeps the semaphore alive until the GPU executes the signal, which accounts for
  // the extra reference in the use_count check. Ownership of the fence is transferred to the
  // caller, so it stays valid until the caller releases it after waiting. Imported semaphores are
  // not owned by tgfx and cannot be transferred.
  auto d3d12Semaphore = static_cast<D3D12Semaphore*>(semaphore.get());
  if (!d3d12Semaphore->isOwned()) {
    return {};
  }
  auto backendSemaphore = semaphore->getBackendSemaphore();
  d3d12Semaphore->detachFence();
  return backendSemaphore;
}

void D3D12GPU::ResourceDeleter::operator()(D3D12Resource* resource) const {
  if (auto returnQueue = queue.lock()) {
    returnQueue->enqueue(resource);
  } else {
    delete resource;
  }
}

std::shared_ptr<D3D12Resource> D3D12GPU::addResource(D3D12Resource* resource) {
  DEBUG_ASSERT(resource != nullptr);
  // A queued encoder can hold other resources. Weak deleters let the queue destroy that encoder
  // even if its resources have not yet been returned.
  return std::shared_ptr<D3D12Resource>(resource, ResourceDeleter{returnQueue});
}

void D3D12GPU::processUnreferencedResources() {
  DEBUG_ASSERT(returnQueue != nullptr);
  while (auto resource = static_cast<D3D12Resource*>(returnQueue->dequeue())) {
    if (!retiring) {
      resource->onRelease(this);
    }
    delete resource;
  }
}

// Map a D3D12_AUTO_BREADCRUMB_OP enum value to a short readable string. Not exhaustive — only the
// ops the TGFX backend actually emits are listed; everything else falls through to "<other>".
static const char* AutoBreadcrumbOpName(D3D12_AUTO_BREADCRUMB_OP op) {
  switch (op) {
    case D3D12_AUTO_BREADCRUMB_OP_SETMARKER:
      return "SetMarker";
    case D3D12_AUTO_BREADCRUMB_OP_BEGINEVENT:
      return "BeginEvent";
    case D3D12_AUTO_BREADCRUMB_OP_ENDEVENT:
      return "EndEvent";
    case D3D12_AUTO_BREADCRUMB_OP_DRAWINSTANCED:
      return "DrawInstanced";
    case D3D12_AUTO_BREADCRUMB_OP_DRAWINDEXEDINSTANCED:
      return "DrawIndexedInstanced";
    case D3D12_AUTO_BREADCRUMB_OP_EXECUTEINDIRECT:
      return "ExecuteIndirect";
    case D3D12_AUTO_BREADCRUMB_OP_DISPATCH:
      return "Dispatch";
    case D3D12_AUTO_BREADCRUMB_OP_COPYBUFFERREGION:
      return "CopyBufferRegion";
    case D3D12_AUTO_BREADCRUMB_OP_COPYTEXTUREREGION:
      return "CopyTextureRegion";
    case D3D12_AUTO_BREADCRUMB_OP_COPYRESOURCE:
      return "CopyResource";
    case D3D12_AUTO_BREADCRUMB_OP_RESOLVESUBRESOURCE:
      return "ResolveSubresource";
    case D3D12_AUTO_BREADCRUMB_OP_CLEARRENDERTARGETVIEW:
      return "ClearRenderTargetView";
    case D3D12_AUTO_BREADCRUMB_OP_CLEARDEPTHSTENCILVIEW:
      return "ClearDepthStencilView";
    case D3D12_AUTO_BREADCRUMB_OP_CLEARUNORDEREDACCESSVIEW:
      return "ClearUAV";
    case D3D12_AUTO_BREADCRUMB_OP_RESOURCEBARRIER:
      return "ResourceBarrier";
    case D3D12_AUTO_BREADCRUMB_OP_PRESENT:
      return "Present";
    default:
      return "<other>";
  }
}

void D3D12GPU::markContextLost(const char* tag) {
  if (contextLost) {
    return;
  }
  contextLost = true;
  // Once the GPU is gone every fence value associated with previously-committed inflight ring
  // ranges will stay unsignalled forever, so retire() can never reclaim them and the per-ring
  // outstandingSlots / outstandingBytes counters would saturate. Reset the bookkeeping in
  // place — the underlying ID3D12DescriptorHeap / UPLOAD ID3D12Resource stay allocated so any
  // diagnostics path that keeps the GPU instance around (DRED dump etc.) can still query the
  // device — just stop the rings from rejecting future allocations forever.
  _srvRing.resetForContextLost();
  _uploadHeap.resetForContextLost();
  // The caches hold objects the removed device created: a cached module or root signature would
  // never execute again, so drop them here the way releaseAll does at teardown.
  samplerCache.clear();
  shaderModuleCache.clear();
  rootSignatureCache.clear();
  dumpDeviceRemovedExtendedData(tag);
}

void D3D12GPU::dumpDeviceRemovedExtendedData(const char* tag) {
  if (d3d12Device == nullptr) {
    return;
  }
  auto reason = d3d12Device->GetDeviceRemovedReason();
  if (SUCCEEDED(reason)) {
    return;
  }
  // Some drivers populate DRED breadcrumb buffers asynchronously after the device transitions to
  // a removed state. Sleep briefly so the breadcrumb / page-fault output is fully formed before we
  // query it. This 50ms is an empirical value recommended by D3D12 samples; GetAutoBreadcrumbsOutput
  // has no readiness signal (an empty pHeadAutoBreadcrumbNode is a legal outcome when DRED was
  // not enabled or when no command list executed before the fault), so polling would degenerate
  // into "always time out". Diagnostic-only path invoked at most once per GPU (guarded by
  // markContextLost's first-call check); the fixed 50ms cost occurs after the device is already
  // removed, when no productive work is competing for this lock.
  Sleep(50);
  LOGE("[DRED %s] device removed, reason=0x%08X", tag, static_cast<unsigned>(reason));

  ComPtr<ID3D12DeviceRemovedExtendedData> dred = nullptr;
  if (FAILED(d3d12Device.As(&dred))) {
    LOGE("[DRED %s] DRED interface unavailable on this device.", tag);
    return;
  }

  D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT breadcrumbsOutput = {};
  if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&breadcrumbsOutput))) {
    auto* node = breadcrumbsOutput.pHeadAutoBreadcrumbNode;
    if (node == nullptr) {
      LOGE(
          "[DRED %s] auto-breadcrumb list is empty — either no command list executed before "
          "the fault, or the driver did not record breadcrumbs (verify "
          "SetAutoBreadcrumbsEnablement(FORCED_ON) was called before D3D12CreateDevice).",
          tag);
    }
    int nodeIndex = 0;
    while (node != nullptr) {
      const char* listName =
          node->pCommandListDebugNameA ? node->pCommandListDebugNameA : "<unnamed>";
      const char* queueName =
          node->pCommandQueueDebugNameA ? node->pCommandQueueDebugNameA : "<unnamed>";
      auto last = node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0u;
      auto count = node->BreadcrumbCount;
      LOGE("[DRED %s] node %d: list='%s' queue='%s' completed=%u/%u", tag, nodeIndex, listName,
           queueName, last, count);
      // Print a small window around the last completed op so we can see the failing call.
      uint32_t windowStart = last >= 4 ? last - 4 : 0;
      uint32_t windowEnd = (last + 8 < count) ? (last + 8) : count;
      for (uint32_t i = windowStart; i < windowEnd; i++) {
        const char* marker = (i == last) ? "  >>>" : "     ";
        LOGE("[DRED %s] %s op[%u] = %s", tag, marker, i,
             AutoBreadcrumbOpName(node->pCommandHistory[i]));
      }
      node = node->pNext;
      nodeIndex++;
    }
  } else {
    LOGE("[DRED %s] GetAutoBreadcrumbsOutput failed.", tag);
  }

  D3D12_DRED_PAGE_FAULT_OUTPUT pageFaultOutput = {};
  if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&pageFaultOutput))) {
    if (pageFaultOutput.PageFaultVA != 0) {
      LOGE("[DRED %s] page fault VA = 0x%llx", tag,
           static_cast<unsigned long long>(pageFaultOutput.PageFaultVA));
      auto* existing = pageFaultOutput.pHeadExistingAllocationNode;
      while (existing != nullptr) {
        LOGE("[DRED %s] existing alloc near fault: '%s' type=%d", tag,
             existing->ObjectNameA ? existing->ObjectNameA : "<unnamed>",
             static_cast<int>(existing->AllocationType));
        existing = existing->pNext;
      }
      auto* recent = pageFaultOutput.pHeadRecentFreedAllocationNode;
      while (recent != nullptr) {
        LOGE("[DRED %s] recently freed: '%s' type=%d", tag,
             recent->ObjectNameA ? recent->ObjectNameA : "<unnamed>",
             static_cast<int>(recent->AllocationType));
        recent = recent->pNext;
      }
    }
  }
}

void D3D12GPU::releaseAll() {
  waitForRetirement();
  commandQueue.reset();
  samplerCache.clear();
  shaderModuleCache.clear();
  rootSignatureCache.clear();
  _commandListPool.clear();
  _uploadHeap.clear();
  _mipmapGenerator = nullptr;
  processUnreferencedResources();
  returnQueue.reset();
}

void D3D12GPU::ReclaimAbandonedSession(D3D12FrameSession session) {
  // Roll back CPU-side state changes so future barriers agree with what actually ran on the GPU.
  // The session still owns each texture while its original state is restored.
  for (auto& [texture, originalState] : session.initialTextureStates) {
    if (texture != nullptr) {
      texture->setCurrentState(originalState);
    }
  }
}

CommandQueue::SubmitResult D3D12GPU::executeSubmission(SubmitRequest request) {
  using SubmitResult = CommandQueue::SubmitResult;
  // Stop accepting new work on context loss without abandoning previously queued work.
  if (contextLost) {
    ReclaimAbandonedSession(std::move(request.session));
    request.uploads.clear();
    return SubmitResult::Failed;
  }
  bool externalSignalFailed = false;

  // Step 1: Non-blocking reclaim of any submissions whose fence values have already signalled.
  pollCompletedSubmissions();
  if (contextLost) {
    ReclaimAbandonedSession(std::move(request.session));
    return SubmitResult::Failed;
  }

  // Stop submitting if the queue does not make progress, but keep tracking the work it accepted.
  if (inflightSubmissions.size() >= MAX_FRAMES_IN_FLIGHT) {
    if (!waitForFrameFence(inflightSubmissions.front().fenceValue)) {
      markContextLost("executeSubmission backpressure");
    }
    pollCompletedSubmissions();
    if (contextLost) {
      ReclaimAbandonedSession(std::move(request.session));
      return SubmitResult::Failed;
    }
  }

  auto cmdQueue = commandQueue->d3d12CommandQueue();
  if (cmdQueue == nullptr) {
    LOGE("D3D12GPU::executeSubmission: command queue is null, abandoning session.");
    ReclaimAbandonedSession(std::move(request.session));
    return SubmitResult::Failed;
  }

  // Step 4: Execute auxiliary command lists (e.g. texture upload lists recorded by the queue
  // outside the main render command list) followed by the main render command list. Order
  // matters: uploads must complete before the render list can sample the destination textures.
  std::vector<ID3D12CommandList*> lists;
  lists.reserve(request.session.auxCommandLists.size() + 1);
  for (auto& aux : request.session.auxCommandLists) {
    if (aux != nullptr) {
      lists.push_back(aux.Get());
    }
  }
  if (request.session.commandList != nullptr) {
    lists.push_back(request.session.commandList.Get());
  }

  // Step 4a: Acquire every IDXGIKeyedMutex the session touched. Self-contention with an earlier
  // inflight submission is resolved inside the helper via a fence wait rather than by blocking on
  // AcquireSync. Successfully acquired mutexes are bound in Step 6 to the fence about to be
  // signalled, so reclaimSubmission() can release them once the GPU is done.
  if (!acquireSessionMutexes(request.session)) {
    markContextLost("executeSubmission keyed mutex acquire");
    ReclaimAbandonedSession(std::move(request.session));
    return SubmitResult::Failed;
  }

  for (size_t index = 0; index < request.waitSemaphores.size(); ++index) {
    const auto& wait = request.waitSemaphores[index];
    auto fence = wait->d3d12Fence();
    if (fence == nullptr) {
      continue;
    }
    auto hr = cmdQueue->Wait(fence, wait->signalValue());
    if (FAILED(hr)) {
      LOGE("D3D12GPU::executeSubmission: queue wait failed (HRESULT=0x%08X).",
           static_cast<unsigned>(hr));
      releasePartiallyAcquiredMutexes(request.session, request.session.keyedMutexes.size());
      ReclaimAbandonedSession(std::move(request.session));
      if (index > 0) {
        // Earlier waits are already queued, even though none of the command lists will run.
        SubmitRequest acceptedWaits = {};
        acceptedWaits.frameTime = request.frameTime;
        for (size_t accepted = 0; accepted < index; ++accepted) {
          acceptedWaits.session.retainedResources.push_back(
              std::move(request.waitSemaphores[accepted]));
        }
        trackSubmission(acceptedWaits, false);
      }
      markContextLost("executeSubmission Wait");
      return SubmitResult::Failed;
    }
  }
  for (auto& wait : request.waitSemaphores) {
    request.session.retainedResources.push_back(std::move(wait));
  }
  if (!lists.empty()) {
    cmdQueue->ExecuteCommandLists(static_cast<UINT>(lists.size()), lists.data());
  }
#ifdef TGFX_D3D12_DEBUG_LAYER
  drainDebugMessages("executeSubmission");
#endif

  // Step 5: Optional signals of external semaphores. Each semaphore exposes a fixed fence value
  // assigned at creation time — we just signal that value on this queue. commitSignalValue() must
  // only run after the Signal command has been successfully enqueued on the GPU timeline;
  // otherwise a Signal failure (e.g. device removed) would leave the semaphore's public
  // signalValue advanced to a target the GPU never reaches, permanently deadlocking any caller
  // that Waits on it. Matches VulkanGPU::submit() which also commits after submit success.
  for (auto& signalSemaphore : request.signalSemaphores) {
    auto fence = signalSemaphore->d3d12Fence();
    if (fence == nullptr) {
      externalSignalFailed = true;
    } else {
      auto target = signalSemaphore->nextSignalValue();
      auto signalHr = signalExternalSemaphore(fence, target);
      if (FAILED(signalHr)) {
        // ExecuteCommandLists has already handed the command list to the GPU, so we cannot
        // reclaim the session synchronously. Skip commitSignalValue() so downstream waiters
        // never target a value the GPU may never reach, and fall through to the frame-fence
        // Signal path which parks the session on the inflight queue.
        LOGE("D3D12GPU::executeSubmission: Signal on external semaphore failed (HRESULT=0x%08X).",
             static_cast<unsigned>(signalHr));
        externalSignalFailed = true;
      } else {
        signalSemaphore->commitSignalValue();
      }
    }
    // Keep each semaphore alive until the GPU has consumed its Signal command. Without this
    // retention the application could drop its last reference and the underlying ID3D12Fence
    // would be released before the GPU is done with it.
    request.session.retainedResources.push_back(std::move(signalSemaphore));
  }
  return trackSubmission(request, externalSignalFailed);
}

CommandQueue::SubmitResult D3D12GPU::trackSubmission(SubmitRequest& request,
                                                     bool externalSignalFailed) {
  using SubmitResult = CommandQueue::SubmitResult;
  ++_lastSignalledFenceValue;
  // Tag every CBV/SRV/UAV descriptor-ring slot allocated during this submission with the
  // about-to-be-signalled fence value. Once that fence value completes, the slots become
  // reclaimable in retire(); see pollCompletedSubmissions(). The Sampler heap is append-only
  // (slots persist for the GPU's lifetime) and does not need fence tracking. The upload ring's
  // sub-allocations are tracked the same way so the staging bytes outlive their CopyTextureRegion
  // commands.
  _srvRing.commit(_lastSignalledFenceValue);
  _uploadHeap.commit(_lastSignalledFenceValue);
  auto signalHr = signalFrameFence();
  bool canDeliver = SUCCEEDED(signalHr) && SUCCEEDED(d3d12Device->GetDeviceRemovedReason());
  for (auto* buffer : request.session.readbacks) {
    buffer->setReadbackFence(canDeliver ? _frameFence.Get() : nullptr, _lastSignalledFenceValue);
  }

  // The command lists may still be running even if the internal fence could not be armed.
  for (auto* mutex : request.session.keyedMutexes) {
    if (mutex != nullptr) {
      mutexAcquireFenceValues[mutex] = _lastSignalledFenceValue;
    }
  }

  InflightSubmission inflight = {};
  inflight.fenceValue = _lastSignalledFenceValue;
  // Capture the submission timestamp so pollCompletedSubmissions() can later publish it as the
  // "GPU completed up to this point" marker that ResourceCache uses to gate scratch reuse.
  inflight.frameTime = request.frameTime;
  inflight.session = std::move(request.session);
  inflight.uploads = std::move(request.uploads);
  inflightSubmissions.push_back(std::move(inflight));
  if (!canDeliver) {
    LOGE("D3D12GPU::executeSubmission: frame fence failed or device removed (HRESULT=0x%08X).",
         static_cast<unsigned>(signalHr));
    completionSignalMissing = FAILED(signalHr);
    markContextLost("executeSubmission Signal");
    return SubmitResult::SubmittedWithoutOutputs;
  }
  return externalSignalFailed ? SubmitResult::SubmittedWithoutSignal : SubmitResult::Submitted;
}

void D3D12GPU::waitAllInflightSubmissions() {
  if (_frameFence == nullptr) {
    return;
  }
  if (FAILED(d3d12Device->GetDeviceRemovedReason())) {
    pollCompletedSubmissions();
    return;
  }
  auto hr = retryCompletionSignal();
  if (FAILED(hr)) {
    LOGE("D3D12GPU::waitAllInflightSubmissions: frame signal retry failed (HRESULT=0x%08X).",
         static_cast<unsigned>(hr));
  } else if (!inflightSubmissions.empty() &&
             !waitForFrameFence(inflightSubmissions.back().fenceValue)) {
    markContextLost("waitAllInflightSubmissions");
  }
  pollCompletedSubmissions();
}

HRESULT D3D12GPU::signalExternalSemaphore(ID3D12Fence* fence, uint64_t value) {
#ifdef TGFX_D3D12_TEST_HOOKS
  if (std::exchange(failNextExternalSemaphoreSignal, false)) {
    return E_FAIL;
  }
#endif
  return commandQueue->d3d12CommandQueue()->Signal(fence, value);
}

HRESULT D3D12GPU::signalFrameFence() {
#ifdef TGFX_D3D12_TEST_HOOKS
  if (std::exchange(failNextFrameFenceSignal, false)) {
    return E_FAIL;
  }
#endif
  auto cmdQueue = commandQueue->d3d12CommandQueue();
  return cmdQueue->Signal(_frameFence.Get(), _lastSignalledFenceValue);
}

HRESULT D3D12GPU::retryCompletionSignal() {
  if (!completionSignalMissing) {
    return S_OK;
  }
  auto hr = signalFrameFence();
  completionSignalMissing = FAILED(hr);
  return hr;
}

bool D3D12GPU::waitForFrameFence(uint64_t fenceValue) {
  auto completed = _frameFence->GetCompletedValue();
  if (completed == UINT64_MAX) {
    return false;
  }
  if (completed >= fenceValue) {
    return true;
  }
  auto hr = _frameFence->SetEventOnCompletion(fenceValue, _frameFenceEvent);
  if (FAILED(hr)) {
    LOGE("D3D12GPU::waitForFrameFence: SetEventOnCompletion failed (HRESULT=0x%08X).",
         static_cast<unsigned>(hr));
    return false;
  }
  auto waitResult = WaitForSingleObject(_frameFenceEvent, FENCE_WAIT_TIMEOUT_MS);
  completed = _frameFence->GetCompletedValue();
  if (waitResult != WAIT_OBJECT_0 || completed == UINT64_MAX || completed < fenceValue) {
    LOGE("D3D12GPU::waitForFrameFence: fence did not reach %llu (wait=%lu).",
         static_cast<unsigned long long>(fenceValue), static_cast<unsigned long>(waitResult));
    return false;
  }
  return true;
}

void D3D12GPU::pollCompletedSubmissions() {
  if (_frameFence == nullptr) {
    return;
  }
  auto completed = _frameFence->GetCompletedValue();
  if (completed == UINT64_MAX || FAILED(d3d12Device->GetDeviceRemovedReason())) {
    markContextLost("pollCompletedSubmissions");
    for (auto& submission : inflightSubmissions) {
      reclaimSubmission(submission);
    }
    inflightSubmissions.clear();
    _srvRing.resetForContextLost();
    _uploadHeap.resetForContextLost();
    processUnreferencedResources();
    return;
  }
  while (!inflightSubmissions.empty() && inflightSubmissions.front().fenceValue <= completed) {
    auto& front = inflightSubmissions.front();
    // Publish the just-completed submission's submit-time stamp so ResourceCache can decide
    // which scratch resources the GPU has finished reading. Without this update, the default
    // CommandQueue::completedFrameTime() returns the *current* frame time, telling the cache
    // every resource is reusable immediately — that lets a second flush() steal a vertex
    // buffer the first flush()'s GPU work is still reading (see RecordingTest race).
    auto ticks = front.frameTime.time_since_epoch().count();
    _lastFenceSignalTime.store(ticks, std::memory_order_release);
    reclaimSubmission(front);
    inflightSubmissions.pop_front();
  }
  // Free shader-visible CBV/SRV/UAV descriptor slots whose owning submissions have signalled.
  // Sampler slots persist for the GPU's lifetime so they need no per-fence retirement. The
  // upload ring sheds reclaimable byte ranges on the same schedule.
  _srvRing.retire(completed);
  _uploadHeap.retire(completed);
  // Releasing retained shared_ptrs may have moved D3D12Resource instances into the return queue;
  // free them now so the caller sees up-to-date memory accounting.
  processUnreferencedResources();
}

std::chrono::steady_clock::time_point D3D12GPU::lastFenceSignalTime() const {
  auto ticks = _lastFenceSignalTime.load(std::memory_order_acquire);
  return std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(ticks));
}

void D3D12GPU::reclaimSubmission(InflightSubmission& submission) {
  // The GPU has signalled the fence value associated with this submission, so every command
  // allocator/list pair it referenced is safe to reuse. Return them to the pool before tearing
  // down the rest of the session — once the FrameSession destructor runs, the ComPtrs are gone.
  if (submission.session.commandAllocator != nullptr && submission.session.commandList != nullptr) {
    D3D12CommandListPool::Entry entry = {};
    entry.allocator = std::move(submission.session.commandAllocator);
    entry.commandList = std::move(submission.session.commandList);
    _commandListPool.release(std::move(entry));
  }
  // Auxiliary command lists (e.g. transient upload lists recorded by D3D12CommandQueue::submit)
  // are paired one-to-one with their auxAllocators by index; recycle them together so the pool
  // sees consistent (allocator, list) pairs.
  size_t auxCount =
      std::min(submission.session.auxAllocators.size(), submission.session.auxCommandLists.size());
  for (size_t i = 0; i < auxCount; i++) {
    if (submission.session.auxAllocators[i] != nullptr &&
        submission.session.auxCommandLists[i] != nullptr) {
      D3D12CommandListPool::Entry entry = {};
      entry.allocator = std::move(submission.session.auxAllocators[i]);
      entry.commandList = std::move(submission.session.auxCommandLists[i]);
      _commandListPool.release(std::move(entry));
    }
  }
  // Release every keyed mutex acquired for this submission. ReleaseSync failures are only logged
  // — the resource is going away regardless. Tracking-entry erasure is independent of the
  // ReleaseSync result and gated purely on fence-value matching (see below).
  for (auto* mutex : submission.session.keyedMutexes) {
    if (mutex == nullptr) {
      continue;
    }
    auto hr = mutex->ReleaseSync(0);
    if (FAILED(hr)) {
      LOGE("D3D12GPU::reclaimSubmission: IDXGIKeyedMutex::ReleaseSync(0) failed (HRESULT=0x%08X).",
           static_cast<unsigned>(hr));
    }
    auto it = mutexAcquireFenceValues.find(mutex);
    if (it != mutexAcquireFenceValues.end() && it->second == submission.fenceValue) {
      // A later submission may have re-bound the mutex to a higher fence; leave that binding
      // intact so acquireSessionMutexes() still sees the correct predecessor.
      mutexAcquireFenceValues.erase(it);
    }
  }
  // The remaining ComPtr / shared_ptr destructors in FrameSession handle descriptor heaps,
  // retained resources, and staging UPLOAD buffers.
  submission.session = D3D12FrameSession{};
  submission.uploads.clear();
}

bool D3D12GPU::acquireSessionMutexes(D3D12FrameSession& session) {
  // Two contention modes:
  //   1. Self-contention (previous submission still holds the mutex): resolve by waiting on that
  //      submission's fence and driving pollCompletedSubmissions() so reclaimSubmission() does
  //      the ReleaseSync(0). Blocking AcquireSync directly would deadlock on the same thread.
  //   2. External contention (D3D11 producer / same-process misuse): treated as an unrecoverable
  //      context loss after the bounded AcquireSync timeout.
  size_t acquiredCount = 0;
  for (auto* mutex : session.keyedMutexes) {
    if (mutex == nullptr) {
      continue;
    }
    // Fence-wait phase: resolve self-contention before touching AcquireSync.
    auto it = mutexAcquireFenceValues.find(mutex);
    if (it != mutexAcquireFenceValues.end() && _frameFence != nullptr) {
      auto predecessorFence = it->second;
      if (_frameFence->GetCompletedValue() < predecessorFence) {
        auto hr = _frameFence->SetEventOnCompletion(predecessorFence, _frameFenceEvent);
        if (FAILED(hr)) {
          LOGE(
              "D3D12GPU::acquireSessionMutexes: SetEventOnCompletion(%llu) failed "
              "(HRESULT=0x%08X).",
              static_cast<unsigned long long>(predecessorFence), static_cast<unsigned>(hr));
          releasePartiallyAcquiredMutexes(session, acquiredCount);
          return false;
        }
        auto waitResult = WaitForSingleObject(_frameFenceEvent, FENCE_WAIT_TIMEOUT_MS);
        if (waitResult != WAIT_OBJECT_0) {
          LOGE(
              "D3D12GPU::acquireSessionMutexes: fence wait timed out (target=%llu), the previous "
              "submission holding this shared surface never signalled.",
              static_cast<unsigned long long>(predecessorFence));
          releasePartiallyAcquiredMutexes(session, acquiredCount);
          return false;
        }
      }
      pollCompletedSubmissions();
      if (contextLost) {
        releasePartiallyAcquiredMutexes(session, acquiredCount);
        return false;
      }
    }
    // Acquire phase: any remaining wait reflects an external holder.
    auto hr = mutex->AcquireSync(0, KEYED_MUTEX_ACQUIRE_TIMEOUT_MS);
    if (FAILED(hr) || hr == WAIT_TIMEOUT || hr == WAIT_ABANDONED) {
      LOGE(
          "D3D12GPU::acquireSessionMutexes: IDXGIKeyedMutex::AcquireSync(0, %ums) failed "
          "(HRESULT=0x%08X). Common causes: the D3D11 producer did not ReleaseSync(0) after its "
          "last update, or both D3D11 and D3D12 sides live in the same process (keyed mutexes "
          "were designed for cross-process synchronisation and same-process re-acquires often "
          "return DXGI_ERROR_INVALID_CALL / 0x887A0001 immediately instead of blocking).",
          KEYED_MUTEX_ACQUIRE_TIMEOUT_MS, static_cast<unsigned>(hr));
      releasePartiallyAcquiredMutexes(session, acquiredCount);
      return false;
    }
    ++acquiredCount;
  }
  return true;
}

void D3D12GPU::releasePartiallyAcquiredMutexes(const D3D12FrameSession& session,
                                               size_t acquiredCount) {
  size_t released = 0;
  for (auto* mutex : session.keyedMutexes) {
    if (released >= acquiredCount) {
      break;
    }
    if (mutex == nullptr) {
      continue;
    }
    mutex->ReleaseSync(0);
    ++released;
  }
}

}  // namespace tgfx
