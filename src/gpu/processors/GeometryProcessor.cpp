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
#include "gpu/emit/CoordinateBinder.h"
#include "gpu/ir/ProgramIRBuilder.h"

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

void GeometryProcessor::emitTransforms(EmitArgs& args, VertexShaderBuilder* vertexBuilder,
                                       VaryingHandler* varyingHandler,
                                       const ShaderVar& uvCoordsVar) const {
  (void)vertexBuilder;
  int i = 0;
  auto transformHandler = args.fpCoordTransformHandler;
  while (const CoordTransform* coordTransform = transformHandler->nextCoordTransform()) {
    const auto uniValue = CoordinateBinder::MatrixUniform(args.irBuilder, static_cast<size_t>(i));
    // The final UV transform combines GP's uvMatrix and FP's coordTransform->getTotalMatrix().
    // We use coordTransform->matrix here because getTotalMatrix() preserves its perspective property.
    const bool hasPerspective =
        CoordinateBinder::HasPerspective(hasUVPerspective(), *coordTransform);
    const SLType varyingType = CoordinateBinder::VaryingType(hasPerspective);
    auto varying = varyingHandler->addVarying(CoordinateBinder::VaryingName(static_cast<size_t>(i)),
                                              varyingType);
    transformHandler->specifyCoordsForCurrCoordTransform(varying.name(), varyingType,
                                                         varying.value());
    // For perspective: pass vec3 directly, division happens in fragment shader.
    // For non-perspective: compute vec2 directly as an optimization.
    {

      auto source = args.irBuilder->FindAttribute(uvCoordsVar.name());
      if (source == INVALID_VALUE_ID) {
        // The coordinate is not a declared attribute: the shader builder registers it as a local
        // or a varying input under this name. Reuse that value; minting a twin would print a name
        // nothing ever writes.
        const auto* existing = args.irBuilder->FindValue(uvCoordsVar.name());
        source = existing != nullptr
                     ? existing->id
                     : args.irBuilder->CreateValue(uvCoordsVar.type(), Precision::High,
                                                   IRValueKind::Local, uvCoordsVar.name());
      }
      const auto matrix = uniValue;
      const auto one = args.irBuilder->CreateConstant(1.0f);
      const auto position = args.irBuilder->CreateConstruct(SLType::Float3, {source, one});
      const auto transformed = args.irBuilder->CreateBinary(IRBinaryOp::Mul, matrix, position);
      const auto coord =
          hasPerspective ? transformed : args.irBuilder->CreateSwizzle(transformed, "xy");
      args.irBuilder->StoreVarying({varying.value(), ""}, coord);
    }
    onEmitTransform(args, vertexBuilder, varyingHandler, uniValue, hasPerspective, i);
    ++i;
  }
}

void GeometryProcessor::emitPositionIR(EmitArgs& args, const ShaderVar& position) const {
  auto ir = args.irBuilder;
  if (ir == nullptr) {
    return;
  }
  auto positionValue = ir->FindAttribute(position.name());
  if (positionValue == INVALID_VALUE_ID) {
    ir->MarkFailed("the position '" + position.name() + "' is not a declared attribute");
    return;
  }
  if (position.type() != SLType::Float2) {
    positionValue = ir->CreateSwizzle(positionValue, "xy");
  }
  const auto rtAdjust = ir->FindUniform(RTAdjustName);
  if (rtAdjust == INVALID_VALUE_ID) {
    ir->MarkFailed("the RTAdjust uniform is not declared");
    return;
  }
  const auto adjustXZ = ir->CreateSwizzle(rtAdjust, "xz");
  const auto adjustYW = ir->CreateSwizzle(rtAdjust, "yw");
  const auto scaled = ir->CreateBinary(IRBinaryOp::Mul, positionValue, adjustXZ);
  const auto shifted = ir->CreateBinary(IRBinaryOp::Add, scaled, adjustYW);
  const auto zero = ir->CreateConstant(0.0f);
  const auto one = ir->CreateConstant(1.0f);
  const auto position4 = ir->CreateConstruct(SLType::Float4, {shifted, zero, one});
  const auto output =
      ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "gl_Position");
  ir->MarkStageRole(output, IRStageRole::VertexPosition);
  ir->StoreOutput(output, position4);
}

void GeometryProcessor::emitVaryingIR(EmitArgs& args, const Varying& varying,
                                      const ShaderVar& source) const {
  auto ir = args.irBuilder;
  if (ir == nullptr) {
    return;
  }
  const auto sourceValue = ir->FindAttribute(source.name());
  if (sourceValue == INVALID_VALUE_ID) {
    ir->MarkFailed("the varying source '" + source.name() + "' is not a declared attribute");
    return;
  }
  ir->StoreVarying({varying.value(), ""}, sourceValue);
}

}  // namespace tgfx
