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
#include <cstdlib>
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
      xferProcessor(xferProcessor), blendMode(blendMode),
      hasCoverageForBlend(numColorProcessors < this->fragmentProcessors.size()) {
  updateProcessorIndices();
}

const std::vector<Attribute>& ProgramInfo::getVertexAttributes() const {
  static const std::vector<Attribute> empty = {};
  return geometryProcessor != nullptr ? geometryProcessor->vertexAttributes() : empty;
}

const std::vector<Attribute>& ProgramInfo::getInstanceAttributes() const {
  static const std::vector<Attribute> empty = {};
  return geometryProcessor != nullptr ? geometryProcessor->instanceAttributes() : empty;
}

void ProgramInfo::updateProcessorIndices() {
  int index = 0;
  processorIndices[geometryProcessor] = index++;
  for (auto& fragmentProcessor : fragmentProcessors) {
    FragmentProcessor::Iter iter(fragmentProcessor);
    const FragmentProcessor* fp = iter.next();
    while (fp) {
      processorIndices[fp] = index++;
      fp = iter.next();
    }
  }
  processorIndices[getXferProcessor()] = index++;
}

const XferProcessor* ProgramInfo::getXferProcessor() const {
  if (xferProcessor == nullptr) {
    return EmptyXferProcessor::GetInstance();
  }
  return xferProcessor;
}

int ProgramInfo::getProcessorIndex(const Processor* processor) const {
  auto result = processorIndices.find(processor);
  if (result == processorIndices.end()) {
    return -1;
  }
  return result->second;
}

std::string ProgramInfo::getMangledSuffix(const Processor* processor) const {
  auto processorIndex = getProcessorIndex(processor);
  if (processorIndex == -1) {
    return "";
  }
  return "_P" + std::to_string(processorIndex);
}

void ProgramInfo::applyUniformOwner(UniformData* vertexUniformData,
                                    UniformData* fragmentUniformData,
                                    const Processor* processor) const {
  const int index = processor != nullptr ? getProcessorIndex(processor) : -1;
  const uint32_t owner = index < 0 ? NO_UNIFORM_OWNER : static_cast<uint32_t>(index);
  if (vertexUniformData != nullptr) {
    vertexUniformData->setOwner(owner);
  }
  if (fragmentUniformData != nullptr) {
    fragmentUniformData->setOwner(owner);
  }
}

void ProgramInfo::writeUniformData(UniformData* vertexUniformData,
                                   UniformData* fragmentUniformData) const {
  auto array = GetRTAdjustArray(renderTarget);
  if (vertexUniformData != nullptr) {
    vertexUniformData->setData(RTAdjustName, array);
  }
  applyUniformOwner(vertexUniformData, fragmentUniformData, geometryProcessor);

  FragmentProcessor::CoordTransformIter coordTransformIter(this);
  geometryProcessor->setData(vertexUniformData, fragmentUniformData, &coordTransformIter);

  for (auto& fragmentProcessor : fragmentProcessors) {
    FragmentProcessor::Iter iter(fragmentProcessor);
    const FragmentProcessor* fp = iter.next();
    while (fp) {
      applyUniformOwner(vertexUniformData, fragmentUniformData, fp);
      fp->setData(vertexUniformData, fragmentUniformData);
      fp = iter.next();
    }
  }
  const auto processor = getXferProcessor();
  applyUniformOwner(vertexUniformData, fragmentUniformData, processor);
  processor->setData(vertexUniformData, fragmentUniformData);
  applyUniformOwner(vertexUniformData, fragmentUniformData, nullptr);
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
    for (const auto& entry : processorIndices) {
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
  (void)program;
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

std::vector<SamplerInfo> ProgramInfo::getSamplers() const {
  std::vector<SamplerInfo> samplers = {};
  for (size_t i = 0; i < geometryProcessor->numTextureSamplers(); i++) {
    SamplerInfo sampler = {geometryProcessor->textureAt(i), geometryProcessor->samplerStateAt(i)};
    samplers.push_back(sampler);
  }
  FragmentProcessor::Iter iter(this);
  const FragmentProcessor* fp = iter.next();
  while (fp) {
    for (size_t i = 0; i < fp->numTextureSamplers(); ++i) {
      SamplerInfo sampler = {fp->textureAt(i), fp->samplerStateAt(i)};
      samplers.push_back(sampler);
    }
    fp = iter.next();
  }
  auto dstTextureView = xferProcessor != nullptr ? xferProcessor->dstTextureView() : nullptr;
  if (dstTextureView != nullptr) {
    SamplerInfo sampler = {dstTextureView->getTexture(), {}};
    samplers.push_back(sampler);
  }
  return samplers;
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
  if (!BlendModeAsCoeff(blendMode, hasCoverageForBlend, &blendFormula)) {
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

#if DEBUG
/// The program-key audit: on a cache hit, rebuild the program and compare the emitted source.
/// A key that maps two different shaders onto one entry is otherwise invisible, because the
/// second draw never reaches the builder. Debug builds always run it.
static bool ProgramKeyAuditEnabled() {
  return true;
}
#endif

BytesKey ProgramInfo::computeProgramKey() const {
  auto context = renderTarget->getContext();
  BytesKey programKey = {};
  // Where the color processors end and the coverage ones begin decides which chain feeds which
  // input, so it is part of the program's identity, not just of the pipeline state.
  programKey.write(static_cast<uint32_t>(numColorProcessors));
  geometryProcessor->computeProcessorKey(context, &programKey);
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
    // A key that already failed is not retried: a permanent failure would otherwise compile and
    // log on every draw. clearPrograms() and onDeviceLost() drop the negative entries.
    if (globalCache->isProgramFailed(programKey)) {
      return nullptr;
    }
    auto program = globalCache->findProgram(programKey);
    if (program == nullptr) {
      program = ProgramBuilder::CreateProgram(context, this);
      if (program == nullptr) {
        LOGE("ProgramInfo::getProgram() Failed to create the program!");
        globalCache->markProgramFailed(programKey);
        return nullptr;
      }
      // One upload against scratch memory proves the processor tree and the IR agree before the
      // program is cached: a name that does not resolve fails here instead of silently dropping
      // values on every draw.
      if (!validateUniformUpload(program.get())) {
        globalCache->markProgramFailed(programKey);
        return nullptr;
      }
      globalCache->addProgram(programKey, program);
    }
#if DEBUG
    else if (ProgramKeyAuditEnabled()) {
      auto rebuilt = ProgramBuilder::CreateProgram(context, this);
      if (rebuilt != nullptr && rebuilt->sourceDigest() != 0 && program->sourceDigest() != 0 &&
          rebuilt->sourceDigest() != program->sourceDigest()) {
        LOGE("ProgramInfo: the program key reuses a program built from other source");
      }
    }
#endif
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
  auto uniformBuffer =
      globalCache->findOrCreateUniformBuffer(totalUniformBufferSize, &lastUniformBufferOffset);
  if (uniformBuffer == nullptr) {
    return false;
  }
#if DEBUG
  // Test seam: forces the "no writable store" path without a real allocation or mapping failure,
  // so the draw-skip behavior can be exercised. Debug builds only, and it adds no API. The value
  // is read per call so one process can cover the first draw, a cache hit, and the recovery.
  if (std::getenv("TGFX_INJECT_UNIFORM_MAP_FAILURE") != nullptr) {
    return false;
  }
#endif
  auto buffer =
      static_cast<uint8_t*>(uniformBuffer->map(lastUniformBufferOffset, totalUniformBufferSize));
  if (buffer == nullptr) {
    // A failed map leaves no writable backing store: report it so the caller aborts the draw
    // instead of the uploads writing through a null pointer.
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
  *outBuffer = std::move(uniformBuffer);
  return true;
}

void ProgramInfo::bindUniformBufferAndUnloadToGPU(const Program* program,
                                                  std::shared_ptr<GPUBuffer> uniformBuffer,
                                                  RenderPass* renderPass, size_t vertexOffset,
                                                  size_t fragmentOffset) const {
  if (uniformBuffer == nullptr) {
    return;
  }

  auto vertexUniformData = program->getUniformData(ShaderStage::Vertex);
  auto fragmentUniformData = program->getUniformData(ShaderStage::Fragment);

  uniformBuffer->unmap();

  if (vertexUniformData != nullptr) {
    renderPass->setUniformBuffer(VERTEX_UBO_BINDING_POINT, uniformBuffer, vertexOffset,
                                 vertexUniformData->size());
    vertexUniformData->setBuffer(nullptr);
  }

  if (fragmentUniformData != nullptr) {
    renderPass->setUniformBuffer(FRAGMENT_UBO_BINDING_POINT, std::move(uniformBuffer),
                                 fragmentOffset, fragmentUniformData->size());
    fragmentUniformData->setBuffer(nullptr);
  }
}

bool ProgramInfo::setUniformsAndSamplers(RenderPass* renderPass, Program* program) const {
  DEBUG_ASSERT(renderTarget != nullptr);
  if (geometryProcessor != nullptr) {
    // The JIT route: the program carries no route writer, so the processor tree itself walks the
    // uniform data (each processor writes under its own owner) and the samplers follow the tree's
    // pre-order.
    size_t vertexOffset = 0;
    size_t fragmentOffset = 0;
    std::shared_ptr<GPUBuffer> uniformBuffer = nullptr;
    if (!getUniformBuffer(program, &vertexOffset, &fragmentOffset, &uniformBuffer)) {
#if DEBUG
      LOGE("ProgramInfo::setUniformsAndSamplers() no writable uniform buffer; skipping the draw");
#endif
      return false;
    }

    auto vertexUniformData = program->getUniformData(ShaderStage::Vertex);
    auto fragmentUniformData = program->getUniformData(ShaderStage::Fragment);

    writeUniformData(vertexUniformData, fragmentUniformData);

    const bool uploadFailed =
        (vertexUniformData != nullptr &&
         (vertexUniformData->hasUploadError() || vertexUniformData->hasUnwrittenMembers())) ||
        (fragmentUniformData != nullptr &&
         (fragmentUniformData->hasUploadError() || fragmentUniformData->hasUnwrittenMembers()));
    if (uploadFailed) {
      // A store that missed its member or a member no store reached leaves the block holding the
      // previous draw's bytes. Skip the draw rather than bind it.
      logUniformUploadFailure(program, vertexUniformData, fragmentUniformData);
      uniformBuffer->unmap();
      if (vertexUniformData != nullptr) {
        vertexUniformData->setBuffer(nullptr);
      }
      if (fragmentUniformData != nullptr) {
        fragmentUniformData->setBuffer(nullptr);
      }
      return false;
    }

    bindUniformBufferAndUnloadToGPU(program, std::move(uniformBuffer), renderPass, vertexOffset,
                                    fragmentOffset);

    auto samplers = getSamplers();
    unsigned textureBinding = 0;
    auto gpu = renderTarget->getContext()->gpu();
    for (auto& [texture, state] : samplers) {
      SamplerDescriptor descriptor(ToAddressMode(state.tileModeX), ToAddressMode(state.tileModeY),
                                   state.minFilterMode, state.magFilterMode, state.mipmapMode);
      auto sampler = gpu->createSampler(descriptor);
      renderPass->setTexture(textureBinding++, texture, sampler);
    }
    return true;
  }
  // A draw without a geometry processor has no program source.
  LOGE("ProgramInfo::setUniformsAndSamplers() the info carries no geometry processor");
  return false;
}

Backend ProgramInfo::backend() const {
  return renderTarget->getContext()->backend();
}

}  // namespace tgfx
