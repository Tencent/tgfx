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
#include <algorithm>
#include <cstdlib>
#include <deque>
#include <map>
#include <vector>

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

bool IsHexDigit(char character) {
  return IsDigit(character) || (character >= 'a' && character <= 'f') ||
         (character >= 'A' && character <= 'F');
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

  /// The line the cursor stands on, for a diagnostic.
  int currentLine() const {
    return line;
  }

  /// Moves past the line break that ends the line just read, when there is one.
  bool skipLineBreak() {
    if (!atEnd() && peek() == '\n') {
      advance();
      return true;
    }
    return false;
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
    // A hexadecimal integer: 0x, its digits and an optional integer suffix.
    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X') && IsHexDigit(peek(2))) {
      advance();
      advance();
      std::string hex = {};
      while (!atEnd() && IsHexDigit(peek())) {
        hex.push_back(peek());
        advance();
      }
      if (peek() == 'u' || peek() == 'U') {
        advance();
        token->unsignedValue = true;
        hex.push_back('u');
      }
      const auto parsed = std::strtoll(hex.c_str(), nullptr, 16);
      if (parsed > (token->unsignedValue ? 4294967295LL : static_cast<long long>(INT32_MAX))) {
        *error = Position(line, column) + "the integer literal 0x" + hex + " does not fit an int";
        return false;
      }
      token->kind = TokenKind::Int;
      token->intValue = static_cast<int32_t>(parsed);
      token->text = "0x" + hex;
      return true;
    }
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
    // A float suffix is dropped and an unsigned one is kept: the value is what the IR records, and
    // the suffix is what tells an unsigned literal from a signed one.
    if (peek() == 'f' || peek() == 'F') {
      isFloat = true;
      advance();
    } else if (peek() == 'u' || peek() == 'U') {
      advance();
      token->unsignedValue = true;
      digits.push_back('u');
    }
    // The spelling stays with the number, so a macro argument can carry it into another text.
    token->text = digits;
    if (isFloat) {
      token->kind = TokenKind::Float;
      token->floatValue = std::strtod(digits.c_str(), nullptr);
      return true;
    }
    token->kind = TokenKind::Int;
    // A leading zero reads an octal integer, the way C does.
    const bool octal = digits.size() > 1 && digits[0] == '0';
    if (octal && digits.find_first_of("89") != std::string::npos) {
      *error = Position(line, column) + "the integer literal " + digits + " is not a valid octal";
      return false;
    }
    const bool unsignedSuffix = token->unsignedValue;
    const auto parsed = std::strtoll(digits.c_str(), nullptr, octal ? 8 : 10);
    if (parsed > (unsignedSuffix ? 4294967295LL : static_cast<long long>(INT32_MAX)) ||
        parsed < INT32_MIN) {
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

/// A macro: its parameter names when it takes arguments, and its replacement text.
struct Macro {
  bool functionLike = false;
  std::vector<std::string> params = {};
  std::string replacement = {};
};

/// How many uses one pass may expand: a macro that expands into itself has to stop somewhere.
constexpr int kExpansionLimit = 100000;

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

/// Reads the replacement text as tokens, each carrying the use site's position, and puts an
/// argument in place of the parameter it was passed for.
bool ReadReplacement(const std::string& text, const Macro& macro,
                     const std::vector<std::string>& args, const Token& use,
                     std::vector<Token>* out, std::string* error) {
  Scanner scanner(&text, use.line, use.column);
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
    const auto parameter = std::find(macro.params.begin(), macro.params.end(), token.text);
    if (token.kind == TokenKind::Identifier && parameter != macro.params.end()) {
      if (!ReadReplacement(args[static_cast<size_t>(parameter - macro.params.begin())], Macro{}, {},
                           use, out, error)) {
        return false;
      }
      continue;
    }
    out->push_back(std::move(token));
  }
}

/// Puts tokens ahead of what the stream still holds, so the expansion reads first.
void PushFront(const std::vector<Token>& tokens, std::deque<Token>* pending) {
  for (auto it = tokens.rbegin(); it != tokens.rend(); ++it) {
    pending->push_front(*it);
  }
}

/// Whether the line continues on the next one.
bool Continues(const std::string& line) {
  return !line.empty() && line.back() == '\\';
}

/// Reads one directive line, following the backslashes that continue it.
std::string ReadDirectiveLine(Scanner* scanner) {
  std::string line = scanner->readLine();
  while (Continues(line)) {
    line.pop_back();
    if (!scanner->skipLineBreak() || scanner->atEnd()) {
      break;
    }
    line += scanner->readLine();
  }
  return line;
}

/// The next token of a stream: the expansion already queued first, then the source.
bool ReadRaw(std::deque<Token>* pending, Scanner* scanner, Token* out, std::string* error) {
  if (!pending->empty()) {
    *out = std::move(pending->front());
    pending->pop_front();
    return true;
  }
  if (!scanner->skipTrivia(error)) {
    return false;
  }
  if (scanner->atEnd()) {
    out->kind = TokenKind::End;
    return true;
  }
  return scanner->read(out, error);
}

/// Collects the arguments of a use: the opening parenthesis is already read, and a comma at its
/// top level starts the next argument.
bool CollectArguments(std::deque<Token>* pending, Scanner* scanner, std::vector<std::string>* args,
                      std::string* error) {
  std::string current = {};
  int depth = 1;
  while (true) {
    Token token = {};
    if (!ReadRaw(pending, scanner, &token, error)) {
      return false;
    }
    if (token.kind == TokenKind::End) {
      *error = "a macro use does not close its argument list";
      return false;
    }
    if (token.kind == TokenKind::Punct && token.text == "(") {
      ++depth;
    } else if (token.kind == TokenKind::Punct && token.text == ")") {
      --depth;
      if (depth == 0) {
        args->push_back(Trim(current));
        return true;
      }
    } else if (token.kind == TokenKind::Punct && token.text == "," && depth == 1) {
      args->push_back(Trim(current));
      current = {};
      continue;
    }
    if (!current.empty()) {
      current += ' ';
    }
    current += token.text;
  }
}

/// Expands one use of a macro. A function-like macro whose name is not followed by a parenthesis
/// is not a use: the name stands for itself and reaches the output as it is.
bool ExpandUse(const Macro& macro, const Token& use, std::deque<Token>* pending, Scanner* scanner,
               std::vector<Token>* out, int* expansions, std::string* error) {
  if (++*expansions > kExpansionLimit) {
    *error =
        Position(use.line, use.column) + "the macro '" + use.text + "' does not stop expanding";
    return false;
  }
  std::vector<Token> replacement = {};
  if (!macro.functionLike) {
    if (!ReadReplacement(macro.replacement, macro, {}, use, &replacement, error)) {
      return false;
    }
    PushFront(replacement, pending);
    return true;
  }
  Token next = {};
  if (!ReadRaw(pending, scanner, &next, error)) {
    return false;
  }
  if (next.kind != TokenKind::Punct || next.text != "(") {
    pending->push_front(std::move(next));
    out->push_back(use);
    return true;
  }
  std::vector<std::string> args = {};
  if (!CollectArguments(pending, scanner, &args, error)) {
    return false;
  }
  // A use with no argument text is one empty argument for a one-parameter macro, and none for
  // a macro that takes no parameter.
  if (args.size() == 1 && args[0].empty()) {
    if (macro.params.size() == 1) {
      args[0] = " ";
    } else if (macro.params.empty()) {
      args.clear();
    }
  }
  if (args.size() != macro.params.size()) {
    *error = Position(use.line, use.column) + "the macro '" + use.text + "' takes " +
             std::to_string(macro.params.size()) + " argument(s), not " +
             std::to_string(args.size());
    return false;
  }
  if (!ReadReplacement(macro.replacement, macro, args, use, &replacement, error)) {
    return false;
  }
  PushFront(replacement, pending);
  return true;
}

/// The integer a literal spells, in decimal, octal or hexadecimal; a suffix is dropped.
bool ParseInteger(const std::string& text, int64_t* value) {
  int64_t result = 0;
  size_t index = 0;
  int base = 10;
  if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    base = 16;
    index = 2;
  } else if (text.size() > 1 && text[0] == '0') {
    base = 8;
    index = 1;
  }
  if (index >= text.size()) {
    return false;
  }
  for (; index < text.size(); ++index) {
    const auto character = text[index];
    if (character == 'u' || character == 'U' || character == 'l' || character == 'L') {
      continue;
    }
    int digit = 0;
    if (character >= '0' && character <= '9') {
      digit = character - '0';
    } else if (character >= 'a' && character <= 'f') {
      digit = character - 'a' + 10;
    } else if (character >= 'A' && character <= 'F') {
      digit = character - 'A' + 10;
    } else {
      return false;
    }
    if (digit >= base) {
      return false;
    }
    result = result * base + digit;
  }
  *value = result;
  return true;
}

/// Evaluates the condition of a #if or an #elif: C's integer constant expression over the
/// tokens the macros left, where a name that is no macro reads as 0. A branch a short-circuit
/// skips is still read, so its text has to parse, but its errors are not reported.
class ConditionEvaluator {
 public:
  ConditionEvaluator(const std::vector<Token>& tokens, int line, std::string* error)
      : tokens(tokens), line(line), error(error) {
  }

  bool Evaluate(bool* result) {
    const auto value = Ternary();
    if (!ok) {
      return false;
    }
    if (position != tokens.size()) {
      *error = Position(line, 1) + "the condition has text after its expression";
      return false;
    }
    *result = value != 0;
    return true;
  }

 private:
  bool Is(const char* text) const {
    return position < tokens.size() && tokens[position].kind == TokenKind::Punct &&
           tokens[position].text == text;
  }

  bool Match(const char* text) {
    if (!Is(text)) {
      return false;
    }
    ++position;
    return true;
  }

  void Fail(const std::string& message) {
    if (live && ok) {
      *error = Position(line, 1) + message;
      ok = false;
    }
  }

  int64_t Ternary() {
    const auto condition = LogicalOr();
    if (!Match("?")) {
      return condition;
    }
    const bool outer = live;
    live = outer && condition != 0;
    const auto whenTrue = Ternary();
    live = outer && condition == 0;
    if (!Match(":")) {
      Fail("the condition's '?' has no ':'");
      return 0;
    }
    const auto whenFalse = Ternary();
    live = outer;
    return condition != 0 ? whenTrue : whenFalse;
  }

  int64_t LogicalOr() {
    auto left = LogicalAnd();
    while (Match("||")) {
      const bool outer = live;
      live = outer && left == 0;
      const auto right = LogicalAnd();
      live = outer;
      left = (left != 0 || right != 0) ? 1 : 0;
    }
    return left;
  }

  int64_t LogicalAnd() {
    auto left = BitOr();
    while (Match("&&")) {
      const bool outer = live;
      live = outer && left != 0;
      const auto right = BitOr();
      live = outer;
      left = (left != 0 && right != 0) ? 1 : 0;
    }
    return left;
  }

  int64_t BitOr() {
    auto left = BitXor();
    while (Match("|")) {
      left |= BitXor();
    }
    return left;
  }

  int64_t BitXor() {
    auto left = BitAnd();
    while (Match("^")) {
      left ^= BitAnd();
    }
    return left;
  }

  int64_t BitAnd() {
    auto left = Equality();
    while (Match("&")) {
      left &= Equality();
    }
    return left;
  }

  int64_t Equality() {
    auto left = Relational();
    while (true) {
      if (Match("==")) {
        left = left == Relational() ? 1 : 0;
      } else if (Match("!=")) {
        left = left != Relational() ? 1 : 0;
      } else {
        return left;
      }
    }
  }

  int64_t Relational() {
    auto left = Shift();
    while (true) {
      if (Match("<=")) {
        left = left <= Shift() ? 1 : 0;
      } else if (Match(">=")) {
        left = left >= Shift() ? 1 : 0;
      } else if (Match("<")) {
        left = left < Shift() ? 1 : 0;
      } else if (Match(">")) {
        left = left > Shift() ? 1 : 0;
      } else {
        return left;
      }
    }
  }

  int64_t Shift() {
    auto left = Sum();
    while (true) {
      if (Match("<<")) {
        left <<= Sum();
      } else if (Match(">>")) {
        left >>= Sum();
      } else {
        return left;
      }
    }
  }

  int64_t Sum() {
    auto left = Product();
    while (true) {
      if (Match("+")) {
        left += Product();
      } else if (Match("-")) {
        left -= Product();
      } else {
        return left;
      }
    }
  }

  int64_t Product() {
    auto left = Unary();
    while (true) {
      if (Match("*")) {
        left *= Unary();
        continue;
      }
      const bool divide = Match("/");
      if (!divide && !Match("%")) {
        return left;
      }
      const auto right = Unary();
      if (right == 0) {
        Fail("the condition divides by zero");
        return 0;
      }
      left = divide ? left / right : left % right;
    }
  }

  int64_t Unary() {
    if (Match("!")) {
      return Unary() == 0 ? 1 : 0;
    }
    if (Match("~")) {
      return ~Unary();
    }
    if (Match("-")) {
      return -Unary();
    }
    if (Match("+")) {
      return Unary();
    }
    return Primary();
  }

  int64_t Primary() {
    if (Match("(")) {
      const auto value = Ternary();
      if (!Match(")")) {
        Fail("the condition's '(' has no ')'");
      }
      return value;
    }
    if (position >= tokens.size()) {
      Fail("the condition ends before its expression is complete");
      return 0;
    }
    const auto& token = tokens[position++];
    int64_t value = 0;
    if (token.kind == TokenKind::Int || token.kind == TokenKind::Float) {
      if (token.kind != TokenKind::Int || !ParseInteger(token.text, &value)) {
        Fail("'" + token.text + "' is not an integer literal");
      }
      return value;
    }
    if (token.kind == TokenKind::Identifier) {
      // A name the macros left behind stands for 0, the way C reads it.
      return token.text == "true" ? 1 : 0;
    }
    Fail("'" + token.text + "' is not a value a condition reads");
    return 0;
  }

  const std::vector<Token>& tokens;
  int line = 1;
  std::string* error = nullptr;
  size_t position = 0;
  bool ok = true;
  /// Whether the expression being read decides the condition: a short-circuited branch is
  /// still parsed, but nothing it does counts.
  bool live = true;
};

/// Reads a condition as tokens: `defined X` and `defined(X)` read the macro table before any
/// expansion, and every other macro is expanded.
bool TokenizeCondition(const std::string& text, int line,
                       const std::map<std::string, Macro>& defines, std::vector<Token>* tokens,
                       std::string* error) {
  Scanner scanner(&text, line, 1);
  std::deque<Token> pending = {};
  int expansions = 0;
  while (true) {
    Token token = {};
    if (!pending.empty()) {
      token = std::move(pending.front());
      pending.pop_front();
    } else {
      if (!scanner.skipTrivia(error)) {
        return false;
      }
      if (scanner.atEnd()) {
        return true;
      }
      if (!scanner.read(&token, error)) {
        return false;
      }
      // Trailing whitespace and comments read as the end token, which ends the condition.
      if (token.kind == TokenKind::End) {
        return true;
      }
    }
    if (token.kind == TokenKind::Identifier && token.text == "defined") {
      Token name = {};
      if (!ReadRaw(&pending, &scanner, &name, error)) {
        return false;
      }
      const bool parenthesized = name.kind == TokenKind::Punct && name.text == "(";
      if (parenthesized && !ReadRaw(&pending, &scanner, &name, error)) {
        return false;
      }
      if (name.kind != TokenKind::Identifier) {
        *error = Position(line, 1) + "'defined' reads no macro name";
        return false;
      }
      Token close = {};
      if (parenthesized && (!ReadRaw(&pending, &scanner, &close, error) ||
                            close.kind != TokenKind::Punct || close.text != ")")) {
        *error = Position(line, 1) + "'defined(' does not close";
        return false;
      }
      Token value = token;
      value.kind = TokenKind::Int;
      value.text = defines.count(name.text) != 0 ? "1" : "0";
      tokens->push_back(std::move(value));
      continue;
    }
    if (token.kind == TokenKind::Identifier) {
      const auto macro = defines.find(token.text);
      if (macro != defines.end()) {
        if (!ExpandUse(macro->second, token, &pending, &scanner, tokens, &expansions, error)) {
          return false;
        }
        continue;
      }
    }
    tokens->push_back(std::move(token));
  }
}

bool EvaluateCondition(const std::string& text, int line,
                       const std::map<std::string, Macro>& defines, bool* result,
                       std::string* error) {
  std::vector<Token> tokens = {};
  if (!TokenizeCondition(text, line, defines, &tokens, error)) {
    return false;
  }
  return ConditionEvaluator(tokens, line, error).Evaluate(result);
}

/// Reads a #define: the name, the parameter list when a parenthesis follows it without a space,
/// and the replacement text.
bool ParseDefine(const std::string& rest, int line, Macro* macro, std::string* name,
                 std::string* error) {
  const auto trimmed = Trim(rest);
  size_t end = 0;
  while (end < trimmed.size() && IsIdentifierPart(trimmed[end])) {
    ++end;
  }
  *name = trimmed.substr(0, end);
  if (name->empty() || IsDigit((*name)[0])) {
    *error = Position(line, 1) + "#define names no macro";
    return false;
  }
  size_t cursor = end;
  if (cursor < trimmed.size() && trimmed[cursor] == '(') {
    macro->functionLike = true;
    ++cursor;
    std::string parameter = {};
    // The list closes at its own parenthesis: a parameter name cannot hold one, so a parenthesis
    // inside the list never closes, and the definition is reported rather than guessed at.
    int depth = 1;
    while (cursor < trimmed.size() && depth > 0) {
      const auto character = trimmed[cursor++];
      if (character == '(') {
        ++depth;
      } else if (character == ')') {
        --depth;
        if (depth == 0) {
          break;
        }
      }
      if (character == ',') {
        if (Trim(parameter).empty()) {
          *error = Position(line, 1) + "a parameter of '" + *name + "' has no name";
          return false;
        }
        macro->params.push_back(Trim(parameter));
        parameter = {};
        continue;
      }
      parameter += character;
    }
    if (cursor >= trimmed.size()) {
      *error = Position(line, 1) + "the parameter list of '" + *name + "' does not close";
      return false;
    }
    if (!Trim(parameter).empty()) {
      macro->params.push_back(Trim(parameter));
    }
    ++cursor;
  }
  macro->replacement = Trim(trimmed.substr(cursor));
  return true;
}

/// One branch of a #if chain: whether any branch was taken, and whether the current one runs.
struct Conditional {
  bool taken = false;
  bool active = false;
  bool sawElse = false;
};

}  // namespace

std::string TypeRef::spelling() const {
  switch (kind) {
    case Kind::Void:
      return "void";
    case Kind::Float:
      return "float";
    case Kind::Int:
      return "int";
    case Kind::Uint:
      return "uint";
    case Kind::Bool:
      return "bool";
    case Kind::Vector:
      return (boolVector   ? "bvec"
              : intVector  ? "ivec"
              : uintVector ? "uvec"
                           : "vec") +
             std::to_string(width);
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
  std::map<std::string, Macro> defines = {};
  std::deque<Token> pending = {};
  std::vector<Conditional> conditionals = {};
  int expansions = 0;
  Scanner scanner(&source, 1, 1);
  // A region whose branch does not run is skipped: its tokens are never read, and its directives
  // only keep the nesting of the conditionals.
  const auto active = [&conditionals]() {
    for (const auto& conditional : conditionals) {
      if (!conditional.active) {
        return false;
      }
    }
    return true;
  };
  // Whether the region the innermost conditional sits in runs, which is what its own branches
  // may run under: everything but that conditional itself.
  const auto enclosingActive = [&conditionals]() {
    for (size_t index = 0; index + 1 < conditionals.size(); ++index) {
      if (!conditionals[index].active) {
        return false;
      }
    }
    return true;
  };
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
        const auto line = ReadDirectiveLine(&scanner);
        const auto directiveLine = scanner.currentLine();
        std::string name = {};
        std::string rest = {};
        SplitDirective(line, &name, &rest);
        const auto enclosing = active();
        if (name == "#if" || name == "#ifdef" || name == "#ifndef") {
          bool taken = false;
          if (enclosing) {
            if (name == "#if") {
              if (!EvaluateCondition(rest, directiveLine, defines, &taken, error)) {
                return false;
              }
            } else {
              std::string macroName = {};
              std::string ignored = {};
              SplitDirective(rest, &macroName, &ignored);
              taken = defines.count(macroName) != 0;
              if (name == "#ifndef") {
                taken = !taken;
              }
            }
          }
          conditionals.push_back({taken, taken, false});
          continue;
        }
        if (name == "#elif" || name == "#else") {
          if (conditionals.empty()) {
            *error = Position(directiveLine, 1) + "'" + name + "' has no #if";
            return false;
          }
          auto& conditional = conditionals.back();
          const bool under = enclosingActive();
          if (name == "#else") {
            if (conditional.sawElse) {
              *error = Position(directiveLine, 1) + "a second '#else' follows an '#else'";
              return false;
            }
            conditional.active = under && !conditional.taken;
            conditional.sawElse = true;
            conditional.taken = true;
            continue;
          }
          if (conditional.sawElse) {
            *error = Position(directiveLine, 1) + "'#elif' follows an '#else'";
            return false;
          }
          if (conditional.taken || !under) {
            conditional.active = false;
            continue;
          }
          bool taken = false;
          if (!EvaluateCondition(rest, directiveLine, defines, &taken, error)) {
            return false;
          }
          conditional.active = under && taken;
          conditional.taken = taken;
          continue;
        }
        if (name == "#endif") {
          if (conditionals.empty()) {
            *error = Position(directiveLine, 1) + "'#endif' has no #if";
            return false;
          }
          conditionals.pop_back();
          continue;
        }
        if (!enclosing) {
          continue;
        }
        if (name == "#version") {
          module->version = rest;
          continue;
        }
        if (name == "#define") {
          Macro macro = {};
          std::string macroName = {};
          if (!ParseDefine(rest, directiveLine, &macro, &macroName, error)) {
            return false;
          }
          defines[macroName] = std::move(macro);
          continue;
        }
        if (name == "#undef") {
          std::string macroName = {};
          std::string ignored = {};
          SplitDirective(rest, &macroName, &ignored);
          defines.erase(macroName);
          continue;
        }
        if (name == "#error") {
          *error = Position(directiveLine, 1) + "#error " + rest;
          return false;
        }
        if (name == "#extension" || name == "#pragma" || name == "#line") {
          continue;
        }
        *error = "the runtime GLSL front end does not support the '" + name + "' directive";
        return false;
      }
      if (!active()) {
        ReadDirectiveLine(&scanner);
        continue;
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
        if (!ExpandUse(macro->second, token, &pending, &scanner, tokens, &expansions, error)) {
          return false;
        }
        continue;
      }
    }
    tokens->push_back(std::move(token));
  }
  if (!conditionals.empty()) {
    *error = "a '#if' has no '#endif'";
    return false;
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
