///////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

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

/// The SPIR-V shader builder: it owns types, constants, the entry point, the output variable and
/// the emitted value ids. It does not own operator bodies; those come from OperatorBundle in a
/// later phase.
///
/// The program is single assignment, so a node is emitted where it stands and its result id never
/// expires. The only values that need more than one definition are the region values: a loop
/// counter, a loop argument, a branch merge and a loop result are OpPhi instructions, one per
/// value, whose incoming operands the builder patches in when the region closes.
class SPIRVShaderBuilder {
 public:
  explicit SPIRVShaderBuilder(ShaderStage stage);
  ~SPIRVShaderBuilder() = default;

  void SetOperatorBundle(const OperatorBundle* value) {
    operatorBundle = value;
  }

  bool Begin(std::string* error = nullptr);

  /// Emits the stage's node list in order.
  /// @param program The program the stage belongs to.
  /// @param which   The stage whose list is emitted.
  /// @param error   Receives the reason the list cannot be emitted.
  bool EmitStage(const ProgramIR& program, ShaderStage which, std::string* error);

  /// Imports a bundle function and returns its module-local id. The declaration is appended after
  /// the main function in Finish so a function is never declared inside another function.
  uint32_t ImportFunction(const OperatorDesc& desc, const OperatorArtifact& artifact,
                          std::string* error = nullptr);

  /// Emits OpFunctionCall for an imported function and returns the result id.
  uint32_t EmitFunctionCall(SLType returnType, const std::vector<uint32_t>& args,
                            uint32_t functionId, std::string* error = nullptr);

  std::vector<uint32_t> Finish(std::string* error = nullptr);

 private:
  uint32_t TypeId(SLType type, std::string* error);
  uint32_t BoolTypeId(std::string* error);
  /// Adds a variable to the entry point's interface list.
  void AddEntryPointInterface(uint32_t id);
  uint32_t BoolVectorTypeId(uint32_t components, std::string* error);
  uint32_t ConstantId(SLType type, uint32_t bits, std::string* error);
  uint32_t IntConstantId(int32_t value, std::string* error);
  uint32_t FloatConstantId(float value, std::string* error);
  uint32_t ArrayTypeId(SLType elementType, uint32_t count, uint32_t stride, std::string* error);
  uint32_t FunctionParamTypeId(const OperatorParam& param, std::string* error);
  void EnsureLinkageCapability();
  uint32_t EnsureAttributeVariable(const ProgramIR& program, ValueID value, std::string* error);
  uint32_t EnsureVarying(const ProgramIR& program, ValueID value, std::string* error);
  uint32_t EnsureSamplerVariable(const ProgramIR& program, ValueID value, std::string* error);
  uint32_t LoadSampler(const ProgramIR& program, ValueID sampler, std::string* error);
  bool EnsureUniformBlock(const ProgramIR& program, std::string* error);
  uint32_t EmitUniformValue(const ProgramIR& program, ValueID value, std::string* error);
  uint32_t PointerTypeId(SLType type, uint32_t storageClass, std::string* error);
  uint32_t PointerTypeIdFor(uint32_t pointeeType, uint32_t storageClass, std::string* error);
  /// Replicates a scalar into every component of a float vector: SPIR-V arithmetic requires both
  /// operands to be the result type, so a vector-scalar expression needs the scalar widened first.
  uint32_t SplatScalar(uint32_t scalar, SLType type, std::string* error);
  /// Min and Max have no core SPIR-V opcode: they lower to a compare plus OpSelect, the same
  /// shape the operator bodies use for their floatMin/floatMax helpers. The comparison names the
  /// direction: Min selects the smaller side, Max the larger.
  uint32_t EmitFloatMinMax(SLType resultType, IRBinaryOp comparison, uint32_t left, uint32_t right,
                           std::string* error);
  /// The integer form. SPIR-V has no core opcode for it (SMin/SMax live in GLSL.std.450), so it
  /// takes the same compare plus OpSelect shape as the float path.
  uint32_t EmitIntMinMax(IRBinaryOp comparison, uint32_t left, uint32_t right, std::string* error);

  /// The value each node of the stage being emitted defines, indexed by node.
  /// The stage's node-to-value table, borrowed from the program.
  const std::vector<ValueID>* results = nullptr;

  /// The id a value reads as: its node's result, or the interface value the stage reads.
  uint32_t ValueIdOf(const ProgramIR& program, ValueID value, std::string* error);
  /// The id a value reads as in one particular block. A node result is defined once and dominates
  /// every reader, so it is the same id everywhere; an interface read is an OpLoad emitted in the
  /// block that needed it first, so a reader in another block needs the id that block emitted.
  uint32_t IdInBlock(const ProgramIR& program, ValueID value, uint32_t label, std::string* error);
  /// Emits the node at `index` and caches the id of the value it defines.
  bool EmitNode(const ProgramIR& program, const StageIR& list, size_t index, std::string* error);
  /// Emits one pure node and returns its id.
  uint32_t EmitPureNode(const ProgramIR& program, const StageIR& list, const IRNode& node,
                        std::string* error);
  /// Emits the comparison a conditional node makes and yields its boolean result id.
  bool EmitCondition(const ProgramIR& program, const StageIR& list, const IRNode& node,
                     uint32_t* result, std::string* error);
  /// Emits OpPhi and returns its result id. `offset` receives the word index of the first
  /// incoming value, so a caller that learns an operand later can patch it in.
  template <typename Edges = std::initializer_list<std::pair<uint32_t, uint32_t>>>
  uint32_t EmitPhi(SLType type, const Edges& incoming, size_t* firstValueOffset,
                   std::string* error);
  bool EmitForBegin(const ProgramIR& program, const StageIR& list, size_t index,
                    std::string* error);
  bool EmitForEnd(const ProgramIR& program, const StageIR& list, size_t index, std::string* error);
  bool EmitIfBegin(const ProgramIR& program, const StageIR& list, size_t index, std::string* error);
  bool EmitIfEnd(const ProgramIR& program, const StageIR& list, size_t index, std::string* error);
  bool EmitBreakWhen(const ProgramIR& program, const StageIR& list, const IRNode& node,
                     std::string* error);

  ShaderStage stage = ShaderStage::Fragment;
  spirv::Writer writer = {};
  std::unordered_map<uint32_t, uint32_t> typeIds = {};
  std::unordered_map<uint64_t, uint32_t> constantIds = {};
  std::unordered_map<uint64_t, uint32_t> pointerTypeIds = {};
  /// The id every value resolves to. A single-assignment value is defined once, so an entry never
  /// expires.
  /// The result id of each node value and each region value of the program's table; 0 while
  /// undefined. An interface value has no entry here: its read is an OpLoad, and a load only
  /// reaches the readers its own block dominates, so those ids live in interfaceLoadIds.
  std::vector<uint32_t> valueIds = {};
  /// The id of an interface value's OpLoad, keyed by the value and the block that emitted it. A
  /// uniform, attribute or varying may be read from any block, so each block that reads one emits
  /// its own load.
  std::unordered_map<uint64_t, uint32_t> interfaceLoadIds = {};
  struct ImportedFunction {
    uint32_t id = 0;
    uint32_t functionType = 0;
    uint32_t returnTypeId = 0;
    std::vector<uint32_t> paramTypeIds = {};
    std::string symbol = {};
  };

  uint32_t mainId = 0;
  uint32_t labelId = 0;
  /// The label of the block instructions are currently appended to.
  uint32_t currentLabel = 0;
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
  std::unordered_map<ValueID, uint32_t> varyingVariables = {};
  std::unordered_map<ValueID, uint32_t> attributeVariables = {};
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

  /// One open loop (innermost last).
  struct LoopInfo {
    uint32_t headerLabel = 0;
    uint32_t continueLabel = 0;
    uint32_t exitLabel = 0;
    /// The block the loop was entered from: the parent of every phi operand that carries the
    /// value the loop started with.
    uint32_t entryLabel = 0;
    uint32_t stepId = 0;
    /// The counter's phi result and the word offset of its back-edge value.
    uint32_t counterId = 0;
    size_t counterBackEdge = 0;
    /// One entry per loop argument: the phi's result id, the word offset of its back-edge value
    /// and the id of the value the loop was entered with.
    struct Argument {
      uint32_t id = 0;
      size_t backEdge = 0;
    };
    std::vector<Argument> arguments = {};
    /// One entry per break: the block the break left from and the id each argument held there.
    struct Exit {
      uint32_t parentLabel = 0;
      std::vector<uint32_t> values = {};
    };
    std::vector<Exit> exits = {};
  };
  std::vector<LoopInfo> loopStack = {};

  /// One open branch (innermost last).
  struct BranchInfo {
    uint32_t mergeLabel = 0;
    /// The block the branch was entered from and the block its body ends in: the two parents of
    /// every merge phi.
    uint32_t entryLabel = 0;
    uint32_t bodyLabel = 0;
    /// The node that opened the branch: its operands carry what each merge holds outside the body.
    size_t beginIndex = 0;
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
