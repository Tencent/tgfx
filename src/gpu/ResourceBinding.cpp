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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "ResourceBinding.h"
#include "ResourceAllocator.h"
#include "gpu/proxies/GPUBufferProxy.h"
#include "gpu/proxies/GPUHairlineProxy.h"
#include "gpu/proxies/GPUMeshProxy.h"
#include "gpu/proxies/GPUShapeProxy.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/proxies/StencilCoverPathProxy.h"
#include "gpu/proxies/VertexBufferView.h"
#include "gpu/tasks/RuntimeDrawTask.h"

namespace tgfx {
void ResourceOwner::gatherResources(ResourceAllocator* resources) const {
  for (auto binding = bindings; binding; binding = binding->next) {
    binding->gather(resources);
  }
  gatherChildren(resources);
}

template <typename T>
void ResourceSlot<T>::gather(ResourceAllocator* resources) const {
  resources->addResource(value);
}

template class ResourceSlot<std::shared_ptr<ResourceProxy>>;
template class ResourceSlot<std::shared_ptr<TextureProxy>>;
template class ResourceSlot<std::shared_ptr<GPUBufferProxy>>;

template <>
void ResourceSlot<std::shared_ptr<RenderTargetProxy>>::gather(ResourceAllocator* resources) const {
  if (value) {
    resources->addResource(value->asTextureProxy());
  }
}

template <>
void ResourceSlot<std::shared_ptr<VertexBufferView>>::gather(ResourceAllocator* resources) const {
  if (value) {
    resources->addResource(value->bufferProxy());
  }
}

template <>
void ResourceSlot<std::shared_ptr<GPUShapeProxy>>::gather(ResourceAllocator* resources) const {
  if (value) {
    resources->addResource(value->getTextureProxy());
    resources->addResource(value->getTrianglesBufferProxy());
  }
}

template <>
void ResourceSlot<std::shared_ptr<GPUMeshProxy>>::gather(ResourceAllocator* resources) const {
  if (value) {
    resources->addResource(value->getVertexBufferProxy());
    resources->addResource(value->getIndexBufferProxy());
  }
}

template <>
void ResourceSlot<std::shared_ptr<GPUHairlineProxy>>::gather(ResourceAllocator* resources) const {
  if (value) {
    resources->addResource(value->getLineVertexBufferProxy());
    resources->addResource(value->getQuadVertexBufferProxy());
  }
}

template <>
void ResourceSlot<std::shared_ptr<StencilCoverPathProxy>>::gather(
    ResourceAllocator* resources) const {
  if (value) {
    resources->addResource(value->getVertexBufferProxy());
  }
}

template <>
void ResourceSlot<RuntimeDrawTextures>::gather(ResourceAllocator* resources) const {
  // RuntimeEffect::onDraw() can retain the underlying textures without retaining their proxies.
  resources->addResource(value.target->asTextureProxy(), /*mayEscape=*/true);
  for (const auto& input : value.inputs) {
    resources->addResource(input.textureProxy, /*mayEscape=*/true);
  }
}

template <>
void ResourceSlot<std::vector<std::shared_ptr<VertexBufferView>>>::gather(
    ResourceAllocator* resources) const {
  for (const auto& view : value) {
    if (view) {
      resources->addResource(view->bufferProxy());
    }
  }
}
}  // namespace tgfx
