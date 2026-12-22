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

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "cli/catalog/OperatorSignature.h"
#include "gpu/SLType.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"

namespace tgfx {

class StageCompiler;

/// The parsed command line of a build run.
struct BuildOptions {
  std::string shaderDir;
  /// The library bundle the tool writes (--library-bundle). The tool has no other product: the
  /// variant bundles retired with the ahead-of-time route.
  std::string libraryBundlePath;
  /// The languages the library bundle carries (--library-languages, comma separated). Each name
  /// adds exactly its section; the GLSL catalog stays the translation input even when "glsl" is
  /// absent.
  std::string libraryLanguages = "glsl";
  /// The outer container payload (--library-compression): "none" stores the bundle raw and "zlib"
  /// stores one zlib stream around the unchanged v3 bundle.
  std::string libraryCompression = "none";
  /// One existing bundle to validate and report (--verify-bundle). When set, the generation
  /// options above are not read.
  std::string verifyBundlePath;
  /// The exact section set --verify-bundle must find (--expect-languages, comma separated).
  std::string expectLanguages;
  /// Print the verification report as JSON instead of the default text table.
  bool reportJSON = false;
};

struct GeneratedOperators {
  std::string ids, manifest, source, ops;
};
bool GenerateOperators(const std::vector<OperatorSignature>& signatures, GeneratedOperators* output,
                       std::string* error);

/// The usage text, one entry per option ParseArgs accepts. Returned rather than printed so a test
/// can assert the documented options and the parser agree (see test/shader_tool/CliTest.cpp).
std::string UsageText();

/// Writes UsageText() to stderr.
void PrintUsage();

/// Parses argv into options. Prints the usage and returns false on an unknown option.
bool ParseArgs(int argc, char** argv, BuildOptions* options);

/**
 * Scans <shader-dir>/fn for annotated functions (`//@function name [opPrefix]`), builds the call
 * graph from the function bodies (duplicate names, dangling requirements, cycles) and writes the
 * single shader library bundle. Each requested language adds exactly one section: withGLSL packs
 * the catalog source, while MSL/WGSL/HLSL/SPIR-V translate or compile that same catalog. The GLSL
 * catalog is always read as the translation input, so a backend-only bundle does not carry it.
 */
bool WriteShaderLibraryBundle(const std::string& shaderDir, const std::string& outPath,
                              StageCompiler* compiler, bool withGLSL, bool withMSL, bool withWgsl,
                              bool withHlsl, bool withSpirv, std::string* error);

/// The same build with an explicit outer-container compression.
bool WriteShaderLibraryBundle(const std::string& shaderDir, const std::string& outPath,
                              StageCompiler* compiler, bool withGLSL, bool withMSL, bool withWgsl,
                              bool withHlsl, bool withSpirv, ShaderLibraryCompression compression,
                              std::string* error);

}  // namespace tgfx
