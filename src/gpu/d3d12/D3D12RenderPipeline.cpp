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

#include "D3D12RenderPipeline.h"
#include <d3dcompiler.h>
#include <vector>
#include "D3D12GPU.h"
#include "D3D12ShaderModule.h"
#include "core/utils/Log.h"
#include "tgfx/gpu/ColorWriteMask.h"
#include "tgfx/gpu/ShaderVisibility.h"

namespace tgfx {

// Map a TGFX ShaderVisibility bitmask to the D3D12 single-stage enum used by root parameters.
// D3D12 only allows a single visibility per root parameter; combinations fall back to ALL.
static D3D12_SHADER_VISIBILITY ToD3D12ShaderVisibility(uint32_t visibility) {
  if (visibility == ShaderVisibility::Vertex) {
    return D3D12_SHADER_VISIBILITY_VERTEX;
  }
  if (visibility == ShaderVisibility::Fragment) {
    return D3D12_SHADER_VISIBILITY_PIXEL;
  }
  return D3D12_SHADER_VISIBILITY_ALL;
}

static UINT8 ToD3D12RenderTargetWriteMask(uint32_t mask) {
  UINT8 result = 0;
  if (mask & ColorWriteMask::RED) result |= D3D12_COLOR_WRITE_ENABLE_RED;
  if (mask & ColorWriteMask::GREEN) result |= D3D12_COLOR_WRITE_ENABLE_GREEN;
  if (mask & ColorWriteMask::BLUE) result |= D3D12_COLOR_WRITE_ENABLE_BLUE;
  if (mask & ColorWriteMask::ALPHA) result |= D3D12_COLOR_WRITE_ENABLE_ALPHA;
  return result;
}

// True when the descriptor declares any non-default stencil state, matching the same predicate
// used by the Vulkan backend so that pipeline state is consistent across backends.
static bool HasNonTrivialStencilState(const DepthStencilDescriptor& ds) {
  return ds.stencilFront.compare != CompareFunction::Always ||
         ds.stencilBack.compare != CompareFunction::Always ||
         ds.stencilFront.failOp != StencilOperation::Keep ||
         ds.stencilFront.passOp != StencilOperation::Keep ||
         ds.stencilFront.depthFailOp != StencilOperation::Keep ||
         ds.stencilBack.failOp != StencilOperation::Keep ||
         ds.stencilBack.passOp != StencilOperation::Keep ||
         ds.stencilBack.depthFailOp != StencilOperation::Keep;
}

std::shared_ptr<D3D12RenderPipeline> D3D12RenderPipeline::Make(
    D3D12GPU* gpu, const RenderPipelineDescriptor& descriptor) {
  if (gpu == nullptr) {
    return nullptr;
  }
  if (!descriptor.vertex.module || !descriptor.fragment.module) {
    LOGE("D3D12RenderPipeline: vertex or fragment shader module is missing.");
    return nullptr;
  }
  auto pipeline = gpu->makeResource<D3D12RenderPipeline>(gpu, descriptor);
  if (pipeline->pipelineState == nullptr) {
    return nullptr;
  }
  return pipeline;
}

D3D12RenderPipeline::D3D12RenderPipeline(D3D12GPU* gpu,
                                         const RenderPipelineDescriptor& descriptor) {
  if (!createRootSignature(gpu, descriptor)) {
    return;
  }
  if (!createPipelineState(gpu, descriptor)) {
    return;
  }
}

void D3D12RenderPipeline::onRelease(D3D12GPU*) {
  pipelineState = nullptr;
  rootSignature = nullptr;
}

const std::vector<uint32_t>* D3D12RenderPipeline::getUniformRootParameterIndices(
    unsigned binding) const {
  auto it = uniformRootParameterIndices.find(binding);
  return it != uniformRootParameterIndices.end() ? &it->second : nullptr;
}

uint32_t D3D12RenderPipeline::getTextureRootParameterIndex(unsigned binding) const {
  auto it = textureRootParameterIndex.find(binding);
  return it != textureRootParameterIndex.end() ? it->second : UINT32_MAX;
}

uint32_t D3D12RenderPipeline::getSamplerRootParameterIndex(unsigned binding) const {
  auto it = samplerRootParameterIndex.find(binding);
  return it != samplerRootParameterIndex.end() ? it->second : UINT32_MAX;
}

uint32_t D3D12RenderPipeline::getTextureVisibility(unsigned binding) const {
  auto it = textureVisibility.find(binding);
  return it != textureVisibility.end() ? it->second : 0;
}

bool D3D12RenderPipeline::createRootSignature(D3D12GPU* gpu,
                                              const RenderPipelineDescriptor& descriptor) {
  if (descriptor.layout.textureSamplers.size() > MaxTextureBindings) {
    LOGE("D3D12RenderPipeline: too many texture bindings.");
    return false;
  }
  // Resolve the public logical uniform-block bindings into per-stage CBV registers. The shared
  // resolver enforces the OpenGL program-level binding contract (name-keyed, program-wide) for
  // both explicit and automatic layouts, and rejects layouts naming a block a stage never
  // declares.
  auto vertexShader = std::static_pointer_cast<D3D12ShaderModule>(descriptor.vertex.module);
  auto fragmentShader = std::static_pointer_cast<D3D12ShaderModule>(descriptor.fragment.module);
  std::map<unsigned, UniformSlotMapping> uniformSlots;
  std::string error;
  if (!ResolveUniformSlots(vertexShader.get(), fragmentShader.get(),
                           descriptor.layout.uniformBlocks, uniformSlots, error)) {
    LOGE("D3D12RenderPipeline: %s.", error.c_str());
    return false;
  }

  std::vector<uint8_t> shapeKey;
  // Reserve roughly: 1 byte UBO count + 2 bytes per UBO (vertex register + fragment register) +
  // 1 byte sampler count + 1 byte per sampler (visibility) + 1 byte vertex info register.
  shapeKey.reserve(3 + uniformSlots.size() * 2 + descriptor.layout.textureSamplers.size());

  // Walk logical bindings in ascending order (std::map is ordered) so root-parameter indices are
  // deterministic and match the order used both here and when serialising below.
  uint32_t paramCursor = 0;
  shapeKey.push_back(static_cast<uint8_t>(uniformSlots.size()));
  for (const auto& [logicalBinding, mapping] : uniformSlots) {
    uint8_t vertexRegister =
        mapping.vertexSlot.has_value() ? static_cast<uint8_t>(*mapping.vertexSlot) : 0xFF;
    uint8_t fragmentRegister =
        mapping.fragmentSlot.has_value() ? static_cast<uint8_t>(*mapping.fragmentSlot) : 0xFF;
    if (vertexRegister != 0xFF) {
      uniformRootParameterIndices[logicalBinding].push_back(paramCursor++);
    }
    if (fragmentRegister != 0xFF) {
      uniformRootParameterIndices[logicalBinding].push_back(paramCursor++);
    }
    shapeKey.push_back(vertexRegister);
    shapeKey.push_back(fragmentRegister);
  }

  shapeKey.push_back(static_cast<uint8_t>(descriptor.layout.textureSamplers.size()));
  for (const auto& entry : descriptor.layout.textureSamplers) {
    uint32_t srvParamIndex = paramCursor++;
    uint32_t samplerParamIndex = paramCursor++;
    textureRootParameterIndex[entry.binding] = srvParamIndex;
    samplerRootParameterIndex[entry.binding] = samplerParamIndex;
    textureVisibility[entry.binding] = entry.visibility;
    // Encode each sampler binding's D3D12-mapped visibility into the shape key. Without this
    // two pipelines that differ only in vertex/fragment-only sampler visibility would collide
    // on the cached root signature once the SRV/Sampler root parameters below honour
    // entry.visibility. Using ToD3D12ShaderVisibility keeps the key collapsible when different
    // source visibility values map to the same D3D12_SHADER_VISIBILITY.
    shapeKey.push_back(static_cast<uint8_t>(ToD3D12ShaderVisibility(entry.visibility)));
  }

  const auto vertexInfo = vertexShader->vertexInfoRegister();
  shapeKey.push_back(static_cast<uint8_t>(vertexInfo));
  if (vertexInfo != UINT32_MAX) {
    _vertexInfoRootIndex = paramCursor;
  }

  // Cache hit: reuse the existing D3D12 root signature object. Different pipelines sharing the
  // same binding shape (e.g. all single-texture fragment-only shaders) end up referencing one
  // ID3D12RootSignature, saving SerializeRootSignature + CreateRootSignature on every PSO.
  if (auto cached = gpu->findRootSignature(shapeKey); cached != nullptr) {
    rootSignature = std::move(cached);
    return true;
  }

  // Cache miss: build the root signature description from scratch and serialise it.
  std::vector<D3D12_ROOT_PARAMETER> rootParameters;
  // Each texture binding contributes two descriptor tables (SRV + Sampler) that live in different
  // descriptor heap types. They cannot share one D3D12_ROOT_PARAMETER because each table can only
  // reference a single heap. We therefore store each range in its own array entry; the
  // D3D12_ROOT_PARAMETER references the array by pointer, so the storage must outlive the
  // SerializeRootSignature call. reserve() keeps pointers stable across emplace_back().
  std::vector<D3D12_DESCRIPTOR_RANGE> srvRanges;
  std::vector<D3D12_DESCRIPTOR_RANGE> samplerRanges;
  srvRanges.reserve(descriptor.layout.textureSamplers.size());
  samplerRanges.reserve(descriptor.layout.textureSamplers.size());

  for (const auto& [logicalBinding, mapping] : uniformSlots) {
    (void)logicalBinding;
    if (mapping.vertexSlot.has_value()) {
      D3D12_ROOT_PARAMETER param = {};
      param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      param.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
      param.Descriptor.ShaderRegister = *mapping.vertexSlot;
      param.Descriptor.RegisterSpace = 0;
      rootParameters.push_back(param);
    }
    if (mapping.fragmentSlot.has_value()) {
      D3D12_ROOT_PARAMETER param = {};
      param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      param.Descriptor.ShaderRegister = *mapping.fragmentSlot;
      param.Descriptor.RegisterSpace = 0;
      rootParameters.push_back(param);
    }
  }

  unsigned rangeRegister = 0;
  for (const auto& entry : descriptor.layout.textureSamplers) {
    auto& srvRange = srvRanges.emplace_back();
    srvRange = {};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 1;
    srvRange.BaseShaderRegister = rangeRegister;
    srvRange.RegisterSpace = 0;
    srvRange.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER srvParam = {};
    srvParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    // Honour the caller-declared visibility instead of forcing pixel-only. Vertex texture
    // sampling (noise / displacement / geometry LOD lookups) needs SRVs visible to the vertex
    // stage; the per-entry shapeKey above already partitions the cache so different visibility
    // shapes do not collide.
    srvParam.ShaderVisibility = ToD3D12ShaderVisibility(entry.visibility);
    srvParam.DescriptorTable.NumDescriptorRanges = 1;
    srvParam.DescriptorTable.pDescriptorRanges = &srvRange;
    rootParameters.push_back(srvParam);

    auto& samplerRange = samplerRanges.emplace_back();
    samplerRange = {};
    samplerRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    samplerRange.NumDescriptors = 1;
    samplerRange.BaseShaderRegister = rangeRegister;
    samplerRange.RegisterSpace = 0;
    samplerRange.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER samplerParam = {};
    samplerParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    samplerParam.ShaderVisibility = ToD3D12ShaderVisibility(entry.visibility);
    samplerParam.DescriptorTable.NumDescriptorRanges = 1;
    samplerParam.DescriptorTable.pDescriptorRanges = &samplerRange;
    rootParameters.push_back(samplerParam);

    rangeRegister++;
  }

  if (vertexInfo != UINT32_MAX) {
    D3D12_ROOT_PARAMETER param = {};
    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    param.Constants = {vertexInfo, 0, 2};
    param.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    rootParameters.push_back(param);
  }

  D3D12_ROOT_SIGNATURE_DESC rootSigDesc = {};
  rootSigDesc.NumParameters = static_cast<UINT>(rootParameters.size());
  rootSigDesc.pParameters = rootParameters.empty() ? nullptr : rootParameters.data();
  rootSigDesc.NumStaticSamplers = 0;
  rootSigDesc.pStaticSamplers = nullptr;
  rootSigDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

  ComPtr<ID3DBlob> blob = nullptr;
  ComPtr<ID3DBlob> errorBlob = nullptr;
  auto hr =
      D3D12SerializeRootSignature(&rootSigDesc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errorBlob);
  if (FAILED(hr)) {
    if (errorBlob != nullptr) {
      LOGE("D3D12RenderPipeline: D3D12SerializeRootSignature failed (HRESULT=0x%08X): %s",
           static_cast<unsigned>(hr), static_cast<const char*>(errorBlob->GetBufferPointer()));
    } else {
      LOGE("D3D12RenderPipeline: D3D12SerializeRootSignature failed (HRESULT=0x%08X).",
           static_cast<unsigned>(hr));
    }
    return false;
  }

  hr = gpu->device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&rootSignature));
  if (FAILED(hr)) {
    LOGE("D3D12RenderPipeline: CreateRootSignature failed (HRESULT=0x%08X).",
         static_cast<unsigned>(hr));
    rootSignature = nullptr;
    return false;
  }
  // Publish the freshly-built root signature so subsequent pipelines with the same shape hit
  // the cache. The map keeps an additional ComPtr reference; the pipeline retains its own
  // reference via the rootSignature member, so the object outlives whichever owner is dropped
  // first.
  gpu->cacheRootSignature(std::move(shapeKey), rootSignature);
  return true;
}

bool D3D12RenderPipeline::createPipelineState(D3D12GPU* gpu,
                                              const RenderPipelineDescriptor& descriptor) {
  auto vertexShader = std::static_pointer_cast<D3D12ShaderModule>(descriptor.vertex.module);
  auto fragmentShader = std::static_pointer_cast<D3D12ShaderModule>(descriptor.fragment.module);
  auto vsBytecode = vertexShader->shaderBytecode();
  auto psBytecode = fragmentShader->shaderBytecode();
  if (vsBytecode.pShaderBytecode == nullptr || psBytecode.pShaderBytecode == nullptr) {
    LOGE("D3D12RenderPipeline: shader module produced empty bytecode.");
    return false;
  }

  // Vertex input layout. Semantic names match the SPIRV-Cross HLSL convention of TEXCOORD{N},
  // where N is the attribute's shader input slot: the explicit shaderLocations list when the
  // descriptor carries one (the precompiled path, whose variants may skip numbers — a
  // conditional attribute compiled out of the variant leaves a hole), consecutive indices
  // otherwise (the runtime-built shaders' dense convention). The same data flow the
  // Vulkan/Metal/OpenGL/WebGPU pipelines use.
  std::vector<D3D12_INPUT_ELEMENT_DESC> inputElements;
  uint32_t globalLocation = 0;
  vertexStrides.assign(descriptor.vertex.bufferLayouts.size(), 0);
  for (uint32_t i = 0; i < static_cast<uint32_t>(descriptor.vertex.bufferLayouts.size()); i++) {
    const auto& layout = descriptor.vertex.bufferLayouts[i];
    uint32_t offset = 0;
    for (size_t j = 0; j < layout.attributes.size(); j++) {
      const auto& attr = layout.attributes[j];
      const uint32_t attributeOffset = offset;
      offset += static_cast<uint32_t>(attr.size());
      uint32_t semanticIndex =
          layout.shaderLocations.empty() ? globalLocation : layout.shaderLocations[j];
      ++globalLocation;
      // D3D12 requires every input element to reference a semantic the vertex shader's input
      // signature actually declares (CreateGraphicsPipelineState returns E_INVALIDARG
      // otherwise), which is stricter than the other backends: an attribute parked on a spare
      // location the shader never reads — the precompiled subset convention — is left out of
      // the layout instead of bound. Its bytes still advance the offset above, so the
      // buffer-side layout is unchanged.
      if (!vertexShader->hasInputSemantic(semanticIndex)) {
        continue;
      }
      D3D12_INPUT_ELEMENT_DESC element = {};
      element.SemanticName = "TEXCOORD";
      element.SemanticIndex = semanticIndex;
      element.Format = ToD3D12VertexFormat(attr.format());
      if (element.Format == DXGI_FORMAT_UNKNOWN) {
        LOGE("D3D12: unsupported vertex format %d at TEXCOORD%u.", static_cast<int>(attr.format()),
             semanticIndex);
        return false;
      }
      element.InputSlot = i;
      element.AlignedByteOffset = attributeOffset;
      element.InputSlotClass = (layout.stepMode == VertexStepMode::Instance)
                                   ? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA
                                   : D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
      element.InstanceDataStepRate = (layout.stepMode == VertexStepMode::Instance) ? 1 : 0;
      inputElements.push_back(element);
    }
    // Fall back to the computed attribute total when the descriptor leaves stride at zero, which
    // is the same convention the Vulkan/Metal backends use.
    vertexStrides[i] = static_cast<uint32_t>(layout.stride > 0 ? layout.stride : offset);
  }

  D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
  psoDesc.pRootSignature = rootSignature.Get();
  psoDesc.VS = vsBytecode;
  psoDesc.PS = psBytecode;

  // Blend state — one entry per color attachment.
  psoDesc.BlendState.AlphaToCoverageEnable =
      descriptor.multisample.alphaToCoverageEnabled ? TRUE : FALSE;
  psoDesc.BlendState.IndependentBlendEnable =
      (descriptor.fragment.colorAttachments.size() > 1) ? TRUE : FALSE;
  for (size_t i = 0; i < descriptor.fragment.colorAttachments.size() &&
                     i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;
       i++) {
    const auto& ca = descriptor.fragment.colorAttachments[i];
    auto& rt = psoDesc.BlendState.RenderTarget[i];
    rt.BlendEnable = ca.blendEnable ? TRUE : FALSE;
    rt.LogicOpEnable = FALSE;
    rt.SrcBlend = ToD3D12BlendFactor(ca.srcColorBlendFactor);
    rt.DestBlend = ToD3D12BlendFactor(ca.dstColorBlendFactor);
    rt.BlendOp = ToD3D12BlendOperation(ca.colorBlendOp);
    rt.SrcBlendAlpha = ToD3D12BlendFactorAlpha(ca.srcAlphaBlendFactor);
    rt.DestBlendAlpha = ToD3D12BlendFactorAlpha(ca.dstAlphaBlendFactor);
    rt.BlendOpAlpha = ToD3D12BlendOperation(ca.alphaBlendOp);
    rt.LogicOp = D3D12_LOGIC_OP_NOOP;
    rt.RenderTargetWriteMask = ToD3D12RenderTargetWriteMask(ca.colorWriteMask);
  }

  psoDesc.SampleMask = descriptor.multisample.mask;

  // Rasterizer.
  psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
  psoDesc.RasterizerState.CullMode = ToD3D12CullMode(descriptor.primitive.cullMode);
  psoDesc.RasterizerState.FrontCounterClockwise =
      ToD3D12FrontCounterClockwise(descriptor.primitive.frontFace) ? TRUE : FALSE;
  psoDesc.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
  psoDesc.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
  psoDesc.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
  psoDesc.RasterizerState.DepthClipEnable = TRUE;
  psoDesc.RasterizerState.MultisampleEnable = (descriptor.multisample.count > 1) ? TRUE : FALSE;
  psoDesc.RasterizerState.AntialiasedLineEnable = FALSE;
  psoDesc.RasterizerState.ForcedSampleCount = 0;
  psoDesc.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

  // Depth-stencil. Depth test follows the same enable predicate as VulkanRenderPipeline.
  bool depthTestEnable = (descriptor.depthStencil.depthCompare != CompareFunction::Always) ||
                         descriptor.depthStencil.depthWriteEnabled;
  psoDesc.DepthStencilState.DepthEnable = depthTestEnable ? TRUE : FALSE;
  psoDesc.DepthStencilState.DepthWriteMask = descriptor.depthStencil.depthWriteEnabled
                                                 ? D3D12_DEPTH_WRITE_MASK_ALL
                                                 : D3D12_DEPTH_WRITE_MASK_ZERO;
  psoDesc.DepthStencilState.DepthFunc =
      ToD3D12CompareFunction(descriptor.depthStencil.depthCompare);
  psoDesc.DepthStencilState.StencilEnable =
      HasNonTrivialStencilState(descriptor.depthStencil) ? TRUE : FALSE;
  psoDesc.DepthStencilState.StencilReadMask =
      static_cast<UINT8>(descriptor.depthStencil.stencilReadMask);
  psoDesc.DepthStencilState.StencilWriteMask =
      static_cast<UINT8>(descriptor.depthStencil.stencilWriteMask);
  psoDesc.DepthStencilState.FrontFace.StencilFailOp =
      ToD3D12StencilOperation(descriptor.depthStencil.stencilFront.failOp);
  psoDesc.DepthStencilState.FrontFace.StencilDepthFailOp =
      ToD3D12StencilOperation(descriptor.depthStencil.stencilFront.depthFailOp);
  psoDesc.DepthStencilState.FrontFace.StencilPassOp =
      ToD3D12StencilOperation(descriptor.depthStencil.stencilFront.passOp);
  psoDesc.DepthStencilState.FrontFace.StencilFunc =
      ToD3D12CompareFunction(descriptor.depthStencil.stencilFront.compare);
  psoDesc.DepthStencilState.BackFace.StencilFailOp =
      ToD3D12StencilOperation(descriptor.depthStencil.stencilBack.failOp);
  psoDesc.DepthStencilState.BackFace.StencilDepthFailOp =
      ToD3D12StencilOperation(descriptor.depthStencil.stencilBack.depthFailOp);
  psoDesc.DepthStencilState.BackFace.StencilPassOp =
      ToD3D12StencilOperation(descriptor.depthStencil.stencilBack.passOp);
  psoDesc.DepthStencilState.BackFace.StencilFunc =
      ToD3D12CompareFunction(descriptor.depthStencil.stencilBack.compare);

  // TEXCOORD indices can be sparse. Count only elements consumed by the shader.
  if (inputElements.size() > D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT) {
    LOGE("D3D12: too many active vertex elements (%zu).", inputElements.size());
    return false;
  }
  psoDesc.InputLayout.pInputElementDescs = inputElements.empty() ? nullptr : inputElements.data();
  psoDesc.InputLayout.NumElements = static_cast<UINT>(inputElements.size());
  // Strip cut and topology type live on the PSO in D3D12, but tgfx exposes IndexFormat and
  // PrimitiveType as per-draw-call state (RenderPass::setIndexBuffer / RenderPass::draw)
  // rather than fields on RenderPipelineDescriptor. The two values below therefore must be
  // chosen at PSO creation time without knowing what the eventual draws look like, so we hard
  // code them to the only combination tgfx ever uses:
  //   * IBStripCutValue=DISABLED — matches Vulkan, which sets primitiveRestartEnable=false on
  //     its PSOs. No tgfx draw op relies on 0xFFFF/0xFFFFFFFF restarting a strip.
  //   * PrimitiveTopologyType=TRIANGLE — tgfx's PrimitiveType only carries Triangles and
  //     TriangleStrip today and both collapse onto TRIANGLE at the PSO level. Once tgfx adds
  //     LINE/POINT (or moves these fields onto PrimitiveDescriptor) this branch must be
  //     revisited together with the matching IASetPrimitiveTopology call in D3D12RenderPass;
  //     until then a single PSO topology type covers every draw call.
  psoDesc.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
  psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
  psoDesc.NumRenderTargets = static_cast<UINT>(descriptor.fragment.colorAttachments.size());
  for (size_t i = 0; i < descriptor.fragment.colorAttachments.size() &&
                     i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;
       i++) {
    psoDesc.RTVFormats[i] = static_cast<DXGI_FORMAT>(
        gpu->getDXGIFormat(descriptor.fragment.colorAttachments[i].format));
  }
  psoDesc.DSVFormat =
      (descriptor.depthStencil.format != PixelFormat::Unknown)
          ? static_cast<DXGI_FORMAT>(gpu->getDXGIFormat(descriptor.depthStencil.format))
          : static_cast<DXGI_FORMAT>(DXGI_FORMAT_UNKNOWN);
  psoDesc.SampleDesc.Count = static_cast<UINT>(descriptor.multisample.count);
  psoDesc.SampleDesc.Quality = 0;
  psoDesc.NodeMask = 0;
  psoDesc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;

  auto hr = gpu->device()->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pipelineState));
  if (FAILED(hr)) {
    LOGE("D3D12RenderPipeline: CreateGraphicsPipelineState failed (HRESULT=0x%08X).",
         static_cast<unsigned>(hr));
#ifdef TGFX_D3D12_DEBUG_LAYER
    // Surface debug-layer messages so the underlying validation issue is visible. These are
    // queued by the runtime when EnableDebugLayer was called before device creation.
    ComPtr<ID3D12InfoQueue> infoQueue = nullptr;
    if (SUCCEEDED(gpu->device()->QueryInterface(IID_PPV_ARGS(&infoQueue)))) {
      auto count = infoQueue->GetNumStoredMessages();
      for (UINT64 i = 0; i < count; i++) {
        SIZE_T msgLen = 0;
        infoQueue->GetMessage(i, nullptr, &msgLen);
        std::vector<char> buf(msgLen);
        auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (SUCCEEDED(infoQueue->GetMessage(i, msg, &msgLen))) {
          LOGE("  D3D12 message: %.*s", static_cast<int>(msg->DescriptionByteLength),
               msg->pDescription);
        }
      }
      infoQueue->ClearStoredMessages();
    }
#endif
    pipelineState = nullptr;
    return false;
  }
  return true;
}

}  // namespace tgfx
