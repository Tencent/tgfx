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

#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1

#include "VulkanGPU.h"
#include <algorithm>
#include <cstring>
#include <vector>
#include "gpu/ShaderDump.h"
#include "gpu/TextureBindingValidation.h"
#include "gpu/VertexLayoutValidation.h"
#if defined(__ANDROID__)
#include <dlfcn.h>
#endif
#if defined(__ANDROID__) || defined(_WIN32)
#include "gpu/vulkan/VulkanHardwareTexture.h"
#endif
#include "core/utils/Log.h"
#include "gpu/vulkan/VulkanBuffer.h"
#include "gpu/vulkan/VulkanCommandEncoder.h"
#include "gpu/vulkan/VulkanCommandQueue.h"
#include "gpu/vulkan/VulkanRenderPipeline.h"
#include "gpu/vulkan/VulkanResource.h"
#include "gpu/vulkan/VulkanSampler.h"
#include "gpu/vulkan/VulkanSemaphore.h"
#include "gpu/vulkan/VulkanShaderModule.h"
#include "gpu/vulkan/VulkanTexture.h"
#include "gpu/vulkan/VulkanUtil.h"
#include "vk_mem_alloc.h"

namespace tgfx {
namespace {
constexpr uint64_t COMPLETION_WAIT_TIMEOUT_NS = 100000000;

struct WaitForFence {
  bool operator()() const {
    while (!watcher->isStopping()) {
      VkFence native = lease->fence;
      auto status = vkWaitForFences(device, 1, &native, VK_TRUE, COMPLETION_WAIT_TIMEOUT_NS);
      if (status == VK_TIMEOUT) {
        continue;
      }
      if (status != VK_SUCCESS) {
        LOGE("VulkanGPU: waiting for the completion fence failed: %s", VkResultToString(status));
      }
      return true;
    }
    return false;
  }

  VkDevice device = VK_NULL_HANDLE;
  std::shared_ptr<VulkanGPU::FenceLease> lease = nullptr;
  const CompletionWatcher* watcher = nullptr;
};
}  // namespace

VulkanGPU::FenceLease::~FenceLease() {
  if (gpu != nullptr) {
    gpu->recycleFence(fence);
  }
}

#if defined(_WIN32) && !defined(__ANDROID__)
// Driver-side GPU-time timeout for the keyed-mutex acquire chained onto vkQueueSubmit. Unlike
// the D3D12 backend this does NOT block the CPU; it only bounds the GPU-side wait.
static constexpr uint32_t KEYED_MUTEX_ACQUIRE_TIMEOUT_MS = 5000;
#endif

static bool HasInstanceExtension(const std::vector<VkExtensionProperties>& available,
                                 const char* name) {
  for (auto& ext : available) {
    if (strcmp(ext.extensionName, name) == 0) {
      return true;
    }
  }
  return false;
}

#ifdef DEBUG
// Validation layer callback that routes Vulkan errors and warnings to the tgfx logging system.
// Registered only in Debug builds when VK_LAYER_KHRONOS_validation is available.
static VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessengerCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT* callbackData, void*) {
  if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
    LOGE("Vulkan Validation: %s", callbackData->pMessage);
  } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
    LOGE("Vulkan Warning: %s", callbackData->pMessage);
  }
  return VK_FALSE;
}
#endif

#if defined(__ANDROID__)
bool HardwareBufferAvailable() {
  // On Android, AHardwareBuffer is available on API 26+. Dynamically check by probing the symbol.
  static const bool available = (dlsym(RTLD_DEFAULT, "AHardwareBuffer_allocate") != nullptr);
  return available;
}
#elif defined(_WIN32)
bool HardwareBufferAvailable() {
  return true;
}
#else
bool HardwareBufferAvailable() {
  return false;
}
#endif

std::unique_ptr<VulkanGPU> VulkanGPU::Make() {
  auto gpu = std::unique_ptr<VulkanGPU>(new VulkanGPU());
  if (!gpu->initVulkan()) {
    return nullptr;
  }
  return gpu;
}

std::unique_ptr<VulkanGPU> VulkanGPU::MakeFrom(VkInstance instance, VkPhysicalDevice physicalDevice,
                                               VkDevice device, VkQueue queue,
                                               uint32_t queueFamilyIndex) {
  if (instance == VK_NULL_HANDLE || physicalDevice == VK_NULL_HANDLE || device == VK_NULL_HANDLE ||
      queue == VK_NULL_HANDLE) {
    LOGE("VulkanGPU::MakeFrom() received null handle.");
    return nullptr;
  }
  if (volkInitialize() != VK_SUCCESS) {
    LOGE("VulkanGPU::MakeFrom() volkInitialize failed.");
    return nullptr;
  }
  auto gpu = std::unique_ptr<VulkanGPU>(new VulkanGPU());
  gpu->vulkanInstance = instance;
  gpu->vulkanPhysicalDevice = physicalDevice;
  gpu->vulkanDevice = device;
  gpu->vulkanQueue = queue;
  gpu->queueFamilyIndex = queueFamilyIndex;
  gpu->adopted = true;
  volkLoadInstance(instance);
  volkLoadDevice(device);
  gpu->debugUtilsEnabled = (vkCreateDebugUtilsMessengerEXT != nullptr);
  gpu->installDebugMessenger();
  gpu->_extensions.detectFromDevice(physicalDevice);
  // Query the actual Vulkan API version supported by the host instance. VMA requires this to match
  // the instance version — using a higher version causes NULL dereferences on 1.0 entry points.
  uint32_t instanceVersion = VK_API_VERSION_1_0;
  if (vkEnumerateInstanceVersion != nullptr) {
    vkEnumerateInstanceVersion(&instanceVersion);
  }
  auto allocatorApiVersion = std::min(instanceVersion, static_cast<uint32_t>(VK_API_VERSION_1_1));
  if (!gpu->createAllocator(allocatorApiVersion)) {
    return nullptr;
  }
  VkPipelineCacheCreateInfo cacheInfo = {};
  cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
  vkCreatePipelineCache(device, &cacheInfo, nullptr, &gpu->vulkanPipelineCache);
  gpu->caps = std::make_unique<VulkanCaps>(physicalDevice, gpu->_extensions);
  gpu->commandQueue = std::make_unique<VulkanCommandQueue>(gpu.get());
  gpu->createPlaceholderResources();
  return gpu;
}

VulkanGPU::VulkanGPU() {
}

VulkanGPU::~VulkanGPU() {
  DEBUG_ASSERT(inflightSubmissions.empty());
  DEBUG_ASSERT(resources.empty());
}

bool VulkanGPU::initVulkan() {
  if (volkInitialize() != VK_SUCCESS) {
    LOGE("VulkanGPU::initVulkan() volkInitialize failed, no Vulkan loader available.");
    return false;
  }
  if (!createInstance()) {
    return false;
  }
  volkLoadInstance(vulkanInstance);
  installDebugMessenger();
  if (!pickPhysicalDevice()) {
    return false;
  }
  if (!createDevice()) {
    return false;
  }
  volkLoadDevice(vulkanDevice);
  if (!createAllocator(VK_API_VERSION_1_1)) {
    return false;
  }
  VkPipelineCacheCreateInfo cacheInfo = {};
  cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
  vkCreatePipelineCache(vulkanDevice, &cacheInfo, nullptr, &vulkanPipelineCache);
  caps = std::make_unique<VulkanCaps>(vulkanPhysicalDevice, _extensions);
  commandQueue = std::make_unique<VulkanCommandQueue>(this);
  createPlaceholderResources();
  return true;
}

void VulkanGPU::installDebugMessenger() {
#ifdef DEBUG
  if (!debugUtilsEnabled || vkCreateDebugUtilsMessengerEXT == nullptr) {
    return;
  }
  VkDebugUtilsMessengerCreateInfoEXT createInfo = {};
  createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
  createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
  createInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
  createInfo.pfnUserCallback = DebugMessengerCallback;
  vkCreateDebugUtilsMessengerEXT(vulkanInstance, &createInfo, nullptr, &debugMessenger);
#endif
}

bool VulkanGPU::createInstance() {
  VkApplicationInfo appInfo = {};
  appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  appInfo.pApplicationName = "TGFX";
  appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
  appInfo.pEngineName = "TGFX";
  appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
  // Vulkan 1.1 is required because the engine calls 1.1 core entry points
  // (e.g. vkGetPhysicalDeviceFeatures2). With a 1.0 instance these symbols are
  // not loaded by volk and would crash on first use.
  appInfo.apiVersion = VK_API_VERSION_1_1;

  std::vector<const char*> instanceExtensions;

  // Surface and utility extensions are optional — headless environments (e.g. SwiftShader CI)
  // may not provide them. Enumerate available extensions first, then enable if present.
  // VK_KHR_get_physical_device_properties2 is core in 1.1, so 1.1 ICDs may not advertise it
  // as an extension; request it only when listed.
  uint32_t availExtCount = 0;
  auto enumResult = vkEnumerateInstanceExtensionProperties(nullptr, &availExtCount, nullptr);
  if (enumResult != VK_SUCCESS && enumResult != VK_INCOMPLETE) {
    LOGE("VulkanGPU::createInstance() vkEnumerateInstanceExtensionProperties failed: %s",
         VkResultToString(enumResult));
    return false;
  }
  std::vector<VkExtensionProperties> availableExts(availExtCount);
  enumResult =
      vkEnumerateInstanceExtensionProperties(nullptr, &availExtCount, availableExts.data());
  if (enumResult != VK_SUCCESS && enumResult != VK_INCOMPLETE) {
    LOGE("VulkanGPU::createInstance() vkEnumerateInstanceExtensionProperties failed: %s",
         VkResultToString(enumResult));
    return false;
  }

  if (HasInstanceExtension(availableExts, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME)) {
    instanceExtensions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
  }
#if defined(__ANDROID__)
  if (HasInstanceExtension(availableExts, VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME)) {
    instanceExtensions.push_back(VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME);
  }
#endif

  if (HasInstanceExtension(availableExts, VK_KHR_SURFACE_EXTENSION_NAME)) {
    instanceExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef _WIN32
    if (HasInstanceExtension(availableExts, VK_KHR_WIN32_SURFACE_EXTENSION_NAME)) {
      instanceExtensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
    }
#elif defined(__ANDROID__)
    if (HasInstanceExtension(availableExts, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) {
      instanceExtensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
    }
#elif defined(__OHOS__)
    if (HasInstanceExtension(availableExts, VK_OHOS_SURFACE_EXTENSION_NAME)) {
      instanceExtensions.push_back(VK_OHOS_SURFACE_EXTENSION_NAME);
    }
#endif
  }

  // In Debug builds, enable VK_LAYER_KHRONOS_validation and VK_EXT_debug_utils if available.
  // This catches spec violations (e.g. missing barriers, layout mismatches) during development.
  std::vector<const char*> enabledLayers;

#ifdef DEBUG
  uint32_t layerCount = 0;
  vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
  std::vector<VkLayerProperties> availableLayers(layerCount);
  vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());
  for (auto& layer : availableLayers) {
    if (strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
      enabledLayers.push_back("VK_LAYER_KHRONOS_validation");
      break;
    }
  }

  if (HasInstanceExtension(availableExts, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
    instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    debugUtilsEnabled = true;
  }
#endif

  VkInstanceCreateInfo createInfo = {};
  createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  createInfo.pApplicationInfo = &appInfo;
  createInfo.enabledExtensionCount = static_cast<uint32_t>(instanceExtensions.size());
  createInfo.ppEnabledExtensionNames = instanceExtensions.data();
  createInfo.enabledLayerCount = static_cast<uint32_t>(enabledLayers.size());
  createInfo.ppEnabledLayerNames = enabledLayers.data();

  auto result = vkCreateInstance(&createInfo, nullptr, &vulkanInstance);
  if (result != VK_SUCCESS) {
    LOGE("VulkanGPU::createInstance() vkCreateInstance failed: %s", VkResultToString(result));
    return false;
  }
  return true;
}

bool VulkanGPU::pickPhysicalDevice() {
  uint32_t deviceCount = 0;
  vkEnumeratePhysicalDevices(vulkanInstance, &deviceCount, nullptr);
  if (deviceCount == 0) {
    LOGE("VulkanGPU::pickPhysicalDevice() no Vulkan-capable GPU found.");
    return false;
  }

  std::vector<VkPhysicalDevice> devices(deviceCount);
  vkEnumeratePhysicalDevices(vulkanInstance, &deviceCount, devices.data());

  // Prefer discrete GPU, then integrated, then any.
  VkPhysicalDevice discreteDevice = VK_NULL_HANDLE;
  VkPhysicalDevice integratedDevice = VK_NULL_HANDLE;
  for (auto& dev : devices) {
    VkPhysicalDeviceProperties props = {};
    vkGetPhysicalDeviceProperties(dev, &props);
    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
        discreteDevice == VK_NULL_HANDLE) {
      discreteDevice = dev;
    } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU &&
               integratedDevice == VK_NULL_HANDLE) {
      integratedDevice = dev;
    }
  }

  if (discreteDevice != VK_NULL_HANDLE) {
    vulkanPhysicalDevice = discreteDevice;
  } else if (integratedDevice != VK_NULL_HANDLE) {
    vulkanPhysicalDevice = integratedDevice;
  } else {
    vulkanPhysicalDevice = devices[0];
  }
  return true;
}

bool VulkanGPU::createDevice() {
  // Find a graphics queue family.
  uint32_t queueFamilyCount = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(vulkanPhysicalDevice, &queueFamilyCount, nullptr);
  std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
  vkGetPhysicalDeviceQueueFamilyProperties(vulkanPhysicalDevice, &queueFamilyCount,
                                           queueFamilies.data());

  bool found = false;
  for (uint32_t i = 0; i < queueFamilyCount; i++) {
    if (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
      queueFamilyIndex = i;
      found = true;
      break;
    }
  }
  if (!found) {
    LOGE("VulkanGPU::createDevice() no graphics queue family found.");
    return false;
  }

  float queuePriority = 1.0f;
  VkDeviceQueueCreateInfo queueCreateInfo = {};
  queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queueCreateInfo.queueFamilyIndex = queueFamilyIndex;
  queueCreateInfo.queueCount = 1;
  queueCreateInfo.pQueuePriorities = &queuePriority;

  _extensions.query(vulkanPhysicalDevice);
  auto deviceExtensions = _extensions.getEnabledNames();

  VulkanExtensions::FeatureChain featureChain = {};
  _extensions.buildFeatureChain(featureChain);

  VkDeviceCreateInfo deviceCreateInfo = {};
  deviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  deviceCreateInfo.pNext = &featureChain.features2;
  deviceCreateInfo.queueCreateInfoCount = 1;
  deviceCreateInfo.pQueueCreateInfos = &queueCreateInfo;
  deviceCreateInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
  deviceCreateInfo.ppEnabledExtensionNames = deviceExtensions.data();

  auto result = vkCreateDevice(vulkanPhysicalDevice, &deviceCreateInfo, nullptr, &vulkanDevice);
  if (result != VK_SUCCESS) {
    LOGE("VulkanGPU::createDevice() vkCreateDevice failed: %s", VkResultToString(result));
    return false;
  }

  vkGetDeviceQueue(vulkanDevice, queueFamilyIndex, 0, &vulkanQueue);
  return true;
}

bool VulkanGPU::createAllocator(uint32_t apiVersion) {
  VmaVulkanFunctions vulkanFunctions = {};
  vulkanFunctions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
  vulkanFunctions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

  VmaAllocatorCreateInfo allocatorInfo = {};
  allocatorInfo.physicalDevice = vulkanPhysicalDevice;
  allocatorInfo.device = vulkanDevice;
  allocatorInfo.instance = vulkanInstance;
  allocatorInfo.pVulkanFunctions = &vulkanFunctions;
  allocatorInfo.vulkanApiVersion = apiVersion;

  auto result = vmaCreateAllocator(&allocatorInfo, &vmaAllocator);
  if (result != VK_SUCCESS) {
    LOGE("VulkanGPU::createAllocator() vmaCreateAllocator failed: %s", VkResultToString(result));
    return false;
  }
  return true;
}

CommandQueue* VulkanGPU::queue() const {
  return commandQueue.get();
}

int VulkanGPU::getSampleCount(int requestedCount, PixelFormat pixelFormat) const {
  return caps->getSampleCount(requestedCount, pixelFormat);
}

std::shared_ptr<GPUBuffer> VulkanGPU::createBuffer(size_t size, uint32_t usage) {
  if (size == 0) {
    return nullptr;
  }
  return VulkanBuffer::Make(this, size, usage);
}

std::shared_ptr<Texture> VulkanGPU::createTexture(const TextureDescriptor& descriptor) {
  if (descriptor.width <= 0 || descriptor.height <= 0) {
    LOGE("VulkanGPU::createTexture() invalid dimensions: %dx%d", descriptor.width,
         descriptor.height);
    return nullptr;
  }
  if (!isFormatRenderable(descriptor.format) &&
      (descriptor.usage & TextureUsage::RENDER_ATTACHMENT)) {
    LOGE("VulkanGPU::createTexture() format not renderable for render attachment");
    return nullptr;
  }
  return VulkanTexture::Make(this, descriptor);
}

std::shared_ptr<Sampler> VulkanGPU::createSampler(const SamplerDescriptor& descriptor) {
  auto key = MakeSamplerKey(descriptor);
  auto iter = samplerCache.find(key);
  if (iter != samplerCache.end()) {
    return iter->second;
  }
  auto sampler = VulkanSampler::Make(this, descriptor);
  if (sampler != nullptr) {
    samplerCache[key] = sampler;
  }
  return sampler;
}

void VulkanGPU::createPlaceholderResources() {
  if (placeholderTexture != nullptr || placeholderSampler != nullptr) {
    return;
  }
  TextureDescriptor textureDescriptor(1, 1, PixelFormat::RGBA_8888);
  auto texture = std::static_pointer_cast<VulkanTexture>(createTexture(textureDescriptor));
  auto sampler =
      createSampler(SamplerDescriptor(AddressMode::ClampToEdge, AddressMode::ClampToEdge,
                                      FilterMode::Linear, FilterMode::Linear, MipmapMode::None));
  if (!texture || !sampler) {
    return;
  }
  // Submit transparent black before the caller can enqueue wait semaphores. Queue ordering
  // protects subsequent draws. Waiting here could deadlock a borrowed queue whose earlier work
  // depends on a signal the host will send after MakeFrom() returns.
  const uint8_t transparent[4] = {0, 0, 0, 0};
  commandQueue->writeTexture(texture, Rect::MakeWH(1, 1), transparent, sizeof(transparent));
  // A failed staging allocation leaves the new image undefined. Never publish it as GENERAL.
  if (commandQueue->layoutAfterUploads(*texture) != VK_IMAGE_LAYOUT_GENERAL) {
    return;
  }
  placeholderTexture = std::move(texture);
  placeholderSampler = std::move(sampler);
  commandQueue->submitPendingUploads();
}

std::pair<VkImageView, VkSampler> VulkanGPU::placeholderBindings() {
  if (placeholderTexture == nullptr || placeholderSampler == nullptr) {
    return {};
  }
  auto texture = std::static_pointer_cast<VulkanTexture>(placeholderTexture);
  auto sampler = std::static_pointer_cast<VulkanSampler>(placeholderSampler);
  return {texture->vulkanImageView(), sampler->vulkanSampler()};
}

std::shared_ptr<ShaderModule> VulkanGPU::createShaderModule(
    const ShaderModuleDescriptor& descriptor) {
  DumpShaderModule(descriptor);
  return VulkanShaderModule::Make(this, descriptor);
}

std::shared_ptr<ShaderModule> VulkanGPU::createShaderModuleFromWords(
    ShaderStage stage, const std::vector<uint32_t>& words,
    const std::map<std::string, unsigned>& uniformSlots) {
  return VulkanShaderModule::MakeFromWords(this, stage, words, uniformSlots);
}

std::shared_ptr<RenderPipeline> VulkanGPU::createRenderPipeline(
    const RenderPipelineDescriptor& descriptor) {
  if (!ValidateTextureBindings(descriptor.layout, *limits()) ||
      !ValidateVertexLayouts(descriptor.vertex, limits()->maxVertexAttributes)) {
    return nullptr;
  }
  return VulkanRenderPipeline::Make(this, descriptor);
}

std::shared_ptr<CommandEncoder> VulkanGPU::createCommandEncoder() {
  reclaimRetiredSwapchains();
  if (contextLost) {
    return nullptr;
  }
  processUnreferencedResources();
  return VulkanCommandEncoder::Make(this);
}

std::vector<std::shared_ptr<Texture>> VulkanGPU::importHardwareTextures(
    HardwareBufferRef hardwareBuffer, uint32_t usage) {
  // All eligibility gating (extension bits + HardwareBufferCheck + format/usage) lives inside
  // VulkanHardwareTexture::MakeFrom to keep a single authoritative import-eligibility path.
#if defined(__ANDROID__)
  auto texture = VulkanHardwareTexture::MakeFrom(this, hardwareBuffer, usage);
  if (texture == nullptr) {
    return {};
  }
  std::vector<std::shared_ptr<Texture>> textures;
  textures.push_back(std::move(texture));
  return textures;
#elif defined(_WIN32)
  auto texture = VulkanHardwareTexture::MakeFrom(this, hardwareBuffer, usage);
  if (texture == nullptr) {
    return {};
  }
  std::vector<std::shared_ptr<Texture>> textures;
  textures.push_back(std::move(texture));
  return textures;
#else
  (void)hardwareBuffer;
  (void)usage;
  return {};
#endif
}

std::shared_ptr<Texture> VulkanGPU::importBackendTexture(const BackendTexture& backendTexture,
                                                         uint32_t usage, bool adopted) {
  if (backendTexture.backend() != Backend::Vulkan) {
    return nullptr;
  }
  VulkanImageInfo vulkanInfo = {};
  if (!backendTexture.getVulkanImageInfo(&vulkanInfo) || vulkanInfo.image == 0) {
    return nullptr;
  }
  return VulkanTexture::MakeFrom(this, reinterpret_cast<VkImage>(vulkanInfo.image),
                                 static_cast<VkFormat>(vulkanInfo.format), backendTexture.width(),
                                 backendTexture.height(), usage, adopted,
                                 static_cast<VkImageLayout>(vulkanInfo.layout));
}

std::shared_ptr<Texture> VulkanGPU::importBackendRenderTarget(
    const BackendRenderTarget& backendRenderTarget) {
  VulkanImageInfo vulkanInfo = {};
  if (!backendRenderTarget.getVulkanImageInfo(&vulkanInfo)) {
    return nullptr;
  }
  auto format = backendRenderTarget.format();
  if (!isFormatRenderable(format)) {
    return nullptr;
  }
  return VulkanTexture::MakeFrom(
      this, reinterpret_cast<VkImage>(vulkanInfo.image), static_cast<VkFormat>(vulkanInfo.format),
      backendRenderTarget.width(), backendRenderTarget.height(), TextureUsage::RENDER_ATTACHMENT,
      false, static_cast<VkImageLayout>(vulkanInfo.layout));
}

std::shared_ptr<Semaphore> VulkanGPU::importBackendSemaphore(const BackendSemaphore& semaphore) {
  if (semaphore.backend() != Backend::Vulkan) {
    return nullptr;
  }
  VulkanSyncInfo vulkanInfo = {};
  if (!semaphore.getVulkanSync(&vulkanInfo) || vulkanInfo.semaphore == 0) {
    return nullptr;
  }
  return VulkanSemaphore::MakeFrom(this, reinterpret_cast<VkSemaphore>(vulkanInfo.semaphore),
                                   vulkanInfo.value);
}

BackendSemaphore VulkanGPU::stealBackendSemaphore(std::shared_ptr<Semaphore> semaphore) {
  if (semaphore == nullptr || semaphore.use_count() > 2) {
    return {};
  }
  // The submission keeps the semaphore alive until the GPU executes the signal, which accounts for
  // the extra reference in the use_count check. Ownership of the native semaphore is transferred to
  // the caller, so it stays valid until the caller destroys it after waiting. Imported semaphores
  // are not owned by tgfx and cannot be transferred.
  auto vulkanSemaphore = static_cast<VulkanSemaphore*>(semaphore.get());
  if (!vulkanSemaphore->isOwned()) {
    return {};
  }
  auto backendSemaphore = vulkanSemaphore->getBackendSemaphore();
  vulkanSemaphore->detach();
  return backendSemaphore;
}

uint32_t VulkanGPU::MakeSamplerKey(const SamplerDescriptor& descriptor) {
  uint32_t key = 0;
  key |= static_cast<uint32_t>(descriptor.addressModeX);       // bits 0-2
  key |= static_cast<uint32_t>(descriptor.addressModeY) << 3;  // bits 3-5
  key |= static_cast<uint32_t>(descriptor.minFilter) << 6;     // bits 6-7
  key |= static_cast<uint32_t>(descriptor.magFilter) << 8;     // bits 8-9
  key |= static_cast<uint32_t>(descriptor.mipmapMode) << 10;   // bits 10-11
  return key;
}

std::shared_ptr<VulkanResource> VulkanGPU::addResource(VulkanResource* resource) {
  DEBUG_ASSERT(resource != nullptr);
  resources.push_back(resource);
  resource->cachedPosition = --resources.end();
  return std::static_pointer_cast<VulkanResource>(returnQueue->makeShared(resource));
}

void VulkanGPU::processUnreferencedResources() {
  DEBUG_ASSERT(returnQueue != nullptr);
  while (auto resource = static_cast<VulkanResource*>(returnQueue->dequeue())) {
    resources.erase(resource->cachedPosition);
    resource->onRelease(this);
    delete resource;
  }
}

// Per-pool capacity for descriptor set allocation. Pools are chained on demand when exhausted
// (see VulkanCommandEncoder::allocateDescriptorSet), so this value controls granularity rather
// than a hard per-frame limit. Each draw allocates 3 sets (vertex UBO + fragment UBO + texture),
// so 2048 covers ~682 draws per pool before chaining.
static constexpr uint32_t POOL_MAX_DESCRIPTOR_SETS = 2048;
static constexpr uint32_t POOL_MAX_UNIFORM_BUFFERS = 2048;
static constexpr uint32_t POOL_MAX_COMBINED_SAMPLERS = 1024;

VkDescriptorPool VulkanGPU::acquireDescriptorPool() {
  if (!descriptorPoolCache.empty()) {
    auto pool = descriptorPoolCache.back();
    descriptorPoolCache.pop_back();
    return pool;
  }
  VkDescriptorPoolSize poolSizes[] = {
      {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, POOL_MAX_UNIFORM_BUFFERS},
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, POOL_MAX_COMBINED_SAMPLERS},
  };
  VkDescriptorPoolCreateInfo poolInfo = {};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.maxSets = POOL_MAX_DESCRIPTOR_SETS;
  poolInfo.poolSizeCount = 2;
  poolInfo.pPoolSizes = poolSizes;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  auto result = vkCreateDescriptorPool(vulkanDevice, &poolInfo, nullptr, &pool);
  if (result != VK_SUCCESS) {
    LOGE("VulkanGPU::acquireDescriptorPool() vkCreateDescriptorPool failed.");
    return VK_NULL_HANDLE;
  }
  return pool;
}

void VulkanGPU::releaseDescriptorPool(VkDescriptorPool pool) {
  if (pool == VK_NULL_HANDLE) {
    return;
  }
  vkResetDescriptorPool(vulkanDevice, pool, 0);
  descriptorPoolCache.push_back(pool);
}

std::chrono::steady_clock::time_point VulkanGPU::lastFenceSignalTime() const {
  auto ticks = _lastFenceSignalTime.load(std::memory_order_acquire);
  return std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(ticks));
}

VkFence VulkanGPU::acquireFence() {
  std::lock_guard<std::mutex> lock(fencePoolMutex);
  if (!fencePool.empty()) {
    auto fence = fencePool.back();
    fencePool.pop_back();
    auto result = vkResetFences(vulkanDevice, 1, &fence);
    if (result != VK_SUCCESS) {
      LOGE("VulkanGPU::acquireFence: vkResetFences failed: %s", VkResultToString(result));
      vkDestroyFence(vulkanDevice, fence, nullptr);
      return VK_NULL_HANDLE;
    }
    return fence;
  }
  VkFenceCreateInfo fenceInfo = {};
  fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  VkFence fence = VK_NULL_HANDLE;
  auto result = vkCreateFence(vulkanDevice, &fenceInfo, nullptr, &fence);
  if (result != VK_SUCCESS) {
    LOGE("VulkanGPU::acquireFence: vkCreateFence failed: %s", VkResultToString(result));
    return VK_NULL_HANDLE;
  }
  return fence;
}

void VulkanGPU::recycleFence(VkFence fence) {
  if (fence == VK_NULL_HANDLE) {
    return;
  }
  std::lock_guard<std::mutex> lock(fencePoolMutex);
  if (fencePool.size() >= 2 * (MAX_FRAMES_IN_FLIGHT + 1)) {
    vkDestroyFence(vulkanDevice, fence, nullptr);
    return;
  }
  fencePool.push_back(fence);
}

VulkanAcquireSync VulkanGPU::makeAcquireSync() {
  VulkanAcquireSync acquire;
  acquire.fence = acquireFence();
  if (acquire.fence == VK_NULL_HANDLE) {
    return {};
  }
  VkSemaphoreCreateInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  auto result = vkCreateSemaphore(vulkanDevice, &info, nullptr, &acquire.semaphore);
  if (result != VK_SUCCESS) {
    LOGE("VulkanGPU::makeAcquireSync: vkCreateSemaphore failed: %s", VkResultToString(result));
    recycleFence(acquire.fence);
    return {};
  }
  return acquire;
}

void VulkanGPU::releaseAcquireSync(VulkanAcquireSync acquire, bool acquired) {
  if (acquired) {
    // WSI acquisition is not a queue operation. Its fence is ordered after its semaphore signal.
    auto result = vkWaitForFences(vulkanDevice, 1, &acquire.fence, VK_TRUE, UINT64_MAX);
    if (result == VK_ERROR_DEVICE_LOST) {
      // A discarded proxy can be destroyed off the device thread. Publish loss here and
      // leave queue cleanup to the next locked context acquisition or device teardown.
      contextLost = true;
    } else if (result != VK_SUCCESS) {
      LOGE("VulkanGPU::releaseAcquireSync: vkWaitForFences failed: %s", VkResultToString(result));
      std::lock_guard<std::mutex> lock(acquireMutex);
      deferredAcquisitions.push_back(acquire);
      return;
    }
  }
  vkDestroySemaphore(vulkanDevice, acquire.semaphore, nullptr);
  recycleFence(acquire.fence);
}

void VulkanGPU::reclaimAbandonedSession(FrameSession session) {
  InflightSubmission abandoned = {};
  abandoned.session = std::move(session);
  reclaimSubmission(abandoned);
}

void VulkanGPU::reclaimSubmission(InflightSubmission& submission) {
  auto& s = submission.session;
  for (auto& upload : submission.uploads) {
    vmaDestroyBuffer(vmaAllocator, upload.stagingBuffer, upload.stagingAlloc);
  }
  for (auto acquire : submission.acquisitions) {
    auto status = vkGetFenceStatus(vulkanDevice, acquire.fence);
    if (status == VK_ERROR_DEVICE_LOST) {
      markContextLost();
    }
    if (status == VK_SUCCESS || status == VK_ERROR_DEVICE_LOST) {
      releaseAcquireSync(acquire, false);
    } else {
      std::lock_guard<std::mutex> lock(acquireMutex);
      deferredAcquisitions.push_back(acquire);
    }
  }
  // Command pool destruction implicitly frees all command buffers allocated from it.
  if (s.commandPool != VK_NULL_HANDLE) {
    vkDestroyCommandPool(vulkanDevice, s.commandPool, nullptr);
  }
  for (auto fb : s.deferredFramebuffers) {
    vkDestroyFramebuffer(vulkanDevice, fb, nullptr);
  }
  for (auto rp : s.deferredRenderPasses) {
    vkDestroyRenderPass(vulkanDevice, rp, nullptr);
  }
  // Descriptor pools are reset and recycled (not destroyed) to avoid allocation overhead.
  for (auto pool : s.descriptorPools) {
    if (pool != VK_NULL_HANDLE) {
      releaseDescriptorPool(pool);
    }
  }
  // Clearing retainedResources decrements refcounts. Resources reaching zero will enter the
  // ReturnQueue and be destroyed during the next processUnreferencedResources() call.
  s.retainedResources.clear();
  if (submission.fenceLease != nullptr) {
    submission.fenceLease.reset();
  } else {
    recycleFence(submission.fence);
  }
}

void VulkanGPU::abandonPresents(std::vector<SubmitRequest::PresentInfo>& presents) {
  for (auto& present : presents) {
    if (present.acquire.semaphore != VK_NULL_HANDLE) {
      releaseAcquireSync(present.acquire, true);
    }
    if (present.outOfDate != nullptr) {
      *present.outOfDate = true;
    }
  }
  presents.clear();
}

bool VulkanGPU::reclaimDeferredAcquisitions(bool wait) {
  std::lock_guard<std::mutex> lock(acquireMutex);
  for (auto it = deferredAcquisitions.begin(); it != deferredAcquisitions.end();) {
    auto result = wait ? vkWaitForFences(vulkanDevice, 1, &it->fence, VK_TRUE, UINT64_MAX)
                       : vkGetFenceStatus(vulkanDevice, it->fence);
    if (result == VK_ERROR_DEVICE_LOST) {
      markContextLost();
    }
    if (result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST) {
      releaseAcquireSync(*it, false);
      it = deferredAcquisitions.erase(it);
    } else {
      ++it;
    }
  }
  return deferredAcquisitions.empty();
}

void VulkanGPU::markContextLost() {
  contextLost = true;
  // Uploads still owned by the queue will never reach a submission fence.
  if (commandQueue) {
    commandQueue->cleanupPendingUploads();
  }
}

void VulkanGPU::pollCompletedSubmissions() {
  reclaimDeferredAcquisitions(false);
  while (!inflightSubmissions.empty()) {
    auto& oldest = inflightSubmissions.front();
    auto status = vkGetFenceStatus(vulkanDevice, oldest.fence);
    if (status == VK_SUCCESS) {
      auto ticks = oldest.frameTime.time_since_epoch().count();
      _lastFenceSignalTime.store(ticks, std::memory_order_release);
      reclaimSubmission(oldest);
      inflightSubmissions.pop_front();
      continue;
    }
    if (status == VK_NOT_READY) {
      // Fence not yet signaled — stop polling; remaining submissions are still in flight.
      break;
    }
    LOGE("VulkanGPU::pollCompletedSubmissions: vkGetFenceStatus failed: %s",
         VkResultToString(status));
    if (status == VK_ERROR_DEVICE_LOST) {
      markContextLost();
      while (!inflightSubmissions.empty()) {
        reclaimSubmission(inflightSubmissions.front());
        inflightSubmissions.pop_front();
      }
    }
    break;
  }
  processUnreferencedResources();
}

void VulkanGPU::waitAllInflightSubmissions() {
  while (!inflightSubmissions.empty()) {
    auto& submission = inflightSubmissions.front();
    auto result = vkWaitForFences(vulkanDevice, 1, &submission.fence, VK_TRUE, UINT64_MAX);
    if (result == VK_SUCCESS) {
      auto ticks = submission.frameTime.time_since_epoch().count();
      _lastFenceSignalTime.store(ticks, std::memory_order_release);
    } else {
      LOGE("VulkanGPU::waitAllInflightSubmissions: vkWaitForFences failed: %s",
           VkResultToString(result));
      if (result != VK_ERROR_DEVICE_LOST) {
        break;
      }
      markContextLost();
    }
    reclaimSubmission(submission);
    inflightSubmissions.pop_front();
  }
  reclaimDeferredAcquisitions(true);
  processUnreferencedResources();
}

void VulkanGPU::deferSwapchainRelease(
    VkSwapchainKHR swapchain, VkSurfaceKHR surface,
    std::vector<std::shared_ptr<VulkanSwapchainImageState>> images) {
  std::lock_guard<std::mutex> lock(retiredSwapchainMutex);
  retiredSwapchains.push_back({swapchain, surface, std::move(images)});
}

bool VulkanGPU::reclaimRetiredSwapchains() {
  std::vector<RetiredSwapchain> retired;
  {
    std::lock_guard<std::mutex> lock(retiredSwapchainMutex);
    retired.swap(retiredSwapchains);
  }
  if (retired.empty()) {
    return true;
  }
  if (!drainForSwapchainChange()) {
    std::lock_guard<std::mutex> lock(retiredSwapchainMutex);
    for (auto& swapchain : retired) {
      retiredSwapchains.push_back(std::move(swapchain));
    }
    return false;
  }
  for (auto& swapchain : retired) {
    for (auto& image : swapchain.images) {
      vkDestroySemaphore(vulkanDevice, image->presentSemaphore, nullptr);
      image->presentSemaphore = VK_NULL_HANDLE;
    }
    if (swapchain.swapchain != VK_NULL_HANDLE) {
      vkDestroySwapchainKHR(vulkanDevice, swapchain.swapchain, nullptr);
    }
    vkDestroySurfaceKHR(vulkanInstance, swapchain.surface, nullptr);
  }
  return true;
}

bool VulkanGPU::drainForSwapchainChange() {
  auto result = vkDeviceWaitIdle(vulkanDevice);
  if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
    LOGE("VulkanGPU::drainForSwapchainChange: vkDeviceWaitIdle failed: %s",
         VkResultToString(result));
    return false;
  }
  if (result == VK_ERROR_DEVICE_LOST) {
    markContextLost();
  }
  while (!inflightSubmissions.empty()) {
    auto& submission = inflightSubmissions.front();
    if (result == VK_SUCCESS) {
      _lastFenceSignalTime.store(submission.frameTime.time_since_epoch().count(),
                                 std::memory_order_release);
    }
    reclaimSubmission(submission);
    inflightSubmissions.pop_front();
  }
  processUnreferencedResources();
  return reclaimDeferredAcquisitions(true);
}

bool VulkanGPU::executeSubmission(SubmitRequest& request) {
  if (contextLost) {
    return false;
  }

  // Step 1: Non-blocking reclaim of any submissions whose fences have already signaled.
  pollCompletedSubmissions();

  // Step 2: Backpressure — if we've reached MAX_FRAMES_IN_FLIGHT, block until the oldest
  // submission completes. This bounds memory usage when CPU outpaces GPU.
  if (inflightSubmissions.size() >= MAX_FRAMES_IN_FLIGHT) {
    auto& oldest = inflightSubmissions.front();
    auto result = vkWaitForFences(vulkanDevice, 1, &oldest.fence, VK_TRUE, UINT64_MAX);
    if (result != VK_SUCCESS) {
      LOGE("VulkanGPU::executeSubmission: waiting for the oldest submission failed: %s",
           VkResultToString(result));
      if (result == VK_ERROR_DEVICE_LOST) {
        markContextLost();
      }
      return false;
    }
    auto ticks = oldest.frameTime.time_since_epoch().count();
    _lastFenceSignalTime.store(ticks, std::memory_order_release);
    reclaimSubmission(oldest);
    inflightSubmissions.pop_front();
  }

  if (contextLost) {
    return false;
  }

  VkFence fence = acquireFence();
  if (fence == VK_NULL_HANDLE) {
    return false;
  }

  // Step 4: Build VkSubmitInfo. Two independent semaphore mechanisms may be active:
  //
  //   (a) Timeline semaphore — cross-Surface synchronization. When multiple Surfaces share a
  //       Context, Surface A's render result may be sampled as a texture by Surface B. The timeline
  //       semaphore ensures A's submission completes before B reads it. Wait stage: ALL_COMMANDS,
  //       because B may also read A's result through transfers (readbacks, texture copies) rather
  //       than a fragment shader.
  //
  //   (b) Per-frame swapchain semaphores. The first submission using an image waits on its
  //       imageAvailable semaphore; the presenting submission signals its present semaphore.
  //
  VulkanSubmissionPlan presentationPlan;
  for (auto& present : request.presents) {
    presentationPlan.add(present.acquire.semaphore != VK_NULL_HANDLE, present.presents);
  }
  std::vector<VkSemaphore> waitSemaphores;
  std::vector<VkPipelineStageFlags> waitStages;
  std::vector<uint64_t> waitValues;
  std::vector<VkSemaphore> signalSemaphores;
  std::vector<uint64_t> signalValues;
  auto waitCount = presentationPlan.acquireWaitCount + request.waitSemaphores.size();
  waitSemaphores.reserve(waitCount);
  waitStages.reserve(waitCount);
  waitValues.reserve(waitCount);
  signalSemaphores.reserve(presentationPlan.signalCount + 1 + request.signalSemaphores.size());
  signalValues.reserve(presentationPlan.signalCount + 1 + request.signalSemaphores.size());

  // (a) Timeline semaphore wait/signal for cross-Surface dependency.
  for (const auto& wait : request.waitSemaphores) {
    waitSemaphores.push_back(wait->vulkanSemaphore());
    waitStages.push_back(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    waitValues.push_back(wait->signalValue());
  }
  for (const auto& signalSemaphore : request.signalSemaphores) {
    signalSemaphores.push_back(signalSemaphore->vulkanSemaphore());
    signalValues.push_back(signalSemaphore->nextSignalValue());
  }

  // (b) Acquire waits and present semaphore signals.
  for (auto& present : request.presents) {
    if (present.acquire.semaphore != VK_NULL_HANDLE) {
      // Transfers (readbacks, snapshot copies) touch the image too, so wait before any stage.
      waitSemaphores.push_back(present.acquire.semaphore);
      waitStages.push_back(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      waitValues.push_back(0);
    }
    if (present.presents) {
      signalSemaphores.push_back(present.presentSemaphore);
      signalValues.push_back(0);
    }
  }

  VkSubmitInfo submitInfo = {};
  submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submitInfo.commandBufferCount = static_cast<uint32_t>(request.commandBuffers.size());
  submitInfo.pCommandBuffers = request.commandBuffers.data();
  if (!waitSemaphores.empty()) {
    submitInfo.waitSemaphoreCount = static_cast<uint32_t>(waitSemaphores.size());
    submitInfo.pWaitSemaphores = waitSemaphores.data();
    submitInfo.pWaitDstStageMask = waitStages.data();
  }
  if (!signalSemaphores.empty()) {
    submitInfo.signalSemaphoreCount = static_cast<uint32_t>(signalSemaphores.size());
    submitInfo.pSignalSemaphores = signalSemaphores.data();
  }

  VkTimelineSemaphoreSubmitInfo timelineInfo = {};
  timelineInfo.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
  if (!request.waitSemaphores.empty() || !request.signalSemaphores.empty()) {
    timelineInfo.waitSemaphoreValueCount = static_cast<uint32_t>(waitValues.size());
    timelineInfo.pWaitSemaphoreValues = waitValues.data();
    timelineInfo.signalSemaphoreValueCount = static_cast<uint32_t>(signalValues.size());
    timelineInfo.pSignalSemaphoreValues = signalValues.data();
    submitInfo.pNext = &timelineInfo;
  }

#if defined(_WIN32) && !defined(__ANDROID__)
  // Step 4b (Windows only): if this session sampled any shared D3D11 textures, chain a
  // VkWin32KeyedMutexAcquireReleaseInfoKHR into submitInfo.pNext so the driver handles the
  // key = 0 acquire/release around the GPU submission. Timeout is enforced in GPU time and
  // does not block the CPU; a failed acquire surfaces through the fence like any GPU error.
  VkWin32KeyedMutexAcquireReleaseInfoKHR keyedMutexInfo = {};
  std::vector<uint64_t> keyedMutexKeys;
  std::vector<uint32_t> keyedMutexTimeouts;
  if (!request.session.keyedMutexMemories.empty()) {
    keyedMutexKeys.assign(request.session.keyedMutexMemories.size(), 0);
    keyedMutexTimeouts.assign(request.session.keyedMutexMemories.size(),
                              KEYED_MUTEX_ACQUIRE_TIMEOUT_MS);
    keyedMutexInfo.sType = VK_STRUCTURE_TYPE_WIN32_KEYED_MUTEX_ACQUIRE_RELEASE_INFO_KHR;
    keyedMutexInfo.pNext = submitInfo.pNext;
    keyedMutexInfo.acquireCount = static_cast<uint32_t>(request.session.keyedMutexMemories.size());
    keyedMutexInfo.pAcquireSyncs = request.session.keyedMutexMemories.data();
    keyedMutexInfo.pAcquireKeys = keyedMutexKeys.data();
    keyedMutexInfo.pAcquireTimeouts = keyedMutexTimeouts.data();
    keyedMutexInfo.releaseCount = static_cast<uint32_t>(request.session.keyedMutexMemories.size());
    keyedMutexInfo.pReleaseSyncs = request.session.keyedMutexMemories.data();
    keyedMutexInfo.pReleaseKeys = keyedMutexKeys.data();
    submitInfo.pNext = &keyedMutexInfo;
  }
#endif

  // Step 5: Submit to the GPU queue.
  auto submitResult = vkQueueSubmit(vulkanQueue, 1, &submitInfo, fence);

  if (submitResult != VK_SUCCESS) {
    LOGE("VulkanGPU::submit: vkQueueSubmit failed (result=%d).", static_cast<int>(submitResult));
    if (submitResult == VK_ERROR_DEVICE_LOST) {
      markContextLost();
      vkDestroyFence(vulkanDevice, fence, nullptr);
    } else {
      recycleFence(fence);
    }
    return false;
  }

  for (auto& upload : request.uploads) {
    upload.texture->setCurrentLayout(VK_IMAGE_LAYOUT_GENERAL);
  }
  for (const auto& layout : request.session.imageLayouts) {
    *layout.state = layout.finalLayout;
  }
  request.session.imageLayouts.clear();

  // On success, record the submission as in-flight. Resources will be reclaimed
  // when pollCompletedSubmissions() or waitAllInflightSubmissions() observes the fence signal.
  InflightSubmission submission = {};
  submission.fence = fence;
  submission.frameTime = request.frameTime;
  submission.session = std::move(request.session);
  submission.uploads = std::move(request.uploads);
  // Retain semaphores in the submission so they outlive GPU execution.
  for (auto& wait : request.waitSemaphores) {
    submission.session.retainedResources.push_back(std::move(wait));
  }
  for (auto& signalSemaphore : request.signalSemaphores) {
    // Advance the timeline value only after a successful submit. If submit had failed, the value
    // stays unchanged so future waits on the uncommitted value don't deadlock.
    signalSemaphore->commitSignalValue();
    submission.session.retainedResources.push_back(std::move(signalSemaphore));
  }
  for (auto& present : request.presents) {
    if (present.acquire.semaphore != VK_NULL_HANDLE) {
      submission.acquisitions.push_back(present.acquire);
      present.acquire = {};
    }
    if (present.presents) {
      *present.layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
  }
  std::shared_ptr<FenceLease> fenceLease = nullptr;
  if (request.completion) {
    fenceLease = std::make_shared<FenceLease>();
    fenceLease->fence = fence;
    fenceLease->gpu = this;
    submission.fenceLease = fenceLease;
  }
  inflightSubmissions.push_back(std::move(submission));
  if (request.completion) {
    completionWatcher.enqueue(WaitForFence{vulkanDevice, std::move(fenceLease), &completionWatcher},
                              request.completion.release());
  }

  std::vector<VkSwapchainKHR> swapchains;
  std::vector<uint32_t> imageIndices;
  std::vector<VkSemaphore> presentSemaphores;
  std::vector<VkResult> presentResults;
  for (auto& present : request.presents) {
    if (present.presents) {
      swapchains.push_back(present.swapchain);
      imageIndices.push_back(present.imageIndex);
      presentSemaphores.push_back(present.presentSemaphore);
      presentResults.push_back(VK_SUCCESS);
    }
  }
  if (!swapchains.empty()) {
    VkPresentInfoKHR presentInfo = {};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.swapchainCount = static_cast<uint32_t>(swapchains.size());
    presentInfo.pSwapchains = swapchains.data();
    presentInfo.pImageIndices = imageIndices.data();
    presentInfo.waitSemaphoreCount = static_cast<uint32_t>(presentSemaphores.size());
    presentInfo.pWaitSemaphores = presentSemaphores.data();
    presentInfo.pResults = presentResults.data();
    auto batchResult = vkQueuePresentKHR(vulkanQueue, &presentInfo);
    if (batchResult == VK_ERROR_DEVICE_LOST) {
      markContextLost();
    }
    size_t presentIndex = 0;
    for (auto& present : request.presents) {
      if (!present.presents) {
        continue;
      }
      auto result = presentResults[presentIndex++];
      if (batchResult != VK_SUCCESS || result != VK_SUCCESS) {
        *present.outOfDate = true;
      }
    }
  }
  return true;
}

bool VulkanGPU::releaseAll() {
  waitAllInflightSubmissions();
  commandQueue.reset();
  completionWatcher.stopAndJoin();

  // A failed wait does not prove the GPU has stopped using the submission's resources. Do not
  // release its fence lease or tear down the native device until shutdown can be retried safely.
  if (!reclaimRetiredSwapchains() || (!inflightSubmissions.empty() && !drainForSwapchainChange()) ||
      !reclaimDeferredAcquisitions(true)) {
    return false;
  }

  for (auto fence : fencePool) {
    vkDestroyFence(vulkanDevice, fence, nullptr);
  }
  fencePool.clear();

  // 4. Clear caches. Sampler cache and the optional-sampler placeholder hold shared_ptrs that may
  // trigger ReturnQueue on release.
  samplerCache.clear();
  placeholderTexture = nullptr;
  placeholderSampler = nullptr;
  processUnreferencedResources();
  for (auto& resource : resources) {
    resource->onRelease(this);
  }
  resources.clear();
  returnQueue = nullptr;
  for (auto pool : descriptorPoolCache) {
    vkDestroyDescriptorPool(vulkanDevice, pool, nullptr);
  }
  descriptorPoolCache.clear();

  // Destroy device-level objects in reverse creation order.
  if (vulkanPipelineCache != VK_NULL_HANDLE) {
    vkDestroyPipelineCache(vulkanDevice, vulkanPipelineCache, nullptr);
    vulkanPipelineCache = VK_NULL_HANDLE;
  }
  if (vmaAllocator != VK_NULL_HANDLE) {
    vmaDestroyAllocator(vmaAllocator);
    vmaAllocator = VK_NULL_HANDLE;
  }
  // Always destroy our own debug messenger, regardless of whether the instance is adopted.
  if (debugMessenger != VK_NULL_HANDLE && vkDestroyDebugUtilsMessengerEXT != nullptr) {
    vkDestroyDebugUtilsMessengerEXT(vulkanInstance, debugMessenger, nullptr);
    debugMessenger = VK_NULL_HANDLE;
  }
  // When adopted, the caller owns the device and instance — do not destroy them.
  if (!adopted) {
    if (vulkanDevice != VK_NULL_HANDLE) {
      vkDestroyDevice(vulkanDevice, nullptr);
      vulkanDevice = VK_NULL_HANDLE;
    }
    if (vulkanInstance != VK_NULL_HANDLE) {
      vkDestroyInstance(vulkanInstance, nullptr);
      vulkanInstance = VK_NULL_HANDLE;
    }
  }
  return true;
}

}  // namespace tgfx
