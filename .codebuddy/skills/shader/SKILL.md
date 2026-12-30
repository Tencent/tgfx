---
name: shader
description: 在 TGFX 中新增或定位内置 Shader 算子、实现 RuntimeEffect、自检 GLSL 或诊断跨后端 Shader 错误时使用。适用于内置算子符号、.glsl 片段、.vert/.frag 程序和生成绑定。
---

# TGFX Shader

从仓库根目录执行。按任务选择一条路径。先在 PATH 和现有构建目录找对应的主机工具，使用与当前源码匹配的版本。以下命令以实际文件名、宏和目标替换示例参数。

## add · 内置算子

1. 参考 [内置 Shader 指南](../../../tools/shader_library_tool/README.md) 和最接近的 Processor。先查现有算子能否组合复用。
2. 在合适的片段中写 `//@op` 和函数。执行下方内置库检查，再运行 `cmake --build build --target shader_library_bundle`，将 build 换成项目构建目录。
3. 核对生成的签名，通过 `ops::` 调用。核对 uniform 声明、上传和 Program Key。对影响绘制的修改运行相关渲染用例。

## effect · 自定义效果

参考 [Gain 示例](../../../tools/shader_program_tool/example) 和 [工具指南](../../../tools/shader_program_tool/README.md)。在应用目录编辑着色器对及 RuntimeEffect，检查后通过项目构建生成绑定。核对纹理槽、uniform 布局和实际绘制结果。

## check · 快速检查

内置库从仓库根目录执行。默认检查 GLSL，需要翻译时追加例如 `--library-languages glsl,msl`。若工具缺少编译器，用 `-DTGFX_SHADER_TOOL_STRICT=ON` 重新配置主机构建并重建工具。

```sh
shader_library_tool --shader-dir src/gpu/shaders/glsl --check
```

应用程序在着色器目录执行。沿用应用的 `--targets` 和 `-D`，移除 `--depfile`。

```sh
shader_program_tool Gain.vert Gain.frag --check
```

## diagnose · 定位错误

从 C++ 调用找到当前定义行，或在应用着色器目录将目标阶段导出到新的构建子目录。

```sh
shader_library_tool --shader-dir src/gpu/shaders/glsl --locate ops::AlphaThreshold
shader_program_tool Gain.vert Gain.frag --check --targets metal --dump-dir build/preview
```

先看首条源码错误。退出码 2 先查参数，1 查诊断。像素差异需复现同一绘制和后端，按需参照内置指南采集实际 Shader。不要手改生成物或自动接受基线。

报告修改的源码、验证命令、结果及未覆盖的后端。只做检查或诊断时保留原工作区，不自动提交。
