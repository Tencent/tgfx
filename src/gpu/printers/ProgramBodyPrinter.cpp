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
#include <deque>
#include <limits>
#include <string_view>
#include <unordered_set>
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/IRTypeRules.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

constexpr size_t FLOAT_TEXT_SIZE = 32;
constexpr size_t BODY_RESERVE = 1024;

/// Appends the IEEE-754 value with enough digits to read back exactly.
void AppendFloat(std::string* out, float value) {
  // Nine digits round FLT_MAX above the WGSL f32 limit. This decimal rounds back to FLT_MAX.
  if (std::abs(value) == std::numeric_limits<float>::max()) {
    out->append(value < 0 ? "-3.40282346e+38" : "3.40282346e+38");
    return;
  }
  char buffer[FLOAT_TEXT_SIZE] = {};
  std::snprintf(buffer, sizeof(buffer), "%.9g", value);
  const auto start = out->size();
  // A single decimal separator may occupy multiple bytes.
  bool inSeparator = false;
  for (const char* character = buffer; *character != '\0'; ++character) {
    const char c = *character;
    const bool digit = c >= '0' && c <= '9';
    const bool sign = c == '-' || c == '+';
    const bool exponent = c == 'e' || c == 'E';
    if (digit || sign || exponent) {
      out->push_back(c);
      inSeparator = false;
    } else if (!inSeparator) {
      out->push_back('.');
      inSeparator = true;
    }
  }
  // A bare integer literal is an int in every text language; the suffix keeps the constant float.
  if (out->find_first_of(".eE", start) == std::string::npos) {
    out->append(".0");
  }
}

/// The one place a stage body's names come from. Interface names, the stage shell's own
/// identifiers and the names the printer mints all pass through it, so two declarations can never
/// share a spelling. A debug name is kept when nothing has taken it; the first value wins.
/// One hash set holds the taken names: a long body may mint thousands.
class NamePool {
 public:
  void Reserve(std::string_view name) {
    taken_.insert(name);
  }

  bool Holds(std::string_view name) const {
    return taken_.count(name) != 0;
  }

  /// The spelling of one declared value: its debug name when free, otherwise the next v0, v1, ...
  std::string_view KeepOrGenerate(const std::string* hint) {
    if (hint != nullptr && !hint->empty() && !Holds(*hint)) {
      taken_.insert(*hint);
      return *hint;
    }
    std::string_view name = {};
    do {
      name = Minted("v", counter_++);
    } while (Holds(name));
    taken_.insert(name);
    return name;
  }

  /// A name the printer needs for its own local: the prefix itself when free, otherwise the prefix
  /// with the first free number after it.
  std::string_view Claim(const char* prefix) {
    if (!Holds(prefix)) {
      taken_.insert(prefix);
      return prefix;
    }
    std::string_view name = {};
    size_t number = 1;
    do {
      name = Minted(prefix, number++);
    } while (Holds(name));
    taken_.insert(name);
    return name;
  }

 private:
  /// `prefix``number`, stored once and returned as a view.
  std::string_view Minted(const char* prefix, size_t number) {
    minted_.push_back(std::string(prefix) + std::to_string(number));
    return minted_.back();
  }

  std::unordered_set<std::string_view> taken_ = {};
  std::deque<std::string> minted_ = {};
  size_t counter_ = 0;
};

/// Prints one stage's nodes in order.
class StagePrinter {
 public:
  StagePrinter(const ProgramIR& program, ShaderStage which, const TextDialect& dialect,
               std::string* out, std::string* error)
      : program_(program), stage_(program.Stage(which)), dialect_(dialect), out_(out),
        error_(error) {
  }

  bool Run() {
    Prepare();
    out_->reserve(out_->size() + BODY_RESERVE + BODY_RESERVE);
    for (size_t index = 0; index < stage_.nodes.size(); ++index) {
      if (!Emit(index)) {
        return false;
      }
    }
    return true;
  }

 private:
  bool Fail(std::string error) {
    return ::tgfx::Fail(error_, std::move(error));
  }

  const std::string* HintOf(ValueID value) const {
    return program_.DebugNameOf(value);
  }

  const IRNode& NodeOf(ValueID value) const {
    return stage_.nodes[program_.values[value].definition];
  }

  /// Whether the text declares the node's result instead of spelling it in place. The builder
  /// recorded the uses and the region dependence; the kind decides the rest.
  bool Declared(const IRNode& node, ValueID result) const {
    const auto& value = program_.values[result];
    // A constant spells in place however often it is read.
    return !IsConstantNode(node.kind) &&
           (IsAlwaysDeclared(node.kind) || value.uses >= 2 ||
            (value.uses == 1 && (value.flags & RegionDependent) != 0));
  }

  /// Names the interface values and reserves the spellings the shell owns. Everything else the
  /// text needs is a fact the builder recorded on the nodes and the values. Interface values and
  /// node results interleave in the value table, so the name table covers the whole program.
  void Prepare() {
    names_.assign(program_.values.size(), {});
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
    if (info.kind != IRValueKind::Node || info.definition >= stage_.nodes.size()) {
      return Fail("an interface value has no name");
    }
    return AppendExpression(info.definition, out);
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
        if (scalarBroadcast && !dialect_.expandScalarBroadcast) {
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
                                   dialect_.reversedMatrixProduct != nullptr &&
                                   (IsMatrixType(leftType) || IsMatrixType(rightType)) &&
                                   TypeWidth(leftType) > 1 && TypeWidth(rightType) > 1;
        if (matrixProduct) {
          out->append(dialect_.reversedMatrixProduct);
          out->append("(");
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
        if (desc == nullptr || desc->linkSymbol == nullptr) {
          return Fail("the operator has no text symbol");
        }
        out->append(desc->linkSymbol);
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
            out->append(dialect_.samplerArguments(std::string(names_[operand])));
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
        if (!dialect_.supportsSampler(static_cast<SLType>(node.aux))) {
          return Fail("this language has no rectangle or external sampler read");
        }
        if (names_[operands[0]].empty()) {
          return Fail("a texture read has no sampler name");
        }
        std::string coordinate = {};
        if (!AppendValue(operands[1], &coordinate)) {
          return false;
        }
        dialect_.appendSample(out, std::string(names_[operands[0]]), coordinate);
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
      case IRNodeKind::LoopCounter:
      case IRNodeKind::LoopArg:
      case IRNodeKind::IfMerge:
      case IRNodeKind::LoopResult:
      case IRNodeKind::StoreColorOutput:
      case IRNodeKind::StorePosition:
      case IRNodeKind::StoreVarying:
      case IRNodeKind::Discard:
      case IRNodeKind::DiscardWhen:
      case IRNodeKind::IfBegin:
      case IRNodeKind::IfEnd:
      case IRNodeKind::ForBegin:
      case IRNodeKind::ForEnd:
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

  /// Writes the head of a declaration whose initializer the caller appends. Every name the
  /// printer hands out is a whole string, so its view ends in a null byte.
  bool AppendDeclarationHead(std::string_view name, ValueID value) {
    const auto& info = program_.values[value];
    if (ValueTypeName(dialect_.language, info.type) == nullptr) {
      return Fail("a local has a type the body cannot declare");
    }
    dialect_.appendLocalDeclaration(out_, dialect_.indent, name.data(), info.type, info.precision,
                                    "");
    return true;
  }

  /// Declares `name` and initializes it with the value.
  bool DeclareValue(ValueID value, std::string_view name) {
    if (!AppendDeclarationHead(name, value)) {
      return false;
    }
    if (!AppendValue(value, out_)) {
      return false;
    }
    out_->append(";\n");
    return true;
  }

  /// Declares the node at `index` under `name`, spelling its expression once.
  bool DeclareNode(size_t index, std::string_view name) {
    const auto result = stage_.results[index];
    if (!AppendDeclarationHead(name, result)) {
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
  bool Pin(ValueID source, const char* prefix, std::string_view* name) {
    *name = pool_.Claim(prefix);
    return DeclareValue(source, *name);
  }

  bool Assign(std::string_view name, ValueID value) {
    out_->append(dialect_.indent);
    out_->append(name);
    out_->append(" = ");
    if (!AppendValue(value, out_)) {
      return false;
    }
    out_->append(";\n");
    return true;
  }

  // ── One node ────────────────────────────────────────────────────────────────────────────────

  bool Emit(size_t index) {
    const auto& node = stage_.nodes[index];
    const auto operands = OperandsOf(stage_, node);
    switch (node.kind) {
      case IRNodeKind::IfBegin: {
        const auto mergeIndex = static_cast<size_t>(node.link) + 1;
        if (operands.size() != ConditionOperandCount(node) + 1 ||
            mergeIndex >= stage_.nodes.size() ||
            stage_.nodes[mergeIndex].kind != IRNodeKind::IfMerge) {
          return Fail("a branch needs one fallback and one merge");
        }
        const auto mergeValue = stage_.results[mergeIndex];
        const auto name = pool_.KeepOrGenerate(HintOf(mergeValue));
        names_[mergeValue] = name;
        if (!DeclareValue(operands[ConditionOperandCount(node)], name)) {
          return false;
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
        if (operands.size() != 1 || index + 1 >= stage_.nodes.size() ||
            stage_.nodes[index + 1].kind != IRNodeKind::IfMerge) {
          return Fail("a branch end needs one merge");
        }
        if (!Assign(names_[stage_.results[index + 1]], operands[0])) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      case IRNodeKind::ForBegin: {
        if (operands.size() != 3) {
          return Fail("a loop header has no bounds");
        }
        // The counter is the first node the header creates.
        const auto counterIndex = index + 1;
        if (counterIndex + 1 >= stage_.nodes.size() ||
            stage_.nodes[counterIndex].kind != IRNodeKind::LoopCounter) {
          return Fail("a loop header declares no counter");
        }
        const auto counterValue = stage_.results[counterIndex];
        const auto counter = pool_.KeepOrGenerate(HintOf(counterValue));
        names_[counterValue] = counter;
        const auto argValue = LoopArgument(stage_, index);
        if (stage_.nodes[index + 2].kind != IRNodeKind::LoopArg) {
          return Fail("a loop header has no accumulator");
        }
        const auto name = pool_.KeepOrGenerate(HintOf(argValue));
        names_[argValue] = name;
        if (!DeclareValue(operands[LOOP_INITIAL], name)) {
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
        if (!dialect_.incrementShorthand) {
          out_->append(counter);
          out_->append(" += 1");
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
        if (operands.size() != 1 || index + 1 >= stage_.nodes.size() ||
            stage_.nodes[index + 1].kind != IRNodeKind::LoopResult) {
          return Fail("missing loop result");
        }
        const auto arg = LoopArgument(stage_, begin);
        names_[stage_.results[index + 1]] = names_[arg];
        if (operands[0] != arg && !Assign(names_[arg], operands[0])) {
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
        std::string_view source = {};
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
        std::string_view source = {};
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
      case IRNodeKind::DiscardWhen: {
        out_->append(dialect_.indent);
        out_->append("if (");
        if (!AppendCondition(node, out_)) {
          return false;
        }
        out_->append(") {\n");
        out_->append(dialect_.indent);
        out_->append(dialect_.indent);
        out_->append(dialect_.discardStatement);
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
    const auto result = stage_.results[index];
    if (result == INVALID_VALUE_ID || IsRegionValue(node.kind)) {
      return true;
    }
    if (node.kind == IRNodeKind::ReadDestinationColor) {
      // Every read of the framebuffer color spells the name the shell binds.
      names_[result] = CUSTOM_COLOR_OUTPUT_NAME;
      return true;
    }
    if (!Declared(node, result)) {
      return true;
    }
    names_[result] = pool_.KeepOrGenerate(HintOf(result));
    return DeclareNode(index, names_[result]);
  }

  const ProgramIR& program_;
  const StageIR& stage_;
  const TextDialect& dialect_;
  std::string* out_ = nullptr;
  /// The spelling of each value: an interface name, a kept debug name or a minted one. Views
  /// into the program, the dialect or the pool's own storage.
  std::vector<std::string_view> names_ = {};
  std::vector<size_t> openLoops_ = {};
  NamePool pool_ = {};
  std::string* error_ = nullptr;
};

}  // namespace

bool ProgramBodyPrinter::Print(const ProgramIR& program, const TextDialect& dialect,
                               std::string* vertexBody, std::string* fragmentBody,
                               std::string* error) {
  if (!ValueTypeName(dialect.language, SLType::Float4)) {
    if (error) {
      *error = "unknown text dialect";
    }
    return false;
  }
  return StagePrinter(program, ShaderStage::Vertex, dialect, vertexBody, error).Run() &&
         StagePrinter(program, ShaderStage::Fragment, dialect, fragmentBody, error).Run();
}

}  // namespace tgfx
