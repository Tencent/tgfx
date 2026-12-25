# 工作交接

## 1 px 内描边四边粗细不一致

从[问题分析与复现步骤](../designs/scaled-unit-stroke-rect.md)开始。第 1 节链接了[截图和测试报告](scaled-unit-stroke-rect/)，第 4 节说明候选修复的已知风险，第 5 节提供可粘贴到新会话的接续说明。

## 换机安装技能

[可选安装包](skills/work-handoff-and-resume.zip)包含 `work-handoff` 和 `work-resume`。查看资料、构建和运行测试均无需安装技能。需要在新设备上使用两个技能时，从仓库根目录解压到临时目录并校验。

```sh
skills_dir=$(mktemp -d)
unzip -q handoff/skills/work-handoff-and-resume.zip -d "$skills_dir"
(cd "$skills_dir" && shasum -a 256 -c SHA256SUMS)
printf '%s\n' "$skills_dir"
```

核实来源，检查解压后的说明和脚本，再将两个目录一起复制到 `~/.codex/skills/`。如已配置 `CODEX_HOME`，使用其 `skills/` 目录。已有同名目录时先比较内容，保留本地修改。

使用「接手工作」时默认尝试快进拉取目标分支，使用「交接工作」时默认提交并推送任务相关改动。可以在请求中指定「不拉取」或「不推送」。
