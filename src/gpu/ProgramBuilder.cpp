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
#include "gpu/ShaderDump.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/ProgramIRDump.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/XferProcessor.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {
// FNV-1a over one stage's printed source. The Debug program-key audit uses the digest of the
// whole program's source to prove that two draws sharing one cache key really emit the same
// shader; Release never reads it.
uint64_t HashSource(uint64_t seed, const std::string& text) {
  for (const char raw : text) {
    seed ^= static_cast<unsigned char>(raw);
    seed *= 0x00000100000001B3ULL;
  }
  return seed;
}
}  // namespace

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
    : context(context), programInfo(programInfo), backendConfig(config), _varyingHandler(this),
      _vertexBuilder(this), _fragBuilder(this) {
}

const ProgramBuilder::BackendProgramConfig& ProgramBuilder::ConfigFor(Backend backend) {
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
      return config;
    }
  }
  // A context only carries a backend this binary was built for, so a miss means the two disagree.
  // Falling through to the OpenGL row would print another language's shaders and fail later at
  // module creation with no hint about the cause.
  LOGE("ProgramBuilder: backend %d has no program-build configuration", static_cast<int>(backend));
  return backends[0];
}

std::shared_ptr<Program> ProgramBuilder::CreateProgram(Context* context,
                                                       const ProgramInfo* programInfo) {
  auto backend = context != nullptr ? context->backend() : Backend::OpenGL;
  const auto& config = ConfigFor(backend);
  if (!ShaderLibraryBundle::ValidateForBackend(config.language, config.name)) {
    return nullptr;
  }
  ProgramBuilder builder(context, programInfo, config);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  return (builder.*(config.finalize))();
}

bool ProgramBuilder::checkSamplerCounts() const {
  if (!backendConfig.checksSamplerCount) {
    return true;
  }
  auto shaderCaps = context->shaderCaps();
  if (numFragmentSamplers > shaderCaps->maxFragmentSamplers) {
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
  for (const auto& statement : program.statements) {
    if (statement.stage == ShaderStage::Vertex && statement.kind == IRStatementKind::StoreVarying) {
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
    for (const auto arg : ExprArgs(expr)) {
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
  fragmentShaderBuilder()->declareCustomOutputColor();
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
    if (!dialect.fragmentOnlyLibrary) {
      inputs.functions = functions;
    } else if (index == 0) {
      inputs.functions = vertexFunctions;
    } else {
      inputs.functions = functions;
    }
    if (dialect.language == ShaderLibraryLanguage::GLSL) {
      // The GLSL shell reads its stage's builder facts: the version, the extensions, the
      // precision and the declared outputs. The other shells spell everything from the dialect.
      const ShaderBuilder* stageBuilder = nullptr;
      if (stage == ShaderStage::Vertex) {
        stageBuilder = vertexShaderBuilder();
      } else {
        stageBuilder = fragmentShaderBuilder();
      }
      inputs.versionDecl = stageBuilder->versionDecl();
      inputs.extensions = stageBuilder->extensions();
      inputs.precisionQualifier = stageBuilder->precisionQualifier();
      inputs.outputs = &stageBuilder->outputVars();
    }
    texts[index] = printShell(dialect, inputs);
    if (texts[index].empty()) {
      LOGE("ProgramBuilder: the %s stage shell cannot be printed",
           stage == ShaderStage::Vertex ? "vertex" : "fragment");
      return nullptr;
    }
  }
  DumpShaderStage(dialect.dumpName, ShaderStage::Vertex, dialect.dumpExtension, texts[0]);
  DumpShaderStage(dialect.dumpName, ShaderStage::Fragment, dialect.dumpExtension, texts[1]);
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
  const auto sourceDigest = HashSource(HashSource(0xCBF29CE484222325ULL, texts[0]), texts[1]);
  return std::make_shared<Program>(std::move(pipeline), std::move(vertexUniformData),
                                   std::move(fragmentUniformData), sourceDigest);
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

ValueID ProgramBuilder::registerVarying(const std::string& name, SLType type, bool isFlat) {
  return programIR.AddVarying({name, type, Precision::High, 0, isFlat});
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
  std::string inputColor;
  std::string inputCoverage;
  emitAndInstallGeoProc(&inputColor, &inputCoverage);
  emitAndInstallFragProcessors(&inputColor, &inputCoverage);
  emitAndInstallXferProc(inputColor, inputCoverage);

  if (programIR.Failed()) {
    LOGE("ProgramBuilder: %s", programIR.Failure().c_str());
    return false;
  }
  std::string validationError = {};
  if (!ValidateProgramIR(programIR.IR(), &validationError)) {
    LOGE("ProgramBuilder: %s", validationError.c_str());
    return false;
  }
  DumpProgramIRToDirectory(programIR.IR());
  return checkSamplerCounts();
}

void ProgramBuilder::emitAndInstallGeoProc(std::string* outputColor, std::string* outputCoverage) {
  // We don't want the RTAdjustName to be mangled, so it registers before the processor guard (the
  // suffix comes from the current processor, which is empty here).
  programIRBuilder().AddOpUniform(RTAdjustName, SLType::Float4, ShaderStage::Vertex);
  auto geometryProcessor = programInfo->getGeometryProcessor();
  // Set the current processor so that all variable names will be mangled correctly.
  ProcessorGuard processorGuard(this, geometryProcessor);
  nameExpression(outputColor, "outputColor");
  nameExpression(outputCoverage, "outputCoverage");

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
  GeometryProcessor::FPCoordTransformHandler transformHandler(programInfo, &transformedCoordVars);

  GeometryProcessor::EmitArgs args(fragmentShaderBuilder(), varyingHandler(), this,
                                   getContext()->shaderCaps(), *outputColor, *outputCoverage,
                                   &transformHandler, &subsetValue, &programIRBuilder());
  // The fragment outputs exist before the geometry emits: the emission stores into these values
  // instead of minting the same names again, and the chain link reads them back by id.
  {
    programIRBuilder().SetStage(ShaderStage::Fragment);
    args.colorOutput = programIRBuilder().CreateValue(SLType::Float4, Precision::High,
                                                      IRValueKind::Local, *outputColor);
    args.coverageOutput = programIRBuilder().CreateValue(SLType::Float4, Precision::High,
                                                         IRValueKind::Local, *outputCoverage);
    args.ctx.ir = &programIRBuilder();
    args.ctx.programBuilder = this;
    args.ctx.rawColorOutput = args.colorOutput;
    args.ctx.rawCoverageOutput = args.coverageOutput;
    // A geometry processor may sample: makeSampler registers into these tables, and the context
    // reads the value the handle resolves to.
    args.ctx.rawSamplerValues = &samplerValues;
  }
  // The IR builder is always present: the emit code below assumes it, and a null would crash at
  // the first use instead of silently skipping the emission the way the retired guards did.
  DEBUG_ASSERT(args.irBuilder != nullptr);
  programIRBuilder().SetStage(ShaderStage::Vertex);
  geometryProcessor->emitCode(args);
  programIRBuilder().SetStage(ShaderStage::Fragment);
  programIRBuilder().SetOutputSwizzle(programInfo->getOutputSwizzle().c_str());
  // The id protocol: the geometry's emission reported the values it stored through the args, so
  // the chain link reads them back without searching values by name.
  geoColorValue = args.colorOutput;
  geoCoverageValue = args.coverageOutput;
}

void ProgramBuilder::emitAndInstallFragProcessors(std::string* color, std::string* coverage) {
  size_t transformedCoordVarsIdx = 0;
  std::string** inOut = &color;
  // The id travels beside the text name: each link reads the previous link's output value.
  ValueID colorInput = geoColorValue;
  ValueID coverageInput = geoCoverageValue;
  ValueID* inOutValue = &colorInput;
  for (size_t i = 0; i < programInfo->numFragmentProcessors(); ++i) {
    if (i == programInfo->numColorFragmentProcessors()) {
      inOut = &coverage;
      inOutValue = &coverageInput;
    }
    const auto fp = programInfo->getFragmentProcessor(i);
    auto output = emitAndInstallFragProc(fp, transformedCoordVarsIdx, **inOut, *inOutValue,
                                         i >= programInfo->numColorFragmentProcessors());
    FragmentProcessor::Iter iter(fp);
    while (const FragmentProcessor* tempFP = iter.next()) {
      transformedCoordVarsIdx += tempFP->numCoordTransforms();
    }
    **inOut = output.first;
    *inOutValue = output.second;
    // The id protocol: record the tail of each chain leg for the xfer to read. The coverage leg
    // only exists when the chain extends past the color processors; without one the xfer reads
    // the literal constant.
    if (i + 1 == programInfo->numColorFragmentProcessors()) {
      colorChainValue = output.second;
    }
    if (i + 1 == programInfo->numFragmentProcessors() &&
        programInfo->numFragmentProcessors() > programInfo->numColorFragmentProcessors()) {
      coverageChainValue = output.second;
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

std::pair<std::string, ValueID> ProgramBuilder::emitAndInstallFragProc(
    const FragmentProcessor* processor, size_t transformedCoordVarsIdx, const std::string& input,
    ValueID inputValue, bool isCoverage) {
  ProcessorGuard processorGuard(this, processor);
  std::string output;
  nameExpression(&output, "output");

  std::vector<SamplerHandle> texSamplers;
  FragmentProcessor::Iter fpIter(processor);
  int samplerIndex = 0;
  while (const auto subFP = fpIter.next()) {
    for (size_t i = 0; i < subFP->numTextureSamplers(); ++i) {
      std::string name = "TextureSampler_";
      name += std::to_string(samplerIndex++);
      auto texture = subFP->textureAt(i);
      texSamplers.emplace_back(emitSampler(texture, name));
    }
  }
  FragmentProcessor::TransformedCoordVars coords(
      processor, GetPointer(transformedCoordVars, transformedCoordVarsIdx));
  FragmentProcessor::TextureSamplers textureSamplers(processor, GetPointer(texSamplers, 0));
  // The caller passes the previous link's value, so the chain needs no name lookup: a
  // same-named twin can never be picked up instead.
  (void)input;
  if (inputValue == INVALID_VALUE_ID) {
    // A chain head with no geometry value still needs a color: the text route used white.
    const auto one = programIR.CreateConstant(1.0f);
    inputValue = programIR.CreateConstruct(SLType::Float4, {one, one, one, one});
  }
  const auto outputValue =
      programIR.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, output);
  ShaderCtx ctx = {};
  ctx.ir = &programIR;
  ctx.programBuilder = this;
  ctx.rawInput = inputValue;
  ctx.rawOutput = outputValue;
  ctx.rawOutputName = output;
  ctx.rawSubset = subsetValue;
  ctx.rawIsCoverage = isCoverage;
  ctx.rawOwner = processor;
  ctx.rawCoords = coords.data();
  ctx.rawCoordCount = coords.count();
  ctx.rawSamplers = textureSamplers.data();
  ctx.rawSamplerCount = textureSamplers.count();
  ctx.rawSamplerValues = &samplerValues;

  processor->emitCode(ctx);
  return {output, outputValue};
}

void ProgramBuilder::emitAndInstallXferProc(const std::string& colorIn,
                                            const std::string& coverageIn) {
  auto xferProcessor = programInfo->getXferProcessor();
  ProcessorGuard processorGuard(this, xferProcessor);

  SamplerHandle dstTextureSamplerHandle;
  if (auto dstTextureView = xferProcessor->dstTextureView()) {
    dstTextureSamplerHandle = emitSampler(dstTextureView->getTexture(), "DstTextureSampler");
  }

  // The chain head names no input; the processors read the value ids, and the white constant the
  // emit path builds stands in for the literal the text route spelled.
  const std::string inputColor = colorIn;
  const std::string inputCoverage = coverageIn;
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
  const auto outputValue = programIRBuilder().CreateValue(SLType::Float4, Precision::High,
                                                          IRValueKind::Local, "fragmentOutput");
  programIRBuilder().MarkStageRole(outputValue, IRStageRole::FragmentOutput);
  XferProcessor::EmitArgs args(fragmentShaderBuilder(), this,
                               fragmentShaderBuilder()->colorOutputName(), dstTextureSamplerHandle,
                               &programIRBuilder(), inputColorValue, inputCoverageValue,
                               outputValue);
  DEBUG_ASSERT(args.irBuilder != nullptr);
  args.samplerValues = samplerValues;
  args.ctx.rawSamplerValues = &args.samplerValues;
  args.ctx.destinationSampler = dstTextureSamplerHandle;
  xferProcessor->emitCode(args);
  bool hasOutput = false;
  const auto& ir = programIRBuilder().IR();
  for (const auto& statement : ir.statements) {
    if (statement.kind != IRStatementKind::StoreOutput ||
        statement.stage != ShaderStage::Fragment || statement.dst.base >= ir.values.size()) {
      continue;
    }
    if (ir.values[statement.dst.base].role == IRStageRole::FragmentOutput) {
      hasOutput = true;
      break;
    }
  }
  if (!hasOutput) {
    // The chain value the caller already resolved; nothing is re-found by name.
    const auto source = inputColorValue;
    if (source != INVALID_VALUE_ID) {
      const auto output = programIRBuilder().CreateValue(SLType::Float4, Precision::High,
                                                         IRValueKind::Local, "fragmentOutput");
      programIRBuilder().MarkStageRole(output, IRStageRole::FragmentOutput);
      programIRBuilder().StoreOutput(output, source);
    }
  }
}

SamplerHandle ProgramBuilder::makeSampler(std::shared_ptr<Texture> texture,
                                          const std::string& name) {
  // The same texture can be added multiple times, each with a different name.
  UniformFormat format;
  switch (texture->type()) {
    case TextureType::External:
      fragmentShaderBuilder()->addFeature(PrivateFeature::OESTexture,
                                          "GL_OES_EGL_image_external_essl3");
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
  samplerList.emplace_back(samplerName, format);
  const auto index = samplerList.size() - 1;
  // Registered here rather than at the emit path: some processors add a sampler directly, and the
  // interface must carry every sampler the shader uses. The value is kept beside the handle so the
  // emit path never has to register it twice.
  if (samplerValues.size() <= index) {
    samplerValues.resize(index + 1, INVALID_VALUE_ID);
  }
  samplerValues[index] = registerSampler(samplerName, SLTypeOf(format));
  samplerSwizzles.push_back(Swizzle::ForRead(texture->format()));
  return SamplerHandle(index);
}

ShaderVar ProgramBuilder::samplerVariable(SamplerHandle handle) const {
  return ShaderVar(samplerList[handle.toIndex()]);
}

SamplerHandle ProgramBuilder::emitSampler(std::shared_ptr<Texture> texture,
                                          const std::string& name) {
  ++numFragmentSamplers;
  return makeSampler(texture, name);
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
  vertexShaderBuilder()->finalize();
  fragmentShaderBuilder()->finalize();
}
}  // namespace tgfx
