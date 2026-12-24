# Editing built-in shaders

Open the CMake project and build once to index the generated C++ operators.

```sh
cmake --build build --target shader_library_bundle
```

Edit the original snippets under `src/gpu/shaders/glsl/`. Xcode and Visual Studio
show them as non-compiling project files. In CLion with GLSL support, assign the
GLSL file type to individual snippets. In VS Code with GLSL support, merge this
into your local workspace settings.

```json
{
  "files.associations": {
    "**/src/gpu/shaders/glsl/**/*.inc": "glsl"
  }
}
```

Keep the association scoped to this directory. Snippets share declarations and
lack a standalone entry point, so use the library tool for validation.

## Find and check an operator

Run from the repository root with the host tool on PATH. A native single-config
build typically puts it in `build/tools/shader_library_tool/`. For a GLSL-only
build, configure with `-DTGFX_SHADER_TOOL_STRICT=ON` to include the compiler.
Lookup also works with the lightweight tool.

```sh
shader_library_tool --shader-dir src/gpu/shaders/glsl --locate ops::AlphaThreshold
shader_library_tool --shader-dir src/gpu/shaders/glsl --check
shader_library_tool --shader-dir src/gpu/shaders/glsl --check --library-languages glsl,msl
```

Go to definition on `ops::AlphaThreshold` in C++ to see the source path in
`GeneratedOps.gen.h`. For the current definition line, pass the bare name or
the qualified name to `--locate`. Open the printed absolute `file:line` in your
editor. Lookup scans the current catalog without translating it.

`--check` validates the whole catalog and typed bindings in memory. It defaults
to GLSL. Select the languages used by your build to check translations too.
Fix the first error at its original source location. Exit codes are 0 for
success, 1 for a failed operation and 2 for invalid arguments. To inspect
an existing product, use `--verify-bundle FILE` separately.

## Add a fragment operator

Place an annotated function in the appropriate `fn/` snippet. For example,

```glsl
//@op
vec4 ScaleColor(vec4 color, float factor) {
  return color * factor;
}
```

Run the check, then rebuild `shader_library_bundle` to refresh the generated
headers. Call `ops::ScaleColor(ctx, ctx.input(), p.factor)` from the processor.
Follow [AlphaThresholdFragmentProcessor](../../src/gpu/processors/AlphaThresholdFragmentProcessor.cpp)
for declaration and upload. Use uniforms for per-draw values. Include choices
that change emitted code in the program key. Test both a cache hit with new
values and a change of variant when applicable.

For the shaders used by a draw, build with `-DTGFX_SHADER_DUMP=ON` and set
`TGFX_DUMP_SHADERS` to a writable directory when running the application.
For standalone vertex and fragment pairs see [shader_program_tool](../shader_program_tool/README.md).
