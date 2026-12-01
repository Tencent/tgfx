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
#include <optional>
#include <vector>
#include "tgfx/core/Image.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/layers/layerstyles/StyledShape.h"

namespace tgfx {
class ColorSpace;
class Picture;

/**
 * A source a LayerStyle may consume, as its primary content or as an extra source.
 */
class StyleInputSource {
 public:
  /**
   * The kind of source carried by this object.
   */
  enum class Type {
    /** A plain image source, such as the shared content or the background below the layer. */
    Base,
    /** The layer's geometry on its own, without its descendants. */
    Geometry,
    /**
     * The shared subtree contour: received by a Geometry style whose layer has no geometry of its
     * own, and also requested as an extra source by styles that need the subtree outline.
     */
    Contour
  };

  /**
   * Creates a plain image source.
   * @param image The source image.
   * @param imageOffset The top-left corner of the source image, in the frame its role implies. See
   *                    imageOffset().
   */
  StyleInputSource(std::shared_ptr<Image> image, Point imageOffset)
      : _type(Type::Base), _image(std::move(image)), _imageOffset(imageOffset) {
  }

  /**
   * Builds a conservative picture-backed source. Its conservative image, tight image, and tight
   * bounds are derived lazily from the recording.
   */
  static std::shared_ptr<StyleInputSource> MakeFromPicture(std::shared_ptr<Picture> picture,
                                                           Rect rasterBounds, float contentScale,
                                                           std::shared_ptr<ColorSpace> colorSpace);

  virtual ~StyleInputSource() = default;

  /** Returns the source kind. */
  Type type() const {
    return _type;
  }

  /** Returns the primary source image. */
  const std::shared_ptr<Image>& image() const;

  /**
   * Returns the top-left corner of the source image: the layer-local origin times contentScale as
   * the primary content, relative to that content image as an extra source, both in scaled pixels.
   */
  Point imageOffset() const {
    return _imageOffset;
  }

  /**
   * Returns the source extent in the image's pixel frame. When requestTightBounds is true, a
   * picture-backed source measures its recording and caches the result; otherwise the conservative
   * raster extent is returned.
   */
  Rect getBounds(bool requestTightBounds = false) const;

  /**
   * Returns an image cropped to the exact source bounds and backed by the same recording. The
   * primary image stays conservative; consumers that derive coverage from pixels use this tighter
   * view.
   */
  std::shared_ptr<Image> getTightImage() const;

  /** Returns a source sharing the recording with a rasterized GPU image cache. */
  virtual std::shared_ptr<StyleInputSource> makeRasterized() const;

 protected:
  StyleInputSource(Type type, std::shared_ptr<Image> image, Point imageOffset)
      : _type(type), _image(std::move(image)), _imageOffset(imageOffset) {
  }

  StyleInputSource(Type type, std::shared_ptr<Picture> picture, std::shared_ptr<Image> image,
                   Rect rasterBounds, float contentScale, std::shared_ptr<ColorSpace> colorSpace);

  virtual std::optional<Rect> computeTightBounds() const;

  const std::shared_ptr<Picture>& picture() const {
    return _picture;
  }

  Rect rasterBounds() const {
    return _rasterBounds;
  }

  float contentScale() const {
    return _contentScale;
  }

  std::shared_ptr<ColorSpace> colorSpace() const {
    return _colorSpace;
  }

 private:
  Type _type = Type::Base;
  mutable std::shared_ptr<Image> _image;
  Point _imageOffset = {};
  std::shared_ptr<Picture> _picture = nullptr;
  Rect _rasterBounds = {};
  float _contentScale = 1.0f;
  std::shared_ptr<ColorSpace> _colorSpace = nullptr;
  mutable std::optional<Rect> _tightBounds = std::nullopt;
  mutable bool _tightBoundsComputed = false;
  mutable std::shared_ptr<Image> _tightImage = nullptr;
};

/**
 * Input source for the layer's geometry: its raster plus the exact outline of the same content,
 * when that content has a single one. The raster is opaque over the geometry except where an image
 * shader fills it; only that shader keeps the image's own transparent pixels.
 */
class GeometryInputSource : public StyleInputSource {
 public:
  /**
   * Builds the source from a recorded picture. The raster keeps the picture's conservative bounds,
   * while getBounds(true) measures the drawn geometry from that same recording.
   */
  static std::shared_ptr<GeometryInputSource> Make(std::shared_ptr<Picture> picture,
                                                   float contentScale,
                                                   std::shared_ptr<ColorSpace> colorSpace);

  /** The same recording, rasterized for a GPU cache; the offset and shape are carried over. */
  std::shared_ptr<StyleInputSource> makeRasterized() const override;

  /** Returns the vector shape of the same content, empty when that content has none. */
  const std::optional<StyledShape>& shape() const {
    return _shape;
  }

 private:
  GeometryInputSource(std::shared_ptr<Picture> picture, std::shared_ptr<Image> image,
                      Rect rasterBounds, float contentScale, std::shared_ptr<ColorSpace> colorSpace,
                      std::optional<StyledShape> shape)
      : StyleInputSource(Type::Geometry, std::move(picture), std::move(image), rasterBounds,
                         contentScale, std::move(colorSpace)),
        _shape(std::move(shape)) {
  }

  std::optional<Rect> computeTightBounds() const override;

  std::optional<StyledShape> _shape = std::nullopt;
};

/**
 * Contour input source that additionally carries the content shape used by the generic spread
 * fallback. That shape is derived from the shared content, so it does not describe this contour
 * raster; it has no shape(), and only contentShape() reports it.
 */
class ContourInputSource : public StyleInputSource {
 public:
  /**
   * @param image The rasterized contour image.
   * @param imageOffset The contour image's top-left corner; see imageOffset() for its frame.
   * @param contentShape The content shape this contour's spread fallback was derived from.
   */
  ContourInputSource(std::shared_ptr<Image> image, Point imageOffset,
                     std::optional<StyledShape> contentShape = std::nullopt)
      : StyleInputSource(Type::Contour, std::move(image), imageOffset),
        _contentShape(std::move(contentShape)) {
  }

  static std::shared_ptr<ContourInputSource> MakeFromPicture(
      std::shared_ptr<Picture> picture, Rect rasterBounds, float contentScale,
      std::shared_ptr<ColorSpace> colorSpace,
      std::optional<StyledShape> contentShape = std::nullopt);

  std::shared_ptr<StyleInputSource> makeRasterized() const override;

  /** Returns the content shape of the shared content, not the shape of this contour raster. */
  const std::optional<StyledShape>& contentShape() const {
    return _contentShape;
  }

 private:
  std::optional<StyledShape> _contentShape = std::nullopt;

  ContourInputSource(std::shared_ptr<Picture> picture, std::shared_ptr<Image> image,
                     Rect rasterBounds, float contentScale, std::shared_ptr<ColorSpace> colorSpace,
                     std::optional<StyledShape> contentShape)
      : StyleInputSource(Type::Contour, std::move(picture), std::move(image), rasterBounds,
                         contentScale, std::move(colorSpace)),
        _contentShape(std::move(contentShape)) {
  }
};

/**
 * Contains the source data that a LayerStyle needs to perform its drawing.
 */
struct LayerStyleInput {
  /**
   * The source this style resolves: the layer's geometry, the shared contour standing in for a
   * missing geometry, or the shared content. type() reports which one it is, and shape() exists
   * only on GeometryInputSource, so a consumer that wants the vector outline tests for
   * Type::Geometry and casts. nullptr means nothing to draw, so skip the style.
   */
  std::shared_ptr<StyleInputSource> content = nullptr;

  /**
   * The scale factor of the layer content relative to its original size. Some layer styles have
   * size-related parameters that must be adjusted with this scale factor.
   */
  float contentScale = 1.0f;

  /**
   * Extra sources requested by LayerStyle::extraSourceType() flags. Each source is an independent
   * StyleInputSource, or a ContourInputSource for the shared contour. Use findExtraSource() to
   * retrieve a source by type.
   */
  std::vector<std::shared_ptr<StyleInputSource>> extraSources = {};

  /**
   * Returns the extra source with the specified type, or nullptr when it was not requested or
   * could not be generated.
   */
  const StyleInputSource* findExtraSource(StyleInputSource::Type type) const {
    for (const auto& source : extraSources) {
      if (source != nullptr && source->type() == type) {
        return source.get();
      }
    }
    return nullptr;
  }
};

}  // namespace tgfx
