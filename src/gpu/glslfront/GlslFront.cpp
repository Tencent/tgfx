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

#include "gpu/glslfront/GlslFront.h"
#include <vector>
#include "gpu/glslfront/GlslLexer.h"
#include "gpu/glslfront/GlslLowering.h"
#include "gpu/glslfront/GlslParser.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {
namespace glslfront {

bool BuildGlslStage(const std::string& source, ShaderStage stage, ProgramIRBuilder* builder,
                    std::string* error) {
  Module module = {};
  std::vector<Token> tokens = {};
  if (!Tokenize(source, &tokens, &module, error)) {
    builder->MarkFailed("GLSL front end: " + *error);
    return false;
  }
  if (!ParseModule(tokens, &module, error)) {
    builder->MarkFailed("GLSL front end: " + *error);
    return false;
  }
  return LowerStage(module, stage, builder, error);
}

}  // namespace glslfront
}  // namespace tgfx
