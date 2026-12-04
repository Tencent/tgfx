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
#include "gpu/ops/AlphaModulateOp.h"
#include "gpu/ops/AlphaThresholdOp.h"
#include "gpu/ops/ClampedGradientOp.h"
#include "gpu/ops/ColorMatrixOp.h"
#include "gpu/ops/ColorSpaceXformOp.h"
#include "gpu/ops/ComplexEllipseCoverageOp.h"
#include "gpu/ops/ComplexRRectCoverageOp.h"
#include "gpu/ops/ConicGradientOp.h"
#include "gpu/ops/ConstColorOp.h"
#include "gpu/ops/DiamondGradientOp.h"
#include "gpu/ops/DualGradientColorOp.h"
#include "gpu/ops/EllipseCoverageOp.h"
#include "gpu/ops/GaussianBlur1DOp.h"
#include "gpu/ops/GlassRefractionOp.h"
#include "gpu/ops/GlassSDFRoundedOp.h"
#include "gpu/ops/GlassSFDEllipseOp.h"
#include "gpu/ops/GlassUDFGeometryOp.h"
#include "gpu/ops/GlassUDFTentBlurOp.h"
#include "gpu/ops/HairlineLineCoverageOp.h"
#include "gpu/ops/HairlineQuadCoverageOp.h"
#include "gpu/ops/KernelWeight2Op.h"
#include "gpu/ops/KernelWeightOp.h"
#include "gpu/ops/LinearGradientOp.h"
#include "gpu/ops/LumaOp.h"
#include "gpu/ops/MulAlphaOp.h"
#include "gpu/ops/NonAARRectCoverageOp.h"
#include "gpu/ops/PerlinNoiseKernelOp.h"
#include "gpu/ops/RRectCoverageOp.h"
#include "gpu/ops/RadialGradientOp.h"
#include "gpu/ops/RectCoverageOp.h"
#include "gpu/ops/RoundStrokeRectCoverageOp.h"
#include "gpu/ops/ShapeBlurRRectCoverageHighOp.h"
#include "gpu/ops/ShapeBlurRRectCoverageLowOp.h"
#include "gpu/ops/ShapeBlurRectCoverageOp.h"
#include "gpu/ops/ShapeMaskCoverageOp.h"
#include "gpu/ops/ShapeMaskRRectSDFOp.h"
#include "gpu/ops/ShapeMaskRectSDFOp.h"
#include "gpu/ops/SingleGradientColorOp.h"
#include "gpu/ops/TextColorUnpremulOp.h"
#include "gpu/ops/TextCoverageFromAlphaOp.h"
#include "gpu/ops/UnrolledBinaryGradientOp.h"
#include "gpu/ops/YUVToRGBOp.h"
#include "gpu/ops/blend/XpBlendOps.h"
#include "gpu/ops/tiled/TiledOps.h"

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
    case SLType::Float3x3:
      return "mat3";
    case SLType::Float4x4:
      return "mat4";
    case SLType::Int:
      return "int";
    case SLType::Texture2DSampler:
      return "sampler2D";
    case SLType::Texture2DRectSampler:
      return "sampler2DRect";
    default:
      return "";
  }
}

const SignatureEntry kSignatureEntries[] = {
    TGFX_OP_SIGNATURE_ENTRY(PerlinNoiseKernelOp) TGFX_OP_SIGNATURE_ENTRY(LumaOp) TGFX_OP_SIGNATURE_ENTRY(
        ConstColorOp) TGFX_OP_SIGNATURE_ENTRY(ConicGradientOp) TGFX_OP_SIGNATURE_ENTRY(DiamondGradientOp)
        TGFX_OP_SIGNATURE_ENTRY(LinearGradientOp) TGFX_OP_SIGNATURE_ENTRY(
            RadialGradientOp) TGFX_OP_SIGNATURE_ENTRY(SingleGradientColorOp)
            TGFX_OP_SIGNATURE_ENTRY(DualGradientColorOp) TGFX_OP_SIGNATURE_ENTRY(
                EllipseCoverageOp) TGFX_OP_SIGNATURE_ENTRY(ComplexEllipseCoverageOp)
                TGFX_OP_SIGNATURE_ENTRY(HairlineQuadCoverageOp) TGFX_OP_SIGNATURE_ENTRY(
                    HairlineLineCoverageOp) TGFX_OP_SIGNATURE_ENTRY(NonAARRectCoverageOp)
                    TGFX_OP_SIGNATURE_ENTRY(ComplexRRectCoverageOp) TGFX_OP_SIGNATURE_ENTRY(
                        RoundStrokeRectCoverageOp) TGFX_OP_SIGNATURE_ENTRY(RRectCoverageOp)
                        TGFX_OP_SIGNATURE_ENTRY(RectCoverageOp) TGFX_OP_SIGNATURE_ENTRY(
                            TextCoverageFromAlphaOp) TGFX_OP_SIGNATURE_ENTRY(TextColorUnpremulOp)
                            TGFX_OP_SIGNATURE_ENTRY(ColorMatrixOp) TGFX_OP_SIGNATURE_ENTRY(
                                AlphaThresholdOp) TGFX_OP_SIGNATURE_ENTRY(KernelWeightOp)
                                TGFX_OP_SIGNATURE_ENTRY(KernelWeight2Op) TGFX_OP_SIGNATURE_ENTRY(
                                    ShapeBlurRectCoverageOp) TGFX_OP_SIGNATURE_ENTRY(ShapeBlurRRectCoverageHighOp)
                                    TGFX_OP_SIGNATURE_ENTRY(ShapeBlurRRectCoverageLowOp) TGFX_OP_SIGNATURE_ENTRY(
                                        ShapeMaskRectSDFOp) TGFX_OP_SIGNATURE_ENTRY(ShapeMaskRRectSDFOp)
                                        TGFX_OP_SIGNATURE_ENTRY(
                                            ShapeMaskCoverageOp) TGFX_OP_SIGNATURE_ENTRY(GaussianBlur1DOp)
                                            TGFX_OP_SIGNATURE_ENTRY(GlassSDFRoundedOp) TGFX_OP_SIGNATURE_ENTRY(
                                                GlassSFDEllipseOp) TGFX_OP_SIGNATURE_ENTRY(GlassUDFGeometryOp)
                                                TGFX_OP_SIGNATURE_ENTRY(
                                                    GlassUDFTentBlurOp) TGFX_OP_SIGNATURE_ENTRY(GlassRefractionOp)
                                                    TGFX_OP_SIGNATURE_ENTRY(
                                                        MulAlphaOp) TGFX_OP_SIGNATURE_ENTRY(ClampedGradientOp)
                                                        TGFX_OP_SIGNATURE_ENTRY(TiledAxisCoordOp) TGFX_OP_SIGNATURE_ENTRY(
                                                            TiledAxisClampOp) TGFX_OP_SIGNATURE_ENTRY(TiledRepeatCoordOp) TGFX_OP_SIGNATURE_ENTRY(TiledRepeatBlendOp) TGFX_OP_SIGNATURE_ENTRY(TiledRepeatBlendRectOp) TGFX_OP_SIGNATURE_ENTRY(TiledBorderLinearOp) TGFX_OP_SIGNATURE_ENTRY(TiledBorderNearestOp) TGFX_OP_SIGNATURE_ENTRY(TiledSample1Op) TGFX_OP_SIGNATURE_ENTRY(TiledSample1RectOp) TGFX_OP_SIGNATURE_ENTRY(TiledSample2Op) TGFX_OP_SIGNATURE_ENTRY(TiledSample2RectOp) TGFX_OP_SIGNATURE_ENTRY(TiledSample4Op) TGFX_OP_SIGNATURE_ENTRY(TiledSample4RectOp) TGFX_OP_SIGNATURE_ENTRY(ClampSubsetOp) TGFX_OP_SIGNATURE_ENTRY(DeviceCoordOp) TGFX_OP_SIGNATURE_ENTRY(AlphaModulateOp) TGFX_OP_SIGNATURE_ENTRY(YUVToRGBOp) TGFX_OP_SIGNATURE_ENTRY(ColorSpaceXformOp) TGFX_OP_SIGNATURE_ENTRY(UnrolledBinaryGradientOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendClearOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendColorOp)
                                                            TGFX_OP_SIGNATURE_ENTRY(
                                                                XpBlendColorBurnOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendColorDodgeOp)
                                                                TGFX_OP_SIGNATURE_ENTRY(
                                                                    XpBlendDarkenOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendDifferenceOp)
                                                                    TGFX_OP_SIGNATURE_ENTRY(
                                                                        XpBlendDstOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendDstATopOp)
                                                                        TGFX_OP_SIGNATURE_ENTRY(
                                                                            XpBlendDstInOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendDstOutOp)
                                                                            TGFX_OP_SIGNATURE_ENTRY(
                                                                                XpBlendDstOverOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendExclusionOp)
                                                                                TGFX_OP_SIGNATURE_ENTRY(
                                                                                    XpBlendHardLightOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendHueOp)
                                                                                    TGFX_OP_SIGNATURE_ENTRY(
                                                                                        XpBlendLightenOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendLuminosityOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendModulateOp)
                                                                                        TGFX_OP_SIGNATURE_ENTRY(XpBlendMultiplyOp) TGFX_OP_SIGNATURE_ENTRY(
                                                                                            XpBlendOverlayOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendPlusDarkerOp)
                                                                                            TGFX_OP_SIGNATURE_ENTRY(XpBlendPlusLighterOp) TGFX_OP_SIGNATURE_ENTRY(
                                                                                                XpBlendSaturationOp) TGFX_OP_SIGNATURE_ENTRY(XpBlendScreenOp)
                                                                                                TGFX_OP_SIGNATURE_ENTRY(XpBlendSoftLightOp) TGFX_OP_SIGNATURE_ENTRY(
                                                                                                    XpBlendSrcOp)
                                                                                                    TGFX_OP_SIGNATURE_ENTRY(
                                                                                                        XpBlendSrcATopOp)
                                                                                                        TGFX_OP_SIGNATURE_ENTRY(
                                                                                                            XpBlendSrcInOp)
                                                                                                            TGFX_OP_SIGNATURE_ENTRY(
                                                                                                                XpBlendSrcOutOp)
                                                                                                                TGFX_OP_SIGNATURE_ENTRY(
                                                                                                                    XpBlendSrcOverOp)
                                                                                                                    TGFX_OP_SIGNATURE_ENTRY(
                                                                                                                        XpBlendXorOp)};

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

TGFX_TEST(OpSignatureTest, EveryManifestOperatorHasADeclaration) {
  // The reverse lock: a new //@op without a hand-written declaration (or without an entry here)
  // fails this test instead of silently shrinking the signature coverage.
  const auto entryCount = sizeof(kSignatureEntries) / sizeof(kSignatureEntries[0]);
  EXPECT_EQ(OperatorCount(), entryCount);
  for (size_t index = 0; index < OperatorCount(); ++index) {
    const auto* desc = OperatorAt(index);
    ASSERT_NE(desc, nullptr);
    ASSERT_NE(desc->debugName, nullptr);
    bool found = false;
    for (size_t entry = 0; entry < entryCount; ++entry) {
      if (std::strcmp(kSignatureEntries[entry].opName, desc->debugName) == 0) {
        found = true;
        break;
      }
    }
    EXPECT_TRUE(found) << "the operator " << desc->debugName << " has no declaration entry";
  }
}

}  // namespace tgfx
