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

#include "GLSLConicGradientLayout.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/ConicGradientOp.h"

namespace tgfx {
PlacementPtr<ConicGradientLayout> ConicGradientLayout::Make(BlockAllocator* allocator,
                                                            Matrix matrix, float bias,
                                                            float scale) {
  return allocator->make<GLSLConicGradientLayout>(matrix, bias, scale);
}

GLSLConicGradientLayout::GLSLConicGradientLayout(Matrix matrix, float bias, float scale)
    : ConicGradientLayout(matrix, bias, scale) {
}

void GLSLConicGradientLayout::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  // The IR route: the angle position through the shared function, splatted to vec4.
  if (args.outputValue != INVALID_VALUE_ID) {
    auto ir = args.irBuilder;
    const auto coord =
        Value<HighpFloat2>::Make(ir, fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]));
    const auto t =
        ConicGradientOp::Emit(ir, coord, FragmentUniform<Float1>(ir, ConicGradientOp::bias),
                              FragmentUniform<Float1>(ir, ConicGradientOp::scale));
    const auto one = ir->CreateConstant(1.0f);
    const auto zero = ir->CreateConstant(0.0f);
    const auto position = ir->CreateConstruct(SLType::Float4, {t.id(), one, zero, zero});
    ir->StoreOutput(args.outputValue, position);
  }
}

void GLSLConicGradientLayout::onSetData(UniformData* /*vertexUniformData*/,
                                        UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(ConicGradientOp::bias, bias);
  fragmentUniformData->setData(ConicGradientOp::scale, scale);
}
}  // namespace tgfx
