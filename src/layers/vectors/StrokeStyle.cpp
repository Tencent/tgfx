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

#include "tgfx/layers/vectors/StrokeStyle.h"
#include <cmath>
#include "Painter.h"
#include "VectorContext.h"
#include "core/utils/Log.h"
#include "layers/DashEffect.h"
#include "tgfx/layers/LayerRecorder.h"

namespace tgfx {

static float BlendStrokeWidth(float base, const GlyphStyle& style) {
  if (style.strokeWidthFactor <= 0.0f) {
    return base;
  }
  if (style.strokeWidthFactor >= 1.0f) {
    return style.strokeWidth;
  }
  return base + (style.strokeWidth - base) * style.strokeWidthFactor;
}

class StrokePainter : public Painter {
 public:
  Stroke stroke = {};
  std::shared_ptr<PathEffect> pathEffect = nullptr;
  StrokeAlign strokeAlign = StrokeAlign::Center;

  std::unique_ptr<Painter> clone() const override {
    return std::make_unique<StrokePainter>(*this);
  }

 protected:
  std::shared_ptr<Shape> prepareShape(std::shared_ptr<Shape> innerShape, size_t /*index*/,
                                      LayerPaint* paint) override {
    // Derive the fit shader from the pre-stroke geometry bounds. SVG and Figma both compute
    // gradient fit boxes from the fill geometry only and ignore stroke width, so dash, stroke
    // alignment and stroke width never affect the fit region. Reading getPath() here also
    // primes Shape::getPath()'s atomic cache for the recorder's later use.
    paint->shader = wrapShaderWithFit(innerShape->getPath().getBounds());
    paint->style = PaintStyle::Stroke;
    paint->stroke = stroke;
    paint->strokeAlign = strokeAlign;
    paint->pathEffect = pathEffect;
    return innerShape;
  }

  GlyphRunEmit prepareGlyphRun(const StyledGlyphRun& run, size_t /*index*/) override {
    GlyphRunEmit emit = {};
    if (run.textBlob == nullptr) {
      return emit;
    }
    Stroke runStroke = stroke;
    runStroke.width = BlendStrokeWidth(stroke.width, run.style);

    // Tight glyph bounds keep color glyphs intact (no text-to-shape conversion for measurement).
    auto baseShader = wrapShaderWithFit(run.textBlob->getTightBounds());

    // Emit path: non-center alignment or an active path effect require converting the text blob
    // into a shape so that ShapeContent can drive the clip/expand pipeline. When neither applies
    // keep the blob intact to preserve color glyphs (e.g. emoji) that cannot be reduced to a
    // path.
    bool nonCenterAlign = strokeAlign != StrokeAlign::Center;
    if (pathEffect != nullptr || nonCenterAlign) {
      emit.shape = Shape::MakeFrom(run.textBlob);
      if (emit.shape == nullptr) {
        return emit;
      }
    } else {
      emit.textBlob = run.textBlob;
    }

    float blendFactor = run.style.strokeColor.alpha;
    float runAlpha = alpha * run.style.alpha;
    if (blendFactor < 1.0f) {
      auto p = makeBasePaint();
      p.color.alpha = runAlpha;
      p.shader = baseShader;
      p.style = PaintStyle::Stroke;
      p.stroke = runStroke;
      p.strokeAlign = strokeAlign;
      p.pathEffect = pathEffect;
      emit.paints.push_back(std::move(p));
    }
    if (blendFactor > 0.0f) {
      const auto& strokeColor = run.style.strokeColor;
      auto overlayColor = Color{strokeColor.red, strokeColor.green, strokeColor.blue, blendFactor};
      auto p = makeBasePaint();
      p.blendMode = BlendMode::SrcOver;
      p.shader = Shader::MakeColorShader(overlayColor);
      p.color.alpha = runAlpha;
      p.style = PaintStyle::Stroke;
      p.stroke = runStroke;
      p.strokeAlign = strokeAlign;
      p.pathEffect = pathEffect;
      emit.paints.push_back(std::move(p));
    }
    return emit;
  }

 private:
  PainterStyle onGetStyle() const override {
    return {PaintStyle::Stroke, stroke.width, strokeAlign};
  }
};

std::unique_ptr<Painter> MakeStrokePainter(std::shared_ptr<Shader> shader,
                                           std::shared_ptr<ColorSource> colorSource,
                                           const Stroke& stroke, StrokeAlign strokeAlign,
                                           std::shared_ptr<PathEffect> pathEffect,
                                           BlendMode blendMode, float alpha,
                                           LayerPlacement placement) {
  auto painter = std::make_unique<StrokePainter>();
  painter->shader = std::move(shader);
  painter->colorSource = std::move(colorSource);
  painter->stroke = stroke;
  painter->strokeAlign = strokeAlign;
  painter->pathEffect = std::move(pathEffect);
  painter->blendMode = blendMode;
  painter->alpha = alpha;
  painter->placement = placement;
  return painter;
}

std::shared_ptr<StrokeStyle> StrokeStyle::Make(std::shared_ptr<ColorSource> colorSource) {
  if (colorSource == nullptr) {
    return nullptr;
  }
  return std::shared_ptr<StrokeStyle>(new StrokeStyle(std::move(colorSource)));
}

void StrokeStyle::setAlpha(float value) {
  if (_alpha == value) {
    return;
  }
  _alpha = value;
  invalidateContent();
}

void StrokeStyle::setBlendMode(BlendMode value) {
  if (_blendMode == value) {
    return;
  }
  _blendMode = value;
  invalidateContent();
}

void StrokeStyle::setStrokeWidth(float value) {
  if (_stroke.width == value) {
    return;
  }
  _stroke.width = value;
  if (_stroke.cap == LineCap::Square || !std::isfinite(value)) {
    _cachedDashEffect = nullptr;
  }
  invalidateContent();
}

void StrokeStyle::setLineCap(LineCap value) {
  if (_stroke.cap == value) {
    return;
  }
  if (_stroke.cap == LineCap::Square || value == LineCap::Square) {
    _cachedDashEffect = nullptr;
  }
  _stroke.cap = value;
  invalidateContent();
}

void StrokeStyle::setLineJoin(LineJoin value) {
  if (_stroke.join == value) {
    return;
  }
  _stroke.join = value;
  invalidateContent();
}

void StrokeStyle::setMiterLimit(float value) {
  if (_stroke.miterLimit == value) {
    return;
  }
  _stroke.miterLimit = value;
  invalidateContent();
}

void StrokeStyle::setDashes(std::vector<float> value) {
  if (_dashes == value) {
    return;
  }
  _dashes = std::move(value);
  _cachedDashEffect = nullptr;
  invalidateContent();
}

void StrokeStyle::setDashOffset(float value) {
  if (_dashOffset == value) {
    return;
  }
  _dashOffset = value;
  _cachedDashEffect = nullptr;
  invalidateContent();
}

void StrokeStyle::setDashAdaptive(bool value) {
  if (_dashAdaptive == value) {
    return;
  }
  _dashAdaptive = value;
  _cachedDashEffect = nullptr;
  invalidateContent();
}

void StrokeStyle::setStrokeAlign(StrokeAlign value) {
  if (_strokeAlign == value) {
    return;
  }
  _strokeAlign = value;
  invalidateContent();
}

void StrokeStyle::setPlacement(LayerPlacement value) {
  if (_placement == value) {
    return;
  }
  _placement = value;
  invalidateContent();
}

void StrokeStyle::attachToLayer(Layer* layer) {
  VectorElement::attachToLayer(layer);
  if (_colorSource) {
    _colorSource->attachToLayer(layer);
  }
}

void StrokeStyle::detachFromLayer(Layer* layer) {
  VectorElement::detachFromLayer(layer);
  if (_colorSource) {
    _colorSource->detachFromLayer(layer);
  }
}

void StrokeStyle::apply(VectorContext* context) {
  DEBUG_ASSERT(context != nullptr);
  if (_colorSource == nullptr || _stroke.width <= 0.0f || !context->hasLiveGeometry()) {
    return;
  }
  auto shader = _colorSource->getShader();
  if (shader == nullptr) {
    return;
  }

  if (_cachedDashEffect == nullptr && !_dashes.empty()) {
    _cachedDashEffect = CreateDashPathEffect(_dashes, _dashOffset, _dashAdaptive, _stroke);
  }
  auto painter = MakeStrokePainter(std::move(shader), _colorSource, _stroke, _strokeAlign,
                                   _cachedDashEffect, _blendMode, _alpha, _placement);
  painter->captureGeometries(context);
  context->painters.push_back(std::move(painter));
}

}  // namespace tgfx
