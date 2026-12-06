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

#include <optional>
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/DualIntervalGradientColorizer.h"
#include "tgfx/core/Color.h"

namespace tgfx {
class GLSLDualIntervalGradientColorizer : public DualIntervalGradientColorizer {
 public:
  GLSLDualIntervalGradientColorizer(Color scale01, Color bias01, Color scale23, Color bias23,
                                    float threshold);

  void emitCode(EmitArgs& args) const override;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, scale01),
                      (Float4, bias01),
                      (Float4, scale23),
                      (Float4, bias23),
                      (Float1, threshold))
  // clang-format on
};
}  // namespace tgfx
