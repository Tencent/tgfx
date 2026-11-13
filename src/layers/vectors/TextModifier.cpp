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

#include "tgfx/layers/vectors/TextModifier.h"
#include <cmath>
#include "VectorContext.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "tgfx/layers/Layer.h"

namespace tgfx {

static void ApplySkew(Matrix* matrix, float skew, float skewAxis) {
  if (skew == 0.0f && skewAxis == 0.0f) {
    return;
  }
  auto u = cosf(skewAxis);
  auto v = sinf(skewAxis);
  Matrix temp = {};
  temp.setAll(u, -v, 0, v, u, 0);
  matrix->postConcat(temp);
  auto w = tanf(skew);
  temp.setAll(1, w, 0, 0, 1, 0);
  matrix->postConcat(temp);
  temp.setAll(u, v, 0, -v, u, 0);
  matrix->postConcat(temp);
}

static Color BlendColor(const Color& base, const Color& overlay, float factor) {
  if (factor <= 0.0f) {
    return base;
  }
  float blendFactor = overlay.alpha * factor;
  if (blendFactor <= 0.0f) {
    return base;
  }
  float newAlpha = base.alpha + (1.0f - base.alpha) * blendFactor;
  if (blendFactor >= 1.0f) {
    return Color{overlay.red, overlay.green, overlay.blue, newAlpha};
  }
  float baseWeight = base.alpha * (1.0f - blendFactor);
  return Color{(base.red * baseWeight + overlay.red * blendFactor) / newAlpha,
               (base.green * baseWeight + overlay.green * blendFactor) / newAlpha,
               (base.blue * baseWeight + overlay.blue * blendFactor) / newAlpha, newAlpha};
}

std::shared_ptr<TextModifier> TextModifier::Make() {
  return std::shared_ptr<TextModifier>(new TextModifier());
}

void TextModifier::setSelectors(std::vector<std::shared_ptr<TextSelector>> value) {
  for (const auto& owner : owners) {
    for (const auto& selector : _selectors) {
      DEBUG_ASSERT(selector != nullptr);
      selector->detachFromLayer(owner);
    }
    for (const auto& selector : value) {
      DEBUG_ASSERT(selector != nullptr);
      selector->attachToLayer(owner);
    }
  }
  _selectors = std::move(value);
  invalidateContent();
}

void TextModifier::attachToLayer(Layer* layer) {
  VectorElement::attachToLayer(layer);
  for (const auto& selector : _selectors) {
    DEBUG_ASSERT(selector != nullptr);
    selector->attachToLayer(layer);
  }
}

void TextModifier::detachFromLayer(Layer* layer) {
  for (const auto& selector : _selectors) {
    DEBUG_ASSERT(selector != nullptr);
    selector->detachFromLayer(layer);
  }
  VectorElement::detachFromLayer(layer);
}

void TextModifier::setAnchor(Point value) {
  if (_anchor == value) {
    return;
  }
  _anchor = value;
  invalidateContent();
}

void TextModifier::setPosition(Point value) {
  if (_position == value) {
    return;
  }
  _position = value;
  invalidateContent();
}

void TextModifier::setScale(Point value) {
  if (_scale == value) {
    return;
  }
  _scale = value;
  invalidateContent();
}

void TextModifier::setSkew(float value) {
  if (_skew == value) {
    return;
  }
  _skew = value;
  invalidateContent();
}

void TextModifier::setSkewAxis(float value) {
  if (_skewAxis == value) {
    return;
  }
  _skewAxis = value;
  invalidateContent();
}

void TextModifier::setRotation(float value) {
  if (_rotation == value) {
    return;
  }
  _rotation = value;
  invalidateContent();
}

void TextModifier::setAlpha(float value) {
  if (_alpha == value) {
    return;
  }
  _alpha = value;
  invalidateContent();
}

void TextModifier::setFillColor(std::optional<Color> value) {
  if (_fillColor == value) {
    return;
  }
  _fillColor = value;
  invalidateContent();
}

void TextModifier::setStrokeColor(std::optional<Color> value) {
  if (_strokeColor == value) {
    return;
  }
  _strokeColor = value;
  invalidateContent();
}

void TextModifier::setStrokeWidth(std::optional<float> value) {
  if (_strokeWidth == value) {
    return;
  }
  _strokeWidth = value;
  invalidateContent();
}

void TextModifier::setTrackingBefore(float value) {
  if (_trackingBefore == value) {
    return;
  }
  _trackingBefore = value;
  invalidateContent();
}

void TextModifier::setTrackingAfter(float value) {
  if (_trackingAfter == value) {
    return;
  }
  _trackingAfter = value;
  invalidateContent();
}

void TextModifier::setTrackingJustify(float value) {
  if (_trackingJustify == value) {
    return;
  }
  _trackingJustify = value;
  invalidateContent();
}

void TextModifier::apply(VectorContext* context) {
  auto glyphGeometries = context->getGlyphGeometries();
  if (glyphGeometries.empty()) {
    return;
  }

  size_t totalCount = 0;
  for (auto* geometry : glyphGeometries) {
    totalCount += geometry->glyphs.size();
  }
  if (totalCount == 0) {
    return;
  }

  // Tracking needs every glyph's selection factor up front: the line-start offset depends on
  // the whole line's factors, so pass 1 collects them (plus the glyph Y used to detect lines:
  // glyphs on the same text line share the baseline Y in horizontal layouts).
  bool hasTracking = _trackingBefore != 0.0f || _trackingAfter != 0.0f;
  std::vector<float> factors = {};
  std::vector<float> glyphYs = {};
  if (hasTracking) {
    factors.resize(totalCount);
    glyphYs.resize(totalCount);
    size_t index = 0;
    for (auto* geometry : glyphGeometries) {
      for (auto& glyph : geometry->glyphs) {
        factors[index] = TextSelector::CalculateCombinedFactor(_selectors, index, totalCount);
        glyphYs[index] = glyph.matrix.getTranslateY();
        index++;
      }
    }
  }
  // Pass 2 computes each line's justification-compensated start offset: the tracking widens a
  // line, and the justify factor keeps either its start (0), center (-0.5) or end (-1) fixed.
  std::vector<float> lineStartOffsets = {};
  if (hasTracking) {
    lineStartOffsets.resize(totalCount, 0.0f);
    size_t lineStart = 0;
    for (size_t i = 1; i <= totalCount; i++) {
      bool isLineEnd = i == totalCount || glyphYs[i] != glyphYs[lineStart];
      if (!isLineEnd) {
        continue;
      }
      float trackingLength = 0.0f;
      for (size_t j = lineStart; j < i; j++) {
        if (j > lineStart) {
          trackingLength += _trackingBefore * factors[j];
        }
        if (j < i - 1) {
          trackingLength += _trackingAfter * factors[j];
        }
      }
      float startOffset = -trackingLength * _trackingJustify;
      for (size_t j = lineStart; j < i; j++) {
        lineStartOffsets[j] = startOffset;
      }
      lineStart = i;
    }
  }

  size_t globalIndex = 0;
  float trackingOffset = 0.0f;
  float currentLineY = 0.0f;
  bool firstTrackedGlyph = true;
  for (auto* geometry : glyphGeometries) {
    for (auto& glyph : geometry->glyphs) {
      float factor = hasTracking ? factors[globalIndex]
                                 : TextSelector::CalculateCombinedFactor(_selectors, globalIndex,
                                                                          totalCount);
      if (hasTracking) {
        auto y = glyphYs[globalIndex];
        if (firstTrackedGlyph || y != currentLineY) {
          currentLineY = y;
          firstTrackedGlyph = false;
          trackingOffset = lineStartOffsets[globalIndex];
        } else {
          trackingOffset += _trackingBefore * factor;
        }
      }
      if (factor == 0.0f) {
        // A fully unselected glyph still shifts with the line's accumulated tracking, exactly
        // like the legacy renderer translates every glyph by the running offset.
        if (hasTracking && trackingOffset != 0.0f) {
          Matrix trackingMatrix = Matrix::I();
          trackingMatrix.postTranslate(trackingOffset, 0.0f);
          glyph.matrix.preConcat(trackingMatrix);
        }
        globalIndex++;
        continue;
      }

      float absFactor = std::abs(factor);

      // Pivot point for rotation/scale = glyph anchor + user anchor offset
      float pivotX = glyph.anchor.x + _anchor.x * factor;
      float pivotY = glyph.anchor.y + _anchor.y * factor;

      // Apply transform: pivot -> scale -> skew -> rotation -> pivot restore -> position
      // The glyph rotates around the pivot point without changing its final position
      Matrix transform = Matrix::I();
      transform.postTranslate(-pivotX, -pivotY);

      float scaleX = (_scale.x - 1.0f) * factor + 1.0f;
      float scaleY = (_scale.y - 1.0f) * factor + 1.0f;
      transform.postScale(scaleX, scaleY);

      if (_skew != 0.0f) {
        ApplySkew(&transform, DegreesToRadians(-_skew * factor), DegreesToRadians(_skewAxis));
      }

      transform.postRotate(_rotation * factor);
      transform.postTranslate(pivotX, pivotY);
      transform.postTranslate(trackingOffset + _position.x * factor, _position.y * factor);

      glyph.matrix.preConcat(transform);

      if (hasTracking) {
        trackingOffset += _trackingAfter * factor;
      }
      // Apply alpha
      float alphaFactor = (_alpha - 1.0f) * absFactor + 1.0f;
      glyph.style.alpha *= std::max(0.0f, alphaFactor);

      // Apply fill color override
      if (_fillColor.has_value()) {
        glyph.style.fillColor = BlendColor(glyph.style.fillColor, *_fillColor, absFactor);
      }

      // Apply stroke color override
      if (_strokeColor.has_value()) {
        glyph.style.strokeColor = BlendColor(glyph.style.strokeColor, *_strokeColor, absFactor);
      }

      // Apply stroke width override
      if (_strokeWidth.has_value()) {
        float newFactor =
            glyph.style.strokeWidthFactor + (1.0f - glyph.style.strokeWidthFactor) * absFactor;
        if (newFactor > 0.0f) {
          float newWidth = glyph.style.strokeWidth +
                           (*_strokeWidth - glyph.style.strokeWidth) * absFactor / newFactor;
          glyph.style.strokeWidth = newWidth;
          glyph.style.strokeWidthFactor = newFactor;
        }
      }

      globalIndex++;
    }
  }
}

}  // namespace tgfx
