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
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/glslfront/GlslLowering.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include "gpu/SLType.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/IRTypeRules.h"
#include "gpu/ir/OperatorManifest.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {
namespace {

/// The operations that read and write int scalars, in the language's own spelling.
bool IntegerOpFor(const std::string& op, IRBinaryOp* out) {
  if (op == "%") {
    *out = IRBinaryOp::Rem;
  } else if (op == "&") {
    *out = IRBinaryOp::BitAnd;
  } else if (op == "|") {
    *out = IRBinaryOp::BitOr;
  } else if (op == "^") {
    *out = IRBinaryOp::BitXor;
  } else if (op == "<<") {
    *out = IRBinaryOp::ShiftLeft;
  } else if (op == ">>") {
    *out = IRBinaryOp::ShiftRight;
  } else {
    return false;
  }
  return true;
}

}  // namespace
namespace glslfront {
namespace {

/// One branch test the IR can carry. The operands are always float scalars: a comparison on an
/// integer is converted, so the negation and the mask forms below have one shape to reason about.
struct Test {
  IRConditionOp op = IRConditionOp::GreaterThanZero;
  ValueID left = INVALID_VALUE_ID;
  ValueID right = INVALID_VALUE_ID;
};

/// What a declared name resolves to. A value is immutable and reads as one IR value; a slot is the
/// mutable variable the IR lowers to a phi; an array varying is the scalarized elements of one
/// declared array; a struct is its scalarized fields.
struct Binding {
  enum class Kind : uint8_t {
    Value,
    Slot,
    ArrayVarying,
    /// A local array: its elements are slots or values of their own, read and written by a
    /// constant index.
    LocalArray,
    /// A sampler array: its elements are the interface's samplers, read by a constant index.
    SamplerArray,
    Struct,
  };

  Kind kind = Kind::Value;
  ValueID value = INVALID_VALUE_ID;
  uint32_t slot = 0;
  SLType type = SLType::Void;
  bool varying = false;
  bool uniformArray = false;
  std::vector<ValueID> elements = {};
  std::vector<Binding> fields = {};
  /// The elements of a local array.
  std::vector<Binding> items = {};
  const StructDecl* declaration = nullptr;
};

/// The flags one open loop guards its body with.
struct LoopFlow {
  uint32_t breakFlag = 0;
  uint32_t continueFlag = 0;
};

/// A counted loop the IR can carry: an int counter with an inclusive bound and a positive constant
/// step. A float counter is rewritten into that shape, with the original value rebuilt inside.
struct LoopHeader {
  std::string name = {};
  bool floatCounter = false;
  double init = 0;
  double step = 0;
  int32_t count = 0;
  bool intCounter = false;
  int32_t intInit = 0;
  int32_t intBound = 0;
  int32_t intStep = 1;
};

class Lowering {
 public:
  Lowering(const Module* module, ShaderStage stage, ProgramIRBuilder* builder, std::string* error)
      : module(module), stage(stage), builder(builder), error(error) {
  }

  bool run() {
    builder->SetStage(stage);
    indexDeclarations();
    collectAssignedNames();
    pushScope();
    if (!declareInterface()) {
      return false;
    }
    if (!declareGlobals()) {
      return false;
    }
    const FunctionDecl* main = nullptr;
    const auto found = functions.find("main");
    if (found != functions.end()) {
      main = found->second;
    }
    if (main == nullptr || main->body == nullptr) {
      return fail(1, 1, "the source declares no main()");
    }
    if (!lowerFunctionBody(*main, {}, nullptr)) {
      return false;
    }
    popScope();
    if (builder->Failed()) {
      return failWithoutPosition(builder->Failure());
    }
    return true;
  }

  /// Fills the diagnostic when a path returned false without writing one: the last source position
  /// the lowering looked at, with the builder's own reason. No lowering step may fail silently.
  void reportSilence() {
    if (!error->empty()) {
      return;
    }
    *error = std::to_string(lastLine) + ":" + std::to_string(lastColumn) + ": " +
             (builder->Failed() ? builder->Failure() : "the stage could not be lowered");
  }

 private:
  // ── Diagnostics ───────────────────────────────────────────────────────────────────────────────

  bool fail(int line, int column, const std::string& message) {
    if (error->empty()) {
      *error = std::to_string(line) + ":" + std::to_string(column) + ": " + message;
    }
    builder->MarkFailed("GLSL front end: " + message);
    return false;
  }

  bool failWithoutPosition(const std::string& message) {
    if (error->empty()) {
      *error = message;
    }
    return false;
  }

  bool failAt(const Expr& expr, const std::string& message) {
    return fail(expr.line, expr.column, message);
  }

  /// The builder's own reason, appended to a diagnostic that hides it.
  std::string builderReason() const {
    return builder->Failed() ? " (" + builder->Failure() + ")" : std::string();
  }

  /// Defines a whole slot component by component. The builder's whole-slot assignment points every
  /// component at one wide value, which a later single-component assignment would leave mixed with
  /// scalars; writing the components keeps every definition a scalar, so both forms compose.
  void AssignWholeSlot(uint32_t slot, SLType type, ValueID value) {
    const auto width = SLTypeComponentCount(type);
    if (width <= 1) {
      builder->AssignSlot(slot, value);
      return;
    }
    for (uint8_t component = 0; component < width; ++component) {
      SwizzleMask pick = {};
      pick.count = 1;
      pick.components[0] = component;
      const auto part = builder->CreateSwizzle(value, pick);
      SwizzleMask target = {};
      target.count = 1;
      target.components[0] = component;
      builder->AssignSlotComponent(slot, target, part);
    }
  }

  bool failStmt(const Stmt& stmt, const std::string& message) {
    return fail(stmt.line, stmt.column, message);
  }

  // ── Types ─────────────────────────────────────────────────────────────────────────────────────

  /// The type of an interface declaration. A bool has no portable declaration: its size differs
  /// between the backends, so a shader that declares one is refused instead of reading wrong bytes.
  bool interfaceSLType(const TypeRef& type, SLType* out) {
    if (!toSLType(type, out)) {
      return false;
    }
    if (FamilyOf(*out) == TypeFamily::Bool) {
      return fail(0, 0,
                  "a bool declaration (" + type.spelling() +
                      ") has no portable size across the backends; pass it as a float or an int");
    }
    return true;
  }

  bool toSLType(const TypeRef& type, SLType* out) {
    switch (type.kind) {
      case TypeRef::Kind::Float:
        *out = SLType::Float;
        return true;
      case TypeRef::Kind::Int:
        *out = SLType::Int;
        return true;
      case TypeRef::Kind::Vector:
        if (type.intVector) {
          *out = type.width == 2 ? SLType::Int2 : type.width == 3 ? SLType::Int3 : SLType::Int4;
          return true;
        }
        if (type.uintVector) {
          *out = type.width == 2 ? SLType::Uint2 : type.width == 3 ? SLType::Uint3 : SLType::Uint4;
          return true;
        }
        if (type.boolVector) {
          *out = type.width == 2 ? SLType::Bool2 : type.width == 3 ? SLType::Bool3 : SLType::Bool4;
          return true;
        }
        *out = type.width == 2 ? SLType::Float2 : type.width == 3 ? SLType::Float3 : SLType::Float4;
        return true;
      case TypeRef::Kind::Matrix:
        *out = type.width == 2   ? SLType::Float2x2
               : type.width == 3 ? SLType::Float3x3
                                 : SLType::Float4x4;
        return true;
      case TypeRef::Kind::Sampler2D:
        *out = SLType::Texture2DSampler;
        return true;
      case TypeRef::Kind::SamplerRect:
        *out = SLType::Texture2DRectSampler;
        return true;
      case TypeRef::Kind::SamplerExternal:
        *out = SLType::TextureExternalSampler;
        return true;
      case TypeRef::Kind::Uint:
        *out = SLType::Uint;
        return true;
      case TypeRef::Kind::Bool:
        *out = SLType::Bool;
        return true;
      case TypeRef::Kind::Struct:
        return fail(0, 0, "a struct (" + type.name + ") is lowered field by field, not as a value");
      case TypeRef::Kind::Void:
        return fail(0, 0, "void is not a value type");
    }
    return false;
  }

  SLType typeOf(ValueID value) const {
    return value == INVALID_VALUE_ID ? SLType::Void : builder->IR().values[value].type;
  }

  // ── Declarations ──────────────────────────────────────────────────────────────────────────────

  void indexDeclarations() {
    for (const auto& declaration : module->structs) {
      structs[declaration.name] = &declaration;
    }
    for (const auto& function : module->functions) {
      functions[function.name] = &function;
    }
  }

  static std::string RootName(const Expr& expr, std::string* path) {
    const Expr* current = &expr;
    while (current->kind == ExprKind::Swizzle || current->kind == ExprKind::Index) {
      if (path != nullptr) {
        *path = (current->kind == ExprKind::Swizzle ? "." + current->name : "[]") +
                (path->empty() ? "" : *path);
      }
      current = current->args[0].get();
    }
    return current->kind == ExprKind::Identifier ? current->name : std::string();
  }

  void recordAssigned(const Expr& expr) {
    std::string path = {};
    const auto root = RootName(expr, &path);
    if (root.empty()) {
      return;
    }
    assignedRoots.insert(root);
    if (!path.empty()) {
      assignedPaths.insert(root + path);
    }
  }

  void collectAssigned(const Expr& expr) {
    if (expr.kind == ExprKind::Assign) {
      recordAssigned(*expr.args[0]);
    }
    if (expr.kind == ExprKind::Unary && (expr.name == "++" || expr.name == "--")) {
      recordAssigned(*expr.args[0]);
    }
    for (const auto& argument : expr.args) {
      collectAssigned(*argument);
    }
  }

  void collectAssigned(const Stmt& stmt) {
    if (stmt.expr != nullptr) {
      collectAssigned(*stmt.expr);
    }
    if (stmt.initializer != nullptr) {
      collectAssigned(*stmt.initializer);
    }
    if (stmt.update != nullptr) {
      collectAssigned(*stmt.update);
    }
    if (stmt.init != nullptr) {
      collectAssigned(*stmt.init);
    }
    for (const auto& child : stmt.body) {
      collectAssigned(*child);
    }
    for (const auto& child : stmt.elseBody) {
      collectAssigned(*child);
    }
    for (const auto& group : stmt.cases) {
      for (const auto& child : group.body) {
        collectAssigned(*child);
      }
    }
  }

  void collectAssignedNames() {
    for (const auto& function : module->functions) {
      if (function.body != nullptr) {
        collectAssigned(*function.body);
        collectWrittenBack(*function.body);
      }
    }
  }

  /// Records the names a call writes back into: the arguments it passes for an out or an inout
  /// parameter. Such a name has to be a slot from its declaration, so the write-back never creates
  /// one inside a region the declaration is not in.
  void recordWrittenBack(const Expr& argument) {
    std::string path = {};
    const auto root = RootName(argument, &path);
    if (root.empty()) {
      return;
    }
    writeBackRoots.insert(root);
    if (!path.empty()) {
      writeBackPaths.insert(root + path);
    }
  }

  void collectWrittenBack(const Expr& expr) {
    if (expr.kind == ExprKind::Call) {
      const auto found = functions.find(expr.name);
      if (found != functions.end()) {
        for (size_t index = 0; index < found->second->params.size(); ++index) {
          const auto& parameter = found->second->params[index];
          const bool writesBack =
              parameter.qualifiers.storage == Storage::Out || parameter.qualifiers.inout;
          if (writesBack && index < expr.args.size() && expr.args[index] != nullptr) {
            recordWrittenBack(*expr.args[index]);
          }
        }
      }
    }
    for (const auto& argument : expr.args) {
      if (argument != nullptr) {
        collectWrittenBack(*argument);
      }
    }
  }

  void collectWrittenBack(const Stmt& stmt) {
    if (stmt.expr != nullptr) {
      collectWrittenBack(*stmt.expr);
    }
    if (stmt.initializer != nullptr) {
      collectWrittenBack(*stmt.initializer);
    }
    if (stmt.update != nullptr) {
      collectWrittenBack(*stmt.update);
    }
    if (stmt.init != nullptr) {
      collectWrittenBack(*stmt.init);
    }
    for (const auto& child : stmt.body) {
      collectWrittenBack(*child);
    }
    for (const auto& child : stmt.elseBody) {
      collectWrittenBack(*child);
    }
    for (const auto& group : stmt.cases) {
      if (group.label != nullptr) {
        collectWrittenBack(*group.label);
      }
      for (const auto& child : group.body) {
        collectWrittenBack(*child);
      }
    }
  }

  bool isWrittenBack(const std::string& name) const {
    if (writeBackRoots.count(name) > 0 || writeBackPaths.count(name) > 0) {
      return true;
    }
    // A member is written back whenever its root is: a call that takes the whole struct writes
    // every field.
    const auto dot = name.find('.');
    return dot != std::string::npos && writeBackRoots.count(name.substr(0, dot)) > 0;
  }

  bool isAssigned(const std::string& name, const std::string& field = {}) const {
    if (assignedRoots.count(name) > 0) {
      return true;
    }
    // A struct field reaches this check with its whole path in the name, while an assignment
    // records the root it writes through. The root being assigned covers every field, and a
    // field written on its own is recorded under its path.
    const auto dot = name.find('.');
    if (dot != std::string::npos && assignedRoots.count(name.substr(0, dot)) > 0) {
      return true;
    }
    if (assignedPaths.count(name) > 0) {
      return true;
    }
    return !field.empty() && assignedPaths.count(name + "." + field) > 0;
  }

  void pushScope() {
    scopes.emplace_back();
  }

  void popScope() {
    scopes.pop_back();
  }

  Binding* find(const std::string& name) {
    for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope) {
      const auto found = scope->find(name);
      if (found != scope->end()) {
        return &found->second;
      }
    }
    return nullptr;
  }

  void bind(const std::string& name, Binding binding) {
    scopes.back()[name] = std::move(binding);
  }

  // ── Constants ─────────────────────────────────────────────────────────────────────────────────

  bool evalConstant(const Expr& expr, double* value) {
    switch (expr.kind) {
      case ExprKind::IntLiteral:
        *value = static_cast<double>(expr.intValue);
        return true;
      case ExprKind::FloatLiteral:
        *value = expr.floatValue;
        return true;
      case ExprKind::Identifier: {
        const auto found = constantValues.find(expr.name);
        if (found == constantValues.end()) {
          return false;
        }
        *value = found->second;
        return true;
      }
      case ExprKind::Unary: {
        double operand = 0;
        if (!evalConstant(*expr.args[0], &operand)) {
          return false;
        }
        if (expr.name == "-") {
          *value = -operand;
          return true;
        }
        if (expr.name == "+") {
          *value = operand;
          return true;
        }
        return false;
      }
      case ExprKind::Binary: {
        double left = 0;
        double right = 0;
        if (!evalConstant(*expr.args[0], &left) || !evalConstant(*expr.args[1], &right)) {
          return false;
        }
        if (expr.name == "+") {
          *value = left + right;
        } else if (expr.name == "-") {
          *value = left - right;
        } else if (expr.name == "*") {
          *value = left * right;
        } else if (expr.name == "/") {
          if (right == 0) {
            return false;
          }
          *value = left / right;
        } else {
          return false;
        }
        return true;
      }
      default:
        return false;
    }
  }

  bool evalConstantInt(const Expr& expr, int32_t* value) {
    double number = 0;
    if (!evalConstant(expr, &number)) {
      return false;
    }
    if (number != std::floor(number)) {
      return false;
    }
    *value = static_cast<int32_t>(number);
    return true;
  }

  ValueID floatConstant(double value) {
    return builder->CreateConstant(static_cast<float>(value), Precision::High);
  }

  ValueID intConstant(int32_t value) {
    return builder->CreateIntConstant(value);
  }

  ValueID zeroOf(SLType type) {
    // The zero of a type is its scalar zero, splated when the type is a vector.
    const auto scalar = VectorTypeOf(FamilyOf(type), 1);
    if (SLTypeComponentCount(type) <= 1) {
      return zeroConstant(type);
    }
    std::vector<ValueID> zeros(SLTypeComponentCount(type), zeroConstant(scalar));
    return builder->CreateConstruct(type, zeros);
  }

  // ── Interface ─────────────────────────────────────────────────────────────────────────────────

  struct VaryingDecl {
    std::string base = {};
    uint32_t index = 0;
    bool isArray = false;
    TypeRef type = {};
    bool flat = false;
  };

  bool declareInterface() {
    std::vector<VaryingDecl> varyings = {};
    std::vector<const GlobalVar*> uniforms = {};
    for (const auto& global : module->globals) {
      const auto& qualifiers = global.qualifiers;
      if (qualifiers.storage == Storage::Uniform) {
        if (global.type.isSampler()) {
          SLType samplerType = SLType::Void;
          if (!toSLType(global.type, &samplerType)) {
            return false;
          }
          const auto count = global.arrayCount == 0 ? 1u : global.arrayCount;
          Binding binding = {};
          binding.type = samplerType;
          binding.kind = count == 1 ? Binding::Kind::Value : Binding::Kind::SamplerArray;
          for (uint32_t index = 0; index < count; ++index) {
            SamplerIR sampler = {};
            // A sampler array declares one sampler per element, named the way an array varying's
            // elements are.
            sampler.name = count == 1 ? global.name : global.name + "_" + std::to_string(index);
            sampler.type = samplerType;
            sampler.binding = index;
            const auto value = builder->AddSampler(std::move(sampler));
            if (value == INVALID_VALUE_ID) {
              return fail(global.line, global.column,
                          "the sampler '" + sampler.name + "' could not be declared");
            }
            if (count == 1) {
              binding.value = value;
              binding.kind = Binding::Kind::Value;
            } else {
              binding.elements.push_back(value);
            }
          }
          bind(global.name, std::move(binding));
          continue;
        }
        uniforms.push_back(&global);
        continue;
      }
      if (stage == ShaderStage::Vertex && qualifiers.storage == Storage::In) {
        AttributeIR attribute = {};
        attribute.name = global.name;
        if (!interfaceSLType(global.type, &attribute.type)) {
          return false;
        }
        attribute.precision = Precision::High;
        const auto value = builder->AddAttribute(std::move(attribute));
        if (value == INVALID_VALUE_ID) {
          return fail(global.line, global.column,
                      "the attribute '" + global.name + "' could not be declared");
        }
        Binding binding = {};
        binding.kind = Binding::Kind::Value;
        binding.value = value;
        binding.type = builder->IR().interface.attributes.back().type;
        bind(global.name, std::move(binding));
        continue;
      }
      const bool isVarying = (stage == ShaderStage::Vertex && qualifiers.storage == Storage::Out) ||
                             (stage == ShaderStage::Fragment && qualifiers.storage == Storage::In);
      if (isVarying) {
        const auto count = global.arrayCount == 0 ? 1u : global.arrayCount;
        for (uint32_t index = 0; index < count; ++index) {
          VaryingDecl declaration = {};
          declaration.base = global.name;
          declaration.index = index;
          declaration.isArray = global.arrayCount != 0;
          declaration.type = global.type;
          declaration.flat = qualifiers.flat;
          varyings.push_back(std::move(declaration));
        }
        continue;
      }
      if (stage == ShaderStage::Fragment && qualifiers.storage == Storage::Out) {
        if (colorOutputName.empty()) {
          colorOutputName = global.name;
        }
        continue;
      }
    }
    if (!module->blocks.empty() && module->blocks.size() > 1) {
      return fail(module->blocks[1].line, module->blocks[1].column,
                  "the runtime front end lowers one uniform block per stage; merge the blocks or "
                  "keep one block in this stage");
    }
    for (const auto& block : module->blocks) {
      // The block prints under the name the shader declared, so the module and the pipeline agree
      // on it. A block without members declares nothing the backends would print.
      if (!block.members.empty()) {
        builder->NameUniformBlock(stage, block.name);
      }
      for (const auto& member : block.members) {
        uniforms.push_back(&member);
      }
    }
    // The varyings are located by sorted name, so both stages pair up without knowing each other's
    // declaration order: that is the rule the runtime translator this front end replaces followed.
    std::sort(varyings.begin(), varyings.end(),
              [](const VaryingDecl& left, const VaryingDecl& right) {
                if (left.base != right.base) {
                  return left.base < right.base;
                }
                return left.index < right.index;
              });
    std::unordered_map<std::string, Binding> arrayBindings = {};
    for (const auto& declaration : varyings) {
      VaryingIR varying = {};
      varying.name = declaration.isArray
                         ? declaration.base + "_" + std::to_string(declaration.index)
                         : declaration.base;
      if (!interfaceSLType(declaration.type, &varying.type)) {
        return false;
      }
      varying.precision = Precision::High;
      varying.flat = declaration.flat;
      const auto value = builder->AddVarying(std::move(varying));
      if (value == INVALID_VALUE_ID) {
        return fail(0, 0, "the varying '" + declaration.base + "' could not be declared");
      }
      if (declaration.isArray) {
        auto& binding = arrayBindings[declaration.base];
        binding.kind = Binding::Kind::ArrayVarying;
        binding.type = builder->IR().interface.varyings.back().type;
        binding.varying = true;
        binding.elements.push_back(value);
        continue;
      }
      Binding binding = {};
      binding.kind = Binding::Kind::Value;
      binding.value = value;
      binding.type = builder->IR().interface.varyings.back().type;
      binding.varying = true;
      bind(declaration.base, std::move(binding));
    }
    for (auto& entry : arrayBindings) {
      bind(entry.first, std::move(entry.second));
    }
    uint32_t uniformCursor = 0;
    uint32_t padCount = 0;
    for (const auto* uniform : uniforms) {
      if (uniform->type.kind == TypeRef::Kind::Struct) {
        if (!declareBlockStruct(*uniform, &uniformCursor, &padCount)) {
          return false;
        }
        continue;
      }
      UniformIR declaration = {};
      declaration.name = uniform->name;
      if (!interfaceSLType(uniform->type, &declaration.type)) {
        return false;
      }
      declaration.precision = Precision::High;
      declaration.stage = stage;
      declaration.count = uniform->arrayCount == 0 ? 1u : uniform->arrayCount;
      const auto layout = Std140LayoutOf(declaration.type);
      const uint32_t elementAlignment = layout.alignment == 0 ? 1u : layout.alignment;
      const uint32_t alignment =
          declaration.count > 1 ? std::max<uint32_t>(elementAlignment, 16u) : elementAlignment;
      uniformCursor = roundUpTo(uniformCursor, alignment);
      uniformCursor += declaration.count > 1 ? layout.arrayStride * declaration.count : layout.size;
      const auto value = builder->AddUniform(std::move(declaration));
      if (value == INVALID_VALUE_ID) {
        return fail(uniform->line, uniform->column,
                    "the uniform '" + uniform->name + "' could not be declared");
      }
      Binding binding = {};
      binding.kind = Binding::Kind::Value;
      binding.value = value;
      binding.type = builder->IR().interface.uniforms.back().type;
      binding.uniformArray = uniform->arrayCount != 0;
      bind(uniform->name, std::move(binding));
    }
    return true;
  }

  static uint32_t roundUpTo(uint32_t value, uint32_t alignment) {
    return alignment == 0 ? value : (value + alignment - 1) / alignment * alignment;
  }

  /// The std140 measure of one type: its alignment and the bytes an element takes.
  struct Std140Measure {
    uint32_t alignment = 1;
    uint32_t size = 0;
  };

  bool measureStd140(const TypeRef& type, uint32_t count, Std140Measure* out) {
    if (type.kind == TypeRef::Kind::Struct) {
      const auto found = structs.find(type.name);
      if (found == structs.end()) {
        return fail(0, 0, "the struct '" + type.name + "' is not declared");
      }
      uint32_t alignment = 16;
      uint32_t offset = 0;
      for (const auto& field : found->second->fields) {
        Std140Measure child = {};
        if (!measureStd140(field.type, field.arrayCount, &child)) {
          return false;
        }
        alignment = std::max(alignment, child.alignment);
        offset = roundUpTo(offset, child.alignment);
        offset += child.size;
      }
      const auto base = roundUpTo(alignment, 16);
      // An array of structs strides by the struct's rounded size, which is already a multiple of
      // sixteen because the struct aligns to sixteen.
      const uint32_t elements = count == 0 ? 1u : count;
      *out = {base, roundUpTo(offset, base) * elements};
      return true;
    }
    SLType slType = SLType::Void;
    if (!interfaceSLType(type, &slType)) {
      return false;
    }
    const auto layout = Std140LayoutOf(slType);
    if (layout.size == 0) {
      return fail(0, 0, "the uniform member has a type that cannot be in a block");
    }
    const uint32_t fields = count == 0 ? 1u : count;
    const uint32_t alignment =
        fields > 1 ? std::max<uint32_t>(layout.alignment, 16u) : layout.alignment;
    const uint32_t size = fields > 1 ? layout.arrayStride * fields : layout.size;
    *out = {alignment, size};
    return true;
  }

  /// Pads the block with float members up to the byte the next member stands at.
  bool padUniformsTo(uint32_t* cursor, uint32_t target, uint32_t* padCount) {
    if (target % 4 != 0 || *cursor % 4 != 0) {
      return fail(0, 0, "a uniform member is not four-byte aligned");
    }
    while (*cursor < target) {
      UniformIR pad = {};
      pad.name = "_tgfxPad" + std::to_string((*padCount)++);
      pad.type = SLType::Float;
      pad.count = 1;
      pad.precision = Precision::High;
      pad.stage = stage;
      if (builder->AddUniform(std::move(pad)) == INVALID_VALUE_ID) {
        return fail(0, 0, "the uniform block padding could not be declared");
      }
      *cursor += 4;
    }
    return *cursor == target;
  }

  /// Lowers one field of a struct member in a block: a nested struct recurses, a leaf becomes one
  /// uniform named after its path, and the block is padded so the next leaf lands on its offset.
  bool declareStructLeaves(const TypeRef& type, uint32_t count, const std::string& name,
                           uint32_t offset, uint32_t* cursor, uint32_t* padCount, Binding* out) {
    if (type.kind == TypeRef::Kind::Struct) {
      const auto found = structs.find(type.name);
      if (found == structs.end()) {
        return fail(0, 0, "the struct '" + type.name + "' is not declared");
      }
      out->kind = Binding::Kind::Struct;
      out->declaration = found->second;
      out->fields.resize(found->second->fields.size());
      return declareStructLeavesOf(*found->second, name, offset, cursor, padCount, out);
    }
    if (!padUniformsTo(cursor, offset, padCount)) {
      return fail(0, 0, "the uniform member does not fit its block offset");
    }
    SLType slType = SLType::Void;
    if (!interfaceSLType(type, &slType)) {
      return false;
    }
    UniformIR declaration = {};
    declaration.name = name;
    declaration.type = slType;
    declaration.count = count == 0 ? 1u : count;
    declaration.precision = Precision::High;
    declaration.stage = stage;
    const auto layout = Std140LayoutOf(slType);
    const auto value = builder->AddUniform(std::move(declaration));
    if (value == INVALID_VALUE_ID) {
      return fail(0, 0, "the uniform '" + name + "' could not be declared");
    }
    *cursor = offset + (count > 1 ? layout.arrayStride * count : layout.size);
    out->kind = Binding::Kind::Value;
    out->value = value;
    out->type = slType;
    out->uniformArray = count != 0;
    return true;
  }

  bool declareStructLeavesOf(const StructDecl& declaration, const std::string& name, uint32_t base,
                             uint32_t* cursor, uint32_t* padCount, Binding* out) {
    uint32_t offset = base;
    for (size_t index = 0; index < declaration.fields.size(); ++index) {
      const auto& field = declaration.fields[index];
      Std140Measure child = {};
      if (!measureStd140(field.type, field.arrayCount, &child)) {
        return false;
      }
      offset = roundUpTo(offset, child.alignment);
      if (!declareStructLeaves(field.type, field.arrayCount, name + "_" + field.name, offset,
                               cursor, padCount, &out->fields[index])) {
        return false;
      }
      offset += child.size;
    }
    return true;
  }

  /// A struct member of the uniform block is flattened into one leaf per field, laid out by the
  /// std140 rules and padded with plain floats so every shell's sequential layout lands on the
  /// offsets the IR holds.
  bool declareBlockStruct(const GlobalVar& member, uint32_t* cursor, uint32_t* padCount) {
    Std140Measure measure = {};
    if (!measureStd140(member.type, member.arrayCount, &measure)) {
      return false;
    }
    const uint32_t base = roundUpTo(*cursor, measure.alignment);
    if (!padUniformsTo(cursor, base, padCount)) {
      return fail(member.line, member.column, "the uniform block padding could not be placed");
    }
    Binding binding = {};
    if (member.arrayCount != 0) {
      // An array of structs in a block flattens element by element: each element's fields become
      // members of their own, named after the element, and the binding indexes them by a constant.
      Std140Measure element = {};
      if (!measureStd140(member.type, 0, &element)) {
        return false;
      }
      binding.kind = Binding::Kind::LocalArray;
      binding.type = SLType::Void;
      for (uint32_t index = 0; index < member.arrayCount; ++index) {
        Binding elementBinding = {};
        if (!declareStructLeaves(member.type, 0, member.name + "_" + std::to_string(index),
                                 base + index * element.size, cursor, padCount, &elementBinding)) {
          return false;
        }
        binding.items.push_back(std::move(elementBinding));
      }
    } else if (!declareStructLeaves(member.type, 0, member.name, base, cursor, padCount,
                                    &binding)) {
      return false;
    }
    if (!padUniformsTo(cursor, base + measure.size, padCount)) {
      return fail(member.line, member.column, "the uniform block padding could not be placed");
    }
    *cursor = base + measure.size;
    bind(member.name, std::move(binding));
    return true;
  }

  bool declareGlobals() {
    for (const auto& global : module->globals) {
      const auto storage = global.qualifiers.storage;
      if (storage == Storage::In || storage == Storage::Out || storage == Storage::Uniform) {
        continue;
      }
      if (global.arrayCount != 0) {
        return fail(global.line, global.column,
                    "a global array ('" + global.name +
                        "') is not supported; declare it inside a "
                        "uniform block");
      }
      double constant = 0;
      if (global.initializer != nullptr && evalConstant(*global.initializer, &constant)) {
        constantValues[global.name] = constant;
      }
      Binding binding = {};
      if (!makeBinding(global.type, global.name, global.initializer.get(), {}, &binding)) {
        return false;
      }
      bind(global.name, std::move(binding));
    }
    return true;
  }

  /// Builds the binding one declared variable resolves to: a value when the name is never assigned
  /// again, a slot when it is, and a field list for a struct.
  /// Seeds a declared binding from the value of another binding of the same shape: a struct
  /// recurses field by field, and a leaf takes the source's current value into a slot of its own
  /// when the name is assigned later, so the two never share storage.
  bool seedBindingFromValue(const Binding& source, const TypeRef& type, const std::string& name,
                            Binding* out) {
    if (type.kind == TypeRef::Kind::Struct) {
      const auto found = structs.find(type.name);
      if (found == structs.end() || source.kind != Binding::Kind::Struct ||
          source.declaration != found->second) {
        return fail(0, 0, "'" + name + "' is not initialized from a struct of its type");
      }
      out->kind = Binding::Kind::Struct;
      out->declaration = found->second;
      out->fields.resize(found->second->fields.size());
      for (size_t index = 0; index < found->second->fields.size(); ++index) {
        const auto& field = found->second->fields[index];
        if (!seedBindingFromValue(source.fields[index], field.type, name + "." + field.name,
                                  &out->fields[index])) {
          return false;
        }
      }
      return true;
    }
    SLType slType = SLType::Void;
    if (!toSLType(type, &slType)) {
      return false;
    }
    ValueID value = INVALID_VALUE_ID;
    if (source.kind == Binding::Kind::Slot) {
      value = builder->ReadSlot(source.slot);
    } else if (source.kind == Binding::Kind::Value) {
      value = source.value;
    } else {
      return fail(0, 0, "'" + name + "' is not initialized from a value");
    }
    if (value == INVALID_VALUE_ID || !coerce(value, slType, &value)) {
      return fail(0, 0, "'" + name + "' could not take the value it is initialized from");
    }
    out->type = slType;
    if (isAssigned(name) || isWrittenBack(name)) {
      const auto slot = builder->CreateSlot(slType, name);
      if (slot == 0) {
        return fail(0, 0, "'" + name + "' could not be stored" + builderReason());
      }
      AssignWholeSlot(slot, slType, value);
      out->kind = Binding::Kind::Slot;
      out->slot = slot;
      return true;
    }
    out->kind = Binding::Kind::Value;
    out->value = value;
    return true;
  }

  bool makeBinding(const TypeRef& type, const std::string& name, const Expr* initializer,
                   const std::vector<Binding>* initialFields, Binding* out) {
    if (type.kind == TypeRef::Kind::Struct) {
      const auto found = structs.find(type.name);
      if (found == structs.end()) {
        return fail(0, 0, "the struct '" + type.name + "' is not declared");
      }
      if (initializer != nullptr && initializer->kind == ExprKind::Call &&
          initialFields == nullptr) {
        std::vector<Binding> fields = {};
        if (!buildStructBinding(*initializer, &fields)) {
          return fail(0, 0, "the initializer of '" + name + "' is not a struct value");
        }
        out->kind = Binding::Kind::Struct;
        out->declaration = found->second;
        out->fields = std::move(fields);
        return true;
      }
      if (initializer != nullptr && initializer->kind != ExprKind::Construct &&
          initialFields == nullptr) {
        // A struct declared from another struct: its fields take that value's, each into storage
        // of its own, so a later write never reaches back into the struct it was read from.
        const auto source = resolveMemberPath(*initializer);
        if (source.binding == nullptr || source.binding->kind != Binding::Kind::Struct) {
          return fail(0, 0, "the initializer of '" + name + "' is not a struct value");
        }
        if (source.binding->declaration != found->second) {
          return fail(0, 0, "the initializer of '" + name + "' is a struct of another type");
        }
        return seedBindingFromValue(*source.binding, type, name, out);
      }
      out->kind = Binding::Kind::Struct;
      out->declaration = found->second;
      out->fields.resize(found->second->fields.size());
      for (size_t index = 0; index < found->second->fields.size(); ++index) {
        const auto& field = found->second->fields[index];
        const Expr* fieldInitializer = nullptr;
        if (initialFields != nullptr && index < initialFields->size()) {
          out->fields[index] = (*initialFields)[index];
          continue;
        }
        if (initializer != nullptr && initializer->kind == ExprKind::Construct &&
            index < initializer->args.size()) {
          fieldInitializer = initializer->args[index].get();
        }
        if (!makeBinding(field.type, name + "." + field.name, fieldInitializer, {},
                         &out->fields[index])) {
          return false;
        }
      }
      return true;
    }
    SLType slType = SLType::Void;
    if (!toSLType(type, &slType)) {
      return false;
    }
    out->type = slType;
    const bool writtenBack = isWrittenBack(name);
    if (!isAssigned(name)) {
      ValueID value = INVALID_VALUE_ID;
      if (initializer == nullptr) {
        if (!writtenBack) {
          return fail(0, 0, "'" + name + "' is read before it is assigned");
        }
        // An out or inout argument declared without a value starts at zero, which the parameter
        // overwrites before anything reads it.
        value = zeroConstant(slType);
      } else {
        if (!buildValue(*initializer, &value)) {
          return false;
        }
      }
      if (!coerce(value, slType, &value)) {
        return false;
      }
      if (writtenBack) {
        out->kind = Binding::Kind::Slot;
        out->slot = builder->CreateSlot(slType, name);
        if (out->slot == 0) {
          return fail(0, 0, "'" + name + "' could not be stored" + builderReason());
        }
        AssignWholeSlot(out->slot, slType, value);
        return true;
      }
      out->kind = Binding::Kind::Value;
      out->value = value;
      return true;
    }
    if (type.isSampler() || SLTypeInfoOf(slType).dimension != 0) {
      return fail(0, 0,
                  "'" + name + "' is assigned after its declaration, and a " + type.spelling() +
                      " has no mutable IR form; compute it once");
    }
    out->kind = Binding::Kind::Slot;
    out->slot = builder->CreateSlot(slType, name);
    if (initializer != nullptr) {
      ValueID value = INVALID_VALUE_ID;
      if (!buildValue(*initializer, &value)) {
        return false;
      }
      if (!coerce(value, slType, &value)) {
        return false;
      }
      AssignWholeSlot(out->slot, slType, value);
    } else {
      // A variable declared without a value starts at zero: the language leaves it undefined, and
      // a shader that writes it component by component (`v.xy = ...; v.zw = ...;`) reads a slot
      // whose other components are defined.
      AssignWholeSlot(out->slot, slType, zeroOf(slType));
    }
    return true;
  }

  // ── Statements ────────────────────────────────────────────────────────────────────────────────

  bool lowerFunctionBody(const FunctionDecl& function, const std::vector<const Expr*>& arguments,
                         ValueID* result) {
    const auto savedReturnFlag = returnFlag;
    const auto savedReturnSlot = returnSlot;
    const auto savedReturnType = returnType;
    const auto savedHasReturnValue = hasReturnValue;
    const auto savedReturnStruct = returnStruct;
    const auto savedReturnFieldSlots = returnFieldSlots;
    returnStruct = nullptr;
    returnFieldSlots.clear();
    Binding* const requestedResult = structResult;
    structResult = nullptr;
    returnFlag = builder->CreateSlot(SLType::Float, function.name + "_returned");
    builder->AssignSlot(returnFlag, floatConstant(0));
    hasReturnValue = function.returnType.kind != TypeRef::Kind::Void;
    returnType = SLType::Void;
    if (hasReturnValue && function.returnType.kind == TypeRef::Kind::Struct) {
      // A struct comes back one slot per field: the language returns it by value, and the IR has
      // no struct value, so each return fills the fields and the caller reads them.
      const auto found = structs.find(function.returnType.name);
      if (found == structs.end()) {
        return fail(function.line, function.column,
                    "the struct '" + function.returnType.name + "' is not declared");
      }
      returnStruct = found->second;
      hasReturnValue = false;
      for (const auto& field : returnStruct->fields) {
        if (field.type.kind == TypeRef::Kind::Struct || field.arrayCount != 0) {
          return fail(function.line, function.column,
                      "a function returns a struct whose fields are plain values, not '" +
                          field.name + "'");
        }
        SLType fieldType = SLType::Void;
        if (!toSLType(field.type, &fieldType)) {
          return false;
        }
        const auto slot = builder->CreateSlot(fieldType, function.name + "_result_" + field.name);
        if (slot == 0) {
          return fail(
              function.line, function.column,
              "the result of '" + function.name + "' could not be stored" + builderReason());
        }
        AssignWholeSlot(slot, fieldType, zeroOf(fieldType));
        returnFieldSlots.push_back(slot);
      }
    } else if (hasReturnValue) {
      if (!toSLType(function.returnType, &returnType)) {
        return false;
      }
      returnSlot = builder->CreateSlot(returnType, function.name + "_result");
      if (returnSlot != 0) {
        // A function with an early return writes its result inside a branch; the slot starts at
        // zero so the value after the branch is defined whichever way the branch went.
        AssignWholeSlot(returnSlot, returnType, zeroOf(returnType));
      }
    }
    pushScope();
    struct WriteBack {
      const GlobalVar* parameter = nullptr;
      Binding* target = nullptr;
      const Expr* argument = nullptr;
    };
    std::vector<WriteBack> writeBacks = {};
    for (size_t index = 0; index < function.params.size(); ++index) {
      const auto& parameter = function.params[index];
      Binding binding = {};
      const Expr* argument = index < arguments.size() ? arguments[index] : nullptr;
      const bool writesBack =
          parameter.qualifiers.storage == Storage::Out || parameter.qualifiers.inout;
      if (writesBack) {
        // The argument becomes writable before anything reads it, so the body and the caller see
        // one place.
        const auto target = argument != nullptr ? resolveMemberPath(*argument) : MemberPath{};
        if (target.binding == nullptr || !promoteToSlot(target.binding, *argument)) {
          return fail(
              parameter.line, parameter.column,
              "the argument for '" + parameter.name + "' is not a variable that can be written");
        }
        writeBacks.push_back({&parameter, target.binding, argument});
      }
      if (parameter.type.kind == TypeRef::Kind::Struct) {
        if (parameter.qualifiers.storage == Storage::Out) {
          return fail(parameter.line, parameter.column,
                      "an out parameter of a struct type has no entry value; write it inout");
        }
        std::vector<Binding> fields = {};
        if (argument == nullptr || !buildStructBinding(*argument, &fields)) {
          return fail(parameter.line, parameter.column,
                      "the argument for '" + parameter.name + "' is not a struct value");
        }
        if (!makeBinding(parameter.type, parameter.name, nullptr, &fields, &binding)) {
          return false;
        }
      } else {
        if (argument == nullptr) {
          return fail(parameter.line, parameter.column,
                      "the call passes no argument for '" + parameter.name + "'");
        }
        if (!writesBack) {
          if (!makeBinding(parameter.type, parameter.name, argument, {}, &binding)) {
            return false;
          }
        } else {
          // An out or inout parameter lives in a slot of its own, so the body reads and writes one
          // place. The slot starts as the argument's value for inout and as zero for out, which
          // the language leaves undefined and every later write sets anyway.
          SLType type = SLType::Void;
          if (!toSLType(parameter.type, &type)) {
            return false;
          }
          ValueID initial = INVALID_VALUE_ID;
          if (parameter.qualifiers.inout) {
            if (!buildValue(*argument, &initial) || !coerce(initial, type, &initial)) {
              return false;
            }
          } else {
            initial = FamilyOf(type) == TypeFamily::Int ? intConstant(0) : floatConstant(0);
            if (!coerce(initial, type, &initial)) {
              return false;
            }
          }
          const auto slot = builder->CreateSlot(type, parameter.name);
          if (slot == 0) {
            return fail(
                parameter.line, parameter.column,
                "the parameter '" + parameter.name + "' could not be stored" + builderReason());
          }
          AssignWholeSlot(slot, type, initial);
          binding.kind = Binding::Kind::Slot;
          binding.slot = slot;
          binding.type = type;
        }
      }
      bind(parameter.name, std::move(binding));
    }
    if (!lowerStatements(function.body->body)) {
      return false;
    }
    // The parameter the body wrote goes back into the argument it was passed for.
    for (const auto& writeBack : writeBacks) {
      const auto* source = find(writeBack.parameter->name);
      if (source == nullptr || !copyBinding(*writeBack.target, *source, *writeBack.argument)) {
        return false;
      }
    }
    popScope();
    if (returnStruct != nullptr && requestedResult != nullptr) {
      requestedResult->kind = Binding::Kind::Struct;
      requestedResult->declaration = returnStruct;
      requestedResult->fields.resize(returnStruct->fields.size());
      for (size_t index = 0; index < returnStruct->fields.size(); ++index) {
        SLType fieldType = SLType::Void;
        if (!toSLType(returnStruct->fields[index].type, &fieldType)) {
          return false;
        }
        requestedResult->fields[index].kind = Binding::Kind::Slot;
        requestedResult->fields[index].slot = returnFieldSlots[index];
        requestedResult->fields[index].type = fieldType;
      }
    }
    if (result != nullptr) {
      *result = hasReturnValue ? builder->ReadSlot(returnSlot) : INVALID_VALUE_ID;
      if (hasReturnValue && *result == INVALID_VALUE_ID) {
        return fail(function.line, function.column,
                    "the function '" + function.name + "' never returns a value");
      }
    }
    returnFlag = savedReturnFlag;
    returnSlot = savedReturnSlot;
    returnType = savedReturnType;
    hasReturnValue = savedHasReturnValue;
    returnStruct = savedReturnStruct;
    returnFieldSlots = savedReturnFieldSlots;
    return true;
  }

  static bool anyMayExit(const std::vector<StmtPtr>& list) {
    for (const auto& statement : list) {
      if (statementMayExit(*statement)) {
        return true;
      }
    }
    return false;
  }

  static bool statementMayExit(const Stmt& stmt) {
    switch (stmt.kind) {
      case StmtKind::Return:
      case StmtKind::Break:
      case StmtKind::Continue:
        return true;
      case StmtKind::If:
        return anyMayExit(stmt.body) || anyMayExit(stmt.elseBody);
      case StmtKind::Block:
      case StmtKind::For:
      case StmtKind::Do:
        return anyMayExit(stmt.body);
      case StmtKind::Switch:
        for (const auto& group : stmt.cases) {
          if (anyMayExit(group.body)) {
            return true;
          }
        }
        return false;
      default:
        return false;
    }
  }

  bool lowerStatements(const std::vector<StmtPtr>& list) {
    std::vector<const Stmt*> statements = {};
    statements.reserve(list.size());
    for (const auto& statement : list) {
      statements.push_back(statement.get());
    }
    return lowerStatementList(statements);
  }

  bool lowerStatementList(const std::vector<const Stmt*>& statements) {
    for (size_t index = 0; index < statements.size(); ++index) {
      const Stmt& statement = *statements[index];
      const bool mayExit = statementMayExit(statement);
      if (!lowerStatement(statement)) {
        return false;
      }
      if (!mayExit || index + 1 >= statements.size()) {
        continue;
      }
      // The rest of the block runs only when no exit fired, so an early return, break or continue
      // keeps the statements after it from reading values the skipped path never defined.
      Test exited = {};
      if (!exitTest(&exited)) {
        return false;
      }
      Test guard = {};
      if (!negate(exited, &guard)) {
        return false;
      }
      ProgramIRBuilder::IfScope scope(builder, guard.op, guard.left, guard.right);
      if (!scope.opened()) {
        return failStmt(statement, "the exit guard could not open" + builderReason());
      }
      std::vector<const Stmt*> rest(statements.begin() + static_cast<long>(index) + 1,
                                    statements.end());
      return lowerStatementList(rest);
    }
    return true;
  }

  bool exitTest(Test* out) {
    ValueID mask = INVALID_VALUE_ID;
    const auto add = [&](uint32_t slot) {
      const auto value = builder->ReadSlot(slot);
      mask = mask == INVALID_VALUE_ID ? value : builder->CreateBinary(IRBinaryOp::Add, mask, value);
    };
    if (returnFlag != 0) {
      add(returnFlag);
    }
    if (!loopStack.empty()) {
      add(loopStack.back().breakFlag);
      add(loopStack.back().continueFlag);
    }
    if (!switchBreaks.empty()) {
      add(switchBreaks.back());
    }
    if (mask == INVALID_VALUE_ID) {
      mask = floatConstant(0);
    }
    out->op = IRConditionOp::GreaterThanZero;
    out->left = mask;
    out->right = INVALID_VALUE_ID;
    return true;
  }

  bool negate(const Test& test, Test* out) {
    switch (test.op) {
      case IRConditionOp::Equal:
        out->op = IRConditionOp::NotEqual;
        out->left = test.left;
        out->right = test.right;
        return true;
      case IRConditionOp::NotEqual:
        out->op = IRConditionOp::Equal;
        out->left = test.left;
        out->right = test.right;
        return true;
      case IRConditionOp::LessEqual: {
        const auto difference = builder->CreateBinary(IRBinaryOp::Sub, test.left, test.right);
        if (difference == INVALID_VALUE_ID) {
          return false;
        }
        out->op = IRConditionOp::GreaterThanZero;
        out->left = difference;
        out->right = INVALID_VALUE_ID;
        return true;
      }
      case IRConditionOp::GreaterThanZero:
        out->op = IRConditionOp::LessEqual;
        out->left = test.left;
        out->right = floatConstant(0);
        return true;
    }
    return false;
  }

  bool lowerStatement(const Stmt& stmt) {
    switch (stmt.kind) {
      case StmtKind::Empty:
        return true;
      case StmtKind::Block:
        pushScope();
        if (!lowerStatements(stmt.body)) {
          return false;
        }
        popScope();
        return true;
      case StmtKind::Declaration:
        if (!stmt.body.empty()) {
          for (const auto& declaration : stmt.body) {
            if (!lowerStatement(*declaration)) {
              return false;
            }
          }
          return true;
        }
        return lowerDeclaration(stmt);
      case StmtKind::If:
        return lowerIf(stmt);
      case StmtKind::For:
        return lowerFor(stmt);
      case StmtKind::Switch:
        return lowerSwitch(stmt);
      case StmtKind::Do:
        return lowerGeneralLoop(stmt, true);
      case StmtKind::Expression:
        return lowerExpressionStatement(stmt);
      case StmtKind::Return: {
        if (stmt.expr != nullptr) {
          if (!hasReturnValue && returnStruct == nullptr) {
            return failStmt(stmt, "a void function returns no value");
          }
          if (returnStruct != nullptr) {
            std::vector<Binding> fields = {};
            if (!buildStructBinding(*stmt.expr, &fields)) {
              return failStmt(stmt, "the returned value is not a struct of the function's type");
            }
            for (size_t index = 0; index < returnFieldSlots.size(); ++index) {
              SLType fieldType = SLType::Void;
              if (!toSLType(returnStruct->fields[index].type, &fieldType)) {
                return false;
              }
              Binding target = {};
              target.kind = Binding::Kind::Slot;
              target.slot = returnFieldSlots[index];
              target.type = fieldType;
              if (!copyBinding(target, fields[index], *stmt.expr)) {
                return false;
              }
            }
          } else {
            ValueID value = INVALID_VALUE_ID;
            if (!buildValue(*stmt.expr, &value) || !coerce(value, returnType, &value)) {
              return false;
            }
            AssignWholeSlot(returnSlot, returnType, value);
          }
        } else if (hasReturnValue) {
          return failStmt(stmt, "a function with a return type must return a value");
        }
        builder->AssignSlot(returnFlag, floatConstant(1));
        return true;
      }
      case StmtKind::Break: {
        if (!switchBreaks.empty()) {
          // A break inside a switch leaves the switch, not the loop around it.
          const auto one = floatConstant(1);
          builder->AssignSlot(switchBreaks.back(), one);
          return true;
        }
        if (loopStack.empty()) {
          return failStmt(stmt, "a break has no open loop to leave");
        }
        const auto one = floatConstant(1);
        builder->CreateBreakWhen(one);
        builder->AssignSlot(loopStack.back().breakFlag, one);
        return true;
      }
      case StmtKind::Continue: {
        if (loopStack.empty()) {
          return failStmt(stmt, "a continue has no open loop to leave");
        }
        builder->AssignSlot(loopStack.back().continueFlag, floatConstant(1));
        return true;
      }
      case StmtKind::Discard: {
        if (stage != ShaderStage::Fragment) {
          return failStmt(stmt, "a discard belongs to the fragment stage");
        }
        builder->CreateDiscardWhen(floatConstant(1));
        return true;
      }
    }
    return failStmt(stmt, "the statement kind is not supported");
  }

  bool lowerDeclaration(const Stmt& stmt) {
    if (stmt.arrayCount != 0) {
      return lowerLocalArray(stmt);
    }
    Binding binding = {};
    if (!makeBinding(stmt.declType, stmt.declName, stmt.initializer.get(), {}, &binding)) {
      return false;
    }
    bind(stmt.declName, std::move(binding));
    return true;
  }

  /// A local array: one slot per element, so a write by a constant index has its own storage.
  /// The elements of an array with no initializer start at zero, which every later write sets.
  bool lowerLocalArray(const Stmt& stmt) {
    SLType type = SLType::Void;
    if (stmt.declType.kind == TypeRef::Kind::Struct) {
      return failStmt(stmt, "a local array of a struct ('" + stmt.declName + "') is not supported");
    }
    if (!toSLType(stmt.declType, &type)) {
      return false;
    }
    if (SLTypeComponentCount(type) == 0) {
      return failStmt(stmt, "a local array holds scalars or vectors ('" + stmt.declName + "')");
    }
    const Expr* constructor = stmt.initializer.get();
    if (constructor != nullptr &&
        (constructor->kind != ExprKind::Construct || constructor->arrayCount != stmt.arrayCount)) {
      return failStmt(stmt, "a local array is initialized by a constructor of its own length");
    }
    if (constructor != nullptr && constructor->args.size() != stmt.arrayCount) {
      return failStmt(stmt, "the array constructor takes " + std::to_string(stmt.arrayCount) +
                                " elements but its operands supply " +
                                std::to_string(constructor->args.size()));
    }
    Binding binding = {};
    binding.kind = Binding::Kind::LocalArray;
    binding.type = type;
    for (uint32_t index = 0; index < stmt.arrayCount; ++index) {
      ValueID initial = zeroConstant(type);
      if (constructor != nullptr) {
        if (!buildValue(*constructor->args[index], &initial) || !coerce(initial, type, &initial)) {
          return false;
        }
      }
      const auto slot =
          builder->CreateSlot(type, stmt.declName + "[" + std::to_string(index) + "]");
      if (slot == 0) {
        return failStmt(stmt,
                        "the array '" + stmt.declName + "' could not be stored" + builderReason());
      }
      AssignWholeSlot(slot, type, initial);
      Binding element = {};
      element.kind = Binding::Kind::Slot;
      element.slot = slot;
      element.type = type;
      binding.items.push_back(std::move(element));
    }
    bind(stmt.declName, std::move(binding));
    return true;
  }

  /// The element a constant index names in a local array, or nullptr when the index is not a
  /// constant inside the array.
  Binding* localArrayElement(const Expr& expr) {
    if (expr.kind != ExprKind::Index || expr.args[0]->kind != ExprKind::Identifier) {
      return nullptr;
    }
    auto* binding = find(expr.args[0]->name);
    int32_t constant = 0;
    if (binding == nullptr || binding->kind != Binding::Kind::LocalArray ||
        !evalConstantInt(*expr.args[1], &constant) || constant < 0 ||
        static_cast<size_t>(constant) >= binding->items.size()) {
      return nullptr;
    }
    return &binding->items[static_cast<size_t>(constant)];
  }

  /// A switch, group by group in source order. A group runs when nothing has run yet and its
  /// label matches the selector, or when the group before it fell through (a run flag of one).
  /// The default group runs when nothing has run and no label matched. A break sets the switch's
  /// own flag, which ends the run so the groups after it skip.
  bool lowerSwitch(const Stmt& stmt) {
    if (stmt.expr == nullptr) {
      return failStmt(stmt, "a switch needs a selector");
    }
    ValueID selector = INVALID_VALUE_ID;
    if (!buildValue(*stmt.expr, &selector)) {
      return false;
    }
    if (typeOf(selector) != SLType::Int) {
      return failStmt(stmt, "a switch selector must be an int (wrap it in int(...))");
    }
    std::vector<ValueID> labels = {};
    labels.reserve(stmt.cases.size());
    ValueID anyLabel = INVALID_VALUE_ID;
    for (const auto& group : stmt.cases) {
      if (group.label == nullptr) {
        labels.push_back(INVALID_VALUE_ID);
        continue;
      }
      ValueID label = INVALID_VALUE_ID;
      if (!buildValue(*group.label, &label) || !coerce(label, SLType::Int, &label)) {
        return failStmt(stmt, "a case label must be an int constant");
      }
      labels.push_back(label);
      const auto matched = builder->CreateCompare(IRCompareOp::Equal, selector, label);
      if (matched == INVALID_VALUE_ID) {
        return failStmt(stmt, "the case label could not be compared" + builderReason());
      }
      anyLabel = anyLabel == INVALID_VALUE_ID
                     ? matched
                     : builder->CreateLogical(IRLogicalOp::Or, {anyLabel, matched});
      if (anyLabel == INVALID_VALUE_ID) {
        return failStmt(stmt, "the case labels could not be folded" + builderReason());
      }
    }
    const auto selectorSlot = builder->CreateSlot(SLType::Int, "switch_selector");
    const auto runningSlot = builder->CreateSlot(SLType::Int, "switch_running");
    const auto brokeSlot = builder->CreateSlot(SLType::Float, "switch_broke");
    if (selectorSlot == 0 || runningSlot == 0 || brokeSlot == 0) {
      return failStmt(stmt, "the switch could not be stored" + builderReason());
    }
    builder->AssignSlot(selectorSlot, selector);
    builder->AssignSlot(runningSlot, intConstant(0));
    builder->AssignSlot(brokeSlot, floatConstant(0));
    switchBreaks.push_back(brokeSlot);
    for (size_t index = 0; index < stmt.cases.size(); ++index) {
      const auto& group = stmt.cases[index];
      const auto running = builder->ReadSlot(runningSlot);
      const auto runningOne = builder->CreateCompare(IRCompareOp::Equal, running, intConstant(1));
      const auto notStarted = builder->CreateCompare(IRCompareOp::Equal, running, intConstant(0));
      if (runningOne == INVALID_VALUE_ID || notStarted == INVALID_VALUE_ID) {
        switchBreaks.pop_back();
        return failStmt(stmt, "the switch run state could not be read" + builderReason());
      }
      ValueID enterBool = INVALID_VALUE_ID;
      if (group.label == nullptr) {
        // The default group runs when nothing has run and no label matched, or on a fall-through.
        ValueID fresh = notStarted;
        if (anyLabel != INVALID_VALUE_ID) {
          const auto noCase = builder->CreateLogical(IRLogicalOp::Not, {anyLabel});
          fresh = builder->CreateLogical(IRLogicalOp::And, {notStarted, noCase});
        }
        enterBool = builder->CreateLogical(IRLogicalOp::Or, {fresh, runningOne});
      } else {
        const auto matched = builder->CreateCompare(IRCompareOp::Equal, selector, labels[index]);
        const auto fresh = builder->CreateLogical(IRLogicalOp::And, {notStarted, matched});
        enterBool = builder->CreateLogical(IRLogicalOp::Or, {fresh, runningOne});
      }
      if (enterBool == INVALID_VALUE_ID) {
        switchBreaks.pop_back();
        return failStmt(stmt, "the switch group could not be tested" + builderReason());
      }
      Test enter = {};
      enter.op = IRConditionOp::Equal;
      enter.left = enterBool;
      enter.right = builder->CreateBoolConstant(true);
      {
        ProgramIRBuilder::IfScope scope(builder, enter.op, enter.left, enter.right);
        if (!scope.opened()) {
          switchBreaks.pop_back();
          return failStmt(stmt, "the switch group could not open" + builderReason());
        }
        pushScope();
        const auto ok = lowerStatements(group.body);
        popScope();
        if (!ok) {
          switchBreaks.pop_back();
          return false;
        }
        // A group that ends without a break falls through (one step on); a break ends the switch
        // (two steps, which no later group enters on).
        const auto broke = builder->ReadSlot(brokeSlot);
        const auto brokeInt = builder->CreateConvert(broke, SLType::Int);
        const auto next = builder->CreateBinary(IRBinaryOp::Add, intConstant(1), brokeInt);
        if (next == INVALID_VALUE_ID) {
          switchBreaks.pop_back();
          return failStmt(stmt, "the switch state could not be updated" + builderReason());
        }
        builder->AssignSlot(runningSlot, next);
        builder->AssignSlot(brokeSlot, floatConstant(0));
      }
    }
    switchBreaks.pop_back();
    return true;
  }

  /// Selects one of two values under a test: both are evaluated before the branch opens, so the
  /// branch never reads a value its own body defines.
  bool selectValue(const Test& test, ValueID thenValue, ValueID elseValue, ValueID* out,
                   const Expr& at) {
    const auto type = typeOf(thenValue);
    if (!coerce(elseValue, type, &elseValue)) {
      return false;
    }
    const auto slot = builder->CreateSlot(type, "select");
    if (slot == 0) {
      return failAt(at, "the selection could not be stored" + builderReason());
    }
    AssignWholeSlot(slot, type, elseValue);
    {
      ProgramIRBuilder::IfScope scope(builder, test.op, test.left, test.right);
      if (!scope.opened()) {
        return failAt(at, "the selection branch could not open");
      }
      AssignWholeSlot(slot, type, thenValue);
    }
    *out = builder->ReadSlot(slot);
    return *out != INVALID_VALUE_ID;
  }

  /// The runtime index of an array expression, which has to be an int.
  bool arrayIndexValue(const Expr& expr, ValueID* out) {
    ValueID index = INVALID_VALUE_ID;
    if (!buildValue(*expr.args[1], &index)) {
      return false;
    }
    if (typeOf(index) != SLType::Int) {
      return failAt(expr, "a local array is indexed by an int");
    }
    *out = index;
    return true;
  }

  ValueID readArrayItem(const Binding& item) {
    return item.kind == Binding::Kind::Slot ? builder->ReadSlot(item.slot) : item.value;
  }

  bool matchIndexTest(ValueID index, size_t position, Test* out, const Expr& at) {
    const auto match = builder->CreateCompare(IRCompareOp::Equal, index,
                                              intConstant(static_cast<int32_t>(position)));
    if (match == INVALID_VALUE_ID) {
      return failAt(at, "the array index could not be compared" + builderReason());
    }
    out->op = IRConditionOp::Equal;
    out->left = match;
    out->right = builder->CreateBoolConstant(true);
    return true;
  }

  /// A runtime index reads the array as a chain of selections, last element first, so the value
  /// that comes back is the one element the index names. Every element is read before its branch
  /// opens, which keeps a read inside a region from seeing a value the region has not defined.
  bool buildLocalArrayDynamicRead(const Expr& expr, const Binding& array, ValueID* out) {
    if (array.items.empty() || array.items.front().kind == Binding::Kind::Struct) {
      return failAt(expr, "an array of structs is indexed by a constant inside its length");
    }
    ValueID index = INVALID_VALUE_ID;
    if (!arrayIndexValue(expr, &index)) {
      return false;
    }
    ValueID result = zeroConstant(array.type);
    for (size_t position = array.items.size(); position-- > 0;) {
      Test test = {};
      if (!matchIndexTest(index, position, &test, expr)) {
        return false;
      }
      const auto item = readArrayItem(array.items[position]);
      if (item == INVALID_VALUE_ID) {
        return failAt(expr, "the array element could not be read" + builderReason());
      }
      if (!selectValue(test, item, result, &result, expr)) {
        return false;
      }
    }
    *out = result;
    return true;
  }

  /// A runtime index writes the one element it names: each element's branch tests the same index,
  /// so at most one of them runs.
  bool assignLocalArrayDynamic(const Expr& target, const Binding& array, ValueID value) {
    ValueID index = INVALID_VALUE_ID;
    if (!arrayIndexValue(target, &index)) {
      return false;
    }
    for (size_t position = 0; position < array.items.size(); ++position) {
      const auto& item = array.items[position];
      if (item.kind != Binding::Kind::Slot) {
        return failAt(target, "the array element is never assigned");
      }
      Test test = {};
      if (!matchIndexTest(index, position, &test, target)) {
        return false;
      }
      ValueID assigned = value;
      if (!coerce(assigned, item.type, &assigned)) {
        return false;
      }
      ProgramIRBuilder::IfScope scope(builder, test.op, test.left, test.right);
      if (!scope.opened()) {
        return failAt(target, "the array element branch could not open");
      }
      AssignWholeSlot(item.slot, item.type, assigned);
    }
    return true;
  }

  bool lowerIf(const Stmt& stmt) {
    Test test = {};
    if (stmt.expr == nullptr || !buildTest(*stmt.expr, &test)) {
      return false;
    }
    {
      ProgramIRBuilder::IfScope scope(builder, test.op, test.left, test.right);
      if (!scope.opened()) {
        return failStmt(stmt, "the branch could not open" + builderReason());
      }
      if (!lowerStatements(stmt.body)) {
        return false;
      }
    }
    if (stmt.elseBody.empty()) {
      return true;
    }
    // The IR has no else arm: the second branch runs the negated test.
    Test negated = {};
    if (!negate(test, &negated)) {
      return false;
    }
    ProgramIRBuilder::IfScope scope(builder, negated.op, negated.left, negated.right);
    if (!scope.opened()) {
      return failStmt(stmt, "the else branch could not open" + builderReason());
    }
    return lowerStatements(stmt.elseBody);
  }

  bool analyzeLoop(const Stmt& stmt, LoopHeader* header, bool report = true) {
    const auto reject = [&](const std::string& message) {
      if (report) {
        return failStmt(stmt, message);
      }
      return false;
    };
    std::string name = {};
    const Expr* initValue = nullptr;
    if (stmt.init == nullptr) {
      return reject("a for loop needs an initializer; a while loop is not lowered");
    }
    if (stmt.init->kind == StmtKind::Declaration) {
      const Stmt* declaration = stmt.init.get();
      if (!declaration->body.empty()) {
        declaration = declaration->body.front().get();
      }
      name = declaration->declName;
      initValue = declaration->initializer.get();
      header->intCounter = declaration->declType.kind == TypeRef::Kind::Int;
      header->floatCounter = declaration->declType.kind == TypeRef::Kind::Float;
    } else if (stmt.init->kind == StmtKind::Expression && stmt.init->expr != nullptr &&
               stmt.init->expr->kind == ExprKind::Assign) {
      const auto& assign = *stmt.init->expr;
      if (assign.args[0]->kind != ExprKind::Identifier) {
        return reject("a loop initializer must assign a plain variable");
      }
      name = assign.args[0]->name;
      initValue = assign.args[1].get();
      header->intCounter = false;
      header->floatCounter = true;
    } else {
      return reject("a loop initializer must declare or assign the counter");
    }
    if (!header->intCounter && !header->floatCounter) {
      return reject("a loop counter must be an int or a float");
    }
    header->name = name;
    if (initValue == nullptr || !evalConstant(*initValue, &header->init)) {
      return reject("a loop counter needs a constant initial value");
    }
    if (stmt.expr == nullptr || stmt.expr->kind != ExprKind::Binary) {
      return reject("a loop needs a comparison between the counter and a constant bound");
    }
    const auto& condition = *stmt.expr;
    if (condition.args[0]->kind != ExprKind::Identifier || condition.args[0]->name != name) {
      return reject("a loop condition must compare the counter");
    }
    double bound = 0;
    if (!evalConstant(*condition.args[1], &bound)) {
      return reject("a loop bound must be a constant");
    }
    double step = 0;
    if (stmt.update == nullptr) {
      return reject("a loop needs an update expression");
    }
    const auto& update = *stmt.update;
    if (update.kind == ExprKind::Unary && (update.name == "++" || update.name == "--")) {
      step = update.name == "++" ? 1 : -1;
    } else if (update.kind == ExprKind::Assign) {
      if (update.name == "+=" || update.name == "-=") {
        if (!evalConstant(*update.args[1], &step)) {
          return reject("a loop step must be a constant");
        }
        if (update.name == "-=") {
          step = -step;
        }
      } else if (update.name == "=" && update.args[1]->kind == ExprKind::Binary) {
        const auto& sum = *update.args[1];
        if (sum.args[0]->kind != ExprKind::Identifier || sum.args[0]->name != name) {
          return reject("a loop update must advance the counter");
        }
        if (!evalConstant(*sum.args[1], &step)) {
          return reject("a loop step must be a constant");
        }
        if (sum.name == "-") {
          step = -step;
        } else if (sum.name != "+") {
          return reject("a loop update must add to or subtract from the counter");
        }
      } else {
        return reject("a loop update must advance the counter by a constant");
      }
    } else {
      return reject("a loop update must advance the counter by a constant");
    }
    if (step <= 0) {
      return reject("a loop must count up: the IR proves termination from a positive step");
    }
    header->step = step;
    const auto inclusive = condition.name == "<=";
    if (condition.name != "<" && condition.name != "<=") {
      return reject("a loop must end on a '<' or '<=' test against a constant bound");
    }
    const auto span = bound - header->init;
    double iterations = span / step;
    if (!inclusive) {
      iterations = std::ceil(iterations);
    } else {
      iterations = std::floor(iterations) + 1;
    }
    if (iterations < 0) {
      iterations = 0;
    }
    header->count = static_cast<int32_t>(iterations);
    if (header->intCounter) {
      header->intInit = static_cast<int32_t>(header->init);
      header->intStep = static_cast<int32_t>(step);
      header->intBound = header->count == 0
                             ? header->intInit - 1
                             : header->intInit + (header->count - 1) * header->intStep;
    }
    return true;
  }

  bool lowerFor(const Stmt& stmt) {
    LoopHeader header = {};
    if (!analyzeLoop(stmt, &header, false)) {
      return lowerGeneralLoop(stmt, false);
    }
    LoopFlow flow = {};
    flow.breakFlag = builder->CreateSlot(SLType::Float, header.name + "_broke");
    flow.continueFlag = builder->CreateSlot(SLType::Float, header.name + "_continued");
    builder->AssignSlot(flow.breakFlag, floatConstant(0));
    builder->AssignSlot(flow.continueFlag, floatConstant(0));
    loopStack.push_back(flow);
    pushScope();
    bool lowered = false;
    {
      ProgramIRBuilder::ForScope scope(
          builder, header.intCounter ? intConstant(header.intInit) : intConstant(0),
          header.intCounter ? intConstant(header.intBound) : intConstant(header.count - 1),
          header.intCounter ? intConstant(header.intStep) : intConstant(1), header.name);
      const auto counter = scope.counter();
      if (counter == INVALID_VALUE_ID) {
        popScope();
        loopStack.pop_back();
        return failStmt(stmt, "the loop could not open" + builderReason());
      }
      Binding binding = {};
      binding.kind = Binding::Kind::Value;
      if (header.intCounter) {
        binding.value = counter;
        binding.type = SLType::Int;
      } else {
        // A float counter is rebuilt from the int counter the IR carries, so the body reads the
        // value the source wrote without the IR growing a float loop.
        const auto asFloat = builder->CreateConvert(counter, SLType::Float);
        const auto scaled =
            builder->CreateBinary(IRBinaryOp::Mul, asFloat, floatConstant(header.step));
        const auto value =
            builder->CreateBinary(IRBinaryOp::Add, floatConstant(header.init), scaled);
        if (value == INVALID_VALUE_ID) {
          popScope();
          loopStack.pop_back();
          return failStmt(stmt, "the float loop counter could not be rebuilt");
        }
        binding.value = value;
        binding.type = SLType::Float;
      }
      bind(header.name, std::move(binding));
      lowered = lowerStatements(stmt.body);
    }
    popScope();
    loopStack.pop_back();
    return lowered;
  }

  /// A loop whose shape is not a counted one (a while, a for with a runtime bound, a general
  /// step, a do-while): the IR's counted loop runs open-ended, and the loop's own test is a break
  /// at the head (for, while) or at the tail (do-while), where the values it reads are the ones
  /// the open region defines.
  bool lowerGeneralLoop(const Stmt& stmt, bool testAtEnd) {
    pushScope();
    if (stmt.init != nullptr && !lowerStatement(*stmt.init)) {
      popScope();
      return false;
    }
    LoopFlow flow = {};
    flow.breakFlag = builder->CreateSlot(SLType::Float, "loop_broke");
    flow.continueFlag = builder->CreateSlot(SLType::Float, "loop_continued");
    builder->AssignSlot(flow.breakFlag, floatConstant(0));
    builder->AssignSlot(flow.continueFlag, floatConstant(0));
    loopStack.push_back(flow);
    bool lowered = false;
    {
      ProgramIRBuilder::ForScope scope(builder, intConstant(0), intConstant(2147483647),
                                       intConstant(1), "loop");
      if (scope.counter() == INVALID_VALUE_ID) {
        loopStack.pop_back();
        popScope();
        return failStmt(stmt, "the loop could not open" + builderReason());
      }
      const auto breakOnTest = [&]() {
        if (stmt.expr == nullptr) {
          return true;
        }
        Test condition = {};
        if (!buildTest(*stmt.expr, &condition)) {
          return false;
        }
        Test negated = {};
        if (!negate(condition, &negated)) {
          return failStmt(stmt, "the loop test could not be negated");
        }
        builder->CreateBreakWhen(negated.op, negated.left, negated.right);
        return true;
      };
      lowered = testAtEnd ? true : breakOnTest();
      if (lowered) {
        lowered = lowerStatements(stmt.body);
      }
      if (lowered && testAtEnd) {
        lowered = breakOnTest();
      }
      if (lowered && stmt.update != nullptr) {
        // The update also runs after a continue: the statements it follows were skipped, not it.
        if (stmt.update->kind == ExprKind::Assign) {
          lowered = buildAssign(*stmt.update);
        } else {
          ValueID ignored = INVALID_VALUE_ID;
          lowered = buildValue(*stmt.update, &ignored);
        }
      }
      if (lowered) {
        // A continue or a break sets its flag for the rest of this iteration; the next one starts
        // clean.
        builder->AssignSlot(flow.breakFlag, floatConstant(0));
        builder->AssignSlot(flow.continueFlag, floatConstant(0));
      }
    }
    loopStack.pop_back();
    popScope();
    return lowered;
  }

  bool lowerExpressionStatement(const Stmt& stmt) {
    if (stmt.expr == nullptr) {
      return true;
    }
    if (stmt.expr->kind == ExprKind::Assign) {
      return buildAssign(*stmt.expr);
    }
    ValueID ignored = INVALID_VALUE_ID;
    return buildValue(*stmt.expr, &ignored);
  }

  // ── Expressions ───────────────────────────────────────────────────────────────────────────────

  bool coerce(ValueID value, SLType target, ValueID* out) {
    if (value == INVALID_VALUE_ID) {
      return false;
    }
    const auto type = typeOf(value);
    if (type == target) {
      *out = value;
      return true;
    }
    if ((FamilyOf(type) == TypeFamily::Int || FamilyOf(type) == TypeFamily::Unsigned) &&
        FamilyOf(target) == TypeFamily::Float &&
        SLTypeComponentCount(type) == SLTypeComponentCount(target)) {
      // An integer converts to a float of the same width, one component at a time in the IR.
      *out = builder->CreateConvert(value, target);
      return *out != INVALID_VALUE_ID;
    }
    const auto targetWidth = SLTypeComponentCount(target);
    const auto sourceWidth = SLTypeComponentCount(type);
    if (targetWidth > 1 && sourceWidth == 1 && SLTypeInfoOf(target).dimension == 0) {
      // A scalar meets a vector: the constructor splats it, which is what every language spells.
      std::vector<ValueID> components(targetWidth, value);
      *out = builder->CreateConstruct(target, components);
      return *out != INVALID_VALUE_ID;
    }
    if (type == SLType::Int && targetWidth > 1) {
      const auto asFloat = builder->CreateConvert(value, SLType::Float);
      if (asFloat == INVALID_VALUE_ID) {
        return false;
      }
      std::vector<ValueID> components(targetWidth, asFloat);
      *out = builder->CreateConstruct(target, components);
      return *out != INVALID_VALUE_ID;
    }
    return fail(
        0, 0, std::string("a ") + SLTypeName(type) + " value cannot become " + SLTypeName(target));
  }

  bool buildValue(const Expr& expr, ValueID* out) {
    lastLine = expr.line;
    lastColumn = expr.column;
    switch (expr.kind) {
      case ExprKind::IntLiteral:
        *out = expr.unsignedLiteral ? uintConstant(static_cast<uint32_t>(expr.intValue))
                                    : intConstant(expr.intValue);
        return *out != INVALID_VALUE_ID;
      case ExprKind::FloatLiteral:
        *out = floatConstant(expr.floatValue);
        return true;
      case ExprKind::BoolLiteral:
        *out = builder->CreateBoolConstant(expr.boolValue);
        return *out != INVALID_VALUE_ID;
      case ExprKind::Identifier: {
        if (expr.name == "gl_Position" || expr.name == colorOutputName) {
          return failAt(expr, "'" + expr.name + "' is written, not read");
        }
        const auto* binding = find(expr.name);
        if (binding == nullptr) {
          return failAt(expr, "'" + expr.name + "' is not declared");
        }
        switch (binding->kind) {
          case Binding::Kind::Value:
            *out = binding->value;
            return true;
          case Binding::Kind::Slot:
            *out = builder->ReadSlot(binding->slot);
            return *out != INVALID_VALUE_ID;
          case Binding::Kind::ArrayVarying:
          case Binding::Kind::LocalArray:
          case Binding::Kind::SamplerArray:
            return failAt(expr, "the array '" + expr.name + "' must be indexed");
          case Binding::Kind::Struct:
            return failAt(expr, "the struct '" + expr.name + "' must be read field by field");
        }
        return false;
      }
      case ExprKind::Binary:
        return buildBinary(expr, out);
      case ExprKind::Unary:
        return buildUnary(expr, out);
      case ExprKind::Ternary:
        return buildTernary(expr, out);
      case ExprKind::Assign:
        return failAt(expr, "an assignment produces no value");
      case ExprKind::Call:
        return buildCall(expr, out);
      case ExprKind::Construct:
        return buildConstruct(expr, out);
      case ExprKind::Index:
        return buildIndex(expr, out);
      case ExprKind::Swizzle:
        return buildSwizzle(expr, out);
    }
    return failAt(expr, "the expression is not supported");
  }

  bool buildTest(const Expr& expr, Test* out) {
    if (expr.kind == ExprKind::BoolLiteral) {
      out->op = IRConditionOp::GreaterThanZero;
      out->left = floatConstant(expr.boolValue ? 1 : 0);
      return true;
    }
    if (expr.kind == ExprKind::Unary && expr.name == "!") {
      ValueID mask = INVALID_VALUE_ID;
      if (!buildMask(*expr.args[0], &mask)) {
        return false;
      }
      out->op = IRConditionOp::GreaterThanZero;
      out->left = builder->CreateBinary(IRBinaryOp::Sub, floatConstant(1), mask);
      return out->left != INVALID_VALUE_ID;
    }
    if (expr.kind == ExprKind::Binary) {
      const auto& op = expr.name;
      if (op == "&&" || op == "||") {
        ValueID mask = INVALID_VALUE_ID;
        if (!buildMask(expr, &mask)) {
          return false;
        }
        out->op = IRConditionOp::GreaterThanZero;
        out->left = mask;
        return true;
      }
      static const char* const kComparisons[] = {"==", "!=", "<", "<=", ">", ">="};
      bool isComparison = false;
      for (const auto* comparison : kComparisons) {
        isComparison = isComparison || op == comparison;
      }
      if (isComparison) {
        ValueID left = INVALID_VALUE_ID;
        ValueID right = INVALID_VALUE_ID;
        if (!buildValue(*expr.args[0], &left) || !buildValue(*expr.args[1], &right)) {
          return false;
        }
        if (!coerce(left, SLType::Float, &left) || !coerce(right, SLType::Float, &right)) {
          return failAt(expr, "a comparison needs two scalar operands");
        }
        if (op == "==") {
          out->op = IRConditionOp::Equal;
          out->left = left;
          out->right = right;
          return true;
        }
        if (op == "!=") {
          out->op = IRConditionOp::NotEqual;
          out->left = left;
          out->right = right;
          return true;
        }
        if (op == "<=") {
          out->op = IRConditionOp::LessEqual;
          out->left = left;
          out->right = right;
          return true;
        }
        if (op == ">=") {
          out->op = IRConditionOp::LessEqual;
          out->left = right;
          out->right = left;
          return true;
        }
        // '<' and '>' become a greater-than-zero test over the difference, the one form the IR
        // carries for an ordered comparison.
        const auto difference = op == "<" ? builder->CreateBinary(IRBinaryOp::Sub, right, left)
                                          : builder->CreateBinary(IRBinaryOp::Sub, left, right);
        if (difference == INVALID_VALUE_ID) {
          return false;
        }
        out->op = IRConditionOp::GreaterThanZero;
        out->left = difference;
        return true;
      }
    }
    // A bool value is a condition by itself: it is compared with true.
    ValueID value = INVALID_VALUE_ID;
    if (buildValue(expr, &value)) {
      const auto type = typeOf(value);
      if (type == SLType::Bool) {
        out->op = IRConditionOp::Equal;
        out->left = value;
        out->right = builder->CreateBoolConstant(true);
        return true;
      }
      if (FamilyOf(type) == TypeFamily::Bool) {
        return failAt(expr, "a bool vector is not a condition; use all() or any()");
      }
    }
    // Any other boolean expression is evaluated into a 0/1 mask and tested against zero.
    ValueID mask = INVALID_VALUE_ID;
    if (!buildMask(expr, &mask)) {
      return failAt(expr, "a condition must be a boolean expression");
    }
    out->op = IRConditionOp::GreaterThanZero;
    out->left = mask;
    return true;
  }

  /// Lowers a boolean expression into a float that is one when the condition holds and zero
  /// otherwise. The IR carries no boolean value, so a condition used as a value becomes a branch
  /// that writes a slot.
  bool buildMask(const Expr& expr, ValueID* out) {
    if (expr.kind == ExprKind::BoolLiteral) {
      *out = floatConstant(expr.boolValue ? 1 : 0);
      return true;
    }
    if (expr.kind == ExprKind::Binary && (expr.name == "&&" || expr.name == "||")) {
      ValueID left = INVALID_VALUE_ID;
      ValueID right = INVALID_VALUE_ID;
      if (!buildMask(*expr.args[0], &left) || !buildMask(*expr.args[1], &right)) {
        return false;
      }
      if (expr.name == "&&") {
        *out = builder->CreateBinary(IRBinaryOp::Mul, left, right);
        return *out != INVALID_VALUE_ID;
      }
      const auto sum = builder->CreateBinary(IRBinaryOp::Add, left, right);
      const auto product = builder->CreateBinary(IRBinaryOp::Mul, left, right);
      *out = builder->CreateBinary(IRBinaryOp::Sub, sum, product);
      return *out != INVALID_VALUE_ID;
    }
    if (expr.kind == ExprKind::Unary && expr.name == "!") {
      ValueID inner = INVALID_VALUE_ID;
      if (!buildMask(*expr.args[0], &inner)) {
        return false;
      }
      *out = builder->CreateBinary(IRBinaryOp::Sub, floatConstant(1), inner);
      return *out != INVALID_VALUE_ID;
    }
    Test test = {};
    if (expr.kind == ExprKind::Binary || expr.kind == ExprKind::Unary) {
      if (!buildTest(expr, &test)) {
        return false;
      }
    } else {
      // Any other expression that reads a bool: a bool variable, a component of a bool vector, a
      // function that returns one.
      ValueID value = INVALID_VALUE_ID;
      if (!buildValue(expr, &value)) {
        return false;
      }
      if (FamilyOf(typeOf(value)) != TypeFamily::Bool) {
        return failAt(expr,
                      "a boolean value is only produced by a comparison or a logical operator");
      }
      *out = builder->CreateConvert(value, SLType::Float);
      return *out != INVALID_VALUE_ID;
    }
    const auto slot = builder->CreateSlot(SLType::Float, "mask");
    builder->AssignSlot(slot, floatConstant(0));
    {
      ProgramIRBuilder::IfScope scope(builder, test.op, test.left, test.right);
      if (!scope.opened()) {
        return failAt(expr, "the mask branch could not open");
      }
      builder->AssignSlot(slot, floatConstant(1));
    }
    *out = builder->ReadSlot(slot);
    return *out != INVALID_VALUE_ID;
  }

  /// A comparison as a value: the IR compares two operands of one type and produces a bool of the
  /// operands' width.
  bool buildComparison(const Expr& expr, ValueID* out) {
    ValueID left = INVALID_VALUE_ID;
    ValueID right = INVALID_VALUE_ID;
    if (!buildValue(*expr.args[0], &left) || !buildValue(*expr.args[1], &right)) {
      return false;
    }
    const auto leftType = typeOf(left);
    const auto rightType = typeOf(right);
    if (leftType != rightType) {
      // GLSL compares operands of one type. Two numeric scalars meet in the float one, which is
      // what the shaders this front end serves write; anything else is a mistake to report.
      const bool numericScalars =
          SLTypeComponentCount(leftType) == 1 && SLTypeComponentCount(rightType) == 1 &&
          FamilyOf(leftType) != TypeFamily::Bool && FamilyOf(rightType) != TypeFamily::Bool;
      if (!numericScalars) {
        return failAt(expr, "the operands of '" + expr.name + "' must have one type (" +
                                std::string(SLTypeName(leftType)) + " and " +
                                std::string(SLTypeName(rightType)) + ")");
      }
      const auto target = FamilyOf(leftType) == TypeFamily::Float ? leftType : rightType;
      if (!coerce(left, target, &left) || !coerce(right, target, &right)) {
        return false;
      }
    }
    const auto& op = expr.name;
    const IRCompareOp compare = op == "=="   ? IRCompareOp::Equal
                                : op == "!=" ? IRCompareOp::NotEqual
                                : op == "<"  ? IRCompareOp::Less
                                : op == "<=" ? IRCompareOp::LessEqual
                                : op == ">"  ? IRCompareOp::Greater
                                             : IRCompareOp::GreaterEqual;
    *out = builder->CreateCompare(compare, left, right);
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the comparison could not be built" + builderReason());
    }
    return true;
  }

  /// The connectives as values: GLSL takes two scalar bools, so a bool vector goes through all()
  /// or any().
  bool buildConnective(const Expr& expr, ValueID* out) {
    ValueID left = INVALID_VALUE_ID;
    ValueID right = INVALID_VALUE_ID;
    if (!buildValue(*expr.args[0], &left) || !buildValue(*expr.args[1], &right)) {
      return false;
    }
    if (typeOf(left) != SLType::Bool || typeOf(right) != SLType::Bool) {
      return failAt(
          expr, "'" + expr.name + "' takes two bools; a bool vector goes through all() or any()");
    }
    *out = builder->CreateLogical(expr.name == "&&" ? IRLogicalOp::And : IRLogicalOp::Or,
                                  {left, right});
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the connective could not be built" + builderReason());
    }
    return true;
  }

  bool buildBinary(const Expr& expr, ValueID* out) {
    const auto& op = expr.name;
    if (op == ",") {
      ValueID ignored = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[0], &ignored)) {
        return false;
      }
      return buildValue(*expr.args[1], out);
    }
    if (op == "&&" || op == "||") {
      return buildConnective(expr, out);
    }
    if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=") {
      return buildComparison(expr, out);
    }
    ValueID left = INVALID_VALUE_ID;
    ValueID right = INVALID_VALUE_ID;
    if (!buildValue(*expr.args[0], &left) || !buildValue(*expr.args[1], &right)) {
      return false;
    }
    const auto leftType = typeOf(left);
    const auto rightType = typeOf(right);
    IRBinaryOp binaryOp = IRBinaryOp::Add;
    if (op == "+") {
      binaryOp = IRBinaryOp::Add;
    } else if (op == "-") {
      binaryOp = IRBinaryOp::Sub;
    } else if (op == "*") {
      binaryOp = IRBinaryOp::Mul;
    } else if (op == "/") {
      binaryOp = IRBinaryOp::Div;
    } else if (IntegerOpFor(op, &binaryOp)) {
      // The remainder, the bitwise operations and the shifts read two int scalars. A float
      // remainder has no portable form: the GLSL builtin mod() is the one to write.
      if ((FamilyOf(leftType) != TypeFamily::Int && FamilyOf(leftType) != TypeFamily::Unsigned) ||
          leftType != rightType) {
        return failAt(expr, std::string("'") + op + "' takes two int operands of one type" +
                                (op == "%" ? "; use mod() on floats" : ""));
      }
    } else {
      return failAt(expr, "the operator '" + op + "' is not supported");
    }
    if (binaryOp == IRBinaryOp::Mul && leftType == rightType &&
        SLTypeInfoOf(leftType).dimension != 0) {
      // A matrix product is the product of its columns: each column of the right matrix is
      // multiplied by the left one, and the results build the product.
      const auto dimension = SLTypeInfoOf(leftType).dimension;
      std::vector<ValueID> columns = {};
      for (size_t column = 0; column < dimension; ++column) {
        const auto source = builder->MatrixColumn(right, intConstant(static_cast<int32_t>(column)));
        if (source == INVALID_VALUE_ID) {
          return failAt(expr, "the matrix column could not be read" + builderReason());
        }
        const auto product = builder->CreateBinary(IRBinaryOp::Mul, left, source);
        if (product == INVALID_VALUE_ID) {
          return failAt(expr, "the matrix product could not be built" + builderReason());
        }
        columns.push_back(product);
      }
      *out = builder->CreateConstruct(leftType, columns);
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the matrix product could not be built" + builderReason());
      }
      return true;
    }
    const bool needsSameType = binaryOp == IRBinaryOp::Add || binaryOp == IRBinaryOp::Sub;
    if (needsSameType && leftType != rightType) {
      // A sum or a difference needs one type. An integer meeting a float converts, and a scalar
      // meeting a vector splats: the shaders this front end serves write both forms.
      if (leftType == SLType::Int && FamilyOf(rightType) == TypeFamily::Float) {
        if (!coerce(left, rightType, &left)) {
          return false;
        }
      } else if (rightType == SLType::Int && FamilyOf(leftType) == TypeFamily::Float) {
        if (!coerce(right, leftType, &right)) {
          return false;
        }
      } else if (SLTypeComponentCount(leftType) == 1 && SLTypeComponentCount(rightType) > 1) {
        if (!coerce(left, rightType, &left)) {
          return false;
        }
      } else if (SLTypeComponentCount(rightType) == 1 && SLTypeComponentCount(leftType) > 1) {
        if (!coerce(right, leftType, &right)) {
          return false;
        }
      } else {
        return failAt(expr, std::string("the operands of '") + op + "' must have one type (" +
                                SLTypeName(leftType) + " and " + SLTypeName(rightType) + ")");
      }
    } else if (FamilyOf(leftType) == TypeFamily::Int && FamilyOf(rightType) == TypeFamily::Int &&
               leftType != rightType) {
      // An int scalar meets an int vector of the same family: the scalar splats, the way the
      // float side widens one operand.
      if (SLTypeComponentCount(leftType) == 1 && SLTypeComponentCount(rightType) > 1) {
        if (!coerce(left, rightType, &left)) {
          return false;
        }
      } else if (SLTypeComponentCount(rightType) == 1 && SLTypeComponentCount(leftType) > 1) {
        if (!coerce(right, leftType, &right)) {
          return false;
        }
      } else {
        return failAt(expr, std::string("the operands of '") + op + "' must have one type (" +
                                SLTypeName(leftType) + " and " + SLTypeName(rightType) + ")");
      }
    } else if (FamilyOf(leftType) != FamilyOf(rightType)) {
      if (leftType == SLType::Int) {
        if (!coerce(left, SLType::Float, &left)) {
          return false;
        }
      } else if (rightType == SLType::Int) {
        if (!coerce(right, SLType::Float, &right)) {
          return false;
        }
      }
    }
    *out = builder->CreateBinary(binaryOp, left, right);
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, std::string("the operands of '") + op + "' (" + SLTypeName(typeOf(left)) +
                              ", " + SLTypeName(typeOf(right)) +
                              ") do not make a portable operation" + builderReason());
    }
    return true;
  }

  bool buildUnary(const Expr& expr, ValueID* out) {
    const auto& op = expr.name;
    if (op == "!") {
      ValueID operand = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[0], &operand)) {
        return false;
      }
      if (FamilyOf(typeOf(operand)) != TypeFamily::Bool) {
        return failAt(expr, "'!' takes a bool");
      }
      *out = builder->CreateLogical(IRLogicalOp::Not, {operand});
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the negation could not be built" + builderReason());
      }
      return true;
    }
    if (op == "+") {
      return buildValue(*expr.args[0], out);
    }
    if (op == "-") {
      ValueID operand = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[0], &operand)) {
        return false;
      }
      *out = builder->CreateBinary(IRBinaryOp::Sub, zeroOf(typeOf(operand)), operand);
      return *out != INVALID_VALUE_ID;
    }
    if (op != "++" && op != "--") {
      return failAt(expr, "the unary operator '" + op + "' is not supported");
    }
    const auto& target = *expr.args[0];
    ValueID current = INVALID_VALUE_ID;
    if (!buildValue(target, &current)) {
      return false;
    }
    const auto type = typeOf(current);
    const auto one = type == SLType::Int    ? intConstant(1)
                     : type == SLType::Uint ? uintConstant(1)
                                            : floatConstant(1);
    ValueID next = INVALID_VALUE_ID;
    if (type == SLType::Int) {
      next = builder->CreateBinary(op == "++" ? IRBinaryOp::Add : IRBinaryOp::Sub, current, one);
    } else {
      const auto splatted =
          builder->CreateConstruct(type, std::vector<ValueID>(SLTypeComponentCount(type), one));
      next =
          builder->CreateBinary(op == "++" ? IRBinaryOp::Add : IRBinaryOp::Sub, current, splatted);
    }
    if (next == INVALID_VALUE_ID || !assignTarget(target, next)) {
      return false;
    }
    *out = expr.prefix ? next : current;
    return true;
  }

  bool buildAssign(const Expr& expr) {
    ValueID value = INVALID_VALUE_ID;
    if (expr.name == "=") {
      return assignExpr(*expr.args[0], *expr.args[1]);
    }
    ValueID current = INVALID_VALUE_ID;
    if (!buildValue(*expr.args[0], &current) || !buildValue(*expr.args[1], &value)) {
      return false;
    }
    const auto type = typeOf(current);
    // The name is the operator followed by '=', and a shift operator is two characters wide.
    const auto op = expr.name.substr(0, expr.name.size() - 1);
    ValueID combined = INVALID_VALUE_ID;
    IRBinaryOp binaryOp = IRBinaryOp::Add;
    if (op == "+" || op == "-") {
      ValueID right = value;
      if (typeOf(right) != type && SLTypeComponentCount(type) > 1 &&
          SLTypeComponentCount(typeOf(right)) == 1) {
        if (!coerce(right, type, &right)) {
          return false;
        }
      }
      combined =
          builder->CreateBinary(op == "+" ? IRBinaryOp::Add : IRBinaryOp::Sub, current, right);
    } else if (op == "*" || op == "/") {
      combined =
          builder->CreateBinary(op == "*" ? IRBinaryOp::Mul : IRBinaryOp::Div, current, value);
    } else if (IntegerOpFor(op, &binaryOp)) {
      if (type != SLType::Int || typeOf(value) != SLType::Int) {
        return failAt(expr, "the compound assignment '" + expr.name + "' takes two int scalars");
      }
      combined = builder->CreateBinary(binaryOp, current, value);
    } else {
      return failAt(expr, "the compound assignment '" + expr.name + "' is not supported");
    }
    if (combined == INVALID_VALUE_ID) {
      return failAt(expr, "the compound assignment operands do not make a portable operation");
    }
    return assignTarget(*expr.args[0], combined);
  }

  bool buildTernary(const Expr& expr, ValueID* out) {
    Test test = {};
    if (!buildTest(*expr.args[0], &test)) {
      return false;
    }
    // Both arms are evaluated before the branch opens, so the branch never reads a value its own
    // body defines and a texture read stays outside the branch, which WebGPU requires.
    ValueID thenValue = INVALID_VALUE_ID;
    ValueID elseValue = INVALID_VALUE_ID;
    if (!buildValue(*expr.args[1], &thenValue) || !buildValue(*expr.args[2], &elseValue)) {
      return false;
    }
    const auto type = typeOf(thenValue);
    if (!coerce(elseValue, type, &elseValue)) {
      return false;
    }
    const auto slot = builder->CreateSlot(type, "select");
    AssignWholeSlot(slot, type, elseValue);
    {
      ProgramIRBuilder::IfScope scope(builder, test.op, test.left, test.right);
      if (!scope.opened()) {
        return failAt(expr, "the ternary branch could not open");
      }
      AssignWholeSlot(slot, type, thenValue);
    }
    *out = builder->ReadSlot(slot);
    return *out != INVALID_VALUE_ID;
  }

  /// A constructor that reads a bool or builds one: every operand component converts to the
  /// target's scalar, so bool(1.0), float(b), bvec2(vec2) and vec2(bvec2) all lower.
  bool buildConvertedConstruct(const Expr& expr, SLType target, const std::vector<ValueID>& args,
                               ValueID* out) {
    const auto width = SLTypeComponentCount(target);
    if (width == 0) {
      return failAt(expr, "the constructor takes a scalar or a vector target");
    }
    const auto scalarTarget = VectorTypeOf(FamilyOf(target), 1);
    std::vector<ValueID> parts = {};
    for (const auto argument : args) {
      std::vector<ValueID> components = {};
      if (!splitComponents(argument, &components, expr)) {
        return false;
      }
      for (const auto component : components) {
        const auto converted = typeOf(component) == scalarTarget
                                   ? component
                                   : builder->CreateConvert(component, scalarTarget);
        if (converted == INVALID_VALUE_ID) {
          return failAt(expr, "the constructor operand could not be converted" + builderReason());
        }
        parts.push_back(converted);
      }
    }
    // One scalar fills every component, the way GLSL splats it.
    if (parts.size() == 1 && width > 1) {
      const auto only = parts[0];
      parts.assign(width, only);
    }
    if (parts.size() != width) {
      return failAt(expr, "the constructor takes " + std::to_string(width) +
                              " components but its operands supply " +
                              std::to_string(parts.size()));
    }
    return joinComponents(target, parts, expr, out);
  }

  bool buildConstruct(const Expr& expr, ValueID* out) {
    if (expr.type.kind == TypeRef::Kind::Struct) {
      return failAt(expr, "a struct constructor is lowered field by field");
    }
    SLType target = SLType::Void;
    if (!toSLType(expr.type, &target)) {
      return false;
    }
    std::vector<ValueID> args = {};
    for (const auto& argument : expr.args) {
      ValueID value = INVALID_VALUE_ID;
      if (!buildValue(*argument, &value)) {
        return false;
      }
      args.push_back(value);
    }
    if (SLTypeInfoOf(target).dimension == 0) {
      // A scalar or a vector builds component by component, converting each operand's family:
      // ivec2(vec2), vec2(ivec2), bvec2(vec2) and vec2(bvec2) are all constructors that read
      // another family.
      return buildConvertedConstruct(expr, target, args, out);
    }
    const auto dimension = SLTypeInfoOf(target).dimension;
    if (dimension != 0) {
      if (args.size() == 1 && SLTypeInfoOf(typeOf(args[0])).dimension != 0) {
        if (target == SLType::Float3x3 && typeOf(args[0]) == SLType::Float4x4) {
          return callMath(IRMathOp::Mat3FromMat4, args, expr, out);
        }
        return failAt(expr, "a matrix cannot be built from a matrix of another size");
      }
      if (args.size() == 1 && SLTypeComponentCount(typeOf(args[0])) == 1) {
        // GLSL spells matN(s) as a diagonal matrix; the IR wants one scalar per component.
        ValueID scalar = INVALID_VALUE_ID;
        if (!coerce(args[0], SLType::Float, &scalar)) {
          return false;
        }
        std::vector<ValueID> components = {};
        for (size_t row = 0; row < dimension; ++row) {
          for (size_t column = 0; column < dimension; ++column) {
            components.push_back(row == column ? scalar : floatConstant(0));
          }
        }
        *out = builder->CreateConstruct(target, components);
        return *out != INVALID_VALUE_ID;
      }
    }
    for (auto& value : args) {
      if (FamilyOf(typeOf(value)) == FamilyOf(target)) {
        continue;
      }
      // A constructor takes its operands as components: an integer operand converts to the
      // target's family, and only the IR's own single-scalar rule splats.
      if (SLTypeComponentCount(typeOf(value)) != 1) {
        return failAt(expr, "the constructor mixes an integer vector with a float target");
      }
      const auto scalar = FamilyOf(target) == TypeFamily::Int ? SLType::Int : SLType::Float;
      value = builder->CreateConvert(value, scalar);
      if (value == INVALID_VALUE_ID) {
        return failAt(expr, "the constructor operand could not be converted");
      }
    }
    *out = builder->CreateConstruct(target, args);
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the constructor arguments do not supply the target's components" +
                              builderReason());
    }
    return true;
  }

  bool buildSwizzle(const Expr& expr, ValueID* out) {
    const auto& base = *expr.args[0];
    const auto path = resolveMemberPath(expr);
    if (path.missing) {
      return failAt(expr, "the struct '" + RootName(*expr.args[0], nullptr) + "' has no field '" +
                              expr.name + "'");
    }
    if (path.member) {
      // A member of a struct, at any depth: a slot reads, a plain value is itself, and a nested
      // struct is read one member further.
      switch (path.binding->kind) {
        case Binding::Kind::Slot:
          *out = builder->ReadSlot(path.binding->slot);
          return *out != INVALID_VALUE_ID;
        case Binding::Kind::Value:
          *out = path.binding->value;
          return true;
        case Binding::Kind::Struct:
          return failAt(expr, "the struct is read field by field");
        case Binding::Kind::LocalArray:
        case Binding::Kind::ArrayVarying:
        case Binding::Kind::SamplerArray:
          return failAt(expr, "the array is indexed");
      }
      return false;
    }
    ValueID source = INVALID_VALUE_ID;
    if (!buildValue(base, &source)) {
      return false;
    }
    SwizzleMask mask = {};
    if (!ParseSwizzleMask(expr.name, &mask)) {
      return failAt(expr, "'" + expr.name + "' is not a component selection");
    }
    *out = builder->CreateSwizzle(source, mask);
    return *out != INVALID_VALUE_ID;
  }

  bool buildIndex(const Expr& expr, ValueID* out) {
    const auto& base = *expr.args[0];
    const auto& index = *expr.args[1];
    int32_t constant = 0;
    const bool isConstant = evalConstantInt(index, &constant);
    if (base.kind == ExprKind::Identifier) {
      const auto* binding = find(base.name);
      if (binding != nullptr && binding->kind == Binding::Kind::ArrayVarying) {
        if (!isConstant) {
          return failAt(expr, "an array varying must be indexed by a constant");
        }
        if (constant < 0 || static_cast<size_t>(constant) >= binding->elements.size()) {
          return failAt(expr, "the index is outside the array '" + base.name + "'");
        }
        *out = binding->elements[static_cast<size_t>(constant)];
        return true;
      }
      if (binding != nullptr && binding->kind == Binding::Kind::Value && binding->uniformArray) {
        ValueID indexValue = INVALID_VALUE_ID;
        if (isConstant) {
          indexValue = intConstant(constant);
        } else {
          if (!buildValue(index, &indexValue)) {
            return false;
          }
          if (typeOf(indexValue) != SLType::Int) {
            return failAt(expr, "a uniform array index must be an int");
          }
        }
        *out = builder->Index(binding->value, indexValue);
        return *out != INVALID_VALUE_ID;
      }
    }
    // An element of a sampler array, by a constant index.
    if (base.kind == ExprKind::Identifier) {
      const auto* samplers = find(base.name);
      if (samplers != nullptr && samplers->kind == Binding::Kind::SamplerArray) {
        if (!isConstant || constant < 0 ||
            static_cast<size_t>(constant) >= samplers->elements.size()) {
          return failAt(expr, "a sampler array is indexed by a constant inside its length");
        }
        *out = samplers->elements[static_cast<size_t>(constant)];
        return *out != INVALID_VALUE_ID;
      }
    }
    // An element of a local array, by a constant index.
    if (const auto* element = localArrayElement(expr); element != nullptr) {
      if (element->kind == Binding::Kind::Slot) {
        *out = builder->ReadSlot(element->slot);
        return *out != INVALID_VALUE_ID;
      }
      *out = element->value;
      return true;
    }
    if (base.kind == ExprKind::Identifier) {
      const auto* array = find(base.name);
      if (array != nullptr && array->kind == Binding::Kind::LocalArray) {
        int32_t constant = 0;
        if (evalConstantInt(*expr.args[1], &constant)) {
          return failAt(expr, "a local array is indexed by a constant inside its length");
        }
        return buildLocalArrayDynamicRead(expr, *array, out);
      }
    }
    // A column of a matrix value, by a constant index.
    ValueID matrix = INVALID_VALUE_ID;
    if (!buildValue(base, &matrix)) {
      return false;
    }
    if (SLTypeInfoOf(typeOf(matrix)).dimension == 0) {
      if (base.kind == ExprKind::Identifier) {
        const auto* vector = find(base.name);
        if (vector != nullptr &&
            (vector->kind == Binding::Kind::Value || vector->kind == Binding::Kind::Slot) &&
            SLTypeComponentCount(vector->type) > 0) {
          const auto width = static_cast<size_t>(SLTypeComponentCount(vector->type));
          const auto element = readArrayItem(*vector);
          if (element == INVALID_VALUE_ID) {
            return failAt(expr, "the vector could not be read" + builderReason());
          }
          if (isConstant) {
            if (constant < 0 || static_cast<size_t>(constant) >= width) {
              return failAt(expr, "the index is outside the vector '" + base.name + "'");
            }
            SwizzleMask pick = {};
            pick.count = 1;
            pick.components[0] = static_cast<uint8_t>(constant);
            *out = builder->CreateSwizzle(element, pick);
            return *out != INVALID_VALUE_ID;
          }
          // A runtime index reads the vector as a chain of selections over its components.
          ValueID indexValue = INVALID_VALUE_ID;
          if (!buildValue(index, &indexValue)) {
            return false;
          }
          if (typeOf(indexValue) != SLType::Int) {
            return failAt(expr, "a vector is indexed by an int");
          }
          std::vector<ValueID> parts = {};
          if (!splitComponents(element, &parts, expr)) {
            return false;
          }
          ValueID result = zeroConstant(vector->type);
          for (size_t position = width; position-- > 0;) {
            Test test = {};
            if (!matchIndexTest(indexValue, position, &test, expr)) {
              return false;
            }
            if (!selectValue(test, parts[position], result, &result, expr)) {
              return false;
            }
          }
          *out = result;
          return true;
        }
      }
      return failAt(expr, "only a uniform array, an array varying or a matrix can be indexed");
    }
    if (!isConstant) {
      return failAt(expr, "a matrix column must be indexed by a constant");
    }
    *out = builder->MatrixColumn(matrix, intConstant(constant));
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the matrix column could not be read" + builderReason());
    }
    return true;
  }

  bool buildStructBinding(const Expr& expr, std::vector<Binding>* fields) {
    if (expr.kind == ExprKind::Identifier) {
      const auto* binding = find(expr.name);
      if (binding == nullptr || binding->kind != Binding::Kind::Struct) {
        return failAt(expr, "'" + expr.name + "' is not a struct value");
      }
      *fields = binding->fields;
      return true;
    }
    if (expr.kind == ExprKind::Call && functions.count(expr.name) > 0 &&
        functions.at(expr.name)->returnType.kind == TypeRef::Kind::Struct) {
      const auto* function = functions.at(expr.name);
      if (function->params.size() != expr.args.size()) {
        return failAt(expr, "'" + expr.name + "' takes " + std::to_string(function->params.size()) +
                                " arguments");
      }
      std::vector<const Expr*> arguments = {};
      for (const auto& argument : expr.args) {
        arguments.push_back(argument.get());
      }
      Binding produced = {};
      const auto saved = structResult;
      structResult = &produced;
      ValueID ignored = INVALID_VALUE_ID;
      const bool lowered = lowerFunctionBody(*function, arguments, &ignored);
      structResult = saved;
      if (!lowered) {
        return false;
      }
      *fields = produced.fields;
      return true;
    }
    if (expr.kind == ExprKind::Construct && expr.type.kind == TypeRef::Kind::Struct) {
      const auto found = structs.find(expr.type.name);
      if (found == structs.end()) {
        return failAt(expr, "the struct '" + expr.type.name + "' is not declared");
      }
      if (expr.args.size() != found->second->fields.size()) {
        return failAt(expr, "the struct constructor needs one argument per field");
      }
      fields->clear();
      for (size_t index = 0; index < expr.args.size(); ++index) {
        Binding field = {};
        const auto& declaration = found->second->fields[index];
        if (!makeBinding(declaration.type, expr.type.name + "." + declaration.name,
                         expr.args[index].get(), {}, &field)) {
          return false;
        }
        fields->push_back(std::move(field));
      }
      return true;
    }
    return failAt(expr, "the expression is not a struct value");
  }

  bool buildCall(const Expr& expr, ValueID* out) {
    const auto found = functions.find(expr.name);
    if (found != functions.end()) {
      if (found->second->body == nullptr) {
        return failAt(expr, "'" + expr.name + "' is declared but never defined");
      }
      if (found->second->params.size() != expr.args.size()) {
        return failAt(expr, "'" + expr.name + "' takes " +
                                std::to_string(found->second->params.size()) + " arguments");
      }
      for (const auto& active : callStack) {
        if (active == expr.name) {
          return failAt(expr, "'" + expr.name + "' calls itself; the front end inlines calls");
        }
      }
      callStack.push_back(expr.name);
      std::vector<const Expr*> arguments = {};
      for (const auto& argument : expr.args) {
        arguments.push_back(argument.get());
      }
      const bool lowered = lowerFunctionBody(*found->second, arguments, out);
      callStack.pop_back();
      return lowered;
    }
    return builtinCall(expr, expr.name, out);
  }

  bool callOperator(OperatorID op, const std::vector<ValueID>& args, const Expr& expr,
                    ValueID* out) {
    *out = builder->CreateCall(op, args);
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the arguments do not match the operator's signature");
    }
    return true;
  }

  bool callMath(IRMathOp op, const std::vector<ValueID>& args, const Expr& expr, ValueID* out) {
    *out = builder->CreateMath(op, args);
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the math operation could not be built" + builderReason());
    }
    return true;
  }

  /// The math builtins read float components: an int scalar converts, and an int vector has no
  /// float form to convert to.
  bool toFloat(ValueID value, const Expr& expr, ValueID* out) {
    const auto type = typeOf(value);
    if (FamilyOf(type) == TypeFamily::Float) {
      *out = value;
      return true;
    }
    if (type == SLType::Int) {
      *out = builder->CreateConvert(value, SLType::Float);
      return *out != INVALID_VALUE_ID;
    }
    return failAt(expr,
                  "the math builtin takes a float operand, not " + std::string(SLTypeName(type)));
  }

  /// One math form over a scalar or a vector: the IR computes a vector component by component, so
  /// a vector operand is selected apart, computed and built back up.
  bool mapMath(IRMathOp op, const std::vector<ValueID>& args, const Expr& expr, ValueID* out) {
    const auto type = typeOf(args[0]);
    const auto width = SLTypeComponentCount(type);
    if (width <= 1) {
      return callMath(op, args, expr, out);
    }
    std::vector<ValueID> parts = {};
    parts.reserve(width);
    for (size_t component = 0; component < width; ++component) {
      SwizzleMask pick = {};
      pick.count = 1;
      pick.components[0] = static_cast<uint8_t>(component);
      std::vector<ValueID> picked = {};
      picked.reserve(args.size());
      for (const auto argument : args) {
        const auto part = builder->CreateSwizzle(argument, pick);
        if (part == INVALID_VALUE_ID) {
          return failAt(expr, "the math operand could not be selected apart");
        }
        picked.push_back(part);
      }
      ValueID result = INVALID_VALUE_ID;
      if (!callMath(op, picked, expr, &result)) {
        return false;
      }
      parts.push_back(result);
    }
    *out = builder->CreateConstruct(type, parts);
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the math result could not be built" + builderReason());
    }
    return true;
  }

  /// Splits a scalar or a vector operand into one float value per component.
  /// The zero literal of a type, for a value that starts empty.
  ValueID uintConstant(uint32_t value) {
    return builder->CreateUintConstant(value);
  }

  ValueID zeroConstant(SLType type) {
    const auto family = FamilyOf(type);
    if (family == TypeFamily::Int) {
      return intConstant(0);
    }
    if (family == TypeFamily::Unsigned) {
      return uintConstant(0);
    }
    if (family == TypeFamily::Bool) {
      return builder->CreateBoolConstant(false);
    }
    return floatConstant(0);
  }

  bool splitComponents(ValueID value, std::vector<ValueID>* parts, const Expr& expr) {
    const auto width = SLTypeComponentCount(typeOf(value));
    if (width == 0) {
      return failAt(expr, "the operand is not a scalar or a vector");
    }
    parts->clear();
    parts->reserve(width);
    for (size_t component = 0; component < width; ++component) {
      SwizzleMask pick = {};
      pick.count = 1;
      pick.components[0] = static_cast<uint8_t>(component);
      const auto part = width <= 1 ? value : builder->CreateSwizzle(value, pick);
      if (part == INVALID_VALUE_ID) {
        return failAt(expr, "the operand could not be selected apart" + builderReason());
      }
      parts->push_back(part);
    }
    return true;
  }

  /// Builds one value of `type` from the values of its components.
  bool joinComponents(SLType type, const std::vector<ValueID>& parts, const Expr& expr,
                      ValueID* out) {
    if (parts.size() == 1 && SLTypeComponentCount(type) <= 1) {
      *out = parts[0];
      return true;
    }
    *out = builder->CreateConstruct(type, parts);
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the result could not be built" + builderReason());
    }
    return true;
  }

  /// length(v): the square root of the sum of the squared components.
  bool buildLength(ValueID value, const Expr& expr, ValueID* out) {
    std::vector<ValueID> parts = {};
    if (!splitComponents(value, &parts, expr)) {
      return false;
    }
    ValueID sum = INVALID_VALUE_ID;
    for (const auto part : parts) {
      const auto squared = builder->CreateBinary(IRBinaryOp::Mul, part, part);
      if (squared == INVALID_VALUE_ID) {
        return failAt(expr, "the length operand could not be squared" + builderReason());
      }
      sum =
          sum == INVALID_VALUE_ID ? squared : builder->CreateBinary(IRBinaryOp::Add, sum, squared);
      if (sum == INVALID_VALUE_ID) {
        return failAt(expr, "the length operand could not be summed" + builderReason());
      }
    }
    return callMath(IRMathOp::Sqrt, {sum}, expr, out);
  }

  /// dot(a, b): the sum of the products of the components.
  bool buildDot(ValueID left, ValueID right, const Expr& expr, ValueID* out) {
    std::vector<ValueID> leftParts = {};
    std::vector<ValueID> rightParts = {};
    if (!splitComponents(left, &leftParts, expr) || !splitComponents(right, &rightParts, expr)) {
      return false;
    }
    ValueID sum = INVALID_VALUE_ID;
    for (size_t component = 0; component < leftParts.size(); ++component) {
      const auto product =
          builder->CreateBinary(IRBinaryOp::Mul, leftParts[component], rightParts[component]);
      if (product == INVALID_VALUE_ID) {
        return failAt(expr, "the dot operand could not be multiplied" + builderReason());
      }
      sum =
          sum == INVALID_VALUE_ID ? product : builder->CreateBinary(IRBinaryOp::Add, sum, product);
      if (sum == INVALID_VALUE_ID) {
        return failAt(expr, "the dot operand could not be summed" + builderReason());
      }
    }
    *out = sum;
    return true;
  }

  /// step(edge, x) as a value, without a branch: floor(clamp(x - edge + 1, 0, 1)) is exactly 1.0
  /// when x is at least the edge and 0.0 otherwise, so the form stays a pure expression that the
  /// statements around it may read anywhere. A branch would open a region inside an expression,
  /// which the surrounding control flow cannot merge.
  bool buildStep(ValueID edge, ValueID value, SLType type, const Expr& expr, ValueID* out) {
    const auto width = SLTypeComponentCount(type);
    std::vector<ValueID> parts = {};
    parts.reserve(width);
    for (size_t component = 0; component < width; ++component) {
      SwizzleMask pick = {};
      pick.count = 1;
      pick.components[0] = static_cast<uint8_t>(component);
      const auto edgePart = width <= 1 ? edge : builder->CreateSwizzle(edge, pick);
      const auto valuePart = width <= 1 ? value : builder->CreateSwizzle(value, pick);
      if (edgePart == INVALID_VALUE_ID || valuePart == INVALID_VALUE_ID) {
        return failAt(expr, "the step operand could not be selected apart" + builderReason());
      }
      const auto difference = builder->CreateBinary(IRBinaryOp::Sub, valuePart, edgePart);
      const auto shifted = builder->CreateBinary(IRBinaryOp::Add, difference, floatConstant(1));
      const auto low = builder->CreateBinary(IRBinaryOp::Max, shifted, floatConstant(0));
      const auto clamped = builder->CreateBinary(IRBinaryOp::Min, low, floatConstant(1));
      if (difference == INVALID_VALUE_ID || shifted == INVALID_VALUE_ID ||
          low == INVALID_VALUE_ID || clamped == INVALID_VALUE_ID) {
        return failAt(expr, "the step value could not be built" + builderReason());
      }
      ValueID floored = INVALID_VALUE_ID;
      if (!callMath(IRMathOp::Floor, {clamped}, expr, &floored)) {
        return false;
      }
      parts.push_back(floored);
    }
    if (width <= 1) {
      *out = parts[0];
      return true;
    }
    *out = builder->CreateConstruct(type, parts);
    if (*out == INVALID_VALUE_ID) {
      return failAt(expr, "the step result could not be built" + builderReason());
    }
    return true;
  }

  bool builtinCall(const Expr& expr, const std::string& name, ValueID* out) {
    std::vector<ValueID> args = {};
    for (const auto& argument : expr.args) {
      ValueID value = INVALID_VALUE_ID;
      if (!buildValue(*argument, &value)) {
        return false;
      }
      args.push_back(value);
    }
    const auto argCount = args.size();
    if (name == "texture") {
      if (argCount != 2) {
        return failAt(expr, "texture() takes a sampler and a coordinate");
      }
      if (!coerce(args[1], SLType::Float2, &args[1])) {
        return false;
      }
      *out = builder->CreateTextureSample(args[0], args[1]);
      return *out != INVALID_VALUE_ID;
    }
    if (name == "min" || name == "max") {
      if (argCount != 2) {
        return failAt(expr, name + "() takes two operands");
      }
      const auto type = typeOf(args[0]);
      if (!coerce(args[1], type, &args[1])) {
        return false;
      }
      *out = builder->CreateBinary(name == "min" ? IRBinaryOp::Min : IRBinaryOp::Max, args[0],
                                   args[1]);
      return *out != INVALID_VALUE_ID;
    }
    if (name == "clamp") {
      if (argCount != 3) {
        return failAt(expr, "clamp() takes a value and two bounds");
      }
      const auto type = typeOf(args[0]);
      if (!coerce(args[1], type, &args[1]) || !coerce(args[2], type, &args[2])) {
        return false;
      }
      const auto low = builder->CreateBinary(IRBinaryOp::Max, args[0], args[1]);
      *out = builder->CreateBinary(IRBinaryOp::Min, low, args[2]);
      return *out != INVALID_VALUE_ID;
    }
    if (name == "abs") {
      if (argCount != 1) {
        return failAt(expr, "abs() takes one operand");
      }
      const auto type = typeOf(args[0]);
      const auto negated = builder->CreateBinary(IRBinaryOp::Sub, zeroOf(type), args[0]);
      *out = builder->CreateBinary(IRBinaryOp::Max, args[0], negated);
      return *out != INVALID_VALUE_ID;
    }
    if (name == "mix") {
      if (argCount != 3) {
        return failAt(expr, "mix() takes two values and a weight");
      }
      const auto type = typeOf(args[0]);
      if (FamilyOf(typeOf(args[2])) == TypeFamily::Bool) {
        // mix(x, y, bvec) selects per component: the bool picks x where it is true and y where it
        // is false.
        const auto width = SLTypeComponentCount(type);
        if (width == 0 || typeOf(args[1]) != type ||
            SLTypeComponentCount(typeOf(args[2])) != width) {
          return failAt(expr, "mix() over a bool vector takes two values and a mask of one width");
        }
        std::vector<ValueID> left = {};
        std::vector<ValueID> right = {};
        std::vector<ValueID> mask = {};
        if (!splitComponents(args[0], &left, expr) || !splitComponents(args[1], &right, expr) ||
            !splitComponents(args[2], &mask, expr)) {
          return false;
        }
        const auto truth = builder->CreateBoolConstant(true);
        std::vector<ValueID> parts = {};
        for (size_t component = 0; component < mask.size(); ++component) {
          Test test = {};
          test.op = IRConditionOp::Equal;
          test.left = mask[component];
          test.right = truth;
          ValueID picked = INVALID_VALUE_ID;
          if (!selectValue(test, left[component], right[component], &picked, expr)) {
            return false;
          }
          parts.push_back(picked);
        }
        return joinComponents(type, parts, expr, out);
      }
      if (!coerce(args[1], type, &args[1]) || !coerce(args[2], SLType::Float, &args[2])) {
        return false;
      }
      const auto inverse = builder->CreateBinary(IRBinaryOp::Sub, floatConstant(1), args[2]);
      ValueID scaled = builder->CreateBinary(IRBinaryOp::Mul, args[0], inverse);
      if (SLTypeComponentCount(type) > 1) {
        const auto weight = builder->CreateConstruct(
            type, std::vector<ValueID>(SLTypeComponentCount(type), args[2]));
        scaled = builder->CreateBinary(
            IRBinaryOp::Mul, args[0],
            builder->CreateConstruct(type,
                                     std::vector<ValueID>(SLTypeComponentCount(type), inverse)));
        const auto second = builder->CreateBinary(IRBinaryOp::Mul, args[1], weight);
        *out = builder->CreateBinary(IRBinaryOp::Add, scaled, second);
        return *out != INVALID_VALUE_ID;
      }
      const auto second = builder->CreateBinary(IRBinaryOp::Mul, args[1], args[2]);
      *out = builder->CreateBinary(IRBinaryOp::Add, scaled, second);
      return *out != INVALID_VALUE_ID;
    }
    if (name == "all" || name == "any" || name == "not") {
      if (argCount != 1) {
        return failAt(expr, name + "() takes one operand");
      }
      const auto type = typeOf(args[0]);
      if (FamilyOf(type) != TypeFamily::Bool) {
        return failAt(expr, name + "() takes a bool operand");
      }
      std::vector<ValueID> parts = {};
      if (!splitComponents(args[0], &parts, expr)) {
        return false;
      }
      if (name == "not") {
        std::vector<ValueID> negated = {};
        for (const auto part : parts) {
          const auto value = builder->CreateLogical(IRLogicalOp::Not, {part});
          if (value == INVALID_VALUE_ID) {
            return failAt(expr, "the negation could not be built" + builderReason());
          }
          negated.push_back(value);
        }
        return joinComponents(type, negated, expr, out);
      }
      const auto op = name == "all" ? IRLogicalOp::And : IRLogicalOp::Or;
      ValueID folded = parts[0];
      for (size_t index = 1; index < parts.size(); ++index) {
        folded = builder->CreateLogical(op, {folded, parts[index]});
        if (folded == INVALID_VALUE_ID) {
          return failAt(expr, name + "() could not be built" + builderReason());
        }
      }
      *out = folded;
      return true;
    }
    if (name == "lessThan" || name == "lessThanEqual" || name == "greaterThan" ||
        name == "greaterThanEqual" || name == "equal" || name == "notEqual") {
      if (argCount != 2) {
        return failAt(expr, name + "() takes two operands");
      }
      const auto type = typeOf(args[0]);
      if (!coerce(args[1], type, &args[1])) {
        return false;
      }
      const auto op = name == "lessThan"           ? IRCompareOp::Less
                      : name == "lessThanEqual"    ? IRCompareOp::LessEqual
                      : name == "greaterThan"      ? IRCompareOp::Greater
                      : name == "greaterThanEqual" ? IRCompareOp::GreaterEqual
                      : name == "equal"            ? IRCompareOp::Equal
                                                   : IRCompareOp::NotEqual;
      *out = builder->CreateCompare(op, args[0], args[1]);
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the comparison could not be built" + builderReason());
      }
      return true;
    }
    if (name == "dot") {
      if (argCount != 2) {
        return failAt(expr, "dot() takes two operands");
      }
      if (typeOf(args[0]) != typeOf(args[1])) {
        return failAt(expr, "dot() takes two operands of one type");
      }
      return buildDot(args[0], args[1], expr, out);
    }
    if (name == "normalize" || name == "distance" || name == "cross" || name == "reflect" ||
        name == "refract" || name == "sign") {
      for (size_t index = 0; index < argCount; ++index) {
        if (!toFloat(args[index], expr, &args[index])) {
          return false;
        }
      }
      const auto type = typeOf(args[0]);
      const auto width = SLTypeComponentCount(type);
      if (width == 0) {
        return failAt(expr, name + "() takes float scalars or vectors");
      }
      if (name == "distance") {
        if (argCount != 2 || typeOf(args[1]) != type) {
          return failAt(expr, "distance() takes two operands of one type");
        }
        const auto difference = builder->CreateBinary(IRBinaryOp::Sub, args[0], args[1]);
        if (difference == INVALID_VALUE_ID) {
          return failAt(expr, "the distance operands do not subtract" + builderReason());
        }
        return buildLength(difference, expr, out);
      }
      if (name == "cross") {
        if (argCount != 2 || type != SLType::Float3 || typeOf(args[1]) != type) {
          return failAt(expr, "cross() takes two vec3 operands");
        }
        std::vector<ValueID> a = {};
        std::vector<ValueID> b = {};
        if (!splitComponents(args[0], &a, expr) || !splitComponents(args[1], &b, expr)) {
          return false;
        }
        // (a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x)
        const auto crossOf = [&](size_t j, size_t k) {
          const auto first = builder->CreateBinary(IRBinaryOp::Mul, a[j], b[k]);
          const auto second = builder->CreateBinary(IRBinaryOp::Mul, a[k], b[j]);
          return builder->CreateBinary(IRBinaryOp::Sub, first, second);
        };
        const auto parts = {crossOf(1, 2), crossOf(2, 0), crossOf(0, 1)};
        for (const auto part : parts) {
          if (part == INVALID_VALUE_ID) {
            return failAt(expr, "the cross product could not be built" + builderReason());
          }
        }
        return joinComponents(type, parts, expr, out);
      }
      if (name == "sign") {
        if (argCount != 1) {
          return failAt(expr, "sign() takes one operand");
        }
        // sign(x) is 1, -1 or 0: step(0, x) - step(0, -x) reads that without a branch.
        std::vector<ValueID> parts = {};
        if (!splitComponents(args[0], &parts, expr)) {
          return false;
        }
        std::vector<ValueID> signs = {};
        for (const auto part : parts) {
          ValueID positive = INVALID_VALUE_ID;
          ValueID negative = INVALID_VALUE_ID;
          const auto negated = builder->CreateBinary(IRBinaryOp::Sub, floatConstant(0), part);
          if (negated == INVALID_VALUE_ID ||
              !buildStep(floatConstant(0), part, SLType::Float, expr, &positive) ||
              !buildStep(floatConstant(0), negated, SLType::Float, expr, &negative)) {
            return false;
          }
          const auto sign = builder->CreateBinary(IRBinaryOp::Sub, positive, negative);
          if (sign == INVALID_VALUE_ID) {
            return failAt(expr, "the sign could not be built" + builderReason());
          }
          signs.push_back(sign);
        }
        return joinComponents(type, signs, expr, out);
      }
      if (name == "normalize") {
        if (argCount != 1) {
          return failAt(expr, "normalize() takes one operand");
        }
        ValueID length = INVALID_VALUE_ID;
        if (!buildLength(args[0], expr, &length)) {
          return false;
        }
        std::vector<ValueID> parts = {};
        if (!splitComponents(args[0], &parts, expr)) {
          return false;
        }
        std::vector<ValueID> scaled = {};
        for (const auto part : parts) {
          // The division is per component: the value is the one GLSL defines, not a reciprocal.
          const auto quotient = builder->CreateBinary(IRBinaryOp::Div, part, length);
          if (quotient == INVALID_VALUE_ID) {
            return failAt(expr, "the normalized component could not be built" + builderReason());
          }
          scaled.push_back(quotient);
        }
        return joinComponents(type, scaled, expr, out);
      }
      if (typeOf(args[1]) != type || (name == "reflect" ? argCount != 2 : argCount != 3)) {
        return failAt(expr, name + "() takes an incident and a normal of one type" +
                                (name == "refract" ? ", and a float ratio" : ""));
      }
      ValueID projected = INVALID_VALUE_ID;
      if (!buildDot(args[1], args[0], expr, &projected)) {
        return false;
      }
      std::vector<ValueID> incident = {};
      std::vector<ValueID> normal = {};
      if (!splitComponents(args[0], &incident, expr) || !splitComponents(args[1], &normal, expr)) {
        return false;
      }
      std::vector<ValueID> parts = {};
      if (name == "reflect") {
        // I - 2 * dot(N, I) * N
        const auto twice = builder->CreateBinary(IRBinaryOp::Mul, floatConstant(2), projected);
        if (twice == INVALID_VALUE_ID) {
          return failAt(expr, "the reflection could not be scaled" + builderReason());
        }
        for (size_t component = 0; component < incident.size(); ++component) {
          const auto along = builder->CreateBinary(IRBinaryOp::Mul, twice, normal[component]);
          const auto part = builder->CreateBinary(IRBinaryOp::Sub, incident[component], along);
          if (part == INVALID_VALUE_ID) {
            return failAt(expr, "the reflection could not be built" + builderReason());
          }
          parts.push_back(part);
        }
        return joinComponents(type, parts, expr, out);
      }
      // refract(I, N, eta): eta * I - (eta * dot(N, I) + sqrt(k)) * N, and zero when k is below
      // zero, which step(0, k) reads as one value without opening a region.
      if (argCount != 3 || typeOf(args[2]) != SLType::Float) {
        return failAt(expr, "refract() takes an incident, a normal and a float ratio");
      }
      const auto ratio = args[2];
      const auto ratioSquared = builder->CreateBinary(IRBinaryOp::Mul, ratio, ratio);
      const auto projectedSquared = builder->CreateBinary(IRBinaryOp::Mul, projected, projected);
      const auto oneMinus =
          builder->CreateBinary(IRBinaryOp::Sub, floatConstant(1), projectedSquared);
      const auto scaledTerm = builder->CreateBinary(IRBinaryOp::Mul, ratioSquared, oneMinus);
      const auto k = builder->CreateBinary(IRBinaryOp::Sub, floatConstant(1), scaledTerm);
      const auto clamped = builder->CreateBinary(IRBinaryOp::Max, k, floatConstant(0));
      if (ratioSquared == INVALID_VALUE_ID || projectedSquared == INVALID_VALUE_ID ||
          oneMinus == INVALID_VALUE_ID || scaledTerm == INVALID_VALUE_ID || k == INVALID_VALUE_ID ||
          clamped == INVALID_VALUE_ID) {
        return failAt(expr, "the refraction term could not be built" + builderReason());
      }
      ValueID root = INVALID_VALUE_ID;
      ValueID gate = INVALID_VALUE_ID;
      if (!callMath(IRMathOp::Sqrt, {clamped}, expr, &root) ||
          !buildStep(floatConstant(0), k, SLType::Float, expr, &gate)) {
        return false;
      }
      const auto along = builder->CreateBinary(IRBinaryOp::Mul, ratio, projected);
      const auto offset = builder->CreateBinary(IRBinaryOp::Add, along, root);
      if (along == INVALID_VALUE_ID || offset == INVALID_VALUE_ID) {
        return failAt(expr, "the refraction offset could not be built" + builderReason());
      }
      for (size_t component = 0; component < incident.size(); ++component) {
        const auto scaledIncident =
            builder->CreateBinary(IRBinaryOp::Mul, ratio, incident[component]);
        const auto alongNormal = builder->CreateBinary(IRBinaryOp::Mul, offset, normal[component]);
        const auto part = builder->CreateBinary(IRBinaryOp::Sub, scaledIncident, alongNormal);
        const auto gated = builder->CreateBinary(IRBinaryOp::Mul, part, gate);
        if (scaledIncident == INVALID_VALUE_ID || alongNormal == INVALID_VALUE_ID ||
            part == INVALID_VALUE_ID || gated == INVALID_VALUE_ID) {
          return failAt(expr, "the refraction could not be built" + builderReason());
        }
        parts.push_back(gated);
      }
      return joinComponents(type, parts, expr, out);
    }
    if (name == "length") {
      if (argCount != 1) {
        return failAt(expr, "length() takes one operand");
      }
      if (!toFloat(args[0], expr, &args[0])) {
        return false;
      }
      return buildLength(args[0], expr, out);
    }
    struct UnaryMath {
      const char* name;
      IRMathOp op;
    };
    static const UnaryMath kUnaryMath[] = {{"floor", IRMathOp::Floor},
                                           {"sqrt", IRMathOp::Sqrt},
                                           {"cos", IRMathOp::Cos},
                                           {"sin", IRMathOp::Sin},
                                           {"exp", IRMathOp::Exp},
                                           {"exp2", IRMathOp::Exp2},
                                           {"log", IRMathOp::Log},
                                           {"log2", IRMathOp::Log2},
                                           {"inversesqrt", IRMathOp::InverseSqrt},
                                           {"tan", IRMathOp::Tan},
                                           {"asin", IRMathOp::Asin},
                                           {"acos", IRMathOp::Acos}};
    for (const auto& entry : kUnaryMath) {
      if (name != entry.name) {
        continue;
      }
      if (argCount != 1) {
        return failAt(expr, name + "() takes one operand");
      }
      if (!toFloat(args[0], expr, &args[0])) {
        return false;
      }
      return mapMath(entry.op, args, expr, out);
    }
    if (name == "fract") {
      if (argCount != 1) {
        return failAt(expr, "fract() takes one operand");
      }
      if (!toFloat(args[0], expr, &args[0])) {
        return false;
      }
      ValueID floored = INVALID_VALUE_ID;
      if (!mapMath(IRMathOp::Floor, {args[0]}, expr, &floored)) {
        return false;
      }
      *out = builder->CreateBinary(IRBinaryOp::Sub, args[0], floored);
      return *out != INVALID_VALUE_ID;
    }
    if (name == "mod") {
      if (argCount != 2) {
        return failAt(expr, "mod() takes two operands");
      }
      if (!toFloat(args[0], expr, &args[0]) || !toFloat(args[1], expr, &args[1])) {
        return false;
      }
      const auto type = typeOf(args[0]);
      if (!coerce(args[1], type, &args[1])) {
        return false;
      }
      const auto quotient = builder->CreateBinary(IRBinaryOp::Div, args[0], args[1]);
      if (quotient == INVALID_VALUE_ID) {
        return failAt(expr, "the mod operands do not divide");
      }
      ValueID floored = INVALID_VALUE_ID;
      if (!mapMath(IRMathOp::Floor, {quotient}, expr, &floored)) {
        return false;
      }
      const auto product = builder->CreateBinary(IRBinaryOp::Mul, args[1], floored);
      *out = builder->CreateBinary(IRBinaryOp::Sub, args[0], product);
      return *out != INVALID_VALUE_ID;
    }
    if (name == "step") {
      if (argCount != 2) {
        return failAt(expr, "step() takes an edge and a value");
      }
      if (!toFloat(args[0], expr, &args[0]) || !toFloat(args[1], expr, &args[1])) {
        return false;
      }
      const auto type = typeOf(args[1]);
      if (!coerce(args[0], type, &args[0])) {
        return false;
      }
      return buildStep(args[0], args[1], type, expr, out);
    }
    if (name == "textureLod") {
      if (argCount != 3) {
        return failAt(expr, "textureLod() takes a sampler, a coordinate and a level");
      }
      ValueID sampler = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[0], &sampler)) {
        return false;
      }
      if (!SLTypeInfoOf(typeOf(sampler)).sampler) {
        return failAt(expr, "textureLod() takes a sampler as its first operand");
      }
      ValueID coordinate = INVALID_VALUE_ID;
      ValueID level = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[1], &coordinate) ||
          !coerce(coordinate, SLType::Float2, &coordinate) || !buildValue(*expr.args[2], &level) ||
          !coerce(level, SLType::Float, &level)) {
        return false;
      }
      *out = builder->CreateTextureSampleLod(sampler, coordinate, level);
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the explicit-level read could not be built" + builderReason());
      }
      return true;
    }
    if (name == "textureSize") {
      if (argCount != 2) {
        return failAt(expr, "textureSize() takes a sampler and a level");
      }
      ValueID sampler = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[0], &sampler)) {
        return false;
      }
      if (!SLTypeInfoOf(typeOf(sampler)).sampler) {
        return failAt(expr, "textureSize() takes a sampler as its first operand");
      }
      ValueID level = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[1], &level) || !coerce(level, SLType::Int, &level)) {
        return false;
      }
      *out = builder->CreateTextureSize(sampler, level);
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the texture size query could not be built" + builderReason());
      }
      return true;
    }
    if (name == "textureGrad") {
      if (argCount != 4) {
        return failAt(expr, "textureGrad() takes a sampler, a coordinate and two gradients");
      }
      ValueID sampler = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[0], &sampler)) {
        return false;
      }
      if (!SLTypeInfoOf(typeOf(sampler)).sampler) {
        return failAt(expr, "textureGrad() takes a sampler as its first operand");
      }
      ValueID coordinate = INVALID_VALUE_ID;
      ValueID dPdx = INVALID_VALUE_ID;
      ValueID dPdy = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[1], &coordinate) ||
          !coerce(coordinate, SLType::Float2, &coordinate) || !buildValue(*expr.args[2], &dPdx) ||
          !coerce(dPdx, SLType::Float2, &dPdx) || !buildValue(*expr.args[3], &dPdy) ||
          !coerce(dPdy, SLType::Float2, &dPdy)) {
        return false;
      }
      *out = builder->CreateTextureSampleGrad(sampler, coordinate, dPdx, dPdy);
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the gradient read could not be built" + builderReason());
      }
      return true;
    }
    if (name == "texelFetch") {
      if (argCount != 3) {
        return failAt(expr, "texelFetch() takes a sampler, an ivec2 coordinate and a level");
      }
      ValueID sampler = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[0], &sampler)) {
        return false;
      }
      if (!SLTypeInfoOf(typeOf(sampler)).sampler) {
        return failAt(expr, "texelFetch() takes a sampler as its first operand");
      }
      ValueID coordinate = INVALID_VALUE_ID;
      ValueID level = INVALID_VALUE_ID;
      if (!buildValue(*expr.args[1], &coordinate) ||
          !coerce(coordinate, SLType::Int2, &coordinate) || !buildValue(*expr.args[2], &level) ||
          !coerce(level, SLType::Int, &level)) {
        return false;
      }
      *out = builder->CreateTextureFetch(sampler, coordinate, level);
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the texel read could not be built" + builderReason());
      }
      return true;
    }
    if (name == "dFdx" || name == "dFdy" || name == "fwidth") {
      if (argCount != 1) {
        return failAt(expr, name + "() takes one operand");
      }
      if (!toFloat(args[0], expr, &args[0])) {
        return false;
      }
      const auto op = name == "dFdx"   ? IRDerivativeOp::Dx
                      : name == "dFdy" ? IRDerivativeOp::Dy
                                       : IRDerivativeOp::Fwidth;
      *out = builder->CreateDerivative(op, args[0]);
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the derivative could not be built" + builderReason());
      }
      return true;
    }
    if (name == "transpose") {
      if (argCount != 1) {
        return failAt(expr, "transpose() takes one operand");
      }
      const auto type = typeOf(args[0]);
      const auto dimension = SLTypeInfoOf(type).dimension;
      if (dimension == 0) {
        return failAt(expr, "transpose() takes a square matrix");
      }
      // The transpose is built from the columns: column j of the result is component j of every
      // column of the operand.
      std::vector<ValueID> columns = {};
      for (size_t column = 0; column < dimension; ++column) {
        const auto source =
            builder->MatrixColumn(args[0], intConstant(static_cast<int32_t>(column)));
        if (source == INVALID_VALUE_ID) {
          return failAt(expr, "the transpose could not read a column" + builderReason());
        }
        columns.push_back(source);
      }
      std::vector<ValueID> resultColumns = {};
      const auto columnType = VectorTypeOf(FamilyOf(type), dimension);
      for (size_t row = 0; row < dimension; ++row) {
        std::vector<ValueID> parts = {};
        for (size_t column = 0; column < dimension; ++column) {
          SwizzleMask pick = {};
          pick.count = 1;
          pick.components[0] = static_cast<uint8_t>(row);
          const auto element = builder->CreateSwizzle(columns[column], pick);
          if (element == INVALID_VALUE_ID) {
            return failAt(expr, "the transpose could not read a component" + builderReason());
          }
          parts.push_back(element);
        }
        const auto resultColumn = builder->CreateConstruct(columnType, parts);
        if (resultColumn == INVALID_VALUE_ID) {
          return failAt(expr, "the transpose could not build a column" + builderReason());
        }
        resultColumns.push_back(resultColumn);
      }
      *out = builder->CreateConstruct(type, resultColumns);
      if (*out == INVALID_VALUE_ID) {
        return failAt(expr, "the transpose could not be built" + builderReason());
      }
      return true;
    }
    if (name == "atan") {
      if (argCount == 1) {
        if (!toFloat(args[0], expr, &args[0])) {
          return false;
        }
        return mapMath(IRMathOp::Atan, args, expr, out);
      }
      if (argCount != 2) {
        return failAt(expr, "atan() takes one or two operands");
      }
      if (!toFloat(args[0], expr, &args[0]) || !toFloat(args[1], expr, &args[1])) {
        return false;
      }
      const auto type = typeOf(args[0]);
      if (!coerce(args[1], type, &args[1])) {
        return false;
      }
      return mapMath(IRMathOp::Atan2, args, expr, out);
    }
    if (name == "pow") {
      if (argCount != 2) {
        return failAt(expr, "pow() takes a base and an exponent");
      }
      if (!coerce(args[0], SLType::Float, &args[0]) || !coerce(args[1], SLType::Float, &args[1])) {
        return false;
      }
      return callOperator(OperatorID::Pow, args, expr, out);
    }
    if (name == "smoothstep") {
      if (argCount != 3) {
        return failAt(expr, "smoothstep() takes two edges and a value");
      }
      if (!toFloat(args[0], expr, &args[0]) || !toFloat(args[1], expr, &args[1]) ||
          !toFloat(args[2], expr, &args[2])) {
        return false;
      }
      const auto type = typeOf(args[2]);
      if (!coerce(args[0], type, &args[0]) || !coerce(args[1], type, &args[1])) {
        return false;
      }
      if (SLTypeComponentCount(type) <= 1) {
        return callOperator(OperatorID::SmoothStep, args, expr, out);
      }
      // The operator takes scalars, so a vector meets it one component at a time.
      std::vector<ValueID> low = {};
      std::vector<ValueID> high = {};
      std::vector<ValueID> value = {};
      if (!splitComponents(args[0], &low, expr) || !splitComponents(args[1], &high, expr) ||
          !splitComponents(args[2], &value, expr)) {
        return false;
      }
      std::vector<ValueID> parts = {};
      for (size_t component = 0; component < value.size(); ++component) {
        ValueID part = INVALID_VALUE_ID;
        if (!callOperator(OperatorID::SmoothStep,
                          {low[component], high[component], value[component]}, expr, &part)) {
          return false;
        }
        parts.push_back(part);
      }
      return joinComponents(type, parts, expr, out);
    }
    return failAt(expr, "the builtin '" + name + "' is not lowered by the runtime front end");
  }

  /// What a member path names. A member of a struct resolves to its field binding, one member
  /// at a time; a component selection on a value keeps the binding of the value it selects from,
  /// which is what a component write needs.
  struct MemberPath {
    Binding* binding = nullptr;
    bool member = false;
    bool missing = false;
  };

  /// Makes the binding an argument names writable: a value that was never assigned becomes a slot
  /// holding its value, so a write-back has somewhere to land. A varying or a uniform stays what
  /// it is and is refused.
  bool promoteToSlot(Binding* binding, const Expr& at) {
    if (binding->kind == Binding::Kind::Struct) {
      for (auto& field : binding->fields) {
        if (!promoteToSlot(&field, at)) {
          return false;
        }
      }
      return true;
    }
    if (binding->kind == Binding::Kind::Slot) {
      return true;
    }
    if (binding->kind != Binding::Kind::Value || binding->varying || binding->uniformArray) {
      return failAt(at, "the argument is not a variable that can be written");
    }
    const auto slot = builder->CreateSlot(binding->type, "argument");
    if (slot == 0) {
      return failAt(at, "the argument could not be stored" + builderReason());
    }
    AssignWholeSlot(slot, binding->type, binding->value);
    binding->kind = Binding::Kind::Slot;
    binding->slot = slot;
    return true;
  }

  MemberPath resolveMemberPath(const Expr& expr) {
    if (expr.kind == ExprKind::Identifier) {
      return {find(expr.name), false, false};
    }
    if (expr.kind == ExprKind::Index) {
      // An element of a local array reads like the variable it is.
      auto* element = localArrayElement(expr);
      return {element, false, false};
    }
    if (expr.kind != ExprKind::Swizzle) {
      return {};
    }
    const auto base = resolveMemberPath(*expr.args[0]);
    if (base.binding == nullptr || base.missing || base.binding->kind != Binding::Kind::Struct) {
      return {base.binding, false, base.missing};
    }
    for (size_t index = 0; index < base.binding->declaration->fields.size(); ++index) {
      if (base.binding->declaration->fields[index].name == expr.name) {
        return {&base.binding->fields[index], true, false};
      }
    }
    return {nullptr, false, true};
  }

  /// An assignment. A struct is assigned as a whole: from a struct of the same type or from a
  /// constructor, each field on its own.
  bool assignExpr(const Expr& target, const Expr& valueExpr) {
    const auto path = resolveMemberPath(target);
    if (path.missing) {
      return failAt(target, "the struct '" + RootName(target, nullptr) + "' has no field '" +
                                target.name + "'");
    }
    if (path.binding != nullptr && path.binding->kind == Binding::Kind::Struct) {
      return copyStruct(*path.binding, valueExpr, target);
    }
    ValueID value = INVALID_VALUE_ID;
    if (!buildValue(valueExpr, &value)) {
      return false;
    }
    return assignTarget(target, value);
  }

  bool copyStruct(const Binding& target, const Expr& valueExpr, const Expr& at) {
    const auto source = resolveMemberPath(valueExpr);
    if (source.binding != nullptr && source.binding->kind == Binding::Kind::Struct) {
      if (source.binding->declaration != target.declaration) {
        return failAt(at, "a struct is assigned a struct of another type");
      }
      for (size_t index = 0; index < target.fields.size(); ++index) {
        if (!copyBinding(target.fields[index], source.binding->fields[index], at)) {
          return false;
        }
      }
      return true;
    }
    if (valueExpr.kind == ExprKind::Construct && valueExpr.type.kind == TypeRef::Kind::Struct &&
        valueExpr.type.name == target.declaration->name) {
      if (valueExpr.args.size() != target.declaration->fields.size()) {
        return failAt(
            at, "the constructor takes " + std::to_string(target.declaration->fields.size()) +
                    " components but its operands supply " + std::to_string(valueExpr.args.size()));
      }
      for (size_t index = 0; index < target.fields.size(); ++index) {
        if (!assignFieldValue(target.fields[index], *valueExpr.args[index])) {
          return false;
        }
      }
      return true;
    }
    return failAt(at, "a struct is assigned a struct of the same type or one of its constructors");
  }

  bool copyBinding(const Binding& target, const Binding& source, const Expr& at) {
    if (target.kind == Binding::Kind::Struct) {
      if (source.kind != Binding::Kind::Struct || source.declaration != target.declaration) {
        return failAt(at, "a struct is assigned a struct of another type");
      }
      for (size_t index = 0; index < target.fields.size(); ++index) {
        if (!copyBinding(target.fields[index], source.fields[index], at)) {
          return false;
        }
      }
      return true;
    }
    if (target.kind != Binding::Kind::Slot) {
      return failAt(at, "a field of the assigned struct is never assigned");
    }
    ValueID value = INVALID_VALUE_ID;
    if (source.kind == Binding::Kind::Slot) {
      value = builder->ReadSlot(source.slot);
    } else if (source.kind == Binding::Kind::Value) {
      value = source.value;
    }
    if (value == INVALID_VALUE_ID) {
      return failAt(at, "the assigned struct could not be read" + builderReason());
    }
    AssignWholeSlot(target.slot, target.type, value);
    return true;
  }

  bool assignFieldValue(const Binding& target, const Expr& argument) {
    if (target.kind == Binding::Kind::Struct) {
      return copyStruct(target, argument, argument);
    }
    if (target.kind != Binding::Kind::Slot) {
      return failAt(argument, "a field of the assigned struct is never assigned");
    }
    ValueID value = INVALID_VALUE_ID;
    if (!buildValue(argument, &value) || !coerce(value, target.type, &value)) {
      return false;
    }
    AssignWholeSlot(target.slot, target.type, value);
    return true;
  }

  bool assignTarget(const Expr& target, ValueID value) {
    if (target.kind == ExprKind::Identifier) {
      if (target.name == "gl_Position") {
        if (stage != ShaderStage::Vertex) {
          return failAt(target, "gl_Position is written from the vertex stage");
        }
        if (!coerce(value, SLType::Float4, &value)) {
          return false;
        }
        builder->StorePosition(value);
        return true;
      }
      if (!colorOutputName.empty() && target.name == colorOutputName) {
        if (stage != ShaderStage::Fragment) {
          return failAt(target, "the color output is written from the fragment stage");
        }
        if (!coerce(value, SLType::Float4, &value)) {
          return false;
        }
        builder->StoreColorOutput(value);
        return true;
      }
      const auto* binding = find(target.name);
      if (binding == nullptr) {
        return failAt(target, "'" + target.name + "' is not declared");
      }
      if (binding->kind == Binding::Kind::Slot) {
        if (!coerce(value, binding->type, &value)) {
          return false;
        }
        AssignWholeSlot(binding->slot, binding->type, value);
        return true;
      }
      if (binding->kind == Binding::Kind::Value && binding->varying) {
        if (stage != ShaderStage::Vertex) {
          return failAt(target, "a varying is written from the vertex stage");
        }
        if (!coerce(value, binding->type, &value)) {
          return false;
        }
        builder->StoreVarying(binding->value, value);
        return true;
      }
      return failAt(target, "'" + target.name + "' cannot be assigned");
    }
    if (target.kind == ExprKind::Swizzle) {
      const auto name = RootName(*target.args[0], nullptr);
      const auto path = resolveMemberPath(target);
      if (path.missing) {
        return failAt(target, "the struct '" + name + "' has no field '" + target.name + "'");
      }
      // A member of a struct, at any depth, is a whole value written into its slot.
      if (path.member) {
        if (path.binding->kind != Binding::Kind::Slot) {
          return failAt(target, "the field '" + target.name + "' is never assigned");
        }
        if (!coerce(value, path.binding->type, &value)) {
          return false;
        }
        AssignWholeSlot(path.binding->slot, path.binding->type, value);
        return true;
      }
      // Otherwise the target selects components of the value its base names.
      const auto* binding = path.binding;
      if (binding == nullptr) {
        return failAt(target, "'" + name + "' is not declared");
      }
      if (binding->kind != Binding::Kind::Slot) {
        return failAt(target, "'" + name + "' cannot be assigned by component");
      }
      SwizzleMask mask = {};
      if (!ParseSwizzleMask(target.name, &mask)) {
        return failAt(target, "'" + target.name + "' is not a component selection");
      }
      const auto componentType = VectorTypeOf(FamilyOf(binding->type), mask.count);
      if (!coerce(value, componentType, &value)) {
        return false;
      }
      // A merge or a loop argument leaves the whole value in every component, so a component write
      // would mix a scalar with a vector and the slot could no longer be rebuilt. Reading the slot
      // and writing its components back keeps every component a scalar.
      const auto whole = builder->ReadSlot(binding->slot);
      if (whole == INVALID_VALUE_ID) {
        return failAt(target, "the assigned variable could not be read" + builderReason());
      }
      AssignWholeSlot(binding->slot, binding->type, whole);
      builder->AssignSlotComponent(binding->slot, mask, value);
      return true;
    }
    if (const auto* element = localArrayElement(target); element != nullptr) {
      if (element->kind != Binding::Kind::Slot) {
        return failAt(target, "the array element is never assigned");
      }
      if (!coerce(value, element->type, &value)) {
        return false;
      }
      AssignWholeSlot(element->slot, element->type, value);
      return true;
    }
    if (target.kind == ExprKind::Index && target.args[0]->kind == ExprKind::Identifier) {
      const auto& base = *target.args[0];
      const auto* binding = find(base.name);
      if (binding != nullptr && binding->kind == Binding::Kind::LocalArray) {
        int32_t constant = 0;
        if (evalConstantInt(*target.args[1], &constant)) {
          return failAt(target, "a local array is indexed by a constant inside its length");
        }
        return assignLocalArrayDynamic(target, *binding, value);
      }
      if (binding != nullptr && binding->kind == Binding::Kind::SamplerArray) {
        return failAt(target, "a sampler cannot be assigned");
      }
      int32_t constant = 0;
      if (binding != nullptr &&
          (binding->kind == Binding::Kind::Value || binding->kind == Binding::Kind::Slot) &&
          SLTypeComponentCount(binding->type) > 0) {
        const auto path = resolveMemberPath(base);
        if (path.binding == nullptr || !promoteToSlot(path.binding, target)) {
          return failAt(target, "the vector could not be made writable" + builderReason());
        }
        const auto width = static_cast<size_t>(SLTypeComponentCount(binding->type));
        const auto scalar = VectorTypeOf(FamilyOf(binding->type), 1);
        if (!coerce(value, scalar, &value)) {
          return false;
        }
        const auto writeComponent = [&](size_t position) {
          SwizzleMask targetMask = {};
          targetMask.count = 1;
          targetMask.components[0] = static_cast<uint8_t>(position);
          builder->AssignSlotComponent(path.binding->slot, targetMask, value);
        };
        if (evalConstantInt(*target.args[1], &constant)) {
          if (constant < 0 || static_cast<size_t>(constant) >= width) {
            return failAt(target, "the index is outside the vector '" + base.name + "'");
          }
          writeComponent(static_cast<size_t>(constant));
          return true;
        }
        ValueID indexValue = INVALID_VALUE_ID;
        if (!buildValue(*target.args[1], &indexValue)) {
          return false;
        }
        if (typeOf(indexValue) != SLType::Int) {
          return failAt(target, "a vector is indexed by an int");
        }
        for (size_t position = 0; position < width; ++position) {
          Test test = {};
          if (!matchIndexTest(indexValue, position, &test, target)) {
            return false;
          }
          ProgramIRBuilder::IfScope scope(builder, test.op, test.left, test.right);
          if (!scope.opened()) {
            return failAt(target, "the vector component branch could not open" + builderReason());
          }
          writeComponent(position);
        }
        return true;
      }
      if (binding == nullptr || binding->kind != Binding::Kind::ArrayVarying ||
          !evalConstantInt(*target.args[1], &constant) || constant < 0 ||
          static_cast<size_t>(constant) >= binding->elements.size()) {
        return failAt(target, "an array varying is assigned by a constant index");
      }
      if (stage != ShaderStage::Vertex) {
        return failAt(target, "a varying is written from the vertex stage");
      }
      if (!coerce(value, binding->type, &value)) {
        return false;
      }
      builder->StoreVarying(binding->elements[static_cast<size_t>(constant)], value);
      return true;
    }
    return failAt(target, "the assignment target is not supported");
  }

  const Module* module = nullptr;
  ShaderStage stage = ShaderStage::Fragment;
  ProgramIRBuilder* builder = nullptr;
  std::string* error = nullptr;
  /// The last source position the lowering read, so a step that fails without a message still
  /// names where it stood.
  int lastLine = 1;
  int lastColumn = 1;
  std::vector<std::unordered_map<std::string, Binding>> scopes = {};
  std::unordered_map<std::string, const FunctionDecl*> functions = {};
  std::unordered_map<std::string, const StructDecl*> structs = {};
  std::unordered_map<std::string, double> constantValues = {};
  std::unordered_set<std::string> assignedRoots = {};
  /// The names a call writes back into, and the paths of the members it writes back into.
  std::unordered_set<std::string> writeBackRoots = {};
  /// The break flag of every switch that is open, innermost last. A break sets the innermost one.
  std::vector<uint32_t> switchBreaks = {};
  std::unordered_set<std::string> writeBackPaths = {};
  std::unordered_set<std::string> assignedPaths = {};
  std::vector<LoopFlow> loopStack = {};
  std::vector<std::string> callStack = {};
  std::string colorOutputName = {};
  uint32_t returnFlag = 0;
  uint32_t returnSlot = 0;
  /// The struct a function returns, with one slot per field; null for a scalar or vector return.
  const StructDecl* returnStruct = nullptr;
  std::vector<uint32_t> returnFieldSlots = {};
  /// Where a call that returns a struct puts its fields; null when the caller wanted a value.
  Binding* structResult = nullptr;
  SLType returnType = SLType::Void;
  bool hasReturnValue = false;
};

}  // namespace

bool LowerStage(const Module& module, ShaderStage stage, ProgramIRBuilder* builder,
                std::string* error) {
  Lowering lowering(&module, stage, builder, error);
  if (lowering.run()) {
    return true;
  }
  lowering.reportSilence();
  return false;
}

}  // namespace glslfront
}  // namespace tgfx
