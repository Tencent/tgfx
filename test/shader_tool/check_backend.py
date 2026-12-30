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
"""Check a dump-disabled runtime independently of its host tools and test executables."""
import argparse
import json
from pathlib import Path
import re
import subprocess


# This is an independent expectation, not derived from the CMake selection being tested.
BACKENDS = {
    "opengl": ({"opengl", "glsl"}, {"GLGPU", "GLSLProgram", "GLSLPrinter"}),
    "metal": ({"metal"}, {"MetalGPU", "MetalProgram", "MSLPrinter"}),
    "webgpu": ({"webgpu"}, {"WebGPUGPU", "WebGPUProgram", "WGSLDialect", "WGSLPrinter"}),
    "d3d12": ({"d3d12", "hlsl"}, {"D3D12GPU", "HLSLProgram", "HLSLPrinter"}),
    "vulkan": ({"vulkan", "spirv"}, {"VulkanGPU", "VulkanProgram", "OperatorBundle",
                                    "SPIRVLinker", "SPIRVProgramBuilder", "SPIRVShaderBuilder", "volk"}),
}
TEXT = {"TextProgramBuilder", "ProgramAssembler", "ProgramBodyPrinter", "StageNames", "StageText"}
DIAGNOSTICS = {"ShaderDump", "ProgramIRDump"}


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def check(backend, build, archive):
    directories, required = BACKENDS[backend]
    forbidden_dirs = set().union(*(dirs for dirs, _ in BACKENDS.values())) - directories
    forbidden = set().union(*(names for _, names in BACKENDS.values())) - required
    forbidden |= DIAGNOSTICS
    if backend == "vulkan":
        forbidden |= TEXT
    else:
        required = required | TEXT

    commands = json.loads((build / "compile_commands.json").read_text())
    runtime = []
    tests = []
    for entry in commands:
        output = (entry.get("output") or entry["command"]).replace("\\", "/")
        source = Path(entry["file"])
        if "CMakeFiles/tgfx.dir/" in output:
            runtime.append(source.stem)
            match = re.search(r"/src/gpu/([^/]+)/", source.as_posix())
            require(not match or match[1] not in forbidden_dirs, f"{backend} compiles {source}")
        elif re.search(r"CMakeFiles/(TGFXFullTest_\w+|tgfx-test)\.dir/", output):
            tests.append(source.stem)

    def check_units(names, origin):
        extra = forbidden.intersection(names)
        require(not extra, f"{origin} includes {sorted(extra)}")
        for unit in sorted(required | {"ProgramBuilder", "ShaderLibraryBundleData"}):
            require(names.count(unit) == 1, f"{origin} expected one {unit}, got {names.count(unit)}")

    check_units(runtime, build)
    if tests:
        for unit in {"GLSLPrinter", "WGSLDialect", "ProgramIRDump"} | (TEXT - {"TextProgramBuilder"}):
            require(runtime.count(unit) + tests.count(unit) == 1,
                    f"{backend} tests must link exactly one {unit}")

    if archive:
        # The clean macOS builds merge third-party objects after compiling the runtime.
        members = subprocess.check_output(["ar", "-t", archive], text=True).splitlines()
        check_units([Path(Path(name).stem).stem for name in members], archive)
        symbols = subprocess.check_output(["nm", "-g", archive], text=True)
        symbols = "\n".join(line for line in symbols.splitlines() if not line.endswith(":"))
        definitions = re.findall(r" T .*ProgramBuilder\d+finalizeProgramE", symbols)
        require(len(definitions) == 1, f"{archive} has {len(definitions)} program finalizers")
        # Include unresolved references: a stray call can pull another backend into a consumer.
        for name in forbidden | {"DumpProgramIR", "CollectOperatorNotes"}:
            require(name not in symbols, f"{archive} references {name}")
    print(f"{backend} runtime isolation passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("backend", choices=BACKENDS)
    parser.add_argument("build", type=Path)
    parser.add_argument("--archive", type=Path)
    args = parser.parse_args()
    check(args.backend, args.build, args.archive)
