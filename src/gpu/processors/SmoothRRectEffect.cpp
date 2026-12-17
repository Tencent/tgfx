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

#include "SmoothRRectEffect.h"

namespace tgfx {

void SmoothRRectEffect::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(_needTransform ? 1 : 0));
}

PlacementPtr<SmoothRRectEffect> SmoothRRectEffect::Make(BlockAllocator*, const RRect&,
                                                        const Matrix&, bool) {
  // The IR implementation lands with the smooth-corner operator port; until then the analytic
  // smooth clip is unavailable and the compositor falls back to the clip mask path.
  return nullptr;
}

}  // namespace tgfx
