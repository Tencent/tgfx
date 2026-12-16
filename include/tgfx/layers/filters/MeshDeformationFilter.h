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

#include "tgfx/layers/filters/LayerImageFilter.h"

namespace tgfx {

class Mesh;
class MeshDeformationData;

/**
 * A filter that redraws the input image through a mesh in layer-local coordinates. Mesh positions
 * specify deformed destinations, and texture coordinates specify the source sample positions.
 * Only source content covered by the mesh appears in the output.
 */
class MeshDeformationFilter : public LayerImageFilter {
 public:
  /**
   * Creates a mesh deformation filter.
   * @param mesh A vertex mesh created by Mesh::MakeCopy() with texture coordinates. Non-empty
   * position bounds require at least one valid source-to-destination triangle. Empty or nearly
   * collapsed position bounds produce an empty output. Positions and texture coordinates use
   * unscaled layer-local coordinates
   * @return A new filter, or nullptr if the mesh has invalid geometry or texture coordinates.
   */
  static std::shared_ptr<MeshDeformationFilter> Make(std::shared_ptr<Mesh> mesh);

  /**
   * Returns the mesh that maps source sample positions to deformed positions.
   */
  std::shared_ptr<Mesh> mesh() const {
    return _mesh;
  }

  /**
   * Replaces the deformation mesh. Invalid values are ignored and leave the current mesh
   * unchanged.
   * @param value A vertex mesh with the same requirements as Make()
   */
  void setMesh(std::shared_ptr<Mesh> value);

  Rect filterBounds(const Rect& srcRect, float contentScale,
                    MapDirection direction = MapDirection::Forward) override;

 protected:
  Type type() const override {
    return Type::MeshDeformationFilter;
  }

  std::shared_ptr<ImageFilter> onCreateImageFilter(float scale) override;

  std::shared_ptr<Image> onFilterImage(std::shared_ptr<Image> input, float scale,
                                       const Rect& contentBounds, Point* offset) override;

 private:
  MeshDeformationFilter(std::shared_ptr<Mesh> mesh,
                        std::shared_ptr<const MeshDeformationData> data);

  std::shared_ptr<Mesh> _mesh = nullptr;
  std::shared_ptr<const MeshDeformationData> data = nullptr;
  Point cachedInputOrigin = {};
};

}  // namespace tgfx
