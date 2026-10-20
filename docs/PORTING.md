# 移植方法与取舍

这份文档说明三件事：**哪些行为与原版逐位一致、哪些是本版自有实现、哪些明确不做**。验收明细在
[ACCEPTANCE.md](ACCEPTANCE.md)（逐文件对照原版 741 个测试），功能台账在 [FEATURES.md](FEATURES.md)，
性能实测在 [PERF.md](PERF.md) 与 [BENCH.md](BENCH.md)（交互帧率基准），外平台首跑与金标准重录步骤在
[CI.md](CI.md)。

## 1. 为什么算法层直接用 Qt

原版的核心是 CoreGraphics + CoreImage 语义写成的：

| 原版 | Qt 6 | 说明 |
|---|---|---|
| `CGPoint/CGRect/CGAffineTransform` | `QPointF/QRectF/QTransform` | 语义一致（y 向下、顺时针角度） |
| `CGContext` 绘制 | `QPainter` | 裁剪、合成模式、重采样齐备 |
| `CGImage` | `QImage` | 支持 RGBA8888 / RGBA64 / 浮点 |
| `CGColorSpace` | `QColorSpace` | 可读写 ICC |
| `NSLock` / `NSSound` / `NSPasteboard` | `QMutex` / `QSoundEffect` / `QClipboard` | 一一对应 |
| `UTType` | `QMimeType` | 一一对应 |

净收益：几何、绘制、色彩、编解码、文本排版（`QTextLayout`）全部拿到成熟实现；并且 Qt 的 raster
绘制引擎是纯软件实现，跨平台结果基本一致（CoreGraphics 不是），这让金标准像素回归反而更好做。

约束（由 `core_purity` 目标强制，当前 **137** 个文件全部通过）：

- `core/` 只许 Qt Core + Qt Gui + C/C++ 标准库；
- 禁止 `QWidget`、`QPixmap`、`QMainWindow`、`QApplication`、Qt QML；
- 禁止 `_WIN32` / `__APPLE__` / `_MSC_VER` / `Q_OS_*` 等平台分支。

## 2. alpha 约定：直通画布 + 预乘绘制

Photoshop 的混合公式定义在**直通（非预乘）**颜色上；QPainter 只在**预乘**表面上工作。本版：

- 文档画布 = `Format_RGBA8888`（直通），只由混合器写入，QPainter 从不直接画它；
- 每个图层画进 `Format_RGBA8888_Premultiplied` 的临时表面（尺寸 = 该层变换后的**包围盒**，不是整张画布）；
- 混合时逐像素 `Cs = c / a` 除回直通颜色，再套公式：

```
αo = αs + αb(1 − αs)
Co = [ αs(1 − αb)·Cs + αs·αb·B(Cb, Cs) + (1 − αs)·αb·Cb ] / αo
```

`B` 是模式本身（24 种，见 `core/Blend.cpp`）。混合在 **sRGB 编码值**上进行，与原作者刻意选择一致
（他在 `SeparableBlend.swift` 里写明：在线性空间做 Color Dodge/Burn 会偏差 25 个色阶）。

「每层只按自身包围盒绘制」不是设计假设而是**实测事实**：`composite cost` 断言 200×200 文档 + 两个
40×40 图层只花 3200 像素；画布外的图层一个像素都不分配。整体成本也有基线：`--stroke` 结束时打印
`composite <像素> in <毫秒>`，demo 工程冷启动为 **2942600 像素**、单次冷合成约 **99 ms**
（≈3.5 M 层像素，约 29 ns/层像素）。这**不是**笔画每帧的代价——平铺笔迹在拖动期间并不重合成
（走图块 + 覆盖层，`rebuildComposite()` 被 `if (!m_tiledStroke)` 挡住），所以该 CLI 测不到
"笔画帧成本"。缓存的现状与实测详见 [PERF.md](PERF.md)：整幅指纹命中时读数为 **0 像素 / 0.0 ms**，
层表面按指纹复用。**检查点现在按"单位"（一次实际绘制调用：单层，或一条剪贴栈连同被剪贴的层；
调整层自成单位）生效**，因此含文件夹、剪贴栈与调整层的文档（如 `samples/Demo.comp`）同样覆盖：
每个单位的指纹是**累计**的，只要变化层所在单位之下的那个累计指纹未变，就从该单位的快照恢复；
`pinnedBelow` 指向被编辑的层，映射到它所属单位，在该单位之前的快照即可复用。测得的平均合成从
约 48.7 ms 降到约 44 ms，`golden_demo` / `golden_scenes` 与新增的"非平铺文档逐像素等同"断言
证明像素未变。**剩余热点已由测量确认为逐层混合**
（`coverageForLayer` / `multiplyAlphaInPlace` 仍按整盒逐像素遍历，`blendPremultiplied` / `adjustLayer`
还是全程 `double`），而不是层绘制。

## 3. 合成语义（对齐原版）

- **顺序**：manifest 扁平数组即自下而上的兄弟顺序；每个文件夹的内容是紧随其后的连续段，
  `resolveOrder()` 先序遍历出绘制顺序。
- **可见性**：自身可见且在全部祖先可见。
- **透明度**：自身 × 所有祖先（文件夹直通）。
- **蒙版**：自身蒙版 × 所有祖先文件夹蒙版 × 剪贴基底覆盖；白显黑隐，8 位灰度。
- **剪贴蒙版**：基底与其连续子层合成到一个表面，子层覆盖再乘基底覆盖；整个栈最后以**基底的混合模式**
  一次性混入，栈的 alpha 保持为基底的 alpha（子层只上色，不增厚边缘）。
- **调整层**：已实现并渲染（12 种，`core/Adjustment*.cpp`），带蒙版与剪贴，`adjustment layer in
  composite` / `adjustment math` 断言。无法识别的类型仍计入 `unsupportedLayers()` 并在状态栏说明，
  **绝不假装渲染正确**。

## 4. 格式保真

- 读 v1–**v16**，写 **v16**（`Project.h: kCurrentVersion = 16`）；`format/version/colorSpace` 严格校验，
  UUID、文件命名、尺寸上限、树结构、参考线规则按原版 `ProjectStore.validate` 复刻。
- 任何"保存内容变化"都必须同时改版本号并记录在本文件与 ACCEPTANCE 中。
- 本版尚不解释的键进入 `passthrough`，保存时原样写回。

## 5. 已经踩到的 Qt 陷阱（都有测试守住）

1. **`QImage::fill(uint)` 在 `Format_RGBA8888` 上按格式自身字节序解释数值**，不是 `QRgb` 的 0xAARRGGBB。
   `fill(qRgba(0,0,255,255))` 会得到**红色**。带 alpha 的直通图必须用 `fill(QColor(...))`。
2. **`QImage::pixel()` 返回格式相关值**，读颜色一律用 `pixelColor()`；混合器内部直接按字节读 scanline。
3. **`QImage::cacheKey()` 会随内容变更而改变**，因此可以用它做"这份像素变了没有"的判据 —— 但任何跨帧
   缓存都必须连带变换/蒙版参数一起做指纹，否则会显示陈旧画面（`core/RawPreview` 即按此实现，并用解码
   计数断言只解码一次）。
4. **`QRectF(p,p)` 是空矩形**，`united()` 会忽略空矩形；`QPainterPath::arcTo` 画弧与预期不符（改用三次贝塞尔）。

前两条的回归测试：`pixel layout`。

## 6. 相机 RAW 的一致性边界

原版的 Camera Raw 不是 Core Image 管线，而是**由 Photoshop 逐项录制出来的查找表** + Swift 层组合 + C 像素过程。
本版的对应关系因此分三类：

### 6.1 原版实测表，原样使用（数值应为同一张表）

曝光、白平衡（色温/色调）、对比度与高光（按画面自身亮度自适应）、白色/黑色、饱和度/自然饱和度、
Calibration 六原色、参数曲线四段、Color Mixer 八色、Color Grading（12 色相 × 3 饱和度表 + Blending 混合
+ 四轮亮度滑杆），以及**光学暗角校正所用的 21 张曝光表**。资产：`assets/rawtables.bin`（763 张表、
17³ × 3 通道、步长 3、按差分压缩），由 `core/RawTables` 载入、组合成 33³ 网格、每像素三线性查表。

### 6.2 原版 C 代码逐行移植

阴影区域的拟合、效果（Texture/Clarity/Dehaze/Glow/Vignette）、颗粒、Optics（去边、镜头暗角、镜头畸变、
色差、profile 组合）、Detail（亮度降噪、颜色降噪、锐化、锐化蒙版预览）。这些在原版里本来就是纯 CPU 过程，
本版与原版**逐过程对应**（函数名、顺序、系数相同）。

### 6.3 本版自有数学（原版依赖 Core Image / Metal，没有 CPU 对应实现）

| 项 | 本版做法 | 为什么可以不同实现 |
|---|---|---|
| RGB 点曲线 | 单调三次插值（Fritsch–Carlson）+ 端点钉住 | 原版动作语义（单调、端点固定）可完整复现，且不会过冲 |
| Geometry 透视/仿射/拉直 | 复刻原版四角点，**自解单应性** + 双线性重采样 | 原版把角点交给 `CIPerspectiveTransform`；投影变换的数学是唯一的，角点相同则结果相同 |
| Scopes | 波形/矢量示波的**计数**（绘制留给面板） | 原版 GPU kernel；计数定义可精确断言 |
| 预览两档 + 解码缓存 | 解码一次、降采样缓存、scale 传给效果与细节 | 原版"解码一次、滑块只重跑显影"的同一思想 |
| DNG/TIFF 解码 | 自写 TIFF/DNG 读取（未用 LibRaw） | 只为可移植与可断言；支持无压缩 8/16 位 CFA |

### 6.4 明确未移植

（原版 Upright 只有 Off 与 Guided 两档，没有 Photoshop 的 Auto/Level/Vertical/Full；Guided 的数学约二十行，已按原版移植到 `core/Geometry` 的 `guidedCorrections`，因此**没有剩余未移植的 Camera Raw 功能**。）
- **GPU 相关 11 个测试**：其**数值**已有 CPU 等价（`core/Scopes` 的 `histogramSummary` / `waveformColumns` / `vectorScopeCloud`，由 `scope statistics` 组断言），仍缺的是把这些数值**画在 GPU 上**（见第 8 节）。

### 6.5 数值一致性证据

- 13 个 **Photoshop 实测参考值**断言在 ±4 级内（色温、色调、自然饱和度 ×3、Calibration ×2、曲线暗部、
  Color Mixer ×3、Grading）。
- 光学暗角：300×200 中灰、+100 → 角落 **223 ±6**；−60 → 明显加深。
- 方向性断言（而非逐值）：锐化在边缘过冲、平坦区不变；降噪降低方差/色散；畸变正负方向；几何拉伸方向。

## 7. 其他已知近似

| 项 | 本版做法 | 原因 |
|---|---|---|
| Motion Blur | 沿线**均匀**平均（Photoshop 语义） | 原版交给 `CIMotionBlur`（高斯式衰减）；本版直接实现 PS 的均匀 smear，残差用金标准图量化 |
| Gaussian Blur | 可分离真高斯，σ 与截断 3σ | 与 `CIGaussianBlur` 同族，边缘截断与精度略有差异 |
| 图层效果 | CPU 渲染 | 结果正确优先；GPU 版本未做（平台性偏差） |
| 剪贴蒙版覆盖 | 用基底**像素**形状（不含基底的效果） | 原版 coverage 走 drawOwn、含效果；差异仅出现在"基底带投影且被剪贴"的组合 |
| 文字栅格 | Qt 字体引擎 | FreeType/DirectWrite/CoreText 字形本就不同；排版结构一致，栅格 1/255 容差 |

## 7b. 一个查证过的 API 边界

写"蚂蚁线"动画时用了 `QPen::setDashOffset()` 推进虚线相位，随后有人怀疑它是 Qt 6.6/6.7 才引入的，
而本版声明最低 **Qt 6.5**。查 [Qt 6.5 的 QPen 文档](https://doc.qt.io/qt-6.5/qpen.html) 确认：
`dashOffset()` / `setDashOffset()` **就在 6.5 的 Public Functions 里**，所以既不需要改实现，也不需要提高最低版本。

记下来的目的：**怀疑"用了太新的 API"时，先查对应版本的官方文档再决定**——凭印象提版本要求，
很容易把本来可移植的代码改坏。

## 8. 平台性偏差（哪些已补做、哪些只剩"在哪跑"）

| 项 | 原版 | 本版 | 理由 |
|---|---|---|---|
| 画布合成 | Metal（`GPUCanvas`） | CPU（纯软件 raster）；**分块契约** `renderTiled`/`tilesMatchFullRender` 已断言 | 语义可移植、可逐像素断言；只剩"在 GPU 上跑"（20 个测试） |
| 变形 | Metal warp kernel | CPU 单应性重采样（双线性；双三次为可选采样器） | 采样**语义**等价，GPU 上跑这件事不等价（4 个测试） |
| RAW scopes | GPU kernel | CPU 统计：`histogramSummary`/`waveformColumns`/`vectorScopeCloud`（`scope statistics` 断言） | 数值等价，只剩绘制在 GPU 上（11 个测试的一部分） |
| 窗口标题栏 | 自绘（`TitleBarDragTests`） | **已自绘**（`app/TitleBar`：拖动移动、双击最大化/还原、三按钮） | ✅ 已补齐（2 个测试） |
| 光标形状 | 自定义光标资源（AppKit 光标矩形） | **一个地方决定所有光标**（`app/CursorPolicy`）：每个工具一种、画布透传、导航器拖动时闭合手、面板箭头、可拖动数字横向光标、标尺拆分光标；跨面板跟随由各面板自己持有光标实现（Qt 负责跨界切换） | ✅ 机制不同（Qt 无 AppKit 光标矩形），行为一致 |光标矩形机制差异（9 个测试） |
| 本机集成 | NSWorkspace / 服务菜单 | 最近文件 + `QFileOpenEvent` + 打开所在目录（可移植部分） | 服务菜单/停靠图标的宿主形态无对应（已在 ACCEPTANCE 说明） |

### 8b. GPU 合成：从四边形式改成 compute

第一版用四边形式绘制（固定管线混合）时只能做 Normal。想加混合模式就必须读"已画好的画布"，于是改成两个渲染目标乒乓：第 i 层读 A 写 B，每层再全块拷贝一次。三层跑完、`endOffscreenFrame()` 提交时**在 Intel Vulkan 驱动内部段错误**（gdb 栈落在 `igvk64.dll`，不是本项目代码）；共享 render pass descriptor、先拷到普通纹理再读回、目标只创建一次，都没绕开。

现在的做法是 **compute shader**：画布是一张 storage image，每层一次 dispatch，**每个 invocation 只读自己那一格、写那一格**，所以不存在跨 invocation 竞争，也不需要第二张画布。这一步顺带把三件事一次解决了：

| 能力 | 实现 |
|---|---|
| 混合模式 | **全部 24 种**都在着色器里：可分离的 20 种逐通道移植，Hue/Saturation/Color/Luminosity 四种不可分离的用 `setLuminance`/`setSaturation`/`clipColor` 照 CPU 实现；`Color Burn` 因除法带来 1 步舍入 |
| 图层蒙版 | 再采一张蒙版纹理，乘到源 alpha 上 |
| 剪贴栈 | 基底与剪贴层先画进**独立画布**，再作为一整块合成到主画布上：一次混合、用基底的模式与不透明度、并用基底的覆盖替换整栈 alpha（着色器 `hasClip == 2`）。这正是 CPU `maskSourceID` 的语义 |
| 文件夹 | 同一个机制：文件夹是个**没有自己像素的容器**，子层先合成到独立画布，再按文件夹自己的模式与不透明度混合一次（保留栈自身 alpha，不替换）。**只支持一层嵌套** |

`--gpucheck` 的 `effects` 一项就是把上面五种情形（三种混合、蒙版、剪贴）逐像素与 CPU 比：本机两个后端都是 **0**。
### 8c. GPU 路径的边界（哪些仍在 CPU）

GPU 路径是**经过断言的子集**，不是完整替代。下面这些明确留在 CPU，`--gpucheck` 也不覆盖：

| 仍在 CPU | 原因 |
|---|---|
| 调整层的其余种类 | **已走 GPU**：曲线、曝光、反相、色彩平衡（不保持明度时）、渐变映射（LUT 由 CPU 自己的 `applyAdjustment` 采样生成，**逐像素一致**）；高斯模糊（可分离两趟，中间经 8 位暂存，差 ≤1）、动感模糊（沿线平均；采样偏移在着色器里是单精度、CPU 里是双精度，落在取整边界时会选到相邻像素，**差 ≤2**，这是本项唯一大于 1 的差）、噪点（同一个 hash、同一套 spread，差 ≤1）。**颗粒**也走 GPU（`mix32`/`lattice`/`grain_field` 逐行移植，差 ≤1），**黑白**同样走 GPU——它其实不是亮度的函数而是三通道的逐像素函数，直接移植内核是精确的（差 0），比三维表更准。仍在 CPU：色阶、HSL |
| 图层效果 | **投影、外发光、外描边**都已走 GPU：投影 = 图层 alpha 做高斯后位移着色；外发光 = 同一高斯再乘"图层外"；描边 = 窗口取最大值减去原形状。与 CPU `renderEffects` 差 ≤1。**比较必须按预乘进行**：CPU 的效果输出在低 alpha 处留下了未预乘的颜色（一个像素可以是 `255,255,0` 而 alpha 为 1），那是看不见的，按直通值比会得到 128–255 的假差异。内阴影、内发光、颜色叠加**也已走 GPU**（它们画在图层自身上，所以在图层的采样分支里按 SourceAtop 语义混色），五个效果用例与 CPU 差均 ≤1 |
| 嵌套文件夹（两层以上） | 现在一层一个画布；多层需要画布栈 |
| 16 位/浮点、EXR、HDR 图层 | GPU 画布是 RGBA8 |
| 智能对象、文字重绘 | 这些是 CPU 端生成像素的步骤，GPU 只负责把它们合成 |
| 变形/液化 | **自由变换已走 GPU**：着色器用 CPU 求出的同一个单应矩阵采样，双线性与双三次都移植过来，内部像素差 ≤1；四边形**边界**上有个别像素（48×36 的图里 2 个）会因单精度与双精度分别判在界内/界外，`gpucheck` 单独计数（`edge pixels`）而不是藏起来。液化（liquify）本身仍在 CPU |
| 分块并行调度 | 现在按块串行（每块一次帧），没有多线程或 async compute |
| 缩小视图的**纹理层级缓存** | 原版的 `zoomedOutKeepsOnlyTheReductions` 测的是它 GPU 渲染器内部的层级缓存（请求 level 2 后帧末丢掉 level 0，回到全尺寸再取回）。我们这条路径**没有持久纹理缓存**：每次合成都上传、用完释放，因此没有"保留哪些层级"可言。可见后果是"缩小时更省"这一性能特性没有实现——每次都按全分辨率合成。改写为**未覆盖**并在此说明原因 |

换句话说：**GPU 负责"把这些图层合成成一张图"，CPU 负责"每一层长什么样"**。这条线是刻意划的——先把合成算术语义对齐并逐项断言，再谈把生成也搬过去。
## 9. 验收方式

1. **功能台账**（[FEATURES.md](FEATURES.md)）：逐条勾选，缺一条不算完成。
2. **算法回归**：`tests/CoreTests.cpp`，当前 **136 组、约 2290 条断言**（`CHECK`/`CHECK_NEAR` 调用点约 2149 处），`ctest` 的 `core_tests` 一项。
3. **CLI 行为校验**：`ctest` 27 项（`golden_demo`、`golden_scenes`、`stroke`、`tabs`、`navigator`、
   `rawsheet`、`rawsheetshot`、`layerthumbs`、`maskalone`、`transformpress`、`textpreview`…），
   共 **29** 项：`core_tests`、文档数字自检 `doccounts`、测试注册自检 `testregistry`、光标规则 `cursorcheck`、自由扭曲流程 `distortcheck`、GPU 与 CPU 合成一致性 `gpucheck`（无 GPU 时明确跳过）。
4. **视觉回归**：`rawsheetshot` 用纯 `zlib` 解码截图，断言 develop sheet 的画面、波形条与控件确实画出。
5. **金标准像素回归**：Mac 上用原版导出 PNG 作基准逐像素比对（见 ACCEPTANCE 的外部依赖说明）。
6. **三平台同源构建**：原版是 macOS 专用（SwiftUI + AppKit/Metal）；Windows / macOS / Linux 共用同一份
   `core/` 是本版 `universal/` 的目标，由 `core_purity` 与 `tools/check_platform_neutrality.py`（跳过所有
   `build*` 目录）强制。当前只在 Windows 上持续验证，mac/Linux CI 为首跑待办（ACCEPTANCE 已记录）。

## 10. 里程碑（截至当前）

- **M1** 骨架、纯度检查、`.comp` 读写、24 种混合、蒙版体系、画布导航、导出 PNG ✅
- **M2** 调整层 12 种、图层效果 6 种、PSD/PSB 读取、撤销历史、多标签页 ✅
- **M3** 选区体系、变换、裁切/画布/图像大小、参考线与网格 ✅
- **M4** 15 个工具：画笔/修复/仿制/涂抹/渐变/形状/吸管 ✅
- **M5** 19 种滤镜、Camera Raw 七分区（含 Optics/Detail/Geometry/Scopes）、文字排版与内联编辑 ✅
- **M6** 命令面板、快捷键重绑定、导入导出全集、打包 ✅
- **剩余**：GPU 合成（平台性偏差）、mac/Linux CI 首跑、金标准基准重录（外部依赖）。
