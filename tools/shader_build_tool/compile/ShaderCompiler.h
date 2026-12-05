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

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tgfx {

enum class ShaderStageType { Vertex, Fragment };

// The compiler primitives (CompileGLSL, TranslateToMSL, CompileGLSLToWGSL)
// moved to compile/StageCompiler.h: they are private to the compile sublayer, and StageCompiler
// is their only caller.

/// Describes how the d3d12 payload is produced. Part of the profile's source digest, so changing
/// the compiler invocation rebuilds the bundle. The bundle always carries HLSL source.
std::string HLSLCompilerFingerprint();

/// Prepends #define directives to shader source from a list of "NAME=value" strings.
std::string PrependDefines(const std::string& source, const std::vector<std::string>& defines);

/// Runs the standard GLSL preprocessor (shaderc) over the source: macros are expanded, every
/// conditional block is resolved, comments are dropped, and the #line directives it emits are
/// removed. #version, #extension and #pragma lines are kept. Returns an empty string and sets
/// error on failure.
std::string PreprocessGLSL(const std::string& source, ShaderStageType stage, std::string* error);

}  // namespace tgfx
