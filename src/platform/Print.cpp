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

#include "platform/PrintMessage.h"
#ifdef __EMSCRIPTEN_PTHREADS__
#include <emscripten/console.h>
#include <emscripten/threading.h>
#endif
#include <cstdarg>
#include <cstdio>
#include "tgfx/platform/Print.h"

namespace tgfx {
void PrintMessage(LogLevel level, const char* source, const char* message) {
#ifdef __EMSCRIPTEN_PTHREADS__
  if (!emscripten_is_main_runtime_thread()) {
    // Worker stdio is synchronously proxied. The console consumes the message on this worker.
    if (level == LogLevel::Warning) {
      emscripten_console_warn(message);
    } else {
      emscripten_console_error(message);
    }
    return;
  }
#endif
  PrintError("%s %s: %s", source, level == LogLevel::Warning ? "warning" : "error", message);
}

#if !defined(__ANDROID__) && !defined(ANDROID) && !defined(__OHOS__)
void PrintLog(const char format[], ...) {
  va_list args;
  va_start(args, format);
  vfprintf(stdout, format, args);
  va_end(args);
  fprintf(stdout, "\n");
}

void PrintError(const char format[], ...) {
  va_list args;
  va_start(args, format);
  vfprintf(stderr, format, args);
  va_end(args);
  fprintf(stderr, "\n");
}
#endif
}  // namespace tgfx
