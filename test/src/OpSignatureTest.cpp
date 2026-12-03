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
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

// The declaration lock: each hand-written operator declaration must restate exactly what the
// shader tool scanned out of the .inc signature — parameter names, types, the GLSL symbol and
// the source path. A signature edit without a declaration edit (or the reverse) fails here
// instead of at program build time.

#include <cstring>
#include "GeneratedOperators.h"
#include "base/TGFXTest.h"
#include "gpu/ir/OperatorManifest.h"
#include "gpu/ops/ConstColorOp.h"
#include "gpu/ops/LumaOp.h"
#include "gpu/ops/PerlinNoiseKernelOp.h"

namespace tgfx {
namespace {

struct SignatureEntry {
  const char* opName;
  const OpParam* params;
  uint32_t paramCount;
  const char* symbol;
  const char* source;
};

#define TGFX_OP_SIGNATURE_ENTRY(Class) \
  {Class::kOpName, Class::kParams, Class::kParamCount, Class::kSymbol, Class::kSource},

// The GLSL spelling the tool's scan stores per parameter, one entry per SLType the declared
// operators use. Precision is not compared: the scanner drops the highp prefix today.
const char* GLSLSpelling(SLType type) {
  switch (type) {
    case SLType::Float:
      return "float";
    case SLType::Float2:
      return "vec2";
    case SLType::Float3:
      return "vec3";
    case SLType::Float4:
      return "vec4";
    case SLType::Int:
      return "int";
    case SLType::Texture2DSampler:
      return "sampler2D";
    default:
      return "";
  }
}

const SignatureEntry kSignatureEntries[] = {TGFX_OP_SIGNATURE_ENTRY(
    PerlinNoiseKernelOp) TGFX_OP_SIGNATURE_ENTRY(LumaOp) TGFX_OP_SIGNATURE_ENTRY(ConstColorOp)};

#undef TGFX_OP_SIGNATURE_ENTRY

}  // namespace

TGFX_TEST(OpSignatureTest, DeclarationsMatchTheScannedSignatures) {
  for (const auto& entry : kSignatureEntries) {
    const auto* desc = FindGeneratedOperator(entry.opName);
    ASSERT_NE(desc, nullptr) << entry.opName;
    ASSERT_EQ(desc->paramCount, entry.paramCount) << entry.opName;
    for (uint32_t i = 0; i < entry.paramCount; ++i) {
      EXPECT_STREQ(entry.params[i].name, desc->params[i].name)
          << entry.opName << " parameter " << i << " name drifted from the .inc signature";
      EXPECT_STREQ(GLSLSpelling(entry.params[i].type), desc->params[i].type)
          << entry.opName << " parameter " << i << " type drifted from the .inc signature";
    }
    const auto id = OperatorIDFromName(entry.opName);
    ASSERT_NE(id, INVALID_OPERATOR_ID) << entry.opName;
    const auto* op = FindOperator(id);
    ASSERT_NE(op, nullptr) << entry.opName;
    EXPECT_STREQ(op->glslSymbol, entry.symbol) << entry.opName << " symbol drifted";
    bool sourceFound = false;
    for (const auto* include : op->includes) {
      if (std::strcmp(include, entry.source) == 0) {
        sourceFound = true;
      }
    }
    EXPECT_TRUE(sourceFound) << entry.opName << " source '" << entry.source << "' drifted";
  }
}

}  // namespace tgfx
