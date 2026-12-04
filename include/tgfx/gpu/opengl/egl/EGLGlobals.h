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

#pragma once

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <vector>

namespace tgfx {
/**
 * EGLGlobals defines the global attributes for initializing EGL.
 */
class EGLGlobals {
 public:
  /**
   * Returns the current EGLGlobals instance.
   */
  static const EGLGlobals* Get();

  /**
   * Sets the EGLGlobals instance to user-defined value. The caller is responsible for managing the
   * lifetime of the EGLGlobals instance.
   */
  static void Set(const EGLGlobals* globals);

  EGLDisplay display = nullptr;
  EGLConfig windowConfig = nullptr;
  EGLConfig pbufferConfig = nullptr;
  std::vector<EGLint> windowSurfaceAttributes = {};
  std::vector<EGLint> pbufferSurfaceAttributes = {};
  /**
   * Indicates whether the EGL display supports the EGL_EXT_create_context_robustness extension,
   * which enables GPU reset detection and loss-of-context notification.
   */
  bool contextRobustnessSupported = false;
  /**
   * Indicates whether the EGL display supports the EGL_KHR_surfaceless_context extension, which
   * allows a context to be current without any surface.
   */
  bool surfacelessContextSupported = false;
};
}  // namespace tgfx
