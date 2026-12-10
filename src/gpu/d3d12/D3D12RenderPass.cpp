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

#include "D3D12RenderPass.h"
#include <algorithm>
#include "D3D12Buffer.h"
#include "D3D12CommandEncoder.h"
#include "D3D12GPU.h"
#include "D3D12RenderPipeline.h"
#include "D3D12Sampler.h"
#include "D3D12Texture.h"
#include "core/utils/Log.h"
#include "tgfx/gpu/ShaderVisibility.h"

namespace tgfx {

std::shared_ptr<D3D12RenderPass> D3D12RenderPass::Make(D3D12CommandEncoder* encoder,
                                                       const RenderPassDescriptor& descriptor) {
  if (encoder == nullptr) {
    return nullptr;
  }
  auto gpu = static_cast<D3D12GPU*>(encoder->gpu());
  auto pass = std::shared_ptr<D3D12RenderPass>(new D3D12RenderPass(encoder, gpu, descriptor));
  if (!pass->initialise(descriptor)) {
    return nullptr;
  }
  return pass;
}

D3D12RenderPass::D3D12RenderPass(D3D12CommandEncoder* encoder, D3D12GPU* gpu,
                                 const RenderPassDescriptor& passDescriptor)
    : RenderPass(passDescriptor), encoder(encoder), d3d12GPU(gpu),
      commandList(encoder->d3d12CommandList()) {
}

bool D3D12RenderPass::initialise(const RenderPassDescriptor& passDescriptor) {
  if (commandList == nullptr) {
    return false;
  }
  auto device = d3d12GPU->device();

  // Step 1: Allocate RTV / DSV descriptor slots from the GPU-wide non-shader-visible rings.
  // Each render pass used to call CreateDescriptorHeap for these every time it was begun; we
  // now sub-allocate from a shared ring that is reclaimed by fence value, removing a kernel
  // round-trip per pass on the hot path. Ring slots stay valid until the next pollCompleted-
  // Submissions() retires them, so OMSetRenderTargets does not need the heap pinned in
  // FrameSession::retainedRTVDSVHeaps any more.
  uint32_t numColorAttachments = 0;
  for (auto& ca : passDescriptor.colorAttachments) {
    if (ca.texture != nullptr) {
      numColorAttachments++;
    }
  }
  bool hasDepth = (passDescriptor.depthStencilAttachment.texture != nullptr);

  D3D12DescriptorRing::Range rtvRange = {};
  if (numColorAttachments > 0) {
    rtvRange = d3d12GPU->rtvRing().allocate(numColorAttachments);
    if (!rtvRange.valid()) {
      LOGE("D3D12RenderPass: RTV ring exhausted (requested %u slots).", numColorAttachments);
      return false;
    }
  }

  D3D12DescriptorRing::Range dsvRange = {};
  if (hasDepth) {
    dsvRange = d3d12GPU->dsvRing().allocate(1);
    if (!dsvRange.valid()) {
      LOGE("D3D12RenderPass: DSV ring exhausted.");
      return false;
    }
  }

  auto rtvDescriptorSize = d3d12GPU->rtvRing().descriptorSize();

  std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> rtvHandles;
  rtvHandles.reserve(numColorAttachments);
  uint32_t fbWidth = 0;
  uint32_t fbHeight = 0;

  // First pass over color attachments: create RTV descriptors and accumulate transitions.
  // We deliberately separate this from the Clear* calls below so we can issue a single
  // ResourceBarrier for every attachment (color + depth) instead of N+1 individual calls.
  D3D12BarrierBatch entryBatch;
  for (auto& ca : passDescriptor.colorAttachments) {
    if (ca.texture == nullptr) {
      continue;
    }
    auto d3d12Tex = std::static_pointer_cast<D3D12Texture>(ca.texture);
    encoder->retainResource(d3d12Tex);
    colorAttachments.push_back(d3d12Tex);

    // Queue the transition to RENDER_TARGET. The "current" state is either COMMON (newly
    // created or coming back from sampling) or RENDER_TARGET from a preceding render pass that
    // already left it there; addTransition() collapses the latter into a no-op.
    entryBatch.addTransition(d3d12Tex->d3d12Resource(), d3d12Tex->currentState(),
                             D3D12_RESOURCE_STATE_RENDER_TARGET);
    encoder->recordTextureStateChange(d3d12Tex.get(), D3D12_RESOURCE_STATE_RENDER_TARGET);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = rtvRange.cpuStart;
    rtvHandle.ptr += static_cast<SIZE_T>(rtvHandles.size()) * rtvDescriptorSize;

    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
    rtvDesc.Format = static_cast<DXGI_FORMAT>(d3d12Tex->dxgiFormat());
    rtvDesc.ViewDimension = (d3d12Tex->sampleCount() > 1) ? D3D12_RTV_DIMENSION_TEXTURE2DMS
                                                          : D3D12_RTV_DIMENSION_TEXTURE2D;
    if (rtvDesc.ViewDimension == D3D12_RTV_DIMENSION_TEXTURE2D) {
      rtvDesc.Texture2D.MipSlice = 0;
      rtvDesc.Texture2D.PlaneSlice = 0;
    }
    device->CreateRenderTargetView(d3d12Tex->d3d12Resource(), &rtvDesc, rtvHandle);
    rtvHandles.push_back(rtvHandle);

    fbWidth = static_cast<uint32_t>(d3d12Tex->width());
    fbHeight = static_cast<uint32_t>(d3d12Tex->height());

    // Capture the optional resolve target for this attachment. A null entry keeps the parallel
    // vector aligned with colorAttachments so the onEnd() loop can match them by index.
    if (ca.resolveTexture != nullptr) {
      auto resolveTex = std::static_pointer_cast<D3D12Texture>(ca.resolveTexture);
      encoder->retainResource(resolveTex);
      resolveTextures.push_back(std::move(resolveTex));
    } else {
      resolveTextures.push_back(nullptr);
    }
  }

  D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = {};
  if (hasDepth) {
    auto d3d12Tex =
        std::static_pointer_cast<D3D12Texture>(passDescriptor.depthStencilAttachment.texture);
    encoder->retainResource(d3d12Tex);
    depthStencilAttachment = d3d12Tex;

    entryBatch.addTransition(d3d12Tex->d3d12Resource(), d3d12Tex->currentState(),
                             D3D12_RESOURCE_STATE_DEPTH_WRITE);
    encoder->recordTextureStateChange(d3d12Tex.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE);

    dsvHandle = dsvRange.cpuStart;
    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
    dsvDesc.Format = static_cast<DXGI_FORMAT>(d3d12Tex->dxgiFormat());
    dsvDesc.ViewDimension = (d3d12Tex->sampleCount() > 1) ? D3D12_DSV_DIMENSION_TEXTURE2DMS
                                                          : D3D12_DSV_DIMENSION_TEXTURE2D;
    if (dsvDesc.ViewDimension == D3D12_DSV_DIMENSION_TEXTURE2D) {
      dsvDesc.Texture2D.MipSlice = 0;
    }
    device->CreateDepthStencilView(d3d12Tex->d3d12Resource(), &dsvDesc, dsvHandle);

    if (fbWidth == 0) {
      fbWidth = static_cast<uint32_t>(d3d12Tex->width());
      fbHeight = static_cast<uint32_t>(d3d12Tex->height());
    }
  }

  // Flush every pre-pass transition in one ResourceBarrier(N, ...) call. After this point all
  // attachments are in their target state and clears are safe to issue.
  entryBatch.flush(commandList);

  // Second pass: ClearRenderTargetView / ClearDepthStencilView for any attachment with
  // LoadAction::Clear. These run after the barrier flush so the resource state is correct.
  // rtvHandles[] was populated in the order non-null colorAttachments are visited above, so we
  // walk passDescriptor.colorAttachments again with a parallel running counter — keeping this
  // O(N) instead of paying an inner search per attachment.
  size_t rtvIndex = 0;
  for (const auto& ca : passDescriptor.colorAttachments) {
    if (ca.texture == nullptr) {
      continue;
    }
    if (ca.loadAction == LoadAction::Clear) {
      const float clear[4] = {ca.clearValue.red, ca.clearValue.green, ca.clearValue.blue,
                              ca.clearValue.alpha};
      commandList->ClearRenderTargetView(rtvHandles[rtvIndex], clear, 0, nullptr);
    }
    rtvIndex++;
  }
  if (hasDepth && passDescriptor.depthStencilAttachment.loadAction == LoadAction::Clear) {
    D3D12_CLEAR_FLAGS clearFlags = D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL;
    commandList->ClearDepthStencilView(
        dsvHandle, clearFlags, passDescriptor.depthStencilAttachment.depthClearValue,
        static_cast<UINT8>(passDescriptor.depthStencilAttachment.stencilClearValue), 0, nullptr);
  }

  // Step 2: Bind render targets.
  commandList->OMSetRenderTargets(static_cast<UINT>(rtvHandles.size()),
                                  rtvHandles.empty() ? nullptr : rtvHandles.data(), FALSE,
                                  hasDepth ? &dsvHandle : nullptr);

  // Step 3: Default viewport / scissor covering the entire framebuffer.
  D3D12_VIEWPORT viewport = {};
  viewport.TopLeftX = 0.0f;
  viewport.TopLeftY = 0.0f;
  viewport.Width = static_cast<float>(fbWidth);
  viewport.Height = static_cast<float>(fbHeight);
  viewport.MinDepth = 0.0f;
  viewport.MaxDepth = 1.0f;
  commandList->RSSetViewports(1, &viewport);

  D3D12_RECT scissor = {};
  scissor.left = 0;
  scissor.top = 0;
  scissor.right = static_cast<LONG>(fbWidth);
  scissor.bottom = static_cast<LONG>(fbHeight);
  commandList->RSSetScissorRects(1, &scissor);

  // No per-pass descriptor heaps to retain any more: the RTV / DSV slots we allocated above
  // live in D3D12GPU::_rtvRing / _dsvRing, whose underlying ID3D12DescriptorHeap is owned by
  // the GPU instance and reclaimed by fence value (see pollCompletedSubmissions). Shader-
  // visible heaps were already bound to this command list in D3D12CommandEncoder::Make().
  return true;
}

GPU* D3D12RenderPass::gpu() const {
  return d3d12GPU;
}

void D3D12RenderPass::setViewport(int x, int y, int width, int height) {
  D3D12_VIEWPORT viewport = {};
  viewport.TopLeftX = static_cast<float>(x);
  viewport.TopLeftY = static_cast<float>(y);
  viewport.Width = static_cast<float>(width);
  viewport.Height = static_cast<float>(height);
  viewport.MinDepth = 0.0f;
  viewport.MaxDepth = 1.0f;
  commandList->RSSetViewports(1, &viewport);
}

void D3D12RenderPass::setScissorRect(int x, int y, int width, int height) {
  D3D12_RECT scissor = {};
  scissor.left = x;
  scissor.top = y;
  scissor.right = x + width;
  scissor.bottom = y + height;
  commandList->RSSetScissorRects(1, &scissor);
}

void D3D12RenderPass::setPipeline(std::shared_ptr<RenderPipeline> pipeline) {
  if (!pipeline) {
    return;
  }
  auto d3d12Pipeline = std::static_pointer_cast<D3D12RenderPipeline>(pipeline);
  if (currentPipeline == d3d12Pipeline) {
    return;
  }
  if (d3d12Pipeline->d3d12PipelineState() == nullptr ||
      d3d12Pipeline->d3d12RootSignature() == nullptr) {
    return;
  }
  currentPipeline = d3d12Pipeline;
  encoder->retainResource(d3d12Pipeline);
  commandList->SetPipelineState(d3d12Pipeline->d3d12PipelineState());
  commandList->SetGraphicsRootSignature(d3d12Pipeline->d3d12RootSignature());

  // Switching pipelines invalidates root parameter state, so re-flag every binding as dirty.
  for (auto& item : uniformBindings) {
    auto& ub = item.second;
    if (ub.gpuAddress != 0) {
      ub.dirty = true;
    }
  }
  for (auto& tb : textureBindings) {
    if (tb.srvTableStart.ptr != 0) {
      tb.dirty = true;
    }
    if (tb.texture != nullptr) {
      // A different pipeline may declare another stage visibility for the same logical binding.
      tb.stateDirty = true;
    }
  }
}

void D3D12RenderPass::setUniformBuffer(unsigned binding, std::shared_ptr<GPUBuffer> buffer,
                                       size_t offset, size_t /*size*/) {
  if (!buffer) {
    return;
  }
  auto d3d12Buffer = std::static_pointer_cast<D3D12Buffer>(buffer);
  encoder->retainResource(d3d12Buffer);
  auto gpuAddr = d3d12Buffer->d3d12Resource()->GetGPUVirtualAddress() + offset;
  auto& ub = uniformBindings[binding];
  if (ub.gpuAddress != gpuAddr) {
    ub.gpuAddress = gpuAddr;
    ub.dirty = true;
  }
}

void D3D12RenderPass::setTexture(unsigned binding, std::shared_ptr<Texture> texture,
                                 std::shared_ptr<Sampler> sampler) {
  if (!texture || !sampler || binding >= MaxTextureBindings) {
    return;
  }
  // setTexture only records state indexed by the public logical binding; the physical root
  // parameter is resolved from currentPipeline in flushBindingsIfNeeded() at draw time, so this
  // call may be issued before or after setPipeline().
  auto d3d12Tex = std::static_pointer_cast<D3D12Texture>(texture);
  auto d3d12Samp = std::static_pointer_cast<D3D12Sampler>(sampler);
  encoder->retainResource(d3d12Tex);
  encoder->retainResource(d3d12Samp);

  // The required shader-resource state depends on the pipeline's declared stage visibility, which
  // is not known until flushBindingsIfNeeded(). Record the texture here and transition it once, at
  // draw time, after every binding's visibility has been combined.
  auto device = d3d12GPU->device();

  // SRV slot: dedup by (resource, format, mipLevels). Repeated bindings of the same texture
  // within one render pass share a single descriptor sub-allocated from the GPU's CBV/SRV/UAV
  // ring.
  SrvCacheKey srvKey = {};
  srvKey.resource = d3d12Tex->d3d12Resource();
  srvKey.format = static_cast<DXGI_FORMAT>(d3d12Tex->dxgiFormat());
  srvKey.mipLevels = static_cast<UINT>(d3d12Tex->mipLevelCount());
  D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = {};
  auto srvIt = srvSlotCache.find(srvKey);
  if (srvIt != srvSlotCache.end()) {
    srvGpu = srvIt->second;
  } else {
    auto range = d3d12GPU->srvRing().allocate(1);
    if (!range.valid()) {
      LOGE("D3D12RenderPass::setTexture: SRV ring exhausted.");
      return;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = srvKey.format;
    srvDesc.ViewDimension = (d3d12Tex->sampleCount() > 1) ? D3D12_SRV_DIMENSION_TEXTURE2DMS
                                                          : D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (srvDesc.ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2D) {
      srvDesc.Texture2D.MostDetailedMip = 0;
      srvDesc.Texture2D.MipLevels = srvKey.mipLevels;
      srvDesc.Texture2D.PlaneSlice = 0;
      srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
    }
    device->CreateShaderResourceView(d3d12Tex->d3d12Resource(), &srvDesc, range.cpuStart);
    srvGpu = range.gpuStart;
    srvSlotCache.emplace(srvKey, srvGpu);
  }

  // Sampler GPU descriptor handle is owned by the D3D12Sampler instance and is permanent for the
  // lifetime of the GPU. setTexture() never has to allocate or write a sampler descriptor.
  D3D12_GPU_DESCRIPTOR_HANDLE sampGpu = d3d12Samp->gpuDescriptorHandle();

  auto& tb = textureBindings[binding];
  tb.srvTableStart = srvGpu;
  tb.samplerTableStart = sampGpu;
  tb.texture = d3d12Tex;
  tb.dirty = true;
  tb.stateDirty = true;
}

void D3D12RenderPass::flushBindingsIfNeeded() {
  if (!currentPipeline) {
    return;
  }
  // Resolve every pending texture's shader-resource state now that the pipeline visibility is
  // known. A texture bound by several logical bindings needs the union of their stage states, so
  // collect by resource before emitting one barrier per unique texture.
  struct RequiredTextureState {
    std::shared_ptr<D3D12Texture> texture = nullptr;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
  };
  std::unordered_map<ID3D12Resource*, RequiredTextureState> requiredStates = {};
  for (unsigned binding = 0; binding < MaxTextureBindings; ++binding) {
    auto& tb = textureBindings[binding];
    if (!tb.stateDirty || tb.texture == nullptr) {
      continue;
    }
    tb.stateDirty = false;
    const auto visibility = currentPipeline->getTextureVisibility(binding);
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    if ((visibility & ShaderVisibility::Vertex) != 0) {
      state |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }
    if ((visibility & ShaderVisibility::Fragment) != 0) {
      state |= D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }
    if (state == D3D12_RESOURCE_STATE_COMMON) {
      continue;
    }
    auto& required = requiredStates[tb.texture->d3d12Resource()];
    required.texture = tb.texture;
    required.state |= state;
  }
  for (auto& item : requiredStates) {
    auto& required = item.second;
    auto current = required.texture->currentState();
    if (current != required.state) {
      pendingBarriers.addTransition(required.texture->d3d12Resource(), current, required.state);
      encoder->recordTextureStateChange(required.texture.get(), required.state);
    }
    if (std::find(shaderResourceTextures.begin(), shaderResourceTextures.end(), required.texture) ==
        shaderResourceTextures.end()) {
      shaderResourceTextures.push_back(required.texture);
    }
  }
  // Issue every queued state transition in a single ResourceBarrier(N, ...) call right before the
  // draw, so the driver can collapse redundant cache operations.
  pendingBarriers.flush(commandList);

  // Apply uniform CBVs — one root constant buffer view per dirty uniform binding.
  for (auto& item : uniformBindings) {
    auto binding = item.first;
    auto& ub = item.second;
    if (!ub.dirty) {
      continue;
    }
    auto rootIndices = currentPipeline->getUniformRootParameterIndices(binding);
    if (rootIndices != nullptr) {
      for (auto rootIndex : *rootIndices) {
        commandList->SetGraphicsRootConstantBufferView(rootIndex, ub.gpuAddress);
      }
    }
    ub.dirty = false;
  }

  // Apply texture/sampler descriptor tables. Each texture binding occupies two consecutive root
  // parameters in our root signature: an SRV table (in the CBV/SRV/UAV heap) and a Sampler table
  // (in the Sampler heap). We bind both with separate SetGraphicsRootDescriptorTable calls.
  for (unsigned i = 0; i < MaxTextureBindings; i++) {
    auto& tb = textureBindings[i];
    if (!tb.dirty) {
      continue;
    }
    auto srvRoot = currentPipeline->getTextureRootParameterIndex(i);
    auto samplerRoot = currentPipeline->getSamplerRootParameterIndex(i);
    if (srvRoot != UINT32_MAX) {
      commandList->SetGraphicsRootDescriptorTable(srvRoot, tb.srvTableStart);
    }
    if (samplerRoot != UINT32_MAX) {
      commandList->SetGraphicsRootDescriptorTable(samplerRoot, tb.samplerTableStart);
    }
    tb.dirty = false;
  }
}

void D3D12RenderPass::setVertexBuffer(unsigned slot, std::shared_ptr<GPUBuffer> buffer,
                                      size_t offset) {
  if (!buffer) {
    return;
  }
  if (!currentPipeline) {
    LOGE("D3D12RenderPass::setVertexBuffer: setPipeline must be called first.");
    return;
  }
  auto d3d12Buffer = std::static_pointer_cast<D3D12Buffer>(buffer);
  // Guard against the size_t subtraction below underflowing. Unlike Vulkan/Metal where the
  // backing API consumes (buffer, offset) directly, D3D12 expects us to compute SizeInBytes
  // ourselves; an offset at or past the buffer end would wrap to ~0 and the UINT cast would
  // then publish a 4 GB range to the GPU.
  auto bufferSize = d3d12Buffer->size();
  if (offset >= bufferSize) {
    LOGE("D3D12RenderPass::setVertexBuffer: offset %zu is out of range (buffer size=%zu).", offset,
         bufferSize);
    return;
  }
  encoder->retainResource(d3d12Buffer);

  D3D12_VERTEX_BUFFER_VIEW view = {};
  view.BufferLocation = d3d12Buffer->d3d12Resource()->GetGPUVirtualAddress() + offset;
  view.SizeInBytes = static_cast<UINT>(bufferSize - offset);
  // D3D12 requires the per-vertex stride at draw time. We sourced it from the bound pipeline's
  // VertexBufferLayout when the pipeline was built. The Vulkan backend keeps stride implicit in
  // the VkPipeline's vertex input description; for D3D12 we must echo it back here.
  view.StrideInBytes = currentPipeline->getVertexStride(slot);
  commandList->IASetVertexBuffers(slot, 1, &view);
}

void D3D12RenderPass::setIndexBuffer(std::shared_ptr<GPUBuffer> buffer, IndexFormat format) {
  if (!buffer) {
    return;
  }
  auto d3d12Buffer = std::static_pointer_cast<D3D12Buffer>(buffer);
  // Reject empty buffers up front: passing SizeInBytes=0 to IASetIndexBuffer leaves the index
  // buffer effectively unset and later draws would silently produce no primitives. Mirrors the
  // defensive offset check in setVertexBuffer.
  auto bufferSize = d3d12Buffer->size();
  if (bufferSize == 0) {
    LOGE("D3D12RenderPass::setIndexBuffer: buffer has zero size.");
    return;
  }
  encoder->retainResource(d3d12Buffer);

  D3D12_INDEX_BUFFER_VIEW view = {};
  view.BufferLocation = d3d12Buffer->d3d12Resource()->GetGPUVirtualAddress();
  view.SizeInBytes = static_cast<UINT>(bufferSize);
  view.Format = (format == IndexFormat::UInt32) ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
  commandList->IASetIndexBuffer(&view);
}

void D3D12RenderPass::setStencilReference(uint32_t reference) {
  commandList->OMSetStencilRef(reference);
}

void D3D12RenderPass::draw(PrimitiveType primitiveType, uint32_t vertexCount,
                           uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
  if (!currentPipeline) {
    LOGE("D3D12RenderPass::draw: setPipeline must be called first.");
    return;
  }
  auto topology = ToD3D12PrimitiveTopology(primitiveType);
  if (!primitiveTopologySet || topology != currentTopology) {
    commandList->IASetPrimitiveTopology(topology);
    currentTopology = topology;
    primitiveTopologySet = true;
  }
  flushBindingsIfNeeded();
  commandList->DrawInstanced(vertexCount, instanceCount, firstVertex, firstInstance);
}

void D3D12RenderPass::drawIndexed(PrimitiveType primitiveType, uint32_t indexCount,
                                  uint32_t instanceCount, uint32_t firstIndex, int32_t baseVertex,
                                  uint32_t firstInstance) {
  if (!currentPipeline) {
    LOGE("D3D12RenderPass::drawIndexed: setPipeline must be called first.");
    return;
  }
  auto topology = ToD3D12PrimitiveTopology(primitiveType);
  if (!primitiveTopologySet || topology != currentTopology) {
    commandList->IASetPrimitiveTopology(topology);
    currentTopology = topology;
    primitiveTopologySet = true;
  }
  flushBindingsIfNeeded();
  commandList->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, baseVertex,
                                    firstInstance);
}

void D3D12RenderPass::onEnd() {
  // Should not happen in normal flow (every draw flushes pendingBarriers), but guard against
  // a render pass that ends without any draws ever recorded.
  pendingBarriers.flush(commandList);

  // Step 1: collect the pre-resolve transitions for every MSAA color attachment that has a
  // resolveTexture, then issue them in a single ResourceBarrier(N, ...) before the actual
  // ResolveSubresource calls. Driver state requirements are RESOLVE_SOURCE for the multi-sample
  // source and RESOLVE_DEST for the single-sample destination; both are restored to COMMON
  // afterwards in step 3, mirroring Vulkan's pResolveAttachments behaviour.
  D3D12BarrierBatch resolveBatch;
  for (size_t i = 0; i < colorAttachments.size(); i++) {
    if (i >= resolveTextures.size() || resolveTextures[i] == nullptr) {
      continue;
    }
    auto& src = colorAttachments[i];
    auto& resolveDst = resolveTextures[i];
    if (src->sampleCount() <= 1 || resolveDst->sampleCount() != 1) {
      static bool warned = false;
      if (!warned) {
        LOGE(
            "D3D12RenderPass::onEnd: MSAA resolve requires source sampleCount > 1 and destination "
            "sampleCount == 1, skipping resolve (subsequent mismatches silently dropped).");
        warned = true;
      }
      continue;
    }
    auto srcState = src->currentState();
    if (srcState != D3D12_RESOURCE_STATE_RESOLVE_SOURCE) {
      resolveBatch.addTransition(src->d3d12Resource(), srcState,
                                 D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
      encoder->recordTextureStateChange(src.get(), D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
    }
    auto dstState = resolveDst->currentState();
    if (dstState != D3D12_RESOURCE_STATE_RESOLVE_DEST) {
      resolveBatch.addTransition(resolveDst->d3d12Resource(), dstState,
                                 D3D12_RESOURCE_STATE_RESOLVE_DEST);
      encoder->recordTextureStateChange(resolveDst.get(), D3D12_RESOURCE_STATE_RESOLVE_DEST);
    }
  }
  resolveBatch.flush(commandList);

  // Step 2: do the actual MSAA resolves now that every source/destination is in the right state.
  for (size_t i = 0; i < colorAttachments.size(); i++) {
    if (i >= resolveTextures.size() || resolveTextures[i] == nullptr) {
      continue;
    }
    auto& src = colorAttachments[i];
    auto& resolveDst = resolveTextures[i];
    // sampleCount validation is already done in Step 1 with a one-time LOGE; guard with the same
    // condition here to stay in sync with the barrier loop above.
    if (src->sampleCount() <= 1 || resolveDst->sampleCount() != 1) {
      continue;
    }
    commandList->ResolveSubresource(resolveDst->d3d12Resource(), 0, src->d3d12Resource(), 0,
                                    static_cast<DXGI_FORMAT>(src->dxgiFormat()));
    // The two zeros above are dst / src subresource indices. tgfx render targets are flat 2D
    // textures (no array, MSAA targets are mip-locked to 1), so subresource 0 is the only valid
    // index. Vulkan's pResolveAttachments and Metal's resolve attachments make the same
    // assumption.
  }

  // Step 3: collapse every "back to COMMON" transition (color attachments, resolve targets,
  // depth stencil, sampled textures) into a single ResourceBarrier. The next consumer
  // (sample, copy, present) will issue its own transition from COMMON to whatever state it
  // needs. D3D12 implicitly decays buffers and simultaneous-access textures to COMMON after
  // the command list executes; explicitly issuing the matching CPU-side transition keeps our
  // tracker aligned with the runtime so subsequent passes don't trip "Before state mismatch"
  // barriers.
  D3D12BarrierBatch finalBatch;
  for (auto& tex : colorAttachments) {
    if (tex == nullptr) continue;
    auto current = tex->currentState();
    if (current != D3D12_RESOURCE_STATE_COMMON) {
      finalBatch.addTransition(tex->d3d12Resource(), current, D3D12_RESOURCE_STATE_COMMON);
      encoder->recordTextureStateChange(tex.get(), D3D12_RESOURCE_STATE_COMMON);
    }
  }
  for (auto& tex : resolveTextures) {
    if (tex == nullptr) continue;
    auto current = tex->currentState();
    if (current != D3D12_RESOURCE_STATE_COMMON) {
      finalBatch.addTransition(tex->d3d12Resource(), current, D3D12_RESOURCE_STATE_COMMON);
      encoder->recordTextureStateChange(tex.get(), D3D12_RESOURCE_STATE_COMMON);
    }
  }
  if (depthStencilAttachment != nullptr) {
    auto current = depthStencilAttachment->currentState();
    if (current != D3D12_RESOURCE_STATE_COMMON) {
      finalBatch.addTransition(depthStencilAttachment->d3d12Resource(), current,
                               D3D12_RESOURCE_STATE_COMMON);
      encoder->recordTextureStateChange(depthStencilAttachment.get(), D3D12_RESOURCE_STATE_COMMON);
    }
  }
  for (auto& tex : shaderResourceTextures) {
    if (tex == nullptr) continue;
    auto current = tex->currentState();
    if (current != D3D12_RESOURCE_STATE_COMMON) {
      finalBatch.addTransition(tex->d3d12Resource(), current, D3D12_RESOURCE_STATE_COMMON);
      encoder->recordTextureStateChange(tex.get(), D3D12_RESOURCE_STATE_COMMON);
    }
  }
  finalBatch.flush(commandList);
}

}  // namespace tgfx
