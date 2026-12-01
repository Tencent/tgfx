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

  /**
   * Reads one sampler at the coordinate value. The read becomes a typed TextureSample value in the
   * IR and its id is returned. The subsets travel into the sample itself, so no clamp statement is
   * emitted here.
   */
  ValueID readTexture(SamplerHandle handle, ValueID coordValue, ValueID strictSubsetValue,
                      ValueID drawSubsetValue, bool* recorded,
                      ProgramIRBuilder* irBuilder = nullptr,
                      ValueID samplerValue = INVALID_VALUE_ID);

  void onBeforeChildProcEmitCode(const FragmentProcessor* child) const;

  void onAfterChildProcEmitCode() const;

  void declareCustomOutputColor();

  /**
   * Registers the perspective divide of a projective texture coordinate in the IR and returns the
   * resulting 2D coordinate value. A Float2 coordinate needs no division and is returned unchanged.
   */
  ValueID emitPerspTextCoord(const CoordValue& coordVar);

  /**
   * Registers the subset clamps that precede a texture read: the strict-constraint clamp when
   * extraSubset names a variable, then the draw-level subset clamp when subset names one.
   * Returns the clamped coordinate value (the input value when no clamp applies).
   */
  ValueID clampToSubsets(ValueID coordValue, ValueID strictSubset, ValueID drawSubset);

 protected:
  virtual std::string colorOutputName() = 0;

  friend class ProgramBuilder;
};
}  // namespace tgfx
