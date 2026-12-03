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

#pragma once

#include "FragmentShaderBuilder.h"
#include "ProgramInfo.h"
#include "UniformData.h"
#include "VaryingHandler.h"
#include "VertexShaderBuilder.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/processors/GeometryProcessor.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
class ProgramBuilder {
 public:
  /**
   * Generates a shader program.
   */
  static std::shared_ptr<Program> CreateProgram(Context* context, const ProgramInfo* programInfo);

  virtual ~ProgramBuilder() = default;

  Context* getContext() const {
    return context;
  }

  const ProgramInfo* getProgramInfo() const {
    return programInfo;
  }

  /**
   * Generates a name for a variable. The generated string will be mangled to be processor-specific.
   */
  std::string nameVariable(const std::string& name) const;

  /// Registers one uniform into the program IR, the single place its offset is assigned. Called
  /// Whether the stage declares a uniform block (one per stage; more than one is rejected).
  bool hasUniformBlock(ShaderStage stage) const;

  /// Registers one varying into the program IR where it is declared, so the interface and the
  /// handler cannot disagree about which varyings exist.
  ValueID registerVarying(const std::string& name, SLType type, bool isFlat);

  /// Registers one sampler into the program IR where it is created. Both the emit path and the
  /// processors that add a sampler directly end up here.
  ValueID registerSampler(const std::string& name, SLType type);

  /// Every sampler the program uses, in registration order.
  const std::vector<Uniform>& samplers() const {
    return samplerList;
  }

  /// Declares one sampler and registers its IR value; the handle indexes samplers()/the parallel
  /// swizzle and id vectors.
  SamplerHandle makeSampler(std::shared_ptr<Texture> texture, const std::string& name);

  /// The sampler's variable, IR value and read swizzle, by handle.
  ShaderVar samplerVariable(SamplerHandle handle) const;
  ValueID samplerValue(SamplerHandle handle) const {
    return samplerValues[handle.toIndex()];
  }
  Swizzle samplerSwizzle(SamplerHandle handle) const {
    return samplerSwizzles[handle.toIndex()];
  }

  virtual VaryingHandler* varyingHandler() = 0;

  virtual VertexShaderBuilder* vertexShaderBuilder() = 0;

  virtual FragmentShaderBuilder* fragmentShaderBuilder() = 0;

 protected:
  Context* context = nullptr;
  const ProgramInfo* programInfo = nullptr;
  int numFragmentSamplers = 0;

  ProgramBuilder(Context* context, const ProgramInfo* programInfo);

  ProgramIRBuilder& programIRBuilder() {
    return programIR;
  }

  const ProgramIRBuilder& programIRBuilder() const {
    return programIR;
  }

  /// Builds one stage's CPU uniform block from the IR: offsets and sizes are copied from the
  /// single place they were assigned, never recomputed.
  std::unique_ptr<UniformData> makeUniformData(ShaderStage stage);

  /// The per-backend module facts: the payload format and the physical slot each stage's uniform
  /// block reports (Metal buffer(N), WGSL @binding(N), HLSL b{N}). GLSL leaves the slots unset
  /// because the GL path resolves the block by scanning the source.
  struct ModuleTraits {
    ShaderCodeFormat format = ShaderCodeFormat::GLSL;
    /// Indexed by ShaderStage; a negative entry leaves that stage's slot unreported.
    int uniformSlots[2] = {-1, -1};
  };

  /// How vertex attributes reach the shader: by name (GL and Metal declare plain names and the
  /// pipeline looks them up) or by flattened location index (Vulkan, WebGPU and D3D12 declare the
  /// dense location/semantic convention).
  enum class AttributeBinding { ByName, ByLocation };

  /// Creates both stage modules from the assembled stage texts. The Vulkan route does not use
  /// this: its modules are SPIR-V binaries whose slots come from the linker's layout.
  std::pair<std::shared_ptr<ShaderModule>, std::shared_ptr<ShaderModule>> makeStageModules(
      const std::string& vertexText, const std::string& fragmentText,
      const ModuleTraits& traits) const;

  /// Fills the pipeline descriptor every backend shares: the vertex and instance buffer layouts,
  /// both modules, the color attachment, the resource layout and the fixed primitive, multisample
  /// and depth-stencil state. layoutOverride replaces the synthesized uniform and sampler layout
  /// (the Vulkan route's SPIR-V numbering); a null pointer synthesizes from the program IR.
  RenderPipelineDescriptor fillPipelineDescriptor(std::shared_ptr<ShaderModule> vertexModule,
                                                  std::shared_ptr<ShaderModule> fragmentModule,
                                                  AttributeBinding binding,
                                                  const BindingLayout* layoutOverride) const;

  /// The uniform-block and texture-sampler bindings the program IR declares, in the order the
  /// backends bind them.
  BindingLayout synthesizeBindingLayout() const;

  /// The fragment chain's tail outputs (the id protocol): the xfer reads these directly
  /// instead of searching values by name. A chain that never emitted stays invalid.
  ValueID colorChainValue = INVALID_VALUE_ID;
  ValueID coverageChainValue = INVALID_VALUE_ID;
  /// The geometry processor's color and coverage outputs (the id protocol): the xfer's inputs
  /// fall back to them when no FP extends the chain (a GP-only fill).
  ValueID geoColorValue = INVALID_VALUE_ID;
  ValueID geoCoverageValue = INVALID_VALUE_ID;

  bool emitAndInstallProcessors();

  void finalizeShaders();

  virtual bool checkSamplerCounts() = 0;

 private:
  std::vector<const Processor*> currentProcessors = {};
  std::vector<CoordValue> transformedCoordVars = {};
  ValueID subsetValue = INVALID_VALUE_ID;
  ProgramIRBuilder programIR = {};
  std::vector<Uniform> samplerList = {};
  std::vector<Swizzle> samplerSwizzles = {};
  std::vector<ValueID> samplerValues = {};

  /**
   * Generates a possibly mangled name for a stage variable and writes it to the fragment shader.
   */
  void nameExpression(std::string* output, const std::string& baseName);

  void emitAndInstallGeoProc(std::string* outputColor, std::string* outputCoverage);

  void emitAndInstallFragProcessors(std::string* color, std::string* coverage);

  std::pair<std::string, ValueID> emitAndInstallFragProc(const FragmentProcessor* processor,
                                                         size_t transformedCoordVarsIdx,
                                                         const std::string& input, bool isCoverage);

  void emitAndInstallXferProc(const std::string& colorIn, const std::string& coverageIn);

  SamplerHandle emitSampler(std::shared_ptr<Texture> texture, const std::string& name);

  std::shared_ptr<ShaderModule> makeStageModule(ShaderStage stage, const std::string& text,
                                                const ModuleTraits& traits) const;

  /// Pushes the processor onto the name-mangling stack and mirrors its owner and suffix into
  /// the IR builder, so both uniform routes (the handler and the generated operator glue)
  /// register under the same identity. The leave restores the parent scope, never a blank one.
  void enterProcessorScope(const Processor* processor);

  void leaveProcessorScope();

  void syncProcessorScope();

  friend class FragmentShaderBuilder;
  friend class ProgramAssembler;
  friend class ShaderBuilder;
  friend class ProcessorGuard;
};
}  // namespace tgfx
