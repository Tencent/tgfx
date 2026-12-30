---
description: TGFX Shader 源码、生成文件和验证边界
alwaysApply: true
---

## Shader

仅在修改 TGFX Shader 或其工具链时应用。

- 内置算子改 `src/gpu/shaders/glsl/` 下的源文件，Processor 通过 `ShaderCtx` 和 `ops::` 组合。应用自定义效果改 `.vert`、`.frag` 和 RuntimeEffect。
- 用构建目标更新绑定和 bundle。不要手改或提交生成物、临时文件和调试导出。
- 影响生成代码的分支要区分 Program Key。每次绘制变化的参数走 uniform，检查缓存命中后是否重新上传，延迟执行时确认数据仍有效。
- 用对应工具的 `--check` 检查源码。涉及渲染行为时再验证受影响后端的实际绘制。遇到像素差异先定位原因，避免为匹配哈希添加后端特判或直接更新基线。
