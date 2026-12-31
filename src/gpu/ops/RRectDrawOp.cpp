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

#include "RRectDrawOp.h"
#include "core/DataSource.h"
#include "core/utils/ColorHelper.h"
#include "core/utils/Log.h"
#include "gpu/GlobalCache.h"
#include "gpu/ProxyProvider.h"
#include "gpu/ResourceAllocator.h"
#include "gpu/processors/ComplexEllipseGeometryProcessor.h"
#include "gpu/processors/ComplexNonAARRectGeometryProcessor.h"
#include "gpu/processors/EllipseGeometryProcessor.h"
#include "gpu/processors/NonAARRectGeometryProcessor.h"
#include "gpu/processors/SmoothRRectGeometryProcessor.h"
#include "tgfx/core/RenderFlags.h"

namespace tgfx {
PlacementPtr<RRectDrawOp> RRectDrawOp::Make(Context* context,
                                            PlacementPtr<RRectsVertexProvider> provider,
                                            uint32_t renderFlags) {
  if (provider == nullptr) {
    return nullptr;
  }
  auto allocator = context->drawingAllocator();
  auto drawOp = allocator->make<RRectDrawOp>(allocator, provider.get());
  drawOp->indexBufferProxy = context->globalCache()->getRRectIndexBuffer(
      provider->hasStroke(), provider->aaType(), provider->isSmooth());
  if (provider->rectCount() <= 1) {
    // If we only have one rect, it is not worth the async task overhead.
    renderFlags |= RenderFlags::DisableAsyncTask;
  }
  drawOp->vertexBufferProxyView =
      context->proxyProvider()->createVertexBufferProxy(std::move(provider), renderFlags);
  return drawOp;
}

RRectDrawOp::RRectDrawOp(BlockAllocator* allocator, RRectsVertexProvider* provider)
    : StandardDrawOp(allocator, provider->aaType()), rectCount(provider->rectCount()) {
  if (!provider->hasColor()) {
    commonColor = ToPMColor(provider->firstColor(), provider->dstColorSpace());
  }
  hasStroke = provider->hasStroke();
  hasComplex = provider->hasComplex();
  isSmooth = provider->isSmooth();
  hasUnscaledGeometry = provider->hasUnscaledGeometry();
  // The elliptical-corner processors only accept geometry with the axis scales baked in.
  DEBUG_ASSERT(isSmooth || !hasUnscaledGeometry);
  // MSAA shares the AA-coverage vertex layout: the quad covers more than the rounded shape,
  // so the arc boundary is evaluated inside the shader and hardware MSAA cannot provide
  // edge coverage on its own.
  if (isSmooth || aaType == AAType::None) {
    indicesPerRRect = IndicesPerRRectQuad;
  } else {
    indicesPerRRect = hasStroke ? IndicesPerAAStrokeRRect : IndicesPerAAFillRRect;
  }
}

void RRectDrawOp::onPrepareResources(ResourceAllocator* resources) {
  resources->acquire(indexBufferProxy);
  resources->acquire(vertexBufferProxyView);
}

PlacementPtr<GeometryProcessor> RRectDrawOp::onMakeGeometryProcessor(RenderTarget* renderTarget) {
  if (isSmooth) {
    return SmoothRRectGeometryProcessor::Make(allocator, renderTarget->width(),
                                              renderTarget->height(), aaType != AAType::None,
                                              commonColor, hasStroke, hasUnscaledGeometry);
  }
  if (aaType == AAType::None) {
    if (hasComplex) {
      return ComplexNonAARRectGeometryProcessor::Make(
          allocator, renderTarget->width(), renderTarget->height(), hasStroke, commonColor);
    }
    return NonAARRectGeometryProcessor::Make(allocator, renderTarget->width(),
                                             renderTarget->height(), hasStroke, commonColor);
  }
  if (hasComplex) {
    return ComplexEllipseGeometryProcessor::Make(allocator, renderTarget->width(),
                                                 renderTarget->height(), hasStroke, commonColor);
  }
  return EllipseGeometryProcessor::Make(allocator, renderTarget->width(), renderTarget->height(),
                                        hasStroke, commonColor);
}

void RRectDrawOp::onDraw(RenderPass* renderPass, RenderTarget* /*renderTarget*/) {
  if (indexBufferProxy == nullptr || vertexBufferProxyView == nullptr) {
    return;
  }
  auto indexBuffer = indexBufferProxy->getBuffer();
  if (indexBuffer == nullptr) {
    return;
  }
  auto vertexBuffer = vertexBufferProxyView->getBuffer();
  if (vertexBuffer == nullptr) {
    return;
  }
  renderPass->setVertexBuffer(0, vertexBuffer->gpuBuffer(), vertexBufferProxyView->offset());
  renderPass->setIndexBuffer(indexBuffer->gpuBuffer());
  renderPass->drawIndexed(PrimitiveType::Triangles,
                          static_cast<uint32_t>(rectCount * indicesPerRRect));
}
}  // namespace tgfx
