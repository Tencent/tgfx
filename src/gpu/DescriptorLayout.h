/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "gpu/ShaderBindingContract.h"
#include "tgfx/gpu/ShaderStage.h"
#include "tgfx/gpu/ShaderVisibility.h"

namespace tgfx {

enum class DescriptorKind { UniformBuffer, CombinedImageSampler };

/// Physical bindings shared by shader compilation and native pipeline creation.
struct DescriptorBinding {
  DescriptorKind kind;
  uint32_t set;
  uint32_t binding;
  uint32_t visibility;
};

class DescriptorLayout {
 public:
  static constexpr uint32_t UniformSet(ShaderStage stage) {
    return stage == ShaderStage::Vertex ? VERTEX_UBO_DESCRIPTOR_SET : FRAGMENT_UBO_DESCRIPTOR_SET;
  }

  bool addUniform(ShaderStage stage, uint32_t binding, std::string* error = nullptr) {
    const auto visibility =
        stage == ShaderStage::Vertex ? ShaderVisibility::Vertex : ShaderVisibility::Fragment;
    return add({DescriptorKind::UniformBuffer, UniformSet(stage), binding, visibility}, error);
  }

  bool addSampler(uint32_t binding, uint32_t visibility, std::string* error = nullptr) {
    return add({DescriptorKind::CombinedImageSampler, TEXTURE_DESCRIPTOR_SET, binding, visibility},
               error);
  }

  const std::vector<DescriptorBinding>& bindings() const {
    return entries;
  }

 private:
  std::vector<DescriptorBinding> entries = {};

  bool add(DescriptorBinding entry, std::string* error) {
    for (const auto& existing : entries) {
      if (existing.set == entry.set && existing.binding == entry.binding) {
        if (error) {
          *error = "descriptor set " + std::to_string(entry.set) + " binding " +
                   std::to_string(entry.binding) + " is declared twice";
        }
        return false;
      }
    }
    entries.push_back(entry);
    return true;
  }
};
}  // namespace tgfx
