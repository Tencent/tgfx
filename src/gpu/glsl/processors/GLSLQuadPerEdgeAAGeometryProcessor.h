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
#include "gpu/processors/QuadPerEdgeAAGeometryProcessor.h"

namespace tgfx {
class GLSLQuadPerEdgeAAGeometryProcessor : public QuadPerEdgeAAGeometryProcessor {
 public:
  GLSLQuadPerEdgeAAGeometryProcessor(int width, int height, AAType aa,
                                     std::optional<PMColor> commonColor,
                                     std::optional<Matrix> uvMatrix, bool hasSubset);

  void emitCode(EmitArgs& args) const override;

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData,
               FPCoordTransformIter* transformIter) const override;

 private:
  bool supportsStrictSubset() const override;

  void onSetSubsetData(UniformData* uniformData, const CoordTransform* coordTransform,
                       int index) const override;

  /**
   * The subset attribute holds the (lt, rb) corners in image space when uvCoord is empty,
   * otherwise in the same local space as uvCoord. Returns the fragment varying holding the
   * transformed min/max corners in the coord transform's output space.
   */
  std::optional<std::string> onEmitSubset(EmitArgs& args, const std::string& transformUniformName,
                                          bool hasPerspective, int index) const override;
};
}  // namespace tgfx
