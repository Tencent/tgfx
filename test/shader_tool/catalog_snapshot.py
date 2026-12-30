################################################/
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
#  license is distributed on an "as is" basis, without warranties or conditions of any kind,
#  either express or implied. see the license for the specific language governing permissions
#  and limitations under the license.
#
################################################/
"""Capture reproducible operator artifacts and generation timings with a Tint-enabled host tool.

Run from the repository root. Output is JSON on stdout. Each generation uses a fresh directory.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import time


def digest(data):
    return hashlib.sha256(data).hexdigest()


def catalog(bundle):
    # The uncompressed v3 GLSL section exposes direct dependencies without parsing shader text.
    data = bundle[24:]
    if data[:8] != b"TGFXSLIB" or struct.unpack_from("<II", data, 8) != (3, 32):
        raise ValueError("expected a raw v3 bundle")
    for index in range(struct.unpack_from("<I", data, 16)[0]):
        language, count, table, pool, size, _ = struct.unpack_from("<6I", data, 32 + 24 * index)
        if language != 1:
            continue
        strings = data[pool:pool + size]

        def read(offset):
            return strings[offset:strings.index(b"\0", offset)].decode()

        graph = {}
        for i in range(count):
            name, _, _, deps = struct.unpack_from("<4I", data, table + 16 * i)
            graph[read(name)] = read(deps).split(",") if read(deps) else []
        return graph
    raise ValueError("missing GLSL section")


def capture(tool, source, repeats):
    languages = "glsl,msl,hlsl,wgsl,spirv"
    report = {"sources": {p.relative_to(source).as_posix(): digest(p.read_bytes())
                          for p in sorted(source.rglob("*.glsl"))}, "generation_ms": []}
    for run in range(repeats):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            bundle = root / "shader_library.bundle"
            start = time.perf_counter()
            subprocess.run([tool, "--shader-dir", source, "--library-bundle", bundle,
                            "--library-languages", languages, "--library-compression", "none"],
                           check=True)
            report["generation_ms"].append(round((time.perf_counter() - start) * 1000, 3))
            result = subprocess.check_output([tool, "--verify-bundle", bundle,
                                              "--expect-languages", languages, "--report-json"])
            files = {p.name: digest(p.read_bytes()) for p in root.iterdir() if p.is_file()}
            if run and files != report["outputs"]:
                raise ValueError("non-deterministic generated files")
            report["outputs"] = files
            report["sections"] = json.loads(result)["sections"]
            report["dependencies"] = catalog(bundle.read_bytes())
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tool", type=Path)
    parser.add_argument("--source", type=Path, default=Path("src/gpu/shaders/glsl"))
    parser.add_argument("--repeats", type=int, default=2)
    args = parser.parse_args()
    if args.repeats < 2:
        parser.error("at least two generations are required")
    print(json.dumps(capture(args.tool.resolve(), args.source, args.repeats), indent=2, sort_keys=True))
