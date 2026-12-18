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

#include "layers/imagefilters/MeshDeformationImageFilter.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include "core/VertexMesh.h"
#include "core/utils/MathExtra.h"
#include "gpu/RenderContext.h"
#include "gpu/TPArgs.h"
#include "tgfx/core/Brush.h"
#include "tgfx/core/Shader.h"

namespace tgfx {

namespace {

bool IsFinite(const Point& point) {
  return std::isfinite(point.x) && std::isfinite(point.y);
}

bool IsEmptyOrCollapsed(const Rect& bounds) {
  return bounds.isEmpty() || FloatNearlyZero(bounds.width()) || FloatNearlyZero(bounds.height());
}

float Cross(const Point& first, const Point& second) {
  return first.x * second.y - first.y * second.x;
}

}  // namespace

std::shared_ptr<const MeshDeformationData> MeshDeformationData::Make(
    const std::shared_ptr<Mesh>& mesh) {
  if (mesh == nullptr) {
    return nullptr;
  }
  auto meshBase = static_cast<const MeshBase*>(mesh.get());
  if (meshBase->type() != MeshBase::Type::Vertex) {
    return nullptr;
  }
  auto vertexMesh = static_cast<const VertexMesh*>(meshBase);
  if (!vertexMesh->hasTexCoords()) {
    return nullptr;
  }
  auto vertexCount = vertexMesh->vertexCount();
  auto positions = vertexMesh->positions();
  auto texCoords = vertexMesh->texCoords();
  for (int i = 0; i < vertexCount; ++i) {
    if (!IsFinite(positions[i]) || !IsFinite(texCoords[i])) {
      return nullptr;
    }
  }
  auto indexCount = vertexMesh->hasIndices() ? vertexMesh->indexCount() : vertexCount;
  auto indices = vertexMesh->indices();
  for (int i = 0; i < indexCount; ++i) {
    if (indices != nullptr && indices[i] >= vertexCount) {
      return nullptr;
    }
  }
  // Floating-point fitting can leave a near-zero extent after a full collapse.
  if (IsEmptyOrCollapsed(vertexMesh->bounds())) {
    return std::shared_ptr<MeshDeformationData>(new MeshDeformationData());
  }
  int triangleCount = 0;
  if (vertexMesh->topology() == MeshTopology::Triangles) {
    triangleCount = indexCount / 3;
  } else if (indexCount >= 3) {
    triangleCount = indexCount - 2;
  }
  if (triangleCount <= 0) {
    return nullptr;
  }

  auto data = std::shared_ptr<MeshDeformationData>(new MeshDeformationData());
  data->triangles.reserve(static_cast<size_t>(triangleCount));
  for (int i = 0; i < triangleCount; ++i) {
    int vertexIndices[3] = {};
    if (vertexMesh->topology() == MeshTopology::Triangles) {
      vertexIndices[0] = i * 3;
      vertexIndices[1] = i * 3 + 1;
      vertexIndices[2] = i * 3 + 2;
    } else {
      vertexIndices[0] = i;
      vertexIndices[1] = i + 1;
      vertexIndices[2] = i + 2;
    }
    Point trianglePositions[3] = {};
    Point triangleUVs[3] = {};
    for (int j = 0; j < 3; ++j) {
      auto index = indices != nullptr ? indices[vertexIndices[j]] : vertexIndices[j];
      trianglePositions[j] = positions[index];
      triangleUVs[j] = texCoords[index];
    }
    auto positionArea = Cross(trianglePositions[1] - trianglePositions[0],
                              trianglePositions[2] - trianglePositions[0]);
    if (positionArea == 0.0f) {
      continue;
    }
    auto uvArea = Cross(triangleUVs[1] - triangleUVs[0], triangleUVs[2] - triangleUVs[0]);
    if (uvArea == 0.0f) {
      return nullptr;
    }
    const auto& p0 = trianglePositions[0];
    const auto& p1 = trianglePositions[1];
    const auto& p2 = trianglePositions[2];
    const auto& uv0 = triangleUVs[0];
    DeformTriangle triangle = {};
    for (int j = 0; j < 3; ++j) {
      triangle.positions[j] = trianglePositions[j];
      triangle.uvs[j] = triangleUVs[j];
    }
    triangle.bounds.setBounds(trianglePositions, 3);
    triangle.uvBounds.setBounds(triangleUVs, 3);

    auto a = p1.x - p0.x;
    auto b = p1.y - p0.y;
    auto c = p2.x - p0.x;
    auto d = p2.y - p0.y;
    auto u0 = triangleUVs[1].x - uv0.x;
    auto u1 = triangleUVs[2].x - uv0.x;
    auto v0 = triangleUVs[1].y - uv0.y;
    auto v1 = triangleUVs[2].y - uv0.y;
    auto inverseDeterminant = 1.0f / (u0 * v1 - u1 * v0);
    auto j00 = (a * v1 - c * v0) * inverseDeterminant;
    auto j01 = (c * u0 - a * u1) * inverseDeterminant;
    auto j10 = (b * v1 - d * v0) * inverseDeterminant;
    auto j11 = (d * u0 - b * u1) * inverseDeterminant;
    triangle.uvToPosition = Matrix::MakeAll(j00, j01, p0.x - j00 * uv0.x - j01 * uv0.y, j10, j11,
                                            p0.y - j10 * uv0.x - j11 * uv0.y);
    if (!triangle.uvToPosition.invert(&triangle.positionToUV)) {
      return nullptr;
    }
    data->triangles.push_back(triangle);
  }
  if (data->triangles.empty()) {
    return nullptr;
  }
  return data;
}

namespace {

enum class ClipEdge { Left, Right, Top, Bottom };

bool IsInside(const Point& point, ClipEdge edge, const Rect& rect) {
  switch (edge) {
    case ClipEdge::Left:
      return point.x >= rect.left;
    case ClipEdge::Right:
      return point.x <= rect.right;
    case ClipEdge::Top:
      return point.y >= rect.top;
    case ClipEdge::Bottom:
      return point.y <= rect.bottom;
  }
  return false;
}

Point IntersectEdge(const Point& start, const Point& end, ClipEdge edge, const Rect& rect) {
  if (edge == ClipEdge::Left || edge == ClipEdge::Right) {
    auto x = edge == ClipEdge::Left ? rect.left : rect.right;
    auto ratio = (x - start.x) / (end.x - start.x);
    return {x, start.y + ratio * (end.y - start.y)};
  }
  auto y = edge == ClipEdge::Top ? rect.top : rect.bottom;
  auto ratio = (y - start.y) / (end.y - start.y);
  return {start.x + ratio * (end.x - start.x), y};
}

void ClipPolygonEdge(const std::vector<Point>& input, ClipEdge edge, const Rect& rect,
                     std::vector<Point>* output) {
  output->clear();
  output->reserve(input.size() + 1);
  for (size_t i = 0; i < input.size(); ++i) {
    const auto& current = input[i];
    const auto& previous = input[(i + input.size() - 1) % input.size()];
    auto currentInside = IsInside(current, edge, rect);
    auto previousInside = IsInside(previous, edge, rect);
    if (currentInside != previousInside) {
      output->push_back(IntersectEdge(previous, current, edge, rect));
    }
    if (currentInside) {
      output->push_back(current);
    }
  }
}

std::vector<Point> ClipPolygon(std::vector<Point> polygon, const Rect& rect) {
  for (int i = 0; i < 4; ++i) {
    std::vector<Point> clipped = {};
    ClipPolygonEdge(polygon, static_cast<ClipEdge>(i), rect, &clipped);
    polygon = std::move(clipped);
    if (polygon.empty()) {
      break;
    }
  }
  return polygon;
}

}  // namespace

Rect MapForwardBounds(const MeshDeformationData& data, const Rect& srcRect) {
  if (srcRect.isEmpty()) {
    return Rect::MakeEmpty();
  }
  std::vector<Point> targetPoints = {};
  for (const auto& triangle : data.triangles) {
    if (!Rect::Intersects(triangle.uvBounds, srcRect)) {
      continue;
    }
    auto polygon = ClipPolygon({triangle.uvs[0], triangle.uvs[1], triangle.uvs[2]}, srcRect);
    targetPoints.reserve(targetPoints.size() + polygon.size());
    for (const auto& point : polygon) {
      targetPoints.push_back(triangle.uvToPosition.mapXY(point.x, point.y));
    }
  }
  Rect targetBounds = {};
  if (!targetBounds.setBounds(targetPoints.data(), static_cast<int>(targetPoints.size()))) {
    return Rect::MakeEmpty();
  }
  return targetBounds;
}

Rect MapReverseBounds(const MeshDeformationData& data, const Rect& dstRect) {
  if (dstRect.isEmpty()) {
    return Rect::MakeEmpty();
  }
  std::vector<Point> sourcePoints = {};
  for (const auto& triangle : data.triangles) {
    if (!Rect::Intersects(triangle.bounds, dstRect)) {
      continue;
    }
    auto polygon =
        ClipPolygon({triangle.positions[0], triangle.positions[1], triangle.positions[2]}, dstRect);
    sourcePoints.reserve(sourcePoints.size() + polygon.size());
    for (const auto& point : polygon) {
      sourcePoints.push_back(triangle.positionToUV.mapXY(point.x, point.y));
    }
  }
  Rect sourceBounds = {};
  if (!sourceBounds.setBounds(sourcePoints.data(), static_cast<int>(sourcePoints.size()))) {
    return Rect::MakeEmpty();
  }
  return sourceBounds;
}

MeshDeformationImageFilter::MeshDeformationImageFilter(
    std::shared_ptr<Mesh> mesh, std::shared_ptr<const MeshDeformationData> data, float scale,
    const Point& inputOrigin)
    : mesh(std::move(mesh)), data(std::move(data)), scale(scale), inputOrigin(inputOrigin) {
}

Rect MeshDeformationImageFilter::onFilterBounds(const Rect& rect, MapDirection mapDirection) const {
  if (data->triangles.empty()) {
    return Rect::MakeEmpty();
  }
  auto localRect = rect;
  localRect.scale(1.0f / scale, 1.0f / scale);
  localRect.offset(inputOrigin.x, inputOrigin.y);
  auto bounds = mapDirection == MapDirection::Forward ? MapForwardBounds(*data, localRect)
                                                      : MapReverseBounds(*data, localRect);
  bounds.offset(-inputOrigin.x, -inputOrigin.y);
  bounds.scale(scale, scale);
  return bounds;
}

std::shared_ptr<TextureProxy> MeshDeformationImageFilter::lockTextureProxy(
    std::shared_ptr<Image> source, const Rect& renderBounds, const TPArgs& args) const {
  auto scaledBounds = renderBounds;
  if (args.drawScale < 1.0f) {
    scaledBounds.scale(args.drawScale, args.drawScale);
  }
  scaledBounds.roundOut();
  auto textureScaleX = scaledBounds.width() / renderBounds.width();
  auto textureScaleY = scaledBounds.height() / renderBounds.height();
  auto renderTarget = RenderTargetProxy::Make(
      args.context, static_cast<int>(scaledBounds.width()), static_cast<int>(scaledBounds.height()),
      source->isAlphaOnly(), 1, args.mipmapped, ImageOrigin::TopLeft, args.backingFit);
  if (renderTarget == nullptr) {
    return nullptr;
  }
  auto colorSpace = source->colorSpace();
  auto shader = Shader::MakeImageShader(std::move(source), TileMode::Decal, TileMode::Decal,
                                        SamplingOptions(FilterMode::Linear, MipmapMode::None));
  if (shader == nullptr) {
    return nullptr;
  }
  Brush brush = {};
  brush.shader = std::move(shader);
  brush.antiAlias = false;
  auto matrix = Matrix::MakeScale(textureScaleX, textureScaleY);
  matrix.preTranslate(-renderBounds.left, -renderBounds.top);
  RenderContext renderContext(renderTarget, args.renderFlags, true, nullptr, colorSpace);
  renderContext.drawMesh(mesh, matrix, ClipStack(), brush);
  renderContext.flush();
  return renderTarget->asTextureProxy();
}

PlacementPtr<FragmentProcessor> MeshDeformationImageFilter::asFragmentProcessor(
    std::shared_ptr<Image> source, const FPArgs& args, const SamplingOptions& sampling,
    SrcRectConstraint constraint, const Matrix* uvMatrix) const {
  return makeFPFromTextureProxy(std::move(source), args, sampling, constraint, uvMatrix);
}

}  // namespace tgfx
