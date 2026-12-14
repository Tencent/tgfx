/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "ProgramBodyPrinter.h"
#include <algorithm>
#include <string>
#include <vector>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/BodyPlanner.h"
#include "gpu/printers/ExprPrinter.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

constexpr size_t kBodyReserve = 1024;

const char* ComponentName(size_t component) {
  static const char* const kNames[] = {"x", "y", "z", "w"};
  return component < 4 ? kNames[component] : "?";
}

/// Writes the items of one stage. Every decision about what to declare and where was made by the
/// planner; the writer only spells the items.
class StageBodyWriter {
 public:
  StageBodyWriter(const ProgramIR& program, const TextDialect& dialect, const StagedExprs& staged,
                  const ValueNames& names, std::string* out)
      : program(program), dialect(dialect), stagedView(staged), names(names), out(out) {
  }

  bool write(const std::vector<BodyItem>& items) {
    out->reserve(out->size() + kBodyReserve);
    for (const auto& item : items) {
      switch (item.kind) {
        case BodyItemKind::DeclareExpr:
          if (!writeExpressionDeclaration(item.declared)) {
            return false;
          }
          break;
        case BodyItemKind::DeclareLocal:
          if (!writeLocalDeclaration(item.declared, item.statement)) {
            return false;
          }
          break;
        case BodyItemKind::Assign:
        case BodyItemKind::StoreOutput:
          if (!writeStore(item.statement)) {
            return false;
          }
          break;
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
        case BodyItemKind::DiscardWhen:
          if (!writeDiscardWhen(item.statement)) {
            return false;
          }
          break;
        case BodyItemKind::BreakWhen:
          if (!writeBreakWhen(item.statement)) {
            return false;
          }
          break;
        case BodyItemKind::LoopBegin:
          if (!writeLoopBegin(item.statement)) {
            return false;
          }
          break;
        case BodyItemKind::LoopEnd:
        case BodyItemKind::IfEnd:
          out->append(dialect.indent);
          out->append("}\n");
          break;
        case BodyItemKind::IfBegin:
          if (!writeIfBegin(item.statement)) {
            return false;
          }
          break;
      }
    }
    return true;
  }

 private:
  bool fail(const char* what) {
    LOGE("IRPrinter: %s cannot be printed: %s", what, error.c_str());
    return false;
  }

  bool appendValue(ValueID value) {
    return ExprPrinter::Append(program, names, stagedView, dialect, value, out, &error);
  }

  bool spellValue(ValueID value, std::string* text) {
    return ExprPrinter::Append(program, names, stagedView, dialect, value, text, &error);
  }

  const char* nameOf(ValueID value) const {
    return names[value].c_str();
  }

  /// The head of a local declaration: `initializer` is "" when the caller appends the expression
  /// itself, and nullptr for a declaration without one.
  void appendDeclaration(ValueID value, const char* initializer) {
    const auto& declaredValue = program.values[value];
    dialect.appendLocalDeclaration(out, dialect.indent, nameOf(value), declaredValue.type,
                                   declaredValue.precision, initializer);
  }

  /// Pins a statement's source in a local this printer names, so the statement can spell it more
  /// than once without re-evaluating it. Pinning is this printer's own choice: the IR never has to
  /// know how many times a statement expands its source.
  bool writeSourceLocal(ValueID source, const char* name) {
    const auto& sourceValue = program.values[source];
    if (ValueTypeName(dialect.language, sourceValue.type) == nullptr) {
      error = "a pinned source has a type the body cannot declare";
      return false;
    }
    dialect.appendLocalDeclaration(out, dialect.indent, name, sourceValue.type,
                                   sourceValue.precision, "");
    if (!appendValue(source)) {
      return false;
    }
    out->append(";\n");
    return true;
  }

  /// A printer-owned name that cannot collide with a value the planner already named.
  std::string nextComponentSourceName() {
    std::string name = {};
    do {
      name = "tgfxComponentSource" + std::to_string(componentSourceIndex++);
    } while (std::find(names.begin(), names.end(), name) != names.end());
    return name;
  }

  /// Rebuilds the whole destination vector with the selected components replaced. WGSL exposes a
  /// multi-component swizzle as a value rather than a writable reference, so `dst.yz = src` has no
  /// spelling there. The source is pinned first because it may be an effectful texture read.
  bool writeWholeVectorComponentStore(const IRStatement& statement,
                                      const std::string& destination) {
    const auto& dstValue = program.values[statement.dst.base];
    const auto& srcValue = program.values[statement.src];
    const auto dstWidth = SLTypeComponentCount(dstValue.type);
    const auto srcWidth = SLTypeComponentCount(srcValue.type);
    const auto& mask = statement.dst.swizzle;
    if (dstWidth == 0 || srcWidth != mask.count || mask.count < 2) {
      error =
          "a whole-vector component store needs a vector destination and a source of the "
          "selection's width";
      return false;
    }
    const auto* typeName = ValueTypeName(dialect.language, dstValue.type);
    if (typeName == nullptr) {
      error = "a component store destination has no type the body can spell";
      return false;
    }
    const auto sourceName = nextComponentSourceName();
    if (!writeSourceLocal(statement.src, sourceName.c_str())) {
      return false;
    }
    out->append(dialect.indent);
    out->append(destination);
    out->append(" = ");
    out->append(typeName);
    out->append("(");
    for (size_t component = 0; component < dstWidth; ++component) {
      if (component != 0) {
        out->append(", ");
      }
      size_t sourceIndex = mask.count;
      for (size_t index = 0; index < mask.count; ++index) {
        if (mask.components[index] == component) {
          sourceIndex = index;
          break;
        }
      }
      if (sourceIndex == mask.count) {
        out->append(destination);
        out->append(".");
        out->append(ComponentName(component));
      } else {
        out->append(sourceName);
        out->append(".");
        out->append(ComponentName(sourceIndex));
      }
    }
    out->append(");\n");
    return true;
  }

  bool writeExpressionDeclaration(ValueID value) {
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
    return true;
  }

  bool writeLocalDeclaration(ValueID value, const IRStatement& statement) {
    if (statement.src == INVALID_VALUE_ID) {
      appendDeclaration(value, nullptr);
      out->append(";\n");
      return true;
    }
    appendDeclaration(value, "");
    if (!appendValue(statement.src)) {
      return fail("a statement source");
    }
    out->append(";\n");
    return true;
  }

  /// Writes an assignment or an output store.
  bool writeStore(const IRStatement& statement) {
    const auto& dstValue = program.values[statement.dst.base];
    const bool isColorOutput = dstValue.role == IRStageRole::FragmentOutput;
    if (dialect.positionTarget != nullptr && dstValue.role == IRStageRole::VertexPosition) {
      // A language that keeps the clip-space position in its stage output writes it there.
      if (dialect.flipPositionY) {
        // The store reads the source four times, so it is pinned in a local first.
        if (!writeSourceLocal(statement.src, "positionSource")) {
          return fail("the clip-space position");
        }
        out->append(dialect.indent);
        out->append(dialect.positionTarget);
        out->append(" = ");
        out->append(ValueTypeName(dialect.language, SLType::Float4));
        out->append(
            "((positionSource).x, -(positionSource).y, (positionSource).z, "
            "(positionSource).w);\n");
        return true;
      }
      std::string source = {};
      if (!spellValue(statement.src, &source)) {
        return fail("the clip-space position");
      }
      out->append(dialect.indent);
      out->append(dialect.positionTarget);
      out->append(" = ");
      out->append(source);
      out->append(";\n");
      return true;
    }
    const std::string destination =
        isColorOutput ? CUSTOM_COLOR_OUTPUT_NAME : nameOf(statement.dst.base);
    if (statement.dst.swizzle.count > 1 && !dialect.supportsVectorSwizzleAssignment) {
      return writeWholeVectorComponentStore(statement, destination);
    }
    out->append(dialect.indent);
    out->append(destination);
    if (statement.dst.swizzle.count != 0) {
      out->append(".");
      out->append(SwizzleText(statement.dst.swizzle));
    }
    out->append(" = ");
    if (!appendValue(statement.src)) {
      return fail("a statement source");
    }
    out->append(";\n");
    return true;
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
    // the pixel keeps the destination (a Clear that reaches it would zero it). The test reads
    // three components, so the source is pinned in a local here.
    if (!writeSourceLocal(statement.src, "discardSource")) {
      return fail("the discard condition");
    }
    out->append(dialect.indent);
    out->append("if (discardSource.r <= 0.0 && discardSource.g <= 0.0 && ");
    out->append("discardSource.b <= 0.0) {\n");
    out->append(dialect.indent);
    out->append(dialect.indent);
    out->append(dialect.discardStatement);
    out->append("\n");
    out->append(dialect.indent);
    out->append("}\n");
    return true;
  }

  bool writeDiscardWhen(const IRStatement& statement) {
    // A scalar geometric test reads its source once, so it expands in place and needs no pinned
    // local. The retired text route discarded the convex side of the Loop-Blinn curve here.
    out->append(dialect.indent);
    out->append("if (");
    if (!ExprPrinter::AppendCondition(program, names, stagedView, dialect, statement, out,
                                      &error)) {
      return fail("the conditional discard test");
    }
    out->append(") {\n");
    out->append(dialect.indent);
    out->append(dialect.indent);
    out->append(dialect.discardStatement);
    out->append("\n");
    out->append(dialect.indent);
    out->append("}\n");
    return true;
  }

  /// Opens a branch. Its body is the items up to the matching IfEnd, each on its own line, so the
  /// closing brace is the only other statement the branch needs.
  bool writeIfBegin(const IRStatement& statement) {
    out->append(dialect.indent);
    out->append("if (");
    if (!ExprPrinter::AppendCondition(program, names, stagedView, dialect, statement, out,
                                      &error)) {
      return fail("a branch test");
    }
    out->append(") {\n");
    return true;
  }

  bool writeBreakWhen(const IRStatement& statement) {
    // A scalar test reads its source once, so it expands in place and needs no pinned local. The
    // retired text route left the tent loop once the tap weight reached zero.
    out->append(dialect.indent);
    out->append("if (");
    if (!ExprPrinter::AppendCondition(program, names, stagedView, dialect, statement, out,
                                      &error)) {
      return fail("the conditional break test");
    }
    out->append(") {\n");
    out->append(dialect.indent);
    out->append(dialect.indent);
    out->append(dialect.breakStatement);
    out->append("\n");
    out->append(dialect.indent);
    out->append("}\n");
    return true;
  }

  bool writeLoopBegin(const IRStatement& statement) {
    const auto& counter = names[statement.loopCounter];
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
    // The compound assignment is valid everywhere; the shorthand is valid only where the
    // language kept the ++ operator.
    if (step != "1" || !dialect.incrementShorthand) {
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
  // The planner's staging flags, with the value being declared momentarily removed.
  StagedExprs stagedView;
  const ValueNames& names;
  std::string* out;
  std::string error = {};
  size_t componentSourceIndex = 0;
};

}  // namespace

bool ProgramBodyPrinter::Print(const ProgramIR& program, const TextDialect& dialect,
                               std::string* vertexBody, std::string* fragmentBody) {
  const auto staged = BodyPlanner::ComputeStaged(program);
  const std::pair<ShaderStage, std::string*> outputs[2] = {{ShaderStage::Vertex, vertexBody},
                                                           {ShaderStage::Fragment, fragmentBody}};
  for (const auto& output : outputs) {
    const auto items = BodyPlanner::Plan(program, dialect, staged, output.first);
    const auto names = BodyPlanner::AssignNames(program, dialect, output.first, items);
    if (!StageBodyWriter(program, dialect, staged, names, output.second).write(items)) {
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
