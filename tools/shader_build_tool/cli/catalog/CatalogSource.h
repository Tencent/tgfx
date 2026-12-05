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

#pragma once

#include <string>

namespace tgfx {

/// Drops comments and blank lines from a catalog function (the bundle ships into the binary).
/// The include guard is a file-level include mechanism, not part of the function's own text: the
/// bundle stores the function alone and the assembler dedupes by name, so a file wrapped in an
/// #ifndef/#define pair with a trailing #endif contributes only its function. Stripping here
/// keeps guards (and their matching, easily mismatched #endif lines) out of every assembled text;
/// a file without the wrapper pattern passes through unchanged.
std::string StripIncludeGuard(const std::string& text);

/// Drops the comments and blank lines the source file may carry, keeping the /*@in*/ parameter
/// annotation the signature parser reads.
std::string CompactFunctionSource(const std::string& text);

}  // namespace tgfx
