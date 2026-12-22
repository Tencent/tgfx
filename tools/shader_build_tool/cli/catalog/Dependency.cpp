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

#include "cli/catalog/Dependency.h"
#include <algorithm>
#include <map>
#include <set>
#include <string_view>

namespace tgfx {
namespace {
// Intrinsics accepted by the catalog grammar. The stage compiler checks their overloads.
bool IsBuiltin(const std::string& name) {
  static const std::set<std::string_view> builtins = {"abs",         "all",
                                                      "any",         "atan",
                                                      "atanh",       "asin",
                                                      "acos",        "bool",
                                                      "bvec2",       "bvec3",
                                                      "bvec4",       "ceil",
                                                      "clamp",       "cos",
                                                      "cross",       "degrees",
                                                      "distance",    "dot",
                                                      "equal",       "exp",
                                                      "exp2",        "float",
                                                      "floor",       "fract",
                                                      "greaterThan", "greaterThanEqual",
                                                      "int",         "uint",
                                                      "inversesqrt", "length",
                                                      "lessThan",    "lessThanEqual",
                                                      "log",         "log2",
                                                      "mat2",        "mat3",
                                                      "mat4",        "max",
                                                      "min",         "mix",
                                                      "mod",         "normalize",
                                                      "not",         "notEqual",
                                                      "pow",         "radians",
                                                      "reflect",     "refract",
                                                      "round",       "sign",
                                                      "sin",         "smoothstep",
                                                      "sqrt",        "step",
                                                      "tan",         "transpose",
                                                      "vec2",        "vec3",
                                                      "vec4",        "ivec2",
                                                      "ivec3",       "ivec4",
                                                      "uvec2",       "uvec3",
                                                      "uvec4",       "trunc",
                                                      "dFdx",        "dFdy",
                                                      "fwidth",      "texture",
                                                      "textureGrad", "textureLod",
                                                      "textureSize", "texelFetch",
                                                      "if",          "for",
                                                      "while",       "switch",
                                                      "return"};
  return builtins.count(name) != 0;
}

bool Visit(std::vector<CatalogEntry>& entries, size_t id, std::vector<size_t>& stack, size_t& order,
           std::string* error) {
  auto& entry = entries[id];
  constexpr size_t Visiting = static_cast<size_t>(-1);
  if (entry.order == Visiting) {
    auto cycle = std::find(stack.begin(), stack.end(), id);
    *error = "dependency cycle: ";
    for (; cycle != stack.end(); ++cycle) *error += entries[*cycle].name + " -> ";
    *error += entry.name;
    return false;
  }
  if (entry.order != 0) return true;
  entry.order = Visiting;
  stack.push_back(id);
  for (auto callee : entry.dependencies) {
    if (!Visit(entries, callee, stack, order, error)) return false;
    entry.requiresUniformExecution |= entries[callee].requiresUniformExecution;
    entry.resultMayVary |= entries[callee].resultMayVary;
  }
  stack.pop_back();
  entry.order = ++order;
  return true;
}
}  // namespace

bool BindDependencies(std::vector<CatalogEntry>* catalog, std::string* error) {
  auto& entries = *catalog;
  std::map<std::string, size_t> functions, operators;
  for (size_t i = 0; i < entries.size(); ++i) {
    auto& e = entries[i];
    if (IsBuiltin(e.name) || e.name.rfind("gl_", 0) == 0 || e.name == "main") {
      *error = e.path + ": reserved function " + e.name;
      return false;
    }
    auto declare = [&](auto& table, const std::string& name) {
      auto result = table.emplace(name, i);
      if (result.second) return true;
      *error = e.path + ": duplicate symbol " + name + " also declared in " +
               entries[result.first->second].path;
      return false;
    };
    if (!declare(functions, e.name) || (!e.opName.empty() && !declare(operators, e.opName)))
      return false;
  }
  for (auto& e : entries) {
    std::set<size_t> edges;
    for (size_t i = e.bodyStart; i + 1 < e.tokens.size(); ++i) {
      const auto& token = e.tokens[i];
      if (!token.identifier || e.tokens[i + 1].text != "(" || IsBuiltin(token.text)) continue;
      auto target = functions.find(token.text);
      if (target == functions.end()) {
        *error = e.path + ":" + std::to_string(token.line) + ": " + e.name +
                 " calls unknown function " + token.text;
        return false;
      }
      edges.insert(target->second);
    }
    e.dependencies.assign(edges.begin(), edges.end());
    for (auto token : {"dFdx", "dFdy", "fwidth", "sampler", "texture("})
      e.requiresUniformExecution |= e.source.find(token) != std::string::npos;
    e.resultMayVary =
        e.requiresUniformExecution || e.source.find("gl_FragCoord") != std::string::npos;
  }
  std::vector<size_t> stack;
  size_t order = 0;
  for (size_t i = 0; i < entries.size(); ++i)
    if (!Visit(entries, i, stack, order, error)) return false;
  return true;
}

std::string RequiresOf(const std::vector<CatalogEntry>& entries, const CatalogEntry& entry) {
  std::string list;
  for (auto id : entry.dependencies) {
    if (!list.empty()) list += ',';
    list += entries[id].name;
  }
  return list;
}
}  // namespace tgfx
