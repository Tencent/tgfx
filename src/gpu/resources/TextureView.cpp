/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "TextureView.h"
#include "core/utils/PixelFormatUtil.h"
#include "core/utils/UniqueID.h"
#include "gpu/resources/DefaultTextureView.h"
#include "gpu/resources/YUVTextureView.h"
#include "tgfx/gpu/GPU.h"
#if defined(__OHOS__)
#include <native_buffer/native_buffer.h>
#endif

namespace tgfx {
bool TextureView::CheckSizeAndFormat(Context* context, int width, int height, PixelFormat format) {
  if (context == nullptr || width < 1 || height < 1) {
    return false;
  }
  if (format != PixelFormat::ALPHA_8 && format != PixelFormat::RGBA_8888 &&
      format != PixelFormat::BGRA_8888) {
    return false;
  }
  auto maxTextureSize = context->gpu()->limits()->maxTextureDimension2D;
  return width <= maxTextureSize && height <= maxTextureSize;
}

void TextureView::ComputeTextureKey(const std::shared_ptr<Texture> texture, BytesKey* bytesKey) {
  DEBUG_ASSERT(texture != nullptr);
  // Both formats sample as RGBA. The render target and scratch keys still use the actual format.
  auto format = texture->format();
  if (format == PixelFormat::BGRA_8888) {
    format = PixelFormat::RGBA_8888;
  }
  bytesKey->write(static_cast<uint32_t>(format) << 16 | static_cast<uint32_t>(texture->type()));
}

ScratchKey TextureView::ComputeScratchKey(int width, int height, PixelFormat format,
                                          bool mipmapped) {
  static const uint32_t DefaultTextureType = UniqueID::Next();
  BytesKey bytesKey(4);
  bytesKey.write(DefaultTextureType);
  bytesKey.write(width);
  bytesKey.write(height);
  auto formatValue = static_cast<uint32_t>(format);
  auto mipmapValue = static_cast<uint32_t>(mipmapped ? 1 : 0);
  bytesKey.write(formatValue | (mipmapValue << 30));
  return bytesKey;
}

std::shared_ptr<TextureView> TextureView::MakeFormat(Context* context, int width, int height,
                                                     const void* pixels, size_t rowBytes,
                                                     PixelFormat pixelFormat, bool mipmapped,
                                                     ImageOrigin origin) {
  if (!CheckSizeAndFormat(context, width, height, pixelFormat)) {
    return nullptr;
  }
  auto gpu = context->gpu();
  auto scratchKey = ComputeScratchKey(width, height, pixelFormat, mipmapped);
  auto textureView = Resource::Find<TextureView>(context, scratchKey);
  if (textureView) {
    textureView->_origin = origin;
  } else {
    TextureDescriptor descriptor = {
        width,     height, pixelFormat,
        mipmapped, 1,      TextureUsage::TEXTURE_BINDING | TextureUsage::RENDER_ATTACHMENT};
    auto texture = gpu->createTexture(descriptor);
    if (texture == nullptr) {
      return nullptr;
    }
    textureView = Resource::AddToCache(context, new DefaultTextureView(std::move(texture), origin),
                                       scratchKey);
  }
  if (pixels != nullptr) {
    auto texture = textureView->getTexture();
    gpu->queue()->writeTexture(texture, Rect::MakeWH(width, height), pixels, rowBytes);
  }
  return textureView;
}

std::shared_ptr<TextureView> TextureView::MakeFrom(Context* context,
                                                   const BackendTexture& backendTexture,
                                                   ImageOrigin origin, bool adopted) {
  if (context == nullptr) {
    return nullptr;
  }
  auto texture =
      context->gpu()->importBackendTexture(backendTexture, TextureUsage::TEXTURE_BINDING, adopted);
  if (texture == nullptr) {
    return nullptr;
  }
  ScratchKey scratchKey = {};
  if (adopted) {
    scratchKey = ComputeScratchKey(backendTexture.width(), backendTexture.height(),
                                   texture->format(), texture->mipLevelCount() > 1);
  }
  auto textureView = new DefaultTextureView(std::move(texture), origin);
  return Resource::AddToCache(context, textureView, scratchKey);
}

std::shared_ptr<TextureView> TextureView::MakeFrom(Context* context,
                                                   std::shared_ptr<ImageBuffer> imageBuffer,
                                                   bool mipmapped) {
  if (context == nullptr || imageBuffer == nullptr) {
    return nullptr;
  }
  return imageBuffer->onMakeTexture(context, mipmapped);
}

std::shared_ptr<TextureView> TextureView::MakeFrom(Context* context,
                                                   HardwareBufferRef hardwareBuffer,
                                                   YUVColorSpace colorSpace) {
  if (context == nullptr) {
    return nullptr;
  }
  auto info = HardwareBufferGetInfo(hardwareBuffer);
  if (info.format == HardwareBufferFormat::Unknown) {
    return nullptr;
  }
  auto textures =
      context->gpu()->importHardwareTextures(hardwareBuffer, TextureUsage::TEXTURE_BINDING);
  for (const auto& texture : textures) {
    if (texture == nullptr) {
      return nullptr;
    }
  }
  TextureView* textureView = nullptr;
  // EGL imports YUV buffers as a single external texture. Only apply the NV12 conversion
  // when the backend exposes separate Y and UV textures.
  if (textures.size() == 1) {
    textureView = new DefaultTextureView(std::move(textures.front()));
  } else if (textures.size() == YUVData::NV12_PLANE_COUNT &&
             info.format == HardwareBufferFormat::YCBCR_420_SP) {
    textureView = new YUVTextureView(std::move(textures), YUVFormat::NV12, colorSpace);
  } else {
    return nullptr;
  }
  return Resource::AddToCache(context, textureView);
}

Point TextureView::getTextureCoord(float x, float y) const {
  if (getTexture()->type() == TextureType::Rectangle) {
    return {x, y};
  }
  return {x / static_cast<float>(width()), y / static_cast<float>(height())};
}
}  // namespace tgfx
