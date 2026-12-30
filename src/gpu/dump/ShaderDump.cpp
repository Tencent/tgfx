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

#include "gpu/ShaderDump.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include "core/utils/Log.h"
#include "gpu/ProgramInfo.h"
#include "gpu/ShaderPayload.h"
#include "gpu/dump/ProgramIRDump.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/GeometryProcessor.h"
#include "gpu/processors/XferProcessor.h"

namespace tgfx {

namespace {

/// A runaway dump fills the disk; past the cap the hooks go quiet instead of failing the render,
/// and the first file past it says so once. The cap counts files, and one program writes two text
/// files or four on the Vulkan route.
constexpr int MAX_DUMP_FILES = 8192;

std::atomic<int> gShaderFiles = {0};
std::atomic<int> gIRFiles = {0};
std::atomic<bool> gShaderCapReported = {false};
std::atomic<bool> gIRCapReported = {false};
std::atomic<uint32_t> gProgramSerial = {0};
std::atomic<uint32_t> gTempSerial = {0};

std::mutex gContextMutex = {};
std::string gContext = "runtime";

// The identity of the program whose shader module is being created on this thread: the assembler
// installs it around the backend call so the public descriptor stays free of diagnostic state.
thread_local const DumpIdentity* gCurrentDumpIdentity = nullptr;

constexpr size_t MAX_LABEL_LENGTH = 64;
constexpr size_t MAX_SUMMARY_LENGTH = 40;
constexpr size_t MAX_BACKEND_LENGTH = 16;
constexpr size_t MAX_EXTENSION_LENGTH = 16;
constexpr size_t MAX_SUMMARY_NAMES = 8;

const char* ReadDirectory(const char* name) {
  const char* value = std::getenv(name);
  return value != nullptr && value[0] != '\0' ? value : nullptr;
}

/// One path segment: only the characters every filesystem and shell agree on survive, so a label
/// like "../../etc" cannot walk out of the dump directory. A segment longer than its cap is cut.
std::string SanitizeSegment(const std::string& segment, size_t maxLength) {
  std::string out = {};
  out.reserve(segment.size());
  for (const char character : segment) {
    const bool keep = (character >= 'a' && character <= 'z') ||
                      (character >= 'A' && character <= 'Z') ||
                      (character >= '0' && character <= '9') || character == '.' ||
                      character == '_' || character == '+' || character == '-';
    if (keep) {
      out += character;
    } else if (!out.empty() && out.back() != '_') {
      out += '_';
    }
    if (out.size() >= maxLength) {
      break;
    }
  }
  while (!out.empty() && (out.front() == '.' || out.front() == '-' || out.front() == '_')) {
    out.erase(out.begin());
  }
  while (!out.empty() && (out.back() == '.' || out.back() == '-' || out.back() == '_')) {
    out.pop_back();
  }
  return out;
}

std::string ProcessorShortName(const std::string& name) {
  static const char* const suffixes[] = {"FragmentProcessor", "GeometryProcessor", "XferProcessor",
                                         "Processor"};
  for (const auto* suffix : suffixes) {
    const size_t length = std::strlen(suffix);
    if (name.size() > length && name.compare(name.size() - length, length, suffix) == 0) {
      return name.substr(0, name.size() - length);
    }
  }
  return name;
}

/// The first few processor names joined for the file name; the header lists them all.
std::string SummaryOf(const DumpIdentity& identity) {
  if (identity.processors.empty()) {
    return "content";
  }
  std::string summary = {};
  const size_t count = std::min(identity.processors.size(), MAX_SUMMARY_NAMES);
  for (size_t index = 0; index < count; ++index) {
    if (index > 0) {
      summary += "-";
    }
    summary += ProcessorShortName(identity.processors[index]);
    if (summary.size() >= MAX_SUMMARY_LENGTH) {
      break;
    }
  }
  if (identity.processors.size() > count) {
    summary += "+" + std::to_string(identity.processors.size() - count);
  }
  auto sanitized = SanitizeSegment(summary, MAX_SUMMARY_LENGTH);
  return sanitized.empty() ? "content" : sanitized;
}

uint64_t HashBytes(const void* data, size_t size) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  uint64_t hash = 14695981039346656037ull;
  for (size_t index = 0; index < size; ++index) {
    hash ^= bytes[index];
    hash *= 1099511628211ull;
  }
  return hash;
}

/// The eight hex digits that pair a program's IR with its shaders. A program key names the
/// program; a payload no program owns hashes its own bytes.
std::string HashOf(const DumpIdentity& identity, const void* data, size_t size) {
  const uint64_t hash = identity.programKey.empty()
                            ? HashBytes(data, size)
                            : HashBytes(identity.programKey.data(), identity.programKey.size());
  static const char* const digits = "0123456789abcdef";
  std::string out = {};
  out.reserve(8);
  for (int shift = 28; shift >= 0; shift -= 4) {
    out += digits[(hash >> shift) & 0xF];
  }
  return out;
}

std::string ContextLabel() {
  std::lock_guard<std::mutex> lock(gContextMutex);
  return gContext;
}

std::string ProcessorChain(const DumpIdentity& identity) {
  std::string chain = {};
  for (size_t index = 0; index < identity.processors.size(); ++index) {
    if (index > 0) {
      chain += " > ";
    }
    chain += identity.processors[index];
  }
  return chain.empty() ? "(none)" : chain;
}

/// The header a text payload carries: everything the file name leaves out.
std::string HeaderOf(const DumpIdentity& identity, const char* backend, const char* stageName,
                     const char* extension, const std::string& label) {
  std::string header = "// tgfx shader dump\n";
  header +=
      "// program: " + (identity.programKey.empty() ? std::string("(none)") : identity.programKey) +
      "\n";
  if (backend != nullptr) {
    header += "// backend: " + std::string(backend) + "\n";
  }
  if (stageName != nullptr) {
    header += "// stage: " + std::string(stageName) + "\n";
  }
  if (extension != nullptr) {
    header += "// format: " + std::string(extension) + "\n";
  }
  header += "// label: " + label + "\n";
  header += "// dumpIndex: " + std::to_string(identity.dumpIndex) + "\n";
  header += "// processors: " + ProcessorChain(identity) + "\n";
  return header;
}

bool ReadWhole(const std::filesystem::path& path, std::string* out) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    return false;
  }
  out->assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  return true;
}

/// The one write path: unchanged content leaves the file alone, a new payload lands through a
/// temporary file and one rename, and every failure logs and returns. A reader watching the
/// directory therefore sees the old file or the new one, never a half-written one.
void WriteAtomically(const std::filesystem::path& path, std::string_view payload,
                     std::atomic<int>* counter, std::atomic<bool>* capReported) {
  if (counter->load() >= MAX_DUMP_FILES) {
    if (!capReported->exchange(true)) {
      LOGE("ShaderDump: the %d-file cap is reached, further dumps are skipped", MAX_DUMP_FILES);
    }
    return;
  }
  std::error_code error = {};
  std::filesystem::create_directories(path.parent_path(), error);
  if (std::filesystem::exists(path, error) &&
      std::filesystem::file_size(path, error) == payload.size()) {
    std::string existing = {};
    if (ReadWhole(path, &existing) && existing == payload) {
      return;
    }
  }
  auto temporary = path;
  temporary += ".tmp." + std::to_string(gTempSerial.fetch_add(1));
  {
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
      LOGE("ShaderDump: cannot open %s", temporary.c_str());
      return;
    }
    file.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    if (!file.good()) {
      file.close();
      std::filesystem::remove(temporary, error);
      LOGE("ShaderDump: short write to %s", temporary.c_str());
      return;
    }
  }
  std::filesystem::rename(temporary, path, error);
  if (error) {
    std::filesystem::remove(temporary, error);
    LOGE("ShaderDump: cannot finalize %s", path.c_str());
    return;
  }
  counter->fetch_add(1);
}

void WritePayload(const DumpIdentity& identity, const char* root, const char* backend,
                  ShaderStage stage, const char* extension, const void* data, size_t size,
                  bool isText) {
  if (root == nullptr || data == nullptr || size == 0) {
    return;
  }
  const char* stageName = stage == ShaderStage::Fragment ? "frag" : "vert";
  const std::string label = SanitizeSegment(ContextLabel(), MAX_LABEL_LENGTH);
  const std::string backendName = SanitizeSegment(backend, MAX_BACKEND_LENGTH);
  const std::string extensionName = SanitizeSegment(extension, MAX_EXTENSION_LENGTH);
  if (label.empty() || backendName.empty() || extensionName.empty()) {
    return;
  }
  const std::string hash = HashOf(identity, data, size);
  auto directory = std::filesystem::path(root) / backendName / label;
  auto path =
      directory / (SummaryOf(identity) + "_" + hash + "_" + stageName + "." + extensionName);
  std::string_view payload(static_cast<const char*>(data), size);
  std::string text;
  if (isText) {
    text = HeaderOf(identity, backend, stageName, extensionName.c_str(), label);
    if (stage == ShaderStage::Fragment) {
      text += identity.operatorNotes;
    }
    text.append(payload);
    payload = text;
  }
  WriteAtomically(path, payload, &gShaderFiles, &gShaderCapReported);
}

}  // namespace

namespace {

constexpr size_t MAX_IDENTITY_PROCESSORS = 32;

void AppendFragmentNames(const FragmentProcessor* processor, std::vector<std::string>* names) {
  if (processor == nullptr || names->size() >= MAX_IDENTITY_PROCESSORS) {
    return;
  }
  names->push_back(processor->name());
  for (size_t index = 0; index < processor->numChildProcessors(); ++index) {
    AppendFragmentNames(processor->childProcessor(index), names);
  }
}

}  // namespace

std::unique_ptr<DumpIdentity> ShaderDump::MakeIdentity(const ProgramInfo* programInfo) {
  if (ShaderDump::ShaderDirectory() == nullptr && ShaderDump::IRDirectory() == nullptr) {
    return nullptr;
  }
  auto identity = std::make_unique<DumpIdentity>();
  identity->programKey = programInfo->diagnosticProgramKey();
  identity->dumpIndex = ShaderDump::NextProgramIndex();
  const auto* geometry = programInfo->getGeometryProcessor();
  if (geometry != nullptr) {
    identity->processors.push_back(geometry->name());
  }
  for (size_t index = 0; index < programInfo->numFragmentProcessors(); ++index) {
    AppendFragmentNames(programInfo->getFragmentProcessor(index), &identity->processors);
  }
  const auto* xfer = programInfo->getXferProcessor();
  if (xfer != nullptr) {
    identity->processors.push_back(xfer->name());
  }
  return identity;
}

void ShaderDump::DumpProgram(DumpIdentity* identity, const ProgramIR& ir) {
  if (identity == nullptr) {
    return;
  }
  if (ShaderDirectory() != nullptr) {
    identity->operatorNotes = CollectOperatorNotes(ir);
  }
  if (IRDirectory() != nullptr) {
    DumpIR(*identity, DumpProgramIR(ir));
  }
}

void ShaderDump::SetContext(const char* label) {
  std::lock_guard<std::mutex> lock(gContextMutex);
  gContext = label != nullptr && label[0] != '\0' ? label : "runtime";
}

uint32_t ShaderDump::NextProgramIndex() {
  return gProgramSerial.fetch_add(1);
}

void ShaderDump::DumpShader(const DumpIdentity& identity, const char* backend, ShaderStage stage,
                            const char* extension, const void* data, size_t size, bool isText) {
  if (backend == nullptr || extension == nullptr) {
    LOGE("ShaderDump: a payload with no backend or extension is not dumped");
    return;
  }
  WritePayload(identity, ShaderDirectory(), backend, stage, extension, data, size, isText);
}

void ShaderDump::DumpIR(const DumpIdentity& identity, const std::string& text) {
  const char* root = IRDirectory();
  if (root == nullptr || text.empty()) {
    return;
  }
  const std::string label = SanitizeSegment(ContextLabel(), MAX_LABEL_LENGTH);
  if (label.empty()) {
    return;
  }
  const std::string hash = HashOf(identity, text.data(), text.size());
  auto path = std::filesystem::path(root) / label / (SummaryOf(identity) + "_" + hash + ".ir.txt");
  WriteAtomically(path, HeaderOf(identity, nullptr, nullptr, nullptr, label) + text, &gIRFiles,
                  &gIRCapReported);
}

const char* ShaderDump::ShaderDirectory() {
  return ReadDirectory("TGFX_DUMP_SHADERS");
}

const char* ShaderDump::IRDirectory() {
  return ReadDirectory("TGFX_DUMP_IR_DIR");
}

int ShaderDump::FileCount() {
  return gShaderFiles.load() + gIRFiles.load();
}

DumpIdentityScope::DumpIdentityScope(const DumpIdentity* identity)
    : previous(gCurrentDumpIdentity) {
  gCurrentDumpIdentity = identity;
}

DumpIdentityScope::~DumpIdentityScope() {
  gCurrentDumpIdentity = previous;
}

void DumpShaderModule(const ShaderModuleDescriptor& descriptor) {
  DumpShaderModule(descriptor.format, descriptor.stage, GetShaderPayload(descriptor));
}

void DumpShaderModule(ShaderCodeFormat format, ShaderStage stage, ShaderPayload payload) {
  const char* backend = nullptr;
  const char* extension = nullptr;
  switch (format) {
    case ShaderCodeFormat::GLSL:
      backend = "opengl";
      extension = "glsl";
      break;
    case ShaderCodeFormat::SPIRV:
      backend = "vulkan";
      extension = "spv";
      break;
    case ShaderCodeFormat::MSL:
      backend = "metal";
      extension = "metal";
      break;
    case ShaderCodeFormat::METALLIB:
      backend = "metal";
      extension = "metallib";
      break;
    case ShaderCodeFormat::WGSL:
      backend = "webgpu";
      extension = "wgsl";
      break;
    case ShaderCodeFormat::HLSL:
      backend = "d3d12";
      extension = "hlsl";
      break;
    case ShaderCodeFormat::DXBC:
      backend = "d3d12";
      extension = "dxbc";
      break;
    default:
      LOGE("ShaderDump: format %d has no dump name", static_cast<int>(format));
      return;
  }
  static const DumpIdentity NO_IDENTITY = {};
  const DumpIdentity& identity =
      gCurrentDumpIdentity != nullptr ? *gCurrentDumpIdentity : NO_IDENTITY;
  ShaderDump::DumpShader(identity, backend, stage, extension, payload.bytes.data(),
                         payload.bytes.size(), payload.isText);
}

}  // namespace tgfx
