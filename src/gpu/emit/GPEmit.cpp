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

#include "gpu/emit/GPEmit.h"

namespace tgfx {

void GPEmit::outColor(Value<Float4> color) const {
  if (ir == nullptr) {
    return;
  }
  if (color.id() == INVALID_VALUE_ID) {
    ir->ReportMissing("geometry color output value");
    return;
  }
  ir->StoreOutput(colorOutput_, color);
}

void GPEmit::outCoverage(Value<Float1> coverage) const {
  if (ir == nullptr) {
    return;
  }
  if (coverage.id() == INVALID_VALUE_ID) {
    ir->ReportMissing("geometry coverage output value");
    return;
  }
  const auto id = coverage.id();
  ir->StoreOutput(coverageOutput_, ir->CreateConstruct(SLType::Float4, {id, id, id, id}));
}

void GPEmit::outCoverage4(Value<Float4> coverage) const {
  if (ir == nullptr) {
    return;
  }
  if (coverage.id() == INVALID_VALUE_ID) {
    ir->ReportMissing("geometry coverage output value");
    return;
  }
  ir->StoreOutput(coverageOutput_, coverage);
}

void GPEmit::toFragment() const {
  if (ir != nullptr) {
    ir->SetStage(ShaderStage::Fragment);
  }
}

}  // namespace tgfx
