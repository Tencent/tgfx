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

#include <memory>
#include <vector>
#include "tgfx/core/Path.h"
#include "tgfx/core/PathProvider.h"
#include "tgfx/core/PathTypes.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Shape.h"
#include "tgfx/layers/vectors/VectorElement.h"
#include "vector/VectorContext.h"

namespace tgfx {

class VectorContext;
struct VectorSharedCache;

/**
 * PathProvider that exposes one immutable shared vector Geometry through the TGFX PathProvider
 * interface. The provider keeps only the geometry reference, so callers can retain the resulting
 * Shape across paint-only changes while the Geometry remains alive.
 */
class VectorPathProvider final : public PathProvider {
 public:
  /**
   * Creates a provider for the given immutable geometry. Passing nullptr yields empty path, empty
   * bounds and winding fill type.
   */
  explicit VectorPathProvider(std::shared_ptr<const vector::Geometry> geometry);

  /**
   * Materializes the geometry outline into a TGFX Path.
   */
  Path getPath() const override;

  /**
   * Returns the geometry outline bounds in local coordinates.
   */
  Rect getBounds() const override;

  /**
   * Returns the geometry fill rule mapped to the TGFX fill type.
   */
  PathFillType fillType() const override;

 private:
  std::shared_ptr<const vector::Geometry> geometry = nullptr;
};

/**
 * Evaluates elements through tgfx::vector::VectorContext when the scope needs shared execution:
 * every enabled element is supported by the shared recorder, the scope contains a Polystar, and
 * a TrimPath or Repeater applies after geometry in the same scope. On success, populates context
 * with the finished geometry slots and fill painters bound to those slots, and caches Shapes per
 * logical slot under a key derived only from geometry, modifier and group-transform parameters.
 * Returns false without changing context when the precheck fails, a shared geometry fails to
 * materialize, or shared evaluation fails; callers then run the original VectorElement::apply
 * path.
 * @param elements root element list of one layer or group scope.
 * @param cache layer-owned cache reused across recordings while the geometry key matches.
 * @param context newly created TGFX vector context to populate on success.
 */
bool TryEvaluateVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                             std::shared_ptr<VectorSharedCache>* cache, VectorContext* context);

}  // namespace tgfx
