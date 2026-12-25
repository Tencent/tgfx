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

#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>
#include "base/TGFXTest.h"
#include "core/PixelBuffer.h"
#include "gtest/gtest.h"
#include "tgfx/core/Clock.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageCodec.h"
#include "tgfx/core/Pixmap.h"
#include "tgfx/gpu/Backend.h"
#include "utils/Baseline.h"
#include "utils/ContextScope.h"
#include "utils/DevicePool.h"
#include "utils/ProjectPath.h"

namespace tgfx {
class OpsRenderTask;
class Surface;

// MSVC has no equivalent of -fno-access-control, so every test below is compiled there as a
// function nobody calls: the Windows D3D12 CI job reports them neither as passed nor as skipped.
#ifdef TGFX_TEST_ACCESS_PRIVATE
#define TGFX_TEST_PRIVATE(suite, name) TGFX_TEST(suite, name)
#define TGFX_PRIVATE_ACCESS(...) __VA_ARGS__
#else
#define TGFX_TEST_PRIVATE(suite, name) static void Disabled_##suite##_##name()
#define TGFX_PRIVATE_ACCESS(...) /* skipped on MSVC */
#endif

std::shared_ptr<ImageCodec> MakeImageCodec(const std::string& path);

TGFX_PRIVATE_ACCESS(std::shared_ptr<ImageCodec> MakeNativeCodec(const std::string& path);)

std::shared_ptr<Image> MakeImage(const std::string& path);

std::shared_ptr<Typeface> MakeTypeface(const std::string& path);

std::shared_ptr<Data> ReadFile(const std::string& path);

void SaveFile(std::shared_ptr<Data> data, const std::string& key);

void SaveWebpFile(std::shared_ptr<Data> data, const std::string& key);

void SaveImage(std::shared_ptr<PixelBuffer> pixelBuffer, const std::string& key);

void SaveImage(const Bitmap& bitmap, const std::string& key);

void SaveImage(const Pixmap& pixmap, const std::string& key);

void RemoveImage(const std::string& key);

void RemoveFile(const std::string& key);

std::shared_ptr<Image> ScaleImage(const std::shared_ptr<Image>& image, float scale,
                                  const SamplingOptions& options = {});

/**
 * Flushes the pending draws of the surface and returns the last recorded render task.
 */
TGFX_PRIVATE_ACCESS(
    OpsRenderTask* FlushAndGetLastRenderTask(const std::shared_ptr<Surface>& surface);)

}  // namespace tgfx
