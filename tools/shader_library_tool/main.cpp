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

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>
#include "cli/BuildCommand.h"
#include "cli/catalog/CatalogScan.h"
#include "cli/verify/BundleVerifier.h"
#include "compile/StageCompiler.h"

namespace {

/// Splits the comma-separated --library-languages list and rejects a name the bundle has no
/// section for, so a typo reports a usage mistake instead of a bundle without that section.
bool ParseLanguages(const std::string& text, const char* option, uint32_t* languages,
                    std::string* error) {
  size_t start = 0;
  for (;;) {
    const auto comma = text.find(',', start);
    const auto end = comma == std::string::npos ? text.size() : comma;
    auto name = text.substr(start, end - start);
    const auto first = name.find_first_not_of(" \t");
    const auto last = name.find_last_not_of(" \t");
    name = first == std::string::npos ? std::string() : name.substr(first, last - first + 1);
    auto bit = tgfx::LanguageBit(name);
    if (!bit || (*languages & bit)) {
      *error = std::string(!bit ? "unknown language '" : "duplicate language '") + name + "' in " +
               option;
      return false;
    }
    *languages |= bit;
    if (comma == std::string::npos) {
      break;
    }
    start = comma + 1;
  }
  if (!*languages) {
    *error = std::string(option) + " names no language";
    return false;
  }
  return true;
}

bool ParseLibraryCompression(const std::string& text, tgfx::ShaderLibraryCompression* compression,
                             std::string* error) {
  if (text == "none") {
    *compression = tgfx::ShaderLibraryCompression::None;
    return true;
  }
  if (text == "zlib") {
    *compression = tgfx::ShaderLibraryCompression::Zlib;
    return true;
  }
  *error = "unknown library compression '" + text + "' in --library-compression";
  return false;
}

int LocateOperator(const std::string& dir, std::string name) {
  for (std::string prefix : {"tgfx::ops::", "ops::"}) {
    if (name.find(prefix) == 0) {
      name.erase(0, prefix.size());
      break;
    }
  }
  std::vector<tgfx::CatalogEntry> entries;
  std::string error;
  if (!tgfx::CollectCatalogEntries(dir, &entries, &error, nullptr)) {
    std::cerr << "ERROR: " << error << "\n";
    return 1;
  }
  for (const auto& entry : entries) {
    if (entry.visibility == tgfx::CatalogEntry::Visibility::Operator &&
        entry.sourceName() == name) {
      auto path = std::filesystem::absolute(dir) / entry.path;
      std::cout << path.lexically_normal().string() << ":" << entry.tokens[entry.nameToken].line
                << "\n";
      return 0;
    }
  }
  std::cerr << "ERROR: unknown shader operator '" << name << "'\n";
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--help") {
    std::cout << tgfx::UsageText() << "  --version           Print the matching TGFX version\n"
              << "  --help              Show this message\n";
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--version") {
    std::cout << "shader_library_tool " TGFX_SHADER_VERSION "\n";
    return 0;
  }
  tgfx::BuildOptions options;
  if (!tgfx::ParseArgs(argc, argv, &options)) {
    // 2: the tool could not be invoked as asked (bad arguments). 1 stays "the product was
    // rejected": scripts can tell a usage mistake from a real build failure.
    return 2;
  }
  if (!options.verifyBundlePath.empty()) {
    if (!options.locate.empty() || options.check || !options.checkFile.empty() || options.strict ||
        !options.shaderDir.empty() || !options.libraryBundlePath.empty()) {
      std::cerr << "ERROR: --verify-bundle cannot be combined with generation options\n";
      tgfx::PrintUsage();
      return 2;
    }
    uint32_t expectedLanguages = {};
    std::string languageError = {};
    if (!options.expectLanguages.empty() &&
        !ParseLanguages(options.expectLanguages, "--expect-languages", &expectedLanguages,
                        &languageError)) {
      std::cerr << "ERROR: " << languageError << "\n";
      tgfx::PrintUsage();
      return 2;
    }
    tgfx::BundleReport report = {};
    std::string verifyError = {};
    if (!tgfx::VerifyShaderLibraryBundle(options.verifyBundlePath, expectedLanguages, &report,
                                         &verifyError)) {
      std::cerr << "ERROR: " << options.verifyBundlePath << ": " << verifyError << "\n";
      return 1;
    }
    std::cout << (options.reportJSON ? tgfx::BundleReportJSON(report)
                                     : tgfx::BundleReportText(report));
    return 0;
  }
  if (!options.expectLanguages.empty() || options.reportJSON) {
    std::cerr << "ERROR: --expect-languages and --report-json require --verify-bundle\n";
    tgfx::PrintUsage();
    return 2;
  }
  const int modes = options.check + !options.checkFile.empty() + !options.locate.empty() +
                    !options.libraryBundlePath.empty();
  if (options.shaderDir.empty() || modes != 1) {
    std::cerr << "ERROR: supply --shader-dir and one of --check, --check-file, --locate or "
                 "--library-bundle\n";
    tgfx::PrintUsage();
    return 2;
  }
  if (!options.locate.empty()) return LocateOperator(options.shaderDir, options.locate);
  uint32_t languages = {};
  std::string languageError = {};
  if (!ParseLanguages(options.libraryLanguages, "--library-languages", &languages,
                      &languageError)) {
    std::cerr << "ERROR: " << languageError << "\n";
    tgfx::PrintUsage();
    return 2;
  }
  tgfx::ShaderLibraryCompression compression = tgfx::ShaderLibraryCompression::None;
  std::string compressionError = {};
  if (!ParseLibraryCompression(options.libraryCompression, &compression, &compressionError)) {
    std::cerr << "ERROR: " << compressionError << "\n";
    tgfx::PrintUsage();
    return 2;
  }
  std::string bundleError;
  std::vector<std::string> warnings;
  tgfx::StageCompiler stageCompiler;
  const auto written = tgfx::WriteShaderLibraryBundle(
      options.shaderDir, options.libraryBundlePath, &stageCompiler, languages, &bundleError,
      &warnings, compression, options.strict || options.check, options.checkFile);
  for (const auto& warning : warnings) {
    std::cerr << "WARNING: " << warning << "\n";
  }
  if (!written) {
    std::cerr << "ERROR: " << bundleError << "\n";
    return 1;
  }
  return 0;
}
