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

#include "gpu/glslfront/GlslParser.h"
#include <utility>

namespace tgfx {
namespace glslfront {
namespace {

bool IsBuiltinTypeName(const std::string& name) {
  return name == "void" || name == "float" || name == "int" || name == "bool" || name == "vec2" ||
         name == "vec3" || name == "vec4" || name == "ivec2" || name == "ivec3" ||
         name == "ivec4" || name == "bvec2" || name == "bvec3" || name == "bvec4" ||
         name == "uint" || name == "uvec2" || name == "uvec3" || name == "uvec4" ||
         name == "mat2" || name == "mat3" || name == "mat4" || name == "sampler2D" ||
         name == "sampler2DRect" || name == "samplerExternalOES";
}

bool IsQualifierWord(const std::string& name) {
  return name == "in" || name == "out" || name == "inout" || name == "uniform" || name == "const" ||
         name == "flat" || name == "highp" || name == "mediump" || name == "lowp" ||
         name == "layout";
}

class Parser {
 public:
  Parser(const std::vector<Token>* tokens, Module* module, std::string* error)
      : tokens(tokens), module(module), error(error) {
  }

  bool parse() {
    while (!atEnd()) {
      if (acceptPunct(";")) {
        continue;
      }
      if (!parseGlobal()) {
        return false;
      }
    }
    return true;
  }

 private:
  const Token& peek(size_t offset = 0) const {
    const auto index = cursor + offset;
    return index < tokens->size() ? (*tokens)[index] : tokens->back();
  }

  bool atEnd() const {
    return peek().kind == TokenKind::End;
  }

  bool isPunct(const char* text, size_t offset = 0) const {
    const auto& token = peek(offset);
    return token.kind == TokenKind::Punct && token.text == text;
  }

  bool isWord(const char* text, size_t offset = 0) const {
    const auto& token = peek(offset);
    return token.kind == TokenKind::Identifier && token.text == text;
  }

  Token take() {
    const auto& token = peek();
    if (!atEnd()) {
      ++cursor;
    }
    return token;
  }

  bool acceptPunct(const char* text) {
    if (!isPunct(text)) {
      return false;
    }
    ++cursor;
    return true;
  }

  bool acceptWord(const char* text) {
    if (!isWord(text)) {
      return false;
    }
    ++cursor;
    return true;
  }

  bool fail(const Token& token, const std::string& message) {
    *error = std::to_string(token.line) + ":" + std::to_string(token.column) + ": " + message;
    return false;
  }

  bool expectPunct(const char* text) {
    if (acceptPunct(text)) {
      return true;
    }
    return fail(peek(), std::string("expected '") + text + "'");
  }

  bool isStructName(const std::string& name) const {
    for (const auto& declaration : module->structs) {
      if (declaration.name == name) {
        return true;
      }
    }
    return false;
  }

  bool parseType(TypeRef* type) {
    const auto token = peek();
    if (token.kind != TokenKind::Identifier) {
      return fail(token, "expected a type name");
    }
    const auto& name = token.text;
    if (name == "void") {
      type->kind = TypeRef::Kind::Void;
    } else if (name == "float") {
      type->kind = TypeRef::Kind::Float;
    } else if (name == "int") {
      type->kind = TypeRef::Kind::Int;
    } else if (name == "uint") {
      type->kind = TypeRef::Kind::Uint;
    } else if (name.size() == 5 && name.compare(0, 4, "uvec") == 0 && name[4] >= '2' &&
               name[4] <= '4') {
      type->kind = TypeRef::Kind::Vector;
      type->width = static_cast<uint8_t>(name[4] - '0');
      type->uintVector = true;
    } else if (name == "bool") {
      type->kind = TypeRef::Kind::Bool;
    } else if (name.size() == 4 && name.compare(0, 3, "vec") == 0 && name[3] >= '2' &&
               name[3] <= '4') {
      type->kind = TypeRef::Kind::Vector;
      type->width = static_cast<uint8_t>(name[3] - '0');
      type->intVector = false;
    } else if (name.size() == 5 && name.compare(0, 4, "bvec") == 0 && name[4] >= '2' &&
               name[4] <= '4') {
      type->kind = TypeRef::Kind::Vector;
      type->width = static_cast<uint8_t>(name[4] - '0');
      type->boolVector = true;
    } else if (name.size() == 5 && name.compare(0, 4, "ivec") == 0 && name[4] >= '2' &&
               name[4] <= '4') {
      type->kind = TypeRef::Kind::Vector;
      type->width = static_cast<uint8_t>(name[4] - '0');
      type->intVector = true;
    } else if (name.size() == 4 && name.compare(0, 3, "mat") == 0 && name[3] >= '2' &&
               name[3] <= '4') {
      type->kind = TypeRef::Kind::Matrix;
      type->width = static_cast<uint8_t>(name[3] - '0');
    } else if (name == "sampler2D") {
      type->kind = TypeRef::Kind::Sampler2D;
    } else if (name == "sampler2DRect") {
      type->kind = TypeRef::Kind::SamplerRect;
    } else if (name == "samplerExternalOES") {
      type->kind = TypeRef::Kind::SamplerExternal;
    } else if (isStructName(name)) {
      type->kind = TypeRef::Kind::Struct;
      type->name = name;
    } else {
      return fail(token, "'" + name + "' is not a type this front end knows");
    }
    ++cursor;
    return true;
  }

  bool looksLikeType(size_t offset = 0) const {
    const auto& token = peek(offset);
    return token.kind == TokenKind::Identifier &&
           (IsBuiltinTypeName(token.text) || isStructName(token.text));
  }

  /// Reads the qualifiers a declaration carries. Returns false only on a malformed layout.
  bool parseQualifiers(Qualifiers* qualifiers) {
    while (peek().kind == TokenKind::Identifier && IsQualifierWord(peek().text)) {
      const auto token = take();
      if (token.text == "in") {
        qualifiers->storage = Storage::In;
      } else if (token.text == "out") {
        qualifiers->storage = Storage::Out;
      } else if (token.text == "inout") {
        qualifiers->storage = Storage::In;
        qualifiers->inout = true;
        qualifiers->flat = qualifiers->flat;
        inoutSeen = true;
      } else if (token.text == "uniform") {
        qualifiers->storage = Storage::Uniform;
      } else if (token.text == "const") {
        qualifiers->storage = Storage::Const;
      } else if (token.text == "flat") {
        qualifiers->flat = true;
      } else if (token.text == "highp") {
        qualifiers->highp = true;
      } else if (token.text == "mediump") {
        qualifiers->mediump = true;
      } else if (token.text == "lowp") {
        qualifiers->lowp = true;
      } else if (token.text == "layout") {
        if (!expectPunct("(")) {
          return false;
        }
        while (!isPunct(")")) {
          const auto name = take();
          if (name.kind != TokenKind::Identifier) {
            return fail(name, "expected a layout qualifier name");
          }
          if (name.text == "std140" || name.text == "std430" || name.text == "shared" ||
              name.text == "packed" || name.text == "row_major" || name.text == "column_major") {
            continue;
          }
          if (name.text != "location" && name.text != "binding") {
            return fail(name, "layout qualifier '" + name.text + "' is not supported");
          }
          if (!expectPunct("=")) {
            return false;
          }
          const auto value = take();
          if (value.kind != TokenKind::Int) {
            return fail(value, "layout " + name.text + " needs an integer");
          }
          if (name.text == "location") {
            qualifiers->location = value.intValue;
          } else {
            qualifiers->binding = value.intValue;
          }
          if (!acceptPunct(",")) {
            break;
          }
        }
        if (!expectPunct(")")) {
          return false;
        }
      }
    }
    return true;
  }

  /// Reads one declarator: a name, an optional array length and an optional initializer.
  bool parseDeclarator(const Qualifiers& qualifiers, const TypeRef& type, GlobalVar* out) {
    const auto name = take();
    if (name.kind != TokenKind::Identifier) {
      return fail(name, "expected a declared name");
    }
    out->qualifiers = qualifiers;
    out->type = type;
    out->name = name.text;
    out->line = name.line;
    out->column = name.column;
    out->arrayCount = 0;
    if (acceptPunct("[")) {
      if (isPunct("]")) {
        return fail(peek(), "an array declaration needs its length");
      }
      const auto length = take();
      if (length.kind != TokenKind::Int || length.intValue <= 0) {
        return fail(length, "an array length must be a positive integer literal");
      }
      out->arrayCount = static_cast<uint32_t>(length.intValue);
      if (!expectPunct("]")) {
        return false;
      }
    }
    if (acceptPunct("=")) {
      out->initializer = parseAssignment();
      if (out->initializer == nullptr) {
        return false;
      }
    }
    return true;
  }

  bool parseGlobal() {
    if (isWord("precision")) {
      const auto token = take();
      // precision <qualifier> <type>; carries no program fact: the IR records a precision per value.
      while (!isPunct(";") && !atEnd()) {
        take();
      }
      if (!expectPunct(";")) {
        return false;
      }
      (void)token;
      return true;
    }
    if (isWord("struct")) {
      return parseStruct();
    }
    Qualifiers qualifiers = {};
    inoutSeen = false;
    if (!parseQualifiers(&qualifiers)) {
      return false;
    }
    if (inoutSeen) {
      return fail(peek(), "inout is only allowed on a function parameter");
    }
    if (qualifiers.storage == Storage::Uniform && peek().kind == TokenKind::Identifier &&
        isPunct("{", 1)) {
      return parseUniformBlock(qualifiers);
    }
    TypeRef type = {};
    if (!parseType(&type)) {
      return false;
    }
    if (isPunct("(", 1)) {
      return parseFunction(type);
    }
    while (true) {
      GlobalVar variable = {};
      if (!parseDeclarator(qualifiers, type, &variable)) {
        return false;
      }
      module->globals.push_back(std::move(variable));
      if (!acceptPunct(",")) {
        break;
      }
    }
    return expectPunct(";");
  }

  bool parseUniformBlock(const Qualifiers& qualifiers) {
    const auto name = take();
    UniformBlock block = {};
    block.name = name.text;
    block.binding = qualifiers.binding;
    block.line = name.line;
    block.column = name.column;
    if (!expectPunct("{")) {
      return false;
    }
    while (!isPunct("}")) {
      if (atEnd()) {
        return fail(peek(), "a uniform block never closes");
      }
      if (acceptPunct(";")) {
        continue;
      }
      Qualifiers memberQualifiers = {};
      if (!parseQualifiers(&memberQualifiers)) {
        return false;
      }
      TypeRef memberType = {};
      if (!parseType(&memberType)) {
        return false;
      }
      while (true) {
        GlobalVar member = {};
        if (!parseDeclarator(memberQualifiers, memberType, &member)) {
          return false;
        }
        member.qualifiers.storage = Storage::Uniform;
        block.members.push_back(std::move(member));
        if (!acceptPunct(",")) {
          break;
        }
      }
      if (!expectPunct(";")) {
        return false;
      }
    }
    if (!expectPunct("}")) {
      return false;
    }
    // An instance name after the block is accepted and ignored: the members are read by their own
    // names, which is how every shader in the corpus spells them.
    if (peek().kind == TokenKind::Identifier) {
      take();
    }
    if (!expectPunct(";")) {
      return false;
    }
    module->blocks.push_back(std::move(block));
    return true;
  }

  bool parseStruct() {
    const auto keyword = take();
    const auto name = take();
    if (name.kind != TokenKind::Identifier) {
      return fail(name, "expected a struct name");
    }
    StructDecl declaration = {};
    declaration.name = name.text;
    declaration.line = keyword.line;
    declaration.column = keyword.column;
    if (!expectPunct("{")) {
      return false;
    }
    while (!isPunct("}")) {
      if (atEnd()) {
        return fail(peek(), "a struct never closes");
      }
      Qualifiers qualifiers = {};
      if (!parseQualifiers(&qualifiers)) {
        return false;
      }
      TypeRef type = {};
      if (!parseType(&type)) {
        return false;
      }
      while (true) {
        GlobalVar field = {};
        if (!parseDeclarator(qualifiers, type, &field)) {
          return false;
        }
        declaration.fields.push_back(std::move(field));
        if (!acceptPunct(",")) {
          break;
        }
      }
      if (!expectPunct(";")) {
        return false;
      }
    }
    if (!expectPunct("}")) {
      return false;
    }
    if (!expectPunct(";")) {
      return false;
    }
    module->structs.push_back(std::move(declaration));
    return true;
  }

  bool parseFunction(const TypeRef& returnType) {
    const auto name = take();
    FunctionDecl function = {};
    function.returnType = returnType;
    function.name = name.text;
    function.line = name.line;
    function.column = name.column;
    if (!expectPunct("(")) {
      return false;
    }
    if (!isPunct(")")) {
      while (true) {
        Qualifiers qualifiers = {};
        inoutSeen = false;
        if (!parseQualifiers(&qualifiers)) {
          return false;
        }
        TypeRef type = {};
        if (!parseType(&type)) {
          return false;
        }
        GlobalVar parameter = {};
        if (!parseDeclarator(qualifiers, type, &parameter)) {
          return false;
        }
        function.params.push_back(std::move(parameter));
        if (!acceptPunct(",")) {
          break;
        }
      }
    }
    if (!expectPunct(")")) {
      return false;
    }
    if (acceptPunct(";")) {
      // A prototype declares nothing the lowerer can call; it is kept so the name resolves.
      module->functions.push_back(std::move(function));
      return true;
    }
    function.body = parseBlock();
    if (function.body == nullptr) {
      return false;
    }
    module->functions.push_back(std::move(function));
    return true;
  }

  StmtPtr makeStatement(StmtKind kind, const Token& token) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = kind;
    statement->line = token.line;
    statement->column = token.column;
    return statement;
  }

  StmtPtr parseBlock() {
    const auto open = peek();
    if (!isPunct("{")) {
      fail(open, "expected '{'");
      return nullptr;
    }
    auto block = makeStatement(StmtKind::Block, open);
    ++cursor;
    while (!isPunct("}")) {
      if (atEnd()) {
        fail(peek(), "a block never closes");
        return nullptr;
      }
      auto statement = parseStatement();
      if (statement == nullptr) {
        return nullptr;
      }
      block->body.push_back(std::move(statement));
    }
    ++cursor;
    return block;
  }

  /// Reads a do-while: its body, then the condition the body repeats on.
  StmtPtr parseDo() {
    const auto token = peek();
    take();
    auto statement = makeStatement(StmtKind::Do, token);
    auto body = parseStatement();
    if (body == nullptr) {
      return nullptr;
    }
    statement->body.push_back(std::move(body));
    if (!isWord("while")) {
      fail(peek(), "a do needs a while after its body");
      return nullptr;
    }
    take();
    if (!expectPunct("(")) {
      return nullptr;
    }
    statement->expr = parseExpression();
    if (statement->expr == nullptr || !expectPunct(")") || !expectPunct(";")) {
      return nullptr;
    }
    return statement;
  }

  /// Reads a switch: its selector, then its groups in source order, each a label and the
  /// statements that follow it.
  StmtPtr parseSwitch() {
    const auto token = peek();
    take();
    auto statement = makeStatement(StmtKind::Switch, token);
    if (!expectPunct("(")) {
      return nullptr;
    }
    statement->expr = parseExpression();
    if (statement->expr == nullptr || !expectPunct(")")) {
      return nullptr;
    }
    if (!expectPunct("{")) {
      return nullptr;
    }
    while (!isPunct("}")) {
      if (isWord("case")) {
        take();
        SwitchCase group = {};
        group.label = parseExpression();
        if (group.label == nullptr || !expectPunct(":")) {
          return nullptr;
        }
        while (!isPunct("}") && !isWord("case") && !isWord("default")) {
          auto child = parseStatement();
          if (child == nullptr) {
            return nullptr;
          }
          group.body.push_back(std::move(child));
        }
        statement->cases.push_back(std::move(group));
        continue;
      }
      if (isWord("default")) {
        take();
        if (!expectPunct(":")) {
          return nullptr;
        }
        SwitchCase group = {};
        while (!isPunct("}") && !isWord("case") && !isWord("default")) {
          auto child = parseStatement();
          if (child == nullptr) {
            return nullptr;
          }
          group.body.push_back(std::move(child));
        }
        statement->cases.push_back(std::move(group));
        continue;
      }
      fail(peek(), "a switch body holds case labels and the statements that follow them");
      return nullptr;
    }
    if (!expectPunct("}")) {
      return nullptr;
    }
    return statement;
  }

  StmtPtr parseStatement() {
    const auto token = peek();
    if (isPunct("{")) {
      return parseBlock();
    }
    if (token.kind == TokenKind::Identifier) {
      if (token.text == "goto") {
        fail(token, "goto is not part of GLSL");
        return nullptr;
      }
      if (token.text == "do") {
        return parseDo();
      }
    }
    if (isPunct(";")) {
      ++cursor;
      return makeStatement(StmtKind::Empty, token);
    }
    if (isWord("precision")) {
      take();
      while (!isPunct(";") && !atEnd()) {
        take();
      }
      if (!expectPunct(";")) {
        return nullptr;
      }
      return makeStatement(StmtKind::Empty, token);
    }
    if (isWord("if")) {
      take();
      auto statement = makeStatement(StmtKind::If, token);
      if (!expectPunct("(")) {
        return nullptr;
      }
      statement->expr = parseExpression();
      if (statement->expr == nullptr || !expectPunct(")")) {
        return nullptr;
      }
      auto thenBranch = parseStatement();
      if (thenBranch == nullptr) {
        return nullptr;
      }
      statement->body.push_back(std::move(thenBranch));
      if (acceptWord("else")) {
        auto elseBranch = parseStatement();
        if (elseBranch == nullptr) {
          return nullptr;
        }
        statement->elseBody.push_back(std::move(elseBranch));
      }
      return statement;
    }
    if (isWord("for")) {
      take();
      auto statement = makeStatement(StmtKind::For, token);
      if (!expectPunct("(")) {
        return nullptr;
      }
      if (!isPunct(";")) {
        statement->init = parseSimpleStatement();
        if (statement->init == nullptr) {
          return nullptr;
        }
      }
      if (!expectPunct(";")) {
        return nullptr;
      }
      if (!isPunct(";")) {
        statement->expr = parseExpression();
        if (statement->expr == nullptr) {
          return nullptr;
        }
      }
      if (!expectPunct(";")) {
        return nullptr;
      }
      if (!isPunct(")")) {
        statement->update = parseExpression();
        if (statement->update == nullptr) {
          return nullptr;
        }
      }
      if (!expectPunct(")")) {
        return nullptr;
      }
      auto body = parseStatement();
      if (body == nullptr) {
        return nullptr;
      }
      statement->body.push_back(std::move(body));
      return statement;
    }
    if (isWord("switch")) {
      return parseSwitch();
    }
    if (isWord("while")) {
      take();
      auto statement = makeStatement(StmtKind::For, token);
      if (!expectPunct("(")) {
        return nullptr;
      }
      statement->expr = parseExpression();
      if (statement->expr == nullptr || !expectPunct(")")) {
        return nullptr;
      }
      auto body = parseStatement();
      if (body == nullptr) {
        return nullptr;
      }
      statement->body.push_back(std::move(body));
      // A while loop has no initializer and no update: the lowerer reads the missing parts as the
      // reason it cannot lower one, so the shape is kept instead of rejected here.
      statement->init = nullptr;
      statement->update = nullptr;
      whileLoop = true;
      return statement;
    }
    if (isWord("return")) {
      take();
      auto statement = makeStatement(StmtKind::Return, token);
      if (!isPunct(";")) {
        statement->expr = parseExpression();
        if (statement->expr == nullptr) {
          return nullptr;
        }
      }
      if (!expectPunct(";")) {
        return nullptr;
      }
      return statement;
    }
    if (isWord("break") || isWord("continue") || isWord("discard")) {
      const auto word = take().text;
      auto statement = makeStatement(word == "break"      ? StmtKind::Break
                                     : word == "continue" ? StmtKind::Continue
                                                          : StmtKind::Discard,
                                     token);
      if (!expectPunct(";")) {
        return nullptr;
      }
      return statement;
    }
    auto statement = parseSimpleStatement();
    if (statement == nullptr) {
      return nullptr;
    }
    if (!expectPunct(";")) {
      return nullptr;
    }
    return statement;
  }

  /// Reads a declaration or an expression statement without its terminating semicolon.
  StmtPtr parseSimpleStatement() {
    const auto token = peek();
    if (peek().kind == TokenKind::Identifier && (IsQualifierWord(peek().text) || looksLikeType())) {
      Qualifiers qualifiers = {};
      inoutSeen = false;
      if (!parseQualifiers(&qualifiers)) {
        return nullptr;
      }
      if (!looksLikeType()) {
        fail(peek(), "expected a type after a declaration qualifier");
        return nullptr;
      }
      TypeRef type = {};
      if (!parseType(&type)) {
        return nullptr;
      }
      auto statement = makeStatement(StmtKind::Declaration, token);
      while (true) {
        GlobalVar variable = {};
        if (!parseDeclarator(qualifiers, type, &variable)) {
          return nullptr;
        }
        auto declaration = makeStatement(StmtKind::Declaration, token);
        declaration->declType = variable.type;
        declaration->declName = variable.name;
        declaration->arrayCount = variable.arrayCount;
        declaration->initializer = std::move(variable.initializer);
        statement->body.push_back(std::move(declaration));
        if (!acceptPunct(",")) {
          break;
        }
      }
      return statement;
    }
    auto statement = makeStatement(StmtKind::Expression, token);
    statement->expr = parseExpression();
    if (statement->expr == nullptr) {
      return nullptr;
    }
    return statement;
  }

  ExprPtr makeExpr(ExprKind kind, const Token& token) {
    auto expr = std::make_unique<Expr>();
    expr->kind = kind;
    expr->line = token.line;
    expr->column = token.column;
    return expr;
  }

  ExprPtr parseExpression() {
    auto expr = parseAssignment();
    if (expr == nullptr) {
      return nullptr;
    }
    while (isPunct(",")) {
      const auto token = take();
      auto next = parseAssignment();
      if (next == nullptr) {
        return nullptr;
      }
      // A comma expression evaluates both sides and yields the second; the lowerer keeps the
      // sequence by evaluating the left operand for its effects and returning the right value.
      auto sequence = makeExpr(ExprKind::Binary, token);
      sequence->name = ",";
      sequence->args.push_back(std::move(expr));
      sequence->args.push_back(std::move(next));
      expr = std::move(sequence);
    }
    return expr;
  }

  ExprPtr parseAssignment() {
    auto left = parseTernary();
    if (left == nullptr) {
      return nullptr;
    }
    static const char* const kAssignOperators[] = {
        "=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>="};
    for (const auto* op : kAssignOperators) {
      if (!isPunct(op)) {
        continue;
      }
      const auto token = take();
      auto right = parseAssignment();
      if (right == nullptr) {
        return nullptr;
      }
      auto expr = makeExpr(ExprKind::Assign, token);
      expr->name = op;
      expr->args.push_back(std::move(left));
      expr->args.push_back(std::move(right));
      return expr;
    }
    return left;
  }

  ExprPtr parseTernary() {
    auto condition = parseBinary(0);
    if (condition == nullptr) {
      return nullptr;
    }
    if (!isPunct("?")) {
      return condition;
    }
    const auto token = take();
    auto thenValue = parseAssignment();
    if (thenValue == nullptr) {
      return nullptr;
    }
    if (!expectPunct(":")) {
      return nullptr;
    }
    auto elseValue = parseAssignment();
    if (elseValue == nullptr) {
      return nullptr;
    }
    auto expr = makeExpr(ExprKind::Ternary, token);
    expr->args.push_back(std::move(condition));
    expr->args.push_back(std::move(thenValue));
    expr->args.push_back(std::move(elseValue));
    return expr;
  }

  /// The binary precedence ladder, lowest first: GLSL's own, with the bitwise and the shift
  /// levels between the logical and, the comparisons and the sums.
  ExprPtr parseBinary(int level) {
    static const char* const kLevels[][4] = {
        {"||", nullptr, nullptr, nullptr},
        {"&&", nullptr, nullptr, nullptr},
        {"|", nullptr, nullptr, nullptr},
        {"^", nullptr, nullptr, nullptr},
        {"&", nullptr, nullptr, nullptr},
        {"==", "!=", nullptr, nullptr},
        {"<", "<=", ">", ">="},
        {"<<", ">>", nullptr, nullptr},
        {"+", "-", nullptr, nullptr},
        {"*", "/", "%", nullptr},
    };
    constexpr int kLevelCount = 10;
    if (level >= kLevelCount) {
      return parseUnary();
    }
    auto left = parseBinary(level + 1);
    if (left == nullptr) {
      return nullptr;
    }
    while (true) {
      const char* matched = nullptr;
      for (const auto* op : kLevels[level]) {
        if (op != nullptr && isPunct(op)) {
          matched = op;
          break;
        }
      }
      if (matched == nullptr) {
        return left;
      }
      const auto token = take();
      auto right = parseBinary(level + 1);
      if (right == nullptr) {
        return nullptr;
      }
      auto expr = makeExpr(ExprKind::Binary, token);
      expr->name = matched;
      expr->args.push_back(std::move(left));
      expr->args.push_back(std::move(right));
      left = std::move(expr);
    }
  }

  ExprPtr parseUnary() {
    static const char* const kPrefixOperators[] = {"!", "-", "+", "++", "--"};
    for (const auto* op : kPrefixOperators) {
      if (!isPunct(op)) {
        continue;
      }
      const auto token = take();
      auto operand = parseUnary();
      if (operand == nullptr) {
        return nullptr;
      }
      auto expr = makeExpr(ExprKind::Unary, token);
      expr->name = op;
      expr->prefix = true;
      expr->args.push_back(std::move(operand));
      return expr;
    }
    return parsePostfix();
  }

  ExprPtr parsePostfix() {
    auto expr = parsePrimary();
    if (expr == nullptr) {
      return nullptr;
    }
    while (true) {
      if (isPunct(".")) {
        const auto token = take();
        const auto name = take();
        if (name.kind != TokenKind::Identifier) {
          fail(name, "expected a component or field name after '.'");
          return nullptr;
        }
        auto swizzle = makeExpr(ExprKind::Swizzle, token);
        swizzle->name = name.text;
        swizzle->args.push_back(std::move(expr));
        expr = std::move(swizzle);
        continue;
      }
      if (isPunct("[")) {
        const auto token = take();
        auto index = parseExpression();
        if (index == nullptr || !expectPunct("]")) {
          return nullptr;
        }
        auto exprIndex = makeExpr(ExprKind::Index, token);
        exprIndex->args.push_back(std::move(expr));
        exprIndex->args.push_back(std::move(index));
        expr = std::move(exprIndex);
        continue;
      }
      if (isPunct("(")) {
        const auto token = take();
        auto call = makeExpr(ExprKind::Call, token);
        call->name = expr->kind == ExprKind::Identifier ? expr->name : std::string();
        if (!isPunct(")")) {
          while (true) {
            auto argument = parseAssignment();
            if (argument == nullptr) {
              return nullptr;
            }
            call->args.push_back(std::move(argument));
            if (!acceptPunct(",")) {
              break;
            }
          }
        }
        if (!expectPunct(")")) {
          return nullptr;
        }
        expr = std::move(call);
        continue;
      }
      if (isPunct("++") || isPunct("--")) {
        const auto token = take();
        auto postfix = makeExpr(ExprKind::Unary, token);
        postfix->name = token.text;
        postfix->prefix = false;
        postfix->args.push_back(std::move(expr));
        expr = std::move(postfix);
        continue;
      }
      return expr;
    }
  }

  ExprPtr parsePrimary() {
    const auto token = peek();
    if (token.kind == TokenKind::Int) {
      take();
      auto expr = makeExpr(ExprKind::IntLiteral, token);
      expr->intValue = token.intValue;
      expr->unsignedLiteral = token.unsignedValue;
      return expr;
    }
    if (token.kind == TokenKind::Float) {
      take();
      auto expr = makeExpr(ExprKind::FloatLiteral, token);
      expr->floatValue = token.floatValue;
      return expr;
    }
    if (isPunct("(")) {
      take();
      auto expr = parseExpression();
      if (expr == nullptr || !expectPunct(")")) {
        return nullptr;
      }
      return expr;
    }
    if (token.kind == TokenKind::Identifier) {
      if (token.text == "true" || token.text == "false") {
        take();
        auto expr = makeExpr(ExprKind::BoolLiteral, token);
        expr->boolValue = token.text == "true";
        return expr;
      }
      if (looksLikeType()) {
        TypeRef type = {};
        if (!parseType(&type)) {
          return nullptr;
        }
        // An array constructor spells its length between the type and the arguments.
        uint32_t arrayCount = 0;
        if (isPunct("[")) {
          take();
          const auto length = take();
          if (length.kind != TokenKind::Int || length.intValue <= 0) {
            fail(length, "an array length must be a positive integer literal");
            return nullptr;
          }
          arrayCount = static_cast<uint32_t>(length.intValue);
          if (!expectPunct("]")) {
            return nullptr;
          }
        }
        if (!isPunct("(")) {
          fail(peek(), "a type name must be followed by a constructor call");
          return nullptr;
        }
        take();
        auto expr = makeExpr(ExprKind::Construct, token);
        expr->type = type;
        expr->arrayCount = arrayCount;
        if (!isPunct(")")) {
          while (true) {
            auto argument = parseAssignment();
            if (argument == nullptr) {
              return nullptr;
            }
            expr->args.push_back(std::move(argument));
            if (!acceptPunct(",")) {
              break;
            }
          }
        }
        if (!expectPunct(")")) {
          return nullptr;
        }
        return expr;
      }
      take();
      auto expr = makeExpr(ExprKind::Identifier, token);
      expr->name = token.text;
      return expr;
    }
    fail(token, "expected an expression");
    return nullptr;
  }

  const std::vector<Token>* tokens = nullptr;
  Module* module = nullptr;
  std::string* error = nullptr;
  size_t cursor = 0;
  bool inoutSeen = false;
  bool whileLoop = false;
};

}  // namespace

bool ParseModule(const std::vector<Token>& tokens, Module* module, std::string* error) {
  Parser parser(&tokens, module, error);
  return parser.parse();
}

}  // namespace glslfront
}  // namespace tgfx
