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
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/RRectEffect.h"

namespace tgfx {

class GLSLRRectEffect : public RRectEffect {
 public:
  GLSLRRectEffect(const Rect& localRect, const std::array<Point, 4>& radii,
                  const Matrix& deviceToLocal, bool antiAlias);

  void emitCode(EmitArgs& args) const override;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout. Declared here rather than in the .cpp so the table
  /// is unique to this processor and a test can build one.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, rect),
                      (Float4, radiiX),
                      (Float4, radiiY),
                      (Float1, antiAlias),
                      (Float3x3, deviceToLocal))
  // clang-format on
};

}  // namespace tgfx
