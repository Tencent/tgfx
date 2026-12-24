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
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <filesystem>
#include <string>
#include <vector>
#include "cli/BuildCommand.h"
#include "cli/emit/BundleContainer.h"
#include "cli/emit/BundleSections.h"
#include "cli/emit/BundleSerialize.h"
#include "cli/emit/LibrarySection.h"
#include "core/FileWriter.h"

namespace tgfx {

bool WriteShaderLibraryBundle(const std::string& shaderDir, const std::string& outPath,
                              StageCompiler* compiler, uint32_t targets, std::string* error,
                              std::vector<std::string>* warnings,
                              ShaderLibraryCompression compression, bool strict,
                              const std::string& checkFile) {
  if (error == nullptr) {
    return false;
  }
  if (!checkFile.empty() && !outPath.empty()) {
    *error = "a single-file check cannot publish a partial bundle";
    return false;
  }
  std::vector<LibrarySection> sections = {};
  std::vector<OperatorSignature> signatures = {};
  if (!BuildLibrarySections(shaderDir, compiler, targets, strict || !checkFile.empty(), &sections,
                            &signatures, error, warnings, checkFile)) {
    return false;
  }
  GeneratedOperators generated;
  if (!GenerateOperators(signatures, &generated, error)) return false;
  if (outPath.empty()) return true;
  std::string bundle = {};
  if (!SerializeBundle(sections, &bundle, error)) {
    return false;
  }
  std::string container = {};
  if (!PackBundleContainer(bundle, compression, &container, error)) {
    return false;
  }
  const std::filesystem::path outputPath(outPath);
  if (!outputPath.parent_path().empty()) {
    std::error_code directoryError;
    std::filesystem::create_directories(outputPath.parent_path(), directoryError);
    if (directoryError) {
      *error =
          "cannot create " + outputPath.parent_path().string() + ": " + directoryError.message();
      return false;
    }
  }
  auto dir = outputPath.parent_path();
  return PublishFiles({{dir / "GeneratedOperatorManifest.cpp", generated.source},
                       {dir / "GeneratedOperatorIDs.h", generated.ids},
                       {dir / "GeneratedOperatorManifest.h", generated.manifest},
                       {dir / "GeneratedOps.gen.h", generated.ops},
                       {outputPath, container}},
                      error);
}

}  // namespace tgfx
