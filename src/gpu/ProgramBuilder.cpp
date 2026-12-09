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
#include <set>
#include "core/utils/Log.h"
#include "gpu/ProgramAssembler.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ShaderDump.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/ProgramIRDump.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/StageDeclarations.h"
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

ProgramBuilder::ProgramBuilder(Context* context, const ProgramInfo* programInfo,
                               const BackendProgramConfig& config)
    : context(context), programInfo(programInfo), backendConfig(config) {
  // Only GLSL prints a precision qualifier ahead of the body.
  if (context != nullptr && context->shaderCaps()->usesPrecisionModifiers) {
    for (auto& facts : glslFacts) {
      facts.precisionQualifier = "precision mediump float;";
    }
  }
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
  // One row per backend: the bundle section, the shared walk's ending, and whether the sampler
  // ceiling applies. Only the entries this binary was built for exist, because each finalize body
  // lives in its backend's conditionally compiled directory.
  static const BackendProgramConfig backends[] = {
    {Backend::OpenGL, "OpenGL", ShaderLibraryLanguage::GLSL, &ProgramBuilder::finalizeGLSLText,
     true},
#if defined(TGFX_USE_VULKAN)
    // The SPIR-V route never counted fragment samplers; its descriptor layout is the place that
    // rejects an oversized set.
    {Backend::Vulkan, "Vulkan", ShaderLibraryLanguage::SPIRV, &ProgramBuilder::finalizeVulkanIR,
     false},
#endif
#if defined(TGFX_USE_METAL)
    {Backend::Metal, "Metal", ShaderLibraryLanguage::MSL, &ProgramBuilder::finalizeMetalText, true},
#endif
#if defined(TGFX_USE_WEBGPU)
    {Backend::WebGPU, "WebGPU", ShaderLibraryLanguage::WGSL, &ProgramBuilder::finalizeWebGPUText,
     true},
#endif
#if defined(TGFX_USE_D3D12)
    {Backend::D3D12, "D3D12", ShaderLibraryLanguage::HLSL, &ProgramBuilder::finalizeHLSLText, true},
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

std::shared_ptr<Program> ProgramBuilder::CreateProgram(Context* context,
                                                       const ProgramInfo* programInfo) {
  auto backend = context != nullptr ? context->backend() : Backend::OpenGL;
  const auto* config = ConfigFor(backend);
  if (config == nullptr) {
    return nullptr;
  }
  if (!ShaderLibraryBundle::ValidateForBackend(config->language, config->name)) {
    return nullptr;
  }
  ProgramBuilder builder(context, programInfo, *config);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  return (builder.*(config->finalize))();
}

bool ProgramBuilder::checkSamplerCounts() const {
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
  if (!backendConfig.checksSamplerCount) {
    return true;
  }
  auto shaderCaps = context->shaderCaps();
  if (samplerSlots.size() > static_cast<size_t>(shaderCaps->maxFragmentSamplers)) {
    LOGE("Program would use too many fragment samplers.");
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

std::shared_ptr<ShaderModule> ProgramBuilder::makeStageModule(ShaderStage stage,
                                                              const std::string& text,
                                                              const TextDialect& dialect) const {
  ShaderModuleDescriptor descriptor = {};
  descriptor.code = text;
  descriptor.stage = stage;
  descriptor.format = dialect.format;
  descriptor.dumpIdentity = dumpIdentity;
  const int slot = dialect.uniformSlots[stage == ShaderStage::Vertex ? 0 : 1];
  if (slot >= 0 && hasUniformBlock(stage)) {
    descriptor.uniformSlots[UniformBlockNameOf(stage)] = static_cast<unsigned>(slot);
  }
  return context->gpu()->createShaderModule(descriptor);
}

std::pair<std::shared_ptr<ShaderModule>, std::shared_ptr<ShaderModule>>
ProgramBuilder::makeStageModules(const std::string& vertexText, const std::string& fragmentText,
                                 const TextDialect& dialect) const {
  auto vertexShader = makeStageModule(ShaderStage::Vertex, vertexText, dialect);
  if (vertexShader == nullptr) {
    return {nullptr, nullptr};
  }
  auto fragmentShader = makeStageModule(ShaderStage::Fragment, fragmentText, dialect);
  if (fragmentShader == nullptr) {
    return {nullptr, nullptr};
  }
  return {vertexShader, fragmentShader};
}

bool ProgramBuilder::checkVaryingWriters() const {
  const auto& program = programIRBuilder().IR();
  std::set<ValueID> writtenVaryings = {};
  std::set<ValueID> readValues = {};
  for (const auto& statement : program.vertexStatements) {
    if (statement.kind == IRStatementKind::StoreVarying) {
      writtenVaryings.insert(statement.dst.base);
    }
    if (statement.src < program.values.size()) {
      readValues.insert(statement.src);
    }
    if (statement.dst.base < program.values.size()) {
      readValues.insert(statement.dst.base);
    }
  }
  for (const auto& expr : program.exprs) {
    for (const auto arg : ExprArgs(program, expr)) {
      if (arg < program.values.size()) {
        readValues.insert(arg);
      }
    }
  }
  for (const auto id : readValues) {
    if (program.values[id].kind == IRValueKind::Varying && writtenVaryings.count(id) == 0) {
      LOGE("ProgramBuilder: the varying '%s' has no vertex-side IR writer",
           program.values[id].debugName.c_str());
      return false;
    }
  }
  return true;
}

std::shared_ptr<Program> ProgramBuilder::buildTextProgram(const TextDialect& dialect,
                                                          StageShellPrinter printShell) {
  // Only the GLSL shell prints the color output declaration; the other languages spell their
  // stage targets from their own dialect.
  if (dialect.language == ShaderLibraryLanguage::GLSL) {
    glslFactsOf(ShaderStage::Fragment)
        .declareColorOutput(context->shaderCaps()->frameBufferFetchUsesSubpassInput);
  }
  ProgramAssembler assembler(this);
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string functions = {};
  std::string vertexFunctions = {};
  if (!assembler.assemble(programIRBuilder().IR(), dialect, &vertexBody, &fragmentBody, &functions,
                          &vertexFunctions)) {
    return nullptr;
  }
  if (!WritesVertexPosition(programIRBuilder().IR())) {
    LOGE("ProgramBuilder: the vertex stage never writes the clip-space position");
    return nullptr;
  }
  if (!checkVaryingWriters()) {
    return nullptr;
  }
  const bool readsDestinationColor = ReadsDestinationColor(programIRBuilder().IR());
  const std::string* bodies[2] = {&vertexBody, &fragmentBody};
  std::string texts[2] = {};
  for (size_t index = 0; index < 2; ++index) {
    const auto stage = index == 0 ? ShaderStage::Vertex : ShaderStage::Fragment;
    StageShellInputs inputs = {};
    inputs.stage = stage;
    inputs.interface = &programIRBuilder().IR().interface;
    inputs.body = *bodies[index];
    inputs.readsDestinationColor = index != 0 && readsDestinationColor;
    // One embedded library goes to both shells; otherwise the vertex shell carries the
    // vertex-stage operators alone, since the fragment ones may read fragment-only builtins.
    if (dialect.libraryPlacement == LibraryPlacement::Shared) {
      inputs.functions = functions;
    } else if (index == 0) {
      inputs.functions = vertexFunctions;
    } else {
      inputs.functions = functions;
    }
    if (dialect.language == ShaderLibraryLanguage::GLSL) {
      // The GLSL shell reads its stage's builder facts: the version, the extensions, the
      // precision and the declared outputs. The other shells spell everything from the dialect.
      inputs.glslFacts = &glslFactsOf(stage);
    }
    texts[index] = printShell(dialect, inputs);
    if (texts[index].empty()) {
      LOGE("ProgramBuilder: the %s stage shell cannot be printed",
           stage == ShaderStage::Vertex ? "vertex" : "fragment");
      return nullptr;
    }
  }
  auto modules = makeStageModules(texts[0], texts[1], dialect);
  if (modules.first == nullptr || modules.second == nullptr) {
    return nullptr;
  }
  auto descriptor = fillPipelineDescriptor(std::move(modules.first), std::move(modules.second),
                                           dialect.attributeBinding, nullptr);
  auto vertexUniformData = makeUniformData(ShaderStage::Vertex);
  auto fragmentUniformData = makeUniformData(ShaderStage::Fragment);
  auto pipeline = context->gpu()->createRenderPipeline(descriptor);
  if (pipeline == nullptr) {
    return nullptr;
  }
  return std::make_shared<Program>(std::move(pipeline), std::move(vertexUniformData),
                                   std::move(fragmentUniformData));
}

BindingLayout ProgramBuilder::synthesizeBindingLayout() const {
  BindingLayout layout = {};
  const auto slots = LayoutOf(programIRBuilder().IR().interface);
  for (const auto& block : slots.uniformBlocks) {
    layout.uniformBlocks.emplace_back(
        block.name, block.binding,
        block.stage == ShaderStage::Vertex ? ShaderVisibility::Vertex : ShaderVisibility::Fragment);
  }
  for (const auto& sampler : slots.textureSamplers) {
    layout.textureSamplers.emplace_back(sampler.first, sampler.second);
  }
  return layout;
}

RenderPipelineDescriptor ProgramBuilder::fillPipelineDescriptor(
    std::shared_ptr<ShaderModule> vertexModule, std::shared_ptr<ShaderModule> fragmentModule,
    AttributeBinding binding, const BindingLayout* layoutOverride) const {
  RenderPipelineDescriptor descriptor = {};
  const auto& vertexAttributes = programInfo->getVertexAttributes();
  const auto& instanceAttributes = programInfo->getInstanceAttributes();
  const auto& interfaceAttributes = programIRBuilder().IR().interface.attributes;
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
  descriptor.vertex.bindAttributesByLocation = byLocation;
  descriptor.vertex.module = std::move(vertexModule);
  descriptor.fragment.module = std::move(fragmentModule);
  descriptor.fragment.colorAttachments.push_back(programInfo->getPipelineColorAttachment());
  descriptor.layout = layoutOverride != nullptr ? *layoutOverride : synthesizeBindingLayout();
  // The vertex provider walks the rectangle counterclockwise, while the model's y axis points
  // down; a clockwise front face matches the winding the model produces.
  descriptor.primitive = {programInfo->getCullMode(), FrontFace::CW};
  // Only the sample count is needed here. The mask and alphaToCoverage belong to RuntimeEffect
  // pipelines and would have to join the program key if this route ever sets them.
  descriptor.multisample.count = programInfo->getSampleCount();
  descriptor.depthStencil = programInfo->getDepthStencil();
  return descriptor;
}

ValueID ProgramBuilder::registerSampler(const std::string& name, SLType type) {
  return programIR.AddSampler({name, type, 0});
}

bool ProgramBuilder::hasUniformBlock(ShaderStage stage) const {
  for (const auto& block : programIR.IR().interface.uniformBlocks) {
    if (block.stage == stage) {
      return true;
    }
  }
  return false;
}

bool ProgramBuilder::emitAndInstallProcessors() {
  emitAndInstallGeoProc();
  emitAndInstallFragProcessors();
  emitAndInstallXferProc();

  if (programIR.Failed()) {
    LOGE("ProgramBuilder: %s", programIR.Failure().c_str());
    return false;
  }
  std::string validationError = {};
  if (!ValidateProgramIR(programIR.IR(), &validationError)) {
    LOGE("ProgramBuilder: %s", validationError.c_str());
    return false;
  }
  if (dumpIdentity != nullptr) {
    ShaderDump::DumpIR(*dumpIdentity, DumpProgramIR(programIR.IR()));
  }
  return checkSamplerCounts();
}

void ProgramBuilder::emitAndInstallGeoProc() {
  // We don't want the RTAdjustName to be mangled, so it registers before the processor guard (the
  // suffix comes from the current processor, which is empty here).
  programIRBuilder().AddOpUniform(RTAdjustName, SLType::Float4, ShaderStage::Vertex);
  auto geometryProcessor = programInfo->getGeometryProcessor();
  // Set the current processor so that all variable names will be mangled correctly.
  ProcessorGuard processorGuard(this, geometryProcessor);

  for (const auto& attribute : geometryProcessor->vertexAttributes()) {
    programIRBuilder().AddAttribute(
        {ShaderVar(attribute).name(), ShaderVar(attribute).type(), Precision::High, 0});
  }
  // Instanced attributes ride the same vertex interface: an instanced draw's IR reads them the
  // way the per-vertex ones do, so both lists must reach the interface.
  for (const auto& attribute : geometryProcessor->instanceAttributes()) {
    programIRBuilder().AddAttribute(
        {ShaderVar(attribute).name(), ShaderVar(attribute).type(), Precision::High, 0});
  }
  GeometryProcessor::EmitArgs args(programInfo);
  {
    programIRBuilder().SetStage(ShaderStage::Fragment);
    args.ctx.ir = &programIRBuilder();
    args.ctx.programBuilder = this;
    args.ctx.rawCoordSink = &transformedCoordVars;
    // A geometry processor may sample: makeSampler registers into these tables, and the context
    // reads the value the handle resolves to.
  }
  // The IR builder is always present: the emit code below assumes it, and a null would crash at
  // the first use instead of silently skipping the emission the way the retired guards did.
  DEBUG_ASSERT(args.ctx.ir != nullptr);
  programIRBuilder().SetStage(ShaderStage::Vertex);
  const auto result = geometryProcessor->emitCode(args);
  programIRBuilder().SetStage(ShaderStage::Fragment);
  programIRBuilder().SetOutputSwizzle(programInfo->getOutputSwizzle().c_str());
  // The geometry returns the fragment chain's starting values; an absent one keeps the default the
  // chain link applies when no processor produced it.
  geoColorValue = result.color.valid() ? ValueAccess::Id(result.color) : INVALID_VALUE_ID;
  geoCoverageValue = result.coverage.valid() ? ValueAccess::Id(result.coverage) : INVALID_VALUE_ID;
  subsetValue = args.ctx.rawPublishedSubset;
}

void ProgramBuilder::emitAndInstallFragProcessors() {
  size_t transformedCoordVarsIdx = 0;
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
    const auto output = emitAndInstallFragProc(fp, transformedCoordVarsIdx, *inOutValue);
    FragmentProcessor::Iter iter(fp);
    while (const FragmentProcessor* tempFP = iter.next()) {
      transformedCoordVarsIdx += tempFP->numCoordTransforms();
    }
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
      if (tail != INVALID_VALUE_ID && !programIRBuilder().Failed()) {
        tail = programIRBuilder().CreateSwizzle(tail, "aaaa");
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
                                               size_t transformedCoordVarsIdx, ValueID inputValue) {
  ProcessorGuard processorGuard(this, processor);

  FragmentProcessor::Iter fpIter(processor);
  int samplerIndex = 0;
  while (const auto subFP = fpIter.next()) {
    const auto spanBegin = samplerHandles.size();
    for (size_t i = 0; i < subFP->numTextureSamplers(); ++i) {
      std::string name = SamplerContract::TextureSamplerPrefix;
      name += std::to_string(samplerIndex++);
      makeSampler(subFP->textureAt(i), name);
    }
    samplerSpans[subFP] = {spanBegin, samplerHandles.size() - spanBegin};
  }
  FragmentProcessor::TransformedCoordVars coords(
      processor, GetPointer(transformedCoordVars, transformedCoordVarsIdx));
  ShaderCtx ctx = {};
  ctx.ir = &programIR;
  ctx.programBuilder = this;
  ctx.rawInput = inputValue;
  ctx.rawSubset = subsetValue;
  ctx.rawOwner = processor;
  ctx.rawCoords = coords.data();
  ctx.rawCoordCount = coords.count();

  const auto output = processor->emitCode(ctx);
  if (!output.valid()) {
    programIR.MarkFailed("the processor '" + processor->name() + "' produced no color");
    return INVALID_VALUE_ID;
  }
  return ValueAccess::Id(output);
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
  auto chainValue = [&](ValueID chainTail, ValueID fallback) -> ValueID {
    if (chainTail != INVALID_VALUE_ID) {
      return chainTail;
    }
    if (fallback != INVALID_VALUE_ID) {
      return fallback;
    }
    const auto one = programIRBuilder().CreateConstant(1.0f);
    return programIRBuilder().CreateConstruct(SLType::Float4, {one, one, one, one});
  };
  const auto inputColorValue = chainValue(colorChainValue, geoColorValue);
  const auto inputCoverageValue =
      chainValue(coverageChainValue,
                 geoCoverageValue != INVALID_VALUE_ID ? geoCoverageValue : INVALID_VALUE_ID);
  ShaderCtx ctx = {};
  ctx.ir = &programIRBuilder();
  ctx.programBuilder = this;
  ctx.rawInput = inputColorValue;
  ctx.rawInputCoverage = inputCoverageValue;
  ctx.destinationSampler = dstTextureSamplerHandle;
  DEBUG_ASSERT(ctx.ir != nullptr);
  const auto output = xferProcessor->emitCode(ctx);
  if (!output.valid()) {
    programIRBuilder().MarkFailed("the xfer processor '" + xferProcessor->name() +
                                  "' produced no color");
    return;
  }
  // The orchestrator owns the one store into the fragment output: the output swizzle applies
  // exactly once, and a missing xfer result is a failure instead of a silent pass-through.
  const auto outputValue = programIRBuilder().CreateValue(SLType::Float4, Precision::High,
                                                          IRValueKind::Local, "fragmentOutput");
  programIRBuilder().MarkStageRole(outputValue, IRStageRole::FragmentOutput);
  programIRBuilder().StoreOutput(outputValue, ValueAccess::Id(output));
}

SamplerHandle ProgramBuilder::makeSampler(std::shared_ptr<Texture> texture,
                                          const std::string& name) {
  if (texture == nullptr) {
    // A proxy whose view has not been instantiated must fail the build rather than crash here.
    programIR.MarkFailed("a texture sampler is registered without a texture");
    return {};
  }
  // The same texture can be added multiple times, each with a different name.
  UniformFormat format;
  switch (texture->type()) {
    case TextureType::External:
      // The OES extension is a GLSL-only fact; the other backends read an external texture
      // through their own dialect.
      if (backendConfig.language == ShaderLibraryLanguage::GLSL) {
        glslFactsOf(ShaderStage::Fragment)
            .addFeature(PrivateFeature::OESTexture, "GL_OES_EGL_image_external_essl3");
      }
      format = UniformFormat::TextureExternalSampler;
      break;
    case TextureType::Rectangle:
      format = UniformFormat::Texture2DRectSampler;
      break;
    default:
      format = UniformFormat::Texture2DSampler;
      break;
  }
  const auto samplerName = nameVariable(name);
  // One slot per name: a repeat registration reuses it, so the declared samplers, the bound
  // textures and the tree's sample points keep the same count. Registered here rather than at the
  // emit path, because some processors add a sampler directly and the interface must carry every
  // sampler the shader uses.
  for (size_t index = 0; index < samplerSlots.size(); ++index) {
    if (samplerSlots[index].name == samplerName) {
      // The name already has a slot, but this registration still records a handle: a processor
      // that appears twice in the tree keeps a non-zero span, so its slice stays in range instead
      // of collapsing to a zero-length span that resolves to an invalid handle.
      samplerHandles.emplace_back(index);
      return SamplerHandle(index);
    }
  }
  const auto index = samplerSlots.size();
  SamplerSlot slot = {};
  slot.name = samplerName;
  slot.format = format;
  slot.value = registerSampler(samplerName, SLTypeOf(format));
  slot.swizzle = Swizzle::ForRead(texture->format());
  samplerSlots.push_back(std::move(slot));
  samplerHandles.emplace_back(index);
  return SamplerHandle(index);
}

ShaderVar ProgramBuilder::samplerVariable(SamplerHandle handle) const {
  if (!handle.isValid() || handle.toIndex() >= samplerSlots.size()) {
    return {};
  }
  const auto& slot = samplerSlots[handle.toIndex()];
  return ShaderVar(Uniform(slot.name, slot.format));
}

const SamplerHandle* ProgramBuilder::samplerSlice(const Processor* processor, size_t* count) const {
  *count = 0;
  const auto iter = samplerSpans.find(processor);
  if (iter == samplerSpans.end()) {
    return nullptr;
  }
  *count = iter->second.count;
  return samplerHandles.data() + iter->second.begin;
}

void ProgramBuilder::enterProcessorScope(const Processor* processor) {
  currentProcessors.push_back(processor);
  syncProcessorScope();
}

void ProgramBuilder::leaveProcessorScope() {
  currentProcessors.pop_back();
  syncProcessorScope();
}

void ProgramBuilder::syncProcessorScope() {
  const auto processor = currentProcessors.empty() ? nullptr : currentProcessors.back();
  const int index = processor == nullptr ? -1 : programInfo->getProcessorIndex(processor);
  programIR.EnterProcessor(
      index < 0 ? NO_UNIFORM_OWNER : static_cast<uint32_t>(index),
      processor == nullptr ? std::string() : programInfo->getMangledSuffix(processor));
}

std::string ProgramBuilder::nameVariable(const std::string& name) const {
  auto processor = currentProcessors.empty() ? nullptr : currentProcessors.back();
  if (processor == nullptr) {
    return name;
  }
  return name + programInfo->getMangledSuffix(processor);
}

void ProgramBuilder::nameExpression(std::string* output, const std::string& baseName) {
  // The name only feeds the IR: the printed declaration comes from the value's recorded
  // precision, so a coverage carrier stays highp without a text declaration here.
  std::string outName;
  if (!output->empty()) {
    outName = *output;
  } else {
    outName = nameVariable(baseName);
  }
  *output = outName;
}

void ProgramBuilder::finalizeShaders() {
  const auto* shaderCaps = context->shaderCaps();
  glslFacts[0].versionDecl = shaderCaps->versionDeclString;
  glslFacts[1].versionDecl = shaderCaps->versionDeclString;
}
}  // namespace tgfx
