/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "CoordTransform.h"
#include "gpu/SamplerState.h"
#include "gpu/UniformData.h"
#include "tgfx/gpu/Texture.h"

namespace tgfx {
static Matrix GetTextureMatrix(Matrix combined, const TextureProxy* textureProxy) {
  if (textureProxy == nullptr || textureProxy->getTextureView() == nullptr) {
    return combined;
  }
  auto textureView = textureProxy->getTextureView();
  // normalize
  auto scale = textureView->getTextureCoord(1, 1);
  combined.postScale(scale.x, scale.y);
  if (textureView->origin() == ImageOrigin::BottomLeft) {
    combined.postScale(1, -1);
    auto translate = textureView->getTextureCoord(0, static_cast<float>(textureView->height()));
    combined.postTranslate(translate.x, translate.y);
  }
  return combined;
}

Matrix CoordTransform::getTotalMatrix() const {
  return GetTextureMatrix(matrix, textureProxy);
}

Matrix CoordTransform::getPixelToTextureMatrix() const {
  return GetTextureMatrix(Matrix::I(), textureProxy);
}

TextureCoordTransform::TextureCoordTransform(Matrix matrix, const TextureProxy* proxy,
                                             SrcRectConstraint constraint, bool nearest,
                                             const Point& alphaStart,
                                             const std::optional<Rect>& sampleArea)
    : CoordTransform(matrix, proxy, constraint, nearest), alphaStart(alphaStart),
      sampleArea(sampleArea) {
}

Rect TextureCoordTransform::InsetSubsetRect(Rect rect, float inset) {
  auto insetRect = rect.makeInset(inset, inset);
  if (insetRect.left > insetRect.right) {
    auto centerX = (rect.left + rect.right) * 0.5f;
    insetRect.left = centerX;
    insetRect.right = centerX;
  }
  if (insetRect.top > insetRect.bottom) {
    auto centerY = (rect.top + rect.bottom) * 0.5f;
    insetRect.top = centerY;
    insetRect.bottom = centerY;
  }
  return insetRect;
}

bool TextureCoordTransform::needsSubset() const {
  auto textureView = textureProxy->getTextureView().get();
  if (textureView == nullptr) {
    return false;
  }
  auto bounds = Rect::MakeWH(textureProxy->width(), textureProxy->height());
  if (sampleArea.has_value() && !sampleArea->contains(bounds)) {
    return true;
  }
  if (textureProxy->width() != textureView->width() ||
      textureProxy->height() != textureView->height()) {
    return true;
  }
  auto type = textureView->getTexture()->type();
  if (type == TextureType::External) {
    // The descriptor size of external (OES) textures may not match the actual size of the
    // underlying buffer, which can hold unstable padding outside the content bounds (for example,
    // SurfaceTexture buffers aligned by hardware decoders). Always clamp the sampling to the
    // content bounds to prevent bilinear filtering from reaching the padding area.
    return true;
  }
  return false;
}

void TextureCoordTransform::setUniformData(UniformData* fragmentUniformData,
                                           const SamplerState& samplerState) const {
  auto textureView = textureProxy->getTextureView().get();
  if (textureView == nullptr) {
    return;
  }
  if (hasAlphaStart()) {
    auto alphaStartValue = textureView->getTextureCoord(alphaStart.x, alphaStart.y);
    fragmentUniformData->setData("AlphaStart", alphaStartValue);
  }
  if (!needsSubset()) {
    return;
  }
  auto subsetRect =
      sampleArea.value_or(Rect::MakeWH(textureProxy->width(), textureProxy->height()));
  if (samplerState.magFilterMode == samplerState.minFilterMode &&
      samplerState.magFilterMode == FilterMode::Nearest) {
    subsetRect.roundOut();
  }
  auto type = textureView->getTexture()->type();
  // https://cs.android.com/android/platform/superproject/+/master:frameworks/native/libs/nativedisplay/surfacetexture/SurfaceTexture.cpp;l=275;drc=master;bpv=0;bpt=1
  // https://stackoverflow.com/questions/6023400/opengl-es-texture-coordinates-slightly-off
  // Normally this would just need to take 1/2 a texel off each end, but because the chroma
  // channels of YUV420 images are subsampled we may need to shrink the crop region by a whole
  // texel on each side.
  auto inset = type == TextureType::External ? 1.0f : 0.5f;
  subsetRect = InsetSubsetRect(subsetRect, inset);
  float rect[4] = {subsetRect.left, subsetRect.top, subsetRect.right, subsetRect.bottom};
  if (textureView->origin() == ImageOrigin::BottomLeft) {
    auto h = static_cast<float>(textureView->height());
    rect[1] = h - rect[1];
    rect[3] = h - rect[3];
    std::swap(rect[1], rect[3]);
  }
  if (type != TextureType::Rectangle) {
    auto lt = textureView->getTextureCoord(rect[0], rect[1]);
    auto rb = textureView->getTextureCoord(rect[2], rect[3]);
    rect[0] = lt.x;
    rect[1] = lt.y;
    rect[2] = rb.x;
    rect[3] = rb.y;
  }
  fragmentUniformData->setData("Subset", rect);
}
}  // namespace tgfx
