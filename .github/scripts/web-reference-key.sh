#!/usr/bin/env bash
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
