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
   * Builds a picture-backed source whose image covers the recording's conservative bounds. The
   * image wrapper is cheap; its pixels are still rasterized lazily.
   */
  static std::shared_ptr<StyleInputSource> MakeFromPicture(std::shared_ptr<Picture> picture,
                                                           std::shared_ptr<ColorSpace> colorSpace);

  virtual ~StyleInputSource() = default;

  /** Returns the source kind. */
  Type type() const {
    return _type;
  }

  /** Returns the primary source image. */
  const std::shared_ptr<Image>& image() const {
    return _image;
  }

  /**
   * Returns the top-left corner of the source image: the layer-local origin times contentScale as
   * the primary content, relative to that content image as an extra source, both in scaled pixels.
   */
  Point imageOffset() const {
    return _imageOffset;
  }

  /**
   * Returns the source extent in the image's pixel frame, whose origin is imageOffset(). When
   * requestTightBounds is true, a picture-backed source lazily measures and caches the drawn
   * bounds. Glyph measurement can use raster-ready backend bounds that are rounded or outset, so
   * the result may slightly exceed the conservative raster extent. Consumers that need clipped
   * bounds should intersect after rounding.
   */
  Rect getBounds(bool requestTightBounds = false) const;

  /**
   * Returns a source sharing the recording with a rasterized GPU image cache, or nullptr when the
   * source has no image.
   */
  virtual std::shared_ptr<StyleInputSource> makeRasterized() const;

 protected:
  StyleInputSource(Type type, std::shared_ptr<Image> image, Point imageOffset)
      : _type(type), _image(std::move(image)), _imageOffset(imageOffset) {
  }

  StyleInputSource(Type type, std::shared_ptr<Picture> picture, std::shared_ptr<Image> image,
                   Point imageOffset)
      : _type(type), _image(std::move(image)), _imageOffset(imageOffset),
        _picture(std::move(picture)) {
  }

  virtual Rect computeTightBounds() const;

  const std::shared_ptr<Picture>& picture() const {
    return _picture;
  }

 private:
  Type _type = Type::Base;
  std::shared_ptr<Image> _image;
  Point _imageOffset = {};
  std::shared_ptr<Picture> _picture = nullptr;
  mutable std::optional<Rect> _tightBounds;
};

/**
 * Input source for the layer's geometry: its raster plus the exact outline of the same content,
 * when that content has a single one. The raster is opaque over the geometry except where an image
 * shader fills it; only that shader keeps the image's own transparent pixels.
 */
class GeometryInputSource : public StyleInputSource {
 public:
  /**
   * Optional metadata supplied while building a Geometry source. layerBounds is the layer's own
   * painted geometry bounds in unscaled layer coordinates; it is scaled to the source pixel frame
   * to clamp the raster to the painted geometry. It is returned by layerBounds() only when no
   * single shape was extracted; extracted shape bounds take precedence. opticalShape is the single
   * base outline without stroke expansion, and coverageDiffersFromOptical reports that the painted
   * coverage (including stroke expansion or image-shader alpha) differs from that outline.
   */
  struct Options {
    std::optional<Rect> layerBounds = std::nullopt;
    /** The single base outline of the content without stroke expansion, when it has one. */
    std::optional<StyledShape> opticalShape = std::nullopt;
    /** Whether the recorded painted coverage extends outside or differs from opticalShape. */
    bool coverageDiffersFromOptical = false;
  };

  /**
   * Builds the source from a recorded picture. The raster uses the picture's conservative bounds,
   * while getBounds(true) prefers the extracted shape's exact bounds and otherwise measures the
   * drawn geometry from that same recording.
   * @param picture The recorded picture containing the geometry.
   * @param contentScale The scale mapping layer coordinates to source pixels.
   * @param colorSpace The color space of the rasterized source.
   */
  static std::shared_ptr<GeometryInputSource> Make(std::shared_ptr<Picture> picture,
                                                   float contentScale,
                                                   std::shared_ptr<ColorSpace> colorSpace);
  /**
   * Builds the source from a recorded picture with optional layer metadata.
   * @param picture The recorded picture containing the geometry.
   * @param contentScale The scale mapping layer coordinates to source pixels.
   * @param colorSpace The color space of the rasterized source.
   * @param options Optional layer metadata: painted bounds used to clamp the raster extent and
   *                serve as fallback layerBounds(), the optical base outline, and whether painted
   *                coverage differs from it.
   */
  static std::shared_ptr<GeometryInputSource> Make(std::shared_ptr<Picture> picture,
                                                   float contentScale,
                                                   std::shared_ptr<ColorSpace> colorSpace,
                                                   const Options& options);

  /**
   * The same recording, rasterized for a GPU cache; the offset, extracted shape and optical
   * coverage metadata are carried over.
   */
  std::shared_ptr<StyleInputSource> makeRasterized() const override;

  /** Returns the vector shape of the same content, empty when that content has none. */
  const std::optional<StyledShape>& shape() const {
    return _shape;
  }

  /**
   * Returns the optical base outline of the content, independent of stroke expansion. It is
   * present when the content has a single base outline even if stroked paint extends past it.
   */
  const std::optional<StyledShape>& opticalShape() const {
    return _opticalShape;
  }

  /** Returns true when the painted coverage extends outside or differs from opticalShape(). */
  bool coverageDiffersFromOptical() const {
    return _coverageDiffersFromOptical;
  }

  /**
   * Returns the bounds of the recorded geometry in layer coordinates: the extracted shape bounds
   * when the recording has a single outline, otherwise the layer's own content bounds when
   * supplied by Options, or an empty rect when neither is available. The result is independent of
   * the content scale, unlike the raster tight bounds.
   */
  const Rect& layerBounds() const {
    return _layerBounds;
  }

 private:
  GeometryInputSource(std::shared_ptr<Picture> picture, std::shared_ptr<Image> image,
                      Point imageOffset, float contentScale, std::optional<StyledShape> shape,
                      const Rect& layerBounds, std::optional<StyledShape> opticalShape,
                      bool coverageDiffersFromOptical)
      : StyleInputSource(Type::Geometry, std::move(picture), std::move(image), imageOffset),
        _contentScale(contentScale), _shape(std::move(shape)), _layerBounds(layerBounds),
        _opticalShape(std::move(opticalShape)),
        _coverageDiffersFromOptical(coverageDiffersFromOptical) {
  }

  Rect computeTightBounds() const override;

  float _contentScale = 1.0f;
  std::optional<StyledShape> _shape = std::nullopt;
  Rect _layerBounds = {};
  std::optional<StyledShape> _opticalShape = std::nullopt;
  bool _coverageDiffersFromOptical = false;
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
      std::shared_ptr<Picture> picture, std::shared_ptr<ColorSpace> colorSpace,
      std::optional<StyledShape> contentShape = std::nullopt);

  std::shared_ptr<StyleInputSource> makeRasterized() const override;

  /** Returns the same recording and raster rebased to a new image offset. */
  std::shared_ptr<ContourInputSource> makeWithOffset(Point imageOffset,
                                                     std::optional<StyledShape> contentShape) const;

  /** Returns the content shape of the shared content, not the shape of this contour raster. */
  const std::optional<StyledShape>& contentShape() const {
    return _contentShape;
  }

 private:
  std::optional<StyledShape> _contentShape = std::nullopt;

  ContourInputSource(std::shared_ptr<Picture> picture, std::shared_ptr<Image> image,
                     Point imageOffset, std::optional<StyledShape> contentShape)
      : StyleInputSource(Type::Contour, std::move(picture), std::move(image), imageOffset),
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
