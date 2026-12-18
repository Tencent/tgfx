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
#include "core/utils/Log.h"

namespace tgfx {

namespace {

// The tool builds the id enum and the table from one sorted name list, so entry i carries id i.
// FindOperator indexes the generated table directly on that invariant, and a release build would
// otherwise serve a wrong operator silently when a generator regression breaks it. The check runs
// on the first lookup, not during static initialization: the table lives in another translation
// unit, so a global checker could read it before its vectors are constructed.
bool TableIsDense() {
  for (uint32_t index = 0; index < GENERATED_OPERATOR_DESC_COUNT; ++index) {
    if (static_cast<uint32_t>(GENERATED_OPERATOR_DESCS[index].id) != index) {
      return false;
    }
  }
  return true;
}

}  // namespace

const OperatorDesc* FindOperator(OperatorID id) {
  static const bool tableIsDense = TableIsDense();
  DEBUG_ASSERT(tableIsDense);
  if (!tableIsDense) {
    LOGE("OperatorManifest: the generated operator table is not dense in id order");
    return nullptr;
  }
  const auto index = static_cast<uint32_t>(id);
  return index < GENERATED_OPERATOR_DESC_COUNT ? &GENERATED_OPERATOR_DESCS[index] : nullptr;
}

size_t OperatorCount() {
  return GENERATED_OPERATOR_DESC_COUNT;
}

const OperatorDesc* OperatorAt(size_t index) {
  return index < GENERATED_OPERATOR_DESC_COUNT ? &GENERATED_OPERATOR_DESCS[index] : nullptr;
}

}  // namespace tgfx
