/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include <napi/native_api.h>
#include <memory>
#include "tgfx/core/Image.h"
#include "tgfx/platform/HardwareBuffer.h"

namespace tgfx {
/**
 * OHOSPixelMap provides a utility to access an OpenHarmony PixelMap object.
 */
class OHOSPixelMap {
 public:
  /**
   * Returns an ImageInfo describing the width, height, color type, alpha type, and row bytes of the
   * specified OpenHarmony PixelMap object. Only Premultiplied PixelMap is supported.
   */
  static ImageInfo GetInfo(napi_env env, napi_value value);

  /**
   * Copy PixelMap into a Bitmap. Only Premultiplied PixelMap is supported.
   */
  static Bitmap CopyBitmap(napi_env env, napi_value value);

  /**
   * Acquires a shared hardware buffer for a premultiplied RGBA PixelMap backed by DMA memory.
   * Returns nullptr if the buffer is unavailable or unsuitable for sampling. The caller must
   * release the returned reference with HardwareBufferRelease() and keep the pixel content
   * unchanged while any Image created from the buffer is in use.
   */
  static HardwareBufferRef AcquireHardwareBuffer(napi_env env, napi_value value);
};
}  // namespace tgfx
