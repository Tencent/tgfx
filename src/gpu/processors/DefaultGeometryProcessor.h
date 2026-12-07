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

#include "GeometryProcessor.h"
#include "gpu/AAType.h"
#include "gpu/emit/UniformStruct.h"

namespace tgfx {
class DefaultGeometryProcessor : public GeometryProcessor {
 public:
  static PlacementPtr<DefaultGeometryProcessor> Make(BlockAllocator* allocator, PMColor color,
                                                     int width, int height, AAType aa,
                                                     const Matrix& viewMatrix,
                                                     const Matrix& uvMatrix);

  std::string name() const override {
    return "DefaultGeometryProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  friend class BlockAllocator;

  DefaultGeometryProcessor(PMColor color, int width, int height, AAType aa,
                           const Matrix& viewMatrix, const Matrix& uvMatrix);

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  bool hasUVPerspective() const override {
    return uvMatrix.hasPerspective();
  }

  Attribute position;
  Attribute coverage;

  PMColor color;
  int width = 1;
  int height = 1;
  AAType aa = AAType::None;
  Matrix viewMatrix = {};
  Matrix uvMatrix = {};

 public:
  void emitCode(EmitArgs& args) const override;

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData,
               FPCoordTransformIter* transformIter) const override;

 private:
  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_VERTEX_UNIFORM_STRUCT(FVertexParameters,
                            (Float3x3, Matrix))
  TGFX_UNIFORM_STRUCT(FFragmentParameters,
                      (Float4, Color))
  // clang-format on
};
}  // namespace tgfx
