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
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/emit/ProgramIREmit.h"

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
  auto& e = args.emit;
  // The coordinate is taken before the table is declared so the node order stays the one the inline
  // argument list produced: declaring the table first would move three uniforms ahead of it. The
  // order carries no meaning -- both are leaf declarations -- but keeping it makes the IR dump a
  // usable regression detector.
  const auto input = e.input();
  const auto coord = e.fragCoord();
  auto p = FParameters::declare(e.ir);
  e.out(RectCoverageOp::Emit(e.ir, input, coord, p.rect, p.antiAlias, p.deviceToLocal));
}

void GLSLRectEffect::onSetData(UniformData*, UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.rect = {localRect.left, localRect.top, localRect.right, localRect.bottom};
  p.antiAlias = antiAlias ? 1.0f : 0.0f;
  p.deviceToLocal = needTransform() ? deviceToLocal() : Matrix::I();
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
