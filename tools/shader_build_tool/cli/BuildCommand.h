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
#include "gpu/SLType.h"

namespace tgfx {

class StageCompiler;

/// The SLType of one GLSL type spelling, or Void outside the supported set.
SLType SLTypeFromName(const std::string& glslType);

/// The parsed command line of a build run.
struct BuildOptions {
  std::string shaderDir;
  /// The library bundle the tool writes (--library-bundle). The tool has no other product: the
  /// variant bundles retired with the ahead-of-time route.
  std::string libraryBundlePath;
  /// The languages the library bundle carries (--library-languages, comma separated). "glsl" is
  /// always written; "msl" adds the Metal section, which needs the compiler to translate.
  std::string libraryLanguages = "glsl";
  /// The operator name to describe (--describe <name>): the tool prints the operator's card to
  /// stdout and exits without writing any bundle.
  std::string describeOperator;
};

/// One parameter of a declared operator, derived from the .inc signature. Every parameter is an
/// ordinary function argument: the caller decides at the call site whether the value comes from
/// an IR value, a registered uniform or a baked constant.
struct OperatorParamInfo {
  /// The GLSL type spelled in the signature ("float", "vec4", "mat3", "sampler2D", ...).
  std::string type;
  std::string name;
  /// The array length, zero when the parameter is not an array.
  uint32_t arrayCount = 0;
};

/// One `//@op`-annotated catalog function: the operator the runtime may call directly.
struct OperatorSignature {
  /// The operator name from `//@op <Name>`, Pascal-cased ("Luma").
  std::string opName;
  /// The GLSL function name the printers spell at the call site.
  std::string functionName;
  /// "vertex" or "fragment".
  std::string stage;
  /// The GLSL return type of the function ("vec4"), mapped to SLType at generation.
  std::string returnType;
  /// The module sources in compile order (the dependency closure, callees before callers), paths
  /// relative to the shader directory — the runtime manifest's includes.
  std::vector<std::string> includes;
  std::vector<OperatorParamInfo> params;
};

/// Collects the operator signatures of every `//@op`-annotated function under <shader-dir>/fn
/// (and the geometry coverage files). The parameter roles derive from the signatures; any
/// ambiguity (a sampler marked /*@in*/, an in-array, an unknown type, a duplicate op name) fails
/// with an error naming the function.
bool CollectOperatorSignatures(const std::string& shaderDir,
                               std::vector<OperatorSignature>* signatures, std::string* error);

/// Generates the typed C++ glue from the collected signatures: the operator id enum sorted by
/// name (GeneratedOperatorIDs.h), the description declarations and table
/// (GeneratedOperatorManifest.h/.cpp), and one <Op> class per operator whose Emit takes the IR
/// builder (GeneratedOperators.h/.cpp). The manifest header carries no builder dependency, so the
/// IR layer can read the table without pulling in producer glue. The output is deterministic:
/// unchanged input rewrites identical bytes.
bool WriteGeneratedOperators(const std::vector<OperatorSignature>& signatures,
                             const std::string& outHeader, const std::string& outSource,
                             const std::string& outIdsHeader, const std::string& outManifestHeader,
                             std::string* error);

/**
 * Generates the typed glue header (GeneratedOps.gen.h): one <Op>Op struct per operator carrying the
 * parameter name constants, the parameter table in signature order, and the Emit that records the
 * call. The .inc signatures are the only source of these declarations, so a signature change cannot
 * leave a stale one behind. A parameter whose type has no typed tag fails here instead of emitting a
 * declaration the glue cannot spell.
 */
bool WriteGeneratedOpsHeader(const std::vector<OperatorSignature>& signatures,
                             const std::string& outHeader, std::string* error);

/// The usage text, one entry per option ParseArgs accepts. Returned rather than printed so a test
/// can assert the documented options and the parser agree (see test/shader_tool/CliTest.cpp).
std::string UsageText();

/// Prints the operator card (source .inc, signature with parameter roles, stage, uniform names)
/// the --describe option asks for. Returns false with an error listing the known operators when
/// the name is unknown under the shader directory.
bool DescribeOperator(const std::string& shaderDir, const std::string& opName, std::string* error);

/// Writes UsageText() to stderr.
void PrintUsage();

/// Parses argv into options. Prints the usage and returns false on an unknown option.
bool ParseArgs(int argc, char** argv, BuildOptions* options);

/**
 * Scans <shader-dir>/fn for annotated functions (`//@function name [opPrefix]`), builds the call
 * graph from the function bodies (duplicate names, dangling requirements, cycles) and writes the
 * single shader library bundle. The GLSL section is always written; a non-null compiler additionally
 * translates every function to MSL and appends the MSL section, so a Metal build assembles its
 * shaders from the same per-function pieces. withSpirv appends the SPIR-V section: one linkable
 * module per operator, the payload the Vulkan stitching route links against its printed main.
 */
bool WriteShaderLibraryBundle(const std::string& shaderDir, const std::string& outPath,
                              StageCompiler* compiler, bool withWgsl, bool withHlsl, bool withSpirv,
                              std::string* error);

}  // namespace tgfx
