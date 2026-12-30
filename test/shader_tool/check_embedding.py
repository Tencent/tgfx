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
"""Compare backend artifacts with the clean host tool matrix, including the embedded bytes."""
from pathlib import Path
import re
import sys


def check(matrix, build):
    config = dict(line.split("=", 1) for line in
                  (build / "shader-library-config.txt").read_text().splitlines())
    reference = matrix / config["COMPRESSION"] / config["LANGUAGES"].replace(",", "-") / "first"
    generated = build / "generated/shaders"
    for artifact in reference.iterdir():
        output = generated / artifact.name
        if output.read_bytes() != artifact.read_bytes():
            raise SystemExit(f"{output} differs from {artifact}")

    bundle = (reference / "shader_library.bundle").read_bytes()
    source = (generated / "ShaderLibraryBundleData.cpp").read_text()
    embedded = bytes.fromhex("".join(re.findall(r"0x([0-9a-fA-F]{2})", source)))
    if embedded != bundle or f"*size = {len(bundle)};" not in source:
        raise SystemExit(f"{generated} embeds a different bundle or size")


if __name__ == "__main__":
    for directory in sys.argv[2:]:
        check(Path(sys.argv[1]), Path(directory))
