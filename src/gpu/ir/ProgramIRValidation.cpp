///////////////////////////////////////////////////////////////////////////////////////////////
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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/SLType.h"

namespace tgfx {
namespace {

/// The interface facts the builder cannot decide, because they are knowledge about the backends
/// rather than about the program: what no printer can spell, and what two backends lay out
/// differently. Everything the builder itself guarantees — locations, bindings, block sizes and
/// member offsets — is assigned by its own cursors and needs no second opinion here.
bool ValidateInterface(const InterfaceIR& interface, std::string* error) {
  // Half-typed attributes are rejected here instead of at print time: no printer can spell a
  // half vertex attribute, and a silent drop would lose the draw without a trace.
  for (const auto& attribute : interface.attributes) {
    if (attribute.type == SLType::Half || attribute.type == SLType::Half2 ||
        attribute.type == SLType::Half3 || attribute.type == SLType::Half4) {
      *error = "attribute '" + attribute.name + "' uses a Half type the printers cannot spell";
      return false;
    }
  }
  for (const auto& uniform : interface.uniforms) {
    if (uniform.type == SLType::Float3 || uniform.type == SLType::Int3) {
      // std140 packs the next member right behind a vec3, at +12; MSL and WGSL give float3 an
      // alignment of 16 and start the member at +16, so the CPU upload would land four bytes
      // early on Metal and WebGPU. HLSL can pin the offset; these two languages cannot.
      for (const auto& next : interface.uniforms) {
        if (next.stage == uniform.stage && next.offset == uniform.offset + 12) {
          *error = "uniform '" + uniform.name +
                   "' is a vec3 with its next member packed at +12, which Metal and WebGPU place "
                   "at +16";
          return false;
        }
      }
    }
    if (uniform.count < 2) {
      continue;
    }
    // MSL and WGSL stride an array element by its natural size, which equals the std140 stride
    // only for the types below: a float2 array (std140 stride 16, native 8) would silently read
    // the wrong elements on Metal and WebGPU.
    bool portable = false;
    switch (uniform.type) {
      case SLType::Float3:
      case SLType::Int3:
      case SLType::Float4:
      case SLType::Int4:
      case SLType::Float3x3:
      case SLType::Float4x4:
        portable = true;
        break;
      default:
        break;
    }
    if (!portable) {
      *error = "uniform array '" + uniform.name +
               "' uses an element type whose stride differs on Metal and WebGPU";
      return false;
    }
  }
  return true;
}

}  // namespace

bool ValidateProgramIR(const ProgramIR& program, std::string* error) {
  if (error == nullptr) {
    return false;
  }
  error->clear();
  // A fragment stage that never writes the color output assembles into a draw that produces
  // nothing, and no later pass can tell that apart from an intended no-op. Only the program as a
  // whole can answer this, so it lives here rather than in the builder. The vertex position keeps
  // its per-backend check: a fragment-only test program has no reason to carry one.
  bool writesColor = false;
  bool hasFragmentStatement = false;
  for (const auto& statement : program.statements) {
    if (statement.stage != ShaderStage::Fragment) {
      continue;
    }
    hasFragmentStatement = true;
    if (statement.kind == IRStatementKind::StoreOutput &&
        statement.dst.base < program.values.size() &&
        program.values[statement.dst.base].role == IRStageRole::FragmentOutput) {
      writesColor = true;
    }
  }
  if (hasFragmentStatement && !writesColor) {
    *error = "the fragment stage never stores the color output";
    return false;
  }
  return ValidateInterface(program.interface, error);
}

}  // namespace tgfx
