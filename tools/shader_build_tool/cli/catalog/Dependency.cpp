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
enum class Effect { Unknown, Pure, Sample, Derivative, Read };

Effect Intrinsic(std::string_view name) {
  if (name == "texture") return Effect::Sample;
  if (name == "dFdx" || name == "dFdy" || name == "fwidth") return Effect::Derivative;
  if (name == "textureLod" || name == "textureGrad" || name == "texelFetch") return Effect::Read;
  static const std::set<std::string_view> pure = {"abs",         "all",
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
                                                  "textureSize", "if",
                                                  "for",         "while",
                                                  "switch",      "return"};
  return pure.count(name) ? Effect::Pure : Effect::Unknown;
}

bool Fail(const CatalogEntry& entry, const SourceToken& token, const std::string& reason,
          std::string* error) {
  *error = entry.path + ":" + std::to_string(token.line) + ": " + entry.name + ": " + reason +
           " '" + token.text + "'";
  return false;
}

// A conditional call needs a proof that every invocation takes the same path. Accept a
// literal-bounded counter loop with an optional early exit controlled by a read-only root
// parameter. Its argument is checked at the IR call site. Other control belongs in the IR.
bool CheckControl(CatalogEntry& entry, const std::vector<CatalogEntry>& entries,
                  std::string* error) {
  if (!entry.requiresUniformExecution) return true;
  const auto& tokens = entry.tokens;
  size_t last = entry.lastSensitive;
  for (auto [site, target] : entry.calls) {
    const auto& callee = entries[target];
    if (!callee.requiresUniformExecution) continue;
    if (std::any_of(callee.signature.params.begin(), callee.signature.params.end(),
                    [](const auto& p) { return p.uniform; })) {
      return Fail(entry, tokens[site],
                  "call this operator through the IR to validate uniform arguments", error);
    }
    last = std::max(last, site);
  }
  if (entry.opStage == "vertex") return Fail(entry, tokens[last], "fragment-only operation", error);
  // Treat unknown predicates conservatively. A loop counter and a root integer argument
  // can drive a derivative-sensitive branch only when their values cannot be overwritten.
  std::set<std::string> counters;
  std::set<size_t> checked;
  auto guard = [&](size_t start) {
    size_t depth = 0;
    for (size_t j = start + 1; j < tokens.size(); ++j) {
      const auto& token = tokens[j];
      const auto& name = token.text;
      if (name == "(") {
        ++depth;
        continue;
      }
      if (name == ")") {
        if (!depth) return false;
        if (--depth == 0) return true;
        continue;
      }
      if (!token.identifier) continue;
      if (name == "int" && tokens[start].text == "for" && j == start + 2 && j + 2 < tokens.size() &&
          tokens[j + 1].identifier && tokens[j + 2].text == "=") {
        counters.insert(tokens[++j].text);
        checked.insert(j);
        continue;
      }
      if (counters.count(name)) {
        checked.insert(j);
        continue;
      }
      auto& params = entry.signature.params;
      auto param = std::find_if(params.begin(), params.end(),
                                [&](const auto& p) { return p.type == "int" && p.name == name; });
      if (entry.opName.empty() || param == params.end()) return false;
      param->uniform = true;
      checked.insert(j);
    }
    return false;
  };
  size_t end = last;
  for (size_t i = entry.bodyStart; i < end; ++i) {
    const auto& w = tokens[i].text;
    if (w == "for") end = tokens.size() - 1;
    if (w == "for" || w == "if") {
      if (!guard(i)) return Fail(entry, tokens[last], "cannot prove uniform control for", error);
    } else if (w == "while" || w == "do" || w == "switch" || w == "?" ||
               ((w == "&" || w == "|") && tokens[i + 1].text == w)) {
      return Fail(entry, tokens[last], "cannot prove uniform control for", error);
    }
  }
  if (!checked.empty()) {
    for (size_t i = entry.bodyStart; i < end; ++i) {
      if (checked.count(i)) continue;
      const auto& name = tokens[i].text;
      const auto& params = entry.signature.params;
      if (counters.count(name) || std::any_of(params.begin(), params.end(), [&](const auto& p) {
            return p.uniform && p.name == name;
          })) {
        return Fail(entry, tokens[i], "control variable also used outside a guard", error);
      }
    }
  }
  return true;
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
  if (!CheckControl(entry, entries, error)) return false;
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
    if (Intrinsic(e.name) != Effect::Unknown || e.name.rfind("gl_", 0) == 0 || e.name == "main") {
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
      if (!token.identifier) continue;
      if (token.text.rfind("gl_", 0) == 0 || token.text == "discard")
        return Fail(e, token, "unsupported implicit input or side effect", error);
      if (e.tokens[i + 1].text != "(") continue;
      switch (Intrinsic(token.text)) {
        case Effect::Sample:
        case Effect::Derivative:
          e.lastSensitive = i;
          e.requiresUniformExecution = true;
          [[fallthrough]];
        case Effect::Read:
          e.resultMayVary = true;
          continue;
        case Effect::Pure:
          continue;
        case Effect::Unknown:
          break;
      }
      auto target = functions.find(token.text);
      if (target == functions.end()) {
        *error = e.path + ":" + std::to_string(token.line) + ": " + e.name +
                 " calls unknown function " + token.text;
        return false;
      }
      e.calls.emplace_back(i, target->second);
      edges.insert(target->second);
    }
    e.dependencies.assign(edges.begin(), edges.end());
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
