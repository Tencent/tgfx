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
#include "GeometryProcessor.h"
#include "gpu/AAType.h"
#include "gpu/emit/UniformStruct.h"
#include "tgfx/core/Paint.h"

namespace tgfx {
class QuadPerEdgeAAGeometryProcessor : public GeometryProcessor {
 public:
  static PlacementPtr<QuadPerEdgeAAGeometryProcessor> Make(BlockAllocator* allocator, int width,
                                                           int height, AAType aa,
                                                           std::optional<PMColor> commonColor,
                                                           std::optional<Matrix> uvMatrix,
                                                           bool hasSubset);
  std::string name() const override {
    return "QuadPerEdgeAAGeometryProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  friend class BlockAllocator;
  QuadPerEdgeAAGeometryProcessor(int width, int height, AAType aa,
                                 std::optional<PMColor> commonColor, std::optional<Matrix> uvMatrix,
                                 bool hasSubset);

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  bool hasUVPerspective() const override {
    return uvMatrix.has_value() && (uvMatrix->getType() & Matrix::PerspectiveMask) != 0;
  }

  Attribute position;  // May contain coverage as last channel
  Attribute coverage;
  Attribute uvCoord;
  Attribute color;
  Attribute subset;

  int width = 1;
  int height = 1;
  AAType aa = AAType::None;
  std::optional<PMColor> commonColor = std::nullopt;
  std::optional<Matrix> uvMatrix = std::nullopt;
  bool hasSubset = false;

 public:
  void emitCode(EmitArgs& args) const override;

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData,
               FPCoordTransformIter* transformIter) const override;

  void onSetTransformData(UniformData* uniformData, const CoordTransform* coordTransform,
                          int index) const override;

  void onEmitTransform(EmitArgs& args, VaryingHandler* varyingHandler, ValueID transformUniform,
                       bool hasPerspective, int index) const override;

 private:
  std::optional<std::string> subsetVaryingName = std::nullopt;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout. The color is declared only for a common color.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FFragmentParameters,
                      (Float4, Color))
  // clang-format on
};
}  // namespace tgfx
