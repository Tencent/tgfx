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

#include "gpu/glslfront/GlslLexer.h"
#include <cstdlib>
#include <deque>
#include <map>

namespace tgfx {
namespace glslfront {
namespace {

bool IsIdentifierStart(char character) {
  return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
         character == '_';
}

bool IsIdentifierPart(char character) {
  return IsIdentifierStart(character) || (character >= '0' && character <= '9');
}

bool IsDigit(char character) {
  return character >= '0' && character <= '9';
}

bool IsSpace(char character) {
  return character == ' ' || character == '\t' || character == '\r' || character == '\n' ||
         character == '\f' || character == '\v';
}

const char* const THREE_CHAR_PUNCTUATORS[] = {"<<=", ">>="};
const char* const TWO_CHAR_PUNCTUATORS[] = {"==", "!=", "<=", ">=", "&&", "||", "++", "--", "+=",
                                            "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>"};

bool IsSinglePunct(char character) {
  return character == '(' || character == ')' || character == '{' || character == '}' ||
         character == '[' || character == ']' || character == ';' || character == ',' ||
         character == '.' || character == '+' || character == '-' || character == '*' ||
         character == '/' || character == '%' || character == '<' || character == '>' ||
         character == '=' || character == '!' || character == '&' || character == '|' ||
         character == '^' || character == '~' || character == '?' || character == ':';
}

std::string Position(int line, int column) {
  return std::to_string(line) + ":" + std::to_string(column) + ": ";
}

/// One pass over a text: it reads tokens and skips nothing else, so a macro replacement is lexed
/// by the same code the source is.
class Scanner {
 public:
  Scanner(const std::string* text, int line, int column) : text(text), line(line), column(column) {
  }

  bool atEnd() const {
    return position >= text->size();
  }

  char peek(size_t offset = 0) const {
    const auto index = position + offset;
    return index < text->size() ? (*text)[index] : '\0';
  }

  /// Skips whitespace and comments. Returns false when a comment never closes.
  bool skipTrivia(std::string* error) {
    while (!atEnd()) {
      const auto character = peek();
      if (character == '\n') {
        advance();
        continue;
      }
      if (IsSpace(character)) {
        advance();
        continue;
      }
      if (character == '/' && peek(1) == '/') {
        while (!atEnd() && peek() != '\n') {
          advance();
        }
        continue;
      }
      if (character == '/' && peek(1) == '*') {
        const auto startLine = line;
        const auto startColumn = column;
        advance();
        advance();
        bool closed = false;
        while (!atEnd()) {
          if (peek() == '*' && peek(1) == '/') {
            advance();
            advance();
            closed = true;
            break;
          }
          advance();
        }
        if (!closed) {
          *error = Position(startLine, startColumn) + "a block comment never closes";
          return false;
        }
        continue;
      }
      break;
    }
    return true;
  }

  /// Whether only whitespace separates the cursor from the start of its line.
  bool atLineStart() const {
    for (size_t index = position; index > 0; --index) {
      const auto character = (*text)[index - 1];
      if (character == '\n') {
        return true;
      }
      if (!IsSpace(character)) {
        return false;
      }
    }
    return true;
  }

  /// Reads the rest of the current line, which a preprocessor directive owns.
  std::string readLine() {
    std::string rest = {};
    while (!atEnd() && peek() != '\n') {
      rest.push_back(peek());
      advance();
    }
    return rest;
  }

  bool read(Token* token, std::string* error) {
    if (!skipTrivia(error)) {
      return false;
    }
    token->line = line;
    token->column = column;
    if (atEnd()) {
      token->kind = TokenKind::End;
      token->text.clear();
      return true;
    }
    const auto character = peek();
    if (IsIdentifierStart(character)) {
      std::string name = {};
      while (!atEnd() && IsIdentifierPart(peek())) {
        name.push_back(peek());
        advance();
      }
      token->kind = TokenKind::Identifier;
      token->text = std::move(name);
      return true;
    }
    if (IsDigit(character) || (character == '.' && IsDigit(peek(1)))) {
      return readNumber(token, error);
    }
    // The three-character compound shifts read before the two-character ones they start with.
    for (const auto* punctuator : THREE_CHAR_PUNCTUATORS) {
      if (peek() == punctuator[0] && peek(1) == punctuator[1] && peek(2) == punctuator[2]) {
        token->kind = TokenKind::Punct;
        token->text = punctuator;
        advance();
        advance();
        advance();
        return true;
      }
    }
    for (const auto* punctuator : TWO_CHAR_PUNCTUATORS) {
      if (peek() == punctuator[0] && peek(1) == punctuator[1]) {
        token->kind = TokenKind::Punct;
        token->text = punctuator;
        advance();
        advance();
        return true;
      }
    }
    if (IsSinglePunct(character)) {
      token->kind = TokenKind::Punct;
      token->text = std::string(1, character);
      advance();
      return true;
    }
    *error = Position(line, column) + "unexpected character '" + std::string(1, character) + "'";
    return false;
  }

 private:
  void advance() {
    if (position >= text->size()) {
      return;
    }
    if ((*text)[position] == '\n') {
      ++line;
      column = 1;
    } else {
      ++column;
    }
    ++position;
  }

  bool readNumber(Token* token, std::string* error) {
    std::string digits = {};
    bool isFloat = false;
    while (!atEnd() && IsDigit(peek())) {
      digits.push_back(peek());
      advance();
    }
    if (peek() == '.') {
      isFloat = true;
      digits.push_back('.');
      advance();
      while (!atEnd() && IsDigit(peek())) {
        digits.push_back(peek());
        advance();
      }
    }
    if (peek() == 'e' || peek() == 'E') {
      const auto mark = digits;
      const auto markLine = line;
      const auto markColumn = column;
      std::string exponent = {peek()};
      advance();
      if (peek() == '+' || peek() == '-') {
        exponent.push_back(peek());
        advance();
      }
      if (IsDigit(peek())) {
        while (!atEnd() && IsDigit(peek())) {
          exponent.push_back(peek());
          advance();
        }
        digits += exponent;
        isFloat = true;
      } else {
        // The exponent letter was not part of the number: rewind by re-lexing from the mark.
        digits = mark;
        line = markLine;
        column = markColumn;
        // The scanner cannot rewind its cursor, so the letter is reported instead of silently
        // splitting the token: a number followed by an identifier is a source error anyway.
        *error = Position(line, column) + "a number is followed by '" + exponent + "'";
        return false;
      }
    }
    // A float or unsigned suffix is accepted and dropped: the value is what the IR records.
    if (peek() == 'f' || peek() == 'F') {
      isFloat = true;
      advance();
    } else if (peek() == 'u' || peek() == 'U') {
      advance();
    }
    token->text.clear();
    if (isFloat) {
      token->kind = TokenKind::Float;
      token->floatValue = std::strtod(digits.c_str(), nullptr);
      return true;
    }
    token->kind = TokenKind::Int;
    const auto parsed = std::strtoll(digits.c_str(), nullptr, 10);
    if (parsed > INT32_MAX || parsed < INT32_MIN) {
      *error = Position(line, column) + "the integer literal " + digits + " does not fit an int";
      return false;
    }
    token->intValue = static_cast<int32_t>(parsed);
    return true;
  }

  const std::string* text = nullptr;
  size_t position = 0;
  int line = 1;
  int column = 1;
};

std::string Trim(const std::string& text) {
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && IsSpace(text[begin])) {
    ++begin;
  }
  while (end > begin && IsSpace(text[end - 1])) {
    --end;
  }
  return text.substr(begin, end - begin);
}

/// Splits a directive line into its first word and the rest.
void SplitDirective(const std::string& line, std::string* name, std::string* rest) {
  const auto trimmed = Trim(line);
  size_t end = 0;
  while (end < trimmed.size() && !IsSpace(trimmed[end])) {
    ++end;
  }
  *name = trimmed.substr(0, end);
  *rest = Trim(trimmed.substr(end));
}

/// Replaces a macro's replacement text with its tokens, keeping the use site's position.
bool ExpandMacro(const std::string& replacement, const Token& use, std::deque<Token>* pending,
                 std::string* error) {
  Scanner scanner(&replacement, use.line, use.column);
  while (true) {
    Token token = {};
    if (!scanner.read(&token, error)) {
      return false;
    }
    if (token.kind == TokenKind::End) {
      return true;
    }
    // Every spliced token carries the use site's position, so a diagnostic points at the macro
    // name the author wrote rather than at the replacement text.
    token.line = use.line;
    token.column = use.column;
    pending->push_back(std::move(token));
  }
}

}  // namespace

std::string TypeRef::spelling() const {
  switch (kind) {
    case Kind::Void:
      return "void";
    case Kind::Float:
      return "float";
    case Kind::Int:
      return "int";
    case Kind::Bool:
      return "bool";
    case Kind::Vector:
      return (intVector ? "ivec" : "vec") + std::to_string(width);
    case Kind::Matrix:
      return "mat" + std::to_string(width);
    case Kind::Sampler2D:
      return "sampler2D";
    case Kind::SamplerRect:
      return "sampler2DRect";
    case Kind::SamplerExternal:
      return "samplerExternalOES";
    case Kind::Struct:
      return name;
  }
  return "void";
}

bool Tokenize(const std::string& source, std::vector<Token>* tokens, Module* module,
              std::string* error) {
  std::map<std::string, std::string> defines = {};
  std::deque<Token> pending = {};
  Scanner scanner(&source, 1, 1);
  while (true) {
    Token token = {};
    if (pending.empty()) {
      if (!scanner.skipTrivia(error)) {
        return false;
      }
      if (scanner.atEnd()) {
        break;
      }
      if (scanner.peek() == '#' && scanner.atLineStart()) {
        const auto line = scanner.readLine();
        std::string name = {};
        std::string rest = {};
        SplitDirective(line, &name, &rest);
        if (name == "#version") {
          module->version = rest;
          continue;
        }
        if (name == "#define") {
          std::string macroName = {};
          std::string replacement = {};
          SplitDirective(rest, &macroName, &replacement);
          if (macroName.empty()) {
            *error = "#define names no macro";
            return false;
          }
          defines[macroName] = replacement;
          continue;
        }
        if (name == "#extension" || name == "#pragma") {
          continue;
        }
        *error = "the runtime GLSL front end does not support the '" + name + "' directive";
        return false;
      }
      if (!scanner.read(&token, error)) {
        return false;
      }
    } else {
      token = std::move(pending.front());
      pending.pop_front();
    }
    if (token.kind == TokenKind::Identifier) {
      const auto macro = defines.find(token.text);
      if (macro != defines.end()) {
        if (!ExpandMacro(macro->second, token, &pending, error)) {
          return false;
        }
        continue;
      }
    }
    tokens->push_back(std::move(token));
  }
  Token end = {};
  end.kind = TokenKind::End;
  end.line = tokens->empty() ? 1 : tokens->back().line;
  end.column = tokens->empty() ? 1 : tokens->back().column;
  tokens->push_back(std::move(end));
  return true;
}

}  // namespace glslfront
}  // namespace tgfx
