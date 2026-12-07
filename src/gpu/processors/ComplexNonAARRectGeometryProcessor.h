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

#include <optional>
#include "GeometryProcessor.h"
#include "gpu/emit/UniformStruct.h"

namespace tgfx {
/**
 * ComplexNonAARRectGeometryProcessor renders round rectangles without antialiasing, supporting
 * per-corner independent radii. It evaluates the round rect shape in the fragment shader using
 * local coordinates. Supports both fill and stroke modes.
 */
class ComplexNonAARRectGeometryProcessor : public GeometryProcessor {
 public:
  static PlacementPtr<ComplexNonAARRectGeometryProcessor> Make(BlockAllocator* allocator, int width,
                                                               int height, bool stroke,
                                                               std::optional<PMColor> commonColor);

  std::string name() const override {
    return "ComplexNonAARRectGeometryProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  friend class BlockAllocator;

  ComplexNonAARRectGeometryProcessor(int width, int height, bool stroke,
                                     std::optional<PMColor> commonColor);

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  // Vertex attributes - declared in the same order as vertex data layout.
  Attribute inPosition;     // position (2 floats)
  Attribute inLocalCoord;   // local coordinates (2 floats)
  Attribute inXRadii;       // per-corner x radii [TL, TR, BR, BL] (4 floats)
  Attribute inYRadii;       // per-corner y radii [TL, TR, BR, BL] (4 floats)
  Attribute inRectBounds;   // rect bounds: left, top, right, bottom (4 floats)
  Attribute inColor;        // optional color (4 bytes as UByte4Normalized)
  Attribute inStrokeWidth;  // half stroke width (2 floats, stroke only)

  int width = 1;
  int height = 1;
  bool stroke = false;
  std::optional<PMColor> commonColor = std::nullopt;

 public:
  void emitCode(EmitArgs& args) const override;

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData,
               FPCoordTransformIter* transformIter) const override;

 private:
  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout. The color is declared only for a common color.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FFragmentParameters,
                      (Float4, Color))
  // clang-format on
};
}  // namespace tgfx
