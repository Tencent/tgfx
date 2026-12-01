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

#include "GLSLRRectEffect.h"
#include "GeneratedOperators.h"
#include "core/utils/Log.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"

namespace tgfx {

PlacementPtr<RRectEffect> RRectEffect::Make(BlockAllocator* allocator, const RRect& rRect,
                                            const Matrix& matrix, bool antiAlias) {
  DEBUG_ASSERT(rRect.type() != RRect::Type::Rect);
  // The analytic AA relies on a linear device-to-local inverse map, which cannot represent a
  // perspective matrix.
  DEBUG_ASSERT(!matrix.hasPerspective());
  if (matrix.hasPerspective()) {
    return nullptr;
  }

  RRect adjustedRRect = rRect;
  Matrix deviceToLocal = Matrix::I();
  if (!matrix.isIdentity()) {
    const auto scales = matrix.getAxisScales();
    if (scales.x == 0 || scales.y == 0) {
      return nullptr;
    }
    // Bake axisScales into the rrect so the shader's local-space distance comparison
    // matches device-space half-pixel AA semantics.
    adjustedRRect.scale(scales.x, scales.y);
    Matrix adjustedMatrix = matrix;
    adjustedMatrix.preScale(1.0f / scales.x, 1.0f / scales.y);
    if (!adjustedMatrix.invert(&deviceToLocal)) {
      return nullptr;
    }
  }
  return allocator->make<GLSLRRectEffect>(adjustedRRect.rect(), adjustedRRect.radii(),
                                          deviceToLocal, antiAlias);
}

GLSLRRectEffect::GLSLRRectEffect(const Rect& localRect, const std::array<Point, 4>& radii,
                                 const Matrix& deviceToLocal, bool antiAlias)
    : RRectEffect(localRect, radii, deviceToLocal, antiAlias) {
}

void GLSLRRectEffect::emitCode(EmitArgs& args) const {
  if (args.inputValue == INVALID_VALUE_ID ||
      args.outputValue == INVALID_VALUE_ID) {
    return;
  }
  auto ir = args.irBuilder;
  const auto fragCoordValue = ir->CreateBuiltin(IRBuiltin::FragCoord, SLType::Float4);
  const auto fragCoordXY = ir->CreateSwizzle(fragCoordValue, SLType::Float2, "xy");
  const auto stage = ShaderStage::Fragment;
  const auto rectValue = ir->AddOpUniform("rect", SLType::Float4, stage);
  const auto radiiXValue = ir->AddOpUniform("radiiX", SLType::Float4, stage);
  const auto radiiYValue = ir->AddOpUniform("radiiY", SLType::Float4, stage);
  const auto antiAliasValue = ir->AddOpUniform("antiAlias", SLType::Float, stage);
  const auto deviceToLocalValue = ir->AddOpUniform("deviceToLocal", SLType::Float3x3, stage);
  const auto result = RRectCoverageOp::Emit(ir, args.inputValue, fragCoordXY, rectValue,
                                            radiiXValue, radiiYValue, antiAliasValue,
                                            deviceToLocalValue);
  args.irBuilder->StoreOutput(args.outputValue, result);
}

void GLSLRRectEffect::onSetData(UniformData*, UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(
      "rect", std::array<float, 4>{localRect.left, localRect.top, localRect.right,
                                    localRect.bottom});
  // Pack the per-corner radii into two vec4 members in [TL, TR, BR, BL] order to match the
  // shader.
  fragmentUniformData->setData(
      "radiiX", std::array<float, 4>{radii[0].x, radii[1].x, radii[2].x, radii[3].x});
  fragmentUniformData->setData(
      "radiiY", std::array<float, 4>{radii[0].y, radii[1].y, radii[2].y, radii[3].y});
  fragmentUniformData->setData("antiAlias", antiAlias ? 1.0f : 0.0f);
  fragmentUniformData->setData("deviceToLocal", needTransform() ? deviceToLocal() : Matrix::I());
}

}  // namespace tgfx
