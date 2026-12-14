/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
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

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "gpu/ir/ProgramIR.h"
#include "gpu/operators/OperatorBundle.h"
#include "gpu/spirv/SPIRVLinker.h"
#include "gpu/spirv/SPIRVWriter.h"

namespace tgfx {

struct SPIRVPayloadEmitter;

/// The SPIR-V counterpart of FragmentShaderBuilder. It owns types, constants, the entry point,
/// the output variable and the emitted value ids. It does not own operator bodies; those come
/// from OperatorBundle in a later phase.
class SPIRVShaderBuilder {
 public:
  explicit SPIRVShaderBuilder(ShaderStage stage);
  ~SPIRVShaderBuilder() = default;

  void SetOperatorBundle(const OperatorBundle* value) {
    operatorBundle = value;
  }

  bool Begin(std::string* error = nullptr);

  /// Emits a runtime for loop at the current position: opens the header block (merge + guard
  /// + conditional), the body block starts here; the body's statements append as usual.
  bool BeginForLoop(const ProgramIR& program, const IRStatement& statement, std::string* error);

  /// Emits the back edge, the exit block, and continues the linear flow.
  bool EndForLoop(std::string* error);

  /// Emits a conditional branch at the current position: the selection merge, the conditional
  /// branch on the test, and the body block starts here; the body's statements append as usual.
  bool BeginIf(const ProgramIR& program, const IRStatement& statement, std::string* error);

  /// Emits the branch to the merge block, opens that block, and continues the linear flow there.
  bool EndIf(std::string* error);

  /// Declares function-local variables for the values this stage assigns in the IR. Must be called
  /// after Begin and before any other value is emitted so the variables stay in the entry block.
  bool DeclareLocals(const ProgramIR& program, std::string* error = nullptr);

  bool Assign(const ProgramIR& program, const LValue& dst, ValueID value,
              std::string* error = nullptr);

  bool StoreVarying(const ProgramIR& program, const LValue& dst, ValueID value,
                    std::string* error = nullptr);

  /// Emits the defining expression of value and returns its SPIR-V result id.
  bool EmitValue(const ProgramIR& program, ValueID value, uint32_t* resultId,
                 std::string* error = nullptr);

  bool StoreOutput(const ProgramIR& program, ValueID value, std::string* error = nullptr);

  bool StoreOutput(const ProgramIR& program, ValueID dst, ValueID value,
                   std::string* error = nullptr);

  /// Emits the text route's zero-coverage early-out: a premultiplied source whose rgb is all at
  /// or below zero kills the pixel. The condition value is the vec4 coverage, so the three
  /// channels are compared one by one and anded before the conditional OpKill.
  bool EmitDiscard(const ProgramIR& program, ValueID condition, std::string* error = nullptr);

  /// Emits the statement's test followed by the conditional OpKill the Loop-Blinn stencil pass
  /// needs.
  bool EmitDiscardWhen(const ProgramIR& program, const IRStatement& statement,
                       std::string* error = nullptr);

  /// Emits the statement's test followed by the branch to the innermost open loop's merge block.
  bool EmitBreakWhen(const ProgramIR& program, const IRStatement& statement,
                     std::string* error = nullptr);

  /// Imports a bundle function and returns its module-local id. The declaration is appended after
  /// the main function in Finish so a function is never declared inside another function.
  uint32_t ImportFunction(const OperatorDesc& desc, const OperatorArtifact& artifact,
                          std::string* error = nullptr);

  /// Emits OpFunctionCall for an imported function and records the result value.
  uint32_t EmitFunctionCall(ValueID result, SLType returnType, const std::vector<uint32_t>& args,
                            uint32_t functionId, std::string* error = nullptr);

  std::vector<uint32_t> Finish(std::string* error = nullptr);

 private:
  friend struct SPIRVPayloadEmitter;

  uint32_t TypeId(SLType type, std::string* error);
  uint32_t BoolTypeId(std::string* error);

  /// Emits the comparison the statement's test makes and yields its boolean result id. The operands
  /// resolve before the comparison, so they dominate whatever the comparison decides.
  bool EmitTest(const ProgramIR& program, const IRStatement& statement, uint32_t* result,
                std::string* error);
  uint32_t BoolVectorTypeId(uint32_t components, std::string* error);
  uint32_t ConstantId(const IRExpr& expr, std::string* error);
  uint32_t IntConstantId(int32_t value, std::string* error);
  uint32_t FloatConstantId(float value, std::string* error);
  uint32_t ArrayTypeId(SLType elementType, uint32_t count, uint32_t stride, bool decorateStride,
                       std::string* error);
  uint32_t FunctionParamTypeId(const OperatorParam& param, std::string* error);
  void EnsureLinkageCapability();
  uint32_t EnsureAttribute(const ProgramIR& program, const IRValue& value, std::string* error);
  uint32_t EnsureVarying(const ProgramIR& program, const IRValue& value, std::string* error);
  uint32_t EmitValueAsValue(const ProgramIR& program, ValueID value, std::string* error);
  /// Emits a call argument: a local's storage loads into a register first, the form a linked
  /// operator call takes.
  bool LoadCallArgument(const ProgramIR& program, ValueID value, uint32_t* id, std::string* error);
  void AddEntryPointInterface(uint32_t id);
  uint32_t LoadSampler(const ProgramIR& program, ValueID sampler, std::string* error);
  /// Declares the sampler's descriptor variable (UniformConstant storage) and returns its id —
  /// the form a linked operator call passes as its sampler parameter. LoadSampler loads this.
  uint32_t EnsureSamplerVariable(const ProgramIR& program, const IRValue& value,
                                 std::string* error);
  bool EnsureUniformBlock(const ProgramIR& program, std::string* error);
  uint32_t EmitUniformValue(const ProgramIR& program, const IRValue& value, std::string* error);
  /// Caches the SPIR-V id a value first resolved to. A value whose definition lands in the
  /// function body at its first reader's position (a load, an expression, a call result) cannot
  /// outlive the loop it was minted inside, so the innermost open loop records it: EndForLoop
  /// drops those entries and a later read re-emits, the same per-block lifetime the text route's
  /// declarations carry. Interface variables, constants and sampler descriptors live in the
  /// declaration section and never expire.
  void CacheValueId(const ProgramIR& program, ValueID value, uint32_t id);
  uint32_t EmitExpr(const ProgramIR& program, const IRExpr& expr, ValueID resultId,
                    std::string* error);
  /// A component assignment ("color.rgb = value") is a read-modify-write: load the value, insert
  /// each component, store it back. SPIR-V has no assignable swizzle.
  bool AssignSwizzled(const ProgramIR& program, const LValue& dst, ValueID value,
                      std::string* error);
  /// Min and Max have no core SPIR-V opcode: they lower to a compare plus OpSelect, the same
  /// shape the operator bodies use for their floatMin/floatMax helpers. The comparison names the
  /// direction: Min selects the smaller side, Max the larger.
  uint32_t EmitFloatMinMax(SLType resultType, IRBinaryOp comparison, uint32_t left, uint32_t right,
                           std::string* error);
  /// The integer form. SPIR-V has no core opcode for it (SMin/SMax live in GLSL.std.450), so it
  /// takes the same compare plus OpSelect shape as the float path.
  uint32_t EmitIntMinMax(IRBinaryOp comparison, uint32_t left, uint32_t right, std::string* error);
  /// Replicates a scalar into every component of a float vector: SPIR-V arithmetic requires both
  /// operands to be the result type, so a vector-scalar expression needs the scalar widened first.
  uint32_t SplatScalar(uint32_t scalar, SLType type, std::string* error);
  uint32_t PointerTypeId(SLType type, uint32_t storageClass, std::string* error);
  uint32_t PointerTypeIdFor(uint32_t pointeeType, uint32_t storageClass, std::string* error);

  ShaderStage stage = ShaderStage::Fragment;
  spirv::Writer writer = {};
  std::unordered_map<uint32_t, uint32_t> typeIds = {};
  std::unordered_map<uint64_t, uint32_t> constantIds = {};
  std::unordered_map<uint64_t, uint32_t> pointerTypeIds = {};
  std::unordered_map<uint32_t, uint32_t> valueIds = {};
  struct ImportedFunction {
    uint32_t id = 0;
    uint32_t functionType = 0;
    uint32_t returnTypeId = 0;
    std::vector<uint32_t> paramTypeIds = {};
    std::string symbol = {};
  };

  uint32_t mainId = 0;
  uint32_t labelId = 0;
  uint32_t outputPointerId = 0;
  uint32_t outputId = 0;
  uint32_t fragCoordId = 0;
  uint32_t boolTypeId = 0;
  std::unordered_map<uint32_t, uint32_t> boolVectorTypeIds = {};
  uint32_t imageTypeId = 0;
  uint32_t sampledImageTypeId = 0;
  uint32_t uniformBlockTypeId = 0;
  uint32_t uniformBlockPointerId = 0;
  uint32_t uniformBlockVariableId = 0;
  bool uniformBlockDeclared = false;
  bool linkageCapabilityAdded = false;
  std::unordered_map<ValueID, uint32_t> samplerVariables = {};
  /// The SPIR-V ids passed as linked-call arguments that are already pointers (the sampler
  /// descriptor variables): EmitFunctionCall forwards them instead of staging them into a
  /// Function-storage local.
  std::unordered_set<uint32_t> samplerPointerArgs = {};
  std::unordered_map<uint32_t, uint32_t> varyingVariables = {};
  std::unordered_map<ValueID, uint32_t> uniformMemberIndices = {};
  std::unordered_map<ValueID, uint32_t> uniformArrayTypeIds = {};
  std::vector<ImportedFunction> importedFunctions = {};
  /// The Function-storage locals that stage linked-call arguments, collected as the calls emit
  /// and appended to the entry block once at Finish: inserting each one per call shifted the
  /// whole function body once per parameter.
  std::vector<std::vector<uint32_t>> entryVariables = {};
  /// The operator modules the frame imports, borrowed from the bundle: the linker reads them where
  /// they are, so a program build never copies a module.
  std::vector<SPIRVModuleView> importedModules = {};
  const OperatorBundle* operatorBundle = nullptr;
  bool begun = false;

  /// The open loops (innermost last): the header block to branch back to, the exit block to
  /// continue from, and the counter's function variable.
  struct LoopInfo {
    uint32_t headerLabel = 0;
    uint32_t continueLabel = 0;
    uint32_t exitLabel = 0;
    uint32_t counterVariable = 0;
    /// The already-emitted increment; it resolves once before the loop opens, so the header's
    /// operands all dominate every use inside the loop and after it.
    uint32_t stepId = 0;
    /// The values whose definitions landed inside this loop's blocks, innermost readers first;
    /// EndForLoop drops them from the cache so no later use reaches into the loop.
    std::vector<ValueID> emittedValues = {};
  };
  std::vector<LoopInfo> loopStack = {};

  /// The open branches (innermost last): the merge block every body path continues into. A
  /// branch owns no counter, so the merge label is all it carries.
  struct BranchInfo {
    uint32_t mergeLabel = 0;
    /// The values whose definitions landed inside the branch's block; EndIf drops them from the
    /// cache so no later use reaches into the branch, which a skipped branch never defines.
    std::vector<ValueID> emittedValues = {};
  };
  std::vector<BranchInfo> branchStack = {};
  bool finished = false;
};

class SPIRVFragmentShaderBuilder : public SPIRVShaderBuilder {
 public:
  SPIRVFragmentShaderBuilder();
};

class SPIRVVertexShaderBuilder : public SPIRVShaderBuilder {
 public:
  SPIRVVertexShaderBuilder();
};

}  // namespace tgfx
