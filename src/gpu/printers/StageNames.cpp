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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "StageNames.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {

static bool NameConflict(std::string* error, ShaderStage stage, const char* category,
                         const std::string& name) {
  const char* label = stage == ShaderStage::Vertex ? "vertex" : "fragment";
  if (error) {
    *error =
        std::string(label) + " " + category + " name '" + name + "' is reserved or already in use";
  }
  return false;
}

bool StageNames::build(const InterfaceIR& interface, ShaderStage stage, const TextDialect& dialect,
                       std::string* error) {
  isReserved = dialect.isReserved;
  taken.clear();
  minted.clear();
  members.clear();
  samplers.clear();
  counter = 0;
  const bool vertex = stage == ShaderStage::Vertex;
  taken.insert(vertex ? VertexUniformBlockName : FragmentUniformBlockName);
  if (!vertex) {
    taken.insert(CUSTOM_COLOR_OUTPUT_NAME);
  }
  for (const auto* name : vertex ? dialect.vertexNames : dialect.fragmentNames) {
    if (name) {
      taken.insert(name);
    }
  }
  if (vertex) {
    for (const auto& attribute : interface.attributes) {
      if (!reserve(attribute.name)) {
        return NameConflict(error, stage, "attribute", attribute.name);
      }
    }
  }
  for (const auto& varying : interface.varyings) {
    if ((dialect.positionMember && varying.name == dialect.positionMember) ||
        !reserve(varying.name)) {
      return NameConflict(error, stage, "varying", varying.name);
    }
  }
  for (const auto& uniform : interface.uniforms) {
    if (uniform.stage == stage && !reserve(uniform.name)) {
      return NameConflict(error, stage, "uniform", uniform.name);
    }
  }
  // Reserve storage before taking views of names, including short strings stored inline.
  if (!vertex) {
    samplers.reserve(interface.samplers.size());
    for (const auto& entry : interface.samplers) {
      auto& names = samplers.emplace_back();
      names.value = entry.value;
      names.texture = entry.name + dialect.textureSuffix;
      if (!reserve(names.texture)) {
        return NameConflict(error, stage, "texture", names.texture);
      }
      if (dialect.samplerSuffix[0] != '\0') {
        names.sampler = entry.name + dialect.samplerSuffix;
        if (!reserve(names.sampler)) {
          return NameConflict(error, stage, "sampler", names.sampler);
        }
      }
    }
  }
  // A cbuffer member must remain visible after every writable local has been declared.
  if (dialect.uniformMemberPrefix[0] != '\0') {
    members.reserve(interface.uniforms.size());
    for (const auto& uniform : interface.uniforms) {
      if (uniform.stage != stage) {
        continue;
      }
      const auto preferred = dialect.uniformMemberPrefix + uniform.name;
      auto& member = members.emplace_back(preferred);
      size_t suffix = 1;
      while (!reserve(member)) {
        member = preferred + "_" + std::to_string(suffix++);
      }
    }
  }
  return true;
}

const SamplerNames* StageNames::samplerFor(ValueID value) const {
  for (const auto& names : samplers) {
    if (names.value == value) {
      return &names;
    }
  }
  return nullptr;
}

bool StageNames::allowed(std::string_view name) const {
  return !name.empty() && (!isReserved || !isReserved(name));
}

bool StageNames::reserve(std::string_view name) {
  return allowed(name) && taken.insert(name).second;
}

std::string_view StageNames::keepOrGenerate(const std::string* hint) {
  if (hint && reserve(*hint)) {
    return *hint;
  }
  auto& name = minted.emplace_back();
  do {
    name = "v" + std::to_string(counter++);
  } while (!reserve(name));
  return name;
}

std::string_view StageNames::claim(const char* prefix) {
  if (reserve(prefix)) {
    return prefix;
  }
  auto& result = minted.emplace_back(scopedName(prefix));
  taken.insert(result);
  return result;
}

std::string StageNames::scopedName(std::string preferred) const {
  // A reserved prefix such as WGSL's double underscore cannot be fixed by adding digits.
  if (!allowed(preferred)) {
    preferred = "v";
  } else if (!taken.count(preferred)) {
    return preferred;
  }
  for (size_t number = 1;; ++number) {
    auto candidate = preferred + std::to_string(number);
    if (allowed(candidate) && !taken.count(candidate)) {
      return candidate;
    }
  }
}

}  // namespace tgfx
