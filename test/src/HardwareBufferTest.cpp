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

#if defined(__ANDROID__) && !defined(TGFX_USE_VULKAN)
#include <cstdint>
#include <memory>
#include "base/TGFXTest.h"
#include "gpu/resources/TextureView.h"
#include "platform/android/AHardwareBufferFunctions.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/YUVColorSpace.h"
#include "utils/ContextScope.h"

namespace tgfx {
TGFX_TEST(HardwareBufferTest, EGLImportsYUVAsExternalTexture) {
  constexpr int size = 64;
  auto functions = AHardwareBufferFunctions::Get();
  if (!HardwareBufferAvailable() || functions->allocate == nullptr ||
      functions->release == nullptr) {
    GTEST_SKIP() << "AHardwareBuffer is not available on this device";
  }
  AHardwareBuffer_Desc desc = {};
  desc.width = size;
  desc.height = size;
  desc.layers = 1;
  desc.format = AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420;
  desc.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
  AHardwareBuffer* rawBuffer = nullptr;
  auto result = functions->allocate(&desc, &rawBuffer);
  std::unique_ptr<AHardwareBuffer, Release*> buffer(rawBuffer, functions->release);
  if (result != 0) {
    GTEST_SKIP() << "YUV AHardwareBuffer allocation failed with status " << result;
  }
  ASSERT_NE(buffer, nullptr);

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  auto textureView = TextureView::MakeFrom(context, buffer.get(), YUVColorSpace::BT601_LIMITED);
  ASSERT_NE(textureView, nullptr);
  ASSERT_FALSE(textureView->isYUV());
  ASSERT_EQ(textureView->textureSamplerCount(), 1u);
  auto texture = textureView->getTexture();
  ASSERT_NE(texture, nullptr);
  ASSERT_EQ(texture->type(), TextureType::External);

  auto image = Image::MakeFrom(buffer.get(), YUVColorSpace::BT601_LIMITED);
  ASSERT_NE(image, nullptr);
  auto surface = Surface::Make(context, size, size);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->drawImage(image, 0, 0);
  // Reading back submits the draw and forces sampler creation.
  uint8_t pixels[size * size * 4] = {};
  auto info = ImageInfo::Make(size, size, ColorType::RGBA_8888);
  EXPECT_TRUE(surface->readPixels(info, pixels));
}

}  // namespace tgfx
#endif
