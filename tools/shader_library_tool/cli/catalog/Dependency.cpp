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
#include <filesystem>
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
  *error = entry.path + ":" + std::to_string(token.line) + ": " + entry.sourceName() + ": " +
           reason + " '" + token.text + "'";
  return false;
}

bool CheckGuard(CatalogEntry& entry, size_t start, std::set<std::string>& counters,
                std::set<size_t>& checked) {
  const auto& tokens = entry.tokens;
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
    auto param = params.begin();
    while (param != params.end() && (param->type != "int" || param->name != name)) {
      ++param;
    }
    if (entry.visibility != CatalogEntry::Visibility::Operator || param == params.end())
      return false;
    param->uniform = true;
    checked.insert(j);
  }
  return false;
}

bool HasUniformParam(const CatalogEntry& entry) {
  for (const auto& param : entry.signature.params) {
    if (param.uniform) return true;
  }
  return false;
}

bool IsUnusedEntry(const CatalogEntry& entry) {
  return !entry.stages;
}

bool EntryLess(const CatalogEntry& a, const CatalogEntry& b) {
  return a.name == b.name ? a.path < b.path : a.name < b.name;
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
    if (HasUniformParam(callee)) {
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
  size_t end = last;
  for (size_t i = entry.bodyStart; i < end; ++i) {
    const auto& w = tokens[i].text;
    if (w == "for") end = tokens.size() - 1;
    if (w == "for" || w == "if") {
      if (!CheckGuard(entry, i, counters, checked))
        return Fail(entry, tokens[last], "cannot prove uniform control for", error);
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
      bool uniform = false;
      for (const auto& p : params) {
        if (p.uniform && p.name == name) {
          uniform = true;
          break;
        }
      }
      if (counters.count(name) || uniform) {
        return Fail(entry, tokens[i], "control variable also used outside a guard", error);
      }
    }
  }
  return true;
}

std::string LinkName(const CatalogEntry& entry, std::map<std::string, size_t>* localCounts) {
  const auto& name = entry.sourceName();
  if (entry.visibility == CatalogEntry::Visibility::Operator) return "tgfx" + name;
  if (entry.visibility == CatalogEntry::Visibility::Export) return name;
  // Catalog files arrive in deterministic path order. Number only helpers sharing a spelling
  // so an unrelated file or a longer directory name cannot change the generated identifier.
  return "tgfxLocal" + std::to_string((*localCounts)[name]++) + "x" + name;
}

std::string Location(const CatalogEntry& entry) {
  return entry.path + ":" + std::to_string(entry.tokens[entry.nameToken].line);
}

struct Symbol {
  const CatalogEntry* global = nullptr;
  std::map<std::string, const CatalogEntry*> locals;
};

bool Declare(CatalogEntry& e, Symbol& symbol, std::string* error) {
  const auto& name = e.sourceName();
  static const std::set<std::string_view> reserved = {
      "main",      "vertex",   "fragment", "kernel", "uniform",  "varying", "struct",   "class",
      "namespace", "template", "float2",   "float3", "float4",   "sampler", "device",   "thread",
      "constant",  "fn",       "var",      "let",    "override", "alias",   "discard",  "in",
      "out",       "inout",    "void",     "true",   "false",    "break",   "continue", "else",
      "case",      "default",  "do",       "const",  "static"};
  if (Intrinsic(name) != Effect::Unknown || reserved.count(name) || name.rfind("gl_", 0) == 0 ||
      name.rfind("tgfxLocal", 0) == 0 || name.rfind("tgfxDummy", 0) == 0 ||
      name.find("__") != std::string::npos || e.name.size() > 255) {
    *error = Location(e) + ": invalid or reserved function " + name;
    return false;
  }
  auto previous = symbol.global;
  if (!previous) {
    if (e.visibility == CatalogEntry::Visibility::Private) {
      auto result = symbol.locals.emplace(e.path, &e);
      if (result.second) return true;
      previous = result.first->second;
    } else if (symbol.locals.empty()) {
      symbol.global = &e;
      return true;
    } else
      previous = symbol.locals.begin()->second;
  }
  *error = Location(e) + ": duplicate symbol " + name + " also declared in " + Location(*previous);
  return false;
}

void ReplaceToken(CatalogEntry& entry, size_t id, const std::string& name) {
  const auto& token = entry.tokens[id];
  if (token.text != name) entry.source.replace(token.offset, token.text.size(), name);
}

// Replace bound identifiers back to front, keeping all other bytes and offsets intact.
void LowerNames(CatalogEntry& entry, const std::vector<CatalogEntry>& entries) {
  for (auto it = entry.calls.rbegin(); it != entry.calls.rend(); ++it) {
    ReplaceToken(entry, it->first, entries[it->second].name);
  }
  ReplaceToken(entry, entry.nameToken, entry.name);
}

bool Visit(std::vector<CatalogEntry>& entries, size_t id, std::vector<size_t>& stack, size_t& order,
           std::string* error) {
  auto& entry = entries[id];
  constexpr size_t Visiting = static_cast<size_t>(-1);
  if (entry.order == Visiting) {
    auto cycle = std::find(stack.begin(), stack.end(), id);
    *error = "dependency cycle: ";
    for (; cycle != stack.end(); ++cycle) *error += entries[*cycle].sourceName() + " -> ";
    *error += entry.sourceName();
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

void PruneEntries(std::vector<CatalogEntry>& entries, const std::vector<CatalogEntry*>& ordered,
                  std::vector<std::string>* warnings) {
  // Preserve both dependency order and symbol order when pruning unreachable helpers.
  size_t live = 0;
  for (auto* e : ordered) {
    if (e->stages) {
      e->order = ++live;
    } else if (warnings != nullptr) {
      warnings->push_back(Location(*e) + ": unused helper " + e->sourceName());
    }
  }
  if (live != entries.size()) {
    std::vector<size_t> indices(entries.size());
    size_t next = 0;
    for (size_t i = 0; i < entries.size(); ++i)
      if (entries[i].stages) indices[i] = next++;
    entries.erase(std::remove_if(entries.begin(), entries.end(), IsUnusedEntry), entries.end());
    for (auto& e : entries) {
      for (auto& id : e.dependencies) id = indices[id];
      for (auto& call : e.calls) call.second = indices[call.second];
    }
  }
}
}  // namespace

bool BindDependencies(std::vector<CatalogEntry>* catalog, std::string* error,
                      std::vector<std::string>* warnings) {
  auto& entries = *catalog;
  std::map<std::string, size_t> localCounts;
  for (auto& e : entries) e.name = LinkName(e, &localCounts);
  std::sort(entries.begin(), entries.end(), EntryLess);
  std::map<std::string, Symbol> functions;
  const CatalogEntry* previous = nullptr;
  for (auto& e : entries) {
    if (!Declare(e, functions[e.sourceName()], error)) return false;
    if (previous && previous->name == e.name) {
      *error = Location(e) + ": link symbol " + e.name + " conflicts with " + Location(*previous);
      return false;
    }
    previous = &e;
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
      auto it = functions.find(token.text);
      if (it == functions.end()) return Fail(e, token, "unknown function", error);
      const auto& symbol = it->second;
      auto target = symbol.global;
      if (!target) {
        auto local = symbol.locals.find(e.path);
        if (local == symbol.locals.end())
          return Fail(e, token,
                      "private function declared at " + Location(*symbol.locals.begin()->second),
                      error);
        target = local->second;
      }
      auto index = static_cast<size_t>(target - entries.data());
      e.calls.emplace_back(i, index);
      edges.insert(index);
    }
    e.dependencies.assign(edges.begin(), edges.end());
  }
  std::vector<size_t> stack;
  size_t order = 0;
  for (size_t i = 0; i < entries.size(); ++i)
    if (!Visit(entries, i, stack, order, error)) return false;
  std::vector<CatalogEntry*> ordered(entries.size());
  for (auto& entry : entries) {
    ordered[entry.order - 1] = &entry;
    LowerNames(entry, entries);
  }
  for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
    auto& e = **it;
    if (!e.opStage.empty())
      e.stages = e.opStage == "vertex" ? CatalogEntry::Vertex : CatalogEntry::Fragment;
    for (auto [site, id] : e.calls) {
      auto& callee = entries[id];
      if (!callee.opStage.empty() &&
          (e.stages & (callee.opStage == "vertex" ? CatalogEntry::Fragment : CatalogEntry::Vertex)))
        return Fail(e, e.tokens[site], "incompatible stage for", error);
      callee.stages |= e.stages;
    }
  }
  PruneEntries(entries, ordered, warnings);
  return true;
}

bool SelectAffectedOperators(std::vector<CatalogEntry>* catalog, const std::string& file,
                             std::string* error) {
  const auto path = std::filesystem::path(file).lexically_normal().generic_string();
  auto& entries = *catalog;
  std::vector<CatalogEntry*> ordered(entries.size());
  for (auto& entry : entries) ordered[entry.order - 1] = &entry;

  // First walk from changed functions to callers. Do not pull in unrelated operators just
  // because they share one of the changed file's dependencies.
  std::set<const CatalogEntry*> affected;
  for (const auto* entry : ordered) {
    if (entry->path == path) {
      affected.insert(entry);
      continue;
    }
    for (auto dependency : entry->dependencies) {
      if (affected.count(&entries[dependency])) {
        affected.insert(entry);
        break;
      }
    }
  }
  if (affected.empty()) {
    *error = "no reachable shader functions in " + file;
    return false;
  }
  // Recompute stage use from the selected roots before compacting the dependency indices.
  for (auto& entry : entries) entry.stages = 0;
  for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
    auto& entry = **it;
    if (!entry.opStage.empty() && affected.count(*it)) {
      entry.stages = entry.opStage == "vertex" ? CatalogEntry::Vertex : CatalogEntry::Fragment;
    }
    for (auto id : entry.dependencies) entries[id].stages |= entry.stages;
  }
  PruneEntries(entries, ordered, nullptr);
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
