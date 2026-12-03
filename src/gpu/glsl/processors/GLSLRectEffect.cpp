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

#include "GLSLRectEffect.h"
#include "GeneratedOperators.h"
#include "core/utils/Log.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"

namespace tgfx {

PlacementPtr<RectEffect> RectEffect::Make(BlockAllocator* allocator, const Rect& localRect,
                                          const Matrix& matrix, bool antiAlias) {
  // The analytic AA relies on a linear device-to-local inverse map, which cannot represent a
  // perspective matrix.
  DEBUG_ASSERT(!matrix.hasPerspective());
  if (matrix.hasPerspective()) {
    return nullptr;
  }

  Rect adjustedRect = localRect;
  Matrix deviceToLocal = Matrix::I();
  if (!matrix.isIdentity()) {
    // Decompose matrix as M = M_axisFree * diag(axisScales). Bake axisScales into the local
    // rect so the deviceToLocal matrix used at runtime preserves the device-space half-pixel
    // AA band semantics.
    const auto scales = matrix.getAxisScales();
    if (scales.x == 0 || scales.y == 0) {
      return nullptr;
    }
    adjustedRect.scale(scales.x, scales.y);
    Matrix adjustedMatrix = matrix;
    adjustedMatrix.preScale(1.0f / scales.x, 1.0f / scales.y);
    if (!adjustedMatrix.invert(&deviceToLocal)) {
      return nullptr;
    }
  }
  return allocator->make<GLSLRectEffect>(adjustedRect, deviceToLocal, antiAlias);
}

GLSLRectEffect::GLSLRectEffect(const Rect& localRect, const Matrix& deviceToLocal, bool antiAlias)
    : RectEffect(localRect, deviceToLocal, antiAlias) {
}

void GLSLRectEffect::emitCode(EmitArgs& args) const {
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  auto ir = args.irBuilder;
  const auto fragCoordValue = ir->CreateBuiltin(IRBuiltin::FragCoord);
  const auto fragCoordXY = ir->CreateSwizzle(fragCoordValue, "xy");
  const auto stage = ShaderStage::Fragment;
  const auto rectValue = ir->AddOpUniform("rect", SLType::Float4, stage);
  const auto antiAliasValue = ir->AddOpUniform("antiAlias", SLType::Float, stage);
  const auto deviceToLocalValue = ir->AddOpUniform("deviceToLocal", SLType::Float3x3, stage);
  const auto result = RectCoverageOp::Emit(ir, args.inputValue, fragCoordXY, rectValue,
                                           antiAliasValue, deviceToLocalValue);
  args.irBuilder->StoreOutput(args.outputValue, result);
}

void GLSLRectEffect::onSetData(UniformData*, UniformData* fragmentUniformData) const {
  fragmentUniformData->setData("rect", std::array<float, 4>{localRect.left, localRect.top,
                                                            localRect.right, localRect.bottom});
  fragmentUniformData->setData("antiAlias", antiAlias ? 1.0f : 0.0f);
  fragmentUniformData->setData("deviceToLocal", needTransform() ? deviceToLocal() : Matrix::I());
}

}  // namespace tgfx
