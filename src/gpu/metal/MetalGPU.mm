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

#include "MetalGPU.h"
#include "MetalBuffer.h"
#include "MetalCommandEncoder.h"
#include "MetalCommandQueue.h"
#include "MetalHardwareTexture.h"
#include "MetalRenderPipeline.h"
#include "MetalSampler.h"
#include "MetalSemaphore.h"
#include "MetalShaderModule.h"
#include "MetalTexture.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderDump.h"
#include "gpu/TextureBindingValidation.h"
#include "gpu/VertexLayoutValidation.h"

namespace tgfx {

bool HardwareBufferAvailable() {
  return true;
}

std::unique_ptr<MetalGPU> MetalGPU::Make(id<MTLDevice> device) {
  if (device == nil) {
    return nullptr;
  }

  auto gpu = std::unique_ptr<MetalGPU>(new MetalGPU(device));
  if (!gpu->caps || gpu->commandQueue->metalCommandQueue() == nil) {
    return nullptr;
  }

  return gpu;
}

MetalGPU::MetalGPU(id<MTLDevice> device) : metalDevice([device retain]) {
  // Initialize capabilities
  caps = std::make_unique<MetalCaps>(device);

  // Initialize command queue
  commandQueue = std::make_unique<MetalCommandQueue>(this);
}

MetalGPU::~MetalGPU() {
  // Releases all managed resources. The caller must ensure that all external shared_ptr references
  // to resources created by this GPU have been released before calling this method, otherwise those
  // shared_ptrs will dangle.
  DEBUG_ASSERT(returnQueue == nullptr);
  DEBUG_ASSERT(resources.empty());
  if (textureCache != nil) {
    CFRelease(textureCache);
  }
  if (metalDevice != nil) {
    [metalDevice release];
    metalDevice = nil;
  }
}

CommandQueue* MetalGPU::queue() const {
  return commandQueue.get();
}

std::shared_ptr<GPUBuffer> MetalGPU::createBuffer(size_t size, uint32_t usage) {
  if (size == 0) {
    return nullptr;
  }
  @autoreleasepool {
    return MetalBuffer::Make(this, size, usage);
  }
}

std::shared_ptr<Texture> MetalGPU::createTexture(const TextureDescriptor& descriptor) {
  if (descriptor.width <= 0 || descriptor.height <= 0) {
    LOGE("MetalGPU::createTexture() invalid dimensions: %dx%d", descriptor.width,
         descriptor.height);
    return nullptr;
  }

  // Validate format support
  if (!isFormatRenderable(descriptor.format) &&
      (descriptor.usage & TextureUsage::RENDER_ATTACHMENT)) {
    LOGE("MetalGPU::createTexture() format not renderable for render attachment");
    return nullptr;
  }
  @autoreleasepool {
    auto texture = MetalTexture::Make(this, descriptor);
    if (!texture) {
      LOGE("MetalGPU::createTexture() MetalTexture::Make failed for %dx%d format=%d",
           descriptor.width, descriptor.height, static_cast<int>(descriptor.format));
    }
    return texture;
  }
}

std::shared_ptr<Sampler> MetalGPU::createSampler(const SamplerDescriptor& descriptor) {
  auto key = MakeSamplerKey(descriptor);
  auto iter = samplerCache.find(key);
  if (iter != samplerCache.end()) {
    return iter->second;
  }
  std::shared_ptr<Sampler> sampler = nullptr;
  @autoreleasepool {
    sampler = MetalSampler::Make(this, descriptor);
  }
  if (sampler != nullptr) {
    samplerCache[key] = sampler;
  }
  return sampler;
}

uint32_t MetalGPU::MakeSamplerKey(const SamplerDescriptor& descriptor) {
  uint32_t key = 0;
  key |= static_cast<uint32_t>(descriptor.addressModeX);
  key |= static_cast<uint32_t>(descriptor.addressModeY) << 3;
  key |= static_cast<uint32_t>(descriptor.minFilter) << 6;
  key |= static_cast<uint32_t>(descriptor.magFilter) << 8;
  key |= static_cast<uint32_t>(descriptor.mipmapMode) << 10;
  return key;
}

std::shared_ptr<ShaderModule> MetalGPU::createShaderModule(
    const ShaderModuleDescriptor& descriptor) {
  DumpShaderModule(descriptor);
  @autoreleasepool {
    return MetalShaderModule::Make(this, descriptor);
  }
}

std::shared_ptr<RenderPipeline> MetalGPU::createRenderPipeline(
    const RenderPipelineDescriptor& descriptor) {
  if (!ValidateTextureBindings(descriptor.layout, *limits(), SamplerContract::MetalSlots) ||
      !ValidateVertexLayouts(descriptor.vertex, limits()->maxVertexAttributes)) {
    return nullptr;
  }
  @autoreleasepool {
    return MetalRenderPipeline::Make(this, descriptor);
  }
}

std::shared_ptr<CommandEncoder> MetalGPU::createCommandEncoder() {
  processUnreferencedResources();
  @autoreleasepool {
    return MetalCommandEncoder::Make(this);
  }
}

int MetalGPU::getSampleCount(int requestedCount, PixelFormat pixelFormat) const {
  return caps->getSampleCount(requestedCount, pixelFormat);
}

std::vector<std::shared_ptr<Texture>> MetalGPU::importHardwareTextures(
    HardwareBufferRef hardwareBuffer, uint32_t usage) {
  return MetalHardwareTexture::MakeFrom(this, hardwareBuffer, usage, getTextureCache());
}

CVMetalTextureCacheRef MetalGPU::getTextureCache() {
  if (textureCache == nil) {
    auto status =
        CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, metalDevice, nil, &textureCache);
    if (status != kCVReturnSuccess) {
      LOGE("MetalGPU::getTextureCache() CVMetalTextureCacheCreate failed with status: %d", status);
      return nil;
    }
  }
  return textureCache;
}

std::shared_ptr<Texture> MetalGPU::importBackendTexture(const BackendTexture& backendTexture,
                                                        uint32_t usage, bool adopted) {
  if (backendTexture.backend() != Backend::Metal) {
    return nullptr;
  }

  MetalTextureInfo metalInfo = {};
  if (!backendTexture.getMetalTextureInfo(&metalInfo) || metalInfo.texture == nullptr) {
    return nullptr;
  }

  id<MTLTexture> metalTexture = (__bridge id<MTLTexture>)metalInfo.texture;
  return MetalTexture::MakeFrom(this, metalTexture, backendTexture.width(), backendTexture.height(),
                                usage, adopted);
}

std::shared_ptr<Texture> MetalGPU::importBackendRenderTarget(
    const BackendRenderTarget& backendRenderTarget) {
  MetalTextureInfo metalInfo = {};
  if (!backendRenderTarget.getMetalTextureInfo(&metalInfo)) {
    return nullptr;
  }
  auto format = backendRenderTarget.format();
  if (!isFormatRenderable(format)) {
    return nullptr;
  }
  id<MTLTexture> metalTexture = (__bridge id<MTLTexture>)metalInfo.texture;
  if (!metalTexture) {
    return nullptr;
  }
  return MetalTexture::MakeFrom(this, metalTexture, backendRenderTarget.width(),
                                backendRenderTarget.height(), TextureUsage::RENDER_ATTACHMENT,
                                false);
}

std::shared_ptr<Semaphore> MetalGPU::importBackendSemaphore(const BackendSemaphore& semaphore) {
  if (semaphore.backend() != Backend::Metal) {
    return nullptr;
  }

  MetalSyncInfo metalInfo = {};
  if (!semaphore.getMetalSync(&metalInfo) || metalInfo.event == nullptr) {
    return nullptr;
  }

  id<MTLEvent> event = (__bridge id<MTLEvent>)metalInfo.event;
  return MetalSemaphore::MakeFrom(this, event, metalInfo.value);
}

BackendSemaphore MetalGPU::stealBackendSemaphore(std::shared_ptr<Semaphore> semaphore) {
  if (semaphore == nullptr || semaphore.use_count() > 2) {
    return {};
  }
  // The completion handler installed by the command queue keeps the semaphore alive until the GPU
  // executes the signal, which accounts for the extra reference in the use_count check. Ownership
  // of the event itself is transferred to the caller, so it stays valid until the caller releases
  // it after waiting.
  auto metalSemaphore = static_cast<MetalSemaphore*>(semaphore.get());
  auto backendSemaphore = metalSemaphore->getBackendSemaphore();
  metalSemaphore->detachEvent();
  return backendSemaphore;
}

std::shared_ptr<MetalResource> MetalGPU::addResource(MetalResource* resource) {
  DEBUG_ASSERT(resource != nullptr);
  resources.push_back(resource);
  resource->cachedPosition = --resources.end();
  return std::static_pointer_cast<MetalResource>(returnQueue->makeShared(resource));
}

void MetalGPU::processUnreferencedResources() {
  DEBUG_ASSERT(returnQueue != nullptr);
  while (auto resource = static_cast<MetalResource*>(returnQueue->dequeue())) {
    resources.erase(resource->cachedPosition);
    resource->onRelease(this);
    delete resource;
  }
}

void MetalGPU::releaseAll(bool releaseGPU) {
  samplerCache.clear();
  if (releaseGPU) {
    for (auto& resource : resources) {
      resource->onRelease(this);
    }
  }
  resources.clear();
  returnQueue = nullptr;
}

}  // namespace tgfx
