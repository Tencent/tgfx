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

#include "TransferPixelsTask.h"
#include "gpu/ResourceAllocator.h"

namespace tgfx {
TransferPixelsTask::TransferPixelsTask(BlockAllocator* allocator,
                                       std::shared_ptr<RenderTargetProxy> source,
                                       const Rect& srcRect, std::shared_ptr<GPUBufferProxy> dest,
                                       size_t bufferSize)
    : RenderTask(allocator), source(std::move(source)), srcRect(srcRect), dest(std::move(dest)),
      bufferSize(bufferSize) {
}

void TransferPixelsTask::prepare(ResourceAllocator* resources) {
  resources->acquire(source);
  resources->acquire(dest);
}

void TransferPixelsTask::execute(CommandEncoder* encoder) {
  auto renderTarget = source->getRenderTarget();
  if (renderTarget == nullptr) {
    LOGE("TransferPixelsTask::execute() Failed to get the source render target!");
    return;
  }
  auto readbackBuffer =
      BufferResource::FindOrCreate(dest->getContext(), bufferSize, GPUBufferUsage::READBACK);
  if (readbackBuffer == nullptr) {
    LOGE("TransferPixelsTask::execute() Failed to create the readback buffer!");
    return;
  }
  auto buffer = readbackBuffer->gpuBuffer();
  // An abandoned readback may leave a recycled buffer mapped.
  buffer->unmap();
  if (!encoder->copyTextureToBuffer(renderTarget->getSampleTexture(), srcRect, std::move(buffer))) {
    LOGE("TransferPixelsTask::execute() Failed to record the readback copy!");
    return;
  }
  // Recording the copy is not proof that the batch will be submitted; publish it only after the
  // encoder finishes successfully so a failed batch cannot hand out an unwritten buffer.
  pendingBuffer = std::move(readbackBuffer);
}

void TransferPixelsTask::onSubmitted(bool submitted) {
  if (submitted) {
    dest->resource = std::move(pendingBuffer);
  } else {
    pendingBuffer = nullptr;
  }
}
}  // namespace tgfx
