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

#include "RectEffect.h"
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/UniformStruct.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float4, rect), (Float1, antiAlias), (Float3x3, deviceToLocal))

}  // namespace

// Only needTransform is keyed. The transform path adds a per-fragment matrix multiply, so a
// dedicated program that skips this for the identity case is worth the extra program. The AA branch
// adds only a bounded amount of work that does not grow with the input, so keeping antiAlias a
// runtime uniform and sharing one program across AA and non-AA draws is a better trade-off than
// doubling the program count.

void RectEffect::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(_needTransform ? 1 : 0));
}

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
  return allocator->make<RectEffect>(adjustedRect, deviceToLocal, antiAlias);
}

void RectEffect::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto p = FParameters::declare(e.ir);
  e.out(RectCoverageOp::Emit(e.ir, e.input(), e.fragCoord(), p.rect, p.antiAlias, p.deviceToLocal));
}

void RectEffect::onSetData(UniformData*, UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.rect = {localRect.left, localRect.top, localRect.right, localRect.bottom};
  p.antiAlias = antiAlias ? 1.0f : 0.0f;
  p.deviceToLocal = needTransform() ? deviceToLocal() : Matrix::I();
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
