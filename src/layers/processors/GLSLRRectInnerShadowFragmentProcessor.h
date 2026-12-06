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
#include "layers/processors/RRectInnerShadowFragmentProcessor.h"

namespace tgfx {
class GLSLRRectInnerShadowFragmentProcessor : public RRectInnerShadowFragmentProcessor {
 public:
  GLSLRRectInnerShadowFragmentProcessor(const Point& shadowHalfSize,
                                        const Point& shadowCornerRadius,
                                        const Point& maskHalfOverSigma,
                                        const Point& maskCornerOverSigma, PMColor color,
                                        const Matrix& shadowCoordMatrix,
                                        const Matrix& maskCoordMatrix, int quadratureCount);

  void emitCode(EmitArgs& args) const override;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float2, MaskHalfOverSigma),
                      (Float2, MaskCornerOverSigma),
                      (Float2, ShadowHalfSize),
                      (Float2, ShadowCornerRadius),
                      (Float4, Color))
  // clang-format on
};
}  // namespace tgfx
