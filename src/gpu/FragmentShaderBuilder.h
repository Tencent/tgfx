/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "ShaderBuilder.h"
#include "ShaderVar.h"
#include "gpu/ir/CoordValue.h"

namespace tgfx {
class FragmentProcessor;
class ProgramIRBuilder;

static constexpr char CUSTOM_COLOR_OUTPUT_NAME[] = "tgfx_FragColor";

class FragmentShaderBuilder : public ShaderBuilder {
 public:
  explicit FragmentShaderBuilder(ProgramBuilder* program);

  /// Emits the GL extension the destination-color fetch needs; the following output declaration
  /// turns inout for the same programs. Called by the program builder once the IR is complete.
  void enableFramebufferFetch(const std::string& extensionName) {
    addFeature(PrivateFeature::FramebufferFetch, extensionName);
  }

  void onBeforeChildProcEmitCode(const FragmentProcessor* child) const;

  void onAfterChildProcEmitCode() const;

  void declareCustomOutputColor();

  /// The name the fragment stage declares its color output under.
  std::string colorOutputName() const {
    return CUSTOM_COLOR_OUTPUT_NAME;
  }

 private:
  friend class ProgramBuilder;
};
}  // namespace tgfx
