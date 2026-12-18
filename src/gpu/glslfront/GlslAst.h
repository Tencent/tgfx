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

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tgfx {
namespace glslfront {

/// One GLSL type as the source spells it. The front end keeps the spelling's shape and resolves it
/// to an SLType while lowering, so a type the IR cannot carry is refused with the source's own name
/// instead of a mapping table's index.
struct TypeRef {
  enum class Kind : uint8_t {
    Void,
    Float,
    Int,
    Uint,
    Bool,
    Vector,
    Matrix,
    Sampler2D,
    SamplerRect,
    SamplerExternal,
    Struct,
  };

  Kind kind = Kind::Void;
  /// A vector of bools, which `intVector` marks for the integer ones and `uintVector` for the
  /// unsigned ones.
  bool boolVector = false;
  bool uintVector = false;
  /// The component count of a vector or the dimension of a matrix; one for a scalar.
  uint8_t width = 1;
  /// Whether a vector carries integers.
  bool intVector = false;
  /// The declared name of a struct type.
  std::string name = {};

  bool isScalar() const {
    return kind == Kind::Float || kind == Kind::Int || kind == Kind::Bool;
  }

  bool isSampler() const {
    return kind == Kind::Sampler2D || kind == Kind::SamplerRect || kind == Kind::SamplerExternal;
  }

  bool isNumeric() const {
    return kind == Kind::Float || kind == Kind::Int || kind == Kind::Vector || kind == Kind::Matrix;
  }

  std::string spelling() const;
};

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

enum class ExprKind : uint8_t {
  IntLiteral,
  FloatLiteral,
  BoolLiteral,
  Identifier,
  Binary,
  Unary,
  Assign,
  Ternary,
  Call,
  Construct,
  Index,
  Swizzle,
};

/// One expression node. The operands of every kind live in `args`, and the operator spelling in
/// `name`, so the lowerer reads one shape per kind instead of a field per operator.
struct Expr {
  ExprKind kind = ExprKind::IntLiteral;
  int line = 1;
  int column = 1;
  int32_t intValue = 0;
  double floatValue = 0;
  bool boolValue = false;
  /// An integer literal written with the unsigned suffix.
  bool unsignedLiteral = false;
  /// The identifier, the operator spelling, the callee name or the swizzle spelling.
  std::string name = {};
  /// The target type of a constructor.
  TypeRef type = {};
  /// The length an array constructor builds.
  uint32_t arrayCount = 0;
  /// Binary: left, right. Unary and postfix: the operand. Ternary: condition, then, else.
  /// Assign: target, source. Call and construct: the arguments. Index: array, index.
  std::vector<ExprPtr> args = {};
  /// Whether a unary operator was written before its operand.
  bool prefix = true;
};

struct Stmt;
using StmtPtr = std::unique_ptr<Stmt>;

/// One case label of a switch, and the statements that follow it. A group with no label is the
/// default one.
struct SwitchCase {
  ExprPtr label = {};
  std::vector<StmtPtr> body = {};
};

enum class StmtKind : uint8_t {
  Block,
  If,
  For,
  /// A do-while: its body runs once before its condition is read.
  Do,
  Return,
  Break,
  Continue,
  Discard,
  Expression,
  Declaration,
  Switch,
  Empty,
};

struct Stmt {
  StmtKind kind = StmtKind::Empty;
  int line = 1;
  int column = 1;
  /// The statements of a block, the body of a loop or the then-branch of a branch.
  std::vector<StmtPtr> body = {};
  /// The else-branch of a branch.
  std::vector<StmtPtr> elseBody = {};
  /// The condition of a branch or a loop, the value of a return or the expression of a statement.
  ExprPtr expr = {};
  /// The initializer statement and the update expression of a for loop.
  StmtPtr init = {};
  ExprPtr update = {};
  /// A declaration statement.
  TypeRef declType = {};
  std::string declName = {};
  uint32_t arrayCount = 0;
  ExprPtr initializer = {};
  /// A switch: its selector is in `expr` and its groups are in source order.
  std::vector<SwitchCase> cases = {};
};

enum class Storage : uint8_t {
  None,
  In,
  Out,
  Uniform,
  Const,
};

/// The qualifiers one declaration carries.
struct Qualifiers {
  Storage storage = Storage::None;
  /// The parameter is inout: it is copied in and written back, where `out` only writes back.
  bool inout = false;
  bool flat = false;
  bool highp = false;
  bool mediump = false;
  bool lowp = false;
  /// An explicit layout(location = N) or layout(binding = N); negative when the source states none.
  int location = -1;
  int binding = -1;
};

/// One declared variable: a global, a uniform block member, a struct field or a parameter.
struct GlobalVar {
  Qualifiers qualifiers = {};
  TypeRef type = {};
  std::string name = {};
  /// The element count of an array declaration; zero declares a single value.
  uint32_t arrayCount = 0;
  ExprPtr initializer = {};
  int line = 1;
  int column = 1;
};

struct UniformBlock {
  std::string name = {};
  int binding = -1;
  std::vector<GlobalVar> members = {};
  int line = 1;
  int column = 1;
};

struct StructDecl {
  std::string name = {};
  std::vector<GlobalVar> fields = {};
  int line = 1;
  int column = 1;
};

struct FunctionDecl {
  TypeRef returnType = {};
  std::string name = {};
  std::vector<GlobalVar> params = {};
  StmtPtr body = {};
  int line = 1;
  int column = 1;
};

/// One parsed translation unit.
struct Module {
  std::string version = {};
  std::vector<GlobalVar> globals = {};
  std::vector<UniformBlock> blocks = {};
  std::vector<StructDecl> structs = {};
  std::vector<FunctionDecl> functions = {};
};

}  // namespace glslfront
}  // namespace tgfx
