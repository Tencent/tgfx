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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <optional>
#include <string>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// Checks SSA ordering, defining-expression links, and statement references. Backend-specific
/// binding and capability checks belong to the backend compiler after this pass.
bool ValidateProgramIR(const ProgramIR& program, std::string* error);

/**
 * A program that passed ValidateProgramIR. The printers and the SPIR-V builder take this instead of
 * a bare ProgramIR, so a half-emitted program cannot reach a consumer: the only way to hold one is
 * to validate, and the credential keeps the program it checked alive by reference.
 */
class ValidatedIR {
 public:
  /// Returns nullopt when the program is malformed, with the first reason in `error`.
  static std::optional<ValidatedIR> Create(const ProgramIR& program, std::string* error);

  const ProgramIR& program() const {
    return *_program;
  }

 private:
  explicit ValidatedIR(const ProgramIR& program) : _program(&program) {
  }

  const ProgramIR* _program = nullptr;
};

}  // namespace tgfx
