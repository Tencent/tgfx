/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/emit/XferEmit.h"
#include <algorithm>
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {
namespace {

Value<Float4> OneVec4(ProgramIRBuilder* ir) {
  return Value<Float4>::Make(ir, ConstantVec4(ir, 1.0f));
}

}  // namespace

Value<Float4> XferEmit::inputColorOrWhite() const {
  if (ir == nullptr) {
    return {};
  }
  if (args_->inputColorValue == INVALID_VALUE_ID) {
    return OneVec4(ir);
  }
  return Value<Float4>::Make(ir, args_->inputColorValue);
}

Value<Float4> XferEmit::inputCoverageOrWhite() const {
  if (ir == nullptr) {
    return {};
  }
  if (args_->inputCoverageValue == INVALID_VALUE_ID) {
    return OneVec4(ir);
  }
  return Value<Float4>::Make(ir, args_->inputCoverageValue);
}

Value<Float4> XferEmit::inputCoverage() const {
  if (ir == nullptr) {
    return {};
  }
  if (args_->inputCoverageValue == INVALID_VALUE_ID) {
    ir->ReportMissing("xfer input coverage value");
    return {};
  }
  return Value<Float4>::Make(ir, args_->inputCoverageValue);
}

Value<Float4> XferEmit::zero() const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir, ZeroColorIR(ir));
}

Value<Float4> XferEmit::one() const {
  if (ir == nullptr) {
    return {};
  }
  return OneVec4(ir);
}

Value<Float2> XferEmit::fragCoord() const {
  if (ir == nullptr) {
    return {};
  }
  return FragCoord2D(ir);
}

ValueID XferEmit::samplerValue(SamplerHandle handle) const {
  if (args_->samplerValues == nullptr || handle.toIndex() >= args_->samplerValues->size()) {
    return INVALID_VALUE_ID;
  }
  return (*args_->samplerValues)[handle.toIndex()];
}

Value<Float4> XferEmit::destinationColor() const {
  if (ir == nullptr) {
    return {};
  }
  const auto id = ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local,
                                  CUSTOM_COLOR_OUTPUT_NAME);
  ir->MarkStageRole(id, IRStageRole::DestinationColor);
  return Value<Float4>::Make(ir, id);
}

void XferEmit::discard(Value<Float4> coverage) const {
  if (ir == nullptr) {
    return;
  }
  if (coverage.id() == INVALID_VALUE_ID) {
    ir->ReportMissing("xfer discard coverage value");
    return;
  }
  ir->CreateDiscard(coverage.id());
}

void XferEmit::out(Value<Float4> color) const {
  if (ir == nullptr) {
    return;
  }
  if (args_->outputValue == INVALID_VALUE_ID) {
    ir->ReportMissing("xfer output value");
    return;
  }
  if (color.id() == INVALID_VALUE_ID) {
    ir->ReportMissing("xfer output color value");
    return;
  }
  ir->StoreOutput(args_->outputValue, color.id());
}

}  // namespace tgfx
