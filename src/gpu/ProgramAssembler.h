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

#include <string>
#include "gpu/printers/TextDialect.h"

namespace tgfx {
class ProgramBuilder;

/**
 * The first half of the text route: pulls the operator sources the program calls and prints both
 * stage bodies. The dialect decides which stage embeds the library and how the bodies read; the
 * backend owns only the stage shells and the module/pipeline creation.
 */
class ProgramAssembler {
 public:
  explicit ProgramAssembler(ProgramBuilder* builder);

  /**
   * Assembles both stage bodies and the library text. The library text carries the operator
   * sources in the dialect's language: the fragment stage's functions when the dialect keeps the
   * library fragment-only, or one embedded text for both stages otherwise. Returns false when a
   * called operator is missing from the bundle or the bodies cannot be printed.
   * @param vertexBody The printed vertex statements, without an entry point.
   * @param fragmentBody The printed fragment statements, without an entry point.
   * @param functions The operator library text the stage shells embed.
   */
  bool assemble(const TextDialect& dialect, std::string* vertexBody, std::string* fragmentBody,
                std::string* functions);

 private:
  ProgramBuilder* builder = nullptr;
};
}  // namespace tgfx
