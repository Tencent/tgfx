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

#include "ProgramBuilder.h"
#include "core/utils/Log.h"
#include "gpu/ProgramAssembler.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ShaderDump.h"
#include "gpu/ShaderVar.h"
#include "gpu/ir/ProgramIRDump.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/XferProcessor.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {

class ProcessorGuard {
 public:
  ProcessorGuard(ProgramBuilder* builder, const Processor* processor) : builder(builder) {
    builder->enterProcessorScope(processor);
  }

  ~ProcessorGuard() {
    builder->leaveProcessorScope();
  }

 private:
  ProgramBuilder* builder = nullptr;
};

ProgramBuilder::ProgramBuilder(Context* context, ProgramInfo* programInfo)
    : context(context), programInfo(programInfo) {
  buildDumpIdentity();
}

namespace {

constexpr size_t MAX_IDENTITY_PROCESSORS = 32;

void AppendFragmentNames(const FragmentProcessor* processor, std::vector<std::string>* names) {
  if (processor == nullptr || names->size() >= MAX_IDENTITY_PROCESSORS) {
    return;
  }
  names->push_back(processor->name());
  for (size_t index = 0; index < processor->numChildProcessors(); ++index) {
    AppendFragmentNames(processor->childProcessor(index), names);
  }
}

}  // namespace

void ProgramBuilder::buildDumpIdentity() {
  if (ShaderDump::ShaderDirectory() == nullptr && ShaderDump::IRDirectory() == nullptr) {
    return;
  }
  auto identity = std::make_shared<DumpIdentity>();
  identity->programKey = programInfo->diagnosticProgramKey();
  identity->dumpIndex = ShaderDump::NextProgramIndex();
  const auto* geometry = programInfo->getGeometryProcessor();
  if (geometry != nullptr) {
    identity->processors.push_back(geometry->name());
  }
  for (size_t index = 0; index < programInfo->numFragmentProcessors(); ++index) {
    AppendFragmentNames(programInfo->getFragmentProcessor(index), &identity->processors);
  }
  const auto* xfer = programInfo->getXferProcessor();
  if (xfer != nullptr) {
    identity->processors.push_back(xfer->name());
  }
  dumpIdentity = std::move(identity);
}

const ProgramBuilder::BackendProgramConfig* ProgramBuilder::ConfigFor(Backend backend) {
  // One row per backend: the bundle section and the shared walk's ending. Only the entries this
  // binary was built for exist, because each finalize body lives in its backend's conditionally
  // compiled directory.
  static const BackendProgramConfig backends[] = {
    {Backend::OpenGL, "OpenGL", ShaderLibraryLanguage::GLSL, &ProgramBuilder::finalizeGLSLText},
#if defined(TGFX_USE_VULKAN)
    {Backend::Vulkan, "Vulkan", ShaderLibraryLanguage::SPIRV, &ProgramBuilder::finalizeVulkanIR},
#endif
#if defined(TGFX_USE_METAL)
    {Backend::Metal, "Metal", ShaderLibraryLanguage::MSL, &ProgramBuilder::finalizeMetalText},
#endif
#if defined(TGFX_USE_WEBGPU)
    {Backend::WebGPU, "WebGPU", ShaderLibraryLanguage::WGSL, &ProgramBuilder::finalizeWebGPUText},
#endif
#if defined(TGFX_USE_D3D12)
    {Backend::D3D12, "D3D12", ShaderLibraryLanguage::HLSL, &ProgramBuilder::finalizeHLSLText},
#endif
  };
  for (const auto& config : backends) {
    if (config.backend == backend) {
      return &config;
    }
  }
  // A context only carries a backend this binary was built for, so a miss means the two disagree.
  // Falling through to the OpenGL row would print another language's shaders and fail later at
  // module creation with no hint about the cause.
  LOGE("ProgramBuilder: backend %d has no program-build configuration", static_cast<int>(backend));
  return nullptr;
}

std::shared_ptr<Program> ProgramBuilder::CreateProgram(Context* context, ProgramInfo* programInfo) {
  auto backend = context != nullptr ? context->backend() : Backend::OpenGL;
  const auto* config = ConfigFor(backend);
  if (config == nullptr) {
    return nullptr;
  }
  if (!ShaderLibraryBundle::ValidateForBackend(config->language, config->name)) {
    return nullptr;
  }
  ProgramBuilder builder(context, programInfo);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  auto program = (builder.*(config->finalize))();
  if (program == nullptr) {
    LOGE("ProgramBuilder: failed to finalize the %s program.", config->name);
  }
  return program;
}

bool ProgramBuilder::checkResourceLimits() const {
  // The three counts must agree for every backend: what the interface declares, what the builder
  // registered and what the draw will bind. A repeat registration that produced two slots for one
  // declaration would bind a texture to a binding the shader never declares. That is a bug in the
  // build, not a device limit, so it is checked before the ceiling.
  const auto declared = programIR.IR().interface.samplers.size();
  const auto bound = programInfo->samplerCount();
  if (declared != samplerSlots.size() || declared != bound) {
    LOGE("Program sampler counts disagree: %zu declared, %zu registered, %zu bound.", declared,
         samplerSlots.size(), bound);
    return false;
  }
  const auto* shaderCaps = context->shaderCaps();
  // Each validated varying occupies one unique location, so this also bounds their count.
  if (const auto limit = shaderCaps->maxInterStageLocations) {
    for (const auto& varying : programIR.IR().interface.varyings) {
      if (varying.location >= limit) {
        LOGE("ProgramBuilder: varying '%s' at location %u exceeds the device limit %u.",
             varying.name.c_str(), varying.location, limit);
        return false;
      }
    }
  }
  for (const auto& block : programIR.IR().interface.uniformBlocks) {
    if (shaderCaps->maxUBOSize > 0 && block.size > shaderCaps->maxUBOSize) {
      LOGE(
          "ProgramBuilder: uniform block '%s' exceeds the device limit "
          "(required %u B, limit %lld B).",
          block.name.c_str(), block.size, static_cast<long long>(shaderCaps->maxUBOSize));
      return false;
    }
  }
  if (samplerSlots.size() > static_cast<size_t>(shaderCaps->maxFragmentSamplers)) {
    LOGE(
        "ProgramBuilder: fragment sampler count exceeds the device limit "
        "(required %zu, limit %d).",
        samplerSlots.size(), shaderCaps->maxFragmentSamplers);
    return false;
  }
  return true;
}

std::unique_ptr<UniformData> ProgramBuilder::makeUniformData(ShaderStage stage) {
  return UniformData::Make(programIR.IR().interface, stage);
}

static const char* UniformBlockNameOf(ShaderStage stage) {
  return stage == ShaderStage::Vertex ? VertexUniformBlockName : FragmentUniformBlockName;
}

std::shared_ptr<Program> ProgramBuilder::buildTextProgram(const TextDialect& dialect,
                                                          StageShellPrinter printShell) {
  ProgramAssembler assembler;
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string functions = {};
  std::string vertexFunctions = {};
  if (!assembler.assemble(programIR.IR(), dialect, &vertexBody, &fragmentBody, &functions,
                          &vertexFunctions)) {
    return nullptr;
  }
  if (!programIR.IR().vertex.hasStorePosition) {
    LOGE("ProgramBuilder: the vertex stage never writes the clip-space position");
    return nullptr;
  }
  const bool readsDestinationColor = programIR.IR().fragment.readsDestinationColor;
  const std::string* bodies[2] = {&vertexBody, &fragmentBody};
  std::shared_ptr<ShaderModule> modules[2];
  for (size_t index = 0; index < 2; ++index) {
    const auto stage = index == 0 ? ShaderStage::Vertex : ShaderStage::Fragment;
    StageShellInputs inputs = {};
    inputs.stage = stage;
    inputs.names = &assembler.stageNames(stage);
    inputs.preamble = assembler.stagePreamble(stage);
    inputs.interface = &programIR.IR().interface;
    inputs.body = *bodies[index];
    inputs.readsDestinationColor = index != 0 && readsDestinationColor;
    // The vertex shell carries the vertex-stage operators alone, since the fragment ones may read
    // fragment-only builtins.
    inputs.functions = index == 0 ? vertexFunctions : functions;
    inputs.caps = context->shaderCaps();
    ShaderModuleDescriptor module = {};
    module.stage = stage;
    module.format = dialect.format;
    module.code = printShell(dialect, inputs);
    if (module.code.empty()) {
      LOGE("ProgramBuilder: the %s stage shell cannot be printed",
           stage == ShaderStage::Vertex ? "vertex" : "fragment");
      return nullptr;
    }
    const int slot = dialect.uniformSlots[index];
    if (slot >= 0 && hasUniformBlock(stage)) {
      module.uniformSlots[UniformBlockNameOf(stage)] = static_cast<unsigned>(slot);
    }
    DumpIdentityScope identityScope(dumpIdentity.get());
    modules[index] = context->gpu()->createShaderModule(module);
    if (modules[index] == nullptr) {
      return nullptr;
    }
  }
  auto descriptor = fillPipelineDescriptor(std::move(modules[0]), std::move(modules[1]),
                                           dialect.attributeBinding);
  auto vertexUniformData = makeUniformData(ShaderStage::Vertex);
  auto fragmentUniformData = makeUniformData(ShaderStage::Fragment);
  auto pipeline = context->gpu()->createRenderPipeline(descriptor);
  if (pipeline == nullptr) {
    return nullptr;
  }
  return std::make_shared<Program>(std::move(pipeline), std::move(vertexUniformData),
                                   std::move(fragmentUniformData));
}

BindingLayout MakeBindingLayout(const InterfaceIR& interface) {
  BindingLayout layout = {};
  layout.uniformBlocks.reserve(interface.uniformBlocks.size());
  for (auto stage : {ShaderStage::Vertex, ShaderStage::Fragment}) {
    for (const auto& block : interface.uniformBlocks) {
      if (block.stage == stage) {
        auto visibility =
            stage == ShaderStage::Vertex ? ShaderVisibility::Vertex : ShaderVisibility::Fragment;
        layout.uniformBlocks.emplace_back(block.name, block.binding, visibility);
        break;
      }
    }
  }
  layout.textureSamplers.reserve(interface.samplers.size());
  for (const auto& sampler : interface.samplers) {
    layout.textureSamplers.emplace_back(sampler.name, sampler.binding, ShaderVisibility::Fragment);
  }
  return layout;
}

RenderPipelineDescriptor ProgramBuilder::fillPipelineDescriptor(
    std::shared_ptr<ShaderModule> vertexModule, std::shared_ptr<ShaderModule> fragmentModule,
    AttributeBinding binding) const {
  RenderPipelineDescriptor descriptor = {};
  const auto& vertexAttributes = programInfo->getVertexAttributes();
  const auto& instanceAttributes = programInfo->getInstanceAttributes();
  const auto& interfaceAttributes = programIR.IR().interface.attributes;
  const bool byLocation = binding == AttributeBinding::ByLocation;
  VertexBufferLayout vertexLayout(vertexAttributes);
  if (byLocation) {
    // The shader declares the attributes at the locations the IR assigned, so the pipeline reads
    // the same numbers instead of re-deriving them from emission order.
    for (size_t index = 0; index < vertexAttributes.size() && index < interfaceAttributes.size();
         ++index) {
      vertexLayout.shaderLocations.push_back(interfaceAttributes[index].location);
    }
  }
  descriptor.vertex.bufferLayouts = {vertexLayout};
  if (!instanceAttributes.empty()) {
    // An instanced draw's per-instance attributes ride their own buffer; the IR numbers them after
    // the per-vertex ones.
    VertexBufferLayout instanceLayout(instanceAttributes, VertexStepMode::Instance);
    if (byLocation) {
      for (size_t index = 0; index < instanceAttributes.size(); ++index) {
        const auto slot = vertexAttributes.size() + index;
        if (slot < interfaceAttributes.size()) {
          instanceLayout.shaderLocations.push_back(interfaceAttributes[slot].location);
        }
      }
    }
    descriptor.vertex.bufferLayouts.push_back(instanceLayout);
  }
  descriptor.vertex.module = std::move(vertexModule);
  descriptor.fragment.module = std::move(fragmentModule);
  descriptor.fragment.colorAttachments.push_back(programInfo->getPipelineColorAttachment());
  descriptor.layout = MakeBindingLayout(programIR.IR().interface);
  // The vertex provider walks the rectangle counterclockwise, while the model's y axis points
  // down; a clockwise front face matches the winding the model produces.
  descriptor.primitive = {programInfo->getCullMode(), FrontFace::CW};
  // Only the sample count is needed here. The mask and alphaToCoverage belong to RuntimeEffect
  // pipelines and would have to join the program key if this route ever sets them.
  descriptor.multisample.count = programInfo->getSampleCount();
  descriptor.depthStencil = programInfo->getDepthStencil();
  return descriptor;
}

bool ProgramBuilder::hasUniformBlock(ShaderStage stage) const {
  for (const auto& block : programIR.IR().interface.uniformBlocks) {
    if (block.stage == stage) {
      return true;
    }
  }
  return false;
}

void ProgramBuilder::dumpIR() const {
  if (dumpIdentity != nullptr) {
    ShaderDump::DumpIR(*dumpIdentity, DumpProgramIR(programIR.IR()));
  }
}

bool ProgramBuilder::emitAndInstallProcessors() {
  emitAndInstallGeoProc();
  emitAndInstallFragProcessors();
  emitAndInstallXferProc();

  if (programIR.Failed()) {
    LOGE("ProgramBuilder: %s", programIR.Failure().c_str());
    dumpIR();
    return false;
  }
  std::string validationError = {};
  if (!ValidateProgramIR(programIR.IR(), &validationError)) {
    LOGE("ProgramBuilder: %s", validationError.c_str());
    dumpIR();
    return false;
  }
  const auto* caps = getContext()->shaderCaps();
  if (caps != nullptr && caps->requiresUniformControlFlow &&
      !ValidateUniformControlFlow(programIR.IR(), &validationError)) {
    LOGE("ProgramBuilder: %s", validationError.c_str());
    dumpIR();
    return false;
  }
  dumpIR();
  return checkResourceLimits();
}

void ProgramBuilder::emitAndInstallGeoProc() {
  // We don't want the RTAdjustName to be mangled, so it registers before the processor guard (the
  // suffix comes from the current processor, which is empty here).
  programIR.AddOpUniform(RTAdjustName, SLType::Float4, ShaderStage::Vertex);
  auto geometryProcessor = programInfo->getGeometryProcessor();
  // Set the current processor so that all variable names will be mangled correctly.
  ProcessorGuard processorGuard(this, geometryProcessor);

  for (const auto* attributes :
       {&geometryProcessor->vertexAttributes(), &geometryProcessor->instanceAttributes()}) {
    for (const auto& attribute : *attributes) {
      ShaderVar var(attribute);
      programIR.AddAttribute({var.name(), var.type(), Precision::High, 0});
    }
  }
  GeometryProcessor::EmitArgs args(programInfo);
  {
    programIR.SetStage(ShaderStage::Fragment);
    args.ctx.ir = &programIR;
    args.ctx.programBuilder = this;
    args.ctx.rawCoordSink = &transformedCoordVars;
    // Match ProgramInfo::prepareBindings() even if the shader reads textures out of order.
    const auto count = geometryProcessor->numTextureSamplers();
    if (count != 0) {
      const auto begin = samplerHandles.size();
      for (size_t i = 0; i < count; ++i) {
        const auto name = count == 1 ? "TextureSampler"
                                     : SamplerContract::TextureSamplerPrefix + std::to_string(i);
        makeSampler(geometryProcessor->textureAt(i), name);
      }
      samplerSpans[geometryProcessor] = {begin, samplerHandles.size() - begin};
      args.ctx.geometrySamplerOwner = geometryProcessor;
    }
  }
  // The IR builder is always present: the emit code below assumes it, and a null would crash at
  // the first use instead of silently skipping the emission the way the retired guards did.
  DEBUG_ASSERT(args.ctx.ir != nullptr);
  programIR.SetStage(ShaderStage::Vertex);
  const auto result = geometryProcessor->emitCode(args);
  programIR.SetStage(ShaderStage::Fragment);
  const auto swizzle = programInfo->getOutputSwizzle();
  if (swizzle != Swizzle::RGBA()) {
    programIR.SetOutputSwizzle(swizzle.c_str());
  }
  // The geometry returns the fragment chain's starting values; an absent one keeps the default the
  // chain link applies when no processor produced it.
  geoColorValue =
      result.color.valid() ? ValueAccess::Use(&programIR, result.color) : INVALID_VALUE_ID;
  geoCoverageValue =
      result.coverage.valid() ? ValueAccess::Use(&programIR, result.coverage) : INVALID_VALUE_ID;
}

void ProgramBuilder::emitAndInstallFragProcessors() {
  size_t coordIndex = 0;
  // Each link reads the previous link's output value; the printed name never leaves its own
  // emission.
  ValueID colorInput = geoColorValue;
  ValueID coverageInput = geoCoverageValue;
  ValueID* inOutValue = &colorInput;
  for (size_t i = 0; i < programInfo->numFragmentProcessors(); ++i) {
    if (i == programInfo->numColorFragmentProcessors()) {
      inOutValue = &coverageInput;
    }
    const auto fp = programInfo->getFragmentProcessor(i);
    const auto output = emitAndInstallFragProc(fp, &coordIndex, *inOutValue);
    *inOutValue = output;
    // The id protocol: record the tail of each chain leg for the xfer to read. The coverage leg
    // only exists when the chain extends past the color processors; without one the xfer reads
    // the literal constant.
    if (i + 1 == programInfo->numColorFragmentProcessors()) {
      colorChainValue = output;
    }
    if (i + 1 == programInfo->numFragmentProcessors() &&
        programInfo->numFragmentProcessors() > programInfo->numColorFragmentProcessors()) {
      // The xfer reads the coverage leg as a scalar broadcast. The projection is applied once at
      // the leg's tail so every processor family hands the same shape to the blend: a plain
      // TextureEffect is a TiledTextureEffect under clamp/clamp, and only the tail's shape reaches
      // the xfer.
      auto tail = output;
      if (tail != INVALID_VALUE_ID && !programIR.Failed()) {
        tail = programIR.CreateSwizzle(tail, "aaaa");
      }
      coverageChainValue = tail;
    }
  }
}

template <typename T>
static const T* GetPointer(const std::vector<T>& vector, size_t atIndex) {
  if (atIndex >= vector.size()) {
    return nullptr;
  }
  return &vector[atIndex];
}

ValueID ProgramBuilder::emitAndInstallFragProc(const FragmentProcessor* processor,
                                               size_t* coordIndex, ValueID inputValue) {
  ProcessorGuard processorGuard(this, processor);

  const auto* coords = GetPointer(transformedCoordVars, *coordIndex);
  FragmentProcessor::Iter fpIter(processor);
  int samplerIndex = 0;
  while (const auto subFP = fpIter.next()) {
    *coordIndex += subFP->numCoordTransforms();
    const auto spanBegin = samplerHandles.size();
    const auto count = subFP->numTextureSamplers();
    for (size_t i = 0; i < count; ++i) {
      std::string name = SamplerContract::TextureSamplerPrefix;
      name += std::to_string(samplerIndex++);
      makeSampler(subFP->textureAt(i), name);
    }
    samplerSpans[subFP] = {spanBegin, samplerHandles.size() - spanBegin};
  }
  ShaderCtx ctx(programIR);
  ctx.programBuilder = this;
  ctx.rawInput = inputValue;
  ctx.children.setOwner(processor);
  ctx.children.setCoords(coords, coords ? processor->numCoordTransforms() : 0);

  const auto output = processor->emitCode(ctx);
  if (!output.valid()) {
    programIR.MarkFailed("the processor '" + processor->name() + "' produced no color");
    return INVALID_VALUE_ID;
  }
  return ValueAccess::Use(&programIR, output);
}

ValueID ProgramBuilder::resolveChainValue(ValueID chainTail, ValueID fallback) {
  if (chainTail != INVALID_VALUE_ID) {
    return chainTail;
  }
  if (fallback != INVALID_VALUE_ID) {
    return fallback;
  }
  const auto one = programIR.CreateConstant(1.0f);
  return programIR.CreateConstruct(SLType::Float4, {one, one, one, one});
}

void ProgramBuilder::emitAndInstallXferProc() {
  auto xferProcessor = programInfo->getXferProcessor();
  ProcessorGuard processorGuard(this, xferProcessor);

  SamplerHandle dstTextureSamplerHandle;
  if (auto dstTextureView = xferProcessor->dstTextureView()) {
    dstTextureSamplerHandle =
        makeSampler(dstTextureView->getTexture(), SamplerContract::DstTexture);
  }

  // The id protocol: the chain tails come from the registry, not from a name search. A chain
  // that never emitted (a GP-only program) reads the literal constants, matching the text
  // route's defaults.
  const auto inputColorValue = resolveChainValue(colorChainValue, geoColorValue);
  const auto inputCoverageValue = resolveChainValue(coverageChainValue, geoCoverageValue);
  ShaderCtx ctx(programIR);
  ctx.programBuilder = this;
  ctx.rawInput = inputColorValue;
  ctx.rawInputCoverage = inputCoverageValue;
  ctx.destinationSampler = dstTextureSamplerHandle;
  DEBUG_ASSERT(ctx.ir != nullptr);
  const auto output = xferProcessor->emitCode(ctx);
  if (!output.valid()) {
    programIR.MarkFailed("the xfer processor '" + xferProcessor->name() + "' produced no color");
    return;
  }
  // The orchestrator owns the one store into the fragment output: the output swizzle applies
  // exactly once, and a missing xfer result is a failure instead of a silent pass-through.
  programIR.StoreColorOutput(ValueAccess::Use(&programIR, output));
}

SamplerHandle ProgramBuilder::makeSampler(std::shared_ptr<Texture> texture,
                                          const std::string& name) {
  if (texture == nullptr) {
    // A proxy whose view has not been instantiated must fail the build rather than crash here.
    programIR.MarkFailed("a texture sampler is registered without a texture");
    return {};
  }
  // The same texture can be added multiple times, each with a different name.
  SLType format;
  switch (texture->type()) {
    case TextureType::External:
      format = SLType::TextureExternalSampler;
      break;
    case TextureType::Rectangle:
      format = SLType::Texture2DRectSampler;
      break;
    default:
      format = SLType::Texture2DSampler;
      break;
  }
  const auto samplerName = programIR.MangleName(name);
  // One slot per name: a repeat registration reuses it, so the declared samplers, the bound
  // textures and the tree's sample points keep the same count.
  for (size_t index = 0; index < samplerSlots.size(); ++index) {
    if (samplerSlots[index].name == samplerName) {
      // The name already has a slot, and this registration records one more handle naming it: the
      // slot count stays the number of distinct samplers while a processor that appears twice in
      // the tree keeps a non-zero span. The scan is bounded by the samplers one stage may declare.
      samplerHandles.emplace_back(index);
      return SamplerHandle(index);
    }
  }
  const auto index = samplerSlots.size();
  SamplerSlot slot = {};
  slot.name = samplerName;
  slot.value = programIR.AddSampler({samplerName, format, 0});
  slot.swizzle = Swizzle::ForRead(texture->format());
  samplerSlots.push_back(std::move(slot));
  samplerHandles.emplace_back(index);
  return SamplerHandle(index);
}

SamplerHandle ProgramBuilder::samplerAt(const Processor* processor, size_t index) const {
  const auto iter = samplerSpans.find(processor);
  if (iter == samplerSpans.end() || index >= iter->second.count) {
    return {};
  }
  const auto slot = iter->second.begin + index;
  return slot < samplerHandles.size() ? samplerHandles[slot] : SamplerHandle();
}

void ProgramBuilder::enterProcessorScope(const Processor* processor) {
  const int index = processor ? programInfo->getProcessorIndex(processor) : -1;
  processorOwners.push_back(index < 0 ? NO_UNIFORM_OWNER : static_cast<uint32_t>(index));
  programIR.EnterProcessor(processorOwners.back());
}

void ProgramBuilder::leaveProcessorScope() {
  processorOwners.pop_back();
  programIR.EnterProcessor(processorOwners.empty() ? NO_UNIFORM_OWNER : processorOwners.back());
}

}  // namespace tgfx
