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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "gpu/glslfront/GlslAst.h"

namespace tgfx {
namespace glslfront {

enum class TokenKind : uint8_t {
  End,
  Identifier,
  Int,
  Float,
  Punct,
};

struct Token {
  TokenKind kind = TokenKind::End;
  /// The identifier or the punctuator spelling, or the literal as it was written.
  /// Whether an integer literal carried the unsigned suffix.
  bool unsignedValue = false;
  std::string text = {};
  int32_t intValue = 0;
  double floatValue = 0;
  int line = 1;
  int column = 1;
};

/// Splits one GLSL source into tokens, running the preprocessor over it first: #version lands in
/// the module, a macro's replacement (object-like or function-like) is spliced in where its name
/// is used, and the #if family picks the branch that runs. Every other directive fails, because
/// the front end would otherwise lower a source the shader never saw.
bool Tokenize(const std::string& source, std::vector<Token>* tokens, Module* module,
              std::string* error);

}  // namespace glslfront
}  // namespace tgfx
