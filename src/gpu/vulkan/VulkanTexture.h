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

#include "gpu/vulkan/VulkanAPI.h"
#include "gpu/vulkan/VulkanResource.h"
#include "tgfx/gpu/Texture.h"

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaAllocation)

namespace tgfx {

class VulkanGPU;

/**
 * Vulkan texture implementation.
 */
class VulkanTexture : public Texture, public VulkanResource {
 public:
  static std::shared_ptr<VulkanTexture> Make(VulkanGPU* gpu, const TextureDescriptor& descriptor);

  static std::shared_ptr<VulkanTexture> MakeFrom(
      VulkanGPU* gpu, VkImage image, VkFormat format, int width, int height, uint32_t usage,
      bool adopted, VkImageLayout initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      std::shared_ptr<VkImageLayout> layoutState = nullptr);

  VkImage vulkanImage() const {
    return image;
  }

  VkImageView vulkanImageView() const {
    return imageView;
  }

  VkImageView vulkanRenderImageView() const {
    return renderImageView != VK_NULL_HANDLE ? renderImageView : imageView;
  }

  VkFormat vulkanFormat() const {
    return format;
  }

  VkImageLayout currentLayout() const {
    return *layoutState;
  }

  void setCurrentLayout(VkImageLayout newLayout) {
    *layoutState = newLayout;
  }

  /**
   * Returns the layout state shared by every texture wrapping the same image. Frame sessions
   * snapshot it before transitioning the image so an abandoned session can restore it.
   */
  std::shared_ptr<VkImageLayout> layoutStatePtr() const {
    return layoutState;
  }

  /**
   * Returns the VkDeviceMemory guarded by a Win32 keyed mutex, or VK_NULL_HANDLE if none. Only
   * VulkanHardwareTexture on Windows returns a non-null handle; other textures short-circuit.
   */
  virtual VkDeviceMemory importedMemoryForKeyedMutex() const {
    return VK_NULL_HANDLE;
  }

  BackendTexture getBackendTexture() const override;
  BackendRenderTarget getBackendRenderTarget() const override;

 protected:
  VulkanTexture(const TextureDescriptor& descriptor, VkImage image, VkImageView imageView,
                VkImageView renderImageView, VmaAllocation allocation, VkFormat format,
                bool adopted, VkImageLayout initialLayout,
                std::shared_ptr<VkImageLayout> layoutState = nullptr);
  ~VulkanTexture() override = default;

  void onRelease(VulkanGPU* gpu) override;

  VkImage image = VK_NULL_HANDLE;
  VkImageView imageView = VK_NULL_HANDLE;
  VkImageView renderImageView = VK_NULL_HANDLE;
  VmaAllocation allocation = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  std::shared_ptr<VkImageLayout> layoutState;
  bool adopted = true;

 private:
  friend class VulkanGPU;
};

}  // namespace tgfx
