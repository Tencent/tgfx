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
      const auto params =
          ir != nullptr ? FSrcTFParameters::declare(ir) : FSrcTFParameters::Handles{};
      srcTFVar0 = params.SrcTF0.id();
      srcTFVar1 = params.SrcTF1.id();
      _srcTFType =
          gfx::skcms_TransferFunction_getType(reinterpret_cast<const gfx::skcms_TransferFunction*>(
              &colorSpaceXform->srcTransferFunction));
    }
    if (this->applySrcOOTF()) {
      srcOOTFVar = ir != nullptr ? FSrcOOTFParameters::declare(ir).SrcOOTF.id() : INVALID_VALUE_ID;
    }
    if (this->applyGamutXform()) {
      gamutXformVar =
          ir != nullptr ? FGamutXformParameters::declare(ir).ColorXform.id() : INVALID_VALUE_ID;
    }
    if (this->applyDstOOTF()) {
      dstOOTFVar = ir != nullptr ? FDstOOTFParameters::declare(ir).DstOOTF.id() : INVALID_VALUE_ID;
    }
    if (this->applyDstTF()) {
      const auto params =
          ir != nullptr ? FDstTFParameters::declare(ir) : FDstTFParameters::Handles{};
      dstTFVar0 = params.DstTF0.id();
      dstTFVar1 = params.DstTF1.id();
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
      FSrcTFParameters params = {};
      params.SrcTF0 = {
          colorSpaceXform->srcTransferFunction.g, colorSpaceXform->srcTransferFunction.a,
          colorSpaceXform->srcTransferFunction.b, colorSpaceXform->srcTransferFunction.c};
      params.SrcTF1 = {colorSpaceXform->srcTransferFunction.d,
                       colorSpaceXform->srcTransferFunction.e,
                       colorSpaceXform->srcTransferFunction.f, 0.0f};
      params.upload(uniformData);
    }
    if (this->applySrcOOTF()) {
      FSrcOOTFParameters params = {};
      params.SrcOOTF = {colorSpaceXform->srcOOTF[0], colorSpaceXform->srcOOTF[1],
                        colorSpaceXform->srcOOTF[2], colorSpaceXform->srcOOTF[3]};
      params.upload(uniformData);
    }
    if (this->applyGamutXform()) {
      Matrix gamutXform = Matrix::I();
      gamutXform.set9(&colorSpaceXform->srcToDstMatrix.values[0][0]);
      FGamutXformParameters params = {};
      params.ColorXform = gamutXform;
      params.upload(uniformData);
    }
    if (this->applyDstOOTF()) {
      FDstOOTFParameters params = {};
      params.DstOOTF = {colorSpaceXform->dstOOTF[0], colorSpaceXform->dstOOTF[1],
                        colorSpaceXform->dstOOTF[2], colorSpaceXform->dstOOTF[3]};
      params.upload(uniformData);
    }
    if (this->applyDstTF()) {
      FDstTFParameters params = {};
      params.DstTF0 = {colorSpaceXform->dstTransferFunctionInverse.g,
                       colorSpaceXform->dstTransferFunctionInverse.a,
                       colorSpaceXform->dstTransferFunctionInverse.b,
                       colorSpaceXform->dstTransferFunctionInverse.c};
      params.DstTF1 = {colorSpaceXform->dstTransferFunctionInverse.d,
                       colorSpaceXform->dstTransferFunctionInverse.e,
                       colorSpaceXform->dstTransferFunctionInverse.f, 0.0f};
      params.upload(uniformData);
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
