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

#include <vector>
#include "gpu/Texture.h"
#include "tgfx/core/YUVColorSpace.h"
#include "tgfx/core/YUVData.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(YUVTextureTest, RowBytesTooSmall) {
  constexpr int width = 64;
  constexpr int height = 64;
  std::vector<uint8_t> yData(static_cast<size_t>(width) * height);
  std::vector<uint8_t> uvData(static_cast<size_t>(width) * height / 4);
  const void* addresses[3] = {yData.data(), uvData.data(), uvData.data()};
  auto device = DevicePool::Make();
  ASSERT_TRUE(device != nullptr);
  auto context = device->lockContext();
  ASSERT_TRUE(context != nullptr);

  // A row of one byte cannot hold a line of any plane, which is what a decoder returns when it
  // produces a frame that is smaller than the size its caller declared. Such data must not reach
  // the upload, which would read past the buffers the caller described.
  const size_t narrowRowBytes[3] = {1, 1, 1};
  auto narrowI420 =
      YUVData::MakeFrom(width, height, addresses, narrowRowBytes, YUVData::I420_PLANE_COUNT);
  ASSERT_TRUE(narrowI420 != nullptr);
  EXPECT_EQ(Texture::MakeI420(context, narrowI420.get(), YUVColorSpace::BT601_LIMITED), nullptr);
  auto narrowNV12 =
      YUVData::MakeFrom(width, height, addresses, narrowRowBytes, YUVData::NV12_PLANE_COUNT);
  ASSERT_TRUE(narrowNV12 != nullptr);
  EXPECT_EQ(Texture::MakeNV12(context, narrowNV12.get(), YUVColorSpace::BT601_LIMITED), nullptr);

  // The same buffers with rows that can hold a full line are accepted.
  const size_t rowBytes[3] = {width, width / 2, width / 2};
  auto validData = YUVData::MakeFrom(width, height, addresses, rowBytes, YUVData::I420_PLANE_COUNT);
  ASSERT_TRUE(validData != nullptr);
  EXPECT_NE(Texture::MakeI420(context, validData.get(), YUVColorSpace::BT601_LIMITED), nullptr);

  device->unlock();
}

}  // namespace tgfx
