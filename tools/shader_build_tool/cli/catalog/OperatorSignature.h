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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include <vector>
#include "cli/BuildCommand.h"
#include "cli/catalog/CatalogEntry.h"

namespace tgfx {

/// Reads an operator's declared signature into the manifest's parameter table, rejecting the
/// types and array shapes the runtime ABI cannot carry.
bool DeriveOperatorParams(const CatalogEntry& entry, std::string* returnType,
                          std::vector<OperatorParamInfo>* params, std::string* error);

/// Reads every //@op entry of the catalog into the signature list the operator manifest and the
/// SPIR-V section are generated from.
bool CollectOperatorSignatures(const std::string& shaderDir,
                               std::vector<OperatorSignature>* signatures, std::string* error);

}  // namespace tgfx
