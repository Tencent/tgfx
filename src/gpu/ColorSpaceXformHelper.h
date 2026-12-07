/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#pragma once
#include <skcms.h>
#include <cstdint>
#include "UniformData.h"
#include "core/ColorSpaceXformSteps.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

/**
 * The JIT route's emission-side view of one color-space transform: the uniforms the emitted GLSL
 * reads and the flags that gate them. The precompiled route's resolvers below share the same
 * steps but spell the values through the bundle's std140 contract instead.
 */
class ColorSpaceXformHelper {
 public:
  ColorSpaceXformHelper() = default;

  void emitCode(const ColorSpaceXformSteps* colorSpaceXform, ProgramIRBuilder* ir);

  void setData(UniformData* uniformData, const ColorSpaceXformSteps* colorSpaceXform);

  bool isNoop() const {
    return (0 == flags.mask());
  }

  bool applyUnpremul() const {
    return flags.unPremul;
  }
  bool applySrcTF() const {
    return flags.linearize;
  }
  bool applySrcOOTF() const {
    return flags.srcOOTF;
  }
  bool applyGamutXform() const {
    return flags.gamutTransform;
  }
  bool applyDstOOTF() const {
    return flags.dstOOTF;
  }
  bool applyDstTF() const {
    return flags.encode;
  }
  bool applyPremul() const {
    return flags.premul;
  }
  /// The active steps, in the shader's flag encoding (see ColorSpaceXformSteps::Flags::mask).
  uint32_t flagsMask() const {
    return flags.mask();
  }

  gfx::skcms_TFType srcTFType() const {
    return _srcTFType;
  }
  gfx::skcms_TFType dstTFType() const {
    return _dstTFType;
  }

  ValueID srcTFUniform0() const {
    return srcTFVar0;
  }
  ValueID srcTFUniform1() const {
    return srcTFVar1;
  }
  ValueID srcOOTFUniform() const {
    return srcOOTFVar;
  }
  ValueID gamutXformUniform() const {
    return gamutXformVar;
  }
  ValueID dstOOTFUniform() const {
    return dstOOTFVar;
  }
  ValueID dstTFUniform0() const {
    return dstTFVar0;
  }
  ValueID dstTFUniform1() const {
    return dstTFVar1;
  }

 private:
  ValueID srcTFVar0 = INVALID_VALUE_ID;
  ValueID srcTFVar1 = INVALID_VALUE_ID;
  ValueID srcOOTFVar = INVALID_VALUE_ID;
  ValueID gamutXformVar = INVALID_VALUE_ID;
  ValueID dstOOTFVar = INVALID_VALUE_ID;
  ValueID dstTFVar0 = INVALID_VALUE_ID;
  ValueID dstTFVar1 = INVALID_VALUE_ID;
  ColorSpaceXformSteps::Flags flags;
  gfx::skcms_TFType _srcTFType;
  gfx::skcms_TFType _dstTFType;

  /// One table per flag: a group is declared and uploaded only while its flag holds. The field
  /// name is the uniform name the IR registers, and the list order is the std140 layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FSrcTFParameters,
                      (Float4, SrcTF0),
                      (Float4, SrcTF1))
  TGFX_UNIFORM_STRUCT(FSrcOOTFParameters,
                      (Float4, SrcOOTF))
  TGFX_UNIFORM_STRUCT(FGamutXformParameters,
                      (Float3x3, ColorXform))
  TGFX_UNIFORM_STRUCT(FDstOOTFParameters,
                      (Float4, DstOOTF))
  TGFX_UNIFORM_STRUCT(FDstTFParameters,
                      (Float4, DstTF0),
                      (Float4, DstTF1))
  // clang-format on
};

/**
 * Maps an skcms transfer-function kind to the TFType uniform index the shaders switch on.
 * Returns -1 for kinds the precompiled math does not implement: the matcher treats that as
 * "this color space cannot ride the AOT path" (the draw falls back to runtime), and the upload
 * path treats it as a contract violation to report loudly — never as a silent downgrade to the
 * sRGB branch. This is the single authority for the mapping; do not re-derive it locally.
 */
int TFTypeToIndex(gfx::skcms_TFType type);

}  // namespace tgfx
