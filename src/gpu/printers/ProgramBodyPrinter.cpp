/////////////////////////////////////////////////////////////////////////////////////////////////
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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied.  see the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "ProgramBodyPrinter.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <unordered_map>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/IRTypeRules.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

constexpr size_t FLOAT_TEXT_SIZE = 32;
constexpr size_t BODY_RESERVE = 1024;

/// Whether the value belongs to a region: the loop counter, a loop argument, a branch merge or a
/// loop result. These are the only values that lower to a variable the body writes more than once.
bool IsRegionValue(IRNodeKind kind) {
  return kind == IRNodeKind::LoopCounter || kind == IRNodeKind::LoopArg ||
         kind == IRNodeKind::IfMerge || kind == IRNodeKind::LoopResult;
}

bool IsConstantNode(IRNodeKind kind) {
  return kind == IRNodeKind::ConstFloat || kind == IRNodeKind::ConstInt;
}

/// An operator call and a texture read are evaluated once, where they stand: a call's module
/// compiles the expression its own way, and a read's implicit derivatives depend on the control
/// flow around it.
bool IsAlwaysDeclared(IRNodeKind kind) {
  return kind == IRNodeKind::Call || kind == IRNodeKind::Sample;
}

size_t ConditionOperandCount(const IRNode& node) {
  return static_cast<IRConditionOp>(node.aux) == IRConditionOp::GreaterThanZero ? 1 : 2;
}

/// Appends the IEEE-754 value with enough digits to read back exactly.
void AppendFloat(std::string* out, float value) {
  char buffer[FLOAT_TEXT_SIZE] = {};
  std::snprintf(buffer, sizeof(buffer), "%.9g", value);
  const auto start = out->size();
  // snprintf follows LC_NUMERIC, so a locale whose decimal separator is not a dot spells a literal
  // no shader language can read. Only the digits, the sign and the exponent markers are kept.
  for (const char* character = buffer; *character != '\0'; ++character) {
    const char c = *character;
    const bool digit = c >= '0' && c <= '9';
    const bool sign = c == '-' || c == '+';
    const bool exponent = c == 'e' || c == 'E';
    out->push_back(digit || sign || exponent ? c : '.');
  }
  // A bare integer literal is an int in every text language; the suffix keeps the constant float.
  if (out->find_first_of(".eE", start) == std::string::npos) {
    out->append(".0");
  }
}

/// The one place a stage body's names come from. Interface names, the stage shell's own
/// identifiers and the names the printer mints all pass through it, so two declarations can never
/// share a spelling.
class NamePool {
 public:
  /// Keeps a name the body may not take.
  void Reserve(const std::string& name) {
    taken_.insert(name);
  }

  bool Holds(const std::string& name) const {
    return taken_.count(name) != 0;
  }

  /// Counts one value that may keep its debug name, so a name two values share is kept by neither.
  void CountHint(const std::string* hint) {
    if (hint != nullptr && !hint->empty()) {
      ++hintCounts_[*hint];
    }
  }

  /// How many values asked for this hint.
  size_t HintCount(const std::string* hint) const {
    const auto found = hintCounts_.find(*hint);
    return found == hintCounts_.end() ? 0 : found->second;
  }

  /// Marks a hint one value alone will keep. It is reserved before the first generated name is
  /// handed out, so a nameless value declared earlier cannot take it.
  void ReserveKept(const std::string& hint) {
    kept_.insert(hint);
  }

  /// The spelling of one declared value: its debug name when nothing else claims it, otherwise a
  /// generated one.
  std::string KeepOrGenerate(const std::string* hint) {
    if (hint != nullptr && !hint->empty() && hintCounts_[*hint] == 1 && !Holds(*hint)) {
      taken_.insert(*hint);
      return *hint;
    }
    std::string candidate = {};
    do {
      candidate = "v" + std::to_string(counter_++);
    } while (Holds(candidate) || kept_.count(candidate) != 0);
    taken_.insert(candidate);
    return candidate;
  }

  /// A name the printer needs for its own local: the prefix itself when free, otherwise the prefix
  /// with the first free number.
  std::string Claim(const char* prefix) {
    std::string candidate = prefix;
    size_t suffix = 1;
    while (Holds(candidate)) {
      candidate = std::string(prefix) + std::to_string(suffix++);
    }
    taken_.insert(candidate);
    return candidate;
  }

 private:
  std::set<std::string> taken_ = {};
  std::set<std::string> kept_ = {};
  std::unordered_map<std::string, size_t> hintCounts_ = {};
  size_t counter_ = 0;
};

/// Prints one stage's nodes in order.
class StagePrinter {
 public:
  StagePrinter(const ProgramIR& program, ShaderStage which, const TextDialect& dialect,
               std::string* out)
      : program_(program), which_(which), stage_(program.Stage(which)), dialect_(dialect),
        out_(out) {
  }

  bool Run() {
    Analyze();
    out_->reserve(out_->size() + BODY_RESERVE);
    for (size_t index = 0; index < stage_.nodes.size(); ++index) {
      if (!Emit(index)) {
        LOGE("ProgramBodyPrinter: the %s stage cannot be printed: %s",
             which_ == ShaderStage::Vertex ? "vertex" : "fragment", error_.c_str());
        return false;
      }
    }
    return true;
  }

 private:
  bool Fail(std::string error) {
    if (error_.empty()) {
      error_ = std::move(error);
    }
    return false;
  }

  const std::string* HintOf(ValueID value) const {
    return program_.DebugNameOf(value);
  }

  const IRNode& NodeOf(ValueID value) const {
    return stage_.nodes[program_.values[value].node];
  }

  void Analyze() {
    const auto count = program_.values.size();
    uses_.assign(count, 0);
    regionDependent_.assign(count, 0);
    declared_.assign(count, 0);
    names_.assign(count, std::string());
    resultOf_.assign(stage_.nodes.size(), INVALID_VALUE_ID);

    for (const auto& attribute : program_.interface.attributes) {
      names_[attribute.value] = attribute.name;
      pool_.Reserve(attribute.name);
    }
    for (const auto& varying : program_.interface.varyings) {
      names_[varying.value] = varying.name;
      pool_.Reserve(varying.name);
    }
    for (const auto& uniform : program_.interface.uniforms) {
      names_[uniform.value] = uniform.name;
      pool_.Reserve(uniform.name);
    }
    for (const auto& sampler : program_.interface.samplers) {
      names_[sampler.value] = sampler.name;
      pool_.Reserve(sampler.name);
    }
    pool_.Reserve(VertexUniformBlockName);
    pool_.Reserve(FragmentUniformBlockName);
    pool_.Reserve(CUSTOM_COLOR_OUTPUT_NAME);
    for (uint8_t index = 0; index < dialect_.shellLocalCount; ++index) {
      pool_.Reserve(dialect_.shellLocals[index]);
    }

    for (size_t index = 0; index < program_.values.size(); ++index) {
      const auto& value = program_.values[index];
      if (value.kind == IRValueKind::Node && value.stage == which_ &&
          value.node < resultOf_.size()) {
        resultOf_[value.node] = static_cast<ValueID>(index);
      }
    }

    // Only the operands the printer spells count as uses. A merge and a loop result name the
    // variable their region lowers to, a loop header only spells its bounds, and a break only
    // spells its test; the values behind their other operands reach the text through that
    // variable.
    for (const auto& node : stage_.nodes) {
      const auto operands = OperandsOf(stage_, node);
      size_t counted = operands.size();
      switch (node.kind) {
        case IRNodeKind::IfMerge:
        case IRNodeKind::LoopResult:
          counted = 0;
          break;
        case IRNodeKind::ForBegin:
          counted = operands.size() < 3 ? operands.size() : 3;
          break;
        case IRNodeKind::BreakWhen:
          counted = ConditionOperandCount(node);
          break;
        default:
          break;
      }
      for (size_t k = 0; k < counted; ++k) {
        // A loop end spells the yield of an argument only when the body changed it; an unchanged
        // one repeats the value the loop entered with and prints nothing.
        if (node.kind == IRNodeKind::ForEnd && ((node.aux >> k) & 1u) == 0) {
          continue;
        }
        if (operands[k] < uses_.size()) {
          ++uses_[operands[k]];
        }
      }
    }

    // A value depends on a region when it is one, or when one of its operands does.
    for (size_t index = stage_.nodes.size(); index-- > 0;) {
      const auto& node = stage_.nodes[index];
      const auto result = resultOf_[index];
      if (result == INVALID_VALUE_ID) {
        continue;
      }
      uint8_t flag = IsRegionValue(node.kind) ? 1 : 0;
      for (const auto operand : OperandsOf(stage_, node)) {
        if (operand < regionDependent_.size()) {
          flag |= regionDependent_[operand];
        }
      }
      regionDependent_[result] = flag;
    }

    std::set<uint32_t> countedTemps = {};
    std::vector<const std::string*> hints = {};
    for (size_t index = 0; index < stage_.nodes.size(); ++index) {
      const auto& node = stage_.nodes[index];
      const auto result = resultOf_[index];
      if (result == INVALID_VALUE_ID) {
        continue;
      }
      if (node.kind == IRNodeKind::ReadDestinationColor) {
        // Every read of the framebuffer color spells the name the shell binds.
        names_[result] = CUSTOM_COLOR_OUTPUT_NAME;
        continue;
      }
      if (IsRegionValue(node.kind)) {
        if (countedTemps.insert(node.temp).second) {
          pool_.CountHint(HintOf(result));
          hints.push_back(HintOf(result));
        }
        continue;
      }
      if (IsConstantNode(node.kind)) {
        continue;
      }
      // A value that one statement reads once prints in place, unless it reads a region value: the
      // text variable behind that value may be written again before the use.
      const auto declare = IsAlwaysDeclared(node.kind) || uses_[result] >= 2 ||
                           (uses_[result] == 1 && regionDependent_[result] != 0);
      declared_[result] = declare ? 1 : 0;
      if (declare) {
        pool_.CountHint(HintOf(result));
        hints.push_back(HintOf(result));
      }
    }
    // Every name exactly one declared value asks for is reserved before the walk begins, so a
    // generated name never takes it.
    for (const auto* hint : hints) {
      if (hint != nullptr && !hint->empty() && pool_.HintCount(hint) == 1) {
        pool_.ReserveKept(*hint);
      }
    }
  }

  // ── Spelling one value ──────────────────────────────────────────────────────────────────────

  bool AppendValue(ValueID value, std::string* out) {
    if (value == INVALID_VALUE_ID || value >= program_.values.size()) {
      return Fail("a value has an invalid id");
    }
    if (!names_[value].empty()) {
      out->append(names_[value]);
      return true;
    }
    const auto& info = program_.values[value];
    if (info.kind != IRValueKind::Node || info.node >= stage_.nodes.size()) {
      return Fail("an interface value has no name");
    }
    return AppendExpression(info.node, out);
  }

  bool AppendExpression(size_t index, std::string* out) {
    const auto& node = stage_.nodes[index];
    const auto operands = OperandsOf(stage_, node);
    switch (node.kind) {
      case IRNodeKind::ConstFloat: {
        float number = 0.0f;
        std::memcpy(&number, &node.aux, sizeof(number));
        if (!std::isfinite(number)) {
          return Fail("a non-finite float cannot be emitted as text");
        }
        AppendFloat(out, number);
        return true;
      }
      case IRNodeKind::ConstInt:
        out->append(std::to_string(static_cast<int32_t>(node.aux)));
        return true;
      case IRNodeKind::Swizzle:
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(".");
        out->append(SwizzleText(UnpackSwizzleMask(node.aux)));
        return true;
      case IRNodeKind::Construct: {
        const char* typeName = ValueTypeName(dialect_.language, node.type);
        if (typeName == nullptr) {
          return Fail("a constructor has no type name in the target language");
        }
        bool sameArgument = true;
        for (const auto operand : operands) {
          sameArgument = sameArgument && operand == operands[0];
        }
        // The one-operand spelling is a scalar broadcast (vec4(x)); repeating a vector operand is
        // component concatenation (vec4(a, a), a: vec2), which that spelling cannot express. MSL
        // accepts float4(float2) by zero-filling, so the wrong spelling would not even fail to
        // compile there.
        const auto dimension = SLTypeInfoOf(node.type).dimension;
        const bool scalarBroadcast = sameArgument && operands[0] < program_.values.size() &&
                                     TypeWidth(program_.values[operands[0]].type) == 1 &&
                                     dimension == 0;
        out->append(typeName);
        out->append("(");
        if (scalarBroadcast && dialect_.language != ShaderLibraryLanguage::HLSL) {
          if (!AppendValue(operands[0], out)) {
            return false;
          }
        } else {
          for (size_t k = 0; k < operands.size(); ++k) {
            if (k != 0) {
              out->append(", ");
            }
            if (!AppendValue(operands[k], out)) {
              return false;
            }
          }
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Binary: {
        const auto op = static_cast<IRBinaryOp>(node.aux);
        if (op == IRBinaryOp::Min || op == IRBinaryOp::Max) {
          out->append(op == IRBinaryOp::Min ? "min(" : "max(");
          if (!AppendValue(operands[0], out) || !AppendComma(out) ||
              !AppendValue(operands[1], out)) {
            return false;
          }
          out->append(")");
          return true;
        }
        const auto leftType = program_.values[operands[0]].type;
        const auto rightType = program_.values[operands[1]].type;
        const bool matrixProduct = op == IRBinaryOp::Mul &&
                                   dialect_.language == ShaderLibraryLanguage::HLSL &&
                                   (IsMatrixType(leftType) || IsMatrixType(rightType)) &&
                                   TypeWidth(leftType) > 1 && TypeWidth(rightType) > 1;
        if (matrixProduct) {
          // HLSL has no matrix-vector operator: `mat * vec` is a type error and the product is
          // spelled mul(). The operand order matches the SPIRV-Cross spelling (row-major matrix,
          // vector first): the two forms are mathematically equal but compile to different FMA
          // groupings, so only the same order reproduces the reference route's pixels.
          out->append("mul(");
          if (!AppendValue(operands[1], out) || !AppendComma(out) ||
              !AppendValue(operands[0], out)) {
            return false;
          }
          out->append(")");
          return true;
        }
        const char* symbol = nullptr;
        switch (op) {
          case IRBinaryOp::Add:
            symbol = "+";
            break;
          case IRBinaryOp::Sub:
            symbol = "-";
            break;
          case IRBinaryOp::Mul:
            symbol = "*";
            break;
          case IRBinaryOp::Div:
            symbol = "/";
            break;
          case IRBinaryOp::Min:
          case IRBinaryOp::Max:
            break;
        }
        if (symbol == nullptr) {
          return Fail("the binary operator has no infix spelling");
        }
        out->append("(");
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(" ");
        out->append(symbol);
        out->append(" ");
        if (!AppendValue(operands[1], out)) {
          return false;
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Convert: {
        const char* typeName = ValueTypeName(dialect_.language, node.type);
        if (typeName == nullptr) {
          return Fail("a conversion has no type name in the target language");
        }
        out->append(typeName);
        out->append("(");
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Call: {
        const auto* desc = FindOperator(static_cast<OperatorID>(node.aux));
        if (desc == nullptr || desc->glslSymbol == nullptr) {
          return Fail("the operator has no text symbol");
        }
        out->append(CallSymbolName(dialect_.language, desc->glslSymbol));
        out->append("(");
        for (size_t k = 0; k < operands.size(); ++k) {
          const auto operand = operands[k];
          if (k != 0) {
            out->append(", ");
          }
          // The sampler pair follows the argument's kind; its printed text is never matched.
          if (program_.values[operand].kind == IRValueKind::Sampler) {
            if (names_[operand].empty()) {
              return Fail("a sampler argument has no name");
            }
            out->append(dialect_.samplerArguments(names_[operand]));
            continue;
          }
          if (!AppendValue(operand, out)) {
            return false;
          }
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Sample: {
        if (!dialect_.supportsRectOrExternalSampler &&
            static_cast<SLType>(node.aux) != SLType::Texture2DSampler) {
          return Fail("this language has no rectangle or external sampler read");
        }
        if (names_[operands[0]].empty()) {
          return Fail("a texture read has no sampler name");
        }
        std::string coordinate = {};
        if (!AppendValue(operands[1], &coordinate)) {
          return false;
        }
        dialect_.appendSample(out, names_[operands[0]], coordinate);
        return true;
      }
      case IRNodeKind::Builtin:
        out->append(ValueBuiltinName(dialect_.language, static_cast<IRBuiltin>(node.aux)));
        return true;
      case IRNodeKind::Index:
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append("[");
        if (!AppendValue(operands[1], out)) {
          return false;
        }
        out->append("]");
        return true;
      case IRNodeKind::ReadDestinationColor:
        out->append(CUSTOM_COLOR_OUTPUT_NAME);
        return true;
      default:
        return Fail("a node cannot print in place");
    }
  }

  static bool AppendComma(std::string* out) {
    out->append(", ");
    return true;
  }

  static bool IsMatrixType(SLType type) {
    return type == SLType::Float2x2 || type == SLType::Float3x3 || type == SLType::Float4x4;
  }

  bool AppendCondition(const IRNode& node, std::string* out) {
    const auto operands = OperandsOf(stage_, node);
    if (!AppendValue(operands[0], out)) {
      return false;
    }
    // The caller opens the if with its own parentheses, so the operands need no extra pair.
    switch (static_cast<IRConditionOp>(node.aux)) {
      case IRConditionOp::GreaterThanZero:
        out->append(" > 0.0");
        return true;
      case IRConditionOp::Equal:
        out->append(" == ");
        break;
      case IRConditionOp::NotEqual:
        out->append(" != ");
        break;
      case IRConditionOp::LessEqual:
        out->append(" <= ");
        break;
    }
    return AppendValue(operands[1], out);
  }

  // ── Declarations ────────────────────────────────────────────────────────────────────────────

  /// Writes the head of a declaration whose initializer the caller appends.
  bool AppendDeclarationHead(const char* name, ValueID value) {
    const auto& info = program_.values[value];
    if (ValueTypeName(dialect_.language, info.type) == nullptr) {
      return Fail("a local has a type the body cannot declare");
    }
    dialect_.appendLocalDeclaration(out_, dialect_.indent, name, info.type, info.precision, "");
    return true;
  }

  /// Declares `name` and initializes it with the value.
  bool DeclareValue(ValueID value, const std::string& name) {
    if (!AppendDeclarationHead(name.c_str(), value)) {
      return false;
    }
    if (!AppendValue(value, out_)) {
      return false;
    }
    out_->append(";\n");
    return true;
  }

  /// Declares the node at `index` under `name`, spelling its expression once.
  bool DeclareNode(size_t index, const std::string& name) {
    const auto result = resultOf_[index];
    if (!AppendDeclarationHead(name.c_str(), result)) {
      return false;
    }
    if (!AppendExpression(index, out_)) {
      return false;
    }
    out_->append(";\n");
    return true;
  }

  /// Pins a value in a local of the printer's own naming, so a statement can spell it more than
  /// once without evaluating it twice.
  bool Pin(ValueID source, const char* prefix, std::string* name) {
    *name = pool_.Claim(prefix);
    return DeclareValue(source, *name);
  }

  const std::string& TempName(uint32_t temp, ValueID hintValue) {
    const auto found = tempNames_.find(temp);
    if (found != tempNames_.end()) {
      return found->second;
    }
    return tempNames_.emplace(temp, pool_.KeepOrGenerate(HintOf(hintValue))).first->second;
  }

  /// The merge nodes that follow the branch `begin` opens.
  std::vector<size_t> MergesOf(size_t begin) const {
    size_t depth = 1;
    size_t end = begin;
    for (size_t index = begin + 1; index < stage_.nodes.size(); ++index) {
      const auto kind = stage_.nodes[index].kind;
      if (kind == IRNodeKind::IfBegin || kind == IRNodeKind::ForBegin) {
        ++depth;
      } else if (kind == IRNodeKind::IfEnd || kind == IRNodeKind::ForEnd) {
        if (--depth == 0) {
          end = index;
          break;
        }
      }
    }
    std::vector<size_t> merges = {};
    for (size_t index = end + 1; index < stage_.nodes.size(); ++index) {
      if (stage_.nodes[index].kind != IRNodeKind::IfMerge) {
        break;
      }
      merges.push_back(index);
    }
    return merges;
  }

  /// Writes one assignment to a region value. A group of two or more reads its sources into fresh
  /// locals first, so a source that names another variable of the group still sees the value the
  /// group started with.
  bool AssignGroup(const std::vector<std::pair<std::string, ValueID>>& group) {
    if (group.size() > 1) {
      std::vector<std::string> sources = {};
      sources.reserve(group.size());
      for (const auto& [name, value] : group) {
        auto source = pool_.KeepOrGenerate(nullptr);
        if (!DeclareValue(value, source)) {
          return false;
        }
        sources.push_back(std::move(source));
      }
      for (size_t index = 0; index < group.size(); ++index) {
        out_->append(dialect_.indent);
        out_->append(group[index].first);
        out_->append(" = ");
        out_->append(sources[index]);
        out_->append(";\n");
      }
      return true;
    }
    for (const auto& [name, value] : group) {
      out_->append(dialect_.indent);
      out_->append(name);
      out_->append(" = ");
      if (!AppendValue(value, out_)) {
        return false;
      }
      out_->append(";\n");
    }
    return true;
  }

  // ── One node ────────────────────────────────────────────────────────────────────────────────

  bool Emit(size_t index) {
    const auto& node = stage_.nodes[index];
    const auto operands = OperandsOf(stage_, node);
    switch (node.kind) {
      case IRNodeKind::IfBegin: {
        const auto testCount = ConditionOperandCount(node);
        const auto merges = MergesOf(index);
        for (size_t k = 0; k < merges.size(); ++k) {
          const auto mergeValue = resultOf_[merges[k]];
          const auto& name = TempName(stage_.nodes[merges[k]].temp, mergeValue);
          names_[mergeValue] = name;
          if (!DeclareValue(operands[testCount + k], name)) {
            return false;
          }
        }
        out_->append(dialect_.indent);
        out_->append("if (");
        if (!AppendCondition(node, out_)) {
          return false;
        }
        out_->append(") {\n");
        return true;
      }
      case IRNodeKind::IfEnd: {
        std::vector<std::pair<std::string, ValueID>> group = {};
        for (size_t k = 0; k < operands.size(); ++k) {
          const auto mergeIndex = index + 1 + k;
          if (mergeIndex >= stage_.nodes.size() ||
              stage_.nodes[mergeIndex].kind != IRNodeKind::IfMerge) {
            return Fail("a branch end has fewer merges than it leaves values");
          }
          group.emplace_back(names_[resultOf_[mergeIndex]], operands[k]);
        }
        if (!AssignGroup(group)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      case IRNodeKind::ForBegin: {
        if (operands.size() < 3) {
          return Fail("a loop header has no bounds");
        }
        // The counter is the first node the header creates.
        size_t counterIndex = index + 1;
        while (counterIndex < stage_.nodes.size() &&
               stage_.nodes[counterIndex].kind != IRNodeKind::LoopCounter) {
          ++counterIndex;
        }
        if (counterIndex >= stage_.nodes.size()) {
          return Fail("a loop header declares no counter");
        }
        const auto counterValue = resultOf_[counterIndex];
        const auto counter = pool_.KeepOrGenerate(HintOf(counterValue));
        names_[counterValue] = counter;
        for (size_t k = 3; k < operands.size(); ++k) {
          const auto argValue = operands[k];
          const auto& argNode = NodeOf(argValue);
          if (argNode.kind != IRNodeKind::LoopArg) {
            return Fail("a loop header carries a value that is not a loop argument");
          }
          const auto& name = TempName(argNode.temp, argValue);
          names_[argValue] = name;
          if (!DeclareValue(OperandsOf(stage_, argNode)[0], name)) {
            return false;
          }
        }
        std::string step = {};
        if (!AppendValue(operands[2], &step)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("for (");
        out_->append(dialect_.loopCounterPrefix);
        out_->append(counter);
        out_->append(" = ");
        if (!AppendValue(operands[0], out_)) {
          return false;
        }
        out_->append("; ");
        out_->append(counter);
        out_->append(" <= ");
        if (!AppendValue(operands[1], out_)) {
          return false;
        }
        out_->append("; ");
        // A step of one keeps the shorthand; any other step has to be spelled out or the loop would
        // silently run one iteration per increment.
        if (step != "1" || !dialect_.incrementShorthand) {
          out_->append(counter);
          out_->append(" += ");
          out_->append(step);
        } else {
          out_->append("++");
          out_->append(counter);
        }
        out_->append(") {\n");
        openLoops_.push_back(index);
        return true;
      }
      case IRNodeKind::ForEnd: {
        if (openLoops_.empty()) {
          return Fail("a loop end has no matching begin");
        }
        const auto begin = openLoops_.back();
        openLoops_.pop_back();
        const auto header = OperandsOf(stage_, stage_.nodes[begin]);
        if (header.size() - 3 != operands.size()) {
          return Fail("a loop end yields a different number of values than the loop carries");
        }
        std::vector<std::pair<std::string, ValueID>> group = {};
        for (size_t k = 0; k < operands.size(); ++k) {
          const auto argValue = header[3 + k];
          const auto& argNode = NodeOf(argValue);
          const auto& name = TempName(argNode.temp, argValue);
          // The loop result of a changed argument reads the same variable after the loop.
          for (size_t result = index + 1; result < stage_.nodes.size(); ++result) {
            if (stage_.nodes[result].kind != IRNodeKind::LoopResult) {
              break;
            }
            if (stage_.nodes[result].aux == k) {
              names_[resultOf_[result]] = name;
            }
          }
          if ((node.aux >> k) & 1u) {
            group.emplace_back(name, operands[k]);
          }
        }
        if (!AssignGroup(group)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      case IRNodeKind::StoreColorOutput:
        out_->append(dialect_.indent);
        out_->append(CUSTOM_COLOR_OUTPUT_NAME);
        out_->append(" = ");
        if (!AppendValue(operands[0], out_)) {
          return false;
        }
        out_->append(";\n");
        return true;
      case IRNodeKind::StorePosition: {
        if (dialect_.positionTarget == nullptr) {
          // The language keeps the position under its builtin name.
          out_->append(dialect_.indent);
          out_->append("gl_Position = ");
          if (!AppendValue(operands[0], out_)) {
            return false;
          }
          out_->append(";\n");
          return true;
        }
        if (!dialect_.flipPositionY) {
          out_->append(dialect_.indent);
          out_->append(dialect_.positionTarget);
          out_->append(" = ");
          if (!AppendValue(operands[0], out_)) {
            return false;
          }
          out_->append(";\n");
          return true;
        }
        // The store reads the source four times, so it is pinned in a local first.
        std::string source = {};
        if (!Pin(operands[0], "positionSource", &source)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append(dialect_.positionTarget);
        out_->append(" = ");
        out_->append(ValueTypeName(dialect_.language, SLType::Float4));
        out_->append("((");
        out_->append(source);
        out_->append(").x, -(");
        out_->append(source);
        out_->append(").y, (");
        out_->append(source);
        out_->append(").z, (");
        out_->append(source);
        out_->append(").w);\n");
        return true;
      }
      case IRNodeKind::StoreVarying:
        out_->append(dialect_.indent);
        out_->append(names_[operands[0]]);
        out_->append(" = ");
        if (!AppendValue(operands[1], out_)) {
          return false;
        }
        out_->append(";\n");
        return true;
      case IRNodeKind::Discard: {
        // The zero-coverage early-out: a fully transparent premultiplied source writes nothing, so
        // the pixel keeps the destination. The test reads three components, so the source is pinned
        // in a local here.
        std::string source = {};
        if (!Pin(operands[0], "discardSource", &source)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("if (");
        out_->append(source);
        out_->append(".r <= 0.0 && ");
        out_->append(source);
        out_->append(".g <= 0.0 && ");
        out_->append(source);
        out_->append(".b <= 0.0) {\n");
        out_->append(dialect_.indent);
        out_->append(dialect_.indent);
        out_->append(dialect_.discardStatement);
        out_->append("\n");
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      case IRNodeKind::DiscardWhen:
      case IRNodeKind::BreakWhen: {
        out_->append(dialect_.indent);
        out_->append("if (");
        if (!AppendCondition(node, out_)) {
          return false;
        }
        out_->append(") {\n");
        out_->append(dialect_.indent);
        out_->append(dialect_.indent);
        out_->append(node.kind == IRNodeKind::DiscardWhen ? dialect_.discardStatement
                                                          : dialect_.breakStatement);
        out_->append("\n");
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      default:
        break;
    }
    // Every other kind produces a value: a region value is named by the node that opens its region,
    // and a pure value is declared here when it may not print in place.
    const auto result = resultOf_[index];
    if (result == INVALID_VALUE_ID || IsRegionValue(node.kind) ||
        node.kind == IRNodeKind::ReadDestinationColor || declared_[result] == 0) {
      return true;
    }
    names_[result] = pool_.KeepOrGenerate(HintOf(result));
    return DeclareNode(index, names_[result]);
  }

  const ProgramIR& program_;
  ShaderStage which_ = ShaderStage::Fragment;
  const StageIR& stage_;
  const TextDialect& dialect_;
  std::string* out_ = nullptr;
  std::vector<uint32_t> uses_ = {};
  std::vector<uint8_t> regionDependent_ = {};
  std::vector<uint8_t> declared_ = {};
  std::vector<std::string> names_ = {};
  std::vector<ValueID> resultOf_ = {};
  std::unordered_map<uint32_t, std::string> tempNames_ = {};
  std::vector<size_t> openLoops_ = {};
  NamePool pool_ = {};
  std::string error_ = {};
};

}  // namespace

bool ProgramBodyPrinter::Print(const ProgramIR& program, const TextDialect& dialect,
                               std::string* vertexBody, std::string* fragmentBody) {
  return StagePrinter(program, ShaderStage::Vertex, dialect, vertexBody).Run() &&
         StagePrinter(program, ShaderStage::Fragment, dialect, fragmentBody).Run();
}

}  // namespace tgfx
