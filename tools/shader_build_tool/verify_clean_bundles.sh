#!/bin/bash
# Generates every supported bundle shape twice from one freshly built shader tool, proves the bytes
# are deterministic, and validates each container independently of the runtime loader.
set -euo pipefail

if [[ $# -ne 3 ]]; then
  echo "usage: $0 <shader-build-tool> <shader-dir> <output-dir>" >&2
  exit 2
fi

TOOL="$1"
SHADER_DIR="$2"
OUTPUT_DIR="$3"
REPORT="${BUNDLE_REPORT:-$(cd "$(dirname "$0")" && pwd)/report_bundle.py}"

rm -rf "${OUTPUT_DIR}"
mkdir -p "${OUTPUT_DIR}"

SPECS=(
  "glsl"
  "msl"
  "hlsl"
  "wgsl"
  "spirv"
  "glsl,msl"
  "glsl,hlsl"
  "glsl,wgsl"
  "glsl,spirv"
  "glsl,msl,hlsl,wgsl,spirv"
)

for COMPRESSION in none zlib; do
  for LANGUAGES in "${SPECS[@]}"; do
    NAME="${LANGUAGES//,/-}"
    for RUN in first second; do
      RUN_DIR="${OUTPUT_DIR}/${COMPRESSION}/${NAME}/${RUN}"
      mkdir -p "${RUN_DIR}"
      "${TOOL}" \
        --shader-dir "${SHADER_DIR}" \
        --library-bundle "${RUN_DIR}/shader_library.bundle" \
        --library-languages "${LANGUAGES}" \
        --library-compression "${COMPRESSION}"
    done
    for OUTPUT in \
      shader_library.bundle \
      GeneratedOperatorIDs.h \
      GeneratedOperatorManifest.h \
      GeneratedOperatorManifest.cpp \
      GeneratedOps.gen.h; do
      cmp "${OUTPUT_DIR}/${COMPRESSION}/${NAME}/first/${OUTPUT}" \
        "${OUTPUT_DIR}/${COMPRESSION}/${NAME}/second/${OUTPUT}"
    done
    python3 "${REPORT}" "${OUTPUT_DIR}/${COMPRESSION}/${NAME}/first/shader_library.bundle" \
      --expect "${LANGUAGES}"
  done
done
