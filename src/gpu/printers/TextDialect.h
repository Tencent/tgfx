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
//   BodyPlanner                                  src/gpu/printers/BodyPlanner.cpp
//     |  decides which expressions become locals, where every local is declared, and names
//     |  only what the stage body declares
//     v
//   ProgramBodyPrinter::Print                    src/gpu/printers/ProgramBodyPrinter.cpp
//     |  items -> statements, each expression spelled by ExprPrinter
//     v
//   stage bodies + library text
//     |
//     v
//   StageShellPrinter (one per language)        src/gpu/{glsl,metal,webgpu,hlsl}/
//     |  prelude, uniform block, interface structs, entry point, prologue and epilogue
//     v
//   stage texts -> dump -> shader modules -> pipeline
//
// The SPIR-V route (Vulkan) leaves this flow at the top: it lowers the ProgramIR directly and only
// borrows the first steps when a dump is requested.

/// How vertex attributes reach the shader: by name (GL and Metal declare plain names and the
/// pipeline looks them up) or by flattened location index (Vulkan, WebGPU and D3D12 declare the
/// dense location/semantic convention).
enum class AttributeBinding { ByName, ByLocation };

/// How an array local meets its dimension: the template-form languages (MSL, WGSL) carry it inside
/// the type spelling, while the C-family declarators (GLSL, HLSL) hang it off the name, so the
/// shared assembler cannot close the type before the name is spelled.
enum class ArrayDimensionPlacement { InType, AfterName };

/// How the operator library reaches the two shells.
enum class LibraryPlacement : uint8_t {
  /// Each stage's shell carries the operators that stage calls.
  PerStage,
  /// One library text reaches both shells, because the target language compiles a single module.
  Shared,
};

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
  /// Where the operator library lands. GLSL, MSL and HLSL build one library per stage; WGSL
  /// compiles a single module and embeds the same text in both shells.
  LibraryPlacement libraryPlacement = LibraryPlacement::PerStage;
  /// Whether the language needs a fixed prelude ahead of the operators, independent of where the
  /// operators land.
  bool needsSupportPrelude = false;
  /// Whether the language spells a rectangle or an external sampler read. Only GLSL does: the other
  /// languages reject such a read rather than sampling the texture as a 2D one, which would read
  /// the wrong data without a diagnostic.
  bool supportsRectOrExternalSampler = false;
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
  /// Whether the loop increment is spelled after the counter (i++) rather than before (++i).
  bool postfixIncrement = false;
  /// Whether the language has the ++ operator at all. WGSL removed increment and decrement, so
  /// its loop update falls back to the compound assignment every language here accepts.
  bool incrementShorthand = true;
  /// Whether a multi-component vector selection can be the target of an assignment. WGSL exposes a
  /// multi-component swizzle as a value rather than a writable reference, so its printer rebuilds
  /// and stores the whole vector instead.
  bool supportsVectorSwizzleAssignment = true;

  // ---- shell spelling
  /// Whether GLSL block members and globals carry a precision qualifier (the device's caps).
  bool precisionModifiers = false;
  /// The keyword a local copy starts with: "let " in WGSL, nothing elsewhere.
  const char* localKeyword = "";
  /// Whether a local declaration spells its type. WGSL infers the type of an initialized local.
  bool typedLocals = true;
  /// The initializer of a zeroed local: "= {}" in MSL, "= 0" in HLSL, none in WGSL.
  const char* zeroInitializer = "";
  /// Where a uniform block is read from inside the entry point: the block parameter for MSL and
  /// WGSL, the prefixed global for HLSL, and nullptr for GLSL (its members are globals already).
  const char* vertexUniformSource = nullptr;
  const char* fragmentUniformSource = nullptr;
  /// Writes the line that opens the uniform block, up to the newline.
  void (*openUniformBlock)(std::string* out, const char* blockName, int slot) = nullptr;
  /// Writes one uniform block member line, up to the newline. The array spelling is the dialect's.
  void (*appendUniformMember)(std::string* out, const UniformIR& uniform,
                              const TextDialect& dialect) = nullptr;
  /// Closes the uniform block, including its trailing newlines.
  const char* uniformBlockClose = "};\n";
  /// The type of a block member or local array such as "spvUnsafeArray<float4, 4>" or "float4[4]".
  std::string (*arrayTypeName)(SLType type, uint32_t count) = nullptr;
  /// Where an array local's dimension lands: inside the type spelling (the default, the MSL and
  /// WGSL template forms) or after the name (the C-family declarators GLSL and HLSL set
  /// explicitly). A C-family dialect that leaves the default prints a type none of its compilers
  /// accepts.
  ArrayDimensionPlacement arrayDimensionPlacement = ArrayDimensionPlacement::InType;

  // ---- body spelling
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

struct GLSLShellFacts;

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
  /// The GLSL-only facts, or null for a language whose shell spells everything from its dialect.
  const GLSLShellFacts* glslFacts = nullptr;
};

/// Prints the complete source text of one stage around its body: the dialect spells, the inputs
/// carry the stage, the interface and the texts. Returns an empty string when the stage cannot be
/// spelled.
using StageShellPrinter = std::string (*)(const TextDialect& dialect,
                                          const StageShellInputs& inputs);

}  // namespace tgfx
