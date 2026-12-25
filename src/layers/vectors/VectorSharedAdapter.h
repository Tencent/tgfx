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

#include <cstddef>
#include <cstdint>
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

/**
 * Per-layer cache shared by consecutive TryEvaluateVectorShared calls. key and keyPaths describe
 * only local geometry and modifier structure; slots reuse the previous Geometry and Shape
 * instances while that structure and the slot metadata match. shapeCacheMisses counts slots that
 * missed reuse across successful evaluations.
 */
struct VectorSharedCache {
  struct Slot {
    uint64_t slotId = 0;
    uint64_t sourceId = 0;
    std::vector<uint64_t> trimIds = {};
    std::shared_ptr<const vector::Geometry> geometry = nullptr;
    std::shared_ptr<Shape> shape = nullptr;
  };

  std::vector<uint64_t> key = {};
  std::vector<Path> keyPaths = {};
  std::vector<Slot> slots = {};
  size_t shapeCacheMisses = 0;
};

/**
 * PathProvider that exposes one immutable shared vector Geometry through the TGFX PathProvider
 * interface. The provider keeps only the geometry reference, so callers can retain the resulting
 * Shape across paint-only changes while the Geometry remains alive. getBounds() and fillType()
 * delegate to the geometry's parameter-derived queries without materializing the outline;
 * getPath() materializes through Geometry::pathGeometry() on first use.
 */
class VectorPathProvider final : public PathProvider {
 public:
  /**
   * Creates a provider for the given immutable geometry. Passing nullptr yields empty path, empty
   * bounds and winding fill type.
   */
  explicit VectorPathProvider(std::shared_ptr<const vector::Geometry> geometry);

  /**
   * Materializes the geometry outline into a TGFX Path and updates the path's shape metadata.
   */
  Path getPath() const override;

  /**
   * Returns the parameter-derived outline bounds in local coordinates without materializing.
   */
  Rect getBounds() const override;

  /**
   * Returns the geometry fill rule mapped to the TGFX fill type without materializing.
   */
  PathFillType fillType() const override;

 private:
  std::shared_ptr<const vector::Geometry> geometry = nullptr;
};

/**
 * Evaluates elements through tgfx::vector::VectorContext when every enabled element is one of
 * Rectangle, Ellipse, ShapePath, Polystar, FillStyle, StrokeStyle, TrimPath, Repeater, or a
 * VectorGroup nested within evaluation::MaxVectorScopeDepth. Disabled and null elements are
 * skipped; supported elements submit in document order regardless of whether the scope contains
 * a Polystar, TrimPath or Repeater. Any enabled Text, TextPath, TextModifier, MergePath,
 * RoundCorner, unknown type or over-deep group rejects the whole layer: the function returns
 * false without changing context or cache and the caller runs the original VectorElement::apply
 * path.
 *
 * The cache key records local geometry and modifier structure only: Rectangle and Ellipse
 * parameters including position, Polystar parameters, ShapePath reversed and content in keyPaths
 * with position applied as a translation matrix, TrimPath range and type, Repeater
 * copies/offset/order, and group begin/end markers. FillStyle and StrokeStyle fields, group
 * matrix/alpha, and Repeater anchor/position/rotation/scale/alpha stay out of the key. A slot is
 * reused only when key and keyPaths match and slotId, sourceId and trimIds match; a hit keeps the
 * cached Geometry and Shape instances without materializing, while a miss creates a
 * VectorPathProvider over the fresh Geometry without materializing its outline and increments
 * shapeCacheMisses. Painters are rebuilt for every evaluation from the current paint entries,
 * color sources and bindings.
 *
 * Returns false and clears context without modifying cache when submission fails, a fresh
 * Geometry reports failed(), or Shape::MakeFrom returns null. Cache key, slots and
 * shapeCacheMisses are written only after the whole evaluation succeeds.
 * @param elements root element list of one layer or group scope.
 * @param cache layer-owned cache reused across recordings while geometry and modifiers match.
 * @param context newly created TGFX vector context to populate on success.
 */
bool TryEvaluateVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                             std::shared_ptr<VectorSharedCache>* cache, VectorContext* context);

}  // namespace tgfx
