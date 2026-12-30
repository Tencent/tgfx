///////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>
#include "gpu/ShaderPayload.h"
#include "tgfx/gpu/ShaderModule.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {
class ProgramInfo;
struct ProgramIR;

/**
 * One program's dump identity: where it came from and what it is. ProgramBuilder builds it once
 * per program and every dump the program produces carries it, so the IR and the shaders land
 * under one name:
 *
 *   <TGFX_DUMP_SHADERS>/<backend>/<label>/<summary>_<hash8>_<vert|frag>.<ext>
 *   <TGFX_DUMP_IR_DIR>/<label>/<summary>_<hash8>.ir.txt
 *
 * <label> is the session label (the running test case, or "runtime"), <summary> the processor
 * chain's names and <hash8> the first eight hex digits of the program key's hash, which pairs the
 * IR with its shaders and keeps two different programs from sharing a name. Neither the name nor
 * the file's header carries a timestamp or an absolute path, so one binary writes the same files
 * on every machine.
 */
struct DumpIdentity {
  /**
   * The program's full key in its diagnostic form (ProgramInfo::FormatDiagnosticKey). Empty for a
   * module no program owns, such as a user's RuntimeEffect, whose name then falls back to the
   * payload's own hash.
   */
  std::string programKey = {};

  /// The processor chain's names, root first. The file name keeps the first few; the header
  /// lists them all.
  std::vector<std::string> processors = {};

  /// The program's position in this session's dump order, for a reader who needs the sequence.
  uint32_t dumpIndex = 0;

  /// Source locations for the fragment dump header. Never appended to the compiler input.
  std::string operatorNotes = {};
};

#if TGFX_SHADER_DUMP

/// Installs one program's identity for the duration of a shader-module creation call. The dump
/// hooks read this thread's current identity instead of the public descriptor, so a descriptor
/// carries no internal diagnostic state.
class DumpIdentityScope {
 public:
  explicit DumpIdentityScope(const DumpIdentity* identity);
  ~DumpIdentityScope();
  DumpIdentityScope(const DumpIdentityScope&) = delete;
  DumpIdentityScope& operator=(const DumpIdentityScope&) = delete;

 private:
  const DumpIdentity* previous = nullptr;
};

class ShaderDump {
 public:
  static std::unique_ptr<DumpIdentity> MakeIdentity(const ProgramInfo* programInfo);
  static void DumpProgram(DumpIdentity* identity, const ProgramIR& ir);

  /**
   * Sets the session label every path carries: the running test case's name, or "runtime" when no
   * test set one. The library never depends on gtest; a test binary sets this at each case
   * boundary. The label is copied, so the caller's string needs no lifetime of its own.
   */
  static void SetContext(const char* label);

  /// The next position in this session's dump order, for the identity a program is about to
  /// build. A program takes one index and shares it across its IR and its shaders.
  static uint32_t NextProgramIndex();

  /**
   * Writes one shader payload under <backend>/<label>/. isText selects the comment header; a
   * binary payload carries none. Does nothing when TGFX_DUMP_SHADERS names no directory, and a
   * write failure logs and continues, because diagnostics must never fail the render.
   */
  static void DumpShader(const DumpIdentity& identity, const char* backend, ShaderStage stage,
                         const char* extension, const void* data, size_t size, bool isText);

  /**
   * Writes one IR text under <label>/. The IR is backend-neutral, so it takes no backend
   * directory. Does nothing when TGFX_DUMP_IR_DIR names no directory.
   */
  static void DumpIR(const DumpIdentity& identity, const std::string& text);

  /// The directory TGFX_DUMP_SHADERS names, or null when the shader dump is off (the default).
  static const char* ShaderDirectory();

  /// The directory TGFX_DUMP_IR_DIR names, or null when the IR dump is off (the default).
  static const char* IRDirectory();

  /// The number of files this process wrote into the two directories, for a caller that wants to
  /// assert the dump stayed quiet.
  static int FileCount();
};

/// Writes the descriptor's payload under the backend and extension its format names, with the
/// identity the current DumpIdentityScope installs (a user's RuntimeEffect runs under none). Every
/// backend's createShaderModule calls this first, so the dump covers the modules the assembler
/// builds and a user's RuntimeEffect alike.
void DumpShaderModule(const ShaderModuleDescriptor& descriptor);

/// Consumes the borrowed payload synchronously, including modules built directly from words.
void DumpShaderModule(ShaderCodeFormat format, ShaderStage stage, ShaderPayload payload);

#else  // TGFX_SHADER_DUMP

// The dump is off in this build. Every hook is an inline no-op, so the call sites and the
// identity a caller builds compile away entirely: a release build carries no dump code and pays
// nothing for the checks.
class DumpIdentityScope {
 public:
  explicit DumpIdentityScope(const DumpIdentity*) {
  }
  DumpIdentityScope(const DumpIdentityScope&) = delete;
  DumpIdentityScope& operator=(const DumpIdentityScope&) = delete;
};

class ShaderDump {
 public:
  static void DumpProgram(DumpIdentity*, const ProgramIR&) {
  }
  static void SetContext(const char*) {
  }

  static uint32_t NextProgramIndex() {
    return 0;
  }

  static void DumpShader(const DumpIdentity&, const char*, ShaderStage, const char*, const void*,
                         size_t, bool) {
  }

  static void DumpIR(const DumpIdentity&, const std::string&) {
  }

  static const char* ShaderDirectory() {
    return nullptr;
  }

  static const char* IRDirectory() {
    return nullptr;
  }

  static int FileCount() {
    return 0;
  }
};

inline void DumpShaderModule(const ShaderModuleDescriptor&) {
}

inline void DumpShaderModule(ShaderCodeFormat, ShaderStage, ShaderPayload) {
}

#endif  // TGFX_SHADER_DUMP

}  // namespace tgfx
