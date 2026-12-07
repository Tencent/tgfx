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

#pragma once

#include "GeometryProcessor.h"
#include "gpu/AAType.h"
#include "gpu/emit/UniformStruct.h"

namespace tgfx {
class ShapeInstancedGeometryProcessor : public GeometryProcessor {
 public:
  static PlacementPtr<ShapeInstancedGeometryProcessor> Make(BlockAllocator* allocator, int width,
                                                            int height, AAType aa, bool hasColors,
                                                            const Matrix& uvMatrix,
                                                            const Matrix& viewMatrix);

  std::string name() const override {
    return "ShapeInstancedGeometryProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  friend class BlockAllocator;

  ShapeInstancedGeometryProcessor(int width, int height, AAType aa, bool hasColors,
                                  const Matrix& uvMatrix, const Matrix& viewMatrix);

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  Attribute position = {};
  Attribute coverage = {};
  Attribute offset = {};
  Attribute instanceColor = {};

  int width = 1;
  int height = 1;
  AAType aa = AAType::None;
  bool hasColors = false;
  Matrix uvMatrix = {};
  Matrix viewMatrix = {};

 public:
  void emitCode(EmitArgs& args) const override;

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData,
               FPCoordTransformIter* transformIter) const override;

 private:
  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_VERTEX_UNIFORM_STRUCT(FVertexParameters,
                            (Float3x3, UVMatrix),
                            (Float3x3, ViewMatrix))
  // clang-format on
};
}  // namespace tgfx
