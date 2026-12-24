/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/spirv/SPIRVLinker.h"
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include "gpu/spirv/SPIRVOperandLayout.h"

namespace tgfx {
namespace {

using spirv::OperandKind;
using spirv::OperandQuantifier;

constexpr uint32_t SPIRV_MAGIC = 0x07230203u;
constexpr uint16_t OP_UNDEF = 1;
constexpr uint16_t OP_SOURCE = 3;
constexpr uint16_t OP_SOURCE_EXTENSION = 4;
constexpr uint16_t OP_NAME = 5;
constexpr uint16_t OP_MEMBER_NAME = 6;
constexpr uint16_t OP_EXTENSION = 10;
constexpr uint16_t OP_EXT_INST_IMPORT = 11;
constexpr uint16_t OP_MEMORY_MODEL = 14;
constexpr uint16_t OP_ENTRY_POINT = 15;
constexpr uint16_t OP_EXECUTION_MODE = 16;
constexpr uint16_t OP_CAPABILITY = 17;
constexpr uint16_t OP_TYPE_FIRST = 19;
constexpr uint16_t OP_TYPE_LAST = 39;
constexpr uint16_t OP_CONSTANT_TRUE = 41;
constexpr uint16_t OP_CONSTANT_FALSE = 42;
constexpr uint16_t OP_CONSTANT = 43;
constexpr uint16_t OP_CONSTANT_COMPOSITE = 44;
constexpr uint16_t OP_CONSTANT_NULL = 46;
constexpr uint16_t OP_FUNCTION = 54;
constexpr uint16_t OP_FUNCTION_PARAMETER = 55;
constexpr uint16_t OP_FUNCTION_END = 56;
constexpr uint16_t OP_FUNCTION_CALL = 57;
constexpr uint16_t OP_VARIABLE = 59;
constexpr uint16_t OP_DECORATE = 71;
constexpr uint16_t OP_MEMBER_DECORATE = 72;
constexpr uint32_t DECORATION_LINKAGE_ATTRIBUTES = 41;
constexpr uint32_t LINKAGE_TYPE_EXPORT = 0;
constexpr uint32_t LINKAGE_TYPE_IMPORT = 1;
constexpr uint32_t CAPABILITY_LINKAGE = 5;

/// One instruction of a module, borrowed from its words.
struct InstructionView {
  uint16_t opcode = 0;
  const uint32_t* operands = nullptr;
  uint32_t count = 0;
};

/// One imported or exported function, named by the symbol its linkage decoration carries.
struct LinkageSymbol {
  std::string symbol = {};
  uint32_t functionId = 0;
  uint32_t functionTypeId = 0;
};

struct KeyHash {
  size_t operator()(const std::vector<uint32_t>& key) const noexcept {
    uint64_t hash = 1469598103934665603ull;
    for (const auto word : key) {
      hash = (hash ^ word) * 1099511628211ull;
    }
    return static_cast<size_t>(hash);
  }
};

bool IsTypeOpcode(uint16_t opcode) {
  return opcode >= OP_TYPE_FIRST && opcode <= OP_TYPE_LAST;
}

bool IsConstantOpcode(uint16_t opcode) {
  return opcode == OP_CONSTANT_TRUE || opcode == OP_CONSTANT_FALSE || opcode == OP_CONSTANT ||
         opcode == OP_CONSTANT_COMPOSITE || opcode == OP_CONSTANT_NULL;
}

/// A declaration that carries no decoration and whose operands only name earlier declarations, so
/// two modules that spell it the same way may share one id. A global variable is a declaration
/// too, but the linker keeps it as it is.
bool IsShareableDeclaration(uint16_t opcode) {
  return opcode == OP_EXT_INST_IMPORT || IsTypeOpcode(opcode) || IsConstantOpcode(opcode);
}

/// Reads the next instruction; false means the stream ended or the word count is malformed, which
/// the caller tells apart by whether the offset reached the module's end.
bool NextInstruction(SPIRVModuleView module, size_t* offset, InstructionView* instruction) {
  if (*offset >= module.count) {
    return false;
  }
  const auto header = module.words[*offset];
  const auto wordCount = header >> 16;
  if (wordCount == 0 || *offset + wordCount > module.count) {
    return false;
  }
  instruction->opcode = static_cast<uint16_t>(header & 0xFFFFu);
  instruction->operands = module.words + *offset + 1;
  instruction->count = wordCount - 1;
  *offset += wordCount;
  return true;
}

bool HasZeroByte(uint32_t word) {
  return (word & 0xFFu) == 0 || (word & 0xFF00u) == 0 || (word & 0xFF0000u) == 0 ||
         (word & 0xFF000000u) == 0;
}

/// Decodes the NUL-terminated string that starts at the given word.
std::string DecodeString(const std::vector<uint32_t>& words, size_t first) {
  std::string text = {};
  for (size_t index = first; index < words.size(); ++index) {
    const auto word = words[index];
    for (const auto shift : {0u, 8u, 16u, 24u}) {
      const auto character = static_cast<char>((word >> shift) & 0xFFu);
      if (character == '\0') {
        return text;
      }
      text.push_back(character);
    }
  }
  return text;
}

/// The operand word a result id sits in: SPIR-V leads an instruction with its result type and its
/// result, so the index is zero or one and never depends on the operands that follow.
int ResultOperandIndex(const spirv::OperandLayout& layout) {
  if (layout.count == 0) {
    return -1;
  }
  if (spirv::KindOf(layout.operands[0]) == OperandKind::Result) {
    return 0;
  }
  if (spirv::KindOf(layout.operands[0]) == OperandKind::ResultType && layout.count > 1 &&
      spirv::KindOf(layout.operands[1]) == OperandKind::Result) {
    return 1;
  }
  return -1;
}

class Linker {
 public:
  bool AddModule(SPIRVModuleView module, bool frame, std::string* error);
  bool ResolveImports(std::string* error);
  void Finish(std::vector<uint32_t>* out) const;

 private:
  struct Result {
    uint32_t localId = 0;
    uint32_t globalId = 0;
    bool defined = false;
  };

  bool AssignIds(SPIRVModuleView module, const std::unordered_set<uint32_t>& decorated,
                 std::string* error);
  bool DeclarationKey(uint16_t opcode, const uint32_t* operands, uint32_t count,
                      std::vector<uint32_t>* key, std::string* error);
  bool Rewrite(uint16_t opcode, const uint32_t* operands, uint32_t count,
               std::vector<uint32_t>* rewritten, Result* result, std::string* error);
  bool MapId(uint16_t opcode, uint32_t position, uint32_t id, uint32_t* mapped, std::string* error);
  void Emit(std::vector<uint32_t>* section, uint16_t opcode, const std::vector<uint32_t>& operands);

  uint32_t nextId = 1;
  std::vector<uint32_t> idMap = {};
  std::unordered_set<uint32_t> reused = {};
  std::vector<uint32_t> key = {};
  std::unordered_map<std::vector<uint32_t>, uint32_t, KeyHash> declarations = {};
  std::unordered_set<uint32_t> capabilities = {};
  std::unordered_set<std::string> extensions = {};
  std::vector<uint32_t> capabilityWords = {};
  std::vector<uint32_t> extensionWords = {};
  std::vector<uint32_t> extInstImportWords = {};
  std::vector<uint32_t> memoryModelWords = {};
  std::vector<uint32_t> entryPointWords = {};
  std::vector<uint32_t> executionModeWords = {};
  std::vector<uint32_t> sourceWords = {};
  std::vector<uint32_t> nameWords = {};
  std::vector<uint32_t> annotationWords = {};
  std::vector<uint32_t> declarationWords = {};
  std::vector<uint32_t> functionWords = {};
  std::unordered_map<uint32_t, uint32_t> functionTypes = {};
  std::vector<LinkageSymbol> imports = {};
  std::vector<LinkageSymbol> exports = {};
};

bool Linker::MapId(uint16_t opcode, uint32_t position, uint32_t id, uint32_t* mapped,
                   std::string* error) {
  if (id >= idMap.size() || idMap[id] == 0) {
    *error = "the module reads the id " + std::to_string(id) + " before declaring it (opcode " +
             std::to_string(opcode) + ", operand " + std::to_string(position) + ")";
    return false;
  }
  *mapped = idMap[id];
  return true;
}

void Linker::Emit(std::vector<uint32_t>* section, uint16_t opcode,
                  const std::vector<uint32_t>& operands) {
  section->push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | opcode);
  section->insert(section->end(), operands.begin(), operands.end());
}

/// The key two declarations share when they spell the same thing: the opcode and every operand but
/// the result, with each id replaced by the id the linker gave it. A declaration only names ids it
/// declared earlier, so the key is complete the moment the declaration is read.
bool Linker::DeclarationKey(uint16_t opcode, const uint32_t* operands, uint32_t count,
                            std::vector<uint32_t>* out, std::string* error) {
  const auto* layout = spirv::FindOperandLayout(opcode);
  out->clear();
  out->push_back(opcode);
  auto position = uint32_t{0};
  for (auto index = size_t{0}; index < layout->count; ++index) {
    const auto byte = layout->operands[index];
    const auto kind = spirv::KindOf(byte);
    const auto quantifier = spirv::QuantifierOf(byte);
    if (quantifier == OperandQuantifier::Optional && position >= count) {
      continue;
    }
    if (kind == OperandKind::Result) {
      ++position;
      continue;
    }
    if (kind == OperandKind::Enumerant) {
      *error = "the declaration " + std::to_string(opcode) + " carries an enumerant operand";
      return false;
    }
    if (kind == OperandKind::String) {
      // A literal string runs until a word with a zero byte, however many words that takes. Reading
      // only the first word would give two import names that share it the same key.
      while (position < count) {
        const auto word = operands[position];
        out->push_back(word);
        ++position;
        if (HasZeroByte(word)) {
          break;
        }
      }
      continue;
    }
    const bool repeated = quantifier == OperandQuantifier::Repeat;
    do {
      if (position >= count) {
        if (repeated) {
          break;
        }
        *error =
            "the operands of opcode " + std::to_string(opcode) + " are shorter than its layout";
        return false;
      }
      const auto word = operands[position];
      if (kind == OperandKind::Ref || kind == OperandKind::ResultType) {
        auto mapped = uint32_t{0};
        if (!MapId(opcode, position, word, &mapped, error)) {
          return false;
        }
        out->push_back(mapped);
      } else if (kind == OperandKind::EnumMask && word != 0) {
        *error =
            "opcode " + std::to_string(opcode) + " carries a bit mask this linker does not read";
        return false;
      } else {
        out->push_back(word);
      }
      ++position;
      if (kind == OperandKind::String && HasZeroByte(word)) {
        break;
      }
    } while (repeated && position < count);
  }
  if (position != count) {
    *error = "the operands of opcode " + std::to_string(opcode) + " are longer than its layout";
    return false;
  }
  return true;
}

/// The first pass: every result id gets its place in the linked module, and the declarations the
/// modules spell the same way are folded onto one id. Nothing is emitted yet, which is what lets
/// the second pass resolve a branch to a block the module declares later.
bool Linker::AssignIds(SPIRVModuleView module, const std::unordered_set<uint32_t>& decorated,
                       std::string* error) {
  auto offset = size_t{5};
  InstructionView instruction = {};
  while (NextInstruction(module, &offset, &instruction)) {
    const auto opcode = instruction.opcode;
    if (!spirv::IsSupportedOpcode(opcode)) {
      *error = "the module uses opcode " + std::to_string(opcode) +
               ", which this linker refuses; see SUPPORTED_OPCODES in tools/gen_spirv_layouts.py";
      return false;
    }
    const auto* layout = spirv::FindOperandLayout(opcode);
    if (layout == nullptr) {
      *error = "the grammar defines no layout for opcode " + std::to_string(opcode);
      return false;
    }
    const auto resultIndex = ResultOperandIndex(*layout);
    if (resultIndex < 0) {
      continue;
    }
    if (static_cast<uint32_t>(resultIndex) >= instruction.count) {
      *error = "the operands of opcode " + std::to_string(opcode) + " are shorter than its layout";
      return false;
    }
    const auto localId = instruction.operands[resultIndex];
    if (localId >= idMap.size() || idMap[localId] != 0) {
      *error =
          "the module declares the id " + std::to_string(localId) + " twice or beyond its bound";
      return false;
    }
    const auto fresh = nextId++;
    idMap[localId] = fresh;
    if (opcode == OP_FUNCTION) {
      // The linkage decoration of a function names it before the module declares it, so the
      // function's type is recorded here where the id is assigned.
      if (instruction.count < 4) {
        *error =
            "the operands of opcode " + std::to_string(opcode) + " are shorter than its layout";
        return false;
      }
      auto functionType = uint32_t{0};
      if (!MapId(opcode, 3, instruction.operands[3], &functionType, error)) {
        return false;
      }
      functionTypes[fresh] = functionType;
      continue;
    }
    if (!IsShareableDeclaration(opcode) || decorated.count(localId) != 0) {
      continue;
    }
    if (!DeclarationKey(opcode, instruction.operands, instruction.count, &key, error)) {
      return false;
    }
    const auto found = declarations.find(key);
    if (found != declarations.end()) {
      idMap[localId] = found->second;
      reused.insert(localId);
    } else {
      declarations.emplace(key, fresh);
    }
  }
  if (offset < module.count) {
    *error = "the module's instructions do not parse";
    return false;
  }
  return true;
}

/// Rewrites one instruction's operands into the linked module's id space: an id operand becomes
/// the id the first pass gave it and everything else copies.
bool Linker::Rewrite(uint16_t opcode, const uint32_t* operands, uint32_t count,
                     std::vector<uint32_t>* rewritten, Result* result, std::string* error) {
  const auto* layout = spirv::FindOperandLayout(opcode);
  if (layout == nullptr) {
    *error = "the grammar defines no layout for opcode " + std::to_string(opcode);
    return false;
  }
  rewritten->clear();
  *result = {};
  auto position = uint32_t{0};
  auto consumed = size_t{0};
  auto total = static_cast<size_t>(layout->count);
  const uint8_t* bytes = layout->operands;
  while (consumed < total) {
    const auto byte = bytes[consumed];
    const auto kind = spirv::KindOf(byte);
    const auto quantifier = spirv::QuantifierOf(byte);
    ++consumed;
    if (quantifier == OperandQuantifier::Optional && position >= count) {
      continue;
    }
    if (kind == OperandKind::String) {
      while (position < count) {
        const auto word = operands[position];
        rewritten->push_back(word);
        ++position;
        if (HasZeroByte(word)) {
          break;
        }
      }
      continue;
    }
    if (kind == OperandKind::Enumerant) {
      if (position >= count) {
        *error = "the operands of opcode " + std::to_string(opcode) + " end before the enumerant";
        return false;
      }
      const auto value = operands[position];
      rewritten->push_back(value);
      ++position;
      if (opcode == OP_EXECUTION_MODE) {
        const auto* mode = spirv::FindExecutionModeLayout(value);
        if (mode == nullptr) {
          *error = "the execution mode " + std::to_string(value) + " is not in the grammar";
          return false;
        }
        bytes = mode->operands;
        total = mode->count;
      } else {
        const auto* decoration = spirv::FindDecorationLayout(value);
        if (decoration == nullptr) {
          *error = "the decoration " + std::to_string(value) + " is not in the grammar";
          return false;
        }
        bytes = decoration->operands;
        total = decoration->count;
      }
      consumed = 0;
      continue;
    }
    const bool repeated = quantifier == OperandQuantifier::Repeat;
    const bool paired = kind == OperandKind::PairRefRef || kind == OperandKind::PairLitRef ||
                        kind == OperandKind::PairRefLit;
    do {
      if (position >= count) {
        if (repeated) {
          break;
        }
        *error =
            "the operands of opcode " + std::to_string(opcode) + " are shorter than its layout";
        return false;
      }
      const auto words = paired ? uint32_t{2} : uint32_t{1};
      for (auto index = uint32_t{0}; index < words; ++index) {
        if (position >= count) {
          *error = "the operands of opcode " + std::to_string(opcode) + " end inside a pair";
          return false;
        }
        const auto word = operands[position];
        bool isId = kind == OperandKind::Result || kind == OperandKind::ResultType ||
                    kind == OperandKind::Ref;
        if (paired) {
          isId = index == 0 ? kind != OperandKind::PairLitRef : kind != OperandKind::PairRefLit;
        }
        if (isId) {
          auto mapped = uint32_t{0};
          if (!MapId(opcode, position, word, &mapped, error)) {
            return false;
          }
          rewritten->push_back(mapped);
          if (kind == OperandKind::Result && result != nullptr) {
            result->localId = word;
            result->globalId = mapped;
            result->defined = true;
          }
          ++position;
          continue;
        }
        if (kind == OperandKind::EnumMask && word != 0) {
          *error =
              "opcode " + std::to_string(opcode) + " carries a bit mask this linker does not read";
          return false;
        }
        rewritten->push_back(word);
        ++position;
      }
    } while (repeated && position < count);
  }
  if (position != count) {
    *error = "the operands of opcode " + std::to_string(opcode) + " are longer than its layout";
    return false;
  }
  return true;
}

bool Linker::AddModule(SPIRVModuleView module, bool frame, std::string* error) {
  if (module.words == nullptr || module.count <= 5 || module.words[0] != SPIRV_MAGIC) {
    *error = "the module is too small to hold instructions";
    return false;
  }
  idMap.assign(static_cast<size_t>(module.words[3]) + 1, 0);
  reused.clear();

  // The decorations an id carries decide whether its declaration may be shared.
  std::unordered_set<uint32_t> decorated = {};
  auto offset = size_t{5};
  InstructionView instruction = {};
  while (NextInstruction(module, &offset, &instruction)) {
    if (instruction.opcode == OP_DECORATE || instruction.opcode == OP_MEMBER_DECORATE) {
      if (instruction.count == 0) {
        *error = "a decoration names no target";
        return false;
      }
      decorated.insert(instruction.operands[0]);
    }
  }
  if (offset < module.count) {
    *error = "the module's instructions do not parse";
    return false;
  }
  if (!AssignIds(module, decorated, error)) {
    return false;
  }

  // The second pass emits the module, rebuilding the sections SPIR-V keeps apart in their order.
  std::vector<uint32_t> rewritten = {};
  Result result = {};
  auto inFunction = false;
  offset = 5;
  while (NextInstruction(module, &offset, &instruction)) {
    const auto opcode = instruction.opcode;
    if (!Rewrite(opcode, instruction.operands, instruction.count, &rewritten, &result, error)) {
      return false;
    }
    switch (opcode) {
      case OP_CAPABILITY:
        if (rewritten[0] != CAPABILITY_LINKAGE && capabilities.insert(rewritten[0]).second) {
          Emit(&capabilityWords, opcode, rewritten);
        }
        break;
      case OP_EXTENSION:
      case OP_SOURCE_EXTENSION:
        if (extensions.insert(DecodeString(rewritten, 0)).second) {
          Emit(opcode == OP_EXTENSION ? &extensionWords : &sourceWords, opcode, rewritten);
        }
        break;
      case OP_SOURCE:
        if (frame) {
          Emit(&sourceWords, opcode, rewritten);
        }
        break;
      case OP_MEMORY_MODEL:
        if (frame) {
          memoryModelWords.clear();
          Emit(&memoryModelWords, opcode, rewritten);
        } else if (memoryModelWords.size() != rewritten.size() + 1 ||
                   memoryModelWords[1] != rewritten[0] || memoryModelWords[2] != rewritten[1]) {
          *error = "the modules declare different memory models";
          return false;
        }
        break;
      case OP_ENTRY_POINT:
        if (!frame) {
          *error = "an operator module carries an entry point";
          return false;
        }
        Emit(&entryPointWords, opcode, rewritten);
        break;
      case OP_EXECUTION_MODE:
        if (!frame) {
          *error = "an operator module carries an execution mode";
          return false;
        }
        Emit(&executionModeWords, opcode, rewritten);
        break;
      case OP_NAME:
      case OP_MEMBER_NAME:
        Emit(&nameWords, opcode, rewritten);
        break;
      case OP_DECORATE:
      case OP_MEMBER_DECORATE: {
        const auto target = rewritten[0];
        const auto decoration = rewritten[opcode == OP_DECORATE ? 1 : 2];
        if (decoration != DECORATION_LINKAGE_ATTRIBUTES) {
          Emit(&annotationWords, opcode, rewritten);
          break;
        }
        if (opcode == OP_MEMBER_DECORATE) {
          *error = "a linkage decoration names a struct member";
          return false;
        }
        const auto type = functionTypes.find(target);
        if (type == functionTypes.end()) {
          *error = "a linkage decoration names the id " + std::to_string(target) +
                   ", which is not a function";
          return false;
        }
        LinkageSymbol record = {DecodeString(rewritten, 2), target, type->second};
        if (rewritten.back() == LINKAGE_TYPE_IMPORT) {
          imports.push_back(std::move(record));
        } else if (rewritten.back() == LINKAGE_TYPE_EXPORT) {
          exports.push_back(std::move(record));
        } else {
          *error = "a linkage decoration names an unknown linkage type";
          return false;
        }
        break;
      }
      case OP_FUNCTION:
        inFunction = true;
        Emit(&functionWords, opcode, rewritten);
        break;
      case OP_FUNCTION_END:
        inFunction = false;
        Emit(&functionWords, opcode, rewritten);
        break;
      default:
        if (opcode == OP_VARIABLE && !inFunction) {
          Emit(&declarationWords, opcode, rewritten);
        } else if (inFunction) {
          Emit(&functionWords, opcode, rewritten);
        } else if (IsShareableDeclaration(opcode)) {
          if (reused.count(result.localId) == 0) {
            Emit(opcode == OP_EXT_INST_IMPORT ? &extInstImportWords : &declarationWords, opcode,
                 rewritten);
          }
        } else if (opcode == OP_UNDEF) {
          // An undefined value may sit in the global section as well as inside a function.
          Emit(&declarationWords, opcode, rewritten);
        } else {
          *error = "the module carries opcode " + std::to_string(opcode) + " outside a function";
          return false;
        }
        break;
    }
  }
  if (offset < module.count) {
    *error = "the module's instructions do not parse";
    return false;
  }
  return true;
}

bool Linker::ResolveImports(std::string* error) {
  std::unordered_map<std::string, const LinkageSymbol*> exported = {};
  for (const auto& symbol : exports) {
    if (!exported.emplace(symbol.symbol, &symbol).second) {
      *error = "two modules export the symbol '" + symbol.symbol + "'";
      return false;
    }
  }
  if (imports.empty()) {
    return true;
  }
  std::unordered_map<uint32_t, uint32_t> redirect = {};
  std::vector<bool> removed(nextId, false);
  for (const auto& symbol : imports) {
    const auto found = exported.find(symbol.symbol);
    if (found == exported.end()) {
      *error = "the frame imports the symbol '" + symbol.symbol + "', which no module exports";
      return false;
    }
    if (found->second->functionTypeId != symbol.functionTypeId) {
      *error = "the imported and exported '" + symbol.symbol + "' declare different signatures";
      return false;
    }
    redirect[symbol.functionId] = found->second->functionId;
    removed[symbol.functionId] = true;
  }

  std::vector<uint32_t> rewritten = {};
  rewritten.reserve(functionWords.size());
  auto offset = size_t{0};
  while (offset < functionWords.size()) {
    const auto header = functionWords[offset];
    const auto wordCount = header >> 16;
    const auto opcode = static_cast<uint16_t>(header & 0xFFFFu);
    if (wordCount == 0 || offset + wordCount > functionWords.size()) {
      *error = "the linked functions do not parse";
      return false;
    }
    if (opcode == OP_FUNCTION && removed[functionWords[offset + 2]]) {
      offset += wordCount;
      while (offset < functionWords.size()) {
        const auto inner = functionWords[offset];
        const auto innerCount = inner >> 16;
        if (innerCount == 0) {
          *error = "the linked functions do not parse";
          return false;
        }
        if ((inner & 0xFFFFu) == OP_FUNCTION_PARAMETER) {
          removed[functionWords[offset + 2]] = true;
        }
        offset += innerCount;
        if ((inner & 0xFFFFu) == OP_FUNCTION_END) {
          break;
        }
      }
      continue;
    }
    for (auto index = size_t{0}; index < wordCount; ++index) {
      auto word = functionWords[offset + index];
      if (opcode == OP_FUNCTION_CALL && index == 3) {
        const auto found = redirect.find(word);
        if (found != redirect.end()) {
          word = found->second;
        }
      }
      rewritten.push_back(word);
    }
    offset += wordCount;
  }
  functionWords = std::move(rewritten);

  // Names and decorations precede the declarations they describe. Drop references to the
  // removed function and its parameters while retaining metadata on the definition.
  for (auto* section : {&nameWords, &annotationWords}) {
    size_t write = 0;
    for (size_t read = 0; read < section->size();) {
      const size_t count = (*section)[read] >> 16;
      if (!removed[(*section)[read + 1]]) {
        if (write != read) {
          std::memmove(section->data() + write, section->data() + read, count * sizeof(uint32_t));
        }
        write += count;
      }
      read += count;
    }
    section->resize(write);
  }
  return true;
}

void Linker::Finish(std::vector<uint32_t>* out) const {
  out->clear();
  out->reserve(5 + capabilityWords.size() + extensionWords.size() + extInstImportWords.size() +
               memoryModelWords.size() + entryPointWords.size() + executionModeWords.size() +
               sourceWords.size() + nameWords.size() + annotationWords.size() +
               declarationWords.size() + functionWords.size());
  out->push_back(SPIRV_MAGIC);
  out->push_back(0x00010000u);
  out->push_back(0u);
  out->push_back(nextId);
  out->push_back(0u);
  for (const auto* section :
       {&capabilityWords, &extensionWords, &extInstImportWords, &memoryModelWords, &entryPointWords,
        &executionModeWords, &sourceWords, &nameWords, &annotationWords, &declarationWords,
        &functionWords}) {
    out->insert(out->end(), section->begin(), section->end());
  }
}

}  // namespace

bool LinkSPIRVModules(SPIRVModuleView frame, const std::vector<SPIRVModuleView>& libraries,
                      std::vector<uint32_t>* out, std::string* error) {
  if (out == nullptr || error == nullptr) {
    return false;
  }
  Linker linker = {};
  if (!linker.AddModule(frame, true, error)) {
    return false;
  }
  for (const auto& library : libraries) {
    if (!linker.AddModule(library, false, error)) {
      return false;
    }
  }
  if (!linker.ResolveImports(error)) {
    return false;
  }
  linker.Finish(out);
  return true;
}

}  // namespace tgfx
