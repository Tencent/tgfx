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
  /// The identifier or the punctuator spelling; empty for a number.
  std::string text = {};
  int32_t intValue = 0;
  double floatValue = 0;
  int line = 1;
  int column = 1;
};

/// Splits one GLSL source into tokens. The preprocessor lines the runtime front end understands
/// (#version and an object-like #define) are consumed here: the version lands in the module and a
/// macro's replacement is spliced in where its name is used. Every other directive fails, because
/// the front end would otherwise lower a source the shader never saw.
bool Tokenize(const std::string& source, std::vector<Token>* tokens, Module* module,
              std::string* error);

}  // namespace glslfront
}  // namespace tgfx
