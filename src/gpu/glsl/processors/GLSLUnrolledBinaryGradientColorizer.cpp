/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "GLSLUnrolledBinaryGradientColorizer.h"
#include <cstdarg>
#include <cstdio>
#include "core/utils/MathExtra.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/UnrolledBinaryGradientOp.h"

namespace {

/// Appends the printf-style text the cascade is built from. The text becomes one RawText IR
/// statement, so the body printer never sees this processor as source code.
}  // namespace

namespace tgfx {
;

static constexpr int MaxIntervals = 8;

PlacementPtr<UnrolledBinaryGradientColorizer> UnrolledBinaryGradientColorizer::Make(
    BlockAllocator* allocator, const Color* colors, const float* positions, int count) {
  // Depending on how the positions resolve into hard stops or regular stops, the number of
  // intervals specified by the number of colors/positions can change. For instance, a plain
  // 3 color gradient is two intervals, but a 4 color gradient with a hard stop is also
  // two intervals. At the most extreme end, an 8 interval gradient made entirely of hard
  // stops has 16 colors.

  if (count > MaxColorCount) {
    // Definitely cannot represent this gradient configuration
    return nullptr;
  }

  // The raster implementation also uses scales and biases, but since they must be calculated
  // after the dst color space is applied, it limits our ability to cache their values.
  Color scales[MaxIntervals];
  Color biases[MaxIntervals];
  float thresholds[MaxIntervals];

  int intervalCount = 0;

  for (int i = 0; i < count - 1; i++) {
    if (intervalCount >= MaxIntervals) {
      // Already reached MaxIntervals, and haven't run out of color stops so this
      // gradient cannot be represented by this shader.
      return nullptr;
    }

    auto t0 = positions[i];
    auto t1 = positions[i + 1];
    auto dt = t1 - t0;
    // If the interval is empty, skip to the next interval. This will automatically create
    // distinct hard stop intervals as needed. It also protects against malformed gradients
    // that have repeated hard stops at the very beginning that are effectively unreachable.
    if (FloatNearlyZero(dt)) {
      continue;
    }

    for (int j = 0; j < 4; ++j) {
      auto c0 = colors[i][j];
      auto c1 = colors[i + 1][j];
      auto scale = (c1 - c0) / dt;
      auto bias = c0 - t0 * scale;
      scales[intervalCount][j] = scale;
      biases[intervalCount][j] = bias;
    }
    thresholds[intervalCount] = t1;
    intervalCount++;
  }

  // set the unused values to something consistent
  for (int i = intervalCount; i < MaxIntervals; i++) {
    scales[i] = Color::Transparent();
    biases[i] = Color::Transparent();
    thresholds[i] = 0.0;
  }

  return allocator->make<GLSLUnrolledBinaryGradientColorizer>(
      intervalCount, scales, biases,
      Rect::MakeLTRB(thresholds[0], thresholds[1], thresholds[2], thresholds[3]),
      Rect::MakeLTRB(thresholds[4], thresholds[5], thresholds[6], 0.0));
}

GLSLUnrolledBinaryGradientColorizer::GLSLUnrolledBinaryGradientColorizer(
    int intervalCount, Color* scales, Color* biases, Rect thresholds1_7, Rect thresholds9_13)
    : UnrolledBinaryGradientColorizer(intervalCount, scales, biases, thresholds1_7,
                                      thresholds9_13) {
}

void GLSLUnrolledBinaryGradientColorizer::emitCode(EmitArgs& args) const {
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  auto* ir = args.irBuilder;
  auto uniformValue = [&](ValueID value) -> Value<Float4> {
    if (value == INVALID_VALUE_ID) {
      return Value<Float4>::Make(ir, ConstantVec4(ir, 0.0f));
    }
    return Value<Float4>::Make(ir, value);
  };
  const auto thresholds1_7 =
      FragmentUniform(ir, UnrolledBinaryGradientOp::thresholds1_7, SLType::Float4);
  const auto thresholds9_13 =
      FragmentUniform(ir, UnrolledBinaryGradientOp::thresholds9_13, SLType::Float4);
  ValueID scale0_1 = INVALID_VALUE_ID;
  ValueID scale2_3 = INVALID_VALUE_ID;
  ValueID scale4_5 = INVALID_VALUE_ID;
  ValueID scale6_7 = INVALID_VALUE_ID;
  ValueID scale8_9 = INVALID_VALUE_ID;
  ValueID scale10_11 = INVALID_VALUE_ID;
  ValueID scale12_13 = INVALID_VALUE_ID;
  ValueID scale14_15 = INVALID_VALUE_ID;
  ValueID bias0_1 = INVALID_VALUE_ID;
  ValueID bias2_3 = INVALID_VALUE_ID;
  ValueID bias4_5 = INVALID_VALUE_ID;
  ValueID bias6_7 = INVALID_VALUE_ID;
  ValueID bias8_9 = INVALID_VALUE_ID;
  ValueID bias10_11 = INVALID_VALUE_ID;
  ValueID bias12_13 = INVALID_VALUE_ID;
  ValueID bias14_15 = INVALID_VALUE_ID;
  if (intervalCount > 0) {
    scale0_1 = FragmentUniform(ir, UnrolledBinaryGradientOp::scale0_1, SLType::Float4);
  }
  if (intervalCount > 1) {
    scale2_3 = FragmentUniform(ir, UnrolledBinaryGradientOp::scale2_3, SLType::Float4);
  }
  if (intervalCount > 2) {
    scale4_5 = FragmentUniform(ir, UnrolledBinaryGradientOp::scale4_5, SLType::Float4);
  }
  if (intervalCount > 3) {
    scale6_7 = FragmentUniform(ir, UnrolledBinaryGradientOp::scale6_7, SLType::Float4);
  }
  if (intervalCount > 4) {
    scale8_9 = FragmentUniform(ir, UnrolledBinaryGradientOp::scale8_9, SLType::Float4);
  }
  if (intervalCount > 5) {
    scale10_11 = FragmentUniform(ir, UnrolledBinaryGradientOp::scale10_11, SLType::Float4);
  }
  if (intervalCount > 6) {
    scale12_13 = FragmentUniform(ir, UnrolledBinaryGradientOp::scale12_13, SLType::Float4);
  }
  if (intervalCount > 7) {
    scale14_15 = FragmentUniform(ir, UnrolledBinaryGradientOp::scale14_15, SLType::Float4);
  }
  if (intervalCount > 0) {
    bias0_1 = FragmentUniform(ir, UnrolledBinaryGradientOp::bias0_1, SLType::Float4);
  }
  if (intervalCount > 1) {
    bias2_3 = FragmentUniform(ir, UnrolledBinaryGradientOp::bias2_3, SLType::Float4);
  }
  if (intervalCount > 2) {
    bias4_5 = FragmentUniform(ir, UnrolledBinaryGradientOp::bias4_5, SLType::Float4);
  }
  if (intervalCount > 3) {
    bias6_7 = FragmentUniform(ir, UnrolledBinaryGradientOp::bias6_7, SLType::Float4);
  }
  if (intervalCount > 4) {
    bias8_9 = FragmentUniform(ir, UnrolledBinaryGradientOp::bias8_9, SLType::Float4);
  }
  if (intervalCount > 5) {
    bias10_11 = FragmentUniform(ir, UnrolledBinaryGradientOp::bias10_11, SLType::Float4);
  }
  if (intervalCount > 6) {
    bias12_13 = FragmentUniform(ir, UnrolledBinaryGradientOp::bias12_13, SLType::Float4);
  }
  if (intervalCount > 7) {
    bias14_15 = FragmentUniform(ir, UnrolledBinaryGradientOp::bias14_15, SLType::Float4);
  }
  const auto result = UnrolledBinaryGradientOp::Emit(
      ir, Value<Float4>::Make(ir, args.inputValue), intervalCount, uniformValue(scale0_1),
      uniformValue(scale2_3), uniformValue(scale4_5), uniformValue(scale6_7),
      uniformValue(scale8_9), uniformValue(scale10_11), uniformValue(scale12_13),
      uniformValue(scale14_15), uniformValue(bias0_1), uniformValue(bias2_3), uniformValue(bias4_5),
      uniformValue(bias6_7), uniformValue(bias8_9), uniformValue(bias10_11),
      uniformValue(bias12_13), uniformValue(bias14_15), uniformValue(thresholds1_7),
      uniformValue(thresholds9_13));
  ir->StoreOutput(args.outputValue, result.id());
}

void GLSLUnrolledBinaryGradientColorizer::onSetData(UniformData* /*vertexUniformData*/,
                                                    UniformData* fragmentUniformData) const {
  if (intervalCount > 0) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::scale0_1,
        std::array<float, 4>{scale0_1.red, scale0_1.green, scale0_1.blue, scale0_1.alpha});
  }
  if (intervalCount > 1) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::scale2_3,
        std::array<float, 4>{scale2_3.red, scale2_3.green, scale2_3.blue, scale2_3.alpha});
  }
  if (intervalCount > 2) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::scale4_5,
        std::array<float, 4>{scale4_5.red, scale4_5.green, scale4_5.blue, scale4_5.alpha});
  }
  if (intervalCount > 3) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::scale6_7,
        std::array<float, 4>{scale6_7.red, scale6_7.green, scale6_7.blue, scale6_7.alpha});
  }
  if (intervalCount > 4) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::scale8_9,
        std::array<float, 4>{scale8_9.red, scale8_9.green, scale8_9.blue, scale8_9.alpha});
  }
  if (intervalCount > 5) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::scale10_11,
        std::array<float, 4>{scale10_11.red, scale10_11.green, scale10_11.blue, scale10_11.alpha});
  }
  if (intervalCount > 6) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::scale12_13,
        std::array<float, 4>{scale12_13.red, scale12_13.green, scale12_13.blue, scale12_13.alpha});
  }
  if (intervalCount > 7) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::scale14_15,
        std::array<float, 4>{scale14_15.red, scale14_15.green, scale14_15.blue, scale14_15.alpha});
  }
  if (intervalCount > 0) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::bias0_1,
        std::array<float, 4>{bias0_1.red, bias0_1.green, bias0_1.blue, bias0_1.alpha});
  }
  if (intervalCount > 1) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::bias2_3,
        std::array<float, 4>{bias2_3.red, bias2_3.green, bias2_3.blue, bias2_3.alpha});
  }
  if (intervalCount > 2) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::bias4_5,
        std::array<float, 4>{bias4_5.red, bias4_5.green, bias4_5.blue, bias4_5.alpha});
  }
  if (intervalCount > 3) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::bias6_7,
        std::array<float, 4>{bias6_7.red, bias6_7.green, bias6_7.blue, bias6_7.alpha});
  }
  if (intervalCount > 4) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::bias8_9,
        std::array<float, 4>{bias8_9.red, bias8_9.green, bias8_9.blue, bias8_9.alpha});
  }
  if (intervalCount > 5) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::bias10_11,
        std::array<float, 4>{bias10_11.red, bias10_11.green, bias10_11.blue, bias10_11.alpha});
  }
  if (intervalCount > 6) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::bias12_13,
        std::array<float, 4>{bias12_13.red, bias12_13.green, bias12_13.blue, bias12_13.alpha});
  }
  if (intervalCount > 7) {
    fragmentUniformData->setData(
        UnrolledBinaryGradientOp::bias14_15,
        std::array<float, 4>{bias14_15.red, bias14_15.green, bias14_15.blue, bias14_15.alpha});
  }
  fragmentUniformData->setData(UnrolledBinaryGradientOp::thresholds1_7,
                               std::array<float, 4>{thresholds1_7.left, thresholds1_7.top,
                                                    thresholds1_7.right, thresholds1_7.bottom});
  fragmentUniformData->setData(UnrolledBinaryGradientOp::thresholds9_13,
                               std::array<float, 4>{thresholds9_13.left, thresholds9_13.top,
                                                    thresholds9_13.right, thresholds9_13.bottom});
}
}  // namespace tgfx
