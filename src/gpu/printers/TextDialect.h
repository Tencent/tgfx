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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "gpu/SLType.h"
#include "gpu/ShaderVar.h"
#include "gpu/ir/ProgramIR.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"
#include "tgfx/gpu/ShaderModule.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

// The text route, once per program. Every backend that hands source text to a driver runs the same
// three steps and differs only by the dialect it passes down:
//
//   ProgramIR
//     |
//     v
//   ProgramAssembler::assemble(dialect)          src/gpu/ProgramAssembler.cpp
//     |  pulls the operator sources the program calls (the library text)
//     v
//   ProgramBodyPrinter::Print                    src/gpu/printers/ProgramBodyPrinter.cpp
//     |  plans the stage body, decides which expressions become locals and where every local is
//     |  declared, and spells the statements through the dialect
//     v
//   stage bodies + library text
//     |
//     v
//   <Language>Printer::PrintStage                src/gpu/{glsl,metal,hlsl,webgpu}/
//     |  prelude, uniform block, interface structs, entry point, prologue and epilogue, using
//     |  StageText (src/gpu/printers/StageText.cpp) for the shared block syntax
//     v
//   stage texts -> dump -> shader modules -> pipeline
//
// The SPIR-V route (Vulkan) leaves this flow at the top: it lowers the ProgramIR directly and only
// borrows the first steps when a dump is requested.

/// How vertex attributes reach the shader: by name (GL and Metal declare plain names and the
/// pipeline looks them up) or by flattened location index (Vulkan, WebGPU and D3D12 declare the
/// dense location/semantic convention).
enum class AttributeBinding { ByName, ByLocation };

/// Everything one text language needs apart from the shared structure: the module facts, the stage
/// targets and the spelling hooks. A new text backend adds one instance and never a branch.
struct TextDialect {
  // ---- module facts
  ShaderLibraryLanguage language = ShaderLibraryLanguage::GLSL;
  ShaderCodeFormat format = ShaderCodeFormat::GLSL;
  /// The physical slot each stage's uniform block reports, vertex then fragment. A negative entry
  /// leaves that stage's slot unreported.
  int uniformSlots[2] = {-1, -1};
  AttributeBinding attributeBinding = AttributeBinding::ByName;
  bool supportsRectangle = false;
  bool supportsExternal = false;
  bool supportsSampler(SLType type) const {
    return type == SLType::Texture2DSampler ||
           (type == SLType::TextureExternalSampler && supportsExternal) ||
           (type == SLType::Texture2DRectSampler && supportsRectangle);
  }
  /// The file prefix and extension of a dump: "<dumpName>_<index>_<stage>.<dumpExtension>".
  const char* dumpName = "";
  const char* dumpExtension = "";

  // ---- stage targets
  const char* indent = "  ";
  /// The lvalue the vertex position is stored into, or nullptr when the language keeps the
  /// position under its IR name (the builtin).
  const char* positionTarget = nullptr;
  /// Whether the clip space points the other way from the RTAdjust mapping, so the stored
  /// position flips y.
  bool flipPositionY = false;
  /// The statement a failed coverage test emits.
  const char* discardStatement = "discard;";
  /// The statement that leaves the innermost loop.
  const char* breakStatement = "break;";
  /// The declaration a loop counter takes: "int " in the C-style languages, "var " in WGSL.
  const char* loopCounterPrefix = "int ";
  /// Whether the language has the ++ operator at all. WGSL removed increment and decrement, so
  /// its loop update falls back to the compound assignment every language here accepts.
  bool incrementShorthand = true;
  /// The identifiers the stage shell declares inside the entry point. A body local must not shadow
  /// one, so the name pool keeps them out.
  const char* shellLocals[5] = {};
  uint8_t shellLocalCount = 0;

  // ---- shell spelling
  /// Whether GLSL block members and globals carry a precision qualifier (the device's caps).
  bool precisionModifiers = false;
  /// The keyword a local copy starts with: "let " in WGSL, nothing elsewhere.
  const char* localKeyword = "";
  /// Whether a local declaration spells its type. WGSL infers the type of an initialized local.
  bool typedLocals = true;
  /// The initializer of a zeroed local: "= {}" in MSL, "= 0" in HLSL, none in WGSL.
  const char* zeroInitializer = "";
  // ---- body spelling
  bool expandScalarBroadcast = false;
  /// A row-major target spells a matrix product as function(right, left).
  const char* reversedMatrixProduct = nullptr;
  /// Writes the head of one local declaration. With an initializer the head ends in " = " (the
  /// empty string, and the caller appends the expression) or in the initializer itself (the
  /// zeroed local of a shell); with nullptr the declaration has none. The caller appends ";\n".
  void (*appendLocalDeclaration)(std::string* out, const char* indent, const char* name,
                                 SLType type, Precision precision,
                                 const char* initializer) = nullptr;
  /// The call-site arguments one sampler value expands to when an operator takes it as a parameter:
  /// GLSL keeps the single combined name while the languages that address the texture and the
  /// sampler state as two separate resources spell the pair. The spellings match the ones the
  /// stage declares the resource under, so this sits beside appendSample and the entry point's
  /// parameter list.
  std::string (*samplerArguments)(const std::string& name) = nullptr;
  /// Writes one texture read. The IR node carries the sampler and the coordinate, and each language
  /// spells its own builtin: GLSL and WGSL call a function that takes the sampler arguments and the
  /// coordinate, MSL and HLSL call a method on the texture that takes the sampler state and the
  /// coordinate. The sampler name is the spelling the stage declared the resource under; the form
  /// derives the texture and the sampler state from it the same way the entry point's parameter
  /// list does, so the two never drift apart.
  void (*appendSample)(std::string* out, const std::string& sampler,
                       const std::string& coord) = nullptr;
};

class ShaderCaps;

/// What a stage shell receives: the stage, the interface it declares and the texts it embeds.
struct StageShellInputs {
  ShaderStage stage = ShaderStage::Vertex;
  const InterfaceIR* interface = nullptr;
  /// The operator library text. A PerStage dialect hands it to the fragment shell alone; a Shared
  /// dialect hands it to both.
  std::string_view functions;
  /// The statements the body printer produced for this stage, without the closing brace.
  std::string_view body;
  /// Whether the fragment body reads the fetched destination color.
  bool readsDestinationColor = false;
  const ShaderCaps* caps = nullptr;
};

/// Prints the complete source text of one stage around its body: the dialect spells, the inputs
/// carry the stage, the interface and the texts. Returns an empty string when the stage cannot be
/// spelled.
using StageShellPrinter = std::string (*)(const TextDialect& dialect,
                                          const StageShellInputs& inputs);

}  // namespace tgfx
