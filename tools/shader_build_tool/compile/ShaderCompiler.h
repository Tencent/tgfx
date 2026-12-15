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

/// Runs the standard GLSL preprocessor (shaderc) over the source: macros are expanded, every
/// conditional block is resolved, comments are dropped, and the #line directives it emits are
/// removed. #version, #extension and #pragma lines are kept. Returns an empty string and sets
/// error on failure.
std::string PreprocessGLSL(const std::string& source, ShaderStageType stage, std::string* error);

/**
 * Cleans a module up before a translator reads it. Tint and SPIRV-Cross write what the module
 * carries, so a catalog module's leftovers would otherwise reach every shader a program links. The
 * passes match the library modules' minus inlining and dead-function elimination: a catalog
 * wrapper's entry calls the operator, and that function has to survive as the bundle's unit.
 * @param spirv  The module; replaced by its optimized form.
 * @param error  Receives the failure reason.
 * @return       True when the module was optimized, or when no translator is built in.
 */
bool OptimizeForTranslation(std::vector<uint32_t>* spirv, std::string* error);

}  // namespace tgfx
