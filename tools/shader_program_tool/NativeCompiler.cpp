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
//  Unless required by applicable law or agreed to in writing, software distributed under
//  the license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. see the license for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "Program.h"
#ifdef __APPLE__
#include <crt_externs.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <filesystem>
#include <fstream>
#elif defined(_WIN32)
#include <d3dcompiler.h>
#include <wrl/client.h>
#endif

namespace tgfx {
namespace {
#ifdef __APPLE__
namespace fs = std::filesystem;

bool RunXcrun(std::vector<std::string> args, std::string* error) {
  std::vector<char*> argv;
  for (auto& arg : args) argv.push_back(arg.data());
  argv.push_back(nullptr);
  pid_t pid = 0;
  int status = 0;
  if (posix_spawn(&pid, "/usr/bin/xcrun", nullptr, nullptr, argv.data(), *_NSGetEnviron()) == 0) {
    pid_t result;
    do {
      result = waitpid(pid, &status, 0);
    } while (result == -1 && errno == EINTR);
    if (result == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0) return true;
  }
  *error = "xcrun " + args[3] + " failed for SDK " + args[2];
  return false;
}

bool MetalLibrary(const ProgramOptions& options, Program* program, std::string* error) {
  std::error_code ec;
  auto pattern = (fs::temp_directory_path(ec) / "shader_program_tool.XXXXXX").string();
  if (ec || !mkdtemp(pattern.data())) {
    *error = "Cannot create Metal compiler temporary directory";
    return false;
  }
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{pattern};
  const auto& sdk = options.metalSDK;
  std::string platform = sdk == "macosx" ? "macosx" : (sdk == "iphoneos" ? "ios" : "ios-simulator");
  const auto minOS = "-m" + platform + "-version-min=" + options.minOS;
  for (size_t i = 0; i < 2; ++i) {
    const auto prefix = pattern + (i == 0 ? "/vertex" : "/fragment");
    std::ofstream source(prefix + ".metal");
    source << program->metal[i];
    source.close();
    if (!source) {
      *error = "Cannot write temporary Metal source";
      return false;
    }
    if (!RunXcrun({"xcrun", "-sdk", sdk, "metal", minOS,
                   sdk == "macosx" ? "-std=macos-metal2.3" : "-std=ios-metal2.3", "-c",
                   prefix + ".metal", "-o", prefix + ".air"},
                  error) ||
        !RunXcrun({"xcrun", "-sdk", sdk, "metallib", prefix + ".air", "-o", prefix + ".metallib"},
                  error))
      return false;
    std::ifstream library(prefix + ".metallib", std::ios::binary);
    auto& bytes = program->metallib[i];
    bytes.assign(std::istreambuf_iterator<char>(library), std::istreambuf_iterator<char>());
    if (bytes.size() < 4 || std::string(bytes.begin(), bytes.begin() + 4) != "MTLB") {
      *error = "Invalid Metal library";
      return false;
    }
  }
  return true;
}
#endif

#ifdef _WIN32
bool Direct3DBytecode(Program* program, std::string* error) {
  for (size_t i = 0; i < 2; ++i) {
    const auto& source = program->hlsl[i];
    Microsoft::WRL::ComPtr<ID3DBlob> blob, diagnostic;
    if (FAILED(D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, "main",
                          i == 0 ? "vs_5_0" : "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                          blob.GetAddressOf(), diagnostic.GetAddressOf()))) {
      *error = diagnostic ? static_cast<const char*>(diagnostic->GetBufferPointer())
                          : "D3DCompile failed";
      return false;
    }
    auto bytes = static_cast<const uint8_t*>(blob->GetBufferPointer());
    program->dxbc[i].assign(bytes, bytes + blob->GetBufferSize());
  }
  return true;
}
#endif
}  // namespace

bool CompileNative(const ProgramOptions& options, Program* program, std::string* error) {
  (void)program;
  if (!options.metalSDK.empty()) {
#ifdef __APPLE__
    if (!MetalLibrary(options, program, error)) return false;
#else
    *error = "--metallib requires macOS with Xcode Metal tools";
    return false;
#endif
  }
  if (options.dxbc) {
#ifdef _WIN32
    if (!Direct3DBytecode(program, error)) return false;
#else
    *error = "--dxbc requires Windows with D3DCompiler";
    return false;
#endif
  }
  return true;
}
}  // namespace tgfx
