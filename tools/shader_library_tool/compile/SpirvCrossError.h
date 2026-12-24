/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <exception>
#include <spirv_cross_error_handling.hpp>
#include <string>

namespace tgfx {

/// SPIRV-Cross reports translation failures by throwing. Keep that exception boundary in the
/// host adapter and return the same empty result and diagnostic as other compiler failures.
template <typename Function, typename... Args>
auto RunSpirvCross(const char* diagnostic, std::string* error, Function compile, Args&... args)
    -> decltype(compile(args...)) {
  try {
    return compile(args...);
  } catch (const spirv_cross::CompilerError& exception) {
    *error = std::string(diagnostic) + exception.what();
  } catch (const std::exception& exception) {
    *error = std::string("SPIRV-Cross: ") + exception.what();
  }
  return {};
}

}  // namespace tgfx
