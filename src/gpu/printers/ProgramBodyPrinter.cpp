/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "ProgramBodyPrinter.h"
#include <optional>
#include <vector>
#include "core/utils/Log.h"
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/BodyPlanner.h"
#include "gpu/printers/ExprPrinter.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

constexpr size_t kBodyReserve = 1024;

/// Writes one stage. A local is declared at its first store inside each loop block, the way the
/// planner declares a staged expression, so a block's declarations never leak past its loop.
class StageBodyWriter {
 public:
  StageBodyWriter(const ProgramIR& program, const TextDialect& dialect, const BodyPlanner& planner,
                  std::string* out)
      : program(program), dialect(dialect), planner(planner), out(out),
        declared(program.values.size(), 0), stagedView(planner.staged()), blocks(1) {
  }

  bool write(ShaderStage stage) {
    out->reserve(out->size() + kBodyReserve);
    bool storesColor = false;
    for (const auto& item : planner.plan(stage)) {
      switch (item.kind) {
        case BodyItemKind::Declaration:
          if (!writeDeclaration(item.declared)) {
            return false;
          }
          break;
        case BodyItemKind::Assign:
        case BodyItemKind::StoreOutput: {
          // No value means the statement failed; otherwise whether it stored the color output.
          const auto colorStore = writeStore(item.statement);
          if (!colorStore.has_value()) {
            return false;
          }
          storesColor = storesColor || *colorStore;
          break;
        }
        case BodyItemKind::StoreVarying:
          if (!writeVaryingStore(item.statement)) {
            return false;
          }
          break;
        case BodyItemKind::Discard:
          if (!writeDiscard(item.statement)) {
            return false;
          }
          break;
        case BodyItemKind::LoopBegin:
          if (!writeLoopBegin(item.statement)) {
            return false;
          }
          blocks.emplace_back();
          break;
        case BodyItemKind::LoopEnd:
          out->append(dialect.indent);
          out->append("}\n");
          for (const auto value : blocks.back()) {
            declared[value] = 0;
          }
          blocks.pop_back();
          break;
      }
    }
    if (stage == ShaderStage::Fragment && !storesColor) {
      // The stage contract: a fragment body that never stores the color output draws nothing at
      // all, and the caller would see a silently empty pass.
      LOGE("IRContract: the fragment stage never stores the color output");
      return false;
    }
    return true;
  }

 private:
  bool fail(const char* what) {
    LOGE("IRPrinter: %s cannot be printed: %s", what, error.c_str());
    return false;
  }

  bool appendValue(ValueID value) {
    return ExprPrinter::Append(program, planner.names(), stagedView, dialect.language, value, out,
                               &error);
  }

  bool spellValue(ValueID value, std::string* text) {
    return ExprPrinter::Append(program, planner.names(), stagedView, dialect.language, value, text,
                               &error);
  }

  const char* nameOf(ValueID value) const {
    return planner.names()[value].c_str();
  }

  void declare(ValueID value) {
    declared[value] = 1;
    blocks.back().push_back(value);
  }

  /// The head of a local declaration: `initializer` is "" when the caller appends the expression
  /// itself, and nullptr for a declaration without one.
  void appendDeclaration(ValueID value, const char* initializer) {
    const auto& declaredValue = program.values[value];
    dialect.appendLocalDeclaration(out, dialect.indent, nameOf(value), declaredValue.type,
                                   declaredValue.precision, initializer);
  }

  bool writeDeclaration(ValueID value) {
    if (ValueTypeName(dialect.language, program.values[value].type) == nullptr) {
      error = "a staged expression has a type the body cannot declare";
      return fail("a staged expression");
    }
    appendDeclaration(value, "");
    // The declaration expands its own expression, so the value leaves the view while it is
    // printed; the values declared before it stay in it and read by name.
    stagedView[value] = 0;
    const bool printed = appendValue(value);
    stagedView[value] = 1;
    if (!printed) {
      return fail("a staged expression");
    }
    out->append(";\n");
    declare(value);
    return true;
  }

  /// Writes an assignment or an output store. Returns whether the statement stored the color
  /// output, and no value when it cannot be printed.
  std::optional<bool> writeStore(const IRStatement& statement) {
    const auto& dstValue = program.values[statement.dst.base];
    const bool isColorOutput = dstValue.role == IRStageRole::FragmentOutput;
    if (dialect.positionTarget != nullptr && dstValue.role == IRStageRole::VertexPosition) {
      // A language that keeps the clip-space position in its stage output writes it there.
      std::string source = {};
      if (!spellValue(statement.src, &source)) {
        fail("the clip-space position");
        return std::nullopt;
      }
      out->append(dialect.indent);
      out->append(dialect.positionTarget);
      out->append(" = ");
      if (dialect.flipPositionY) {
        // The source is staged, so each of the four reads spells its name.
        out->append(ValueTypeName(dialect.language, SLType::Float4));
        out->append("((");
        out->append(source);
        out->append(").x, -(");
        out->append(source);
        out->append(").y, (");
        out->append(source);
        out->append(").z, (");
        out->append(source);
        out->append(").w);\n");
      } else {
        out->append(source);
        out->append(";\n");
      }
      return false;
    }
    // A local is declared by its first store in the block. A field store (yuv.x = ...) cannot
    // declare through the whole-variable form, so it declares the base on its own line first. A
    // stage target is never declared: the language owns it (the builtin or the shell's local).
    const bool stageTarget = isColorOutput || dstValue.role == IRStageRole::VertexPosition;
    const bool firstStore = !stageTarget && dstValue.kind == IRValueKind::Local &&
                            declared[statement.dst.base] == 0 &&
                            ValueTypeName(dialect.language, dstValue.type) != nullptr;
    if (firstStore && !statement.dst.swizzle.empty()) {
      appendDeclaration(statement.dst.base, nullptr);
      out->append(";\n");
      declare(statement.dst.base);
    } else if (firstStore) {
      appendDeclaration(statement.dst.base, "");
      if (!appendValue(statement.src)) {
        fail("a statement source");
        return std::nullopt;
      }
      out->append(";\n");
      declare(statement.dst.base);
      return isColorOutput;
    }
    out->append(dialect.indent);
    out->append(isColorOutput ? CUSTOM_COLOR_OUTPUT_NAME : nameOf(statement.dst.base));
    if (!statement.dst.swizzle.empty()) {
      out->append(".");
      out->append(statement.dst.swizzle);
    }
    out->append(" = ");
    if (!appendValue(statement.src)) {
      fail("a statement source");
      return std::nullopt;
    }
    out->append(";\n");
    return isColorOutput;
  }

  bool writeVaryingStore(const IRStatement& statement) {
    out->append(dialect.indent);
    out->append(nameOf(statement.dst.base));
    out->append(" = ");
    if (!appendValue(statement.src)) {
      return fail("a varying store");
    }
    out->append(";\n");
    return true;
  }

  bool writeDiscard(const IRStatement& statement) {
    // The zero-coverage early-out: a fully transparent premultiplied source writes nothing, so
    // the pixel keeps the destination (a Clear that reaches it would zero it).
    std::string condition = {};
    if (!spellValue(statement.src, &condition)) {
      return fail("the discard condition");
    }
    out->append(dialect.indent);
    out->append("if (");
    out->append(condition);
    out->append(".r <= 0.0 && ");
    out->append(condition);
    out->append(".g <= 0.0 && ");
    out->append(condition);
    out->append(".b <= 0.0) {\n");
    out->append(dialect.indent);
    out->append(dialect.indent);
    out->append(dialect.discardStatement);
    out->append("\n");
    out->append(dialect.indent);
    out->append("}\n");
    return true;
  }

  bool writeLoopBegin(const IRStatement& statement) {
    const auto& counter = planner.names()[statement.loopCounter];
    if (counter.empty()) {
      error = "the loop counter has no name";
      return fail("a loop");
    }
    std::string step = {};
    if (!spellValue(statement.loopStep, &step)) {
      return fail("a loop step");
    }
    out->append(dialect.indent);
    out->append("for (");
    out->append(dialect.loopCounterPrefix);
    out->append(counter);
    out->append(" = ");
    if (!appendValue(statement.loopInit)) {
      return fail("a loop start");
    }
    out->append("; ");
    out->append(counter);
    out->append(" <= ");
    if (!appendValue(statement.loopBound)) {
      return fail("a loop bound");
    }
    out->append("; ");
    // A step of one keeps the shorthand; any other step has to be spelled out or the loop would
    // silently run one iteration per increment.
    if (step != "1") {
      out->append(counter);
      out->append(" += ");
      out->append(step);
    } else if (dialect.postfixIncrement) {
      out->append(counter);
      out->append("++");
    } else {
      out->append("++");
      out->append(counter);
    }
    out->append(") {\n");
    return true;
  }

  const ProgramIR& program;
  const TextDialect& dialect;
  const BodyPlanner& planner;
  std::string* out;
  std::string error = {};
  std::vector<uint8_t> declared;
  // The planner's staging flags, with the value being declared momentarily removed.
  StagedExprs stagedView;
  // One list of declared locals per open loop; the first entry is the function body.
  std::vector<std::vector<ValueID>> blocks;
};

}  // namespace

bool ProgramBodyPrinter::Print(const ValidatedIR& validated, const TextDialect& dialect,
                               std::string* vertexBody, std::string* fragmentBody) {
  const auto& program = validated.program();
  const BodyPlanner planner(program, dialect);
  return StageBodyWriter(program, dialect, planner, vertexBody).write(ShaderStage::Vertex) &&
         StageBodyWriter(program, dialect, planner, fragmentBody).write(ShaderStage::Fragment);
}

}  // namespace tgfx
