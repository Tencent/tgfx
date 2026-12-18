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

#include "SmoothRRectEffect.h"
#include <cmath>
#include "GeneratedOps.gen.h"
#include "core/RRectUtils.h"
#include "core/utils/MathExtra.h"

namespace tgfx {

void SmoothRRectEffect::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(_needTransform ? 1 : 0));
}

PlacementPtr<SmoothRRectEffect> SmoothRRectEffect::Make(BlockAllocator* allocator,
                                                        const RRect& rRect, const Matrix& matrix,
                                                        bool antiAlias) {
  DEBUG_ASSERT(rRect.smoothness() > 0.0f);
  // The analytic AA relies on a linear device-to-local inverse map, which cannot represent a
  // perspective matrix.
  DEBUG_ASSERT(!matrix.hasPerspective());
  if (matrix.hasPerspective()) {
    return nullptr;
  }
  // The shader does not handle fragments shared by two corner regions.
  if (RRectUtils::HasDiagonalCornerAxisOverlap(rRect)) {
    return nullptr;
  }

  RRect adjustedRRect = rRect;
  Matrix deviceToLocal = Matrix::I();
  if (!matrix.isIdentity()) {
    const auto scales = matrix.getAxisScales();
    if (scales.x == 0 || scales.y == 0) {
      return nullptr;
    }
    // Bake axisScales into the rrect so the shader's local-space distance comparison matches
    // device-space half-pixel AA semantics. A skew is accepted as a known visual flaw: it changes
    // the AA ramp width measured along the normals of the transformed edges.
    adjustedRRect.scale(scales.x, scales.y);
    Matrix adjustedMatrix = matrix;
    adjustedMatrix.preScale(1.0f / scales.x, 1.0f / scales.y);
    if (!adjustedMatrix.invert(&deviceToLocal)) {
      return nullptr;
    }
  }
  // AA coverage uses the fixed-iteration cubic distance solver.
  if (antiAlias) {
    // Non-Complex types have identical radii across all four corners, so only the first needs a
    // check.
    const auto& cornerRadii = adjustedRRect.radii();
    const auto cornerCount = adjustedRRect.isComplex() ? cornerRadii.size() : size_t{1};
    for (size_t i = 0; i < cornerCount; ++i) {
      if (!RRectUtils::CanEvaluateSmoothCornerAtDistance(cornerRadii[i], 0.5f)) {
        return nullptr;
      }
    }
  }
  return allocator->make<SmoothRRectEffect>(adjustedRRect.rect(), adjustedRRect.radii(),
                                            adjustedRRect.smoothness(), deviceToLocal, antiAlias);
}

Value<Float4> SmoothRRectEffect::emitCode(ShaderCtx& ctx) const {
  auto p = FParameters::declare(ctx);
  return SmoothRRectCoverageOp::Emit(ctx, ctx.input(), ctx.fragCoord(), p.rect, p.radiiX, p.radiiY,
                                     p.antiAlias, p.curveCoeffs, p.arcCoeffs, p.deviceToLocal);
}

void SmoothRRectEffect::onSetData(UniformData*, UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.rect = {rect.left, rect.top, rect.right, rect.bottom};
  // Pack the per-corner radii into two vec4 members in [TL, TR, BR, BL] order to match the shader.
  p.radiiX = {radii[0].x, radii[1].x, radii[2].x, radii[3].x};
  p.radiiY = {radii[0].y, radii[1].y, radii[2].y, radii[3].y};
  p.antiAlias = antiAlias ? 1.0f : 0.0f;
  const auto coeffs = RRectUtils::ComputeUnitSmoothCornerCoeffs(smoothness);
  p.curveCoeffs = {coeffs.start, coeffs.step, coeffs.arcOffsetAlong, coeffs.arcOffsetCross};
  // The angle the tangent turns through along C1.
  const auto turnAngle = M_PI_F * 0.25f * smoothness;
  p.arcCoeffs = {sinf(turnAngle), cosf(turnAngle), coeffs.arcHandle};
  p.deviceToLocal = needTransform() ? deviceToLocal() : Matrix::I();
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
