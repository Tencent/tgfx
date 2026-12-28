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

#include "DrawingManager.h"
#include "ProxyProvider.h"
#include "core/AtlasManager.h"
#include "core/utils/Log.h"
#include "gpu/RectsVertexProvider.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ops/DrawOp.h"
#include "gpu/ops/RectDrawOp.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/proxies/TextureProxy.h"
#include "gpu/resources/ResourceKey.h"
#include "gpu/tasks/GenerateMipmapsTask.h"
#include "gpu/tasks/RenderTargetCopyTask.h"
#include "gpu/tasks/RuntimeDrawTask.h"
#include "tasks/TransferPixelsTask.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/RenderFlags.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/gpu/PixelFormat.h"
#include "tgfx/gpu/Window.h"

namespace tgfx {
namespace {
struct ImageCandidate {
  PlacementPtr<FragmentProcessor>* slot = nullptr;
  size_t cost = 0;
};

bool IsCandidateSemanticAllowed(const ImageSamplingInfo& info) {
  if (info.image == nullptr || info.image->isAlphaOnly()) {
    return false;
  }
  if (info.samplingArgs.constraint == SrcRectConstraint::Strict ||
      info.samplingArgs.tileModeX != TileMode::Clamp ||
      info.samplingArgs.tileModeY != TileMode::Clamp ||
      (info.uvMatrix.has_value() && info.uvMatrix->hasPerspective())) {
    return false;
  }
  const bool mipmapped =
      info.image->hasMipmaps() && info.samplingArgs.sampling.mipmapMode != MipmapMode::None;
  return !mipmapped;
}

bool ComputeCandidateWindow(const ImageSamplingInfo& info, int maxDimension, Rect& window) {
  if (info.image == nullptr || maxDimension <= 0) {
    return false;
  }
  auto w = info.drawRect;
  if (info.uvMatrix.has_value()) {
    w = info.uvMatrix->mapRect(w);
  }
  if (w.isEmpty()) {
    return false;
  }
  const auto& sampling = info.samplingArgs.sampling;
  if (sampling.minFilterMode == FilterMode::Linear ||
      sampling.magFilterMode == FilterMode::Linear) {
    // Keep a one-texel halo so bilinear reads near the draw edge do not clamp to the baked border.
    w.outset(1.0f, 1.0f);
  }
  const auto imageBounds = Rect::MakeWH(static_cast<float>(info.image->width()),
                                        static_cast<float>(info.image->height()));
  if (!w.intersect(imageBounds)) {
    return false;
  }
  w.roundOut();
  if (w.width() < 1.0f || w.height() < 1.0f || w.width() > static_cast<float>(maxDimension) ||
      w.height() > static_cast<float>(maxDimension)) {
    return false;
  }
  window = w;
  return true;
}

bool IsSlotInputSafe(const FragmentProcessor* child, ChildInput slotInput) {
  // Bakes render with white input and the replacement TextureEffect scales by the slot's input
  // alpha. AlphaScale stays exact for any slot input; Ignore also needs input alpha 1.
  const auto mode = child->inputColorUsage();
  return slotInput == ChildInput::White || mode == InputColorUsage::AlphaScale ||
         (slotInput == ChildInput::AlphaOne && mode == InputColorUsage::Ignore);
}

void FindBestImageCandidate(FragmentProcessor* current, PlacementPtr<FragmentProcessor>* slot,
                            ChildInput slotInput, int maxDimension, size_t offscreenBudget,
                            ImageCandidate* best) {
  if (current == nullptr) {
    return;
  }
  // Post-order traversal prefers deeper image boundaries on equal cost.
  const auto childCount = current->numChildProcessors();
  for (size_t i = 0; i < childCount; ++i) {
    FindBestImageCandidate(current->childSlot(i).get(), &current->childSlot(i),
                           current->childInput(i), maxDimension, offscreenBudget, best);
  }
  const auto cost = current->estimatedTotalTextureSamplers();
  if (cost > 1 && cost <= offscreenBudget && (best->slot == nullptr || cost >= best->cost)) {
    const auto* info = current->getImageSamplingInfo();
    if (info != nullptr && IsCandidateSemanticAllowed(*info) &&
        IsSlotInputSafe(current, slotInput)) {
      Rect window;
      if (ComputeCandidateWindow(*info, maxDimension, window)) {
        best->slot = slot;
        best->cost = cost;
      }
    }
  }
}

size_t DrawOpSamplerCount(DrawOp* op, size_t extraSamplers) {
  size_t total = op->reservedFragmentSamplerCount() + extraSamplers;
  const auto colorCount = op->colorFPCount();
  for (size_t i = 0; i < colorCount; ++i) {
    if (const auto* fp = op->colorFP(i)) {
      total += fp->estimatedTotalTextureSamplers();
    }
  }
  const auto coverageCount = op->coverageFPCount();
  for (size_t i = 0; i < coverageCount; ++i) {
    if (const auto* fp = op->coverageFP(i)) {
      total += fp->estimatedTotalTextureSamplers();
    }
  }
  return total;
}

Matrix ComputeLeafUV(const Rect& w, const std::optional<Matrix>& uvMatrix) {
  // L maps FP-local coords into baked window pixel coords; its inverse drives the offscreen GP.
  Matrix L = Matrix::MakeTrans(-w.left, -w.top);
  if (uvMatrix.has_value()) {
    L.preConcat(*uvMatrix);
  }
  return L;
}

SamplingArgs MakeLeafSamplingArgs(const SamplingArgs& source) {
  SamplingArgs out = source;
  out.tileModeX = TileMode::Clamp;
  out.tileModeY = TileMode::Clamp;
  out.sampling.mipmapMode = MipmapMode::None;
  out.constraint = SrcRectConstraint::Fast;
  out.sampleArea = std::nullopt;
  return out;
}

PlacementPtr<RectDrawOp> MakeRectDrawOpForRT(Context* context,
                                             const std::shared_ptr<RenderTargetProxy>& renderTarget,
                                             PlacementPtr<FragmentProcessor> processor,
                                             uint32_t renderFlags, const Matrix* uvMatrix) {
  auto* allocator = context->drawingAllocator();
  const auto bounds = Rect::MakeWH(static_cast<float>(renderTarget->width()),
                                   static_cast<float>(renderTarget->height()));
  auto provider = RectsVertexProvider::MakeFrom(allocator, bounds, AAType::None);
  auto drawOp = RectDrawOp::Make(context, std::move(provider), renderFlags);
  if (uvMatrix != nullptr) {
    drawOp->setUVMatrix(*uvMatrix);
  }
  drawOp->addColorFP(std::move(processor));
  drawOp->setBlendMode(BlendMode::Src);
  return drawOp;
}
}  // namespace

DrawingManager::DrawingManager(Context* context) : context(context) {
}

DrawingBuffer* DrawingManager::createDrawingBuffer() {
  for (auto it = bufferPool.begin(); it != bufferPool.end(); ++it) {
    if (it->use_count() == 1) {
      currentBuffer = *it;
      bufferPool.erase(it);
      currentBuffer->reset();
      return currentBuffer.get();
    }
  }
  currentBuffer = std::make_shared<DrawingBuffer>(context);
  return currentBuffer.get();
}

void DrawingManager::collectFrameUsage(std::shared_ptr<RenderTargetProxy> renderTarget) {
  if (renderTarget == nullptr) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  for (auto& proxy : drawingBuffer->windowUsages) {
    if (proxy == renderTarget) {
      return;
    }
  }
  drawingBuffer->windowUsages.push_back(std::move(renderTarget));
}

std::shared_ptr<TextureProxy> DrawingManager::rasterizeFragmentProcessor(
    PlacementPtr<FragmentProcessor>& processor, int width, int height, uint32_t renderFlags,
    const Matrix& offscreenUVMatrix, const UniqueKey& uniqueKey) {
  if (processor == nullptr || context == nullptr) {
    return nullptr;
  }
  if (!uniqueKey.empty()) {
    if (auto existing = context->proxyProvider()->findOrWrapTextureProxy(uniqueKey)) {
      return existing;
    }
  }
  auto flags = uniqueKey.empty() ? (renderFlags | RenderFlags::DisableCache) : renderFlags;
  auto rt = context->proxyProvider()->createRenderTargetProxy(
      uniqueKey, width, height, PixelFormat::RGBA_8888, 1, false, ImageOrigin::TopLeft,
      BackingFit::Exact, flags);
  if (rt == nullptr) {
    return nullptr;
  }
  auto drawOp =
      MakeRectDrawOpForRT(context, rt, std::move(processor), renderFlags, &offscreenUVMatrix);
  if (drawOp == nullptr) {
    return nullptr;
  }
  auto* allocator = context->drawingAllocator();
  auto drawOps = allocator->makeArray<DrawOp>(&drawOp, 1);
  auto task = allocator->make<OpsRenderTask>(allocator, rt, std::move(drawOps), std::nullopt);
  getDrawingBuffer()->renderTasks.emplace_back(std::move(task));
  return rt->asTextureProxy();
}

bool DrawingManager::checkDrawOpSamplerBudget(DrawOp* op, size_t extraSamplers,
                                              size_t samplerLimit) {
  if (op == nullptr || context == nullptr || context->shaderCaps() == nullptr) {
    return false;
  }
  const size_t deviceLimit =
      static_cast<size_t>(std::max(0, context->shaderCaps()->maxFragmentSamplers));
  const size_t limit = samplerLimit > 0 ? samplerLimit : deviceLimit;
  const size_t offscreenBudget = std::min(limit, deviceLimit);
  const int maxDimension =
      context->gpu() != nullptr ? context->gpu()->limits()->maxTextureDimension2D : 0;
  if (maxDimension <= 0 || deviceLimit == 0) {
    return false;
  }

  while (true) {
    const auto total = DrawOpSamplerCount(op, extraSamplers);
    if (total <= limit) {
      return true;
    }

    ImageCandidate best;
    const auto colorCount = op->colorFPCount();
    for (size_t i = 0; i < colorCount; ++i) {
      FindBestImageCandidate(op->colorSlot(i).get(), &op->colorSlot(i), ChildInput::Other,
                             maxDimension, offscreenBudget, &best);
    }
    if (best.slot == nullptr || *best.slot == nullptr ||
        (*best.slot)->getImageSamplingInfo() == nullptr) {
      return false;
    }

    const ImageSamplingInfo info = *(*best.slot)->getImageSamplingInfo();
    Rect w;
    if (!ComputeCandidateWindow(info, maxDimension, w)) {
      return false;
    }
    const int rtW = static_cast<int>(w.width());
    const int rtH = static_cast<int>(w.height());
    const Matrix L = ComputeLeafUV(w, info.uvMatrix);
    Matrix G;
    if (!L.invert(&G)) {
      return false;
    }
    auto bakedProxy =
        rasterizeFragmentProcessor(*best.slot, rtW, rtH, info.renderFlags, G, UniqueKey());
    if (bakedProxy == nullptr) {
      return false;
    }
    auto leaf = TextureEffect::Make(context->drawingAllocator(), bakedProxy,
                                    MakeLeafSamplingArgs(info.samplingArgs), &L);
    if (leaf == nullptr) {
      return false;
    }
    // Replacing a >1-sampler subtree with a 1-sampler leaf strictly shrinks the sampler count.
    *best.slot = std::move(leaf);
    op->recomputeFPSamplers();
  }
}

bool DrawingManager::fillRTWithFP(std::shared_ptr<RenderTargetProxy> renderTarget,
                                  PlacementPtr<FragmentProcessor> processor, uint32_t renderFlags) {
  if (renderTarget == nullptr || processor == nullptr || context == nullptr ||
      context->shaderCaps() == nullptr) {
    return false;
  }
  auto drawOp =
      MakeRectDrawOpForRT(context, renderTarget, std::move(processor), renderFlags, nullptr);
  const auto deviceLimit =
      static_cast<size_t>(std::max(0, context->shaderCaps()->maxFragmentSamplers));
  if (!checkDrawOpSamplerBudget(drawOp.get(), 0, deviceLimit)) {
    LOGE("DrawingManager::fillRTWithFP() Exceeded the fragment sampler budget.");
    return false;
  }

  auto* buffer = getDrawingBuffer();
  auto* allocator = &buffer->drawingAllocator;
  auto drawOps = allocator->makeArray<DrawOp>(&drawOp, 1);
  auto textureProxy = renderTarget->asTextureProxy();
  std::optional<PMColor> clearColor = std::nullopt;
  if (textureProxy != nullptr && textureProxy->hasMipmaps() &&
      (textureProxy->backingStoreWidth() != textureProxy->width() ||
       textureProxy->backingStoreHeight() != textureProxy->height())) {
    // Mipmap generation samples the whole backing store, including unwritten padding.
    clearColor = PMColor::Transparent();
  }
  auto task = allocator->make<OpsRenderTask>(allocator, std::move(renderTarget), std::move(drawOps),
                                             clearColor);
  buffer->renderTasks.emplace_back(std::move(task));
  addGenerateMipmapsTask(std::move(textureProxy));
  return true;
}

std::shared_ptr<OpsCompositor> DrawingManager::addOpsCompositor(
    std::shared_ptr<RenderTargetProxy> target, uint32_t renderFlags,
    std::optional<PMColor> clearColor, std::shared_ptr<ColorSpace> colorSpace) {
  // The constructor is private to keep other drawing paths out, and std::make_shared cannot see a
  // friend declaration, so build the shared_ptr here instead.
  std::shared_ptr<OpsCompositor> compositor(
      new OpsCompositor(std::move(target), renderFlags, clearColor, std::move(colorSpace)));
  compositors.push_back(compositor);
  compositor->cachedPosition = --compositors.end();
  return compositor;
}

void DrawingManager::addOpsRenderTask(std::shared_ptr<RenderTargetProxy> renderTarget,
                                      PlacementArray<DrawOp> drawOps,
                                      std::optional<PMColor> clearColor) {
  if (renderTarget == nullptr || (drawOps.empty() && !clearColor.has_value())) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  auto allocator = &drawingBuffer->drawingAllocator;
  auto textureProxy = renderTarget->asTextureProxy();
  auto task = allocator->make<OpsRenderTask>(allocator, std::move(renderTarget), std::move(drawOps),
                                             clearColor);
  drawingBuffer->renderTasks.emplace_back(std::move(task));
  addGenerateMipmapsTask(std::move(textureProxy));
}

void DrawingManager::addRuntimeDrawTask(std::shared_ptr<RenderTargetProxy> renderTarget,
                                        std::vector<RuntimeInputTexture> inputs,
                                        std::shared_ptr<RuntimeEffect> effect,
                                        const Point& offset) {
  if (renderTarget == nullptr || inputs.empty() || effect == nullptr) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  auto allocator = &drawingBuffer->drawingAllocator;
  auto textureProxy = renderTarget->asTextureProxy();
  auto task = allocator->make<RuntimeDrawTask>(allocator, std::move(renderTarget),
                                               std::move(inputs), std::move(effect), offset);
  drawingBuffer->renderTasks.emplace_back(std::move(task));
  addGenerateMipmapsTask(std::move(textureProxy));
}

void DrawingManager::addGenerateMipmapsTask(std::shared_ptr<TextureProxy> textureProxy) {
  if (textureProxy == nullptr || !textureProxy->hasMipmaps()) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  auto allocator = &drawingBuffer->drawingAllocator;
  auto task = allocator->make<GenerateMipmapsTask>(allocator, std::move(textureProxy));
  drawingBuffer->renderTasks.emplace_back(std::move(task));
}

void DrawingManager::addRenderTargetCopyTask(std::shared_ptr<RenderTargetProxy> source,
                                             std::shared_ptr<TextureProxy> dest, int srcX,
                                             int srcY) {
  if (source == nullptr || dest == nullptr) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  auto allocator = &drawingBuffer->drawingAllocator;
  auto task = allocator->make<RenderTargetCopyTask>(allocator, std::move(source), std::move(dest),
                                                    srcX, srcY);
  drawingBuffer->renderTasks.emplace_back(std::move(task));
}

void DrawingManager::addTransferPixelsTask(std::shared_ptr<RenderTargetProxy> source,
                                           const Rect& srcRect,
                                           std::shared_ptr<GPUBufferProxy> dest,
                                           size_t bufferSize) {
  if (source == nullptr || dest == nullptr || srcRect.isEmpty() || bufferSize == 0) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  auto allocator = &drawingBuffer->drawingAllocator;
  auto task = allocator->make<TransferPixelsTask>(allocator, std::move(source), srcRect,
                                                  std::move(dest), bufferSize);
  drawingBuffer->renderTasks.emplace_back(std::move(task));
}

void DrawingManager::addResourceTask(PlacementPtr<ResourceTask> resourceTask) {
  if (resourceTask == nullptr) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  drawingBuffer->resourceTasks.emplace_back(std::move(resourceTask));
}

void DrawingManager::addAtlasCellTask(std::shared_ptr<TextureProxy> textureProxy,
                                      const Point& atlasOffset, std::shared_ptr<ImageCodec> codec) {
  if (textureProxy == nullptr || codec == nullptr) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  auto allocator = &drawingBuffer->drawingAllocator;
  AtlasUploadTask* atlasUploadTask = nullptr;
  auto taskKey = textureProxy.get();
  auto result = atlasTaskMap.find(taskKey);
  if (result != atlasTaskMap.end()) {
    atlasUploadTask = result->second;
  } else {
    auto atlasTask = AtlasUploadTask::Make(allocator, std::move(textureProxy));
    atlasUploadTask = atlasTask.get();
    drawingBuffer->atlasTasks.emplace_back(std::move(atlasTask));
    atlasTaskMap[taskKey] = atlasUploadTask;
  }
  atlasUploadTask->addCell(allocator, std::move(codec), atlasOffset);
}

DrawingManager::WindowTarget& DrawingManager::windowTargetEntry(
    const std::shared_ptr<Window>& window) {
  auto& entry = windowTargets[window.get()];
  if (entry.window.lock() != window) {
    // A new window reusing the address of a destroyed one; its old target is unrelated.
    entry = {window, {}};
  }
  return entry;
}

std::shared_ptr<RenderTargetProxy> DrawingManager::createWindowTarget(
    std::shared_ptr<Window> window) {
  if (window == nullptr) {
    return nullptr;
  }
  auto& entry = windowTargetEntry(window);
  auto current = entry.target.lock();
  if (current != nullptr && isFrameUsed(current)) {
    // The current batch already uses the window's frame; every surface joins it.
    return current;
  }
  auto target = window->onCreateRenderTarget(context);
  if (target == nullptr) {
    return nullptr;
  }
  // Lets the proxy present through the window and detect when the window is gone.
  target->setPresentingWindow(window);
  entry.target = target;
  return target;
}

std::shared_ptr<RenderTargetProxy> DrawingManager::resolveWindowTarget(
    const std::shared_ptr<Window>& window, std::shared_ptr<RenderTargetProxy> renderTarget) {
  if (window == nullptr || renderTarget == nullptr) {
    return renderTarget;
  }
  auto& entry = windowTargetEntry(window);
  auto current = entry.target.lock();
  if (current == nullptr) {
    // No live surface holds a newer target of the window; the caller's target becomes current.
    entry.target = renderTarget;
    return renderTarget;
  }
  return current;
}

bool DrawingManager::isFrameUsed(const std::shared_ptr<RenderTargetProxy>& renderTarget) const {
  if (currentBuffer == nullptr || renderTarget == nullptr) {
    return false;
  }
  for (auto& proxy : currentBuffer->windowUsages) {
    if (proxy == renderTarget) {
      return true;
    }
  }
  return false;
}

void DrawingManager::closeCompositors(const std::shared_ptr<RenderTargetProxy>& renderTarget) {
  if (renderTarget == nullptr) {
    return;
  }
  // Collect first: makeClosed() removes the compositor from the list.
  std::vector<std::shared_ptr<OpsCompositor>> openCompositors = {};
  for (auto& compositor : compositors) {
    if (compositor->renderTarget == renderTarget) {
      openCompositors.push_back(compositor);
    }
  }
  for (auto& compositor : openCompositors) {
    compositor->makeClosed();
  }
}

void DrawingManager::collectWindow(std::shared_ptr<Window> window,
                                   std::shared_ptr<RenderTargetProxy> renderTarget) {
  if (window == nullptr || renderTarget == nullptr) {
    return;
  }
  auto drawingBuffer = getDrawingBuffer();
  // Present each window target once per batch.
  for (auto& pending : drawingBuffer->presentables) {
    if (pending == renderTarget) {
      return;
    }
  }
  drawingBuffer->presentables.push_back(std::move(renderTarget));
  pendingWindows.push_back(std::move(window));
}

bool DrawingManager::hasPendingPresentation(
    const std::shared_ptr<RenderTargetProxy>& renderTarget) const {
  if (currentBuffer == nullptr || renderTarget == nullptr) {
    return false;
  }
  for (auto& pending : currentBuffer->presentables) {
    if (pending == renderTarget) {
      return true;
    }
  }
  return false;
}

std::shared_ptr<DrawingBuffer> DrawingManager::flush() {
  if (currentBuffer == nullptr) {
    return nullptr;
  }
  while (!compositors.empty()) {
    auto compositor = compositors.back();
    // The makeClosed() method may add more compositors to the list.
    compositor->makeClosed();
  }
  // Flush the shared vertex buffer before executing the tasks. It may generate new resource tasks.
  context->proxyProvider()->flushSharedVertexBuffer();
  context->proxyProvider()->flushSharedInstanceBuffer();
  atlasTaskMap.clear();

  if (currentBuffer->empty()) {
    currentBuffer->reset();
    return nullptr;
  }

  auto drawingBuffer = currentBuffer;
  bufferPool.push_back(currentBuffer);
  currentBuffer = nullptr;
  for (auto iter = windowTargets.begin(); iter != windowTargets.end();) {
    if (iter->second.window.expired() || iter->second.target.expired()) {
      iter = windowTargets.erase(iter);
    } else {
      ++iter;
    }
  }
  return drawingBuffer;
}
}  // namespace tgfx
