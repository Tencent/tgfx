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
//  Unless required by applicable law or agreed to in writing, software distributed under
//  the license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. see the license for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "BuildCommand.h"
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace tgfx {

std::string UsageText() {
  return "Usage: shader_library_tool [options]\n"
         "  --locate <name>       Print the original file:line for a public operator\n"
         "  --check-file <path>   Check a snippet and affected operators relative to --shader-dir\n"
         "  --check               Validate sources strictly without writing a bundle or bindings\n"
         "  --strict              Require compiler validation, including GLSL-only builds\n"
         "  --shader-dir <path>   Directory containing shader sources\n"
         "  --library-bundle <path>\n"
         "                        Scan the function sources and write the single shader library\n"
         "                        bundle\n"
         "  --library-languages <list>\n"
         "                        Comma-separated sections the library bundle carries (glsl,\n"
         "                        msl, hlsl, wgsl, spirv); the MSL and HLSL sections translate\n"
         "                        every function to that language\n"
         "  --library-compression <none|zlib>\n"
         "                        Store the unchanged bundle raw or as one zlib stream\n"
         "  --verify-bundle <path>\n"
         "                        Validate one existing bundle and print its report\n"
         "  --expect-languages <list>\n"
         "                        The exact sections --verify-bundle must find\n"
         "  --report-json         Print the verification report as JSON\n";
}

void PrintUsage() {
  std::cerr << UsageText();
}

bool ParseArgs(int argc, char** argv, BuildOptions* options) {
  for (int i = 1; i < argc; i++) {
    if (std::strcmp(argv[i], "--library-bundle") == 0 && i + 1 < argc) {
      options->libraryBundlePath = argv[++i];
    } else if (std::strcmp(argv[i], "--library-languages") == 0 && i + 1 < argc) {
      options->libraryLanguages = argv[++i];
    } else if (std::strcmp(argv[i], "--library-compression") == 0 && i + 1 < argc) {
      options->libraryCompression = argv[++i];
    } else if (std::strcmp(argv[i], "--verify-bundle") == 0 && i + 1 < argc) {
      options->verifyBundlePath = argv[++i];
    } else if (std::strcmp(argv[i], "--expect-languages") == 0 && i + 1 < argc) {
      options->expectLanguages = argv[++i];
    } else if (std::strcmp(argv[i], "--locate") == 0 && i + 1 < argc && argv[i + 1][0]) {
      options->locate = argv[++i];
    } else if (std::strcmp(argv[i], "--check-file") == 0 && i + 1 < argc && argv[i + 1][0]) {
      options->checkFile = argv[++i];
    } else if (std::strcmp(argv[i], "--check") == 0) {
      options->check = true;
    } else if (std::strcmp(argv[i], "--strict") == 0) {
      options->strict = true;
    } else if (std::strcmp(argv[i], "--report-json") == 0) {
      options->reportJSON = true;
    } else if (std::strcmp(argv[i], "--shader-dir") == 0 && i + 1 < argc) {
      options->shaderDir = argv[++i];
    } else {
      std::cerr << "Unknown option: " << argv[i] << "\n";
      PrintUsage();
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
