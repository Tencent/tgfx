"""Exercise the CMake writer with a real host tool, including failed builds and recovery."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def check(tool, scratch):
    source = scratch / "fn/test.glsl"
    source.parent.mkdir(parents=True, exist_ok=True)
    out = scratch / "generated"
    bundle = out / "test.bundle"
    stamp = out / "test.stamp"
    glue = out / "GeneratedOps.gen.h"
    outputs = [bundle, glue, out / "GeneratedOperatorIDs.h",
               out / "GeneratedOperatorManifest.cpp", out / "GeneratedOperatorManifest.h"]

    def generate(success=True, writer=tool):
        result = subprocess.run([
            "cmake", f"-DTOOL={writer}", f"-DSHADER_DIR={scratch}", f"-DBUNDLE={bundle}",
            "-DLANGUAGES=glsl", "-DCOMPRESSION=none", f"-DSTAMP={stamp}",
            "-DEXPECTED_OUTPUTS=" + "|".join(map(str, outputs)),
            "-P", "cmake/GenerateShaderLibraryBundle.cmake"
        ], capture_output=True, text=True)
        assert (result.returncode == 0) == success, result.stdout + result.stderr
        assert stamp.exists() == success

    def snapshot(paths=outputs):
        return [(p.stat().st_mtime_ns, p.read_bytes()) for p in paths]

    valid = "//@op\nfloat Test(float ctx, int ID) { return ctx + float(ID); }\n"
    source.write_text(valid)
    generate()
    before = snapshot()
    generate()
    assert before == snapshot()
    headers = [path for path in outputs if path.suffix == ".h"]
    header_versions = snapshot(headers)
    source.write_text("\n" + valid.replace("ctx +", "ctx -"))
    generate()
    assert snapshot(headers) == header_versions
    assert bundle.read_bytes() != before[0][1]
    assert '"fn/test.glsl", 2' in (out / "GeneratedOperatorManifest.cpp").read_text()
    source.write_text(valid)
    generate()
    before = snapshot()
    source.write_text("//@op\nfloat Other(ivec2 a) { return float(a.x); }\n")
    generate(False)
    assert before == snapshot()
    source.write_text(valid)
    generate()
    interrupted = scratch / "interrupted"
    if os.name == "posix":
        interrupted.write_text("#!/bin/sh\nkill -KILL $$\n")
        interrupted.chmod(0o700)
    generate(False, interrupted)
    assert before == snapshot()
    glue.unlink()
    glue.mkdir()
    source.write_text(valid.replace("Test", "Changed"))
    generate(False)
    assert before[2:] == snapshot(outputs[2:])
    glue.rmdir()
    generate()
    assert " Changed(const ShaderCtx&" in glue.read_text()
    glue.unlink()
    generate()
    assert " Changed(const ShaderCtx&" in glue.read_text()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tool", type=Path)
    with tempfile.TemporaryDirectory() as directory:
        check(parser.parse_args().tool.resolve(), Path(directory))
