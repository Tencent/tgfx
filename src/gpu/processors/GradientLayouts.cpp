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

#include "ConicGradientLayout.h"
#include "DiamondGradientLayout.h"
#include "LinearGradientLayout.h"
#include "RadialGradientLayout.h"

namespace tgfx {

LinearGradientLayout::LinearGradientLayout(Matrix matrix)
    : FragmentProcessor(ClassID()), coordTransform(matrix) {
  addCoordTransform(&coordTransform);
}

ConicGradientLayout::ConicGradientLayout(Matrix matrix, float bias, float scale)
    : FragmentProcessor(ClassID()), coordTransform(matrix), bias(bias), scale(scale) {
  addCoordTransform(&coordTransform);
}

DiamondGradientLayout::DiamondGradientLayout(Matrix matrix)
    : FragmentProcessor(ClassID()), coordTransform(matrix) {
  addCoordTransform(&coordTransform);
}

RadialGradientLayout::RadialGradientLayout(Matrix matrix)
    : FragmentProcessor(ClassID()), coordTransform(matrix) {
  addCoordTransform(&coordTransform);
}

}  // namespace tgfx
