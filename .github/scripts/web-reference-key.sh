#!/usr/bin/env bash
##############################################################################
#
#  Tencent is pleased to support the open source community by making tgfx available.
#
#  Copyright (C) 2026 Tencent. All rights reserved.
#
#  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
#  in compliance with the License. You may obtain a copy of the License at
#
#      https://opensource.org/licenses/BSD-3-Clause
#
#  unless required by applicable law or agreed to in writing, software distributed under the
#  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
#  either express or implied. See the license for the specific language governing permissions
#  and limitations under the license.
#
##############################################################################

# Read the rendering inputs from main. The browser runner comes from this checkout.
set -euo pipefail

main=$(git rev-parse --verify 'origin/main^{commit}')
inputs=$(git rev-parse \
    "$main:DEPS" "$main:vendor.json" "$main:web/package.json" \
    "$main:test/baseline/version.json" \
    HEAD:web/test/package.json HEAD:web/test/run_test.js \
    HEAD:web/test/reference_cache.js HEAD:web/test/reference_source.js \
    HEAD:web/test/update_web_baseline.sh)

echo "sha=$main"
echo "inputs=$(printf '%s\n' "$inputs" | git hash-object --stdin)"
