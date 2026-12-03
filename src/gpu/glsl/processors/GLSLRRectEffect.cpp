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
#include "core/utils/Log.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"
#include "gpu/ops/RRectCoverageOp.h"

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
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  auto ir = args.irBuilder;
  const auto fragCoordXY = FragCoordXY(ir);
  const auto result =
      RRectCoverageOp::Emit(ir, Value<Float4>::Make(ir, args.inputValue),
                            Value<Float2>::Make(ir, fragCoordXY),
                            FragmentUniform<Float4>(ir, RRectCoverageOp::rect),
                            FragmentUniform<Float4>(ir, RRectCoverageOp::radiiX),
                            FragmentUniform<Float4>(ir, RRectCoverageOp::radiiY),
                            FragmentUniform<Float1>(ir, RRectCoverageOp::antiAlias),
                            FragmentUniform<Float3x3>(ir, RRectCoverageOp::deviceToLocal))
          .id();
  args.irBuilder->StoreOutput(args.outputValue, result);
}

void GLSLRRectEffect::onSetData(UniformData*, UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(
      RRectCoverageOp::rect,
      std::array<float, 4>{localRect.left, localRect.top, localRect.right, localRect.bottom});
  // Pack the per-corner radii into two vec4 members in [TL, TR, BR, BL] order to match the
  // shader.
  fragmentUniformData->setData(
      RRectCoverageOp::radiiX,
      std::array<float, 4>{radii[0].x, radii[1].x, radii[2].x, radii[3].x});
  fragmentUniformData->setData(
      RRectCoverageOp::radiiY,
      std::array<float, 4>{radii[0].y, radii[1].y, radii[2].y, radii[3].y});
  fragmentUniformData->setData(RRectCoverageOp::antiAlias, antiAlias ? 1.0f : 0.0f);
  fragmentUniformData->setData(RRectCoverageOp::deviceToLocal,
                               needTransform() ? deviceToLocal() : Matrix::I());
}

}  // namespace tgfx
