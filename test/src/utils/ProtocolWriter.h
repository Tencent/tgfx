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

#pragma once

#include <string>
#include "tgfx/svg/SVGCustomWriter.h"

namespace tgfx {

// Test-only custom protocol: use "filter-data" to store ImageFilter parameters.
class ProtocolWriter : public SVGCustomWriter {
 public:
  DOMAttribute writeBlurImageFilter(float blurrinessX, float blurrinessY,
                                    TileMode tileMode) override {
    std::string value = "blur:" + std::to_string(blurrinessX) + "," + std::to_string(blurrinessY) +
                        "," + std::to_string(static_cast<int>(tileMode));
    return {"filter-data", value};
  }

  DOMAttribute writeDropShadowImageFilter(float dx, float dy, float blurrinessX, float blurrinessY,
                                          Color color, bool dropShadowOnly) override {
    std::string value = "dropshadow:" + std::to_string(dx) + "," + std::to_string(dy) + "," +
                        std::to_string(blurrinessX) + "," + std::to_string(blurrinessY) + "," +
                        std::to_string(color.red) + "," + std::to_string(color.green) + "," +
                        std::to_string(color.blue) + "," + std::to_string(color.alpha) + "," +
                        (dropShadowOnly ? "1" : "0");
    return {"filter-data", value};
  }

  DOMAttribute writeInnerShadowImageFilter(float dx, float dy, float blurrinessX, float blurrinessY,
                                           Color color, bool innerShadowOnly) override {
    std::string value = "innershadow:" + std::to_string(dx) + "," + std::to_string(dy) + "," +
                        std::to_string(blurrinessX) + "," + std::to_string(blurrinessY) + "," +
                        std::to_string(color.red) + "," + std::to_string(color.green) + "," +
                        std::to_string(color.blue) + "," + std::to_string(color.alpha) + "," +
                        (innerShadowOnly ? "1" : "0");
    return {"filter-data", value};
  }
};

}  // namespace tgfx
