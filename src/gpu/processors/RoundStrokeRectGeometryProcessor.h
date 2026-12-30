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

namespace tgfx {
class RoundStrokeRectGeometryProcessor : public GeometryProcessor {
 public:
  static PlacementPtr<RoundStrokeRectGeometryProcessor> Make(BlockAllocator* allocator,
                                                             AAType aaType,
                                                             std::optional<PMColor> commonColor,
                                                             std::optional<Matrix> uvMatrix);

  std::string name() const override {
    return "RoundStrokeRectGeometryProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  friend class BlockAllocator;
  RoundStrokeRectGeometryProcessor(AAType aa, std::optional<PMColor> commonColor,
                                   std::optional<Matrix> uvMatrix);
  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  bool hasUVPerspective() const override {
    return uvMatrix.has_value() && (uvMatrix->getType() & Matrix::PerspectiveMask) != 0;
  }

  Attribute inPosition;
  Attribute inCoverage;
  Attribute inEllipseOffset;
  Attribute inEllipseRadii;
  Attribute inUVCoord;
  Attribute inColor;

  AAType aaType = AAType::None;
  std::optional<PMColor> commonColor = std::nullopt;
  std::optional<Matrix> uvMatrix = std::nullopt;

 public:
  Result emitCode(EmitArgs&) const override;

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData,
               FPCoordTransformIter* coordTransformIter) const override;

 private:
  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout. The color is declared only for a common color.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FFragmentParameters,
                      (Float4, Color))
  // clang-format on
};
}  // namespace tgfx
