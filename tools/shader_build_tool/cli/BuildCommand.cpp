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
#include "compile/GlslTypeTable.h"

namespace tgfx {

SLType SLTypeFromName(const std::string& glslType) {
  const auto* info = FindGlslType(glslType);
  return info != nullptr ? info->type : SLType::Void;
}

std::string UsageText() {
  return "Usage: shader_build_tool [options]\n"
         "  --shader-dir <path>   Directory containing shader sources\n"
         "  --library-bundle <path>\n"
         "                        Scan the function sources and write the single shader library\n"
         "                        bundle\n"
         "  --library-languages <list>\n"
         "                        Comma-separated sections the library bundle carries (glsl,\n"
         "                        msl, hlsl, wgsl, spirv); the MSL and HLSL sections translate\n"
         "                        every function to that language\n"
         "  --describe <name>     Print one operator's card (source .inc, signature, stage,\n"
         "                        uniforms) and exit; no bundle is written\n";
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
    } else if (std::strcmp(argv[i], "--shader-dir") == 0 && i + 1 < argc) {
      options->shaderDir = argv[++i];
    } else if (std::strcmp(argv[i], "--describe") == 0 && i + 1 < argc) {
      options->describeOperator = argv[++i];
    } else {
      std::cerr << "Unknown option: " << argv[i] << "\n";
      PrintUsage();
      return false;
    }
  }
  return true;
}

bool DescribeOperator(const std::string& shaderDir, const std::string& opName, std::string* error) {
  std::vector<OperatorSignature> signatures = {};
  if (!CollectOperatorSignatures(shaderDir, &signatures, error)) {
    return false;
  }
  for (const auto& signature : signatures) {
    if (signature.opName != opName) {
      continue;
    }
    std::string sources = {};
    for (const auto& include : signature.includes) {
      if (!sources.empty()) {
        sources += ", ";
      }
      sources += include;
    }
    std::cout << signature.opName << "\n";
    std::cout << "  Source: " << sources << "\n";
    std::cout << "  " << signature.returnType << " " << signature.functionName << "(";
    bool firstParam = true;
    for (const auto& param : signature.params) {
      if (!firstParam) {
        std::cout << ", ";
      }
      firstParam = false;
      std::cout << param.type << " " << param.name;
      if (param.arrayCount > 0) {
        std::cout << "[" << param.arrayCount << "]";
      }
    }
    std::cout << ")\n";
    std::cout << "  Stage: " << signature.stage << "\n";
    return true;
  }
  std::string names = {};
  for (const auto& signature : signatures) {
    if (!names.empty()) {
      names += ", ";
    }
    names += signature.opName;
  }
  *error = "no operator named '" + opName + "' under " + shaderDir +
           (names.empty() ? "'" : "'; known operators: " + names);
  return false;
}

}  // namespace tgfx
