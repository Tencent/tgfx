# 缩小画布时 1 px 内描边四边粗细不一致

**已在 TGFX 中稳定复现，尚未选定修复方案。** 渲染代码保持原样，未更新基准。接手时先跑第 1 节的两个测试，确认能看到第 2 节的差异，再比较修复方案。

目标是在保留 Shape 缓存复用、保留几何位置的前提下，让矩形和圆角矩形的四条边看起来等宽。同一位置的绘制结果不应取决于哪个图层先画、上一帧画在哪里。

**最有解释力的对照是固定缩放和最终坐标，只改变绘制历史。** 在 `DisplayList.zoomScale() = 1.282` 时，两个圆角矩形首次共享 Shape，第二个就有左薄右厚的现象。加入一次特定的前帧绘制后，两者都明显上厚下薄，接近 Ardot 截图。禁用这两个图层的 Shape 缓存后，两种历史的最终图像逐像素相同。单个直角矩形平移也能触发同类问题。

## 1 在另一台电脑上复现

### 1.1 代码版本和交接文件

复现代码在分支 `bugfix/jasonrjchen_unit_stroke_scale_wrong` 的提交 `57d069f8816b2d48a07545b54b96b056d41b5c9e` 中。该提交包含 [StrokeTest.cpp](../test/src/StrokeTest.cpp) 中的 `SharedRoundRectInsideStroke` 和 `TranslatedRectInsideStroke`，并将旧实验提交 `16b2209c3` 改过的 `RectsVertexProvider.cpp` 恢复到测试基线 `6826b358295b746204bd955aa1d6d19dfdb7ce8c`。后续交接提交只整理资料。**同步分支最新版本即可，无需应用任何补丁。**

以下命令适用于工作区干净、已配置 `origin` 的仓库。若本地和远端已分叉，先核对双方改动。

```bash
git fetch origin
git switch bugfix/jasonrjchen_unit_stroke_scale_wrong
git pull --ff-only --no-rebase --no-autostash origin bugfix/jasonrjchen_unit_stroke_scale_wrong
git merge-base --is-ancestor 57d069f8816b2d48a07545b54b96b056d41b5c9e HEAD
```

[交接目录](../handoff/scaled-unit-stroke-rect/) 中的图片由 Git LFS 管理。若本地缺图或只有 LFS 指针，先执行第一行下载本任务图片。第二行在任务目录内按照 [SHA256SUMS](../handoff/scaled-unit-stroke-rect/SHA256SUMS) 校验 9 张图片、1 份测试报告和 1 份历史实验补丁。两行都从仓库根目录执行。

```bash
git lfs pull --include="handoff/scaled-unit-stroke-rect/**" --exclude="" origin
(cd handoff/scaled-unit-stroke-rect && shasum -a 256 -c SHA256SUMS)
```

| 对照场景 | 参考 | 启用 Shape 缓存 | 禁用 Shape 缓存 |
|---|---|---|---|
| 双圆角矩形直接绘制 | [Ardot](../handoff/scaled-unit-stroke-rect/Ardot.png) 和 [Figma](../handoff/scaled-unit-stroke-rect/Figma.png) 的实际画面 | [直接绘制](../handoff/scaled-unit-stroke-rect/SharedRoundRectInsideStroke_initial_cached.webp) | [直接绘制](../handoff/scaled-unit-stroke-rect/SharedRoundRectInsideStroke_initial_uncached.webp) |
| 双圆角矩形加入前一帧 | 第 2.1 节的实验起点 | [先画再移动](../handoff/scaled-unit-stroke-rect/SharedRoundRectInsideStroke_moved_cached.webp) | [先画再移动](../handoff/scaled-unit-stroke-rect/SharedRoundRectInsideStroke_moved_uncached.webp) |
| 单个直角矩形平移 | [直接绘制到目标位置](../handoff/scaled-unit-stroke-rect/TranslatedRectInsideStroke_initial.webp) | [平移后](../handoff/scaled-unit-stroke-rect/TranslatedRectInsideStroke_moved_cached.webp) | [平移后](../handoff/scaled-unit-stroke-rect/TranslatedRectInsideStroke_moved_uncached.webp) |

[原始测试报告](../handoff/scaled-unit-stroke-rect/stroke-repro.xml) 来自 macOS、Apple M3 Pro、OpenGL 4.1 Metal、Debug 环境中三轮重复运行的最后一轮。提交复现代码前的独立复跑得到相同的 11 组四边测量值和 7 张 WebP。此次迁移核对了这些记录与原图，没有重新执行渲染测试。截图用于分析差异，未作为正式基准。第 4 节的 [浮点原点实验补丁](../handoff/scaled-unit-stroke-rect/shape-translation-cache.patch) 未应用。

### 1.2 构建和运行

以下命令适用于 macOS。新工作树先按 [README](../README.md#dependencies) 同步依赖。已有可用依赖时可以跳过第一行。使用能创建 OpenGL 上下文的桌面环境。

```bash
./sync_deps.sh
cmake -S . -B cmake-build-debug -DCMAKE_BUILD_TYPE=Debug -DTGFX_BUILD_TESTS=ON \
  -DTGFX_USE_OPENGL=ON -DTGFX_USE_METAL=OFF -DTGFX_USE_VULKAN=OFF -DTGFX_USE_WEBP_ENCODE=ON
cmake --build cmake-build-debug --target TGFXFullTest_OpenGL -j 8
./cmake-build-debug/TGFXFullTest_OpenGL \
  --gtest_filter='StrokeTest.SharedRoundRectInsideStroke:StrokeTest.TranslatedRectInsideStroke' \
  --gtest_output=xml:cmake-build-debug/stroke-repro.xml
```

**修复前预期两个测试都因宽度断言失败，进程返回 1。** 本机追加 `--gtest_repeat=3 --gtest_shuffle --gtest_random_seed=32` 后，三轮结果一致。若报 `context == nullptr`，说明 OpenGL 初始化失败，尚未测到描边。

- 在 XML 的 `properties` 中读取 `L/R/T/B`，分别表示左、右、上、下边的等效宽度。双矩形的后缀 `0` 为左上，`1` 为右下。
- 在 `test/out/StrokeTest/` 查看以用例名开头的 WebP。再次运行会覆盖同名文件，比较不同实现时先分别保存。
- 两个用例使用 `readPixels` 断言和 `SaveImage` 留证，不调用 `Baseline::Compare`。无需生成或接受新基准。

## 2 复现条件与实测结果

### 2.1 同一帧共享 Shape 和跨帧复用

[StrokeTest.SharedRoundRectInsideStroke](../test/src/StrokeTest.cpp) 按 Ardot 的 Frame 16 搭建。浏览器画布约为 64.1%，设备像素比为 2，传给 TGFX 的缩放系数为 **1.282**。测试直接设置这个值，不再乘 2。界面低于 100% 时，1 个设计单位仍可能超过 1 个设备像素。

| 对象 | 参数 |
|---|---|
| Frame 16 | 文档坐标 `(0, 585)`，大小 200 × 150，白色填充，画布背景 RGB(30, 30, 30) |
| Rectangle 45、51 | 相对 Frame 分别为 `(20, 30)`、`(120, 90)`，两个 ShapeLayer 共用同一个 Shape 实例 |
| 几何与样式 | 66 × 30，`addRoundRect` 的两个半径参数均为 30，受高度限制实际端部半径为 15。填充 RGB(228, 228, 228)，描边 RGB(255, 45, 45)，宽 1，`StrokeAlign::Inside` |
| DisplayList | `Tiled`、`Smooth`，最多 1024 个瓦片，每帧最多细化 2 个，子树缓存上限为 0 |
| 视口 | Surface 为 272 × 208，`contentOffset = (8, -742)`。保留文档坐标与瓦片位置，只用整数偏移截取画面 |

两种历史都保持缩放不变，每次绘制都执行 `render` 和 `flushAndSubmit`，直到 `hasContentChanged()` 为假才读回结果。

1. **直接绘制**（`initial`）在最终位置依次加入两个图层，观察第二个图层复用第一个 Shape 的结果。
2. **先画再移动**（`moved`）先只在 `(34, 32)` 绘制第一个图层，之后把它移动到 `(20, 30)`，再添加位于 `(120, 90)` 的第二个图层。第二个图层上一帧尚不存在，可以排除它直接沿用上一帧自身瓦片内容的解释。

`(34, 32)` 是根据截图中两条水平边的偏差选取的实验起点。它验证了一种足以产生该现象的绘制历史。**Ardot 实际首次生成缓存的位置和操作顺序仍未知。**

下表单位均为设备像素。禁用缓存的两行同时适用于 `initial_uncached` 和 `moved_uncached`，两张完整输出图的 RGB 差异像素数为 0。

| 来源与条件 | 矩形 | 左 | 右 | 上 | 下 |
|---|---|---:|---:|---:|---:|
| Ardot 截图 | 左上 | 1.252 | 1.373 | 1.871 | 0.724 |
| Ardot 截图 | 右下 | 1.057 | 1.573 | 1.952 | 0.662 |
| TGFX 直接绘制，启用缓存 | 左上 | 1.301 | 1.303 | 1.291 | 1.285 |
| TGFX 直接绘制，启用缓存 | 右下 | 1.106 | 1.501 | 1.372 | 1.205 |
| TGFX 先画再移动，启用缓存 | 左上 | 1.251 | 1.373 | 1.857 | 0.724 |
| TGFX 先画再移动，启用缓存 | 右下 | 1.056 | 1.571 | 1.938 | 0.662 |
| TGFX 禁用 Shape 缓存 | 左上 | 1.301 | 1.303 | 1.291 | 1.285 |
| TGFX 禁用 Shape 缓存 | 右下 | 1.290 | 1.314 | 1.296 | 1.282 |

直接绘制时，右下矩形左右差约 0.395。先画再移动后，右下矩形上下差约 1.276。用相同的 8 位 RGB 读取方式比较 `SharedRoundRectInsideStroke_moved_cached.webp` 和 `Ardot.png`，八条边最大宽度差为 0.0143，整张图 RGB 单通道最大差为 4/255。表中 TGFX 数字来自测试内的浮点读回，与离线读图有少量舍入差异。

同一布局的 Figma 截图中，左上矩形四边约为 1.25 至 1.37，右下约为 1.25 至 1.27。其实际缩放约为 1.274，描边为纯红，测量时按自身颜色归一化。它可用作视觉参考，不能据此确定 Figma 的缓存、采样或像素对齐策略。

### 2.2 单个直角矩形只做平移

[StrokeTest.TranslatedRectInsideStroke](../test/src/StrokeTest.cpp) 使用默认的 `RenderMode::Partial`。Surface 为 192 × 192，白色 Frame 位于 `(-1269, 503)`，大小 100 × 100。子图层为 66 × 30 的直角矩形，填充和 1 px 内描边与上例相同。画布缩放 44%，设备像素比为 2，传入 `0.44f * 2`，实际读回的 `zoomScale()` 约为 0.88028。

对照组在 `(17, 35)` 直接绘制。移动组在同一个 DisplayList 内先画在 `(14, 45)`，提交后仅更改该图层的位置到 `(17, 35)`。两帧的缩放、Shape、样式和视口均保持不变。

| 条件 | 左 | 右 | 上 | 下 |
|---|---:|---:|---:|---:|
| 直接绘制到目标位置 | 0.881 | 0.895 | 0.891 | 0.881 |
| 移动后启用缓存 | 1.196 | 0.543 | 1.486 | **0.062** |
| 移动后禁用 Shape 缓存 | 0.881 | 0.895 | 0.891 | 0.881 |

移动后启用缓存时下边几乎消失。禁用缓存后与直接绘制到目标位置的图像逐像素一致。这个对照说明该现象不要求有多个图层或使用 Tiled。

### 2.3 如何判断宽度变化

测试中的 `MakeStrokeTestShape` 让对照组的 `PathShape::getUniqueKey()` 返回空键。[UniqueKey::Append](../src/gpu/resources/ResourceKey.cpp) 对空键仍返回空键，描边和矩阵包装后也无法按键复用对应的 GPU Shape。两层仍持有同一 Shape，瓦片设置和其他缓存策略保持不变。单独设置 `RenderFlags::DisableCache` 仍可能在同一批任务中找到已注册的代理，不能替代这个对照。

`MeasureInsideStroke` 利用灰色填充和白色背景的 R、G 通道相等这一条件。在每条边的中点附近取三条平行扫描线，每条沿法向取 7 个样本。对 8 位颜色，每条扫描线的等效宽度为 `Σ(R - G) / (255 - 45)`，再取三条线的平均值。左右两边采样在圆弧端部中间，上下两边采样在直线段中间。

`CheckInsideStroke` 比较同一最终位置对应边与参考值的差，取四边最大绝对差。每个样本允许 R、G 各相差一个 8 位色阶，容差为 `7 × 2 / 210 ≈ 0.0667` 设备像素。双矩形参考值取首次禁用缓存的结果，平移用例取直接绘制到目标位置的结果。这个指标可以发现某一边覆盖量丢失，但无法单独判断边缘是否变糊，也不要求四条边的像素分布完全相同。

## 3 为什么缓存复用会改变四边宽度

### 3.1 从内描边到 GPU Shape

1. [ShapeContent::onDraw 和 getExpandedStrokeShape](../src/layers/contents/ShapeContent.cpp) 对内描边先用原始路径做抗锯齿裁剪，再将描边加倍到 2 个局部单位，扩成 Shape 后按填充绘制。裁剪保留轮廓的内半部分。裁剪路径跟随当前图层的位置。
2. [OpsCompositor::flushPendingShapeOps](../src/gpu/OpsCompositor.cpp) 先对 Shape 应用绘制矩阵，再调用 [ProxyProvider::createGPUShapeProxy](../src/gpu/ProxyProvider.cpp)。此时 Shape 已包含缩放和当前平移。实际缩放改变通常会产生不同的键，同一缩放下的多个位置仍可复用。
3. [MatrixShape::MakeUniqueKey](../src/core/shapes/MatrixShape.cpp) 保留缩放等线性变换，省略平移。[StrokeShape](../src/core/shapes/StrokeShape.cpp) 将描边参数加入键。相同 Shape、描边和缩放可以命中同一份资源。
4. 对本例的非反向填充，`createGPUShapeProxy` 先给抗锯齿（AA）包围盒向外扩 1 个设备像素，再 `roundOut()`，将取整后的左上角写入 `drawingMatrix`。**未命中**时，先将 Shape 反向平移这个整数原点再光栅化。**命中**时，以本次整数原点和已有代理直接返回，跳过反向平移和重新光栅化。
5. [ShapeRasterizer::getData](../src/core/ShapeRasterizer.cpp) 可以生成三角形或覆盖率纹理。本例尺寸落在 [ShouldTriangulatePath](../src/core/PathTriangulator.cpp) 的小尺寸纹理分支。纹理分支在 [ShapeDrawOp](../src/gpu/ops/ShapeDrawOp.cpp) 和 [ShapeInstancedDrawOp](../src/gpu/ops/ShapeInstancedDrawOp.cpp) 中使用 `Nearest`。纹理存储的是已经光栅化的覆盖率，边缘可以是半透明的。最近邻采样只是读取最近的纹素，不能保证结果只有全红和透明。

### 3.2 整数原点如何留下旧的小数偏移

以一个轴为例，令 `b` 为扩展后、向外取整前的设备包围盒起点，`p` 为 Shape 上某个点的设备坐标。下标 0 表示首次构建缓存，1 表示本次绘制。在只改变平移的条件下，`p₁ - p₀ = b₁ - b₀`。

```text
缓存内的坐标 = p₀ - floor(b₀)
复用时的坐标 = floor(b₁) + p₀ - floor(b₀)
相对目标 p₁ 的偏移 = frac(b₀) - frac(b₁)
```

其中 `frac(b) = b - floor(b)`。例如忽略固定扩展量，起点从 69.8 移到 69.2，纹理内保留 0.8，新的整数原点仍为 69。复用结果落在 69.8，比目标多 0.6 个设备像素。Canvas 平移已经参与了设备坐标计算，不能在最后再加一次。

可以用第 2.1 节的实际输入核对符号和量级。[ApplyStrokeToBounds](../src/core/utils/StrokeUtils.cpp) 对加倍后的宽度 2、默认 Miter 和 miter limit 4，将路径边界向外扩 4 个局部单位。本例中 AA 的 1 像素扩展、视口偏移和瓦片原点均为整数，不改变小数部分。矩形在 Frame 内的位置为 `(x, y)` 时，有

```text
fx = frac((x - 4) × 1.282)
fy = frac((585 + y - 4) × 1.282)
```

| 位置 | fx | fy | 复用实验起点时的横向偏移 | 纵向偏移 |
|---|---:|---:|---:|---:|
| 实验起点 (34, 32) | 0.460 | 0.866 | 0 | 0 |
| 左上 (20, 30) | 0.512 | 0.302 | −0.052 | +0.564 |
| 右下 (120, 90) | 0.712 | 0.222 | −0.252 | +0.644 |

直接绘制时，右下复用左上的缓存，推算偏移为 `(−0.200, +0.080)`。加入前一帧后，两者都相对当前裁剪路径明显向下偏移，于是上边保留得更多，下边保留得更少。这个推算解释了两组测量的方向和量级。最终像素还受覆盖率与裁剪混合影响，不能把几何偏移直接当作每条边精确增减的宽度。

### 3.3 之前排查过的其他因素

- **直接画矩形与 ShapeLayer 内描边**。旧文档研究的是 `Canvas::drawRect` 和 [RectsVertexProvider](../src/gpu/RectsVertexProvider.cpp)。在 0.63 倍时，一条边可能有两个强度约 99 的像素，另一条边只有一个约 197 的像素，总覆盖量接近。现有 `StrokeTest.ScaledRectStrokeWidth` 也只统计可见像素个数。这种 AA 分布差异无法解释本例中单边覆盖量从 0.881 降到 0.062。已放弃原先的矩形中心线吸附和 UV 调整方案。
- **缩放、瓦片和额外图层**。之前的纯缩放、多档位、单 Frame 与双 Frame、Direct 与 Tiled 对照没有稳定还原截图中的严重差异。改变缩放会改变设备坐标的小数部分，也可能改变缓存建立顺序。固定缩放已足以复现，额外图层和特定业务内容并非必要条件。仅凭截图不能确定 Ardot 当时究竟由哪次绘制首次写入缓存。
- **裁剪范围**。原路径的内描边裁剪、生成缓存的包围盒和瓦片可见区域有不同职责。缓存包围盒已按当前设备变换扩展 AA 并向外取整。当前证据支持缓存内容与裁剪路径相对错位，尚无证据证明裁剪矩形本身过小。再做一次 `roundOut()` 无法恢复丢失的小数偏移。也不能把未缩放时的 AA 边界直接乘以新比例来推断本例丢掉了哪个像素。

## 4 修复实验和下一步

历史补丁 [shape-translation-cache.patch](../handoff/scaled-unit-stroke-rect/shape-translation-cache.patch) 以 `6826b3582` 为基线，尚未应用。补丁说明中的 `ScaledInsideRectStrokeWidth` 是早期平移用例，当前对应 `TranslatedRectInsideStroke`。下表区分历史实验结果和新测试结果，避免将旧结论当作新用例已通过的证据。

| 方案 | 已知结果与代价 |
|---|---|
| 现有整数原点加 Nearest | 本文两个测试稳定失败。保留了缓存复用，但旧的小数偏移会影响新位置 |
| 浮点原点加 Nearest | 历史平移实验仍有不均匀。保留浮点几何位置后，最近邻采样仍会在相邻纹素间跳变 |
| 浮点原点加 Linear | 历史平移实验得到改善。此前 OpenGL 全量对比中，44 个用例的 63 张图发生变化，`PathShapeTest.drawShape` 中的细文字变软。差异数量不等同于画质回退数量，未更新基准 |
| 禁用 Shape 缓存 | 两个新用例的对照恢复稳定。用于定位问题，长期禁用会失去跨图层和跨帧复用 |
| 将设备原点的小数部分纳入缓存键 | 尚未验证。可作为保留 Nearest 的对照，代价是不同小数位置的复用率下降，需评估资源数量和命中率 |

浮点原点方案保留非反向填充包围盒的浮点起点，将它同时用于反向平移和最终绘制，纹理宽高仍取整数，改用 `ceil(width)` 和 `ceil(height)`。反向填充仍按裁剪范围向外取整。整数尺寸控制分配大小，浮点原点控制缓存内的位置。缩放后的几何尺寸和描边宽度仍可能带小数。Linear 方案另在两个 Shape 绘制类的 AA 纹理分支开启线性采样，可能让已有 AA 的边缘再次变软。

**继续工作的建议顺序**

1. 保留第 2 节的未修复输出。优先评估能否保留 Nearest 和缓存复用，避免矩形特判与像素吸附。对照浮点原点加 Nearest 时只应用历史补丁中的 `src/gpu/ProxyProvider.cpp`。评估 Linear 时从同一份未改渲染代码的基线应用完整补丁。两个变体不要叠加应用。
2. 分别运行第 1.2 节的两个测试。先看相同位置下绘制历史是否仍改变宽度，再看四边差、边缘峰值、相邻像素分布和局部放大图。仅把四边一起模糊掉不能算达成目标。两种历史修复方案都还没有用这两个新版测试完成验证。
3. 对候选方案检查单次绘制、实例化绘制、反向填充、非 AA、细文字和小图形。若变更缓存键，另测连续平移和缩放时的缓存复用与显存开销。若这两个复现用例无法解释某个残余现象，再单独跟踪对应的代理命中、裁剪和瓦片更新。
4. 候选方案稳定后跑完整 `TGFXFullTest_OpenGL`，与未改渲染代码时的结果对照。分开记录原有失败、缺失基准、截图变化和渲染失败。逐项确认画质影响，暂不更新基准。

在两份各自已恢复测试、`git diff HEAD -- src` 为空的工作树中，分别使用以下命令。每个变体应用后都要重新构建并运行第 1.2 节的测试。

```bash
# Variant A: floating origin, original nearest sampling.
git apply --check --include=src/gpu/ProxyProvider.cpp handoff/scaled-unit-stroke-rect/shape-translation-cache.patch
git apply --include=src/gpu/ProxyProvider.cpp handoff/scaled-unit-stroke-rect/shape-translation-cache.patch
```

```bash
# Variant B: floating origin and linear sampling for AA masks.
git apply --check handoff/scaled-unit-stroke-rect/shape-translation-cache.patch
git apply handoff/scaled-unit-stroke-rect/shape-translation-cache.patch
```

## 5 新会话接续说明

> 请接手 TGFX 分支 `bugfix/jasonrjchen_unit_stroke_scale_wrong` 上的 1 px 内描边问题。先读 `designs/scaled-unit-stroke-rect.md`，确认包含复现提交 `57d069f88`，校验 `handoff/scaled-unit-stroke-rect/` 中的资料。对照第 2 节检查两个 OpenGL 测试的宽度断言和图像。修复前两个测试均应失败。重点分析相同 Shape 在同帧不同位置和跨帧平移时的覆盖率变化。保留缓存复用和几何位置，优先评估保留 Nearest 的方案，避免像素吸附、矩形特判和细文字变糊。先说明判断和待验证的取舍，等确认后再改渲染代码或应用实验补丁，不更新基准。
