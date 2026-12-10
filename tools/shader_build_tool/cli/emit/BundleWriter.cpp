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
                              StageCompiler* compiler, bool withGLSL, bool withMSL, bool withWgsl,
                              bool withHlsl, bool withSpirv, std::string* error) {
  return WriteShaderLibraryBundle(shaderDir, outPath, compiler, withGLSL, withMSL, withWgsl,
                                  withHlsl, withSpirv, ShaderLibraryCompression::None, error);
}

bool WriteShaderLibraryBundle(const std::string& shaderDir, const std::string& outPath,
                              StageCompiler* compiler, bool withGLSL, bool withMSL, bool withWgsl,
                              bool withHlsl, bool withSpirv, ShaderLibraryCompression compression,
                              std::string* error) {
  if (error == nullptr) {
    return false;
  }
  std::vector<LibrarySection> sections = {};
  std::vector<OperatorSignature> signatures = {};
  if (!BuildLibrarySections(shaderDir, compiler, withGLSL, withMSL, withWgsl, withHlsl, withSpirv,
                            &sections, &signatures, error)) {
    return false;
  }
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
  const std::filesystem::path operatorSource =
      outputPath.parent_path() / "GeneratedOperatorManifest.cpp";
  const std::filesystem::path operatorIds = outputPath.parent_path() / "GeneratedOperatorIDs.h";
  const std::filesystem::path operatorManifest =
      outputPath.parent_path() / "GeneratedOperatorManifest.h";
  const std::filesystem::path opsHeader = outputPath.parent_path() / "GeneratedOps.gen.h";
  // The headers land first and the bundle last: the bundle is the stamp that says the whole run
  // finished, so a failure above leaves the previous bundle in place and the next build redoes the
  // step instead of trusting a bundle paired with stale headers.
  if (!WriteGeneratedOperators(signatures, operatorSource.string(), operatorIds.string(),
                               operatorManifest.string(), error) ||
      !WriteGeneratedOpsHeader(signatures, opsHeader.string(), error)) {
    return false;
  }
  return WriteIfChanged(outPath, container, error);
}

}  // namespace tgfx
