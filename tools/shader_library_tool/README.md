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
