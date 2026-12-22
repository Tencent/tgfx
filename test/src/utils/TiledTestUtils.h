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

#include "layers/displaylist/render/DisplayListTiledRenderer.h"
#include "tgfx/layers/DisplayList.h"
#include "utils/TestUtils.h"

namespace tgfx {
TGFX_PRIVATE_ACCESS(
    inline DisplayListTiledRenderer* Tiled(DisplayList* list) {
      DEBUG_ASSERT(list != nullptr && list->renderer != nullptr &&
                   list->renderer->renderMode() == RenderMode::Tiled);
      return static_cast<DisplayListTiledRenderer*>(list->renderer.get());
    }

    inline TileStorage* TiledStorage(DisplayList* list) { return &Tiled(list)->storage; }

    inline TilePool* TiledPool(DisplayList* list) { return TiledStorage(list)->pool(); })
}  // namespace tgfx
