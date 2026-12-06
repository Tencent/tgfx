/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/AtlasTextGeometryProcessor.h"

namespace tgfx {
class GLSLAtlasTextGeometryProcessor : public AtlasTextGeometryProcessor {
 public:
  GLSLAtlasTextGeometryProcessor(std::shared_ptr<TextureProxy> textureProxy, AAType aa,
                                 std::optional<PMColor> commonColor,
                                 const SamplingOptions& sampling);
  void emitCode(EmitArgs&) const override;

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData,
               FPCoordTransformIter* coordTransformIter) const override;

 private:
  std::string atlasSizeUniformName = "atlasSizeInv";

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_VERTEX_UNIFORM_STRUCT(FVertexParameters,
                            (Float2, atlasSizeInv))
  // clang-format on
};
}  // namespace tgfx
