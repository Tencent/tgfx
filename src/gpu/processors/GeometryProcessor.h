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

#include <optional>
#include <vector>
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ShaderVar.h"
#include "gpu/UniformData.h"
#include "gpu/VaryingHandler.h"
#include "gpu/VertexShaderBuilder.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/Processor.h"
#include "tgfx/gpu/Attribute.h"
#include "tgfx/gpu/Texture.h"

namespace tgfx {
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

  void computeProcessorKey(Context* context, BytesKey* bytesKey) const override;

  class FPCoordTransformHandler {
   public:
    FPCoordTransformHandler(const ProgramInfo* programInfo,
                            std::vector<FragmentProcessor::TransformedCoord>* transformedCoordVars)
        : iter(programInfo), transformedCoordVars(transformedCoordVars) {
    }

    const CoordTransform* nextCoordTransform() {
      return iter.next();
    }

    void specifyCoordsForCurrCoordTransform(const std::string& name, SLType type,
                                            std::string subset) {
      transformedCoordVars->emplace_back(name, type, std::move(subset));
    }

   private:
    FragmentProcessor::CoordTransformIter iter;
    std::vector<FragmentProcessor::TransformedCoord>* transformedCoordVars;
  };

  struct EmitArgs {
    EmitArgs(VertexShaderBuilder* vertBuilder, FragmentShaderBuilder* fragBuilder,
             VaryingHandler* varyingHandler, UniformHandler* uniformHandler, const ShaderCaps* caps,
             std::string outputColor, std::string outputCoverage,
             FPCoordTransformHandler* transformHandler)
        : vertBuilder(vertBuilder), fragBuilder(fragBuilder), varyingHandler(varyingHandler),
          uniformHandler(uniformHandler), caps(caps), outputColor(std::move(outputColor)),
          outputCoverage(std::move(outputCoverage)), fpCoordTransformHandler(transformHandler) {
    }
    VertexShaderBuilder* vertBuilder;
    FragmentShaderBuilder* fragBuilder;
    VaryingHandler* varyingHandler;
    UniformHandler* uniformHandler;
    const ShaderCaps* caps;
    const std::string outputColor;
    const std::string outputCoverage;
    FPCoordTransformHandler* fpCoordTransformHandler;
  };

  virtual void emitCode(EmitArgs&) const = 0;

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

  void setVertexAttributes(const Attribute* attrs, int attrCount);

  void setInstanceAttributes(const Attribute* attrs, int attrCount);

  /**
   * A helper to upload coord transform matrices in setData().
   */
  void setTransformDataHelper(const Matrix& uvMatrix, UniformData* uniformData,
                              FPCoordTransformIter* transformIter) const;

  /**
   * Emit transformed uv coords from the vertex shader as a uniform matrix and varying per
   * coord-transform. uvCoordsVar must be a 2-component vector.
   */
  void emitTransforms(EmitArgs& args, VertexShaderBuilder* vertexBuilder,
                      VaryingHandler* varyingHandler, UniformHandler* uniformHandler,
                      const ShaderVar& uvCoordsVar) const;

 private:
  virtual void onComputeProcessorKey(BytesKey*) const {
  }

  virtual std::shared_ptr<Texture> onTextureAt(size_t) const {
    return nullptr;
  }

  virtual SamplerState onSamplerStateAt(size_t) const {
    return {};
  }

  /**
   * Returns whether this geometry processor can emit and upload Strict subset data for coord
   * transforms. Currently only GLSLQuadPerEdgeAAGeometryProcessor with a subset attribute does.
   */
  virtual bool supportsStrictSubset() const {
    return false;
  }

  /**
   * Emits the per-transform fragment varying for a Strict subset rect in the same coordinate space
   * as the transformed coord varying. Returns the fragment varying name, or std::nullopt if
   * unsupported. Called before the transformed coord is registered.
   */
  virtual std::optional<std::string> onEmitSubset(EmitArgs& /*args*/,
                                                  const std::string& /*transformUniformName*/,
                                                  bool /*hasPerspective*/, int /*index*/) const {
    return std::nullopt;
  }

  /**
   * Uploads uniforms used by onEmitSubset() for a Strict transform. Called from
   * setTransformDataHelper() after the transform matrix uniform is set.
   */
  virtual void onSetSubsetData(UniformData* /*uniformData*/,
                               const CoordTransform* /*coordTransform*/, int /*index*/) const {
  }

  std::vector<Attribute> attributes = {};
  std::vector<Attribute> _instanceAttributes = {};
  size_t textureSamplerCount = 0;
};
}  // namespace tgfx
