#!/bin/bash

# Internal main reference generator. Use ./update_baseline.sh USE_WEBGL or USE_WEBGPU.
# This does not accept changes from the current branch or modify the tracked baseline version.
set -eo pipefail

if [ -z "${TGFX_WEB_BASELINE_INVOKED:-}" ]; then
    echo "Error: Use ./update_baseline.sh USE_WEBGL or USE_WEBGPU from the project root."
    exit 1
fi

BACKEND=${1:-webgl}
if [ "$BACKEND" != "webgl" ] && [ "$BACKEND" != "webgpu" ]; then
    echo "Error: Invalid backend '$BACKEND'."
    exit 1
fi
SKIP_IMAGES=OFF
if [ "${2:-}" = "--skip-images" ]; then
    SKIP_IMAGES=ON
elif [ -n "${2:-}" ]; then
    echo "Error: Unknown option '$2'."
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
cd "$PROJECT_ROOT"
# The reference run drives the browser runner, so its dependencies are required in every mode;
# the isolated install below only covers the pinned C++ and JS build dependencies.
if [ ! -d "$SCRIPT_DIR/node_modules/puppeteer" ] || [ ! -d "$SCRIPT_DIR/node_modules/adm-zip" ] || [ ! -f "$SCRIPT_DIR/node_modules/http-server/bin/http-server" ]; then
    echo "Error: Web test dependencies are missing. Run (cd web/test && npm install) first."
    exit 1
fi
REFERENCE_COMMIT=$(git rev-parse --verify 'origin/main^{commit}')
if [ -n "${TGFX_REFERENCE_COMMIT:-}" ] && [ "$TGFX_REFERENCE_COMMIT" != "$REFERENCE_COMMIT" ]; then
    echo "Error: origin/main changed after the reference cache lookup."
    exit 1
fi
if node "$SCRIPT_DIR/reference_cache.js" --check "$BACKEND" "$REFERENCE_COMMIT"; then
    echo "Complete $BACKEND reference cache matches the pinned main version."
    exit 0
fi

# Reuse the worktree dependencies only when their declarations match the pinned source: DEPS pulls
# the third-party repositories, vendor.json lists which vendored libraries are built from them into
# third_party/out, and web/package.json holds the JS build dependencies. Lockfiles are not tracked
# by git, so the installed versions cannot be compared here. A pull request may legitimately change
# the dependencies and the baselines together, so a mismatch selects an isolated install of the
# pinned dependencies instead of rejecting the run.
REUSE_DEPS=ON
if ! git diff --quiet "$REFERENCE_COMMIT" -- DEPS vendor.json web/package.json; then
    REUSE_DEPS=OFF
fi
if [ "$REUSE_DEPS" = "ON" ] && { [ ! -d "$PROJECT_ROOT/third_party/vendor_tools" ] || [ ! -f "$PROJECT_ROOT/web/node_modules/rollup/dist/bin/rollup" ]; }; then
    echo "Error: Installed C++ dependencies and Web build dependencies are required."
    exit 1
fi
if [ -z "${EMSDK:-}" ]; then
    source "$SCRIPT_DIR/../setup_emsdk.sh"
fi

# Archive a fixed commit instead of changing or stashing the user's worktree.
mkdir -p "$SCRIPT_DIR/build-reference-$BACKEND"
# Keep only the newest sessions so repeated local runs do not accumulate full build trees.
(ls -1dt "$SCRIPT_DIR/build-reference-$BACKEND"/run.* 2>/dev/null || true) | tail -n +4 |
    while read -r old; do rm -rf "$old"; done
SESSION=$(mktemp -d "$SCRIPT_DIR/build-reference-$BACKEND/run.XXXXXX")
SOURCE_DIR="$SESSION/source"
BUILD_DIR="$SESSION/build"
RUNTIME_DIR="$SESSION/runtime"
mkdir -p "$SOURCE_DIR" "$RUNTIME_DIR"
# Every run builds the pinned main source from a fresh session directory, so the absolute paths
# in the compiler command line differ each time and ccache would miss unconditionally. base_dir
# makes ccache rewrite those paths relative to the working directory, and because source/ and
# build/ stay siblings the relative form is identical across runs, letting unchanged translation
# units hit. Disabling the working-directory hash is safe here because the command line only uses
# absolute paths, so the directory cannot change how a path resolves.
export CCACHE_BASEDIR="$SESSION"
export CCACHE_NOHASHDIR=true
echo "Generating $BACKEND reference from origin/main ${REFERENCE_COMMIT:0:9} in $SESSION"
git archive "$REFERENCE_COMMIT" | tar -x -C "$SOURCE_DIR"
node "$SCRIPT_DIR/reference_source.js" "$SOURCE_DIR"
# The reference must also be driven by the pinned main's own web/test, otherwise a change to this
# tree's CMake entry, page or adapter could move the reference it is compared against. The driver is
# staged inside the session because the build rejects a driver tree that doubles as the reference
# source.
TOOLING_DIR="$SESSION/tooling"
mkdir -p "$TOOLING_DIR/web"
cp -R "$SOURCE_DIR/web/test" "$TOOLING_DIR/web/test"
cp -R "$SOURCE_DIR/web/cmake" "$TOOLING_DIR/web/cmake"
REFERENCE_TEST_DIR="$TOOLING_DIR/web/test"
if ! grep -q "reference-cache.zip" "$REFERENCE_TEST_DIR/index.html"; then
    echo "Error: the pinned main does not ship the web reference contract. Update origin/main and retry."
    exit 1
fi
if [ "$REUSE_DEPS" = "ON" ]; then
    ln -s "$PROJECT_ROOT/third_party" "$SOURCE_DIR/third_party"
    ln -s "$PROJECT_ROOT/web/node_modules" "$SOURCE_DIR/web/node_modules"
else
    # The reference must be built from the pinned dependency declarations rather than the
    # worktree's, so install them inside the isolated source tree.
    if ! command -v depsync > /dev/null; then
        echo "Error: depsync is required to install the pinned dependencies. Run npm install depsync -g first."
        exit 1
    fi
    echo "Dependency declarations differ from origin/main; installing the pinned set in $SOURCE_DIR"
    (cd "$SOURCE_DIR" && depsync)
    (cd "$SOURCE_DIR/web" && npm install)
fi
(
    cd "$SOURCE_DIR/web"
    node node_modules/rollup/dist/bin/rollup -c script/rollup.tgfx.js
)

USE_WEBGPU=OFF
if [ "$BACKEND" = "webgpu" ]; then
    USE_WEBGPU=ON
fi
emcmake cmake -S "$REFERENCE_TEST_DIR" -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DTGFX_SOURCE_DIR="$SOURCE_DIR" \
    -DTGFX_REFERENCE_COMMIT="$REFERENCE_COMMIT" \
    -DTGFX_UPDATE_BASELINE=ON \
    -DTGFX_USE_WEBGPU="$USE_WEBGPU" \
    -DTGFX_SKIP_GENERATE_BASELINE_IMAGES="$SKIP_IMAGES"
cmake --build "$BUILD_DIR" --parallel 8
cp "$BUILD_DIR/tgfx-test.js" "$BUILD_DIR/tgfx-test.wasm" "$BUILD_DIR/tgfx-test.data" "$RUNTIME_DIR/"
cp "$REFERENCE_TEST_DIR/index.html" "$RUNTIME_DIR/"
cp "$SOURCE_DIR/web/lib/tgfx.esm.js" "$RUNTIME_DIR/"

node "$SCRIPT_DIR/run_test.js" --backend="$BACKEND" --mode=reference \
    --reference-commit="$REFERENCE_COMMIT" --web-root="$RUNTIME_DIR"
node "$SCRIPT_DIR/reference_cache.js" --check "$BACKEND" "$REFERENCE_COMMIT"
echo "Reference cache prepared at test/baseline/.cache/$BACKEND/"
echo "Generation artifacts retained at $SESSION"
