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
#include "gpu/ShaderDump.h"
#include "gpu/emit/ShaderResources.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/TextDialect.h"
#include "gpu/processors/GeometryProcessor.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {

/// Pipelines bind uniform blocks in stage order and samplers in declaration order.
BindingLayout MakeBindingLayout(const InterfaceIR& interface);

class ProgramBuilder {
 public:
  /**
   * Generates a shader program.
   */
  static std::shared_ptr<Program> CreateProgram(Context* context, ProgramInfo* programInfo);

  /// One builder per program: every field below accumulates across the processor emissions, so a
  /// copy would fork state that nothing resets. CreateProgram builds it on the stack and drops it.
  ProgramBuilder(const ProgramBuilder&) = delete;
  ProgramBuilder& operator=(const ProgramBuilder&) = delete;

  ~ProgramBuilder() = default;

 private:
  /// Whether the stage declares a uniform block (one per stage; more than one is rejected).
  bool hasUniformBlock(ShaderStage stage) const;

  SamplerHandle makeSampler(std::shared_ptr<Texture> texture, const std::string& name);

  Context* context = nullptr;
  ProgramInfo* programInfo = nullptr;
#if TGFX_SHADER_DUMP
  std::unique_ptr<DumpIdentity> dumpIdentity = ShaderDump::MakeIdentity(programInfo);
  DumpIdentity* getDumpIdentity() {
    return dumpIdentity.get();
  }
#else
  static constexpr DumpIdentity* getDumpIdentity() {
    return nullptr;
  }
#endif

  ProgramBuilder(Context* context, ProgramInfo* programInfo);

  /// The whole text route after the processors emitted: assembles both stage bodies, prints the
  /// stage shells through `printShell`, dumps and compiles the texts and builds the pipeline and
  /// the uniform data. The dialect carries every fact the route needs beyond the IR; the shell
  /// carries the language's entry point. Returns null when any step fails.
  std::shared_ptr<Program> buildTextProgram(const TextDialect& dialect,
                                            StageShellPrinter printShell);

  /// Builds the pipeline and both uniform blocks from the same validated interface.
  std::shared_ptr<Program> createProgramFromModules(std::shared_ptr<ShaderModule> vertexModule,
                                                    std::shared_ptr<ShaderModule> fragmentModule,
                                                    AttributeBinding binding) const;

  struct FragmentInputs {
    ValueID color = INVALID_VALUE_ID;
    ValueID coverage = INVALID_VALUE_ID;
  };

  bool emitAndInstallProcessors();

  bool checkResourceLimits() const;

 private:
  /// Implemented by the selected backend after the shared processor walk.
  std::shared_ptr<Program> finalizeProgram();

  std::vector<CoordValue> transformedCoordVars = {};
  ProgramIRBuilder programIR = {};
  ShaderResources resources = {};

  FragmentInputs emitAndInstallGeoProc();

  FragmentInputs emitAndInstallFragProcessors(FragmentInputs geometry);

  ValueID emitAndInstallFragProc(const FragmentProcessor* processor, size_t* coordIndex,
                                 ValueID inputValue);

  void emitAndInstallXferProc(FragmentInputs inputs);

  ValueID resolveXferInput(ValueID value);

  uint32_t processorOwner(const Processor* processor) const;
};
}  // namespace tgfx
