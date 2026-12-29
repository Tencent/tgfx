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

#pragma once

#include <initializer_list>
#include <vector>
#include "gpu/emit/ShaderCtx.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/Processor.h"
#include "tgfx/gpu/Attribute.h"
#include "tgfx/gpu/Texture.h"

namespace tgfx {
// The subclasses include the stages they emit into; this header only names them, so it stays off
// the builder headers' include graph.
struct CoordTransform;
class ProgramBuilder;
class ShaderVar;
class UniformData;
class Varying;

// Geometry processors are created during encoding. Their draw op registers dependencies
// in prepare() and passes the resolved resources to the processor.
class GeometryProcessor : public Processor {
 public:
  // Use only for easy-to-use aliases.
  using FPCoordTransformIter = FragmentProcessor::CoordTransformIter;

  const std::vector<Attribute>& vertexAttributes() const {
    return attributes;
  }

  const std::vector<Attribute>& instanceAttributes() const {
    return _instanceAttributes;
  }

  void computeProcessorKey(Context*, BytesKey* bytesKey) const override {
    computeGeometryKey(bytesKey, true);
  }

  void computeGeometryKey(BytesKey* bytesKey, bool hasFragmentProcessors) const;

  struct EmitArgs {
    explicit EmitArgs(const ProgramInfo* programInfo) : coordTransforms(programInfo) {
    }
    /// The one emission surface every processor kind shares: the builder, the stage's output
    /// locals, the samplers and the subset all travel through it, so a geometry processor reads
    /// and writes values without naming an id.
    ShaderCtx ctx = {};
    /// The program's coord transforms in emission order. The walk belongs to the program, not to
    /// the IR, so it stays beside the context instead of moving into it.
    FragmentProcessor::CoordTransformIter coordTransforms;
  };

  /// What a geometry processor hands the fragment stage: the color and the coverage the chain
  /// starts from. An empty value means the stage produced none, and the orchestrator applies the
  /// same defaults the text route used.
  struct Result {
    Value<Float4> color = {};
    Value<Float4> coverage = {};
  };

  virtual Result emitCode(EmitArgs&) const = 0;

  virtual void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData,
                       FPCoordTransformIter* coordTransformIter) const = 0;

  size_t numTextureSamplers() const {
    return textureSamplerCount;
  }

  std::shared_ptr<Texture> textureAt(size_t index) const {
    return onTextureAt(index);
  }

  SamplerState samplerStateAt(size_t index) const {
    return onSamplerStateAt(index);
  }

  void setTextureSamplerCount(size_t count) {
    textureSamplerCount = count;
  }

 protected:
  explicit GeometryProcessor(uint32_t classID) : Processor(classID) {
  }

  /**
   * Returns whether the uvMatrix has perspective. Subclass should override this if needed.
   */
  virtual bool hasUVPerspective() const {
    return false;
  }

  /// Registers the attributes the processor declares, spelled out at the call site: the list
  /// itself carries the count, so a member added to the header without a matching entry here
  /// cannot read past the declared members as an Attribute.
  void setVertexAttributes(std::initializer_list<const Attribute*> attrs);

  /// The per-instance sibling of setVertexAttributes, same list form for the same reason.
  void setInstanceAttributes(std::initializer_list<const Attribute*> attrs);

  /**
   * A helper to upload coord transform matrices in setData().
   */
  void setTransformDataHelper(const Matrix& uvMatrix, UniformData* uniformData,
                              FPCoordTransformIter* transformIter) const;

  /**
   * Emit transformed uv coords from the vertex shader as a uniform matrix and varying per
   * coord-transform.
   * @param source The 2-component coordinate the transforms read. A caller passes the attribute's
   * value or a local it declared itself; the walk never resolves a name to find one.
   */
  void emitTransforms(EmitArgs& args, Value<Float2> source) const;

  /**
   * The IR side of storePosition(): gl_Position = vec4(position.xy * rtAdjust.xz + rtAdjust.yw,
   * 0, 1). The caller must run in the vertex stage; the RTAdjust uniform is declared by the
   * program builder before the processors.
   * @param position The position attribute the vertex stage stores.
   */
  void emitPositionIR(EmitArgs& args, const ShaderVar& position) const;

 private:
  virtual void onComputeProcessorKey(BytesKey*) const {
  }

  virtual std::shared_ptr<Texture> onTextureAt(size_t) const {
    return nullptr;
  }

  virtual SamplerState onSamplerStateAt(size_t) const {
    return {};
  }

  /// Strict texture transforms carry a flat varying with the transformed source bounds.
  virtual Value<Float4> onEmitSubset(EmitArgs&, Value<Float3x3>, bool, size_t) const {
    return {};
  }

  virtual void onSetSubsetData(UniformData*, const CoordTransform*, size_t) const {
  }

  std::vector<Attribute> attributes = {};
  std::vector<Attribute> _instanceAttributes = {};
  size_t textureSamplerCount = 0;
};
}  // namespace tgfx
