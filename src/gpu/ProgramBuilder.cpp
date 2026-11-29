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
#include "gpu/ShaderBindingLayout.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/XferProcessor.h"

namespace tgfx {
class ProcessorGuard {
 public:
  ProcessorGuard(ProgramBuilder* builder, const Processor* processor) : builder(builder) {
    builder->currentProcessors.push_back(processor);
  }

  ~ProcessorGuard() {
    builder->currentProcessors.pop_back();
  }

 private:
  ProgramBuilder* builder = nullptr;
};

ProgramBuilder::ProgramBuilder(Context* context, const ProgramInfo* programInfo)
    : context(context), programInfo(programInfo) {
}

std::unique_ptr<UniformData> ProgramBuilder::makeUniformData(ShaderStage stage) {
  return UniformData::Make(programIR.IR().interface, stage);
}

static const char* UniformBlockNameOf(ShaderStage stage) {
  return stage == ShaderStage::Vertex ? VertexUniformBlockName : FragmentUniformBlockName;
}

std::shared_ptr<ShaderModule> ProgramBuilder::makeStageModule(ShaderStage stage,
                                                              const std::string& text,
                                                              const ModuleTraits& traits) const {
  ShaderModuleDescriptor descriptor = {};
  descriptor.code = text;
  descriptor.stage = stage;
  descriptor.format = traits.format;
  const int slot = traits.uniformSlots[stage == ShaderStage::Vertex ? 0 : 1];
  if (slot >= 0 && hasUniformBlock(stage)) {
    descriptor.uniformSlots[UniformBlockNameOf(stage)] = static_cast<unsigned>(slot);
  }
  return context->gpu()->createShaderModule(descriptor);
}

std::pair<std::shared_ptr<ShaderModule>, std::shared_ptr<ShaderModule>>
ProgramBuilder::makeStageModules(const std::string& vertexText, const std::string& fragmentText,
                                 const ModuleTraits& traits) const {
  auto vertexShader = makeStageModule(ShaderStage::Vertex, vertexText, traits);
  if (vertexShader == nullptr) {
    return {nullptr, nullptr};
  }
  auto fragmentShader = makeStageModule(ShaderStage::Fragment, fragmentText, traits);
  if (fragmentShader == nullptr) {
    return {nullptr, nullptr};
  }
  return {vertexShader, fragmentShader};
}

BindingLayout ProgramBuilder::synthesizeBindingLayout() const {
  BindingLayout layout = {};
  if (hasUniformBlock(ShaderStage::Vertex)) {
    layout.uniformBlocks.emplace_back(VertexUniformBlockName, VERTEX_UBO_BINDING_POINT,
                                      ShaderVisibility::Vertex);
  }
  if (hasUniformBlock(ShaderStage::Fragment)) {
    layout.uniformBlocks.emplace_back(FragmentUniformBlockName, FRAGMENT_UBO_BINDING_POINT,
                                      ShaderVisibility::Fragment);
  }
  int textureBinding = 0;
  for (const auto& sampler : uniformHandler()->getSamplers()) {
    layout.textureSamplers.emplace_back(sampler.name(), textureBinding++);
  }
  return layout;
}

RenderPipelineDescriptor ProgramBuilder::fillPipelineDescriptor(
    std::shared_ptr<ShaderModule> vertexModule, std::shared_ptr<ShaderModule> fragmentModule,
    AttributeBinding binding, const BindingLayout* layoutOverride) const {
  RenderPipelineDescriptor descriptor = {};
  const auto& vertexAttributes = programInfo->getVertexAttributes();
  const auto& instanceAttributes = programInfo->getInstanceAttributes();
  const bool byLocation = binding == AttributeBinding::ByLocation;
  VertexBufferLayout vertexLayout(vertexAttributes);
  if (byLocation) {
    for (size_t index = 0; index < vertexAttributes.size(); ++index) {
      vertexLayout.shaderLocations.push_back(static_cast<uint32_t>(index));
    }
  }
  descriptor.vertex.bufferLayouts = {vertexLayout};
  if (!instanceAttributes.empty()) {
    // An instanced draw's per-instance attributes ride their own buffer; their locations continue
    // the per-vertex numbering, the dense convention every location-based backend declares.
    VertexBufferLayout instanceLayout(instanceAttributes, VertexStepMode::Instance);
    if (byLocation) {
      for (size_t index = 0; index < instanceAttributes.size(); ++index) {
        instanceLayout.shaderLocations.push_back(
            static_cast<uint32_t>(vertexAttributes.size() + index));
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

ValueID ProgramBuilder::registerUniform(const std::string& baseName, const std::string& name,
                                        UniformFormat format, ShaderStage stage, uint32_t count) {
  const auto processor = currentProcessors.empty() ? nullptr : currentProcessors.back();
  const int index = processor == nullptr ? -1 : programInfo->getProcessorIndex(processor);
  UniformIR uniform = {};
  uniform.name = name;
  uniform.type = SLTypeOf(format);
  uniform.stage = stage;
  uniform.count = count;
  // The registration precedes every expression that reads the value, so this precision is the one
  // the value keeps (InternValue deduplicates by name and never lowers it).
  uniform.precision = Precision::High;
  uniform.baseName = baseName;
  uniform.owner = index < 0 ? NO_UNIFORM_OWNER : static_cast<uint32_t>(index);
  return programIR.AddUniform(std::move(uniform));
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
  emitFSOutputSwizzle();

  if (programIR.Failed()) {
    LOGE("ProgramBuilder: %s", programIR.Failure().c_str());
    return false;
  }
  std::string validationError;
  if (!ValidateProgramIR(programIR.IR(), &validationError)) {
    LOGE("ProgramBuilder: %s", validationError.c_str());
    return false;
  }
  return checkSamplerCounts();
}

void ProgramBuilder::emitAndInstallGeoProc(std::string* outputColor, std::string* outputCoverage) {
  // We don't want the RTAdjustName to be mangled, so we add it to the uniform handler before the
  // processor guard.
  uniformHandler()->addUniform(RTAdjustName, UniformFormat::Float4, ShaderStage::Vertex);
  auto geometryProcessor = programInfo->getGeometryProcessor();
  // Set the current processor so that all variable names will be mangled correctly.
  ProcessorGuard processorGuard(this, geometryProcessor);
  nameExpression(outputColor, "outputColor");
  nameExpression(outputCoverage, "outputCoverage");

  auto processorIndex = programInfo->getProcessorIndex(geometryProcessor);
  // Enclose custom code in a block to avoid namespace conflicts
  fragmentShaderBuilder()->codeAppendf("{ // Processor%d : %s\n", processorIndex,
                                       geometryProcessor->name().c_str());
  vertexShaderBuilder()->codeAppendf("// Processor%d : %s\n", processorIndex,
                                     geometryProcessor->name().c_str());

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

  GeometryProcessor::EmitArgs args(vertexShaderBuilder(), fragmentShaderBuilder(), varyingHandler(),
                                   uniformHandler(), getContext()->shaderCaps(), *outputColor,
                                   *outputCoverage, &transformHandler, &subsetVarName,
                                   &programIRBuilder());
  programIRBuilder().SetStage(ShaderStage::Vertex);
  geometryProcessor->emitCode(args);
  programIRBuilder().SetStage(ShaderStage::Fragment);
  // The id registry reads back the values the geometry's own emission created (its output
  // statements' destinations): minting fresh ones here would break the link the moment the
  // printer's name pass makes same-name-different-id pairs print differently.
  for (const auto& value : programIRBuilder().IR().values) {
    if (value.debugName == *outputColor) {
      geoColorValue = value.id;
    } else if (value.debugName == *outputCoverage) {
      geoCoverageValue = value.id;
    }
  }
  fragmentShaderBuilder()->codeAppend("}");
}

void ProgramBuilder::emitAndInstallFragProcessors(std::string* color, std::string* coverage) {
  size_t transformedCoordVarsIdx = 0;
  std::string** inOut = &color;
  for (size_t i = 0; i < programInfo->numFragmentProcessors(); ++i) {
    if (i == programInfo->numColorFragmentProcessors()) {
      inOut = &coverage;
    }
    const auto fp = programInfo->getFragmentProcessor(i);
    auto output = emitAndInstallFragProc(fp, transformedCoordVarsIdx, **inOut,
                                         i >= programInfo->numColorFragmentProcessors());
    FragmentProcessor::Iter iter(fp);
    while (const FragmentProcessor* tempFP = iter.next()) {
      transformedCoordVarsIdx += tempFP->numCoordTransforms();
    }
    **inOut = output.first;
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
    bool isCoverage) {
  ProcessorGuard processorGuard(this, processor);
  std::string output;
  nameExpression(&output, "output");

  // Enclose custom code in a block to avoid namespace conflicts
  fragmentShaderBuilder()->codeAppendf("{ // Processor%d : %s\n",
                                       programInfo->getProcessorIndex(processor),
                                       processor->name().c_str());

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
  ValueID inputValue = INVALID_VALUE_ID;
  if (!input.empty()) {
    inputValue = programIR.InternValue(input, SLType::Float4, Precision::High, IRValueKind::Local);
  } else {
    // A chain head has no input color; the text route uses white, so the IR names the same
    // constant instead of interning an unnamed value no processor can define.
    const auto one = programIR.CreateConstant(1.0f);
    inputValue = programIR.CreateConstruct(SLType::Float4, {one, one, one, one});
  }
  const auto outputValue =
      programIR.InternValue(output, SLType::Float4, Precision::High, IRValueKind::Local);
  FragmentProcessor::EmitArgs args(fragmentShaderBuilder(), uniformHandler(), output, input,
                                   subsetVarName, &coords, &textureSamplers, {}, &programIR,
                                   inputValue, outputValue, &samplerValues, isCoverage);

  processor->emitCode(args);
  return {output, outputValue};
}

void ProgramBuilder::emitAndInstallXferProc(const std::string& colorIn,
                                            const std::string& coverageIn) {
  auto xferProcessor = programInfo->getXferProcessor();
  ProcessorGuard processorGuard(this, xferProcessor);
  fragmentShaderBuilder()->codeAppendf("{ // Processor%d : %s\n",
                                       programInfo->getProcessorIndex(xferProcessor),
                                       xferProcessor->name().c_str());

  SamplerHandle dstTextureSamplerHandle;
  if (auto dstTextureView = xferProcessor->dstTextureView()) {
    dstTextureSamplerHandle = emitSampler(dstTextureView->getTexture(), "DstTextureSampler");
  }

  std::string inputColor = !colorIn.empty() ? colorIn : "vec4(1.0)";
  std::string inputCoverage = !coverageIn.empty() ? coverageIn : "vec4(1.0)";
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
  XferProcessor::EmitArgs args(fragmentShaderBuilder(), uniformHandler(), inputColor, inputCoverage,
                               fragmentShaderBuilder()->colorOutputName(), dstTextureSamplerHandle,
                               &programIRBuilder(), inputColorValue, inputCoverageValue,
                               outputValue);
  args.samplerValues = &samplerValues;
  xferProcessor->emitCode(args);
  bool hasOutput = false;
  for (const auto& statement : programIRBuilder().IR().statements) {
    if (statement.kind == IRStatementKind::StoreOutput) {
      hasOutput = true;
      break;
    }
  }
  if (!hasOutput) {
    ValueID source = INVALID_VALUE_ID;
    for (const auto& value : programIRBuilder().IR().values) {
      if (value.debugName == inputColor) {
        source = value.id;
        break;
      }
    }
    if (source == INVALID_VALUE_ID && (inputColor == "vec4(1.0)" || inputColor == "1.0")) {
      const auto white = programIRBuilder().CreateConstant(1.0f);
      source = programIRBuilder().CreateConstruct(SLType::Float4, {white, white, white, white});
    } else if (source == INVALID_VALUE_ID && (inputColor == "vec4(0.0)" || inputColor == "0.0")) {
      const auto black = programIRBuilder().CreateConstant(0.0f);
      source = programIRBuilder().CreateConstruct(SLType::Float4, {black, black, black, black});
    }
    if (source != INVALID_VALUE_ID) {
      const auto output = programIRBuilder().CreateValue(SLType::Float4, Precision::High,
                                                         IRValueKind::Local, "fragmentOutput");
      programIRBuilder().StoreOutput(output, source);
    }
  }
  fragmentShaderBuilder()->codeAppend("}");
}

SamplerHandle ProgramBuilder::emitSampler(std::shared_ptr<Texture> texture,
                                          const std::string& name) {
  ++numFragmentSamplers;
  const auto handle = uniformHandler()->addSampler(texture, name);
  const auto value = uniformHandler()->getSamplerValue(handle);
  if (samplerValues.size() <= handle.toIndex()) {
    samplerValues.resize(handle.toIndex() + 1, INVALID_VALUE_ID);
  }
  samplerValues[handle.toIndex()] = value;
  return handle;
}

void ProgramBuilder::emitFSOutputSwizzle() {
  // Swizzle the fragment shader outputs if necessary.
  auto swizzle = programInfo->getOutputSwizzle();
  if (swizzle == Swizzle::RGBA()) {
    return;
  }
  auto fragBuilder = fragmentShaderBuilder();
  const auto& output = fragBuilder->colorOutputName();
  fragBuilder->codeAppendf("%s = %s.%s;", output.c_str(), output.c_str(), swizzle.c_str());
}

std::string ProgramBuilder::nameVariable(const std::string& name) const {
  auto processor = currentProcessors.empty() ? nullptr : currentProcessors.back();
  if (processor == nullptr) {
    return name;
  }
  return name + programInfo->getMangledSuffix(processor);
}

void ProgramBuilder::nameExpression(std::string* output, const std::string& baseName) {
  // Create var to hold the stage result. If we already have a valid output name, just use that
  // otherwise create a new mangled one. This name is only valid if we are reordering stages
  // and have to tell stage exactly where to put its output.
  std::string outName;
  if (!output->empty()) {
    outName = *output;
  } else {
    outName = nameVariable(baseName);
  }
  // Coverage is a geometric quantity (AA edge / clip / mask) that is sensitive to precision; a
  // mediump carrier can collapse interior coverage to zero on some ES GPUs. Declare the coverage
  // stage result as highp while keeping color at the default precision.
  if (getContext()->shaderCaps()->usesPrecisionModifiers && baseName == "outputCoverage") {
    fragmentShaderBuilder()->codeAppendf("highp vec4 %s;", outName.c_str());
  } else {
    fragmentShaderBuilder()->codeAppendf("vec4 %s;", outName.c_str());
  }
  *output = outName;
}

void ProgramBuilder::finalizeShaders() {
  vertexShaderBuilder()->finalize();
  fragmentShaderBuilder()->finalize();
}
}  // namespace tgfx
