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

#include "ProgramInfo.h"
#include <iomanip>
#include <sstream>
#include "AlignTo.h"
#include "gpu/BlendFormula.h"
#include "gpu/GlobalCache.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderCaps.h"
#include "gpu/processors/EmptyXferProcessor.h"
#include "gpu/processors/GeometryProcessor.h"
#include "gpu/processors/XferProcessor.h"
#include "gpu/resources/RenderTarget.h"
#include "gpu/resources/YUVTextureView.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {

// The render-target adjust vector (2/width, -1, ±2/height, ±1): the vertex stage's uniform.
static std::array<float, 4> GetRTAdjustArray(const RenderTarget* renderTarget) {
  std::array<float, 4> result = {};
  DEBUG_ASSERT(renderTarget != nullptr);
  if (renderTarget == nullptr) {
    return result;
  }
  const int width = renderTarget->width();
  const int height = renderTarget->height();
  DEBUG_ASSERT(width > 0 && height > 0);
  if (width <= 0 || height <= 0) {
    return result;
  }
  result[0] = 2.f / static_cast<float>(width);
  result[2] = 2.f / static_cast<float>(height);
  result[1] = -1.f;
  result[3] = -1.f;
  // A WebGPU framebuffer is always top-left: the surface's logical origin is applied by the canvas
  // mapping and by readPixels, so it must not reach the vertex mapping. The single
  // viewport-direction negate lives in the body printers (WGSL/MSL/HLSL); a second negate here
  // would mirror every draw on a bottom-left WebGPU surface.
  auto context = renderTarget->getContext();
  if (renderTarget->origin() == ImageOrigin::BottomLeft && context != nullptr &&
      context->backend() != Backend::WebGPU) {
    result[2] = -result[2];
    result[3] = -result[3];
  }
  return result;
}

// The sampler address mode a tile mode maps onto.
static AddressMode ToAddressMode(TileMode tileMode) {
  switch (tileMode) {
    case TileMode::Clamp:
      return AddressMode::ClampToEdge;
    case TileMode::Repeat:
      return AddressMode::Repeat;
    case TileMode::Mirror:
      return AddressMode::MirrorRepeat;
    case TileMode::Decal:
      return AddressMode::ClampToBorder;
  }
  return AddressMode::ClampToEdge;
}

// Both stages of a draw take their uniforms from one owner, so a processor claims them together.
static void SetUniformOwner(UniformData* vertexUniformData, UniformData* fragmentUniformData,
                            uint32_t owner) {
  if (vertexUniformData) {
    vertexUniformData->setOwner(owner);
  }
  if (fragmentUniformData) {
    fragmentUniformData->setOwner(owner);
  }
}

// ProgramInfo::Bindings keeps its texture list private, so the binding helpers name the element.
static bool AppendTextureBinding(
    std::vector<std::pair<std::shared_ptr<Texture>, std::shared_ptr<Sampler>>>* textures, GPU* gpu,
    const std::shared_ptr<Texture>& texture, const SamplerState& state) {
  SamplerDescriptor descriptor(ToAddressMode(state.tileModeX), ToAddressMode(state.tileModeY),
                               state.minFilterMode, state.magFilterMode, state.mipmapMode);
  auto sampler = gpu->createSampler(descriptor);
  if (!texture || !sampler) {
    return false;
  }
  textures->emplace_back(texture, std::move(sampler));
  return true;
}

// GeometryProcessor and FragmentProcessor declare the same texture accessors without a common
// virtual base, so the helper takes whichever kind the caller walks.
template <typename Processor>
static bool AppendProcessorTextures(
    std::vector<std::pair<std::shared_ptr<Texture>, std::shared_ptr<Sampler>>>* textures, GPU* gpu,
    const Processor* processor) {
  const auto count = processor->numTextureSamplers();
  for (size_t i = 0; i < count; ++i) {
    const auto texture = processor->textureAt(i);
    if (!AppendTextureBinding(textures, gpu, texture, processor->samplerStateAt(i))) {
      return false;
    }
  }
  return true;
}

static void EncodeStencilFace(BytesKey& key, const StencilDescriptor& face) {
  key.write(static_cast<uint32_t>(face.compare));
  key.write(static_cast<uint32_t>(face.failOp));
  key.write(static_cast<uint32_t>(face.depthFailOp));
  key.write(static_cast<uint32_t>(face.passOp));
}

ProgramInfo::ProgramInfo(RenderTarget* renderTarget, GeometryProcessor* geometryProcessor,
                         std::vector<FragmentProcessor*> fragmentProcessors,
                         size_t numColorProcessors, XferProcessor* xferProcessor,
                         BlendMode blendMode)
    : renderTarget(renderTarget), geometryProcessor(geometryProcessor),
      fragmentProcessors(std::move(fragmentProcessors)), numColorProcessors(numColorProcessors),
      xferProcessor(xferProcessor), blendMode(blendMode) {
}

const std::vector<Attribute>& ProgramInfo::getVertexAttributes() const {
  static const std::vector<Attribute> empty = {};
  return geometryProcessor != nullptr ? geometryProcessor->vertexAttributes() : empty;
}

const std::vector<Attribute>& ProgramInfo::getInstanceAttributes() const {
  static const std::vector<Attribute> empty = {};
  return geometryProcessor != nullptr ? geometryProcessor->instanceAttributes() : empty;
}

// Both shader generation and uniform uploads number the geometry processor first, then the
// fragment forest in pre-order (color followed by coverage), then the transfer processor.
ProgramInfo::ProcessorIndices ProgramInfo::buildProcessorIndices() const {
  ProcessorIndices indices;
  int index = 0;
  indices[geometryProcessor] = index++;
  FragmentProcessor::Iter iter(this);
  while (auto fp = iter.next()) {
    indices[fp] = index++;
  }
  indices[getXferProcessor()] = index;
  return indices;
}

const XferProcessor* ProgramInfo::getXferProcessor() const {
  if (xferProcessor == nullptr) {
    return EmptyXferProcessor::GetInstance();
  }
  return xferProcessor;
}

int ProgramInfo::getProcessorIndex(const Processor* processor) {
  if (processorIndices.empty()) {
    processorIndices = buildProcessorIndices();
  }
  auto result = processorIndices.find(processor);
  if (result == processorIndices.end()) {
    return -1;
  }
  return result->second;
}

void ProgramInfo::writeUniformData(UniformData* vertexUniformData,
                                   UniformData* fragmentUniformData) const {
  if (vertexUniformData) {
    vertexUniformData->setData(RTAdjustName, GetRTAdjustArray(renderTarget));
  }

  uint32_t index = 0;
  SetUniformOwner(vertexUniformData, fragmentUniformData, index++);
  FragmentProcessor::CoordTransformIter coordTransformIter(this);
  geometryProcessor->setData(vertexUniformData, fragmentUniformData, &coordTransformIter);

  FragmentProcessor::Iter iter(this);
  while (auto fp = iter.next()) {
    SetUniformOwner(vertexUniformData, fragmentUniformData, index++);
    fp->setData(vertexUniformData, fragmentUniformData);
  }
  SetUniformOwner(vertexUniformData, fragmentUniformData, index);
  getXferProcessor()->setData(vertexUniformData, fragmentUniformData);
  SetUniformOwner(vertexUniformData, fragmentUniformData, NO_UNIFORM_OWNER);
}

bool ProgramInfo::validateUniformUpload(Program* program) const {
  auto vertexUniformData = program->getUniformData(ShaderStage::Vertex);
  auto fragmentUniformData = program->getUniformData(ShaderStage::Fragment);
  const size_t vertexSize = vertexUniformData != nullptr ? vertexUniformData->size() : 0;
  const size_t fragmentSize = fragmentUniformData != nullptr ? fragmentUniformData->size() : 0;
  std::vector<uint8_t> vertexBytes(vertexSize);
  std::vector<uint8_t> fragmentBytes(fragmentSize);
  if (vertexUniformData != nullptr) {
    vertexUniformData->setBuffer(vertexBytes.data());
  }
  if (fragmentUniformData != nullptr) {
    fragmentUniformData->setBuffer(fragmentBytes.data());
  }
  writeUniformData(vertexUniformData, fragmentUniformData);
  const bool failed = (vertexUniformData != nullptr && vertexUniformData->hasUploadError()) ||
                      (fragmentUniformData != nullptr && fragmentUniformData->hasUploadError());
  const bool unwritten =
      (vertexUniformData != nullptr && vertexUniformData->hasUnwrittenMembers()) ||
      (fragmentUniformData != nullptr && fragmentUniformData->hasUnwrittenMembers());
  if (failed || unwritten) {
    logUniformUploadFailure(program, vertexUniformData, fragmentUniformData);
  }
  if (vertexUniformData != nullptr) {
    vertexUniformData->setBuffer(nullptr);
  }
  if (fragmentUniformData != nullptr) {
    fragmentUniformData->setBuffer(nullptr);
  }
  return !failed && !unwritten;
}

std::string ProgramInfo::describeUnwrittenMembers(
    const std::vector<UniformData::UnwrittenMember>& members) const {
  // Every unwritten member belongs to the processor whose onSetData should have written it; the
  // group label names that processor, so the missing upload is a one-step lookup instead of a
  // mangled-name guess.
  const auto indices = buildProcessorIndices();
  std::string report = {};
  size_t groupStart = 0;
  while (groupStart < members.size()) {
    const uint32_t groupOwner = members[groupStart].owner;
    std::string names = {};
    size_t index = groupStart;
    while (index < members.size() && members[index].owner == groupOwner) {
      if (!names.empty()) {
        names += ", ";
      }
      names += members[index].baseName;
      ++index;
    }
    std::string ownerLabel = "program";
    for (const auto& entry : indices) {
      if (entry.second >= 0 && static_cast<uint32_t>(entry.second) == groupOwner) {
        ownerLabel = entry.first->name() + "(P" + std::to_string(entry.second) + ")";
      }
    }
    if (!report.empty()) {
      report += "; ";
    }
    report += ownerLabel + ": " + names;
    groupStart = index;
  }
  return report;
}

void ProgramInfo::logUniformUploadFailure(Program* program, const UniformData* vertexUniformData,
                                          const UniformData* fragmentUniformData) const {
#if DEBUG
  if (program == nullptr || !program->reportUniformUploadFailure()) {
    return;
  }
  const UniformData* blocks[2] = {vertexUniformData, fragmentUniformData};
  std::vector<UniformData::UnwrittenMember> unwritten = {};
  std::string detail = {};
  for (const auto* block : blocks) {
    if (block == nullptr) {
      continue;
    }
    if (detail.empty()) {
      detail = block->uploadErrorDetail();
    }
    const auto members = block->unwrittenMembers();
    unwritten.insert(unwritten.end(), members.begin(), members.end());
  }
  if (!detail.empty()) {
    LOGE("ProgramInfo: the uniform upload failed: %s", detail.c_str());
  }
  if (!unwritten.empty()) {
    LOGE("ProgramInfo: %zu uniforms are declared but never written: %s", unwritten.size(),
         describeUnwrittenMembers(unwritten).c_str());
  }
#else
  // Log once per program. Only the current draw is skipped, so later draws can retry.
  if (program != nullptr && program->reportUniformUploadFailure()) {
    LOGE("ProgramInfo: the uniform upload failed; the draw is skipped");
  }
  (void)vertexUniformData;
  (void)fragmentUniformData;
#endif
}

size_t ProgramInfo::samplerCount() const {
  size_t count = geometryProcessor != nullptr ? geometryProcessor->numTextureSamplers() : 0;
  for (const auto& fragmentProcessor : fragmentProcessors) {
    FragmentProcessor::Iter iter(fragmentProcessor);
    while (const FragmentProcessor* fp = iter.next()) {
      count += fp->numTextureSamplers();
    }
  }
  const auto xfer = getXferProcessor();
  if (xfer != nullptr && xfer->dstTextureView() != nullptr) {
    ++count;
  }
  return count;
}

Swizzle ProgramInfo::getOutputSwizzle() const {
  return Swizzle::ForWrite(renderTarget->format());
}

int ProgramInfo::getSampleCount() const {
  return renderTarget->sampleCount();
}

PipelineColorAttachment ProgramInfo::getPipelineColorAttachment() const {
  PipelineColorAttachment colorAttachment = {};
  colorAttachment.format = renderTarget->format();
  colorAttachment.colorWriteMask = colorWriteMask;
  // A bound xfer processor runs the blend formula in the shader, so the fixed-function blend must
  // stay off there too — porter-duff modes such as SrcIn have no fixed-function equivalent.
  if (xferProcessor != nullptr || blendMode == BlendMode::Src) {
    return colorAttachment;
  }
  BlendFormula blendFormula = {};
  if (!BlendModeAsCoeff(blendMode, numColorProcessors < fragmentProcessors.size(), &blendFormula)) {
    return colorAttachment;
  }
  colorAttachment.blendEnable = true;
  colorAttachment.srcColorBlendFactor = blendFormula.srcFactor();
  colorAttachment.dstColorBlendFactor = blendFormula.dstFactor();
  colorAttachment.colorBlendOp = blendFormula.operation();
  colorAttachment.srcAlphaBlendFactor = blendFormula.srcFactor();
  colorAttachment.dstAlphaBlendFactor = blendFormula.dstFactor();
  colorAttachment.alphaBlendOp = blendFormula.operation();
  return colorAttachment;
}

std::string ProgramInfo::diagnosticProgramKey() const {
  return FormatDiagnosticKey(computeProgramKey());
}

std::string ProgramInfo::FormatDiagnosticKey(const BytesKey& key) {
  std::stringstream stream;
  stream << key.size() << ":" << std::hex << std::setfill('0');
  for (size_t index = 0; index < key.size(); ++index) {
    stream << std::setw(8) << key.data()[index];
  }
  return stream.str();
}

void ProgramInfo::writePipelineStateKey(BytesKey* key) const {
  key->write(static_cast<uint32_t>(blendMode));
  key->write(static_cast<uint32_t>(getOutputSwizzle().asKey()));
  key->write(static_cast<uint32_t>(cullMode));
  key->write(static_cast<uint32_t>(renderTarget->format()));
  // Note: if mask or alphaToCoverage from MultisampleDescriptor are used in the pipeline
  // creation, they must also be encoded here.
  key->write(static_cast<uint32_t>(renderTarget->sampleCount()));
  // Pipelines that share shaders but differ in colour write mask or stencil configuration must
  // resolve to distinct cache entries — otherwise two draws with identical processor trees would
  // silently collapse onto one program and one of them would run with the wrong pipeline state.
  // Keep this section in sync with the fields actually written into RenderPipelineDescriptor.
  key->write(colorWriteMask);
  key->write(static_cast<uint32_t>(depthStencil.format));
  key->write(static_cast<uint32_t>(depthStencil.depthCompare));
  key->write(static_cast<uint32_t>(depthStencil.depthWriteEnabled ? 1 : 0));
  key->write(depthStencil.stencilReadMask);
  key->write(depthStencil.stencilWriteMask);
  EncodeStencilFace(*key, depthStencil.stencilFront);
  EncodeStencilFace(*key, depthStencil.stencilBack);
}

BytesKey ProgramInfo::computeProgramKey() const {
  auto context = renderTarget->getContext();
  // Most processor trees and their pipeline state fit in 48 words. Larger keys grow as needed.
  BytesKey programKey(48);
  // Where the color processors end and the coverage ones begin decides which chain feeds which
  // input, so it is part of the program's identity, not just of the pipeline state.
  programKey.write(static_cast<uint32_t>(numColorProcessors));
  geometryProcessor->computeGeometryKey(&programKey, !fragmentProcessors.empty());
  for (const auto& processor : fragmentProcessors) {
    processor->computeProcessorKey(context, &programKey);
  }
  if (xferProcessor != nullptr) {
    xferProcessor->computeProcessorKey(context, &programKey);
  }
  writePipelineStateKey(&programKey);
  return programKey;
}

std::shared_ptr<Program> ProgramInfo::getProgram() {
  auto context = renderTarget->getContext();
  if (geometryProcessor != nullptr) {
    // A cache miss emits the program on the fly through ProgramBuilder.
    auto programKey = computeProgramKey();
    auto globalCache = context->globalCache();
    auto program = globalCache->findProgram(programKey);
    if (program == nullptr) {
      program = ProgramBuilder::CreateProgram(context, this);
      if (program == nullptr) {
        LOGE("ProgramInfo::getProgram() Failed to create the program!");
        return nullptr;
      }
      // One upload against scratch memory proves the processor tree and the IR agree before the
      // program is cached: a name that does not resolve fails here instead of silently dropping
      // values on every draw.
      if (!validateUniformUpload(program.get())) {
        LOGE(
            "ProgramInfo::getProgram() the uniform upload validation failed; the program is not "
            "cached");
        return nullptr;
      }
      globalCache->addProgram(programKey, program);
    }
    return program;
  }
  // Without a geometry processor the tree has nothing to build: the draw has no program source.
  LOGE("ProgramInfo::getProgram() the info carries no geometry processor");
  return nullptr;
}

bool ProgramInfo::getUniformBuffer(const Program* program, size_t* vertexOffset,
                                   size_t* fragmentOffset,
                                   std::shared_ptr<GPUBuffer>* outBuffer) const {
  DEBUG_ASSERT(renderTarget != nullptr);

  auto globalCache = renderTarget->getContext()->globalCache();
  auto uboOffsetAlignment =
      static_cast<size_t>(renderTarget->getContext()->shaderCaps()->uboOffsetAlignment);
  size_t vertexUniformBufferSize = 0;
  auto vertexUniformData = program->getUniformData(ShaderStage::Vertex);
  if (vertexUniformData != nullptr) {
    vertexUniformBufferSize += vertexUniformData->size();
    vertexUniformBufferSize = AlignTo(vertexUniformBufferSize, uboOffsetAlignment);
  }

  size_t fragmentUniformBufferSize = 0;
  auto fragmentUniformData = program->getUniformData(ShaderStage::Fragment);
  if (fragmentUniformData != nullptr) {
    fragmentUniformBufferSize += fragmentUniformData->size();
  }

  size_t totalUniformBufferSize = vertexUniformBufferSize + fragmentUniformBufferSize;
  if (totalUniformBufferSize == 0) {
    // The program needs no uniform block: there is nothing to allocate and nothing can fail.
    *outBuffer = nullptr;
    return true;
  }
  size_t lastUniformBufferOffset = 0;
  auto buffer =
      globalCache->mapUniformBuffer(totalUniformBufferSize, &lastUniformBufferOffset, outBuffer);
  if (!buffer) {
    return false;
  }
  if (vertexUniformData != nullptr) {
    vertexUniformData->setBuffer(buffer);
    *vertexOffset = lastUniformBufferOffset;
  }
  if (fragmentUniformData != nullptr) {
    fragmentUniformData->setBuffer(buffer + vertexUniformBufferSize);
    *fragmentOffset = lastUniformBufferOffset + vertexUniformBufferSize;
  }
  return true;
}

void ProgramInfo::Bindings::bind(RenderPass* pass) const {
  if (vertexSize) {
    pass->setUniformBuffer(VERTEX_UBO_BINDING_POINT, buffer, vertexOffset, vertexSize);
  }
  if (fragmentSize) {
    pass->setUniformBuffer(FRAGMENT_UBO_BINDING_POINT, buffer, fragmentOffset, fragmentSize);
  }
  unsigned slot = 0;
  for (const auto& [texture, sampler] : textures) {
    pass->setTexture(slot++, texture, sampler);
  }
}

std::optional<ProgramInfo::Bindings> ProgramInfo::prepareBindings(Program* program) const {
  Bindings bindings;
  if (!geometryProcessor || !getUniformBuffer(program, &bindings.vertexOffset,
                                              &bindings.fragmentOffset, &bindings.buffer)) {
    return std::nullopt;
  }
  if (bindings.buffer) {
    auto vertex = program->getUniformData(ShaderStage::Vertex);
    auto fragment = program->getUniformData(ShaderStage::Fragment);
    writeUniformData(vertex, fragment);
    const bool failed =
        (vertex && (vertex->hasUploadError() || vertex->hasUnwrittenMembers())) ||
        (fragment && (fragment->hasUploadError() || fragment->hasUnwrittenMembers()));
    if (failed) {
      logUniformUploadFailure(program, vertex, fragment);
    }
    bindings.buffer->unmap();
    if (vertex) {
      bindings.vertexSize = vertex->size();
      vertex->setBuffer(nullptr);
    }
    if (fragment) {
      bindings.fragmentSize = fragment->size();
      fragment->setBuffer(nullptr);
    }
    if (failed) {
      return std::nullopt;
    }
  }

  auto gpu = renderTarget->getContext()->gpu();
  auto textures = &bindings.textures;
  if (!AppendProcessorTextures(textures, gpu, geometryProcessor)) {
    return std::nullopt;
  }
  FragmentProcessor::Iter iter(this);
  while (auto fp = iter.next()) {
    if (!AppendProcessorTextures(textures, gpu, fp)) {
      return std::nullopt;
    }
  }
  auto dst = xferProcessor ? xferProcessor->dstTextureView() : nullptr;
  if (dst && !AppendTextureBinding(textures, gpu, dst->getTexture(), {})) {
    return std::nullopt;
  }
  return bindings;
}

bool ProgramInfo::setUniformsAndSamplers(RenderPass* renderPass, Program* program) const {
  auto bindings = prepareBindings(program);
  if (!bindings) {
    return false;
  }
  bindings->bind(renderPass);
  return true;
}

Backend ProgramInfo::backend() const {
  return renderTarget->getContext()->backend();
}

}  // namespace tgfx
