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

#pragma once

#include <deque>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>
#include "gpu/printers/TextDialect.h"

namespace tgfx {

/// One stage's declarations and local names. Interface and hint views borrow the IR, generated
/// names live here. The body and the shell share this object until the source is complete.
class StageNames {
 public:
  StageNames() = default;
  StageNames(const StageNames&) = delete;
  StageNames& operator=(const StageNames&) = delete;

  /// Reserve fixed names before allocating private members and local variables.
  bool build(const InterfaceIR& interface, ShaderStage stage, const TextDialect& dialect,
             std::string* error);

  /// Standalone shell printers use the same allocation rules as a complete program.
  const StageNames* resolve(const TextDialect& dialect, const StageShellInputs& inputs);

  const SamplerNames& sampler(size_t index) const {
    return samplers[index];
  }

  const SamplerNames* samplerFor(ValueID value) const;

  std::string_view uniformMember(size_t index) const {
    return members[index];
  }

  /// Prefer the IR hint when free, otherwise mint the next unused temporary.
  std::string_view keepOrGenerate(const std::string* hint);

  /// Return the prefix if free, otherwise append a unique number.
  std::string_view claim(const char* prefix);

 private:
  bool reserve(std::string_view name);
  bool (*isReserved)(std::string_view) = nullptr;
  std::string_view mint(const char* prefix, size_t number);

  std::vector<SamplerNames> samplers = {};
  std::vector<std::string> members = {};
  std::deque<std::string> minted = {};
  std::unordered_set<std::string_view> taken = {};
  size_t counter = 0;
};

struct ProgramNames {
  StageNames vertex = {};
  StageNames fragment = {};
};

}  // namespace tgfx
