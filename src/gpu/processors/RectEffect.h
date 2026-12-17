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

#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"
#include "tgfx/core/Matrix.h"

namespace tgfx {

/**
 * Coverage FragmentProcessor for an affine-mapped rectangle clip, in either AA or NonAA mode.
 * Perspective and degenerate matrices are not supported.
 */
class RectEffect : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;
  /**
   * Creates a coverage FragmentProcessor for the rectangle clip.
   * @param rect The rectangle in local space.
   * @param matrix Maps rect to device space. Defaults to identity.
   * @param antiAlias If true, the shader produces a soft edge that ramps over one pixel centered on
   *        the boundary; otherwise a hard edge.
   * @return The new effect, or nullptr when the matrix has perspective or its scale components are
   *         zero.
   */
  static PlacementPtr<RectEffect> Make(BlockAllocator* allocator, const Rect& rect,
                                       const Matrix& matrix = Matrix::I(), bool antiAlias = true);

  std::string name() const override {
    return "RectEffect";
  }

  /** The clip rect in local space, which equals device space when no transform applies. */
  const Rect& getRect() const {
    return rect;
  }

  bool isAntiAlias() const {
    return antiAlias;
  }

  bool isDeviceSpaceRect() const {
    return !_needTransform;
  }

  /** Maps device coordinates into the rect's local space; identity for the device-space form. */
  const Matrix& getDeviceToLocal() const {
    return _deviceToLocal;
  }

 protected:
  RectEffect(const Rect& rect, const Matrix& deviceToLocal, bool antiAlias)
      : FragmentProcessor(ClassID()), rect(rect), antiAlias(antiAlias),
        _deviceToLocal(deviceToLocal), _needTransform(!deviceToLocal.isIdentity()) {
  }

  bool needTransform() const {
    return _needTransform;
  }

  const Matrix& deviceToLocal() const {
    return _deviceToLocal;
  }

  // Rect in the space that deviceToLocal maps device coordinates into.
  Rect rect = {};
  bool antiAlias = true;

 private:
  // The inverse of the axisScales-stripped device-to-local matrix, or identity when there is no
  // transform.
  Matrix _deviceToLocal = Matrix::I();
  // Whether a transform is needed, derived from whether _deviceToLocal is identity.
  bool _needTransform = false;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, rect),
                      (Float1, antiAlias),
                      (Float3x3, deviceToLocal))
  // clang-format on
};

}  // namespace tgfx
