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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include "gpu/proxies/TextureProxy.h"
#include "gpu/resources/ResourceKey.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

class GlassHeightFieldCache;

// The separable tent blur is a fixed 65-tap pass over at most this many texels on each side. Field
// density must keep the requested layer-space smoothing radius within this limit.
static constexpr int MaxHeightFieldBlurRadius = 64;
// Shader central differences and the transparent field halo reserve at most this many layer pixels.
static constexpr float MaxHeightFieldGradientReach = 6.0f;

/**
 * Describes the shape-derived height field used by arbitrary-shape Glass. The source coverage is
 * resampled onto one full-layer grid before any window is taken, so local windows share the same
 * sampling phase. textureRect may include transparent support outside that grid for the coverage
 * blur and optical central differences.
 */
struct GlassHeightFieldRequest {
  std::shared_ptr<Image> source = nullptr;
  // Optional vector coverage in the same image bounds. When present it also replaces source as the
  // height coverage source, so the generated field stays independent of the zoom-scaled content
  // raster. Leave null when no exact outline exists; raster alpha holes must not be replaced by a
  // path.
  std::shared_ptr<Image> bevelSource = nullptr;
  // Optional exact outline in the bevel source image pixel coordinates. When present, the bevel
  // seed is derived from this path instead of from raster coverage.
  std::optional<Path> bevelPath = std::nullopt;
  // Optional region of source in source pixel coordinates mapped onto the field core. Empty means
  // the full source image. Lets a conservative content raster align with the exact shape bounds
  // without recording a temporary picture at draw time.
  Rect sourceCrop = {};
  // Optional exact outline and the matrix mapping it into the path raster pixel frame. When
  // present, the path raster and bevelPath are built only on a cache miss, so cache hits do not
  // record a temporary picture or copy the path every draw.
  std::optional<Path> pathOutline = std::nullopt;
  Matrix pathMatrix = Matrix::I();
  int pathRasterWidth = 0;
  int pathRasterHeight = 0;
  int width = 0;
  int height = 0;
  Rect textureRect = {};
  float smoothingRadiusLayerPixels = 1.0f;
  float bevelWidthLayerPixels = 1.0f;
  // Bevel texels per layer pixel. The captured map is about two texels per node pixel; at high
  // zoom the field uses more texels so the bevel edge keeps one texel per screen pixel.
  float bevelTexelsPerLayerPixel = 2.0f;
  Point pixelToLayerPixel = {1.0f, 1.0f};
  // Optional cache of the fields generated for one layer geometry. Requests with equal parameters
  // reuse the cached textures instead of regenerating them.
  std::shared_ptr<GlassHeightFieldCache> cache = nullptr;

  bool isValid() const;
};

/**
 * RGB carries a 24-bit antialiased coverage field blurred by smoothingRadiusLayerPixels. The
 * independent bevel texture stores a signed boundary distance in alpha, with zero distance encoded
 * as 0.5. The shader maps that alpha to [-1, 1] before mixing rim and inner displacement.
 */
struct GlassHeightField {
  std::shared_ptr<TextureProxy> texture = nullptr;
  Rect textureRect = {};
  int fullWidth = 0;
  int fullHeight = 0;
  Point pixelToLayerPixel = {1.0f, 1.0f};

  std::shared_ptr<TextureProxy> bevelTexture = nullptr;
  Rect bevelTextureRect = {};
  int bevelFullWidth = 0;
  int bevelFullHeight = 0;

  bool isValid() const {
    return texture != nullptr && bevelTexture != nullptr;
  }
};

/**
 * Returns the field cache shared by every GlassStyle that draws the given geometry version, or
 * nullptr for version 0. Editors often rebuild layer style objects while the geometry stays
 * unchanged; sharing the cache by version keeps the generated fields instead of discarding them
 * with the previous style instance.
 */
std::shared_ptr<GlassHeightFieldCache> GetGlassHeightFieldCache(uint64_t geometryVersion);

/**
 * Keeps the fields generated for one geometry version of a layer. The textures carry unique keys,
 * so the GPU resource cache owns them and evicts them under its budget; this object only records
 * their parameters. A layer whose geometry changes gets a new cache, which orphans the old keys.
 */
class GlassHeightFieldCache {
 public:
  explicit GlassHeightFieldCache(uint64_t geometryVersion);

  uint64_t geometryVersion() const {
    return _geometryVersion;
  }

  /**
   * Returns the field stored for the request's parameters, or an invalid field when none is stored
   * or its textures have left the GPU resource cache.
   */
  GlassHeightField find(Context* context, const GlassHeightFieldRequest& request);

  /**
   * Stores a field generated for the request's parameters.
   */
  void add(Context* context, const GlassHeightFieldRequest& request, const GlassHeightField& field);

 private:
  struct Entry {
    GlassHeightField field = {};
    UniqueKey heightKey = {};
    UniqueKey bevelKey = {};
  };

  UniqueKey makeEntryKey(const GlassHeightFieldRequest& request, float maxTextureDimension) const;

  uint64_t _geometryVersion = 0;
  UniqueKey _uniqueKey = UniqueKey::Make();
  ResourceKeyMap<Entry> _entries = {};
  std::mutex _entriesMutex = {};
};

/**
 * Generates a tent-blurred coverage height and an independently sampled signed boundary distance.
 * Increasing bevel density does not change the height grid or its smoothing radius. The distance
 * generation is a TGFX implementation, not a reconstruction of Figma's complete bevel generator.
 * When request.cache is set, a field stored for the same parameters is returned without any GPU or
 * CPU generation, and a newly generated field is stored there.
 */
GlassHeightField GenerateGlassHeightField(Context* context, const GlassHeightFieldRequest& request);

}  // namespace tgfx
