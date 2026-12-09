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

#include "WebGPURenderPipeline.h"
#include "WebGPUDefines.h"
#include "WebGPUGPU.h"
#include "WebGPUShaderModule.h"
#include "WebGPUUtil.h"
#include "core/utils/Log.h"
#include "gpu/UniformData.h"
#include "tgfx/gpu/ShaderVisibility.h"

namespace tgfx {

static void OnPipelineErrorScope(WGPUErrorType type, const char* message, void*) {
  if (type != WGPUErrorType_NoError) {
    LOGE("[WebGPU Pipeline] Validation error: %s", message);
  }
}

std::shared_ptr<WebGPURenderPipeline> WebGPURenderPipeline::Make(
    WebGPUGPU* gpu, const RenderPipelineDescriptor& descriptor) {
  if (gpu == nullptr) {
    return nullptr;
  }
  auto renderPipeline = gpu->makeResource<WebGPURenderPipeline>(gpu, descriptor);
  if (renderPipeline->pipeline == nullptr) {
    return nullptr;
  }
  return renderPipeline;
}

WebGPURenderPipeline::WebGPURenderPipeline(WebGPUGPU* gpu,
                                           const RenderPipelineDescriptor& descriptor) {
  if (!createPipelineState(gpu, descriptor)) {
    LOGE("WebGPU: Failed to create render pipeline state");
  }
}

bool WebGPURenderPipeline::createPipelineState(WebGPUGPU* gpu,
                                               const RenderPipelineDescriptor& descriptor) {
  auto vertexModule = std::static_pointer_cast<WebGPUShaderModule>(descriptor.vertex.module);
  auto fragmentModule = std::static_pointer_cast<WebGPUShaderModule>(descriptor.fragment.module);
  if (vertexModule == nullptr || fragmentModule == nullptr) {
    LOGE("WebGPU: Vertex or fragment shader module is null");
    return false;
  }
  if (vertexModule->webgpuShaderModule() == nullptr ||
      fragmentModule->webgpuShaderModule() == nullptr) {
    LOGE("WebGPU: Shader compilation failed, cannot create pipeline");
    return false;
  }

  // The explicit location list is indexed per attribute below, so a list that does not cover the
  // attributes would read past its end.
  for (const auto& layout : descriptor.vertex.bufferLayouts) {
    if (!layout.shaderLocations.empty() &&
        layout.shaderLocations.size() != layout.attributes.size()) {
      LOGE(
          "WebGPURenderPipeline: shaderLocations (%zu) and attributes (%zu) disagree; the layout "
          "contract requires equal counts when the slot list is set.",
          layout.shaderLocations.size(), layout.attributes.size());
      return false;
    }
  }

  cullMode = ToWGPUCullMode(descriptor.primitive.cullMode);
  frontFace = ToWGPUFrontFace(descriptor.primitive.frontFace);

  std::vector<WGPUBindGroupLayoutEntry> groupEntries[3] = {};
  std::string error;
  if (!ResolveUniformSlots(vertexModule.get(), fragmentModule.get(),
                           descriptor.layout.uniformBlocks, uniformSlots, error)) {
    LOGE("WebGPURenderPipeline: %s.", error.c_str());
    return false;
  }
  for (const auto& [logicalBinding, mapping] : uniformSlots) {
    (void)logicalBinding;
    if (mapping.vertexSlot.has_value()) {
      WGPUBindGroupLayoutEntry layoutEntry = {};
      layoutEntry.binding = *mapping.vertexSlot;
      layoutEntry.visibility = WGPUShaderStage_Vertex;
      layoutEntry.buffer.type = WGPUBufferBindingType_Uniform;
      groupEntries[VERTEX_UBO_DESCRIPTOR_SET].push_back(layoutEntry);
    }
    if (mapping.fragmentSlot.has_value()) {
      WGPUBindGroupLayoutEntry layoutEntry = {};
      layoutEntry.binding = *mapping.fragmentSlot;
      layoutEntry.visibility = WGPUShaderStage_Fragment;
      layoutEntry.buffer.type = WGPUBufferBindingType_Uniform;
      groupEntries[FRAGMENT_UBO_DESCRIPTOR_SET].push_back(layoutEntry);
    }
  }

  unsigned samplerIndex = 0;
  for (auto& entry : descriptor.layout.textureSamplers) {
    // In the GLSL→WGSL conversion, combined samplers are split into separate texture and sampler
    // resources. The GLSL binding numbers are reassigned starting from TEXTURE_BINDING_POINT_START
    // (after uniform blocks). In WGSL, each combined sampler occupies two consecutive bindings:
    //   texture = TEXTURE_BINDING_POINT_START + samplerIndex * 2
    //   sampler = texture_binding + 1
    // entry.binding is the 0-based sampler index the precompiled path assigns; it must not be
    // reinterpreted as a WGSL binding number.
    unsigned textureBinding = TEXTURE_BINDING_POINT_START + samplerIndex * 2;
    unsigned samplerBinding = textureBinding + 1;
    samplerIndex++;
    WGPUBindGroupLayoutEntry textureEntry = {};
    textureEntry.binding = textureBinding;
    textureEntry.visibility = WGPUShaderStage_Fragment;
    textureEntry.texture.sampleType = WGPUTextureSampleType_Float;
    textureEntry.texture.viewDimension = WGPUTextureViewDimension_2D;
    groupEntries[TEXTURE_DESCRIPTOR_SET].push_back(textureEntry);

    WGPUBindGroupLayoutEntry samplerLayoutEntry = {};
    samplerLayoutEntry.binding = samplerBinding;
    samplerLayoutEntry.visibility = WGPUShaderStage_Fragment;
    samplerLayoutEntry.sampler.type = WGPUSamplerBindingType_Filtering;
    groupEntries[TEXTURE_DESCRIPTOR_SET].push_back(samplerLayoutEntry);
    textureUnits[entry.binding] = textureBinding;
  }

  for (unsigned group = 0; group < 3; group++) {
    WGPUBindGroupLayoutDescriptor bindGroupLayoutDesc = {};
    bindGroupLayoutDesc.entryCount = groupEntries[group].size();
    bindGroupLayoutDesc.entries = groupEntries[group].data();
    bindGroupLayouts[group] = wgpuDeviceCreateBindGroupLayout(gpu->device(), &bindGroupLayoutDesc);
    if (bindGroupLayouts[group] == nullptr) {
      LOGE("[WebGPU Pipeline] Failed to create bind group layout %u", group);
      return false;
    }
  }

  WGPUPipelineLayoutDescriptor pipelineLayoutDesc = {};
  pipelineLayoutDesc.bindGroupLayoutCount = 3;
  pipelineLayoutDesc.bindGroupLayouts = bindGroupLayouts;
  pipelineLayout = wgpuDeviceCreatePipelineLayout(gpu->device(), &pipelineLayoutDesc);
  if (pipelineLayout == nullptr) {
    LOGE("[WebGPU Pipeline] Failed to create pipeline layout");
    return false;
  }

  // Configure vertex state.
  std::vector<WGPUVertexBufferLayout> vertexBuffers = {};
  std::vector<std::vector<WGPUVertexAttribute>> allAttributes = {};

  uint32_t globalShaderLocation = 0;
  for (size_t i = 0; i < descriptor.vertex.bufferLayouts.size(); i++) {
    auto& layout = descriptor.vertex.bufferLayouts[i];
    std::vector<WGPUVertexAttribute> attrs = {};
    size_t offset = 0;
    for (size_t j = 0; j < layout.attributes.size(); j++) {
      WGPUVertexAttribute attr = {};
      attr.format = ToWGPUVertexFormat(layout.attributes[j].format());
      attr.offset = offset;
      // An explicit location list (the precompiled path) binds each attribute to the slot the
      // shader declares; holes in it are fine — the pipeline only has to cover the slots the
      // shader reads. Without one, attributes take consecutive slots, matching the runtime-built
      // shaders, whose inputs are numbered densely.
      attr.shaderLocation =
          layout.shaderLocations.empty() ? globalShaderLocation++ : layout.shaderLocations[j];
      attrs.push_back(attr);
      offset += layout.attributes[j].size();
    }
    allAttributes.push_back(std::move(attrs));
  }

  for (size_t i = 0; i < descriptor.vertex.bufferLayouts.size(); i++) {
    auto& layout = descriptor.vertex.bufferLayouts[i];
    WGPUVertexBufferLayout vbLayout = {};
    vbLayout.arrayStride = layout.stride;
    vbLayout.stepMode = (layout.stepMode == VertexStepMode::Vertex) ? WGPUVertexStepMode_Vertex
                                                                    : WGPUVertexStepMode_Instance;
    vbLayout.attributeCount = allAttributes[i].size();
    vbLayout.attributes = allAttributes[i].data();
    vertexBuffers.push_back(vbLayout);
  }

  WGPUVertexState vertexState = {};
  vertexState.module = vertexModule->webgpuShaderModule();
  vertexState.entryPoint = descriptor.vertex.entryPoint.c_str();
  vertexState.bufferCount = vertexBuffers.size();
  vertexState.buffers = vertexBuffers.data();

  // Configure fragment state.
  std::vector<WGPUColorTargetState> colorTargets = {};
  std::vector<WGPUBlendState> blendStates = {};
  blendStates.resize(descriptor.fragment.colorAttachments.size());
  for (size_t i = 0; i < descriptor.fragment.colorAttachments.size(); i++) {
    auto& attachment = descriptor.fragment.colorAttachments[i];
    WGPUColorTargetState colorTarget = {};
    colorTarget.format = ToWGPUTextureFormat(attachment.format);
    colorTarget.writeMask = ToWGPUColorWriteMask(attachment.colorWriteMask);
    if (attachment.blendEnable) {
      blendStates[i].color.srcFactor = ToWGPUBlendFactor(attachment.srcColorBlendFactor);
      blendStates[i].color.dstFactor = ToWGPUBlendFactor(attachment.dstColorBlendFactor);
      blendStates[i].color.operation = ToWGPUBlendOperation(attachment.colorBlendOp);
      blendStates[i].alpha.srcFactor = ToWGPUBlendFactor(attachment.srcAlphaBlendFactor);
      blendStates[i].alpha.dstFactor = ToWGPUBlendFactor(attachment.dstAlphaBlendFactor);
      blendStates[i].alpha.operation = ToWGPUBlendOperation(attachment.alphaBlendOp);
      colorTarget.blend = &blendStates[i];
    }
    colorTargets.push_back(colorTarget);
  }

  WGPUFragmentState fragmentState = {};
  fragmentState.module = fragmentModule->webgpuShaderModule();
  fragmentState.entryPoint = descriptor.fragment.entryPoint.c_str();
  fragmentState.targetCount = colorTargets.size();
  fragmentState.targets = colorTargets.data();

  // The pipeline constants: the WGSL overrides carry the SpecIds the artifact declares, the same
  // key vocabulary Metal and Vulkan use. The keys point into the descriptor, which outlives the
  // pipeline creation call.
  std::vector<WGPUConstantEntry> specConstants;
  if (!descriptor.fragment.constants.empty()) {
    specConstants.reserve(descriptor.fragment.constants.size());
    for (const auto& constant : descriptor.fragment.constants) {
      WGPUConstantEntry entry = {};
      entry.key = constant.first.c_str();
      entry.value = constant.second;
      specConstants.push_back(entry);
    }
    fragmentState.constantCount = specConstants.size();
    fragmentState.constants = specConstants.data();
  }

  // Configure depth stencil state.
  WGPUDepthStencilState depthStencilState = {};
  bool hasDepthStencil = (descriptor.depthStencil.format != PixelFormat::Unknown);
  if (hasDepthStencil) {
    depthStencilState.format = ToWGPUTextureFormat(descriptor.depthStencil.format);
    depthStencilState.depthWriteEnabled = descriptor.depthStencil.depthWriteEnabled;
    depthStencilState.depthCompare = ToWGPUCompareFunction(descriptor.depthStencil.depthCompare);
    depthStencilState.stencilFront.compare =
        ToWGPUCompareFunction(descriptor.depthStencil.stencilFront.compare);
    depthStencilState.stencilFront.failOp =
        ToWGPUStencilOperation(descriptor.depthStencil.stencilFront.failOp);
    depthStencilState.stencilFront.depthFailOp =
        ToWGPUStencilOperation(descriptor.depthStencil.stencilFront.depthFailOp);
    depthStencilState.stencilFront.passOp =
        ToWGPUStencilOperation(descriptor.depthStencil.stencilFront.passOp);
    depthStencilState.stencilBack.compare =
        ToWGPUCompareFunction(descriptor.depthStencil.stencilBack.compare);
    depthStencilState.stencilBack.failOp =
        ToWGPUStencilOperation(descriptor.depthStencil.stencilBack.failOp);
    depthStencilState.stencilBack.depthFailOp =
        ToWGPUStencilOperation(descriptor.depthStencil.stencilBack.depthFailOp);
    depthStencilState.stencilBack.passOp =
        ToWGPUStencilOperation(descriptor.depthStencil.stencilBack.passOp);
    depthStencilState.stencilReadMask = descriptor.depthStencil.stencilReadMask;
    depthStencilState.stencilWriteMask = descriptor.depthStencil.stencilWriteMask;
  }

  WGPURenderPipelineDescriptor pipelineDesc = {};
  pipelineDesc.layout = pipelineLayout;
  pipelineDesc.vertex = vertexState;
  pipelineDesc.fragment = &fragmentState;
  pipelineDesc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
  pipelineDesc.primitive.stripIndexFormat = WGPUIndexFormat_Undefined;
  pipelineDesc.primitive.frontFace = frontFace;
  pipelineDesc.primitive.cullMode = cullMode;
  if (hasDepthStencil) {
    pipelineDesc.depthStencil = &depthStencilState;
  }
  pipelineDesc.multisample.count = static_cast<uint32_t>(descriptor.multisample.count);
  pipelineDesc.multisample.mask = descriptor.multisample.mask;
  pipelineDesc.multisample.alphaToCoverageEnabled = descriptor.multisample.alphaToCoverageEnabled;

  // Push error scope to capture validation errors from pipeline creation.
  wgpuDevicePushErrorScope(gpu->device(), WGPUErrorFilter_Validation);
  pipeline = wgpuDeviceCreateRenderPipeline(gpu->device(), &pipelineDesc);
  wgpuDevicePopErrorScope(gpu->device(), OnPipelineErrorScope, nullptr);

  if (pipeline == nullptr) {
    return false;
  }

  // Also create a TriangleStrip variant since WebGPU requires topology at pipeline creation time,
  // but TGFX specifies it at draw time. Many draw calls use TriangleStrip(4 vertices) for quads.
  // NOTE: stripIndexFormat is hardcoded to UInt16. All current TriangleStrip usage in tgfx is
  // non-indexed draw(). If indexed TriangleStrip + UInt32 is needed in the future, a separate
  // UInt32 strip variant must be created.
  pipelineDesc.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
  pipelineDesc.primitive.stripIndexFormat = WGPUIndexFormat_Uint16;
  wgpuDevicePushErrorScope(gpu->device(), WGPUErrorFilter_Validation);
  pipelineStrip = wgpuDeviceCreateRenderPipeline(gpu->device(), &pipelineDesc);
  wgpuDevicePopErrorScope(gpu->device(), OnPipelineErrorScope, nullptr);
  if (pipelineStrip == nullptr) {
    LOGE(
        "[WebGPU] Failed to create TriangleStrip pipeline variant, will fall back to TriangleList");
  }
  return true;
}

unsigned WebGPURenderPipeline::getTextureIndex(unsigned binding) const {
  auto it = textureUnits.find(binding);
  if (it != textureUnits.end()) {
    return it->second;
  }
  return binding;
}

const UniformSlotMapping* WebGPURenderPipeline::getUniformSlots(unsigned binding) const {
  auto result = uniformSlots.find(binding);
  return result != uniformSlots.end() ? &result->second : nullptr;
}

void WebGPURenderPipeline::onRelease(WebGPUGPU*) {
  if (pipeline != nullptr) {
    wgpuRenderPipelineRelease(pipeline);
    pipeline = nullptr;
  }
  if (pipelineStrip != nullptr) {
    wgpuRenderPipelineRelease(pipelineStrip);
    pipelineStrip = nullptr;
  }
  for (auto& bindGroupLayout : bindGroupLayouts) {
    if (bindGroupLayout != nullptr) {
      wgpuBindGroupLayoutRelease(bindGroupLayout);
      bindGroupLayout = nullptr;
    }
  }
  if (pipelineLayout != nullptr) {
    wgpuPipelineLayoutRelease(pipelineLayout);
    pipelineLayout = nullptr;
  }
}

}  // namespace tgfx
