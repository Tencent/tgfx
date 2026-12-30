/////////////////////////////////////////////////////////////////////////////////////////////////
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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/OperatorManifest.h"
#include "GeneratedOperatorManifest.h"

namespace tgfx {

const OperatorDesc* FindOperator(OperatorID id) {
  return OperatorAt(static_cast<size_t>(id));
}

size_t OperatorCount() {
  return GENERATED_OPERATOR_DESCS.size();
}

const OperatorDesc* OperatorAt(size_t index) {
  return index < GENERATED_OPERATOR_DESCS.size() ? &GENERATED_OPERATOR_DESCS[index] : nullptr;
}

}  // namespace tgfx
