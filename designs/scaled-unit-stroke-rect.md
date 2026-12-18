# 缩小画布时单位矩形描边宽度不一致修复方案

## 1 背景

画布整体缩小到 1 倍以下时，界面中“加价、详情、分账、解绑”四个标签的 1 像素矩形描边出现两种视觉宽度：部分边线由一个较深像素组成，部分边线由两个较浅像素组成。问题截图中的画布缩放为 63%；同一界面放大到 142% 时，四个标签的描边表现一致。

使用以下输入可以稳定复现：

- 创建 447 × 125 的白色 Surface，先平移 (50, 50)，再均匀缩放 0.63。
- 使用默认抗锯齿 Paint，颜色为黑色，PaintStyle 为 Stroke，Stroke 宽度为 1。
- 绘制四个 Rect，尺寸均为 100 × 40，左上角分别为 (0, 0)、(150, 0)、(300, 0)、(450, 0)。
- 在设备坐标 y = 60 的水平扫描线上读取四个左边线，采样窗口以边线所在像素为中心，记录左右各两个像素。
- 以白色背景上的 255 - R 表示黑色描边的覆盖强度。相同颜色的四个矩形用于排除 Paint 颜色差异。

复现测试为 test/src/StrokeTest.cpp:205 的 StrokeTest.ScaledUnitStrokeRectConsistency。在未修复代码上，OpenGL Debug 构建的实测结果如下（Apple M3 Pro，OpenGL 4.1 Metal）：

| 矩形序号 | 左边线设备 x 坐标 | 五像素覆盖强度 |
|---|---:|---|
| 0 | 50 | { 0, 99, 99, 0, 0 } |
| 1 | 144.5 | { 0, 0, 197, 0, 0 } |
| 2 | 239 | { 0, 99, 99, 0, 0 } |
| 3 | 333.5 | { 0, 0, 197, 0, 0 } |

两种结果的总覆盖强度分别为 198 和 197，差异来自 8 位颜色量化。错误不在于总墨量明显不同，而在于相同描边因小数平移量不同而呈现为一个或两个可见像素。

## 2 预期行为

相同 Paint 和均匀缩放矩阵下，几何相同的矩形应具有相同的对应边像素轮廓；矩形仅存在小数平移差异时，对应边不应在“一个较深像素”和“两个较浅像素”之间切换。

对于正宽度描边，当某一设备轴上的缩放后宽度不足 1 像素，且矩阵只包含缩放和平移时，该轴上的描边中心线应吸附到最近的设备像素中心。像素中心坐标为 n + 0.5，其中 n 为整数。吸附后由现有抗锯齿覆盖率公式决定边线深浅，四个相同矩形因此得到一致的像素分布。

该行为依据本次问题确定的修复目标：亚像素矩形描边优先保证相同内容的视觉宽度一致。每条中心线最多移动 0.5 设备像素；左右或上下中心线分别吸附时，矩形对应维度的尺寸最多变化 1 设备像素。不满足上述条件的描边保持现有位置和覆盖率计算。

## 3 根因分析

### 3.1 矩形描边进入专用顶点生成路径

Canvas::drawRect 在 src/core/Canvas.cpp:265 将矩形、矩阵和 Stroke 直接交给 DrawContext::drawRect。OpsCompositor::fillRect 在 src/gpu/OpsCompositor.cpp:143 将 RectRecord 和 Stroke 加入矩形批次，最终由 RectDrawOp 消费。

默认 Miter join 和 Bevel join 的抗锯齿描边由 AAAngularStrokeRectsVertexProvider::getVertices 生成顶点，入口位于 src/gpu/RectsVertexProvider.cpp:285。该路径不经过通用 Shape 的 TreatStrokeAsHairline 分发，因此问题不在通用 HairlineLineOp 或 HairlineQuadOp。

### 3.2 亚像素覆盖率没有消除中心线相位差异

设 Stroke 原始宽度为 w，矩阵在某一设备轴上的缩放绝对值为 s，则现有实现使用以下参数：

```text
halfWidth = w / 2
padding = 0.5 / s
inset = min(padding, halfWidth)

当 inset < padding 时：
coverage = 2 * inset / (inset + padding)
```

padding 表示半个设备像素换算到局部坐标后的长度，coverage 是写入内部覆盖顶点的强度。该公式位于 src/gpu/RectsVertexProvider.cpp:391，两个轴的覆盖率取较小值后写入 src/gpu/RectsVertexProvider.cpp:393。

复现输入中 w = 1、s = 0.63，因此 halfWidth = 0.5、padding ≈ 0.79365、coverage ≈ 0.77294，转换到 8 位颜色后约为 197。缩放后宽度达到 1 像素时 inset == padding，不进入该亚像素覆盖率分支。

未修复实现直接使用 record->rect 生成描边外轮廓，没有对映射后的中心线进行设备像素对齐；本次修改入口位于 src/gpu/RectsVertexProvider.cpp:306。于是：

1. 四个左边线经同一矩阵映射后分别位于 x = 50、144.5、239、333.5。
2. 位于整数坐标的边线把覆盖率分配到相邻两个像素，得到两个 99。
3. 位于半像素坐标的边线把覆盖率集中到一个像素，得到一个 197。
4. 相同 Rect 和 Paint 仅因小数平移不同而产生不同的可见宽度，形成截图中的问题。

## 4 修复方案

### 4.1 在矩形描边顶点生成前吸附中心线

修改 AAAngularStrokeRectsVertexProvider::getVertices，在生成 outSide、outSideAssist 和 inSide 之前处理 Rect。仅当以下前提同时成立时执行吸附：

- Stroke::width > 0，排除显式零宽度 hairline。
- 当前类已经保证抗锯齿类型为 AAType::Coverage，且只处理 Miter 和 Bevel join。
- Matrix::isScaleTranslate() 返回 true，矩阵接口见 include/tgfx/core/Matrix.h:238。
- 至少一个设备轴满足 Stroke::width * scale < 1；scale 取 Matrix::getAxisScales() 对应分量的绝对值。
- 矩阵可以求逆，以保证吸附后的设备矩形能换算回局部坐标；矩阵求逆接口见 include/tgfx/core/Matrix.h:716。

两个轴分别判断和吸附。只有 x 方向不足 1 像素时，只调整左右中心线；只有 y 方向不足 1 像素时，只调整上下中心线，避免改变另一轴已经正常的描边。

设原始局部矩形为 rect，原始矩阵为 viewMatrix，设备矩形为 deviceRect。计算过程为：

```text
deviceRect = viewMatrix.mapRect(rect)

仅对缩放后描边宽度不足 1 像素的轴执行：
snappedLeft   = floor(deviceRect.left) + 0.5
snappedRight  = floor(deviceRect.right) + 0.5
snappedTop    = floor(deviceRect.top) + 0.5
snappedBottom = floor(deviceRect.bottom) + 0.5

snappedRect = inverse(viewMatrix).mapRect(snappedDeviceRect)
```

Matrix::mapRect 的接口位于 include/tgfx/core/Matrix.h:863。未参与吸附的坐标保持原值。顶点生成继续使用原 viewMatrix，因此 snappedRect 映射回设备空间后，参与吸附的中心线全部位于 n + 0.5。

### 4.2 同步换算 UV 坐标

存在 UV 坐标时，几何矩形和 UV 矩形必须一起调整，避免 Shader 仍按未吸附几何求值。设原始局部矩形为 rect，原始 UV 矩形为 uvRect，吸附后的局部矩形为 snappedRect。uvRect 优先取 uvRects[i]；当不同 viewMatrix 要求生成 UV 但没有显式 UV 矩形时，uvRect 取原始 rect，避免访问空数组。原始 Rect 非空，以下比例使用原始尺寸计算：

```text
uvScaleX = uvRect.width() / rect.width()
uvScaleY = uvRect.height() / rect.height()

snappedUVRect.left =
    uvRect.left + (snappedRect.left - rect.left) * uvScaleX
snappedUVRect.right =
    uvRect.left + (snappedRect.right - rect.left) * uvScaleX
snappedUVRect.top =
    uvRect.top + (snappedRect.top - rect.top) * uvScaleY
snappedUVRect.bottom =
    uvRect.top + (snappedRect.bottom - rect.top) * uvScaleY
```

后续 outUV、inUV、assistUV 和退化内轮廓的 UV 中心都从 snappedUVRect 计算，不再直接使用 uvRects[i] 中未吸附的中心。没有 UV 坐标时不执行这部分计算。

### 4.3 复用现有描边覆盖率与连接处理

吸附只替换参与顶点生成的 Rect 和 UV Rect，以下内容保持不变：

- Stroke 原始宽度以及 halfWidth。
- padding、inset、outset 和 innerCoverage 的计算公式。
- Miter、Bevel 的连接几何以及退化内轮廓处理。
- RectRecord 中的原始矩阵和颜色。

outSide、outSideAssist、inSide 改用 snappedRect；UV 派生矩形改用 snappedUVRect。这样不改变描边颜色和目标宽度语义，只消除中心线处于不同设备像素相位时的覆盖率分配差异。

复现用例修复后的四个左边线应得到相同的五像素覆盖强度，单个中心像素约为 197。每个像素的量化结果由既有公式决定，测试不以硬编码 197 作为跨后端唯一预期。

## 5 影响范围

| 绘制场景 | 修复后的行为 |
|---|---|
| 正宽度、AA、Miter 或 Bevel 的矩形描边，矩阵只含缩放和平移，至少一轴不足 1 设备像素 | 对应轴中心线吸附到像素中心，视觉像素轮廓统一 |
| 上述矩形描边，但两个轴均达到 1 设备像素 | 保持现有几何与覆盖率 |
| 零宽度 hairline 矩形 | 保持现有行为，不参与本次吸附 |
| 非 AA 矩形描边 | 保持现有行为，仍由 NonAA 顶点生成器处理 |
| Round join 矩形描边 | 保持现有行为，仍由 Round 顶点生成器处理 |
| 含旋转、斜切或透视的矩形描边 | 保持现有几何，不执行缩放平移专用吸附 |
| 带 Shader 且进入目标分支的矩形描边 | 几何和 UV 同步吸附，保持二者的局部仿射关系 |
| 经 RRect 分发最终进入 drawRect 的直角矩形 | 与直接 drawRect 相同；仍使用圆角专用路径的 RRect 不受影响 |

目标分支中的每条被吸附中心线最多移动 0.5 设备像素。独立吸附两条相对中心线可能使矩形宽度或高度最多变化 1 设备像素，这是统一亚像素描边轮廓所需的几何量化。

## 6 验证计划

### 6.1 修复前后复现对照

保留 StrokeTest.ScaledUnitStrokeRectConsistency 的当前输入和读取方式。修复前已确认第 2、4 个矩形与第 1 个矩形不一致：第 1、3 个矩形为两个 99，第 2、4 个矩形为一个 197。修复后四个左边线的五像素覆盖强度必须逐项相等。

在同一用例中补充右边线、上边线和下边线的对应比较，覆盖两个设备轴。各矩形同一方向的边线必须具有一致轮廓；右边线和下边线同样以各自描边所在像素为采样中心，避免把合法的半像素吸附误判为位置错误。该测试使用 readPixels 断言，不新增截图基准。

### 6.2 UV 同步验证

新增 StrokeTest.ScaledUnitStrokeRectShaderUV，使用从局部 x = 0 到 x = 1 的红蓝线性渐变绘制两个仅小数平移不同的矩形。第一个左边线吸附后位于局部 x = 0.79365，断言中心像素的蓝色分量大于红色分量；第二个左边线保持在局部 x = 0，断言红色分量大于蓝色分量。该对照可以区分同步换算 UV 与仅移动几何，覆盖轮廓由第 6.1 节的四边用例验证。

### 6.3 既有路径回归

运行完整 StrokeTest，重点核对以下既有用例的输出不应变化：

- StrokeTest.HairlineRectDrawOp：覆盖零宽度和多种 LineJoin。
- StrokeTest.HairlineRectDrawOpWithAA：覆盖零宽度 AA、旋转矩形及多种 LineJoin。
- StrokeTest.ExtremelyThinStrokePath 和 StrokeTest.ExtremelyThinStrokePathIdentityMatrix：覆盖通用 Path 的亚像素描边，确认未改变通用 hairline 路径。

同时运行完整 CanvasTest，检查既有正宽度矩形描边和缩放场景。若既有测试出现回归，停止继续修改并重新核对分支条件；不通过调整既有预期或缩窄测试输入掩盖回归。

编译和目标测试使用项目规定流程：

```bash
./codeformat.sh 2>/dev/null; true
cmake -G Ninja -DTGFX_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Debug -B cmake-build-debug
cmake --build cmake-build-debug --target TGFXFullTest_OpenGL
./cmake-build-debug/TGFXFullTest_OpenGL --gtest_filter=StrokeTest.ScaledUnitStrokeRectConsistency
```

## 7 实现步骤

| 顺序 | 文件 | 修改内容 |
|---|---|---|
| 1 | src/gpu/RectsVertexProvider.cpp | 在 AAAngularStrokeRectsVertexProvider::getVertices 中按轴识别正宽度亚像素描边，将设备中心线吸附到像素中心后换算回局部 Rect |
| 2 | src/gpu/RectsVertexProvider.cpp | 无显式 UV 矩形时使用局部 Rect，按吸附位移同步换算 UV Rect，后续几何、UV 和退化中心统一使用吸附结果，保持既有覆盖率公式不变 |
| 3 | test/src/StrokeTest.cpp | 保留现有左边线复现断言，补充其余三边对照和 Shader UV 用例 |
| 4 | test/src/StrokeTest.cpp 及相关既有测试 | 按第 6 章执行修复前后对照与既有路径回归，不直接接受任何非预期截图基准变化 |

## 8 参考资料

- 问题截图：同一界面在 63% 和 142% 画布缩放下的四个按钮矩形描边对照。
- 复现测试：test/src/StrokeTest.cpp:205，StrokeTest.ScaledUnitStrokeRectConsistency；UV 用例位于同文件第 255 行。
- 矩形入口：src/core/Canvas.cpp:265，Canvas::drawRect。
- 矩形批次入口：src/gpu/OpsCompositor.cpp:143，OpsCompositor::fillRect。
- 目标顶点生成器：src/gpu/RectsVertexProvider.cpp:285，AAAngularStrokeRectsVertexProvider::getVertices。
- 原始 Rect 使用位置：src/gpu/RectsVertexProvider.cpp:306；亚像素覆盖率公式位于同文件第 391 行。
- 矩阵接口：include/tgfx/core/Matrix.h:238、第 716 行和第 863 行，分别提供缩放平移判断、求逆和矩形映射。
