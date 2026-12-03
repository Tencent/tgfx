////////////////////////////////////////////////////////////////////////////////////////////////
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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
////////////////////////////////////////////////////////////////////////////////////////////////

#include "ProgramBodyPrinter.h"
#include <cctype>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include "core/utils/Log.h"
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

bool PrintIRStatement(const ProgramIR& program, const ValueNames& names,
                      const IRStatement& statement, std::set<std::string>* declared,
                      std::string* out, const BodyPrintTraits& traits) {
  std::string source = {};
  std::string error = {};
  if (statement.src == INVALID_VALUE_ID) {
    LOGE("IRPrinter: a statement has no source value (kind=%d)", static_cast<int>(statement.kind));
    return false;
  }
  if (!GLSLOperatorEmitter::EmitValue(program, names, statement.src, &source, &error,
                                      traits.language)) {
    LOGE("IRPrinter: a statement source cannot be printed: %s", error.c_str());
    return false;
  }
  if (statement.dst.base == INVALID_VALUE_ID || statement.dst.base >= program.values.size()) {
    LOGE("IRPrinter: a statement has no destination value");
    return false;
  }
  const auto& dstValue = program.values[statement.dst.base];
  if (names[statement.dst.base].empty()) {
    LOGE("IRPrinter: a statement destination has no name");
    return false;
  }
  // A language that keeps the clip-space position in its stage output writes it there, flipping y
  // where the language's clip space points the other way.
  if (traits.positionTarget != nullptr && statement.dst.base < program.values.size() &&
      program.values[statement.dst.base].role == IRStageRole::VertexPosition) {
    *out += "  ";
    *out += traits.positionTarget;
    *out += " = ";
    if (traits.flipPositionY) {
      *out += std::string(ValueTypeName(traits.language, SLType::Float4)) + "((" + source +
              ").x, -(" + source + ").y, (" + source + ").z, (" + source + ").w);\n";
    } else {
      *out += source + ";\n";
    }
    return true;
  }
  // The xfer route's logical output name maps to the stage's color output (the same mapping the
  // SPIR-V route applies to its output variable).
  const bool isColorOutput = dstValue.role == IRStageRole::FragmentOutput;
  std::string dst = isColorOutput ? CUSTOM_COLOR_OUTPUT_NAME : names[statement.dst.base];
  if (!statement.dst.swizzle.empty()) {
    dst += "." + statement.dst.swizzle;
  }
  // A field assignment (yuv.x = ...) cannot declare through the whole-variable path below, so
  // its base is declared once here; the fields then assign into that variable.
  if (!statement.dst.swizzle.empty() && !isColorOutput &&
      declared->insert(names[statement.dst.base]).second) {
    if (const char* typeName = ValueTypeName(traits.language, dstValue.type)) {
      if (traits.language == ShaderLibraryLanguage::WGSL) {
        *out += std::string("  var ") + names[statement.dst.base] + ": " + typeName + ";\n";
      } else {
        *out += "  ";
        *out += ValuePrecisionPrefix(traits.language, dstValue.precision);
        *out += typeName;
        *out += " ";
        *out += names[statement.dst.base];
        *out += ";\n";
      }
    }
  }
  const bool canDeclare =
      statement.dst.swizzle.empty() && ValueTypeName(traits.language, dstValue.type) != nullptr;
  const bool needsDeclare =
      canDeclare && !isColorOutput &&
      (dstValue.kind == IRValueKind::Local || dstValue.kind == IRValueKind::Expr) &&
      declared->insert(names[statement.dst.base]).second;
  if (needsDeclare) {
    if (traits.language == ShaderLibraryLanguage::WGSL) {
      *out += "  var " + dst + " = " + source + ";\n";
    } else {
      *out += "  ";
      *out += ValuePrecisionPrefix(traits.language, dstValue.precision);
      *out += ValueTypeName(traits.language, dstValue.type);
      *out += " ";
      *out += dst;
      *out += " = ";
      *out += source;
      *out += ";\n";
    }
  } else {
    *out += "  ";
    *out += dst;
    *out += " = ";
    *out += source;
    *out += ";\n";
  }
  return true;
}

/// The values whose printed name is a stage target or a built-in the printer spells itself; the
/// renamer must leave them alone. The two stage targets carry a role; gl_FragCoord is the one
/// built-in the IR references by name.
bool IsReservedName(const IRValue& value) {
  return value.role == IRStageRole::VertexPosition || value.role == IRStageRole::FragmentOutput ||
         value.debugName == "gl_FragCoord";
}
}  // namespace

void CollectExprValueRefs(const ProgramIR& program, ExprID exprId, std::set<ValueID>* out) {
  if (exprId == INVALID_EXPR_ID || exprId >= program.exprs.size()) {
    return;
  }
  const auto& expr = program.exprs[exprId];
  for (const auto arg : ExprArgs(expr)) {
    if (arg == INVALID_VALUE_ID || arg >= program.values.size()) {
      continue;
    }
    out->insert(arg);
    const auto& value = program.values[arg];
    if (value.definingExpr != INVALID_EXPR_ID) {
      CollectExprValueRefs(program, value.definingExpr, out);
    }
  }
}

ValueNames ProgramBodyPrinter::BuildNames(const ProgramIR& program) {
  ValueNames names = {};
  names.reserve(program.values.size());
  for (const auto& value : program.values) {
    names.push_back(value.debugName);
  }
  std::set<ValueID> referenced = {};
  for (const auto& statement : program.statements) {
    const ValueID ids[] = {statement.dst.base, statement.src, statement.loopInit,
                           statement.loopBound, statement.loopStep};
    for (const auto id : ids) {
      if (id == INVALID_VALUE_ID || id >= program.values.size()) {
        continue;
      }
      referenced.insert(id);
      const auto& value = program.values[id];
      if (value.definingExpr != INVALID_EXPR_ID) {
        CollectExprValueRefs(program, value.definingExpr, &referenced);
      }
    }
  }
  // The interface owns the header's declarations, so a local must never take one of those names:
  // the declaration the body printed would shadow the resource the header declared.
  std::set<std::string> fixedNames = {};
  for (const auto& attribute : program.interface.attributes) {
    fixedNames.insert(attribute.name);
  }
  for (const auto& varying : program.interface.varyings) {
    fixedNames.insert(varying.name);
  }
  for (const auto& uniform : program.interface.uniforms) {
    fixedNames.insert(uniform.name);
  }
  for (const auto& sampler : program.interface.samplers) {
    fixedNames.insert(sampler.name);
  }
  // Only local/expr values own renameable names; count how many reachable values share each.
  std::map<std::string, size_t> counts = {};
  for (const auto id : referenced) {
    const auto& value = program.values[id];
    if (value.kind == IRValueKind::Local || value.kind == IRValueKind::Expr) {
      if (!IsReservedName(value)) {
        ++counts[names[id]];
      }
    } else if (!names[id].empty()) {
      fixedNames.insert(names[id]);
    }
  }

  std::set<std::string> taken = fixedNames;
  std::vector<ValueID> pending = {};
  for (const auto id : referenced) {
    const auto& value = program.values[id];
    if (value.kind != IRValueKind::Local && value.kind != IRValueKind::Expr) {
      continue;
    }
    if (IsReservedName(value)) {
      continue;
    }
    const auto count = counts.find(names[id]);
    const bool keepsName = !names[id].empty() && count != counts.end() && count->second == 1 &&
                           fixedNames.count(names[id]) == 0;
    if (keepsName) {
      taken.insert(names[id]);
    } else {
      pending.push_back(id);
    }
  }
  // A generated name skips every name already in use, so it can never collide with a value that
  // kept its own name (the collision would print one declaration and two assignments).
  size_t counter = 0;
  for (const auto id : pending) {
    std::string candidate = {};
    do {
      candidate = "v" + std::to_string(counter++);
    } while (taken.count(candidate) != 0);
    names[id] = candidate;
    taken.insert(candidate);
  }
  return names;
}

std::string ProgramBodyPrinter::PrintFragment(const ProgramIR& program,
                                              const BodyPrintTraits& traits) {
  const auto names = BuildNames(program);
  std::string out = {};
  std::string error = {};
  std::set<std::string> declared = {};
  // A loop body opens its own scope: what it declares must be declared again outside, or the
  // printed assignment would name a variable the loop already closed.
  std::vector<std::set<std::string>> loopScopes = {};
  // The fragment epilogue writes through the stage output; it is declared by the header, and the
  // position output is a builtin.
  declared.insert("gl_Position");
  for (const auto& statement : program.statements) {
    if (statement.stage != ShaderStage::Fragment) {
      continue;
    }
    if (statement.kind == IRStatementKind::ForLoopBegin) {
      if (statement.loopCounter >= program.values.size()) {
        LOGE("IRPrinter: the loop has no counter value");
        return {};
      }
      const std::string counterName = names[statement.loopCounter];
      if (counterName.empty()) {
        LOGE("IRPrinter: the loop counter has no name");
        return {};
      }
      std::string init = {};
      std::string bound = {};
      std::string step = {};
      if (!GLSLOperatorEmitter::EmitValue(program, names, statement.loopInit, &init, &error,
                                          traits.language) ||
          !GLSLOperatorEmitter::EmitValue(program, names, statement.loopBound, &bound, &error,
                                          traits.language) ||
          !GLSLOperatorEmitter::EmitValue(program, names, statement.loopStep, &step, &error,
                                          traits.language)) {
        LOGE("IRPrinter: the loop '%s' bounds cannot be printed: %s", counterName.c_str(),
             error.c_str());
        return {};
      }
      // The counter is a loop-local declared by the header itself.
      loopScopes.push_back(declared);
      declared.insert(counterName);
      // A step of one keeps the shorthand the text route always used; any other step has to be
      // spelled out or the loop would silently run one iteration per increment.
      const std::string increment =
          step == "1" ? (traits.language == ShaderLibraryLanguage::WGSL ? counterName + "++"
                                                                        : "++" + counterName)
                      : counterName + " += " + step;
      if (traits.language == ShaderLibraryLanguage::WGSL) {
        out += "  for (var " + counterName + " = " + init + "; " + counterName + " <= " + bound +
               "; " + increment + ") {\n";
      } else {
        out += "  for (int " + counterName + " = " + init + "; " + counterName + " <= " + bound +
               "; " + increment + ") {\n";
      }
      continue;
    }
    if (statement.kind == IRStatementKind::ForLoopEnd) {
      if (!loopScopes.empty()) {
        declared = std::move(loopScopes.back());
        loopScopes.pop_back();
      }
      out += "  }\n";
      continue;
    }
    if (statement.kind == IRStatementKind::Discard) {
      std::string condition = {};
      if (!GLSLOperatorEmitter::EmitValue(program, names, statement.src, &condition, &error,
                                          traits.language)) {
        LOGE("IRPrinter: the discard condition cannot be printed: %s", error.c_str());
        return {};
      }
      // The text route's zero-coverage early-out: a fully transparent premultiplied source writes
      // nothing, so the pixel keeps the destination (a Clear that reaches it would zero it).
      out += "  if (" + condition + ".r <= 0.0 && " + condition + ".g <= 0.0 && " + condition +
             ".b <= 0.0) {\n    " + traits.discardStatement + "\n  }\n";
      continue;
    }
    if (statement.kind != IRStatementKind::Assign &&
        statement.kind != IRStatementKind::StoreOutput) {
      return {};
    }
    if (!PrintIRStatement(program, names, statement, &declared, &out, traits)) {
      return {};
    }
  }
  // The stage contract: a fragment body that never stores the color output draws nothing at
  // all, and the caller would see a silently empty pass.
  {
    bool storesColor = false;
    for (const auto& statement : program.statements) {
      if (statement.kind == IRStatementKind::StoreOutput &&
          statement.dst.base < program.values.size()) {
        // The same role check the statement printing uses to name the target; the debug name is
        // only a printing aid.
        if (program.values[statement.dst.base].role == IRStageRole::FragmentOutput) {
          storesColor = true;
          break;
        }
      }
    }
    if (!storesColor) {
      LOGE("IRContract: the fragment stage never stores the color output");
      return {};
    }
  }
  return out;
}

std::string ProgramBodyPrinter::PrintVertex(const ProgramIR& program,
                                            const BodyPrintTraits& traits) {
  const auto names = BuildNames(program);
  std::string out = {};
  std::set<std::string> declared = {};
  declared.insert("gl_Position");
  for (const auto& statement : program.statements) {
    if (statement.stage != ShaderStage::Vertex) {
      continue;
    }
    if (statement.kind == IRStatementKind::StoreVarying) {
      // The varying is declared by the header; the body only assigns it.
      std::string source = {};
      std::string error = {};
      if (statement.src == INVALID_VALUE_ID ||
          !GLSLOperatorEmitter::EmitValue(program, names, statement.src, &source, &error,
                                          traits.language)) {
        return {};
      }
      const auto* varyingValue = statement.dst.base < program.values.size()
                                     ? &program.values[statement.dst.base]
                                     : nullptr;
      if (varyingValue == nullptr || names[statement.dst.base].empty()) {
        return {};
      }
      out += "  " + names[statement.dst.base] + " = " + source + ";\n";
      continue;
    }
    if (statement.kind == IRStatementKind::Assign ||
        statement.kind == IRStatementKind::StoreOutput) {
      if (!PrintIRStatement(program, names, statement, &declared, &out, traits)) {
        return {};
      }
      continue;
    }
    return {};
  }
  return out;
}
}  // namespace tgfx
