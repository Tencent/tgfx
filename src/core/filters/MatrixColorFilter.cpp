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

#include "MatrixColorFilter.h"
#include "core/utils/ContentKey.h"
#include "core/utils/MathExtra.h"
#include "core/utils/Types.h"
#include "gpu/processors/ColorMatrixFragmentProcessor.h"

namespace tgfx {

std::shared_ptr<ColorFilter> ColorFilter::Matrix(const std::array<float, 20>& rowMajor) {
  return std::make_shared<MatrixColorFilter>(rowMajor);
}

static bool IsAlphaUnchanged(const float matrix[20]) {
  const float* srcA = matrix + 15;
  return FloatNearlyZero(srcA[0]) && FloatNearlyZero(srcA[1]) && FloatNearlyZero(srcA[2]) &&
         FloatNearlyEqual(srcA[3], 1) && FloatNearlyZero(srcA[4]);
}

MatrixColorFilter::MatrixColorFilter(const std::array<float, 20>& matrix)
    : matrix(matrix), alphaIsUnchanged(IsAlphaUnchanged(matrix.data())) {
}

bool MatrixColorFilter::isEqual(const ColorFilter* colorFilter) const {
  auto type = Types::Get(colorFilter);
  if (type != Types::ColorFilterType::Matrix) {
    return false;
  }
  auto other = static_cast<const MatrixColorFilter*>(colorFilter);
  return matrix == other->matrix;
}

bool MatrixColorFilter::affectsTransparentBlack() const {
  // Applying the matrix to (0,0,0,0) produces the offset vector (e, j, o, t) = matrix[4,9,14,19].
  // After clamping to [0,1] and premultiplying (rgb *= a), the result is non-zero only if the alpha
  // offset is positive.
  return std::max(matrix[19], 0.0f) > 0.0f;
}

bool MatrixColorFilter::writeKey(BytesKey* key) const {
  key->write(static_cast<uint32_t>(type()));
  for (auto value : matrix) {
    WriteKeyFloat(key, value);
  }
  return true;
}

PlacementPtr<FragmentProcessor> MatrixColorFilter::asFragmentProcessor(
    Context* context, const std::shared_ptr<ColorSpace>&) const {
  return ColorMatrixFragmentProcessor::Make(context->drawingAllocator(), matrix);
}
}  // namespace tgfx
