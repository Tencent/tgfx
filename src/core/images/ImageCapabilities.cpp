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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "core/images/ImageCapabilities.h"
#include "core/images/NoiseFilterImage.h"
#include "core/images/RasterizedImage.h"
#include "core/utils/Types.h"

namespace tgfx {

const WindowSamplingSource* GetWindowSamplingSource(const Image* image) {
  if (image == nullptr) {
    return nullptr;
  }
  switch (Types::Get(image)) {
    case Types::ImageType::Rasterized:
      return static_cast<const RasterizedImage*>(image);
    case Types::ImageType::NoiseFilter:
      return static_cast<const NoiseFilterImage*>(image);
    default:
      return nullptr;
  }
}

const CompositeSourceProvider* GetCompositeSourceProvider(const Image* image) {
  if (image == nullptr || Types::Get(image) != Types::ImageType::NoiseFilter) {
    return nullptr;
  }
  return static_cast<const NoiseFilterImage*>(image);
}

}  // namespace tgfx
