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

#include <algorithm>
#include <iterator>
#include <string_view>

namespace tgfx {

/// Reserved identifiers shared by translated library parameters and runtime stage names.
/// Keep the union used by supported WGSL compilers, sorted for binary search.
inline bool IsWgslReservedWord(std::string_view name) {
  // clang-format off
  static constexpr std::string_view words[] = {
      "NULL", "Self", "abstract", "active", "alignas", "alignof", "as", "asm", "asm_fragment",
      "async", "attribute", "auto", "await", "become", "binding_array", "cast", "catch", "class",
      "co_await", "co_return", "co_yield", "coherent", "column_major", "common", "compile",
      "compile_fragment", "concept", "const_cast", "consteval", "constexpr", "constinit", "crate",
      "debugger", "decltype", "delete", "demote", "demote_to_helper", "do", "dynamic_cast",
      "enum", "explicit", "export", "extends", "extern", "external", "fallthrough", "filter",
      "final", "finally", "friend", "from", "fxgroup", "get", "goto", "groupshared", "highp",
      "impl", "implements", "import", "inline", "instanceof", "interface", "layout", "lowp",
      "macro", "macro_rules", "match", "mediump", "meta", "mod", "module", "move", "mut",
      "mutable", "namespace", "new", "nil", "noexcept", "noinline", "nointerpolation",
      "noperspective", "null", "nullptr", "of", "operator", "package", "packoffset", "partition",
      "pass", "patch", "pixelfragment", "precise", "precision", "premerge", "priv", "protected",
      "pub", "public", "readonly", "ref", "regardless", "register", "reinterpret_cast", "require",
      "resource", "restrict", "self", "set", "shared", "sizeof", "smooth", "snorm", "static",
      "static_assert", "static_cast", "std", "subroutine", "super", "target", "template", "this",
      "thread_local", "throw", "trait", "try", "type", "typedef", "typeid", "typename", "typeof",
      "union", "unless", "unorm", "unsafe", "unsized", "use", "using", "varying", "virtual",
      "volatile", "wgsl", "where", "with", "writeonly", "yield"
  };
  // clang-format on
  return std::binary_search(std::begin(words), std::end(words), name);
}

}  // namespace tgfx
