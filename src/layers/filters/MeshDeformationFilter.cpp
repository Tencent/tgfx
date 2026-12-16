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

#include "tgfx/layers/filters/MeshDeformationFilter.h"
#include <utility>
#include <vector>
#include "core/VertexMesh.h"
#include "layers/imagefilters/MeshDeformationImageFilter.h"

namespace tgfx {

std::shared_ptr<MeshDeformationFilter> MeshDeformationFilter::Make(std::shared_ptr<Mesh> mesh) {
  auto data = MeshDeformationData::Make(mesh);
  if (data == nullptr) {
    return nullptr;
  }
  return std::shared_ptr<MeshDeformationFilter>(
      new MeshDeformationFilter(std::move(mesh), std::move(data)));
}

MeshDeformationFilter::MeshDeformationFilter(std::shared_ptr<Mesh> mesh,
                                             std::shared_ptr<const MeshDeformationData> data)
    : _mesh(std::move(mesh)), data(std::move(data)) {
}

void MeshDeformationFilter::setMesh(std::shared_ptr<Mesh> value) {
  if (value == _mesh) {
    return;
  }
  auto newData = MeshDeformationData::Make(value);
  if (newData == nullptr) {
    return;
  }
  _mesh = std::move(value);
  data = std::move(newData);
  invalidateFilter();
}

Rect MeshDeformationFilter::filterBounds(const Rect& srcRect, float contentScale,
                                         MapDirection direction) {
  if (data->triangles.empty()) {
    return Rect::MakeEmpty();
  }
  if (direction == MapDirection::Forward) {
    auto bounds = _mesh->bounds();
    bounds.scale(contentScale, contentScale);
    return bounds;
  }
  auto localRect = srcRect;
  localRect.scale(1.0f / contentScale, 1.0f / contentScale);
  auto bounds = MapReverseBounds(*data, localRect);
  bounds.scale(contentScale, contentScale);
  return bounds;
}

std::shared_ptr<ImageFilter> MeshDeformationFilter::onCreateImageFilter(float scale) {
  auto vertexMesh = static_cast<const VertexMesh*>(static_cast<const MeshBase*>(_mesh.get()));
  auto vertexCount = vertexMesh->vertexCount();
  std::vector<Point> positions(static_cast<size_t>(vertexCount));
  std::vector<Point> texCoords(static_cast<size_t>(vertexCount));
  for (int i = 0; i < vertexCount; ++i) {
    auto index = static_cast<size_t>(i);
    positions[index] = (vertexMesh->positions()[i] - cachedInputOrigin) * scale;
    texCoords[index] = (vertexMesh->texCoords()[i] - cachedInputOrigin) * scale;
  }
  auto drawingMesh =
      Mesh::MakeCopy(vertexMesh->topology(), vertexCount, positions.data(), texCoords.data(),
                     nullptr, vertexMesh->indexCount(), vertexMesh->indices());
  if (drawingMesh == nullptr) {
    return nullptr;
  }
  return std::make_shared<MeshDeformationImageFilter>(std::move(drawingMesh), data, scale,
                                                      cachedInputOrigin);
}

std::shared_ptr<Image> MeshDeformationFilter::onFilterImage(std::shared_ptr<Image> input,
                                                            float scale, const Rect& contentBounds,
                                                            Point* offset) {
  Point inputOrigin = {-contentBounds.left / scale, -contentBounds.top / scale};
  if (cachedInputOrigin != inputOrigin) {
    cachedInputOrigin = inputOrigin;
    // Input clipping can change the origin without changing the layer's filter properties.
    LayerImageFilter::onInvalidateFilter();
  }
  return LayerImageFilter::onFilterImage(std::move(input), scale, contentBounds, offset);
}

}  // namespace tgfx
