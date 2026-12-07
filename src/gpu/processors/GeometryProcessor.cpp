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

#include "GeometryProcessor.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/processors/CoordinateBinder.h"

namespace tgfx {

void GeometryProcessor::computeProcessorKey(Context*, BytesKey* bytesKey) const {
  bytesKey->write(classID());
  bytesKey->write(static_cast<uint32_t>(hasUVPerspective() ? 1 : 0));
  onComputeProcessorKey(bytesKey);
  for (auto& attribute : attributes) {
    if (!attribute.empty()) {
      bytesKey->write(static_cast<uint32_t>(attribute.format()));
    }
  }
  for (auto& attribute : _instanceAttributes) {
    if (!attribute.empty()) {
      bytesKey->write(static_cast<uint32_t>(attribute.format()));
    }
  }
}

void GeometryProcessor::setVertexAttributes(const Attribute* attrs, int attrCount) {
  for (int i = 0; i < attrCount; ++i) {
    auto& attribute = attrs[i];
    if (!attribute.empty()) {
      attributes.push_back(attribute);
    }
  }
}

void GeometryProcessor::setInstanceAttributes(const Attribute* attrs, int attrCount) {
  for (int i = 0; i < attrCount; ++i) {
    auto& attribute = attrs[i];
    if (!attribute.empty()) {
      _instanceAttributes.push_back(attribute);
    }
  }
}

void GeometryProcessor::setTransformDataHelper(const Matrix& uvMatrix, UniformData* uniformData,
                                               FPCoordTransformIter* transformIter) const {
  int i = 0;
  while (const CoordTransform* coordTransform = transformIter->next()) {
    uniformData->setData(CoordinateBinder::MatrixUniformName(static_cast<size_t>(i)),
                         CoordinateBinder::CombinedMatrix(*coordTransform, uvMatrix));
    onSetTransformData(uniformData, coordTransform, i);
    ++i;
  }
}

void GeometryProcessor::emitTransforms(EmitArgs& args, Value<Float2> source) const {
  size_t index = 0;
  auto transformHandler = args.fpCoordTransformHandler;
  while (const CoordTransform* coordTransform = transformHandler->nextCoordTransform()) {
    const auto matrix = CoordinateBinder::MatrixUniform(args.irBuilder, index);
    // The final UV transform combines GP's uvMatrix and FP's coordTransform->getTotalMatrix().
    // We use coordTransform->matrix here because getTotalMatrix() preserves its perspective property.
    const bool hasPerspective =
        CoordinateBinder::HasPerspective(hasUVPerspective(), *coordTransform);
    const auto varyingName = CoordinateBinder::VaryingName(index);
    const auto declaredName = args.ctx.declaredName(varyingName);
    // For perspective: pass vec3 directly, division happens in fragment shader.
    // For non-perspective: compute vec2 directly as an optimization.
    const auto position = args.ctx.vec3(source, args.ctx.constant(1.0f));
    const auto transformed = matrix * position;
    if (hasPerspective) {
      const auto varying = args.ctx.perspVarying(varyingName);
      args.fpCoordTransformHandler->specifyCoordsForCurrCoordTransform(declaredName, SLType::Float3,
                                                                       ValueAccess::Id(varying));
      args.irBuilder->StoreVarying({ValueAccess::Id(varying), ""}, ValueAccess::Id(transformed));
    } else {
      const auto varying = args.ctx.affineVarying(varyingName);
      args.fpCoordTransformHandler->specifyCoordsForCurrCoordTransform(declaredName, SLType::Float2,
                                                                       ValueAccess::Id(varying));
      args.irBuilder->StoreVarying({ValueAccess::Id(varying), ""},
                                   ValueAccess::Id(transformed.xy()));
    }
    onEmitTransform(args, matrix, hasPerspective, index);
    ++index;
  }
}

void GeometryProcessor::emitPositionIR(EmitArgs& args, const ShaderVar& position) const {
  auto& ctx = args.ctx;
  if (ctx.ir == nullptr) {
    return;
  }
  // A position attribute may carry a coverage channel, and the viewport mapping reads its xy.
  const auto positionValue = ctx.coordAttribute(position);
  const auto rtAdjust = ctx.uniform4(RTAdjustName);
  if (!positionValue.valid() || !rtAdjust.valid()) {
    return;
  }
  const auto shifted =
      positionValue * rtAdjust.Select<Float2>("xz") + rtAdjust.Select<Float2>("yw");
  ctx.position(ctx.vec4(shifted, ctx.constant(0.0f), ctx.constant(1.0f)));
}

void GeometryProcessor::emitVaryingIR(EmitArgs& args, const Varying& varying,
                                      const ShaderVar& source) const {
  args.ctx.varyingFrom(varying, source);
}

}  // namespace tgfx
