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
#include <algorithm>
#include "gpu/ShaderBindingContract.h"
#include "gpu/processors/CoordinateBinder.h"
#include "gpu/resources/TextureView.h"

namespace tgfx {

void GeometryProcessor::computeGeometryKey(BytesKey* bytesKey, bool hasFragmentProcessors) const {
  bytesKey->write(classID());
  // Only fragment coordinate transforms consume the UV perspective flag.
  bytesKey->write(static_cast<uint32_t>(hasFragmentProcessors && hasUVPerspective()));
  onComputeProcessorKey(bytesKey);
  // Texture targets and channel mappings affect sampling even with identical processor flags.
  const auto samplerCount = numTextureSamplers();
  bytesKey->write(static_cast<uint32_t>(samplerCount));
  for (size_t i = 0; i < samplerCount; ++i) {
    auto texture = textureAt(i);
    if (texture != nullptr) {
      TextureView::ComputeTextureKey(texture, bytesKey);
    } else {
      bytesKey->write(0u);
    }
  }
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

static bool HasAttribute(const Attribute* attr) {
  return attr && !attr->empty();
}

static void AppendAttributes(std::vector<Attribute>& attributes,
                             std::initializer_list<const Attribute*> attrs) {
  auto count = std::count_if(attrs.begin(), attrs.end(), HasAttribute);
  attributes.reserve(attributes.size() + static_cast<size_t>(count));
  for (auto attr : attrs) {
    if (HasAttribute(attr)) {
      attributes.push_back(*attr);
    }
  }
}

void GeometryProcessor::setVertexAttributes(std::initializer_list<const Attribute*> attrs) {
  AppendAttributes(attributes, attrs);
}

void GeometryProcessor::setInstanceAttributes(std::initializer_list<const Attribute*> attrs) {
  AppendAttributes(_instanceAttributes, attrs);
}

void GeometryProcessor::setTransformDataHelper(const Matrix& uvMatrix, UniformData* uniformData,
                                               FPCoordTransformIter* transformIter) const {
  size_t i = 0;
  while (const CoordTransform* coordTransform = transformIter->next()) {
    uniformData->setData(CoordinateBinder::MatrixUniformName(i),
                         CoordinateBinder::CombinedMatrix(*coordTransform, uvMatrix));
    if (coordTransform->constraint == SrcRectConstraint::Strict) {
      onSetSubsetData(uniformData, coordTransform, i);
    }
    ++i;
  }
}

void GeometryProcessor::emitTransforms(EmitArgs& args, Value<Float2> source) const {
  size_t index = 0;
  while (const CoordTransform* coordTransform = args.coordTransforms.next()) {
    const auto matrix =
        args.ctx.vertexUniform<Float3x3>(CoordinateBinder::MatrixUniformName(index));
    // The final UV transform combines GP's uvMatrix and FP's coordTransform->getTotalMatrix().
    // We use coordTransform->matrix here because getTotalMatrix() preserves its perspective property.
    const bool hasPerspective =
        CoordinateBinder::HasPerspective(hasUVPerspective(), *coordTransform);
    Value<Float4> bounds = {};
    if (coordTransform->constraint == SrcRectConstraint::Strict) {
      bounds = onEmitSubset(args, matrix, hasPerspective, index);
      if (!bounds.valid()) {
        args.ctx.fail("a strict texture transform requires source bounds");
        return;
      }
    }
    const auto varyingName = CoordinateBinder::VaryingName(index);
    const auto declaredName = args.ctx.MangleName(varyingName);
    // For perspective: pass vec3 directly, division happens in fragment shader.
    // For non-perspective: compute vec2 directly as an optimization.
    const auto position = args.ctx.construct<Float3>(source, args.ctx.constant(1.0f));
    const auto transformed = matrix * position;
    if (hasPerspective) {
      const auto varying = args.ctx.varying<Float3>(varyingName);
      args.ctx.specifyCoord(declaredName, varying, bounds);
      args.ctx.storeVarying(varying, transformed);
    } else {
      const auto varying = args.ctx.varying<Float2>(varyingName);
      args.ctx.specifyCoord(declaredName, varying, bounds);
      args.ctx.storeVarying(varying, transformed.xy());
    }
    ++index;
  }
}

void GeometryProcessor::emitPositionIR(EmitArgs& args, const ShaderVar& position) const {
  auto& ctx = args.ctx;
  if (!ctx.hasBuilder()) {
    return;
  }
  // A position attribute may carry a coverage channel, and the viewport mapping reads its xy.
  const auto positionValue = ctx.coordAttribute(position);
  const auto rtAdjust = ctx.uniform<Float4>(RTAdjustName);
  if (!positionValue.valid() || !rtAdjust.valid()) {
    return;
  }
  const auto shifted =
      positionValue * rtAdjust.Select<Float2>("xz") + rtAdjust.Select<Float2>("yw");
  ctx.position(ctx.construct<Float4>(shifted, ctx.constant(0.0f), ctx.constant(1.0f)));
}

}  // namespace tgfx
