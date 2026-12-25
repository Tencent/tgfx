# 工作交接

## 图层变形

从[设计文档第 7 节](../designs/layer-warp.md#7-验证与接续)了解当前进度、测试结果和下一步。[段落](layer-warp/ParagraphWarp.webp)、[单字](layer-warp/GlyphWarp.webp)和[阴影](layer-warp/dropShadow1.webp)是开发期间的对照图。获取与校验方法见[交接截图](../designs/layer-warp.md#交接截图)。

## 换机安装技能

[技能安装包](skills/work-handoff-and-resume.zip)包含 `work-handoff` 和 `work-resume`，两个技能共用交接规则和校验脚本。阅读文档、查看截图和构建项目均无需安装技能。

在仓库根目录执行以下命令，将安装包解压到独立目录并校验内容。

```sh
skills_dir=$(mktemp -d)
unzip -q handoff/skills/work-handoff-and-resume.zip -d "$skills_dir"
(cd "$skills_dir" && shasum -a 256 -c SHA256SUMS)
printf '%s\n' "$skills_dir"
```

检查来源、校验结果和两个目录中的说明及脚本。确认后把 `work-handoff/` 与 `work-resume/` 一起复制到 `~/.codex/skills/`。如果使用自定义的 `CODEX_HOME`，请放到它的 `skills/` 下。若已有同名目录，先比较内容，保留本地修改。

新会话中可以说「接手工作，继续图层变形」。接续技能默认快进拉取目标分支。说「工作交接」时，交接技能默认提交并推送任务相关改动。可在请求中指定「不拉取」或「不推送」。
