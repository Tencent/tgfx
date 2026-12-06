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
#include "ColorSpaceXformHelper.h"
#include <array>
#include "gpu/emit/ProgramIREmit.h"
namespace tgfx {

void ColorSpaceXformHelper::emitCode(const ColorSpaceXformSteps* colorSpaceXform,
                                     ProgramIRBuilder* ir) {
  if (colorSpaceXform) {
    flags = colorSpaceXform->flags;
    if (this->applySrcTF()) {
      srcTFVar0 = ir != nullptr ? FragmentUniform(ir, "SrcTF0", SLType::Float4) : INVALID_VALUE_ID;
      srcTFVar1 = ir != nullptr ? FragmentUniform(ir, "SrcTF1", SLType::Float4) : INVALID_VALUE_ID;
      _srcTFType =
          gfx::skcms_TransferFunction_getType(reinterpret_cast<const gfx::skcms_TransferFunction*>(
              &colorSpaceXform->srcTransferFunction));
    }
    if (this->applySrcOOTF()) {
      srcOOTFVar =
          ir != nullptr ? FragmentUniform(ir, "SrcOOTF", SLType::Float4) : INVALID_VALUE_ID;
    }
    if (this->applyGamutXform()) {
      gamutXformVar =
          ir != nullptr ? FragmentUniform(ir, "ColorXform", SLType::Float3x3) : INVALID_VALUE_ID;
    }
    if (this->applyDstOOTF()) {
      dstOOTFVar =
          ir != nullptr ? FragmentUniform(ir, "DstOOTF", SLType::Float4) : INVALID_VALUE_ID;
    }
    if (this->applyDstTF()) {
      dstTFVar0 = ir != nullptr ? FragmentUniform(ir, "DstTF0", SLType::Float4) : INVALID_VALUE_ID;
      dstTFVar1 = ir != nullptr ? FragmentUniform(ir, "DstTF1", SLType::Float4) : INVALID_VALUE_ID;
      _dstTFType =
          gfx::skcms_TransferFunction_getType(reinterpret_cast<const gfx::skcms_TransferFunction*>(
              &colorSpaceXform->dstTransferFunctionInverse));
    }
  }
}

void ColorSpaceXformHelper::setData(UniformData* uniformData,
                                    const ColorSpaceXformSteps* colorSpaceXform) {
  if (colorSpaceXform) {
    flags = colorSpaceXform->flags;
    if (this->applySrcTF()) {
      uniformData->setData("SrcTF0", std::array<float, 4>{colorSpaceXform->srcTransferFunction.g,
                                                          colorSpaceXform->srcTransferFunction.a,
                                                          colorSpaceXform->srcTransferFunction.b,
                                                          colorSpaceXform->srcTransferFunction.c});
      uniformData->setData("SrcTF1",
                           std::array<float, 4>{colorSpaceXform->srcTransferFunction.d,
                                                colorSpaceXform->srcTransferFunction.e,
                                                colorSpaceXform->srcTransferFunction.f, 0.0f});
    }
    if (this->applySrcOOTF()) {
      uniformData->setData(
          "SrcOOTF",
          std::array<float, 4>{colorSpaceXform->srcOOTF[0], colorSpaceXform->srcOOTF[1],
                               colorSpaceXform->srcOOTF[2], colorSpaceXform->srcOOTF[3]});
    }
    if (this->applyGamutXform()) {
      // The 3x3 gamut matrix uploads through the Matrix overload, the same column-major packing
      // the typed field produced.
      Matrix gamutXform = Matrix::I();
      gamutXform.set9(&colorSpaceXform->srcToDstMatrix.values[0][0]);
      uniformData->setData("ColorXform", gamutXform);
    }
    if (this->applyDstOOTF()) {
      uniformData->setData(
          "DstOOTF",
          std::array<float, 4>{colorSpaceXform->dstOOTF[0], colorSpaceXform->dstOOTF[1],
                               colorSpaceXform->dstOOTF[2], colorSpaceXform->dstOOTF[3]});
    }
    if (this->applyDstTF()) {
      uniformData->setData("DstTF0",
                           std::array<float, 4>{colorSpaceXform->dstTransferFunctionInverse.g,
                                                colorSpaceXform->dstTransferFunctionInverse.a,
                                                colorSpaceXform->dstTransferFunctionInverse.b,
                                                colorSpaceXform->dstTransferFunctionInverse.c});
      uniformData->setData(
          "DstTF1", std::array<float, 4>{colorSpaceXform->dstTransferFunctionInverse.d,
                                         colorSpaceXform->dstTransferFunctionInverse.e,
                                         colorSpaceXform->dstTransferFunctionInverse.f, 0.0f});
    }
  }
}

int TFTypeToIndex(gfx::skcms_TFType type) {
  switch (type) {
    case gfx::skcms_TFType_sRGBish:
      return 0;
    case gfx::skcms_TFType_PQish:
      return 1;
    case gfx::skcms_TFType_HLGish:
      return 2;
    case gfx::skcms_TFType_HLGinvish:
      return 3;
    default:
      return -1;
  }
}

}  // namespace tgfx
