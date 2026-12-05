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

static constexpr int MaxIntervals = UnrolledBinaryGradientColorizer::kSlotCount;
/// The mirror's parameter table names the slots: color and intervalCount come first, then the
/// eight scale slots followed by the eight bias slots.
static constexpr uint32_t kScaleSlotBase = 2;
static constexpr uint32_t kBiasSlotBase = kScaleSlotBase + 8;

/// A slot the interval count excludes stays invalid (the Value default), and the call substitutes
/// zero for it. A raw ValueID array zero-initialized here would read as a real value id.
static Value<Float4> UniformOrZero(ProgramIRBuilder* ir, Value<Float4> value) {
  if (value.id() == INVALID_VALUE_ID) {
    return Value<Float4>::Make(ir, ConstantVec4(ir, 0.0f));
  }
  return value;
}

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
  if (!RequireInputOutput(InputsOf(args))) {
    return;
  }
  auto* ir = args.irBuilder;
  const auto thresholds1_7 = FragmentUniform<Float4>(ir, UnrolledBinaryGradientOp::thresholds1_7);
  const auto thresholds9_13 = FragmentUniform<Float4>(ir, UnrolledBinaryGradientOp::thresholds9_13);
  Value<Float4> scaleSlots[kSlotCount];
  Value<Float4> biasSlots[kSlotCount];
  for (int i = 0; i < kSlotCount; ++i) {
    if (intervalCount > i) {
      scaleSlots[i] = FragmentUniform<Float4>(
          ir, UnrolledBinaryGradientOp::kParams[kScaleSlotBase + static_cast<uint32_t>(i)].name);
    }
  }
  for (int i = 0; i < kSlotCount; ++i) {
    if (intervalCount > i) {
      biasSlots[i] = FragmentUniform<Float4>(
          ir, UnrolledBinaryGradientOp::kParams[kBiasSlotBase + static_cast<uint32_t>(i)].name);
    }
  }
  const auto result = UnrolledBinaryGradientOp::Emit(
      ir, Value<Float4>::Make(ir, args.inputValue), intervalCount, UniformOrZero(ir, scaleSlots[0]),
      UniformOrZero(ir, scaleSlots[1]), UniformOrZero(ir, scaleSlots[2]),
      UniformOrZero(ir, scaleSlots[3]), UniformOrZero(ir, scaleSlots[4]),
      UniformOrZero(ir, scaleSlots[5]), UniformOrZero(ir, scaleSlots[6]),
      UniformOrZero(ir, scaleSlots[7]), UniformOrZero(ir, biasSlots[0]),
      UniformOrZero(ir, biasSlots[1]), UniformOrZero(ir, biasSlots[2]),
      UniformOrZero(ir, biasSlots[3]), UniformOrZero(ir, biasSlots[4]),
      UniformOrZero(ir, biasSlots[5]), UniformOrZero(ir, biasSlots[6]),
      UniformOrZero(ir, biasSlots[7]), UniformOrZero(ir, thresholds1_7),
      UniformOrZero(ir, thresholds9_13));
  ir->StoreOutput(args.outputValue, result);
}

void GLSLUnrolledBinaryGradientColorizer::onSetData(UniformData* /*vertexUniformData*/,
                                                    UniformData* fragmentUniformData) const {
  for (int i = 0; i < kSlotCount; ++i) {
    if (intervalCount > i) {
      const auto& scale = scales[i];
      fragmentUniformData->setData(
          UnrolledBinaryGradientOp::kParams[kScaleSlotBase + static_cast<uint32_t>(i)].name,
          std::array<float, 4>{scale.red, scale.green, scale.blue, scale.alpha});
    }
  }
  for (int i = 0; i < kSlotCount; ++i) {
    if (intervalCount > i) {
      const auto& bias = biases[i];
      fragmentUniformData->setData(
          UnrolledBinaryGradientOp::kParams[kBiasSlotBase + static_cast<uint32_t>(i)].name,
          std::array<float, 4>{bias.red, bias.green, bias.blue, bias.alpha});
    }
  }
  fragmentUniformData->setData(UnrolledBinaryGradientOp::thresholds1_7,
                               std::array<float, 4>{thresholds1_7.left, thresholds1_7.top,
                                                    thresholds1_7.right, thresholds1_7.bottom});
  fragmentUniformData->setData(UnrolledBinaryGradientOp::thresholds9_13,
                               std::array<float, 4>{thresholds9_13.left, thresholds9_13.top,
                                                    thresholds9_13.right, thresholds9_13.bottom});
}
}  // namespace tgfx
