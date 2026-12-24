# Shader compilation and draw lifetime

TGFX has two shader inputs. Built-in processors compose a program at runtime from a library
prepared on the build host. A custom RuntimeEffect supplies an entire linked vertex and
fragment pair using [shader_program_tool](../tools/shader_program_tool/README.md).

## First build in an IDE

After configuring CMake, build the `shader_library_bundle` target once to make the generated
headers available for indexing. The equivalent command for a build directory named `build` is
`cmake --build build --target shader_library_bundle`. Add `--config Debug` for a multi-config
Debug build. Building `tgfx` also runs this step automatically.

Edit the files under `src/gpu/shaders/glsl`. The headers under `build/generated/shaders`
are build products. Normal builds track edits, additions and removals automatically.

## Built-in draws

1. The host runs `shader_library_tool` over [the operator catalog](../src/gpu/shaders/glsl/fn).
   It emits typed operator declarations, a manifest and a bundle for the selected backends.
   Keep the generated files from one build together. The manifest connects the IDs in the IR
   to the signatures and implementations in the bundle.
2. [ProgramInfo](../src/gpu/ProgramInfo.cpp) keys the cache by processor structure and pipeline
   state. Include a property in the key if it changes code, bindings or fixed-function state.
   A value that only changes uniform bytes should share the same program.
3. On a cache miss, [ProgramBuilder](../src/gpu/ProgramBuilder.cpp) asks the processors to emit
   typed operations through ShaderCtx. ProgramIR records both stages, their interface, control
   flow and resources. Validate the interface and resource limits before pipeline creation.
4. Text backends print the body and assemble the required functions and stage declarations.
   Vulkan builds SPIR-V and links operator modules. Backend drivers may still compile text or
   specialize pipelines. Cache a program only after creation and the trial uniform upload succeed.
5. For each draw, prepare the uniform ranges and texture/sampler pairs. Bind them to the active
   pipeline in processor traversal order. The vertex and fragment uniform blocks use distinct
   binding points. Field names are scoped by processor owner.

## Multi-pass draws and failure

Prepare cover resources before modifying stencil. Keep the resulting Bindings alive, draw the
stencil pass with its own resources, then select the cover pipeline and bind its resources once.
A pending texture belongs to the next draw. Publishing it during preparation would expose it to
the stencil pipeline, which declares no textures.

A drawing buffer owns the allocator for recorded ops. A Surface can retain its compositor beyond
device loss. Discard pending ops and close each compositor before freeing that allocator. Backend
queues retain submitted resources until completion. In particular, Vulkan submits the placeholder
upload before accepting caller waits and relies on queue ordering for the first use.

## Custom programs

Use the generated Setup function for the target GPU. Keep both stages on the same binding layout.
The application uses Vulkan clip depth. GL converts depth to its clip range, and Metal, D3D12
and WebGPU adapt the vertical axis. Generated Metal fragments declare the sample-mask function
constant and advertise the output on the descriptor for both text and binary modules.

## Regression checks

- Exercise cold and warm cache draws with the same uniforms and with different processor trees.
- Compare asymmetrical images and depth-tested geometry across backends.
- Enable `TGFX_ENABLE_STENCIL_COVER_PATH` for the textured cover and inverse fill tests.
- Run DeviceLostTest with a live Surface and pending operations.
- Compare the same build configuration, GPU and driver before interpreting pixel hashes or timings.
