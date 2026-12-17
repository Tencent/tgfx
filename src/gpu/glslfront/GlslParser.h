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

#include <string>
#include <vector>
#include "gpu/glslfront/GlslAst.h"
#include "gpu/glslfront/GlslLexer.h"

namespace tgfx {
namespace glslfront {

/// Parses one token stream into a module. The parser accepts the whole ES 3.00 statement and
/// expression grammar it can name and leaves the subset decision to the lowerer, so a construct the
/// runtime cannot lower is reported with the source position the author wrote instead of a parse
/// error that names a rule.
bool ParseModule(const std::vector<Token>& tokens, Module* module, std::string* error);

}  // namespace glslfront
}  // namespace tgfx
