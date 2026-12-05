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
#include "gpu/glsl/GLSLFragmentShaderBuilder.h"
#include "gpu/glsl/GLSLVertexShaderBuilder.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/TextDialect.h"
#include "gpu/processors/GeometryProcessor.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
class ProgramBuilder {
 private:
  /// One backend's row in the program-build table: the bundle section its shaders come from, how
  /// the shared processor walk ends, and whether the sampler ceiling applies to it. The table is
  /// what replaces the per-backend ProgramBuilder subclasses.
  struct BackendProgramConfig {
    Backend backend = Backend::OpenGL;
    const char* name = "OpenGL";
    ShaderLibraryLanguage language = ShaderLibraryLanguage::GLSL;
    std::shared_ptr<Program> (ProgramBuilder::*finalize)() = nullptr;
    bool checksSamplerCount = true;
  };

 public:
  /**
   * Generates a shader program.
   */
  static std::shared_ptr<Program> CreateProgram(Context* context, const ProgramInfo* programInfo);

  ~ProgramBuilder() = default;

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

  /// Declares one sampler and registers its IR value; the handle indexes the sampler list and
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

  VaryingHandler* varyingHandler() {
    return &_varyingHandler;
  }

  VertexShaderBuilder* vertexShaderBuilder() {
    return &_vertexBuilder;
  }

  FragmentShaderBuilder* fragmentShaderBuilder() {
    return &_fragBuilder;
  }

 protected:
  Context* context = nullptr;
  const ProgramInfo* programInfo = nullptr;
  int numFragmentSamplers = 0;

  ProgramBuilder(Context* context, const ProgramInfo* programInfo,
                 const BackendProgramConfig& config);

  ProgramIRBuilder& programIRBuilder() {
    return programIR;
  }

  const ProgramIRBuilder& programIRBuilder() const {
    return programIR;
  }

  /// The program every printer and the SPIR-V builder consume. Valid only after
  /// emitAndInstallProcessors() returned true; the credential is what keeps a half-emitted program
  /// away from them.
  const ValidatedIR& validatedIR() const;

  /// Builds one stage's CPU uniform block from the IR: offsets and sizes are copied from the
  /// single place they were assigned, never recomputed.
  std::unique_ptr<UniformData> makeUniformData(ShaderStage stage);

  /// Creates both stage modules from the printed stage texts. The Vulkan route does not use
  /// this: its modules are SPIR-V binaries whose slots come from the linker's layout.
  std::pair<std::shared_ptr<ShaderModule>, std::shared_ptr<ShaderModule>> makeStageModules(
      const std::string& vertexText, const std::string& fragmentText,
      const TextDialect& dialect) const;

  /// The whole text route after the processors emitted: assembles both stage bodies, prints the
  /// stage shells through `printShell`, dumps and compiles the texts and builds the pipeline and
  /// the uniform data. The dialect carries every fact the route needs beyond the IR; the shell
  /// carries the language's entry point. Returns null when any step fails.
  std::shared_ptr<Program> buildTextProgram(const TextDialect& dialect,
                                            StageShellPrinter printShell);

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

  bool checkSamplerCounts() const;

 private:
  /// The table row this build runs under, looked up once from the context's backend.
  static const BackendProgramConfig& ConfigFor(Backend backend);

  std::shared_ptr<Program> finalizeGLSLText();
  std::shared_ptr<Program> finalizeMetalText();
  std::shared_ptr<Program> finalizeWebGPUText();
  std::shared_ptr<Program> finalizeHLSLText();
  std::shared_ptr<Program> finalizeVulkanIR();

  BackendProgramConfig backendConfig = {};
  VaryingHandler _varyingHandler;
  GLSLVertexShaderBuilder _vertexBuilder;
  GLSLFragmentShaderBuilder _fragBuilder;

  std::vector<const Processor*> currentProcessors = {};
  std::vector<CoordValue> transformedCoordVars = {};
  ValueID subsetValue = INVALID_VALUE_ID;
  ProgramIRBuilder programIR = {};
  std::optional<ValidatedIR> validatedProgram = {};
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
                                                         const std::string& input,
                                                         ValueID inputValue, bool isCoverage);

  void emitAndInstallXferProc(const std::string& colorIn, const std::string& coverageIn);

  SamplerHandle emitSampler(std::shared_ptr<Texture> texture, const std::string& name);

  std::shared_ptr<ShaderModule> makeStageModule(ShaderStage stage, const std::string& text,
                                                const TextDialect& dialect) const;

  /// A varying the fragment body reads must be written by the printed vertex body, or the link
  /// stage rejects the program. The comparison runs on value ids: the names only print.
  bool checkVaryingWriters() const;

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
