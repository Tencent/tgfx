///////////////////////////////////////////////////////////////////////////////////////////////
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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/emit/BundleContainer.h"
#include <cstdint>
#include <string>
#include <utility>
#include "cli/emit/LibrarySection.h"

#ifdef TGFX_SHADER_TOOL_HAS_ZLIB
#include "zlib.h"
#endif

namespace tgfx {

bool CheckBundleSize(uint64_t size, std::string* error) {
  if (size == 0) {
    *error = "the shader library bundle is empty";
    return false;
  }
  if (size > SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE) {
    *error = "the uncompressed shader library bundle is " + std::to_string(size) +
             " bytes, exceeding the limit of " +
             std::to_string(SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE) + " bytes";
    return false;
  }
  return true;
}

bool PackBundleContainer(const std::string& bundle, ShaderLibraryCompression compression,
                         std::string* container, std::string* error) {
  if (container == nullptr || error == nullptr) {
    return false;
  }
  if (!CheckBundleSize(bundle.size(), error)) {
    return false;
  }
  if (compression != ShaderLibraryCompression::None &&
      compression != ShaderLibraryCompression::Zlib) {
    *error = "the shader library container carries an unknown compression";
    return false;
  }

  std::string compressed;
  auto storedCompression = ShaderLibraryCompression::None;
  if (compression == ShaderLibraryCompression::Zlib) {
#ifndef TGFX_SHADER_TOOL_HAS_ZLIB
    *error = "the shader library container requests zlib, but this tool was built without it";
    return false;
#else
    uLongf compressedSize = compressBound(static_cast<uLong>(bundle.size()));
    compressed.resize(static_cast<size_t>(compressedSize));
    const auto result = compress2(reinterpret_cast<Bytef*>(compressed.data()), &compressedSize,
                                  reinterpret_cast<const Bytef*>(bundle.data()),
                                  static_cast<uLong>(bundle.size()), Z_BEST_COMPRESSION);
    if (result != Z_OK) {
      *error = "the shader library container could not compress the bundle with zlib";
      return false;
    }
    compressed.resize(static_cast<size_t>(compressedSize));

    // The runtime only sees the container. Prove the exact bytes it will inflate before publishing
    // them, so a toolchain or library mismatch fails the build instead of the first shader draw.
    std::string restored(bundle.size(), '\0');
    uLongf restoredSize = static_cast<uLongf>(bundle.size());
    const auto restoredResult = uncompress(reinterpret_cast<Bytef*>(restored.data()), &restoredSize,
                                           reinterpret_cast<const Bytef*>(compressed.data()),
                                           static_cast<uLong>(compressed.size()));
    if (restoredResult != Z_OK || restoredSize != bundle.size() || restored != bundle) {
      *error = "the zlib shader library container did not round-trip to the original bundle";
      return false;
    }
    if (compressed.size() < bundle.size()) {
      storedCompression = ShaderLibraryCompression::Zlib;
    }
#endif
  }

  const auto& payload = storedCompression == ShaderLibraryCompression::Zlib ? compressed : bundle;
  std::string out = {};
  out.reserve(SHADER_LIBRARY_CONTAINER_HEADER_SIZE + payload.size());
  out.append(SHADER_LIBRARY_CONTAINER_MAGIC, sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1);
  AppendU32(&out, SHADER_LIBRARY_CONTAINER_VERSION);
  AppendU32(&out, static_cast<uint32_t>(storedCompression));
  AppendU32(&out, static_cast<uint32_t>(payload.size()));
  AppendU32(&out, static_cast<uint32_t>(bundle.size()));
  out += payload;
  *container = std::move(out);
  return true;
}

}  // namespace tgfx
