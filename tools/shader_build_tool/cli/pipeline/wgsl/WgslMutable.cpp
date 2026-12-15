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

#include "cli/pipeline/wgsl/WgslMutable.h"
#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/pipeline/wgsl/WgslRewrite.h"

namespace tgfx {
namespace {

/// The reserved words of WGSL. A GLSL parameter may be spelled with one of them, and the copy this
/// pass adds would then declare a name the language refuses.
bool IsWgslReservedWord(const std::string& name) {
  static const std::set<std::string> reserved = {"NULL",
                                                 "Self",
                                                 "abstract",
                                                 "active",
                                                 "alignas",
                                                 "alignof",
                                                 "as",
                                                 "asm",
                                                 "asm_fragment",
                                                 "async",
                                                 "attribute",
                                                 "auto",
                                                 "await",
                                                 "become",
                                                 "binding_array",
                                                 "cast",
                                                 "catch",
                                                 "class",
                                                 "co_await",
                                                 "co_return",
                                                 "co_yield",
                                                 "coherent",
                                                 "column_major",
                                                 "common",
                                                 "compile",
                                                 "compile_fragment",
                                                 "concept",
                                                 "const_cast",
                                                 "consteval",
                                                 "constexpr",
                                                 "constinit",
                                                 "crate",
                                                 "debugger",
                                                 "decltype",
                                                 "delete",
                                                 "demote",
                                                 "demote_to_helper",
                                                 "do",
                                                 "dynamic_cast",
                                                 "enum",
                                                 "explicit",
                                                 "export",
                                                 "extends",
                                                 "extern",
                                                 "external",
                                                 "fallthrough",
                                                 "filter",
                                                 "final",
                                                 "finally",
                                                 "friend",
                                                 "from",
                                                 "fxgroup",
                                                 "get",
                                                 "goto",
                                                 "groupshared",
                                                 "highp",
                                                 "impl",
                                                 "implements",
                                                 "import",
                                                 "inline",
                                                 "instanceof",
                                                 "interface",
                                                 "layout",
                                                 "lowp",
                                                 "macro",
                                                 "macro_rules",
                                                 "match",
                                                 "mediump",
                                                 "meta",
                                                 "mod",
                                                 "module",
                                                 "move",
                                                 "mut",
                                                 "mutable",
                                                 "namespace",
                                                 "new",
                                                 "nil",
                                                 "noexcept",
                                                 "noinline",
                                                 "nointerpolation",
                                                 "noperspective",
                                                 "null",
                                                 "nullptr",
                                                 "of",
                                                 "operator",
                                                 "package",
                                                 "packoffset",
                                                 "partition",
                                                 "pass",
                                                 "patch",
                                                 "pixelfragment",
                                                 "precise",
                                                 "precision",
                                                 "premerge",
                                                 "priv",
                                                 "protected",
                                                 "pub",
                                                 "public",
                                                 "readonly",
                                                 "ref",
                                                 "regardless",
                                                 "register",
                                                 "reinterpret_cast",
                                                 "require",
                                                 "resource",
                                                 "restrict",
                                                 "self",
                                                 "set",
                                                 "shared",
                                                 "sizeof",
                                                 "smooth",
                                                 "snorm",
                                                 "static",
                                                 "static_assert",
                                                 "static_cast",
                                                 "std",
                                                 "subroutine",
                                                 "super",
                                                 "target",
                                                 "template",
                                                 "this",
                                                 "thread_local",
                                                 "throw",
                                                 "trait",
                                                 "try",
                                                 "type",
                                                 "typedef",
                                                 "typeid",
                                                 "typename",
                                                 "typeof",
                                                 "union",
                                                 "unless",
                                                 "unorm",
                                                 "unsafe",
                                                 "unsized",
                                                 "use",
                                                 "using",
                                                 "varying",
                                                 "virtual",
                                                 "volatile",
                                                 "wgsl",
                                                 "where",
                                                 "with",
                                                 "writeonly",
                                                 "yield"};
  return reserved.count(name) != 0;
}

std::vector<std::string> SplitWgslArguments(const std::string& arguments) {
  std::vector<std::string> result = {};
  std::string current = {};
  int depth = 0;
  for (const char character : arguments) {
    if (character == '(') {
      ++depth;
    } else if (character == ')') {
      --depth;
    }
    if (character == ',' && depth == 0) {
      result.push_back(current);
      current.clear();
    } else {
      current += character;
    }
  }
  if (!current.empty() || !result.empty()) {
    result.push_back(current);
  }
  return result;
}

std::string TrimWgsl(const std::string& text) {
  const size_t first = text.find_first_not_of(" \t\r\n");
  const size_t last = text.find_last_not_of(" \t\r\n");
  return first == std::string::npos ? "" : text.substr(first, last - first + 1);
}

}  // namespace

void MakeWgslParametersMutable(std::string* block) {
  const size_t functionAt = block->find("fn ");
  if (functionAt == std::string::npos) {
    return;
  }
  const size_t open = block->find('(', functionAt);
  const size_t close = block->find(')', open);
  if (open == std::string::npos || close == std::string::npos) {
    return;
  }
  const auto arguments = SplitWgslArguments(block->substr(open + 1, close - open - 1));
  std::string signature;
  std::string copies;
  std::map<std::string, std::string> renames = {};
  for (size_t index = 0; index < arguments.size(); ++index) {
    const std::string argument = TrimWgsl(arguments[index]);
    const size_t colon = argument.find(':');
    if (colon == std::string::npos) {
      signature += argument;
    } else {
      const std::string name = TrimWgsl(argument.substr(0, colon));
      const std::string type = TrimWgsl(argument.substr(colon + 1));
      if (name.empty() || type.find("texture_") != std::string::npos ||
          type.find("sampler") != std::string::npos) {
        signature += argument;
      } else {
        // A parameter spelled with a reserved word cannot become a local, so the copy and every
        // read of it in the body take a name the language accepts.
        const std::string local = IsWgslReservedWord(name) ? name + "_" : name;
        signature += name + "_param : " + type;
        copies += "  var " + local + " = " + name + "_param;\n";
        if (local != name) {
          renames[name] = local;
        }
      }
    }
    if (index + 1 < arguments.size()) {
      signature += ", ";
    }
  }
  block->replace(open + 1, close - open - 1, signature);
  if (copies.empty()) {
    return;
  }
  const size_t brace = block->find('{', open + signature.size());
  if (brace == std::string::npos) {
    return;
  }
  block->insert(brace + 1, "\n" + copies);
  if (!renames.empty()) {
    RenameWgslWords(block, renames);
  }
}

}  // namespace tgfx
