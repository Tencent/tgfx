# 图层变形

当前只保留**矢量路径变形**。先把源路径映射到目标位置，再用变形后的路径构造文字并绘制填充和描边。高度拉伸、宽度拉伸和透视使用矩阵，其余五种预设使用双三次贝塞尔曲面。代码位于测试目录，尚未向 TGFX 的 `Layer` 增加变形接口。

继续开发时可直接阅读[矢量路径实现](#5-矢量路径实现)、[文本构建与变形](#6-文本构建与变形)和[验证与接续](#7-验证与接续)。换机后可先查看[交接截图](#交接截图)和[新会话接续说明](#75-新会话接续说明)。

## 1 目标与范围

设计工具需要让文字、矩形和矢量图形在变形后仍可编辑。下表区分原始交互需求与本轮实际覆盖的范围。

| 目标 | 当前进展 |
| --- | --- |
| 拖动四角做透视或斜切 | 图层已有矩阵绘制能力。测试中的 `Perspective` 只控制左右两侧的缩短程度，任意四角求矩阵和拖拽交互仍由调用方处理。 |
| 应用预设并连续调整参数 | `WarpPreset` 接受浮点参数。两张预览图分别展示 8 种预设的 5 档强度。 |
| 让内容、子图层和样式一起变形，并可选择滤镜顺序 | 当前只处理路径和字形位置。预览在变形之后应用填充和外描边。整棵图层树和滤镜顺序尚未接入。 |
| 先做预设变形，再做四角透视 | 单个 `WarpTransform` 表示一个预设。预设与独立四角变换的组合尚未验证。 |
| 内容可编辑，修改后保留变形设置 | 测试保留源数据，每次从源数据生成结果。编辑状态、撤销和变形参数持久化留给调用方。 |
| 放大后仍能清晰绘制 | 普通字形保留矢量轮廓。拟合容差使用路径局部单位，放大后可能看见近似误差。 |
| 映射局部坐标，用于轮廓和点击判断 | 已提供 `mapPoint()` 和 `mapPath()`。尚未实现逆映射，也未修改图层的点击测试。 |

## 2 方案选择

### 2.1 在绘制前变形路径

| 方案 | 处理对象 | 视觉效果与代价 | 决定 |
| --- | --- | --- | --- |
| 先光栅化，再按纹理网格变形 | 合成后的图像，可以包含子图层、样式和前序滤镜结果 | 局部放大会放大纹理像素。需要处理采样倍率、输入裁剪和网格边界。 | 移除本分支的变形滤镜及专用测试。 |
| 映射源路径，再绘制 | 可取得轮廓的路径和字形 | 可直接绘制矢量轮廓并在变形后描边。需要重建曲线，彩色字形单独处理。 | 用于当前段落和单字预览。 |

本次改动移除了 `MeshDeformationFilter`、`MeshDeformationImageFilter`、对应的滤镜枚举、旧的 `PresetDeformation.h` 和网格变形测试。通用的 `Mesh`、`Canvas::drawMesh()` 与图层滤镜仍可使用。旧方案中为变形滤镜设计的额外参数和倍率接口不再需要。独立的滤镜输入边界修复继续保留，见[阴影回归](#73-阴影回归)。

### 2.2 按映射类型选择实现

[Layer](../src/layers/Layer.cpp) 支持 `setMatrix()` 和 `setMatrix3D()`。二维射影变换可以由 Core 的 3 × 3 `Matrix` 表达。图层内部使用的 4 × 4 `Matrix3D` 和下文的 **4 × 4 曲面控制点**分别表示变换矩阵和 16 个几何点。

透视映射包含齐次除法。若用一张普通双三次曲面插值强透视，采样点之间可能出现局部翻折。直接使用射影矩阵可以保留透视关系，也无需给曲面增加有理权重。非线性预设共用一套曲面求值逻辑。两类映射都通过 `WarpTransform` 提供给调用方，路径处理根据线段、曲线和映射类型选择是否拟合。

## 3 参考设计

本节保留前期调研记录。产品、原型和第三方实现仅供设计对照，其中的本机路径和实验文件不参与 TGFX 构建。当前实现以第 5、6 节和仓库代码为准。

### 3.1 HTML Demo

Demo 是单文件交互原型（`transform-tool-demo.html`），全部变形在 JavaScript 中计算，用 Canvas 2D 逐三角形绘制。

#### 3.1.1 概要

Demo 把手动投影与预设变形统一为对象框归一化坐标上的映射合成 Hq(Wp(u,v))：预设映射 Wp 先作用于 (u,v)，四角单应 Hq 后作用于结果。对象内容先绘制成纹理，映射只在 41 × 17 个网格顶点上求值，每个网格单元拆成两个三角形，三角形内部由 `tri()` 解出的局部仿射映射完成纹理绘制，即顶点处精确、内部仿射逼近。

```text
对象属性（x, y, w, h、deltas、warp.type / warp.params）
        │
        ▼
textureOf()  paintLocal 只画内容 → 离屏纹理（不含投影、模糊）
        │
        ▼
computeGeom()  网格顶点 = Hq(Wp(u,v))，41 × 17
        │  先预设映射后四角投影，仅在顶点处精确
        ▼
drawObjTo()  每单元 2 个三角形，tri() 解局部仿射
        │  顶点处一致，内部由浏览器 drawImage 插值采样
        ▼
drawObj()  有投影 / 模糊时：先画到离屏 layer，
        │  再对完整图像加效果后合成到主画布
        │  效果跟随变形后外形，效果参数本身不弯曲
        ▼
主画布（1280 个三角形拼成的变形结果）
```


#### 3.1.2 数据结构

每个对象保存 `x, y, w, h`（对象框），`deltas` 保存左上、右上、右下、左下四个角相对对象框角点的世界坐标偏移，`warp.type` 与 `warp.params` 保存预设类型与各类型的参数。参数在界面上取 -100～100 的整数，计算时除以 100。

#### 3.1.3 四角投影

`quadOf()` 把对象框四角加上 `deltas` 得到目标四边形 q（`:777`）。`homo(q)` 求单位正方形到 q 的单应映射（homography，即带透视除法的 3×3 矩阵映射）（`:781`）：

```text
dx1 = x1 − x2,  dx2 = x3 − x2,  dx3 = x0 − x1 + x2 − x3（dy1、dy2、dy3 同理）
若 dx3、dy3 都为零：g = h = 0
否则：det = dx1·dy2 − dx2·dy1
      g = (dx3·dy2 − dx2·dy3) / det
      h = (dx1·dy3 − dx3·dy1) / det
a = x1 − x0 + g·x1,  b = x3 − x0 + h·x3,  c = x0
d = y1 − y0 + g·y1,  e = y3 − y0 + h·y3,  f = y0
(u, v) → ((a·u + b·v + c) / w, (d·u + e·v + f) / w)，w = g·u + h·v + 1
```

其中 (x0, y0)～(x3, y3) 依次是 q 的左上、右上、右下、左下角。拖动边中点时，Demo 把鼠标位移投影到原始边方向后同时加到该边两个端点上，形成斜切；按住 Option 时不做投影。`isConvex()` 用相邻边叉积拒绝非凸或接近退化的四边形（`:834`）。

#### 3.1.4 预设映射

`warpFn()` 返回对象框归一化坐标 (u, v) ∈ [0, 1]² 上的映射 Wp（`:793`）。记 s 为强度参数，ar = w / h：

| 模板 | 映射 |
|---|---|
| 高度拉伸 | u′ = u，v′ = 0.5 + (v − 0.5)·(1 + s) |
| 宽度拉伸 | u′ = 0.5 + (u − 0.5)·(1 + s)，v′ = v |
| 弯曲 | f = 1 − (2u − 1)²；u′ = u，v′ = v − 0.22·s·ar·f |
| 高度挤压 | f = 1 − (2u − 1)²；u′ = u，v′ = 0.5 + (v − 0.5)·(1 − 0.62·s·f) |
| 流动 | u′ = u，v′ = v + 0.075·s·ar·sin(2πu) |
| 扇形 | A = s·π，R = max(w / \|A\|, 1.45·h)；A > 0 时 θ = (u − 0.5)·A，r = R − v·h，u′ = (w/2 + r·sinθ) / w，v′ = (R − r·cosθ) / h；A < 0 时 θ = (u − 0.5)·(−A)，r = R + v·h，u′ = (w/2 + r·sinθ) / w，v′ = (r·cosθ − R) / h；\|A\| < 0.001 时不变形 |
| 透视 | δ = min(0.92, 1.3·\|s\|)，m = 1 + t（t 为"高度"参数）；s ≥ 0 时 q = [(0,0), (1,δ/2), (1,1−δ/2), (0,1)]，否则 q = [(0,δ/2), (1,0), (1,1), (0,1−δ/2)]；(a, b) = homo(q)(u, v)，u′ = a，v′ = 0.5 + (b − 0.5)·m |

弯曲与高度挤压中的 f 在对象框左右两端为 0、中间为 1。各模板的默认参数（强度 30～50，扇形角度 39）只是界面初始值。

#### 3.1.5 纹理

变形路径中，`textureOf()` 把对象框范围内的内容画到离屏 Canvas，倍率为 min(4, 设备像素比 × 画布缩放 × 1.6)，边长超过 4096 时按比例缩小（`:918`）。投影与模糊效果在变形绘制完成后才施加（`drawObj()`），所以投影跟随变形后的外形，但投影偏移本身不被弯曲。

纹理生成与使用流程：

```text
对象属性 o
  │
  ▼
textureOf(o)：计算 s2、tw、th 与缓存 key
  │
  ├─ 缓存命中：取得已有离屏 Canvas
  │
  └─ 缓存未命中：创建 tw × th 的离屏 Canvas
                  scale(s2, s2) → paintLocal(x, o)
                  只绘制未变形内容，然后写入缓存
  │
  ▼
返回 {c, s}
  │
  ▼
t.c 作为逐三角形 drawImage() 的源纹理
```

#### 3.1.6 合成与网格

`computeGeom()` 在 41 × 17 个网格顶点上计算 Hq(Wp(i/40, j/16))，Hq 为 `homo(quadOf(o))`，即先预设映射、后四角投影（`:818`、`:820`）。每个网格单元拆成两个三角形，`tri()` 由三对纹理坐标与屏幕坐标解出仿射系数，裁剪到三角形后绘制纹理（`:929`）；三角形从重心向外扩 0.7 像素以遮住相邻三角形之间的缝隙。网格外圈顶点组成的轮廓 `boundary` 同时用于绘制绿色轮廓和点击判断（`:1464`）。

调用链与数据流：

```text
quadOf(o) → homo(q) = Hq          warpFn(o) = Wp
                      \            /
        网格点 (i/40, j/16)，i = 0～40，j = 0～16
        pts[k] = Hq(Wp(u, v))                     computeGeom()  :820
                      │
        41 × 17 = 697 个顶点，640 个单元，1280 个三角形
                      │
        drawObjTo()：pts 转为屏幕坐标 sp            :951
        纹理坐标 u = i/40·tw, v = j/16·th（不变形）
                      │
        每单元两个三角形 → tri()                    :929
          由三对"纹理点 ↔ 屏幕点"解出 6 个仿射系数
          clip() → transform() → drawImage()
```

**tri() 与 computeGeom() 的衔接：** `tri()` 自身不做变形映射，但它求解时使用的三个目标点就是 `computeGeom()` 输出的变形后顶点。三对对应点给出六个方程，唯一确定一个仿射矩阵，因此该矩阵在三个顶点处与 Hq(Wp) 严格一致，三角形内部则是线性插值逼近。变形只在网格顶点处精确，非线性预设与单应投影在单元内部的误差由网格密度控制；若整个映射是仿射的，一个三角形即可精确表达。

**与浏览器的分工：** `tri()` 只建立"纹理 → 屏幕"的仿射对应，逐像素回溯源纹理坐标并取样的工作由浏览器在 `drawImage()` 内部完成，Demo 没有显式的像素循环。每个三角形各执行一次 `save + clip + transform + drawImage + restore`，共 1280 次裁剪绘制调用；逐三角形 `clip()` 的抗锯齿会在相邻三角形间留下缝隙，因此三角形从重心外扩 0.7 像素互相遮盖。`isIdentity()` 判定无变形时不进入网格路径，直接按原始属性绘制（`:817`）。

**固定网格的局限：** 网格密度不随对象尺寸、模板类型或变形程度变化。对象越大，单元边长越大，轮廓的分段直线与真实曲线之间的间隙随单元尺寸平方增长；变形越强，位移的二阶变化越大，间隙同样放大。相邻单元对纹理的仿射拉伸方向不同，内部内容在单元边界处还可能出现方向突变。因此放大画布、增大对象或提高变形强度后，轮廓可能显露出折线段。按曲率自适应细分可以作为改进方向，Demo 未实现。

### 3.2 CSS Transform

#### 3.2.1 概要

CSS 用"整个元素共用一个矩阵"表达变形：仿射与透视都归结为矩阵乘法，透视多出一步齐次 w 除法。应用不需要生成网格或逐点映射，矩阵之外的非线性变形无法表达。

```text
matrix() / matrix3d()
        │
        ▼
TransformOperations::Apply()  合成 gfx::Transform
        │
        ▼
gfx::Transform::MapPointInternal()
        │  仿射直接映射，透视映射后除以齐次 w
        ▼
元素局部坐标 → 变形后坐标
        │  整个元素共用同一矩阵，不生成网格
        ▼
仿射与四角投影（不能表达随位置变化的非线性映射）
```

CSS Transforms Level 2 的 `matrix3d()` 接受 4×4 齐次矩阵，映射点后除以 w 回到二维坐标，可以表达任意四角投影；Chromium 中该路径为 `TransformOperations::Apply()` 合成 `gfx::Transform`，`gfx::Transform::MapPointInternal()` 在映射点时做 w 除法（`ui/gfx/geometry/transform.cc:1022`）。CSS 不提供四角拖动交互，应用需要自己由四角解出矩阵；一个元素只有一个矩阵，无法表达弯曲、流动、扇形这类随位置变化的映射。

### 3.3 Photoshop 变形

Photoshop 的变形命令（编辑 > 变换 > 变形）在对象框上提供 15 种预设，以及可拖动控制点、可拆分的变形网格。本节内容按来源分四类：字段名来自主程序中的字符串；曲面模型与控制点公式来自在本机 Photoshop 2026 上的实测；手动拖拽算法来自 Adobe 专利，是否用于 Photoshop 2026 尚未验证；拆分网格的结构来自第三方 PSD 解析器的描述，未经实测。

#### 3.3.1 概要

本节讨论 Photoshop 的“编辑 > 变换 > 变形”（Warp），不将其与“自由变换”（Free Transform）混称。自由变换对图层或选区整体施加缩放、旋转、斜切、透视等操作；Warp 通过控制网格描述随位置变化的形状。对未拆分的 Warp，各预设只是用不同公式生成 4 × 4 个控制点，变形结果可以表示为一个由这些控制点决定的双三次 Bezier 曲面片。
三次 Bezier 曲线由 4 个控制点 P0～P3 和一个参数 t ∈ [0,1] 决定，Bernstein 基函数给出各控制点的权重：

```text
Bk(t) = C(3, k)·t^k·(1 − t)^(3 − k)，k = 0～3    // C(3, k) 为组合数
P(t)  = Σk Pk·Bk(t)
```

双三次 Bezier 曲面把这个结构扩展到 u、v ∈ [0,1] 两个参数方向，控制点 Pji 排成 4 × 4 网格，其中 j 为行、i 为列：

```text
S(u, v) = Σj Σi Pji·Bi(u)·Bj(v)，i, j = 0～3
```

固定 v、改变 u 时得到一条沿 u 方向的三次 Bezier 曲线，固定 u 时同理。因此“双三次”指两个参数方向都使用三次 Bezier 的 Bernstein 基函数，而不是 x、y 坐标分别只随一个参数变化；x(u,v) 与 y(u,v) 都按上式对全部控制点的对应分量加权求值。

曲面只保证经过四个角控制点，其余控制点通过加权影响曲面形状，可能位于 (u,v) ∈ [0,1]² 对应的有限区域之外。例如三次曲线的中点为 P(0.5) = (P0 + 3P1 + 3P2 + P3) / 8，而不是 P1 或 P2。

形状图层的锚点按曲面参数（对象框归一化坐标）精确映射，变形后仍是矢量路径，不做逐像素网格光栅化。形状图层不是单独的蒙版图层，而是由填充内容与矢量蒙版组成；路径编辑修改的是其中的矢量蒙版，不改变填充内容或形状图层类型：

```text
形状图层
├── 填充内容：纯色 / 渐变 / 图案
└── 矢量蒙版：锚点 + 三次 Bezier 路径段 + 方向手柄
                       │
                       ▼
             限定填充内容的显示区域
```

```text
预设类型与强度：warpStyle + warpValue
扭曲：warpPerspective + warpPerspectiveOther
朝向：warpRotate
                        │
                        ▼
        初始曲面控制点 Pji（4 × 4）
                        │  预设公式已实测
                        │  三者的应用顺序与完整组合逻辑暂未验证
                        │
            ┌───────────┴────────────┐
            ▼                        ▼
        未手动拖拽                手动拖拽【专利候选】
        保留当前曲面控制点        抓取点反查曲面参数 (u,v)
            │                        │  与预设的衔接尚未实测
            │                        ▼
            │                响应函数计算曲线上点的位移
            │                        │
            │                        ▼
            │                反解并更新当前曲面控制点 Pji
            │                （直接调整当前曲面，不另建位移曲面）
            │                        │
            └───────────┬────────────┘
                        ▼
S(u,v) = Σj Σi Pji·Bi(u)·Bj(v)
        │  内容点按对象框归一化坐标 (u,v) 代入
        ▼
得到内容点变形后的目标位置
        │
        ├─────────────────────┐
        ▼                     ▼
形状图层【已实测】           像素最终渲染【未知】
路径锚点精确映射             曲面片如何光栅化尚未确认
生成变形后的矢量蒙版
```

#### 3.3.2 数据结构

预设变形的参数是 `warpStyle`（预设类型）、`warpValue`（选项栏的弯曲，取值 -100～100）、`warpPerspective` 与 `warpPerspectiveOther`（水平扭曲与垂直扭曲，取值 -100～100）、`warpRotate`（预设朝向，水平或竖直）。自定义网格与拆分网格相关的字段有 `customEnvelopeWarp`、`meshPoints`、`uOrder`、`vOrder`、`quiltWarp`、`quiltSliceX`、`quiltSliceY`、`deformNumRows`、`deformNumCols`。以上字段名均出现在主程序的字符串中。下文记 ph = warpPerspective / 100，pv = warpPerspectiveOther / 100。

#### 3.3.3 曲面模型

预设变形的结果是一个双三次 Bezier 曲面片（bicubic Bezier patch），由 4 × 4 个控制点 Pji 决定（j 为行、i 为列）。坐标原点取在对象框左上角，y 轴向下，对象框宽 W、高 H，未变形时 Pji = (i·W/3, j·H/3)：

```text
Bk(t)   = C(3, k)·t^k·(1 − t)^(3 − k)，k = 0～3        // 三次 Bernstein 基函数
S(u, v) = Σj Σi Bj(v)·Bi(u)·Pji，i, j = 0～3          // 对象框归一化坐标 (u, v) 处的内容点变形后的位置
```

实测方式：在对象框内放一个 13 × 13 等距点阵的形状图层，用脚本对图层执行变形后读回矢量蒙版的锚点坐标，再用最小二乘法以这 169 个点拟合 16 个控制点。测量配置为：对象框尺寸 600 × 300、300 × 600、400 × 400；b 是选项栏“弯曲”值 warpValue 归一化后的强度，即 b = warpValue / 100，b = 0 表示不弯曲，15 种预设各取 b = −1、−0.5、0.25、0.5、1，得到 75 组；另独立测量 8 组扭曲与竖向朝向的组合，不与上述 5 个 b 交叉组合。每种尺寸 75 + 8 = 83 组，三种尺寸共 249 组，最大拟合残差小于 1e−11 px。因此变形结果恰好是单个双三次 Bezier 曲面片，且内容点的曲面参数就是它在对象框中的归一化坐标。形状图层变形后仍是矢量路径，锚点按 S 精确映射。

#### 3.3.4 预设控制点

各预设只是用不同的方式生成 16 个控制点。按下列公式计算的控制点，与 249 组拟合结果的最大偏差为 0.003 px。

圆弧类预设由三次曲线近似的圆弧构成。圆心为 c、半径为 r、关于过 c 的竖直线对称、半角为 α 的圆弧，近似为一段三次曲线：两个端点取在圆弧端点上，两个内控制点从各自端点出发，沿切线朝另一端移动 κ·r，κ = 4/3·tan(α/2)。记 E(y0, β) 为过 (0, y0)、(W, y0) 两点、半角 α = |β|·π/2、半径 r = W / (2·sin α) 的这种圆弧，β > 0 时向上（−y）凸出，β < 0 时向下凸出；β = 0 时为直线段，控制点取三等分点。

```text
warpArc（扇形）         α = |b|·π/2，r_base = W / (2·sin α)
                        b > 0：四行是圆心同为 c = (W/2, H + r_base·cos α)、半角同为 α、向上凸出的圆弧，
                               第 j 行半径为 r_base + H·(1 − j/3)，第 3 行过对象框下边两角
                        b < 0：取 |b| 的结果关于对象框水平中线做镜像
warpArch（拱形）        第 0 行为 E(0, b)，第 j 行为第 0 行整体下移 j·H/3
warpBulge（凸起）       第 0 行为 E(0, b)，第 3 行为 E(H, −b)，第 1、2 行在两者之间按 j/3 线性插值
warpArcLower（下弧）    第 0 行不变，第 3 行为 E(H, −b)，第 1、2 行线性插值
warpArcUpper（上弧）    第 3 行不变，第 0 行为 E(0, b)，第 1、2 行线性插值
warpShellLower（贝壳）  用 warpArc 在弯曲为 −b 时的控制点替换第 3 行全部控制点与第 2 行两端的控制点，其余不变
warpShellUpper（花冠）  用 warpArc 在弯曲为 b 时的控制点替换第 0 行全部控制点与第 1 行两端的控制点，其余不变
```

**warpArc 计算示例：** 对 (x,y,w,h) = (0,50,100,200) 的矩形取 b = 0.5，即 warpValue = 50。以下把对象框局部坐标的公式加上矩形左上角 (0,50)，得到矩形所在坐标系中的控制点；这是一组按上述公式计算的数值示例，不是新增实测：

```text
α      = 0.5·π/2 = π/4 = 45°
r_base = 100 / (2·sin 45°) ≈ 70.710678
κ      = 4/3·tan(45°/2) ≈ 0.552285
c      = (0 + 100/2, 50 + 200 + r_base·cos 45°) = (50,300)
rj     = r_base + 200·(1 − j/3)，j = 0～3
       ≈ [270.710678, 204.044011, 137.377345, 70.710678]
```

对半径为 rj 的第 j 行，左右端点 L、R 与两个内控制点 C1、C2 为：

```text
L  = c + (−rj·sin α, −rj·cos α)
R  = c + ( rj·sin α, −rj·cos α)
C1 = L + κ·rj·(cos α, −sin α)
C2 = R − κ·rj·(cos α,  sin α)
```

代入四行半径，得到 16 个控制点；下表数值保留三位小数，实际计算不取整：

| 行 j | Pj0 = L | Pj1 = C1 | Pj2 = C2 | Pj3 = R |
|---|---|---|---|---|
| 0 | (−141.421, 108.579) | (−35.702, 2.860) | (135.702, 2.860) | (241.421, 108.579) |
| 1 | (−94.281, 155.719) | (−14.597, 76.035) | (114.597, 76.035) | (194.281, 155.719) |
| 2 | (−47.140, 202.860) | (6.509, 149.210) | (93.491, 149.210) | (147.140, 202.860) |
| 3 | (0.000, 250.000) | (27.614, 222.386) | (72.386, 222.386) | (100.000, 250.000) |

最后一行的两个端点 P30 = (0,250)、P33 = (100,250) 分别是原矩形的左下角和右下角，与“第 3 行过对象框下边两角”一致。

位移类预设在未变形控制点上叠加偏移 ΔPji，偏移与 b 成正比，与对象框宽高比无关。下表中 x 分量乘 b·W、y 分量乘 b·H，未列出的控制点不动：

```text
warpFlag（旗帜）     所有行：第 1、2 列 Δy = −2、2
warpWave（波浪）     第 1、2 行：第 1、2 列 Δy = 4/3、−4/3
warpFish（鱼形）     第 0～3 行的第 1、2 列 Δy 依次为 (−2, 2)、(−2/3, 2/3)、(2/3, −2/3)、(2, −2)
warpRise（增加）     所有行：第 0、1 列 Δy = 2
warpFisheye（鱼眼）  P11、P12、P21、P22 的 (Δx, Δy) 依次为 (−2/3, −2/3)、(2/3, −2/3)、(−2/3, 2/3)、(2/3, 2/3)
warpInflate（膨胀）  第 1、2 行：第 0～3 列 Δx = −1/3、−1/9、1/9、1/3
                     第 1、2 列：第 0～3 行 Δy = −1/3、−1/9、1/9、1/3
warpSqueeze（挤压）  Δx 与 warpInflate 相反，Δy 与 warpInflate 相同
```

warpTwist（扭转）只移动内部 4 个控制点，记 a = |b|：b > 0 时 P11、P12、P22、P21 依次偏移 (a·W, 0)、(0, a·H)、(−a·W, 0)、(0, −a·H)；b < 0 时 P11、P12、P22、P21 依次偏移 (0, a·H)、(−a·W, 0)、(0, −a·H)、(a·W, 0)。

#### 3.3.5 水平与垂直扭曲

扭曲量以未变形控制点 (x, y) = (i·W/3, j·H/3) 为基准计算，其中 i、j = 0～3。单独启用扭曲时，下式的 (x′,y′) 就是输出控制点；与预设同时启用时，两种已测组合仍使用下式得到的扭曲结果，但施加方式不同：

```text
y′ = H/2 + (y − H/2)·(1 + ph·(2x/W − 1))
x′ = W/2 + (x − W/2)·(1 + pv·(2y′/H − 1))     // 使用已经过水平扭曲的 y′
```

b = 0 时实测了 (ph, pv) = (0.5, 0)、(0, 0.5)、(−0.3, 0.4) 三组，在三种对象框尺寸下与上式的偏差不超过 0.003 px。扭曲与预设同时存在时只实测了两种组合：

- warpWave（b = 0.5、pv = 0.3）：记未变形控制点为 P0，上式输出为 D(P0) = (x′,y′)，最终控制点为 P_final = D(P0) + ΔPji，即直接叠加扭曲后的控制点与 warpWave 的预设位移。
- warpArc（b = 0.5、ph = 0.3）：纵向位移 δy = y′ − y 仍由上式得到，但不直接加到圆弧控制点的 y 坐标上，而是沿圆心方向施加：P_final = c + (P_arc − c)·(rj − δy) / rj。P_arc 是 warpArc 生成的圆弧控制点，c 是共同圆心，rj 是第 j 行圆弧半径。

其他预设与扭曲的组合方式未实测，不能判断它们是否使用相同的扭曲结果及如何施加。

#### 3.3.6 竖向朝向

warpRotate 为竖直时，按宽 H、高 W 的对象框计算控制点，再把控制点矩阵行列互换，并交换每个控制点的 x、y 分量。warpTwist 的结果与朝向无关。实测了 warpArc、warpWave、warpTwist 在 b = 0.5 时的竖向朝向。

#### 3.3.7 手动拖拽

Adobe 专利 [US 6,911,980 B1](https://patents.google.com/patent/US6911980B1/en) 描述了一种曲面直接操控算法，可作为分析当前实现的候选模型，不能直接视为 Photoshop 2026 的已确认行为。

该算法先把抓取点反查为曲面参数 (u,v)，再在两个参数方向分别执行曲线拖拽。对参数 t 处的三次曲线，记拖拽位移为 d，响应函数 Rk(t) 决定四个曲线上点 C(k/3) 的位移：

```text
ΔC(k/3) = d·Rk(t)，k = 0～3
C(k/3)  = Σi Bi(k/3)·Pi，i = 0～3
```

由变化后的四个 C 点反解控制点 Pi，再统一缩放各控制点位移，使 C(t) 的位移等于 d。曲面拖拽先更新 v 对应的等参数曲线，再把该曲线各控制点的位移作为对应列曲线在 v 处的拖拽位移，重复同一计算。

与 ΔPi = d·Bi(t) / Σi Bi(t)² 的直接权重分配相比，响应函数可以固定部分边界点。按专利的响应函数，t 位于中间三分之一时 C(0)、C(1) 不动；在 (u,v) = (0.5,0.5) 处拖拽曲面时，外圈 12 个控制点不动，内部 4 个控制点各移动 16/9·d。该数值是专利算法的计算结果，不是 Photoshop 2026 实测值。

#### 3.3.8 拆分网格与渲染

第三方 PSD 解析器 photocraft 的问题报告描述：拆分后的网格保存在 `quiltWarp` 中，每个方向的控制点数为 3n + 1（n 为该方向的曲面片数），`quiltSliceX`、`quiltSliceY` 给出曲面片的分界位置，即由多个双三次 Bezier 曲面片拼接而成。这些描述未经实测：按 `customEnvelopeWarp` 构造 16 个 `meshPoints` 的描述符执行变形后，路径没有变化，自定义网格描述符的格式没有测通。Photoshop 把曲面片绘制成像素的方式未知。

### 3.4 稿定设计

稿定设计的变形只作用于特效文字（`effectText`）元素。

#### 3.4.1 概要

稿定把整体变形分派给文字引擎 wasm 中的两类算法：弯曲类按极坐标做精确圆弧映射，其余预设按稀疏控制网格（控制点数量较少）做自由变形（free-form deformation，FFD），作用对象都是字形路径命令，不使用纹理网格进行变形。由于只移动控制点，直线与曲线需要额外的修正步骤补偿映射误差。

```text
整体变形 deformation.type
        │
        ▼
CreateWarpTextElement()  →  type-tool wasm
        │
        ├─ bend.rs：archCurve / bendVertical   极坐标圆弧映射
        └─ ffd.rs：其余整体变形                控制网格 + Bernstein / 线性基
        │
        ▼
CurveTransform::transformPath(CPathCommands*)  变换路径控制点
        │
        ▼
曲线修正（直线转二次曲线、修正连接点与控制点）
        │
        ▼
glyphPath → ctx.fill() / stroke()；否则 fillText() / strokeText()
        │  变形在路径阶段完成，随后绘入离屏 Canvas
（导出 PSD 时仅 archCurve 映射为 Photoshop warp，其余栅格化为图片）
```

#### 3.4.2 数据模型

变形参数保存在元素的 `deformation` 字段中：

```text
deformation: { enable, type, intensities: [...], isFollowTangent, randomSeed }
```

`intensities` 依次对应界面上的各个滑块，取值范围由预设表逐项给出（例如 `archCurve` 的强度取 -100～100，`bend` 的角度取 -100～100）。预设分两类：

| 类别 | type | 行为 |
|---|---|---|
| 路径排版 | `horizontalCurvedRotate-byWord`、`ellipse-byWord`、`triangle-byWord`、`rectangular-byWord`、`pentagon-byWord`、`heart-byWord` 等 | 每个字形整体平移、旋转后排列在一条曲线上，字形本身不变形；`isFollowTangent` 决定字形是否随曲线切线旋转 |
| 整体变形 | `bend`、`archCurve`、`concaveCurve`、`bulbCurve`、`upperArchCurve`、`lowerArchCurve`、`flagCurve`、`skew`、`trapezoid`、`lowerTrapezoid`、`topTrapezoid`、`horizontalTrapezoid`、`bevel`、`upperRoof`、`lowerRoof`、`angledProjection`、`foldedCorner`、`lateralStretching`、`verticalStretching` | 对整段文字的字形轮廓做非线性映射 |

#### 3.4.3 执行位置

前端 JS 调用 `CreateWarpTextElement(options, { type, intensities, isFollowTangent, randomSeed, ... })` 创建变形文字元素。type-tool 文字引擎 wasm 的字符串保留了 C++ 与 Rust 两侧的路径处理信息，但函数名已剥离：C++ 部分含 Skia 与 `text_new::WarpTextElement`，可辨认的变形入口为 `text::CurveTransform::transformPath(CPathCommands*)`，作用对象是路径命令；Rust 部分保留 `src/transform/bend.rs`、`src/transform/ffd.rs` 以及路径排版使用的 `src/curve/{ellipse,polygon,rect,heart,cubic,custom}.rs` 等源码文件名。

预设到模块的对应关系只能根据字符串的相邻关系推断：`ffd.rs` 旁排列的类型名是 `flagCurve`、`concaveCurve`、`upperArchCurve`、`lowerArchCurve`、`bulbCurve`、梯形类、屋顶类与拉伸类，不含 `archCurve`；`bend.rs` 旁排列的是 `archCurve` 与 `bendVertical`。据此推断 2D 的弯曲与拱形由 `bend.rs` 处理，其余整体变形由 FFD 处理；`skew` 不在这两处的类型名中。

#### 3.4.4 弯曲

稿定（厦门）科技 2020 年申请的专利 CN111444673 描述了一种极坐标路径映射，现行代码是否仍采用该算法未知。文字包围盒为 ABCD，A、D 两角固定，AB 绕 A、CD 绕 D 各旋转 θ（用户输入的弯曲角度），两边延长后交于 O；AD 弯成以 O 为圆心、半径为 R_AO 的圆弧。对未变形的路径控制点 X，记 a 为 X 到包围盒中线的有符号距离，b 为 X 到 AD 的距离：

```text
R  = R_AO − b
α  = 2a / AD · θ                  // AD 为 AD 边的长度
X′ = (Ox + R·sin α, Oy + R·cos α)
```

这是精确的圆弧映射，不用三次曲线近似圆弧。界面上 `bend` 的参数是带 ° 后缀的角度，与 θ 的含义相符。

#### 3.4.5 FFD

其余整体变形使用 FFD，即在包围盒上放一组控制点，按基函数加权求和计算每个点变形后的位置。当前可读取的完整实现位于 3D 文字模块的 JS；引用它是为了分析算法，并不表示这些效果只适用于 3D 文字。该实现的坐标 y 轴向上，`z` 方向两层控制点的位移相同，下文省略 z 方向。2D 文字同样提供这些效果，其引擎保留了 `ffd.rs` 与相关类型名，但是否采用相同的网格与位移系数未知：

```text
(s, t)  = ((x − x0) / XWidth, (y − y0) / YWidth)        // 顶点在包围盒中的归一化坐标
X(s, t) = Σi Σj Ni(s)·Nj(t)·Pij，i = 0～m−1，j = 0～n−1   // 未变形时 Pij 为包围盒上的 m × n 等距网格
Bernstein 基：Ni(s) = C(m−1, i)·s^i·(1 − s)^(m−1−i)
线性基：    Ni(s) = max(0, 1 − |(m−1)·s − i|)
```

未变形时，控制点 Pij⁰ 在包围盒上均匀排列，预设只修改其中部分控制点：

```text
Pij⁰ = (x0 + i·XWidth/(m−1), y0 + j·YWidth/(n−1))
Pij  = Pij⁰ + ΔPij(type, intensity, intensity1, l, w)
```

其中 XWidth、YWidth 为包围盒宽高，l = baseLineHeight，w = maxLineWidth。下表记 r = intensity / 100、q = intensity1 / 100；未提到的控制点保持不变。3D 模块分发的预设如下（分发中没有 `bend`）：

| type | 网格 m × n | 基函数 | 控制点调整 |
|---|---|---|---|
| `archCurve` | 3 × 2 | Bernstein | 中列上下两点的 y 均增加 2r·l |
| `upperArchCurve` | 3 × 2 | Bernstein | 上中点的 y 增加 2r·l |
| `lowerArchCurve` | 3 × 2 | Bernstein | 下中点的 y 减少 2r·l |
| `bulbCurve`、`concaveCurve` | 3 × 2 | Bernstein | 分别取 e = r·l、−r·l，各自在 e > 0 时减半；左右列的下/上点 y 分别加 +e/−e，中列下/上点加 −2e/+2e |
| `flagCurve` | 4 × 2 | Bernstein | 令 e = r·l；第 1 列两点的 y 加 e，第 2、3 列两点的 y 均减 e |
| `skew` | 3 × 2 | 线性 | 令 e = r·l、t = q·w；下排/上排各点的 x 分别减 e/加 e，左右列各点的 y 分别加 t/减 t，中列 y 不变 |
| `lowerTrapezoid` | 3 × 2 | Bernstein | 左右列下端的 y 分别减 r·l/加 r·l；中列按变形后两侧边长比例重新插值；上排各点的 y 再加 q·l |
| `topTrapezoid` | 3 × 2 | Bernstein | 左右列上端的 y 分别减 r·l/加 r·l；中列按变形后两侧边长比例重新插值；上排各点的 y 再加 q·l |
| `horizontalTrapezoid` | 3 × 2 | Bernstein | 左列下/上点的 y 分别减 r·l/2、加 r·l/2，右列相反；中列按变形后两侧边长比例重新插值；上排各点的 y 再加 q·l |
| `trapezoid` | 2 × 3 | Bernstein | 上边左右点的 x 分别加 r·w/2、减 r·w/2，下边相反；中行按变形后两侧边长比例重新插值；中行与上行的 y 再分别加 q·l/2、q·l |
| `bevel`、`upperRoof`、`lowerRoof`、`angledProjection`、`foldedCorner` | 3 × 2 | 线性 | 共用下方的斜面类控制点规则 |
| `lateralStretching` | 2 × 2 | 线性 | 右列两点的 x 均增加 r·w |
| `verticalStretching` | 2 × 2 | 线性 | 上排两点的 y 均增加 r·l |

斜面类预设令 e = r·w、t = q·w，上排三个控制点的 y 依次加 −e、+e、−e，下排三个控制点的 y 依次加 −t、+t、−t。五种类型的 (r,q) 组合分别为：

```text
bevel            (r, q) = ( r,  r)
upperRoof        (r, q) = ( r,  0)
lowerRoof        (r, q) = ( 0, −r)
angledProjection (r, q) = ( r, −r)
foldedCorner     (r, q) = (−r,  r)
```

以 `archCurve` 为例：记 r = intensity / 100，中间一列的上下两个控制点 P10、P11 各上移 2·r·l。二次 Bernstein 基在 s = 0.5 处中间一列的权重为 0.5，所以文字水平中点上移 r·l，r = 1 时恰好上移一个行高。纵向只有两个控制点，基函数在 t 方向是线性的，所以原本竖直的线段变形后仍是直线段。

#### 3.4.6 曲线修正

FFD 只移动路径控制点。直线段移动端点后仍是直线；曲线只移动控制点时，所得形状通常与把原曲线上的每个点都按 FFD 移动后的结果不同，因此稿定额外修正曲线。直接移动控制点得到的仍是有效曲线，修正的目的是减小它与逐点 FFD 结果的差异，并改善相邻曲线段的连接。控制点位移不会等量传到曲线上，因此修正时可能需要让控制点移动得更多。3.3.4 的 Photoshop 圆弧预设也体现了这一关系：内控制点的位移可以大于圆弧中点的目标位移，只是 Photoshop 在构造控制点时直接计入，稿定则在 FFD 后另外修正。稿定 2020 年申请的两篇相关专利描述了以下修正方法，现行代码是否仍采用未知：

- CN111444674：变形前，长度超过单字包围盒宽度 1/3 的直线在中点插入控制点，转成二次曲线；变形后，对相连的两段二次曲线，用两段中间控制点连线的中点替换二者的连接点，使连接处切线连续。
- CN111460761：变形前把所有直线转成以中点为控制点的二次曲线；变形后记 P0′、P1′、P2′ 为二次曲线三个控制点的像，曲线中点 P = 0.5·(P1′ + 0.5·(P0′ + P2′))，新控制点取 P + 2·(P1′ − P)。按这个取法，新曲线的中点落在弦中点到 P1′ 连线的 3/4 处，比直接使用 P1′ 时的 1/2 处更接近 P1′，但不经过 P1′。

#### 3.4.7 渲染与导出

type-tool 在 `deformation.enable = true` 时调用 `CreateWarpTextElement()`，否则调用 `CreateTextElement()`。两种排版结果共用逐字形绘制器：带 `glyphPath` 时调用 `ctx.fill(glyphPath)` 或 `ctx.stroke(glyphPath)`，否则调用 `ctx.fillText()` 或 `ctx.strokeText()`。因此绘制方式由字形是否带路径决定，而不是直接由是否变形决定。两类文字都先绘入离屏 Canvas，再作为纹理显示；变形文字在路径阶段完成变形，变形后的 `glyphPath` 由 wasm 输出这一对应关系未在运行时确认。界面文案注明变形文字不支持文字背景、划重点与列表。导出 PSD 时，`archCurve` 映射为 Photoshop 的 `warp: { style: 'arch', value: intensities[0] }`，其余变形一律把元素栅格化为图片图层。

### 3.5 Figma 插件实现

字形工坊（TypeWarp）是一个 Figma 变形插件，支持参考图驱动与预设模板两种变形来源，输出分矢量与位图两条管线。本节内容来自阅读插件源码，均为实证；数值例子为在 Node 中直接调用其源码函数的计算结果。

#### 3.5.1 概要

插件把变形统一定义为参考矩形归一化坐标上的连续映射 `plan.map`：参考图与预设模板只负责生成这个映射，手动拖拽只修改映射中的曲面控制点。输出时分两条管线——矢量管线把路径离散成点列，逐点映射后以折线重建 SVG；位图管线先把内容光栅化为纹理，在源包围盒上均匀划分三角网格并固定各顶点 UV，变形只作用于网格顶点位置，三角形内部按 UV 插值采样纹理完成绘制。两条管线共用同一映射，因此两种变形来源与两种输出方式可以两两组合。

**矢量管线数据流：**

```text
源 SVG 路径数据 d                                变形状态 LayerState
        │                                             │
        ▼                                             ▼
  samplePath()  按步长离散成点列                  compose()  构造映射 plan.map
        │  点数由步长决定                             │
        ▼                                             │
  outline() → subdivide()  仅描边走这两步             │
        │  生成矩形条与连接块，相邻点距超步长时再插点 │
        │                                             │
        ▼                                             ▼
  transformed()  应用元素矩阵 ───────────────►  pathsToD(paths, plan.map)
                                                     │  逐点映射，拼 M/L/Z
                                                     ▼
                                              render()  重建 <path> 并序列化
                                                     │
                                                     ▼
                                     figma.createNodeFromSvg()   main.js:202
                                                     │
                                                     ▼
                                              Figma 矢量节点（可编辑路径）
```

两路输入在 `pathsToD()` 汇合：点列提供"哪些点"，`plan.map` 回答"每个点去哪"。

**矢量管线调用树：**

```text
解析  TypeWarpVector.parse(svg, bounds, shapeD)                vector.js
        │  targetStep = clamp(max(w,h)/600, .02, .75)           vector.js:13
        └─ walk(el)  遍历每个图形元素
             ├─【填充】
             │    sample(el, m)                                 vector.js:15
             │      └─ E.samplePath(d, targetStep/scale)        engine.js:246
             │    transformed(paths, m)   应用元素矩阵           vector.js:16
             │    count(paths)            累计超 50 万点抛错     vector.js:17
             └─【描边】sample() 同上，得到中心线点列后继续：
                  S.outline(paths, width, options)              stroke.js:17
                    ├─ dashed()       虚线切分（本例无）         stroke.js:5
                    ├─ 每条线段 → 矩形条 [a+n, b+n, b-n, a-n]
                    ├─ 每个转角 → miter 四边形 / bevel 三角形 / 圆
                    └─ 开口端头 → butt 无 / square 外延 / round 圆
                  subdivide(outlines, m)  相邻点距超 step 时插点 vector.js:18
                  transformed() / count()

映射  TypeWarp.compose(bounds, [layer])                        engine.js:223
        ├─ layerMapper(layer, bounds)  →  闭包 plan.map         engine.js:143
        │     ① (x,y) → (u,v)  归一化到参考矩形
        │     ② warpPoint(s, u, v, aspect)                      engine.js:105
        │         └─ case 'arc': θ = b·π·0.95, r = 1/(2sin(θ/2))  :120
        │     ③ surfaceMesh 位移叠加（本例无）
        │     ④ (u,v) → 乘回宽高
        └─ mapBounds(bounds, map)  →  33 × 33 采样求输出包围盒   engine.js:217

重建  TypeWarpVector.render(source, plan, bounds, …)           vector.js:79
        └─ tree(shape)                                          vector.js:84
             │  d = E.pathsToD(n.paths, plan.map)               engine.js:286
             │    填充 <path>: 各子路径写成 M/L/Z
             │    描边 <path>: 矩形条等子路径合并，fill-rule=nonzero
             ├─ paint(n.paint)  渐变参考点 o/a/b 也过 plan.map
             └─ make('path', { d, fill, fill-rule, opacity })
        └─ XMLSerializer.serializeToString(svg)                 vector.js:96
             → 主线程 figma.createNodeFromSvg(msg.svg)          main.js:202
```

**位图管线数据流：**

```text
源 SVG（位图以 <image> 内嵌原始像素，不转路径）    变形状态 LayerState
        │                                              │
        ▼                                              ▼
  createRaster()  解码 + 离屏纹理                 compose() → plan.map
        │  最长边目标 2048，上限 4096                  │
        ▼                                              │
  renderRaster()  生成 (n+1)² 网格顶点               │
        │  n = 64 预览 / 160 最终                      │
        │  位置 = plan.map(源包围盒均匀点) ◄────────────┘
        │  UV   = (i/n, j/n)，保持原纹理坐标
        ▼
  每单元 2 个三角形，Uint16 索引
        │
        ├─ WebGL：a_pos/a_uv → texture2D，一次 drawElements
        └─ 软件：逐三角形重心坐标扫描 + 双线性采样
        ▼
  paintRaster()  参考图外观样式叠加（无参考样式时跳过）
        ▼
  dataBlob()  canvas.toBlob('image/png')
        ▼
  createImage + createRectangle → fills = IMAGE/FILL   main.js:205
        ▼
  Figma 图片填充矩形（不可编辑矢量路径）
```

**位图管线调用树：**

```text
映射  TypeWarp.compose(bounds, layers)  同矢量管线映射段       engine.js:223

位图  createRaster(src)                                          ui.js:239
        ├─ Image.decode()   源 SVG 解码为图像（8 秒超时）
        ├─ textureScale = min(max(4, min(32, 2048/最长边)),
        │                     4096/最长边, √(1600万/面积))        ui.js:245
        └─ drawImage()  →  离屏纹理 canvas

      renderRaster(plan, density, final)                         ui.js:264
        ├─ paintBounds()  输出范围 = 变形后包围盒外扩 0.75 + 样式余量
        ├─ 输出倍率  最长边 ≤ 8192，总像素 GL 3200 万 / 软件 800 万
        ├─ n = final ? 160 : 64                                 ui.js:269
        │    顶点 (n+1)² = 25921（最终），索引 n²·6，Uint16
        │    位置 = plan.map(...)，UV = (i/n, j/n)
        ├─【WebGL】a_pos → gl_Position，a_uv → v_uv
        │           texture2D 采样，LINEAR + CLAMP_TO_EDGE
        │           drawElements(TRIANGLES, …)                  ui.js:276
        └─【软件】逐三角形包围盒扫描，像素中心重心坐标判定
                  双线性插值采样，预乘 alpha 合成                ui.js:277

      paintRaster()  参考样式：渐变 / 剪影投影 / 16 向描边       ui.js:299
      dataBlob(canvas)  →  PNG bytes                            ui.js:598
      buildFrame()  随 payload 发主线程                          ui.js:616
      main.js: createImage → createRectangle → fills IMAGE/FILL  main.js:205
```

位图管线与矢量管线共用同一个 `plan.map`，但没有点列与子路径：被变形的是固定密度的渲染网格顶点，UV 不动，三角形内部靠纹理插值。因此滤镜、蒙版与位图外观都能保留，代价是输出为图片填充矩形，不再有可编辑路径。渲染网格的密度与 33 点参考轮廓、16 个曲面控制点无关，只由预览 / 最终两档决定。

#### 3.5.2 数据模型

每个图层的变形状态保存 `mode`（skew / perspective / distort / warp）、`preset`、`bend`、`quad`、`mesh`、`surfaceMesh` 等字段（`src/engine.js:22`）。预设有弧形、拱形、旗帜、鱼眼等 15 种；自定义模式用 n × n（n 取 4、6、8）控制点的 Bezier 曲面；参考图模式保存 33 点上下轮廓与 16 个控制点的 baseMesh，映射结果为"上下轮廓按 v 插值，再加上可编辑曲面相对 baseMesh 的残差"，使增加控制点不会抹平参考轮廓的局部峰值（`src/engine.js:105` 的 custom 分支）。

#### 3.5.3 矢量安全性检测

目标内容先转成 SVG（文字已转轮廓），`parse()` 把每个图形元素解析成"子路径点列 + 填充规则 + 画笔"的 shape 树（`src/vector.js`）。遇到滤镜、蒙版、混合模式、位图、未转轮廓文字、`<use>` 等内容时标记 `vectorSafe = false` 并记录原因，此时暂停画布同步，不自动转位图，由用户手动选择 PNG 输出（`src/ui.js:150`、`:235`）。

#### 3.5.4 采样规则

步长除以元素矩阵缩放换算到路径本地坐标（`src/vector.js:15`）。`samplePath()` 按命令确定段数，段数确定后不再调整：直线为 ceil(长度 / step)；三次、二次贝塞尔的弧长没有闭式解，用控制多边形边长总和近似弧长（该值不小于真实弧长，段数只会偏多），取 ceil(近似弧长 / step) 段后按参数 t 均匀采样，各段实际长度因此不等，不保证每段都不超过 step；圆弧按圆心角 × 最大半径计算（`src/engine.js:252`、`:271`、`:277`、`:229`）。单条路径超过 25 万点时抛错并引导使用 PNG。

#### 3.5.5 描边轮廓构造

描边不直接变形中心线，先由 `outline()` 转成填充多边形：每条采样线段生成一个向法线两侧各偏移半宽的矩形条；每个转角按 linejoin 补 miter 四边形、bevel 三角形或圆；开口端按 linecap 补方头或圆头。这些多边形以非零环绕（nonzero）规则填充，重叠处不镂空，因此不需要构造整体偏移环，也不处理偏移自交。第二次细分针对轮廓上后来才出现的长边：矩形条沿路径方向的长边已被中心线采样限制在 step 内，但横跨描边宽度的短边长为 width，连接块的边也可能超长，它们在端头、虚线断口与角块外缘处是可见边界，需要同样细分到 step 以内。填充路径没有这类后生长边，不做第二次细分。

#### 3.5.6 输出形式

重建只做纯折线，不做曲线拟合，坐标保留三位小数；同一形状的多个子路径合并进一个 `<path>` 的 `d`，共享画笔与填充规则；渐变的三个定义参考点也经 `plan.map` 重建 `gradientTransform`，使渐变近似跟随变形。不能完整矢量化的内容走 PNG 管线，见概要中的位图管线两图。

#### 3.5.7 误差与数据量

采样段数只由上述步长规则决定，插件不做按误差自适应加密；以下数值是对固定密度输出的事后评估，不属于插件流程。对 100 × 100 矩形应用弧形预设、强度 50 时，上边被采样为 600 段，逐段比较"原线段中点的像"与"像端点弦的中点"，最大偏差约 0.0001 px，折线与真实弧线已不可区分；`d` 中坐标取整到 0.001 引入的量化误差（单点最大约 0.0007 px）反而更大，继续加密采样在该输出精度下没有收益。描边路径的数据量随描边宽度增长：同一矩形描边宽度 20 时，仅上边就产生 600 个矩形条，每个矩形条经细分后为 242 点。

#### 3.5.8 坐标映射

对当前变形层，layerMapper() 接收输入内容包围框中的坐标 (x,y)，包围框左上角为 (ox,oy)，宽 w、高 h，先归一化为：

```text
u = (x - ox) / w
v = (y - oy) / h
```

单层变形时，(u,v) 是未变形图片或 SVG 轮廓中的归一化坐标；多层叠加时，它是当前层输入内容包围框中的归一化坐标，也就是上一层输出的坐标。预设、参考轮廓和可编辑曲面共享这组参数，输出统一记为归一化映射 M(u,v)，最后换算回界面坐标：

```text
output.x = ox + M(u,v).x * w
output.y = oy + M(u,v).y * h
```

**贝塞尔曲面求值：** 对 n × n 控制点 Qji，记 C 为组合数，曲面值为（engine.js:87）：

```text
Bi(t)  = C(n-1, i)·t^i·(1-t)^(n-1-i)，i = 0～n-1
S(u,v) = Σj Σi Bi(u)·Bj(v)·Qji
```

当 Qji = (i/(n-1), j/(n-1)) 时 S(u,v) = (u,v)，称为单位曲面 I。它只表示没有附加位移，不是屏幕上另外显示的一张平面。baseMesh 固定为 4 × 4 控制点，mesh 与 surfaceMesh 支持 4 × 4、6 × 6、8 × 8。

**预设模板：** P(u,v) 是由 preset、bend、horizontal、vertical 与 orientation 直接计算的完整预设映射，E(u,v) 是 surfaceMesh 表示的贝塞尔曲面。surfaceMesh 不存在时取 E = I。最终映射为：

```text
M_preset(u,v) = P(u,v) + E(u,v) - I(u,v)
```

E − I 是用户附加的位移，P 不保存为控制网格。选择预设后即使尚未拖动，屏幕上由 M_preset 绘制的网格也已经弯曲，而此时 E 仍是单位曲面。

**参考图：** referenceProfile.top 与 referenceProfile.bottom 各保存 33 个二维轮廓点，分别在 u 方向分段线性插值得到 T(u) 与 B(u)，上下轮廓再按 v 插值：

```text
R(u,v) = (1-v)·T(u) + v·B(u)
```

记 S_base = Bezier(baseMesh)、S_current = Bezier(mesh)，最终映射为（engine.js:105-115）：

```text
M_reference(u,v) = R(u,v) + S_current(u,v) - S_base(u,v)
```

R 保留 33 点轮廓的局部变化，S_current − S_base 是扭转与用户编辑产生的残差。无扭转且尚未编辑时 S_current = S_base，最终映射退化为 R；有扭转时，初始 mesh 已在 baseMesh 上叠加控制点位移，因此初始残差可以非零。

**baseMesh 的构造：** createPiecewiseLayer() 先根据提取模型与参考参数生成上下各 33 点，再分别拟合为三次贝塞尔曲线（reference-geometry.js:601-611）。fitCurve() 在 u_k = k/32 处最小化曲线与采样点的平方误差，并加入 0.015 系数的二阶差分限制，避免控制点振荡；x、y 分量分别求解（reference-geometry.js:553-559）。拟合是近似过程，曲线不保证经过全部 33 点，原始点列仍由 referenceProfile 保留。

记上、下拟合曲线的 4 个控制点分别为 Ui、Li，baseMesh 的第 j 行、第 i 列控制点 Qji 由对应控制点线性插值得到：

```text
Qji = (1 - j/3)·Ui + (j/3)·Li，i,j = 0～3
```

因此第一行是 Ui，最后一行是 Li，中间两行依次取 1/3 与 2/3 的下控制点权重。代入双三次曲面求值式后，baseMesh 等价于上下两条拟合曲线之间的线性过渡：

```text
S_base(u,v) = (1-v)·C_top(u) + v·C_bottom(u)
```

每一行的 4 个控制点共同定义一条 u 方向的三次贝塞尔曲线，每一列同理；4 × 4 控制点表示一张连续曲面，不是 9 张独立曲面。

#### 3.5.9 预设映射

warpPoint() 直接计算 15 种非自定义预设的映射，不把预设保存为控制网格（engine.js:105）。下列公式从 p = (u,v) 开始，w、h 为当前参考矩形的宽和高，公共参数为：

```text
b      = bend / 100
x      = 2u − 1
y      = 2v − 1
arch   = 1 − x²
aspect = w / h
a      = 0.3·b·aspect
```

各预设对 p 的修改如下；+= 与 −= 表示在上一步得到的坐标分量上继续叠加位移：

```text
arc（弧形）
  |b| < 0.00001 时保留 p = (u,v)，随后仍执行统一扭曲
  |b| ≥ 0.00001 时：
    theta  = b·π·0.95
    r      = 1 / (2·sin(theta/2))
    t      = (u − 0.5)·theta
    radial = r − (v − 0.5)/aspect
    p.x = 0.5 + radial·sin(t)
    p.y = 0.5 + aspect·(r·cos(theta/2) − radial·cos(t))

arcLower（下弧形）   p.y += a·arch·v
arcUpper（上弧形）   p.y −= a·arch·(1 − v)
arch（拱形）         p.y −= a·arch

bulge（凸出）
  p.x = 0.5 + (u − 0.5)·(1 + 0.25·b·(1 − y²))
  p.y = 0.5 + (v − 0.5)·(1 + 0.85·b·arch)

shellLower（下壳）
  p.x  = 0.5 + (u − 0.5)·(1 + 0.45·b·v)
  p.y += a·arch·v²

shellUpper（上壳）
  p.x  = 0.5 + (u − 0.5)·(1 + 0.45·b·(1 − v))
  p.y −= a·arch·(1 − v)²

flag（旗帜）         p.y += 0.6·a·sin(2πu)
wave（波浪）         p.y += 0.55·a·sin(2πu + 0.9·(v − 0.5))

fish（鱼形）
  p.y  = 0.5 + (v − 0.5)·(1 + 0.8·b·cos((u − 0.15)·π))
  p.x += 0.08·b·sin(πu)·(1 − y²)

rise（上升）         p.y −= 0.5·b·aspect·(u − 0.5)

fisheye（鱼眼）
  f = 1 + 0.9·b·(1 − min(1, (x² + y²)/2))
  p.x = 0.5 + (u − 0.5)·f
  p.y = 0.5 + (v − 0.5)·f

inflate（膨胀）
  p.x += 0.17·b·sin(πu)·x·(1 − y²)
  p.y += 0.45·b·sin(πv)·y·arch

squeeze（挤压）
  p.x = 0.5 + (u − 0.5)·(1 − 0.6·b·(1 − y²))
  p.y = 0.5 + (v − 0.5)·(1 + 0.5·b·arch)

twist（扭转）
  angle = 0.7·b·π·(1 − min(1, (x² + y²)/2))
  cx = (u − 0.5)·aspect
  cy = v − 0.5
  p.x = 0.5 + (cx·cos(angle) − cy·sin(angle))/aspect
  p.y = 0.5 + cx·sin(angle) + cy·cos(angle)
```

预设公式得到 p 后，warpPoint() 统一叠加 horizontal 与 vertical 扭曲，返回 q：

```text
dx = p.x − 0.5
dy = p.y − 0.5
q.x = 0.5 + dx·(1 + (horizontal/100)·dy·1.2)
q.y = 0.5 + dy·(1 + (vertical/100)·dx·1.2)
```

以上 q 是水平朝向的结果。orientation 为 vertical 时，layerMapper() 改用 (v,u) 与 1/aspect 调用同一个 warpPoint()，再交换返回点的 x、y 分量；surfaceMesh 的附加位移仍按原来的 (u,v) 求值，并在这一步之后叠加（engine.js:143）。

#### 3.5.10 变形曲面控制点调整

**可见网格与抓取点：** drawOverlay() 使用 layerMapper() 构造的最终映射 M 绘制网格外框与网格线，所以可见九宫格表示叠加后的结果，不是 surfaceMesh 或 mesh 的独立求值结果（ui.js:382-390）。自定义与参考图模式还额外绘制 mesh 的虚线控制框和控制点手柄（ui.js:393-400）；预设模式不显示 surfaceMesh 的控制点。

**从屏幕点反查参数：** 拖动最终曲面内部或边缘时，screenPoint() 先用覆盖层变换矩阵的逆矩阵，把鼠标像素坐标换算为界面坐标 p（ui.js:405）。surfacePointAt() 再对最终映射求逆，寻找满足下式的 (u,v)（ui.js:461，engine.js:182-217）：

```text
F(u,v) = (ox + M(u,v).x·w, oy + M(u,v).y·h) = p
```

该逆映射没有统一闭式解，实现先在参数域取 21 × 21 个采样点，选择离 p 最近的 12 个作为初值，再分别进行最多 24 次数值修正；每步根据映射的局部变化量求解二维修正量，把结果限制在 [0,1]²，并只接受误差减小的候选。最终误差不超过约 2 个屏幕像素时才确认抓取。得到的 drag.uv 在整次拖动中固定不变，所有相关曲面都用它求值，不需要分别对 surfaceMesh 与 mesh 求逆。

**屏幕位移：** pointermove 用同一次拖动开始时的逆变换矩阵计算当前界面点，并换算为归一化位移（ui.js:470-476）：

```text
dx = (当前点.x - 按下点.x) / w
dy = (当前点.y - 按下点.y) / h
```

(u,v) 决定拖动原始内容中的哪个点，(dx,dy) 决定该点的最终显示位置要移动多少；它不是参数坐标的改变量 (du,dv)。按住 Shift 时位移乘以 0.15。

**按权重更新控制点：** 曲面内部拖动进入 dragSurface()，预设模式修改 surfaceMesh，不存在时先创建单位网格；自定义与参考图模式修改 mesh（engine.js:162-180）。记抓取的 (u,v) 处控制点 Qji 的权重与总平方和为：

```text
wji  = Bi(u)·Bj(v)
norm = Σji wji²
```

令目标位移 d = (dx,dy)，各控制点的更新量为：

```text
ΔQji = d·wji / norm
Qji_new = Qji_old + ΔQji
```

未触发限幅时，这个更新使可编辑曲面恰好在抓取点移动 d：

```text
ΔS(u,v) = Σji wji·ΔQji
        = d·(Σji wji²) / norm
        = d
```

因此预设中的 E 或参考图中的 S_current 在抓取点增加 d 后，最终映射 M 也在该点增加 d。所有权重非零的控制点都会移动，权重越大移动越多，其他位置则随 Bernstein 基函数平滑变化。若更新会使控制点超出 [-1.25,2.25]，实现计算统一的 fraction，同时缩小全部控制点的两个位移分量，避免逐点截断改变拖动方向。

直接拖动自定义或参考图模式的 mesh 控制点手柄时不需要对 M 求逆，手柄索引已经指定控制点；实现只更新该点的坐标，不调用上述权重分配。界面实际还使用 centeredDrag() 做最多 7 次数值修正，补偿变形范围变化引起的预览重新居中，使抓取点或手柄在修正后的预览中仍跟随鼠标（ui.js:413-419、440-456）。

### 3.6 Spine

Spine 是游戏工业的 2D 骨骼动画工具，本节讨论其纹理网格变形。本节内容来自官方文档（[网格附件](https://eu.esotericsoftware.com/spine-meshes)、[权重](https://esotericsoftware.com/spine-weights/)），均为实证。

#### 3.6.1 概要

纹理网格决定像素如何跟随，顶点位置可以由变形关键帧直接指定，也可以由骨骼权重计算，变形计算全部发生在顶点层面，绘制仍按三角形纹理采样。

```text
图片纹理 + 网格顶点 / 边 / 三角形     骨骼变换 Mi + 顶点权重 wi
        │                                      │
        ▼                                      ▼
网格附件                               v′ = Σ wi·Mi·v
        │                                      │
        └──────────────────┬───────────────────┘
                           ▼
                    更新网格顶点位置
                           │  顶点可记录变形关键帧，也可由骨骼权重驱动
                           ▼
                    按原纹理坐标绘制三角形
                           │  自重叠时调整三角形绘制顺序
                           ▼
                    变形后的纹理图像
```

#### 3.6.2 网格附件

网格附件是带图片纹理的多边形，多边形在图片内部定义，顶点与边决定移动顶点时图片如何变形。网格顶点位置可以在动画中记录变形关键帧（deform keys），直接改变网格形状，不需要通过骨骼变换矩阵。也可以围绕图片特征手动添加顶点和边来控制变形。多边形还可以排除图片中不需要渲染的部分以节省开销。

#### 3.6.3 权重

顶点绑定到若干骨骼后，骨骼变换时顶点自动跟随，官方文档指出这套机制的别名是线性混合蒙皮（linear blend skinning，LBS）、多矩阵蒙皮或骨架子空间变形，即 v′ = Σ wᵢ·Mᵢ·v，wᵢ 为顶点相对第 i 根骨骼的权重，Mᵢ 为该骨骼的变换。首次绑定时自动计算权重，之后可手动调整或平滑。

#### 3.6.4 绘制细节

网格自重叠时通过调整三角形绘制顺序解决前后关系；边缘平滑依赖多重采样抗锯齿（MSAA），纹理边缘需要预留透明像素供过滤采样。

### 3.7 Rive

Rive 是实时矢量动画工具，同一产品中并存矢量与位图两条变形管线。本节内容来自官方文档（[Meshes](https://rivecn.com/docs/Editor/Manipulating%20Shapes/Meshes)、[Bones](https://help.rive.app/editor/manipulating-shapes/bones)），均为实证。

#### 3.7.1 概要

在本节讨论的骨骼绑定路径中，位图与矢量共用骨骼权重驱动，差别只在变形对象：位图变形作用于三角化网格的顶点，矢量变形作用于路径顶点与贝塞尔手柄。

```text
                         骨骼变换 + 顶点权重
                                  │
              ┌───────────────────┴───────────────────┐
              ▼                                       ▼
      位图：轮廓生成三角化网格                 矢量：路径顶点与贝塞尔手柄
              │                                       │
              ▼                                       ▼
      网格顶点按权重移动                        顶点与手柄分别按权重移动
              │                                       │
              ▼                                       ▼
      相连三角形内的像素随网格变形               直接得到变形后的矢量路径
              │                                       │
              ▼                                       ▼
           位图输出                                  矢量输出
```

#### 3.7.2 位图网格

网格由轮廓构建，Rive 按轮廓在图像上生成三角化表面。移动一个顶点只改变与该顶点相连的三角形，三角形内的像素随之变形，不相连的三角形不受影响；组件实例则先画成平面图像再经网格变形。顶点之间可以创建强制边来控制三角剖分。

#### 3.7.3 矢量绑定

矢量路径的顶点与贝塞尔手柄可以分别绑定到骨骼并分配权重，路径直接按权重变形，不经过光栅化。关节附近的顶点通常由相邻两根骨骼共同影响，使弯曲更平滑。

### 3.8 After Effects Puppet

After Effects 的木偶（Puppet）工具针对位图与矢量图层做图钉驱动的变形。本节内容来自官方手册（[CS3 手册第 234 页](https://www.manualslib.com/manual/393293/Adobe-After-Effects-Cs3-Professional.html?page=234)、[Puppet 官方文档](https://helpx.adobe.com/content/help/vn/vi/after-effects/using/animating-puppet-tools.html)）；变形求解算法未公开，相关推断单独标注。

#### 3.8.1 概要

图钉是约束、三角网格是载体、刚性约束求解产生映射，像素随网格变形。

```text
图层轮廓 / alpha 通道                    图钉目标位置 + Starch 局部刚度
        │                                          │
        ▼                                          │
第一个图钉触发内容区域三角剖分                      │
        │                                          │
        ▼                                          │
内容三角网格 ◄─────────────────────────────────────┘
        │
        ▼
尽可能保持整体刚性的约束求解
        │  图钉拖动网格，未拖动区域连带运动；具体算法未公开
        ▼
网格顶点移动 → 像素随网格变形
```

#### 3.8.2 网格生成

打下第一个图钉时，按图层轮廓或 alpha 通道自动把内容区域三角剖分成网格，网格与像素关联，像素随网格移动。

#### 3.8.3 变形求解

移动图钉时网格在"尽可能保持整体刚性"（keeping the overall mesh as rigid as possible）的约束下改变形状，使未拖动区域产生自然的连带运动；Starch 参数控制局部刚度。这一表述与尽可能刚性（as-rigid-as-possible，ARAP）类变形算法的设计目标一致，是否采用该类算法为推断。

### 3.9 Illustrator 封套扭曲

Illustrator 的封套扭曲（Envelope Distort）把对象装入封套后变形，本节关注保持矢量可编辑性的路径对象。本节内容来自[官方文档](https://helpx.adobe.com/in_hi/illustrator/desktop/manage-objects/reshape-transform-objects/distort-objects-with-envelopes.html)；封套的映射公式未公开，相关推断单独标注。

#### 3.9.1 概要

封套是变形参数的载体，内容按封套映射变形且保持矢量，原对象与封套可以分别编辑。

```text
原始矢量对象       预设形状 / 指定行列的网格 / 上层物件
        │                         │
        │                         ▼
        │                    建立封套
        │                         │  锚点与手柄可继续调整
        └────────────┬────────────┘
                     ▼
              内容按封套映射变形
                     │  映射公式未公开
                     ▼
              变形后的矢量对象
                     │
        ┌────────────┴────────────┐
        ▼                         ▼
  单独编辑原始对象            单独修改或删除封套
```

#### 3.9.2 三种入口

以弯曲制作（预设形状）、以网格制作（指定行列数的矩形网格）、以上层物件制作（以另一个对象的形状作为封套）。封套建立后可以直接拖动封套的锚点与手柄调整变形。

#### 3.9.3 可编辑性

应用封套后原始矢量对象仍可单独编辑，封套本身也可修改或删除，路径内容保留矢量形式。封套网格的映射公式未公开，与 Photoshop 的双三次 Bezier 曲面同族为推断。

### 3.10 Skia 网格绘制原语

Skia 不直接提供本需求中的预设变形，但提供了承载变形的网格绘制原语。本节内容来自本地源码，均为实证。

#### 3.10.1 概要

SkVertices 提供固定格式的顶点数据与绘制入口，不含变形映射；SkMesh 的自定义顶点属性进一步允许把映射计算下放到着色器。

```text
                         调用方提供变形映射与输入数据
                                      │
              ┌───────────────────────┴────────────────────────┐
              ▼                                                ▼
SkVertices：预先计算顶点位置                         SkMesh：自定义顶点属性
位置 / 纹理坐标 / 颜色 / 索引                         SkMesh + SkMeshSpecification
              │                                                │
              ▼                                                ▼
SkVertices → SkCanvas::drawVertices                  顶点程序可在着色器中求值映射
              │                                                │
              └───────────────────────┬────────────────────────┘
                                      ▼
                         三角形绘制、纹理采样与光栅化
```

以下用同一个正弦弯曲映射对比两种执行方式。设 image 为输入图片，输入网格顶点的原始位置为 p = (x,y)，纹理坐标也取 (x,y)，变形定义为：

```text
Warp(x,y) = (x, y + amplitude·sin(π·x / width))
```

**Skia：CPU 先计算变形后的顶点**

```cpp
for (size_t i = 0; i < input.size(); ++i) {
    const auto p = input[i];
    positions[i] = {p.x(), p.y() + amplitude * sin(SK_ScalarPI * p.x() / width)};
    texCoords[i] = p;  // Texture coordinates remain unchanged.
}

auto vertices = SkVertices::MakeCopy(SkVertices::kTriangles_VertexMode,
                                    positions.size(), positions.data(), texCoords.data(),
                                    nullptr, indices.size(), indices.data());

SkPaint paint;
paint.setShader(image->makeShader(SkSamplingOptions(SkFilterMode::kLinear)));
canvas->drawVertices(vertices.get(), SkBlendMode::kModulate, paint);
```

顶点缓冲区保存的是已经变形的位置。amplitude 改变时，需要重新计算并上传顶点位置。

**SkMesh：顶点程序计算变形位置**

顶点缓冲区只需保存原始位置 src，SkMeshSpecification 的属性与 varying 定义为：

```cpp
using Attribute = SkMeshSpecification::Attribute;
using Varying = SkMeshSpecification::Varying;

Attribute attributes[] = {
    {Attribute::Type::kFloat2, 0, SkString{"src"}},
};
Varying varyings[] = {
    {Varying::Type::kFloat2, SkString{"uv"}},
};
```

**顶点程序 kVS 执行变形：**

```glsl
uniform float amplitude;
uniform float width;

Varyings main(const in Attributes attributes) {
    Varyings varyings;
    varyings.uv = attributes.src;
    varyings.position = float2(
        attributes.src.x,
        attributes.src.y + amplitude * sin(3.14159265 * attributes.src.x / width)
    );
    return varyings;
}
```

**片元程序 kFS 返回原始坐标，让 SkPaint 中的图像 Shader 仍按原位置取样：**

```glsl
float2 main(const in Varyings varyings) {
    return varyings.uv;
}
```

varyings.position 是变形后的绘制位置，uv 是插值后的原图采样坐标。使用上述 kVS、kFS，设原始网格覆盖 width × height 的矩形，则规格、数据缓冲区与网格对象的构造和绘制如下：

```cpp
auto [spec, error] = SkMeshSpecification::Make(
    attributes, sizeof(SkPoint), varyings, SkString(kVS), SkString(kFS));

auto uniforms = SkData::MakeUninitialized(spec->uniformSize());
auto* uniformBytes = static_cast<uint8_t*>(uniforms->writable_data());
const auto* amplitudeInfo = spec->findUniform("amplitude");
const auto* widthInfo = spec->findUniform("width");
std::memcpy(uniformBytes + amplitudeInfo->offset, &amplitude, sizeof(amplitude));
std::memcpy(uniformBytes + widthInfo->offset, &width, sizeof(width));

auto vertexBuffer = SkMeshes::MakeVertexBuffer(input.data(), input.size() * sizeof(SkPoint));
auto indexBuffer = SkMeshes::MakeIndexBuffer(indices.data(), indices.size() * sizeof(uint16_t));

auto bounds = SkRect::MakeWH(width, height);
bounds.outset(0, std::abs(amplitude));

auto result = SkMesh::MakeIndexed(spec, SkMesh::Mode::kTriangles, std::move(vertexBuffer),
                                 input.size(), 0, std::move(indexBuffer), indices.size(), 0,
                                 std::move(uniforms), {}, bounds);
canvas->drawMesh(result.mesh, nullptr, paint);
```

amplitude 改变时只需更新 uniform 数据并重新创建 SkMesh，顶点与索引缓冲区可以复用，不需要重新计算原始位置。

两种方式最终都提供“变形后的顶点位置 + 不变的纹理坐标 + 三角形索引”。区别在于前者由 CPU 预先计算位置，后者把原始位置和映射参数交给顶点程序，在绘制时计算位置。

#### 3.10.2 顶点数据与绘制

`SkVertices`（`include/core/SkVertices.h:24`）是不可变的顶点集合，包含位置、纹理坐标、颜色与可选的 16 位索引，拓扑支持 triangles、triangle strip 与 triangle fan，由 `SkCanvas::drawVertices` 绘制。它不含任何非线性映射：顶点位置由调用方计算后传入，Skia 只负责按纹理坐标采样与光栅化。`SkMesh` 与 `SkMeshSpecification`（`include/core/SkMesh.h:65`）进一步允许自定义顶点属性以及顶点与片元程序，使变形计算可以放进着色器；该接口需要 GPU 后端或 SkSL 支持。

因此"框架提供顶点 + UV 的网格绘制，应用提供映射"是这类渲染框架的通用分层，tgfx 的 `Mesh` 与 `Canvas::drawMesh()` 处于同一抽象层。

### 3.11 总结

本章的参考实现可以按"变形作用在什么数据上"归成三条路线：

| 路线 | 变形对象 | 代表实现 | 输出 |
|---|---|---|---|
| 纹理三角网格 | 网格顶点位置，UV 不动，像素按插值采样 | HTML Demo、Spine、Rive 位图、After Effects Puppet、Skia 原语、Figma 插件 PNG | 位图 |
| 路径顶点与控制点变换 | 路径锚点、贝塞尔控制点或曲面控制点 | Photoshop、稿定设计、Rive 矢量、Illustrator | 矢量 |
| 密采样折线重建 | 路径离散后的采样点 | Figma 插件（字形工坊） | 矢量 |

预设进入变形的方式也不同：Photoshop 的默认预设生成 4 × 4 曲面控制点；稿定预设移动稀疏 FFD 控制网格，具体规则来自 3D 参考实现；Figma 预设直接计算映射，手动拖拽保存在附加位移曲面中，参考图则保留当前曲面相对基础曲面的残差。

对比时需要分别看变形对象与驱动输入。变形对象可以是纹理网格顶点，也可以是矢量路径顶点与控制点；驱动输入则包括预设公式、四角单应、Bezier 控制网格、骨骼权重、网格变形关键帧和图钉约束求解等。Photoshop Warp 的 Bezier 控制网格用于描述图像或路径的空间形状，Spine 与 Rive 的骨骼权重用于描述动画中顶点如何跟随骨骼，Spine 的网格变形关键帧则直接记录顶点位置。同一驱动输入可以用于不同路线，例如骨骼权重既能驱动纹理网格（Spine）也能驱动矢量路径（Rive）。它们可以比较底层实现管线，但不表示产品功能或交互方式相同。

两条矢量路线的取舍互补：控制点变换保留矢量表达和较少控制点，但可能改变路径段的表示方式；要让曲线准确跟随非线性映射，还需要额外的曲线修正（3.4 的曲线修正专利即为解决这一问题）；密采样折线不需要修正、实现简单，代价是点数随路径长度与描边宽度显著增长（3.5 已量化）。

后续优化可参考：移动最小二乘（moving least squares，MLS，Schaefer et al. 2006）与 ARAP（Igarashi et al. 2005）提供了"拖动任意控制点、其余区域自然跟随"的求解方法，可作为自由拖拽交互的算法储备；骨骼权重是游戏工业验证过的变形驱动方式，若未来需要角色类变形可作为新的输入来源引入，不改变网格绘制层。

## 4 对比分析

| 实现 | 四角透视 | 非线性预设 | 合成顺序 | 内容光栅化倍率 | 网格 | 网格边缘处理 | 变形后轮廓与点击 |
|---|---|---|---|---|---|---|---|
| HTML Demo | 单应映射烘焙进网格顶点 | ✅ | 先预设后投影，烘焙在同一网格 | 设备倍率 × 1.6<br>（上限 4 倍、边长 4096） | 固定 40 × 16 | 三角形外扩 0.7 像素 | 网格外圈多边形 |
| CSS / Chromium | matrix3d 矩阵 | ❌ | — | 浏览器决定 | 无 | — | 浏览器按矩阵处理 |
| Photoshop 变形 | 未实测 | ✅<br>（15 种预设） | 扭曲量以未变形控制点计算；warpWave 直接叠加，warpArc 将纵向位移径向施加<br>（预设、扭曲与朝向的完整组合顺序未验证；与四角透视的先后顺序未实测） | 未知 | 单个双三次 Bezier 曲面片，4 × 4 控制点<br>（拆分网格为多片拼接，未实测） | 未知 | 路径锚点按曲面映射，路径段重建为三次 Bezier<br>（矩形路径结构已实测；点击未实测） |
| Figma 插件（字形工坊） | 四点单应映射 | ✅<br>（15 种解析预设、自定义与参考图变形） | 多步按序组合；预设为 P + E − I，参考图为 R + S_current − S_base | 矢量不光栅化；PNG 按源纹理与输出尺寸上限采样 | 矢量将路径密采样为折线；PNG 预览/最终分别使用 64 × 64、160 × 160 个单元 | 矢量无三角网格；PNG 共享网格顶点 | 预览拖拽使用曲面逆映射；输出为可编辑 SVG 路径或 PNG 图片填充矩形 |
| 稿定设计 | 未发现<br>（梯形类预设由 FFD 实现） | ✅<br>（只作用于特效文字） | — | 路径或 fillText 先绘入离屏 Canvas，再作为纹理显示；PSD 导出除 archCurve 外栅格化 | 无纹理三角网格<br>（弯曲按极坐标映射，其余整体变形使用稀疏 FFD 控制网格；具体网格与系数来自 3D 参考实现，2D 是否相同未知） | — | 变形后的字形路径 |
| TGFX 矢量预览（测试工具） | 矩阵透视预设，未实现任意四角求解 | 5 种曲面预设 | 映射路径和字形位置，再绘制填充与外描边 | 普通字形无需预先光栅化 | 双三次曲面使用 4 × 4 控制点 | 无纹理三角网格 | 可正向映射点和路径，未接入点击测试 |

## 5 矢量路径实现

### 5.1 接口与坐标系

[WarpPreset.h](../test/src/utils/WarpPreset.h) 声明接口，[WarpPreset.cpp](../test/src/utils/WarpPreset.cpp) 实现预设映射与路径拟合。`WarpPresetParams` 包含 `type`、`strength` 和 `extra`，后两项默认均为 0。`bounds` 是变形前的参考矩形，必须与输入点和路径使用同一坐标系。空矩形产生恒等变换。

```cpp
const WarpPresetParams params = {WarpPresetType::Bend, 0.5f};
auto transform = WarpPreset::MakeTransform(bounds, params);
auto mappedPoint = transform.mapPoint(sourcePoint);
auto mappedPath = transform.mapPath(sourcePath);
```

同一段落内的字形共享一个 `WarpTransform`，避免按每个字形的外框重复计算曲面。只处理一条路径时可调用 `WarpPreset::WarpPath(sourcePath, bounds, params)`。两种入口都会返回新路径，保留源路径和填充规则。调整强度时始终从源路径重新计算，避免累积近似误差。

### 5.2 八种预设

下表按预览图从上到下排列。`s` 表示强度，`W`、`H` 是参考矩形的宽高，`u`、`v` 是相对矩形左上角归一化后的横纵坐标。表中描述曲面拟合前的目标形状。

| 预设 | `WarpTransform::Type` | 映射规则 |
| --- | --- | --- |
| `HeightStretch` | `Matrix` | 以矩形中心为原点，纵向缩放 `1 + s` 倍。 |
| `WidthStretch` | `Matrix` | 以矩形中心为原点，横向缩放 `1 + s` 倍。 |
| `Bend` | `Surface` | 沿抛物线弯曲，纵向位移为 `−0.22 × s × W × 4u(1−u)`。 |
| `Arch` | `Surface` | 用三次贝塞尔曲线近似圆弧。每一行沿相同的弧线弯曲，保留行间的纵向偏移。 |
| `HeightSqueeze` | `Surface` | 围绕水平中线缩放，倍率为 `1 − 0.62 × s × 4u(1−u)`。中部和两端的压缩量不同。 |
| `Flow` | `Surface` | 纵向位移为 `0.075 × s × W × sin(2πu)`。 |
| `Fan` | `Surface` | 展开角为 `s × π` 弧度。角度绝对值小于 0.001 弧度时保持原位，否则半径取 `W / abs(s × π)` 与 `1.45 × H` 中的较大值。 |
| `Perspective` | `Matrix` | 正强度缩短右边，负强度缩短左边。`extra` 额外控制纵向倍率，预览使用默认值。 |

`HeightStretch` 和 `WidthStretch` 在 `s = −1` 时有一个方向的缩放为零，轮廓可能退化。预览跳过紧边界为空的结果，并保留对应行列的位置。

### 5.3 透视为何单独走矩阵

设 `d = clamp(1.3 × s, −0.92, 0.92)`，`k = 1 − |d|`。以缩短边的中点为原点，用 `x`、`y` 表示相对该点的局部坐标。透视映射先计算齐次分量 `w`，映射完成后再平移回参考矩形所在的坐标系。

```text
w  = 1 + d × x / W
x′ = k × x / w
y′ = k × (1 + extra) × y / w
```

缩短边的 `w = 1`，对边的 `w = k`。在参考矩形内，`0.08 ≤ w ≤ 1`。横坐标的导数为 `k / w² > 0`，默认 `extra = 0` 时纵向倍率为 `k / w > 0`。因此矩形内的透视映射不会局部翻折。矩形外的点、其他曲面以及拟合出的路径仍需单独评估。

### 5.4 曲面生成与求值

1. `MakeWarpSurface()` 在 `u`、`v` 两个方向各取 `0、1/3、2/3、1`，调用 `WarpNormalizedPoint(bounds, uv, params)` 求 16 个目标采样点。这个重载只处理曲面预设，误传矩阵预设会触发 `DEBUG_ASSERT`。
2. `FitCubicBezier()` 先逐行、再逐列插值，求得 16 个曲面控制点。内部采样点通常与控制点不同。
3. `mapPoint()` 把源点归一化，使用两个方向的三次伯恩斯坦基函数对控制点加权求和，返回目标局部坐标。实现未把 `u`、`v` 截断到 `[0, 1]`，矩形外的点会按曲面外推。

单张曲面会近似 `Flow`、`Fan` 等解析形状。后续细分只能改善路径对该曲面的逼近，无法消除生成曲面时已有的误差。

### 5.5 路径重建与误差判断

无透视的矩阵直接对路径副本调用 `Path::transform()`。其余情况遍历源路径，映射 `Move` 的起点，保留 `Close` 命令和填充规则。透视下直线仍为直线，只需映射端点。曲面下的显式直线段与两类映射下的二次、三次曲线都要重新拟合。`Conic` 先通过 `Path::ConvertConicToQuads(..., 2)` 转成二次曲线，再逐段拟合。

`AppendRecursiveWarpCurve()` 将当前源曲线区间的参数归一化为 `t ∈ [0, 1]`，按以下顺序处理。

1. 在 `0、1/3、2/3、1` 处先求源曲线上的点，再逐点应用 `mapPoint()`。用这四个点插值得到候选三次贝塞尔曲线。
2. 在 `1/6、1/2、5/6` 处，比较候选曲线与源曲线映射结果在相同参数下的欧氏距离。两侧检查点可以发现中点恰好吻合、两端附近仍有偏差的情况。
3. 任一距离大于 **0.5 个路径局部单位**就从中点一分为二。左右子段复用已有的七个采样点。全部通过时写入当前三次曲线。
4. 递归深度达到 **16** 时直接写入当前结果，限制极端输入的细分开销。

这是视觉效果与曲线数量之间的折中。三个检查点只估计当前分段的拟合误差，无法保证整段的最大误差，也不覆盖圆锥曲线转换、预设曲面近似和后续显示缩放。容差不能直接解释成屏幕上的 0.5 像素。

## 6 文本构建与变形

[VectorLayerTest.cpp](../test/src/VectorLayerTest.cpp) 中的辅助函数用于构造固定测试文本。`MakeTextGlyph()`、`MakeTextLine()` 和 `MakeTextParagraph()` 依次构建源数据，两个 `MakeWarpedTextBlob()` 重载分别处理段落和单字。

### 6.1 字形和字体

| 数据结构 | 保存的内容 | 用途 |
| --- | --- | --- |
| `TextGlyph` | `path`、`glyphID`、`position`、`bounds`、`usesEmojiFont` | 保存单个字形的轮廓或字体回退结果，以及放置位置和边界。 |
| `TextLine` | `textBlob`、`bounds`、`width`、`glyphs` | 使用字形前进量计算行宽，使用紧边界测量可见范围，并保留原始行用于绘制。 |
| `TextParagraph` | `bounds`、`emojiFont`、`glyphs`、`contents` | 保存段落参考框、重建文字所需的 Emoji 字体、段落坐标下的字形及未变形的各行内容。 |

`MakeTextGlyph()` 先在 `sourceFont` 中查询字形。查到时提取轮廓，只有查询结果为 0 且 `emojiFont` 能提供字形时，才将 `usesEmojiFont` 设为 `true`。该字段记录实际使用的字体。即便某个码点具有 Emoji 含义，只要文本字体提供字形，仍优先走路径分支。当前按 UTF-8 码点逐个查找，未覆盖复杂排版和多码点组合字形。

`PathTypefaceBuilder` 把普通轮廓注册到路径字体，并返回该字体中的新字形 ID。`MakePathFont()` 使用字号 1，避免对已经缩放过的轮廓再次缩放。`BuildTextBlob()` 把 `usesEmojiFont` 相同的连续字形分为一组（run），写入对应的字形 ID 和位置。每组只检查它实际使用的字体，因此纯 Emoji 内容也可以构建。

两个字体都缺字、取轮廓失败、路径字体注册失败等异常会触发 `DEBUG_ASSERT`。关闭断言的构建仍返回 `std::nullopt` 或 `nullptr`，由调用方处理失败。强度为零和退化后的空轮廓属于预期情形。

### 6.2 段落的两套坐标

`MakeTextLine()` 累加每个字形的前进量，行尾空格也计入行宽。`MakeTextParagraph()` 按最长行居中排版，取各行紧边界的最大高度作为统一行高。内边距为字号的 0.5 倍，行间距为字号的 0.4 倍。各行平移后的紧边界并集构成 `paragraph.bounds`。

同一份行数据生成两种用途不同的表示。每次绘制只使用其中一种，行偏移只应用一次。

- **强度为零**时直接使用 `paragraph.contents`。各行的 `TextBlob` 保留行内坐标，`Text::setPosition()` 设置整行偏移。
- **强度非零**时读取 `paragraph.glyphs`。构建段落时已把行偏移加到字形位置和边界上，并把普通字形路径移到段落坐标。所有字形共享基于 `paragraph.bounds` 创建的变换。重建后的普通字形路径已包含位置，绘制位置设为原点。

### 6.3 单字与 Emoji

`GlyphWarp` 使用字号 100 的字母 `O`。零强度直接用原字体创建的 `TextBlob`，其他强度调用 `MakeWarpedTextBlob(const TextGlyph&, const Font&, const WarpPresetParams&)`，以单字的 `glyph.bounds` 为参考框。普通字形通过 `WarpPreset::WarpPath()` 生成新轮廓。

段落和单字两条路径均支持 Emoji。`WarpEmojiPosition()` 取字形边界中心 `center`，计算 `position + mapPoint(center) − center`。绘制时保留原 Emoji 字体、字形 ID 和字号，仅跟随中心移动。单字预览的固定输入为普通字母，常规截图中的 Emoji 覆盖来自段落用例。

### 6.4 预览布局

`MakeWarpPreviewCell()` 先设置红色外描边和灰色填充，再通过 `layer->getBounds(nullptr, true)` 获取包含外描边和连接处的范围。段落描边宽 2，单字描边宽 10。预览画布采用单位缩放，以上宽度和下述间距均以画布像素计。

`RenderWarpPreviewGrid(context, cells)` 根据每列的最大宽度和每行的最大高度居中放置单元格。行列间距 `CellGap` 与画布四周留白 `Padding` 均为 50。画布尺寸由累积偏移扣除末尾多余的间距、加上外侧留白后向上取整得到。

## 7 验证与接续

### 7.1 同步开发分支

在另一台电脑上，从仓库根目录同步开发分支即可获取矢量实现、测试和本文。若当前工作区有本地改动，先保存这些改动。

```sh
git fetch origin
git switch feature/jasonrjchen_transformation
git pull --ff-only origin feature/jasonrjchen_transformation
```

基准提交 `ea10f4a2d` 包含旧的网格变形滤镜和独立的阴影修复。提交 `e0e21769a` 将变形实现切换为矢量路径，并保留阴影修复。拉取包含该提交的分支后，无需再应用旧补丁。

#### 交接截图

三张对照图和[校验清单](../handoff/layer-warp/SHA256SUMS)位于仓库根目录的 `handoff/layer-warp/`。重新运行测试会写入 `test/out/`，可直接将两处的同名文件对照。换机时可按[交接目录说明](../handoff/README.md)获取技能安装包。

| 对照图 | 重点检查 |
| --- | --- |
| [ParagraphWarp.webp](../handoff/layer-warp/ParagraphWarp.webp) | 多行文字共享段落参考框，Emoji 跟随中心移动且字号不变。 |
| [GlyphWarp.webp](../handoff/layer-warp/GlyphWarp.webp) | 对照中间列的原始字母 `O`，检查透视下的内外轮廓及外描边。 |
| [dropShadow1.webp](../handoff/layer-warp/dropShadow1.webp) | 检查右上方仅绘制水平偏移阴影的图像是否被裁剪。 |

项目使用 Git LFS 管理 WebP 文件。若工作区中只有指针，先在仓库根目录运行 `git lfs pull --include="handoff/layer-warp/**" --exclude=""`，再校验图像。

```sh
(cd handoff/layer-warp && shasum -a 256 -c SHA256SUMS)
```

三项均显示 `OK` 表示本地对照图与交接时的图像一致。下文记录的是此前的测试结果。交接时只核对了历史记录与截图，未重新运行渲染测试或更新正式基准。

### 7.2 预览与复现

在仓库根目录按 [README](../README.md) 准备依赖。测试源码有增删，换机或沿用旧构建目录时先重新配置 CMake。以下为 macOS、Debug、OpenGL 的复现命令。

```sh
cmake -S . -B cmake-build-debug-cr -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DTGFX_BUILD_TESTS=ON -DTGFX_USE_OPENGL=ON -DTGFX_USE_METAL=OFF
cmake --build cmake-build-debug-cr --target TGFXFullTest_OpenGL --parallel
./cmake-build-debug-cr/TGFXFullTest_OpenGL \
  '--gtest_filter=VectorLayerTest.ParagraphWarp:VectorLayerTest.GlyphWarp'
```

两张图均为 8 行 × 5 列。行顺序见[八种预设](#52-八种预设)，列从左到右为 `−1、−0.5、0、0.5、1`。中间列是未变形对照。输出位于 `test/out/VectorLayerTest/`。

| 用例 | 内容 | 最近一次本机输出 | 截图比较 |
| --- | --- | --- | --- |
| `VectorLayerTest.ParagraphWarp` | 字号 20，三行混排文字和 Emoji | `ParagraphWarp.webp`，1918 × 1518 像素 | 缺少同名基准，失败 |
| `VectorLayerTest.GlyphWarp` | 字号 100，单字 `O` | `GlyphWarp.webp`，1087 × 1391 像素 | 缺少同名基准，失败 |

两张图均成功生成，最近一次文本辅助函数重构前后对应文件的 SHA-256 一致。该比较只说明这次重构未改变本机输出。两项 `Baseline::Compare()` 仍然失败，尚未写入或更新基准。跨设备比较时先确认字体、渲染后端和依赖版本一致。

### 7.3 阴影回归

仅绘制有偏移的阴影时，输出范围可能偏离源图。如果用滤镜输出边界裁剪反推得到的输入范围，可能裁掉生成阴影所需的源内容。

[OffscreenRenderer::RenderContent()](../src/layers/OffscreenRenderer.cpp) 通过 `mapOutputBoundsToInput()` 逆序经过滤镜链，将输出裁剪框映射回输入空间。[Layer::computeContentBounds()](../src/layers/Layer.cpp) 将它与滤镜生效前的内容范围求交，再向外取整。样式和滤镜是否计入边界可分别控制。这项修复已在基准提交中，移除变形滤镜时予以保留。

[LayerFilterTest.dropshadowLayerFilter](../test/src/LayerFilterTest.cpp) 包含水平偏移 40、纵向偏移 0、无模糊且只绘制阴影的场景。可单独运行以下命令。

```sh
./cmake-build-debug-cr/TGFXFullTest_OpenGL --gtest_filter=LayerFilterTest.dropshadowLayerFilter
```

上次运行 `LayerFilterTest` 共 20 项，唯一失败项为该用例，缺少 `LayerFilterTest/dropShadow1` 截图基准。输出为 `test/out/LayerFilterTest/dropShadow1.webp`。该回归与矢量预览分别验证。

### 7.4 下一步

1. **确认字体归属，尚未修改。** 目前 `MakeTextParagraph(float fontSize)` 内部创建两种字体。`contents` 中每个 `TextBlob` 的各组字形都已持有绘制时使用的字体。非零强度会从 `glyphs` 重新构建文字，普通字形可从路径生成新字体，Emoji 的字形 ID 仍需要原字体解释，因此 `TextParagraph` 只额外保存了 `emojiFont`。
2. **候选改法。** 参考 `GlyphWarp`，在 `ParagraphWarp` 中创建 `sourceFont` 和 `emojiFont`。将两个字体传入 `MakeTextParagraph()`，从 `sourceFont.getSize()` 读取字号。再把同一个 `emojiFont` 显式传给段落版 `MakeWarpedTextBlob()`，即可移除 `TextParagraph::emojiFont`，也无需遍历 `contents` 寻找字体。若采用该方案，重新运行两项预览并核对混排、纯 Emoji 和零强度对照。
3. **核对截图基准。** 先检查三张输出图和本机基准数据是否完整，确认预期后再决定是否新增基准。预览图仅供对照。
4. **评估正式接入范围。** 若把工具移入正式模块，需先明确源路径与参数的保存位置、任意四角变换的组合、缩放时的容差策略，以及无轮廓内容和点击测试的行为。

### 7.5 新会话接续说明

> 请先读 `designs/layer-warp.md` 第 5 至 7 节，再核对当前分支的 `test/src/utils/WarpPreset.h`、`WarpPreset.cpp` 和 `test/src/VectorLayerTest.cpp`。继续使用矢量路径方案，保留独立的滤镜输入边界修复与阴影回归。先分析 `TextParagraph::emojiFont` 能否移除，比较现有持有方式与调用方显式传参，说明如何保证 Emoji 字形 ID 和字体匹配，以及零强度对照是否受影响。等我确认后再改代码。若实施重构，运行 `ParagraphWarp` 和 `GlyphWarp`，与 `handoff/layer-warp/` 下的截图对照，并单独报告正式基准比较结果。

## 8 参考资料

- 交互原型：`~/Downloads/transform-raw_back/transform-tool-demo.html`，操作说明同目录 `README.txt`，原型分析 `transform-tool-analysis.md`
- 预设需求：https://iwiki.woa.com/p/4057930181
- TGFX 源码见 [WarpPreset 接口](../test/src/utils/WarpPreset.h)、[变形实现](../test/src/utils/WarpPreset.cpp)、[预览测试](../test/src/VectorLayerTest.cpp)和[阴影回归用例](../test/src/LayerFilterTest.cpp)。
- Photoshop：本机 `/Applications/Adobe Photoshop 2026` 主程序字符串与中文资源 `Locales/zh_CN/Support Files/tw10428_Photoshop_zh_CN.dat`；官方帮助 https://helpx.adobe.com/photoshop/desktop/effects-filters/artistic-stylize-filters/reshape-and-distort-images-with-transform-warp.html；photocraft 问题报告 https://github.com/storytold/photocraft/issues/4398
- 稿定设计：编辑器前端 JS（`https://cdn.dancf.com/apps/editor/design/assets/`，变形预设表、FFD 实现与绘制代码）；type-tool 文字引擎 wasm `https://cdn.dancf.com/type-tool/e5384bee3dd062c70f81b97d003facb4.wasm`；专利 CN111444673A（文字弯曲变形）https://patents.google.com/patent/CN111444673A/zh、CN111444674A（FFD 文字变形）https://patents.google.com/patent/CN111444674A/zh、CN111460761A（FFD 后修正曲线）https://patents.google.com/patent/CN111460761A/zh
- Figma 插件（字形工坊 TypeWarp）源码：变形引擎 `src/engine.js`、SVG 解析与重建 `src/vector.js`、描边轮廓 `src/stroke.js`、节点创建 `main.js`
- CSS Transforms Level 2：https://drafts.csswg.org/css-transforms-2/
- Chromium（相对 `/Users/chenjie/Desktop/Develop/chromium/src`）：`third_party/blink/renderer/platform/transforms/transform_operations.h`、`ui/gfx/geometry/transform.cc`
