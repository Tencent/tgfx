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

#include "ProgramInfo.h"
#include "UniformData.h"
#include "gpu/glsl/GLSLShellFacts.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/TextDialect.h"
#include "gpu/processors/GeometryProcessor.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {

struct DumpIdentity;

/// One logical texture resource: the name, the type and the read swizzle the shader declares, and
/// the IR value it resolves to. The slot index is the handle's value, so a processor's slice is a
/// contiguous run of the builder's slot vector.
struct SamplerSlot {
  std::string name = {};
  UniformFormat format = UniformFormat::Texture2DSampler;
  ValueID value = INVALID_VALUE_ID;
  Swizzle swizzle = {};
};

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

  /// One builder per program: every field below accumulates across the processor emissions, so a
  /// copy would fork state that nothing resets. CreateProgram builds it on the stack and drops it.
  ProgramBuilder(const ProgramBuilder&) = delete;
  ProgramBuilder& operator=(const ProgramBuilder&) = delete;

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

  /// Whether the stage declares a uniform block (one per stage; more than one is rejected).
  bool hasUniformBlock(ShaderStage stage) const;

  /// Registers one sampler into the program IR where it is created. Both the emit path and the
  /// processors that add a sampler directly end up here.
  ValueID registerSampler(const std::string& name, SLType type);

  /// Declares one sampler and registers its IR value. A second registration under the same name
  /// reuses the existing slot: the shader declares one sampler, the draw binds one texture and the
  /// tree counts one sample point for it.
  SamplerHandle makeSampler(std::shared_ptr<Texture> texture, const std::string& name);

  /// The slot one processor owns, in declaration order. The fragment walk fills it as the sampler
  /// registers, so a child slice is a pointer into the handle vector instead of a subtree walk.
  struct SamplerSpan {
    size_t begin = 0;
    size_t count = 0;
  };

  /// The handle at `index` of the processor's slice, or an invalid handle when it declared none or
  /// the index is out of range. A child asks here instead of accumulating its siblings' counts. The
  /// lookup reads the vector by index, so a later makeSampler() that grows it can never leave a
  /// caller holding a stale pointer into it.
  SamplerHandle samplerAt(const Processor* processor, size_t index) const;

  /// The sampler's variable, IR value and read swizzle, by handle. An invalid handle answers with
  /// an empty result: a handle minted for a zero-length span would otherwise index the slot table
  /// with SIZE_MAX, since the default handle carries that value.
  ShaderVar samplerVariable(SamplerHandle handle) const;
  ValueID samplerValue(SamplerHandle handle) const {
    if (!handle.isValid() || handle.toIndex() >= samplerSlots.size()) {
      return INVALID_VALUE_ID;
    }
    return samplerSlots[handle.toIndex()].value;
  }
  Swizzle samplerSwizzle(SamplerHandle handle) const {
    if (!handle.isValid() || handle.toIndex() >= samplerSlots.size()) {
      return {};
    }
    return samplerSlots[handle.toIndex()].swizzle;
  }

  /// The GLSL-only facts one stage's shell prints. Only the GLSL route reads them; the other
  /// languages spell everything from their dialect.
  GLSLShellFacts& glslFactsOf(ShaderStage stage) {
    return glslFacts[stage == ShaderStage::Vertex ? 0 : 1];
  }

 protected:
  Context* context = nullptr;
  const ProgramInfo* programInfo = nullptr;
  std::shared_ptr<const DumpIdentity> dumpIdentity = nullptr;

  ProgramBuilder(Context* context, const ProgramInfo* programInfo,
                 const BackendProgramConfig& config);

  /// Fills the dump identity when a dump directory is named, and does nothing otherwise: the key
  /// formatting and the processor walk exist for the dump alone.
  void buildDumpIdentity();

  ProgramIRBuilder& programIRBuilder() {
    return programIR;
  }

  const ProgramIRBuilder& programIRBuilder() const {
    return programIR;
  }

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

  /// Writes the program's IR into the dump directory when a dump identity is installed. Called on
  /// the success path and ahead of every failed return: a program that failed validation is the one
  /// a caller needs to read.
  void dumpIR() const;

  bool checkSamplerCounts() const;

 private:
  /// The table row this build runs under, or null when the binary carries no configuration for the
  /// backend. A miss means the context and the binary disagree — a build problem, not a reason to
  /// print another language's shaders.
  static const BackendProgramConfig* ConfigFor(Backend backend);

  std::shared_ptr<Program> finalizeGLSLText();
  std::shared_ptr<Program> finalizeMetalText();
  std::shared_ptr<Program> finalizeWebGPUText();
  std::shared_ptr<Program> finalizeHLSLText();
  std::shared_ptr<Program> finalizeVulkanIR();

  BackendProgramConfig backendConfig = {};
  GLSLShellFacts glslFacts[2] = {};

  std::vector<const Processor*> currentProcessors = {};
  std::vector<CoordValue> transformedCoordVars = {};
  ValueID subsetValue = INVALID_VALUE_ID;
  ProgramIRBuilder programIR = {};
  /// One record per logical sampler, indexed by the handle's value.
  std::vector<SamplerSlot> samplerSlots = {};
  /// The same slots as handles, so a processor's slice is a contiguous run of this vector.
  std::vector<SamplerHandle> samplerHandles = {};
  /// The run each fragment processor owns, filled as it registers its samplers.
  std::unordered_map<const Processor*, SamplerSpan> samplerSpans = {};

  void emitAndInstallGeoProc();

  void emitAndInstallFragProcessors();

  ValueID emitAndInstallFragProc(const FragmentProcessor* processor, size_t transformedCoordVarsIdx,
                                 ValueID inputValue);

  void emitAndInstallXferProc();

  /// The chain tail the processor registry hands over, or the fallback when no chain emitted. A
  /// missing fallback reads the literal constants the text route used.
  ValueID resolveChainValue(ValueID chainTail, ValueID fallback);

  std::shared_ptr<ShaderModule> makeStageModule(ShaderStage stage, const std::string& text,
                                                const TextDialect& dialect) const;

  /// Pushes the processor onto the name-mangling stack and mirrors its owner and suffix into
  /// the IR builder, so every uniform the processors register lands under the same identity.
  /// The leave restores the parent scope, never a blank one.
  void enterProcessorScope(const Processor* processor);

  void leaveProcessorScope();

  void syncProcessorScope();

  friend class ShaderCtx;
  friend class ProcessorGuard;
};
}  // namespace tgfx
