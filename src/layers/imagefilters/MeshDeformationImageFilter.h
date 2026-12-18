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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <vector>
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Mesh.h"

namespace tgfx {

struct DeformTriangle {
  Point positions[3] = {};
  Point uvs[3] = {};
  Rect bounds = {};
  Rect uvBounds = {};
  Matrix uvToPosition = Matrix::I();
  Matrix positionToUV = Matrix::I();
};

class MeshDeformationData {
 public:
  static std::shared_ptr<const MeshDeformationData> Make(const std::shared_ptr<Mesh>& mesh);

  std::vector<DeformTriangle> triangles = {};
};

Rect MapForwardBounds(const MeshDeformationData& data, const Rect& srcRect);
Rect MapReverseBounds(const MeshDeformationData& data, const Rect& dstRect);

class MeshDeformationImageFilter : public ImageFilter {
 public:
  MeshDeformationImageFilter(std::shared_ptr<Mesh> mesh,
                             std::shared_ptr<const MeshDeformationData> data, float scale,
                             const Point& inputOrigin);

 protected:
  Type type() const override {
    return Type::Runtime;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection mapDirection) const override;

  std::shared_ptr<TextureProxy> lockTextureProxy(std::shared_ptr<Image> source,
                                                 const Rect& renderBounds,
                                                 const TPArgs& args) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image> source,
                                                      const FPArgs& args,
                                                      const SamplingOptions& sampling,
                                                      SrcRectConstraint constraint,
                                                      const Matrix* uvMatrix) const override;

 private:
  std::shared_ptr<Mesh> mesh = nullptr;
  std::shared_ptr<const MeshDeformationData> data = nullptr;
  float scale = 1.0f;
  Point inputOrigin = {};
};

}  // namespace tgfx
