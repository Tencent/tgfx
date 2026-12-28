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
#include "gpu/spirv/SPIRVOperands.h"

namespace tgfx {
namespace {

constexpr uint32_t SPIRV_MAGIC = 0x07230203u;
constexpr uint32_t MAX_ID_BOUND = 0x3FFFFFu;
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

class Linker {
 public:
  bool AddModule(SPIRVModuleView module, bool frame, std::string* error);
  bool ResolveImports(std::string* error);
  void Finish(std::vector<uint32_t>* out) const;

 private:
  struct IdRemapper {
    Linker* linker;
    const InstructionView& instruction;
    std::vector<uint32_t>* rewritten;
    std::string* error;

    bool operator()(uint32_t position) const {
      return linker->MapId(instruction.opcode, position, instruction.operands[position],
                           &(*rewritten)[position], error);
    }
  };

  bool AssignIds(SPIRVModuleView module, const std::unordered_set<uint32_t>& decorated,
                 std::string* error);
  bool Rewrite(const InstructionView& instruction, std::vector<uint32_t>* rewritten,
               std::string* error);
  bool MapId(uint16_t opcode, uint32_t position, uint32_t id, uint32_t* mapped, std::string* error);
  void Emit(std::vector<uint32_t>* section, uint16_t opcode, const std::vector<uint32_t>& operands);

  uint32_t nextId = 1;
  std::vector<uint32_t> idMap = {};
  std::vector<size_t> reusedOffsets = {};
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
    const auto resultIndex = spirv::ResultOperandIndex(*layout);
    if (resultIndex < 0) {
      continue;
    }
    if (static_cast<uint32_t>(resultIndex) >= instruction.count) {
      *error = "the operands of opcode " + std::to_string(opcode) + " are shorter than its layout";
      return false;
    }
    const auto localId = instruction.operands[resultIndex];
    if (localId == 0 || localId >= idMap.size() || idMap[localId] != 0) {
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
    if (!Rewrite(instruction, &key, error)) {
      return false;
    }
    // The key is the opcode followed by every mapped operand except the result ID.
    // A result is either first or immediately after its type.
    key[static_cast<size_t>(resultIndex)] = key.front();
    key.front() = opcode;
    const auto found = declarations.find(key);
    if (found != declarations.end()) {
      idMap[localId] = found->second;
      reusedOffsets.push_back(offset);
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
bool Linker::Rewrite(const InstructionView& instruction, std::vector<uint32_t>* rewritten,
                     std::string* error) {
  const auto* operands = instruction.operands;
  rewritten->assign(operands, operands + instruction.count);
  const IdRemapper remap = {this, instruction, rewritten, error};
  return spirv::VisitIdOperands(instruction.opcode, operands, instruction.count, remap, error);
}

bool Linker::AddModule(SPIRVModuleView module, bool frame, std::string* error) {
  if (module.words == nullptr || module.count <= 5 || module.words[0] != SPIRV_MAGIC) {
    *error = "the module is too small to hold instructions";
    return false;
  }
  // SPIR-V IDs may be sparse. The header bound is exclusive and can exceed the word count.
  const auto bound = module.words[3];
  if (bound == 0 || bound > MAX_ID_BOUND) {
    *error = "the module has an invalid id bound";
    return false;
  }
  idMap.assign(bound, 0);
  reusedOffsets.clear();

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
  auto inFunction = false;
  size_t nextReused = 0;
  offset = 5;
  while (NextInstruction(module, &offset, &instruction)) {
    // Both passes visit instructions in order. Reused declarations were already validated
    // while computing their keys and need no second rewrite.
    if (nextReused < reusedOffsets.size() && reusedOffsets[nextReused] == offset) {
      ++nextReused;
      continue;
    }
    const auto opcode = instruction.opcode;
    if (!Rewrite(instruction, &rewritten, error)) {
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
          Emit(opcode == OP_EXT_INST_IMPORT ? &extInstImportWords : &declarationWords, opcode,
               rewritten);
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
    if (opcode == OP_FUNCTION && (wordCount != 5 || functionWords[offset + 2] >= removed.size())) {
      *error = "the linked function declaration is invalid";
      return false;
    }
    if (opcode == OP_FUNCTION && removed[functionWords[offset + 2]]) {
      offset += wordCount;
      bool terminated = false;
      while (offset < functionWords.size()) {
        const auto inner = functionWords[offset];
        const auto innerCount = inner >> 16;
        if (innerCount == 0 || innerCount > functionWords.size() - offset) {
          *error = "the linked functions do not parse";
          return false;
        }
        if ((inner & 0xFFFFu) == OP_FUNCTION_PARAMETER) {
          if (innerCount != 3 || functionWords[offset + 2] >= removed.size()) {
            *error = "the linked function parameter is invalid";
            return false;
          }
          removed[functionWords[offset + 2]] = true;
        } else if ((inner & 0xFFFFu) != OP_FUNCTION_END || innerCount != 1) {
          *error = "unexpected instruction in a function import";
          return false;
        }
        offset += innerCount;
        if ((inner & 0xFFFFu) == OP_FUNCTION_END) {
          terminated = true;
          break;
        }
      }
      if (!terminated) {
        *error = "unterminated function import";
        return false;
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
      if (count < 2 || count > section->size() - read || (*section)[read + 1] >= removed.size()) {
        *error = "invalid linked metadata";
        return false;
      }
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
