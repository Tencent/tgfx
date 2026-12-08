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

#include "gpu/ShaderDump.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "core/utils/Log.h"

namespace tgfx {
#if TGFX_SHADER_DUMP

namespace {

std::atomic<int> gDumpIndex = {0};
/// A runaway dump fills the disk; past the cap the hooks go quiet instead of failing the render.
constexpr int MAX_DUMP_FILES = 512;

std::string DumpPath(const char* backend, const char* stageSuffix, const char* extension) {
  const int index = gDumpIndex.fetch_add(1);
  if (index >= MAX_DUMP_FILES) {
    return {};
  }
  return std::string(ShaderDumpDirectory()) + "/" + backend + "_" + std::to_string(index) +
         stageSuffix + "." + extension;
}

void WriteDumpFile(const std::string& path, const void* data, size_t size) {
  if (path.empty()) {
    return;
  }
  FILE* file = fopen(path.c_str(), "wb");
  if (file == nullptr) {
    LOGE("ShaderDump: cannot open %s", path.c_str());
    return;
  }
  const size_t written = fwrite(data, 1, size, file);
  fclose(file);
  if (written != size) {
    LOGE("ShaderDump: wrote %zu of %zu bytes to %s", written, size, path.c_str());
  }
}

}  // namespace

const char* ShaderDumpDirectory() {
  static const char* const directory = std::getenv("TGFX_DUMP_SHADERS");
  return directory != nullptr && directory[0] != '\0' ? directory : nullptr;
}

void DumpShaderStage(const char* backend, ShaderStage stage, const char* extension,
                     const std::string& text) {
  if (ShaderDumpDirectory() == nullptr) {
    return;
  }
  const char* stageName = stage == ShaderStage::Fragment ? "frag" : "vert";
  WriteDumpFile(DumpPath(backend, stageName, extension), text.data(), text.size());
}

void DumpShaderBinary(const char* backend, ShaderStage stage, const char* extension,
                      const void* data, size_t size) {
  if (ShaderDumpDirectory() == nullptr || data == nullptr || size == 0) {
    return;
  }
  const char* stageName = stage == ShaderStage::Fragment ? "frag" : "vert";
  WriteDumpFile(DumpPath(backend, stageName, extension), data, size);
}

void DumpShaderModule(const ShaderModuleDescriptor& descriptor) {
  const char* backend = nullptr;
  const char* extension = nullptr;
  switch (descriptor.format) {
    case ShaderCodeFormat::GLSL:
      backend = "opengl";
      extension = "glsl";
      break;
    case ShaderCodeFormat::SPIRV:
      backend = "vulkan";
      extension = "spv";
      break;
    case ShaderCodeFormat::MSL:
      backend = "metal";
      extension = "metal";
      break;
    case ShaderCodeFormat::METALLIB:
      backend = "metal";
      extension = "metallib";
      break;
    case ShaderCodeFormat::WGSL:
      backend = "webgpu";
      extension = "wgsl";
      break;
    case ShaderCodeFormat::HLSL:
      backend = "d3d12";
      extension = "hlsl";
      break;
    case ShaderCodeFormat::DXBC:
      backend = "d3d12";
      extension = "dxbc";
      break;
  }
  if (!descriptor.binaryData.empty()) {
    DumpShaderBinary(backend, descriptor.stage, extension, descriptor.binaryData.data(),
                     descriptor.binaryData.size());
    return;
  }
  DumpShaderStage(backend, descriptor.stage, extension, descriptor.code);
}

#else  // TGFX_SHADER_DUMP

// The dump is off in this build: every hook is a constant, so the call sites stay and the compiler
// drops them.
const char* ShaderDumpDirectory() {
  return nullptr;
}

void DumpShaderStage(const char*, ShaderStage, const char*, const std::string&) {
}

void DumpShaderBinary(const char*, ShaderStage, const char*, const void*, size_t) {
}

void DumpShaderModule(const ShaderModuleDescriptor&) {
}

#endif  // TGFX_SHADER_DUMP
}  // namespace tgfx
