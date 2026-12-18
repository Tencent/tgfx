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

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"

namespace tgfx {

struct BundleSectionReport {
  ShaderLibraryLanguage language = ShaderLibraryLanguage::GLSL;
  uint32_t functionCount = 0;
  uint64_t entryBytes = 0;
  uint64_t poolBytes = 0;
};

struct BundleReport {
  std::string path;
  uint64_t containerBytes = 0;
  uint64_t storedBytes = 0;
  uint64_t uncompressedBytes = 0;
  ShaderLibraryCompression compression = ShaderLibraryCompression::None;
  uint32_t version = 0;
  uint32_t languageMask = 0;
  uint64_t digest = 0;
  std::vector<BundleSectionReport> sections;
};

/// Reads and validates one embedded bundle without linking the runtime loader. The verifier repeats
/// the container, zlib and v3 structural checks independently, so a writer and loader that share a
/// mistake cannot validate each other. An empty expectedLanguages list accepts any section set.
bool VerifyShaderLibraryBundle(const std::string& path,
                               const std::vector<std::string>& expectedLanguages,
                               BundleReport* report, std::string* error);

std::string BundleReportText(const BundleReport& report);
std::string BundleReportJSON(const BundleReport& report);

}  // namespace tgfx
