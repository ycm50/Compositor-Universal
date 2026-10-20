# 功能台账

从原版源码清点而非 README 宣传，逐条对应。状态含义：
✅ 已实现且可验证 ｜ 🔶 实现中 ｜ ⬜ 未开始 ｜ ⚠️ 无法做到逐像素相同（原因见 PORTING.md）

## 1. 文档与图层

| 项 | 原版 | 本版 |
|---|---|---|
| `.comp` 清单 v1–**16** 读取 | ✅ | ✅ |
| 清单保存（**v16**，原子替换，保留 QuickLook） | ✅ | ✅ |
| 未识别字段透传 | — | ✅ |
| 图层顺序（扁平数组 + parentID 树） | ✅ | ✅ |
| 文件夹：直通、透明度相乘、可见性继承 | ✅ | ✅ |
| 图层透明度、混合模式 | ✅ | ✅ |
| 重命名 / 拖放排序 / 嵌套 / Option 拖动复制 | ✅ | 🔶 新建/复制/删除/重命名/合并向下/合并图像/移入移出文件夹；**树内拖放排序已接**（拖放后按视觉顺序重写 manifest，非法顺序回滚并报错）；Option 拖动复制已接（`transformpress` 断言原图层保留、副本移动） |
| 复制粘贴图层与文件夹（跨工程） | ✅ | ✅ Edit › Copy Layers / Paste Layers（Ctrl+C / Ctrl+V）：副本换新 UUID、文件夹连内容、剪贴关系重映射到新基底、同一点粘贴两次自动改名；剪贴板活在窗口里，可跨工程粘贴 |
| 合并图层 / 向下合并 / 合并组（⌘E） | ✅ | ✅ Merge Down（⌘E）、**Merge Group（Ctrl+Shift+E）**：把文件夹渲染成一张图替换它，文件夹的不透明度/混合模式/蒙版一并带过去；Flatten Image |
| 深图层（DeepLayer，16 位） | ✅ | ✅ 图层可携带 16 位像素（`Format_RGBA64_Premultiplied`），另有供工具使用的**抖动 8 位副本**；内核 `core/kernels/DeepPixels.c` 逐行移植（`deep_split`/`deep_merge`/`deep_take_painted`/`deep_extract_alpha`/`deep_restore_alpha`/`deep_cube_apply`）；**HDR 感知的操作**：`hdrThroughOperation` 采用原版的 `normalizing {}` 做法（逐像素记下压回 0..1 的缩放、在 8 位 premultiplied 上跑普通算子、再乘回缩放），因此模糊、色相/饱和度、颗粒等全部调整都能作用于 HDR 图层而不裁剪高光；曝光与色阶仍走精确的全范围实现。**HDR 导出**：`renderForHdrExport` 在半浮点下合成（高光不被裁剪），并对曝光/色阶等支持全范围的调整层在浮点上应用；`--render x.exr` 遇到含 HDR 图层的文档即走此路径；`adjustmentToJson` 已补齐全部设置（此前漏写 exposure/curves/gradientMap/grain/blackWhite/colorBalance/模糊噪声参数，导致应用内编辑的调整层存档丢设置）。`.comp` 以 `<UUID>.deep.png` 存档，`deep layer` 与 `deep layer package` 两组断言验证「8 步 16 位阶梯逐级保留」与往返一致；8 位文档不受影响。**HDR 图层**：半浮点像素以自身 `<UUID>.exr` 作为图层资产（原版写法），重开保留高光、8 位副本显示为白；`deep_hdr_normalize/restore/exposure`、`deep_half_peak`、`deep_take_painted_hdr`、HDR alpha 提取/还原已移植；`readExr`/`writeExrHalf` 自带 EXR 读（并修掉了写出端 chlist 缺终止符的规范缺陷）。**清单版本规则**：16 位像素自版本 **12**、HDR 图层自版本 **13**，旧版本保存会被拒绝。**16 位导入**（`addImageLayer` 识别 `depth > 32`，存深像素并把抖动副本交给工具）；图层树为深图层标注 `16-Bit`（`Qt::UserRole+2` 与工具提示）；`deep layer import` 断言「导入 16 位 PNG 保留 8 级 16 位阶梯、8 位副本误差 ≤2、8 位 PNG 不产生深像素」。**滤镜也有 16 位形式**：`applyFilterToDeep` 覆盖高斯模糊、运动模糊、渐进模糊与加噪（各自的内核在 16 位运行），应用滤镜时深色层像素同步按该深度更新并同样受选区限幅；无 16 位形式的种类明确返回 false、像素不动（`deep filters` 断言）。**12 种调整层全部具备 16 位形式**（色相/饱和度走同一颜色立方体的 16 位采样） |
| 智能编辑（SmartEdit） | ✅ | ✅ `core/SmartEdit`：滤镜编辑先成为**预览**，Enter 应用（压一条历史）、**Esc 丢弃（图层分毫不动）**、无选区/无源时明确拒绝；Content-Aware Fill 用**选区**作为洞重建背景（`FilterSettings::holeMask`），界面 Filter › Content-Aware Fill（Ctrl+Shift+F） |
| 分块图层（TiledLayer） | ✅ | ✅ 笔触以 `TiledImage`（基础图 + 替换块）累积：每落一笔只复制该笔的矩形，提交时一次合成写回图层；**Esc 可取消未提交的笔画**；`tiled image` / `tiled painting` 两组断言证明"分块结果 == 直接绘制"逐像素相同 |
| 撤销 / 重做（含逐笔画笔撤销） | ✅ | ✅ 每次编辑后压入整文档快照，Edit › Undo/Redo（Ctrl+Z / Ctrl+Shift+Z），带像素预算与命名状态 |
| 多工程标签页 | ✅ | ✅ 每个工程一个标签页，各自独立的撤销栈/选区/脏标记；关闭前询问保存；标签仅在打开第二个文档后出现，**可拖动排序**（文档列表随之重排，当前文档始终保持显示） |
| 工程外部改动热加载 | ✅ | ✅ 监听包内 `manifest.json`（200 ms 去抖），未改动时自动重载并重建合成，有未保存修改时只提示不覆盖；`--watch <proj> <ms>` 可无人值守验证，ctest `hot_reload` 断言**恰好一次**重载且尺寸为新值 |

## 2. 混合模式（24 种，PS 分组顺序）

全部 ✅（`core/Blend.cpp`，直通 alpha + PDF/PS 公式）：

Normal；Darken, Multiply, Color Burn, Linear Burn；Lighten, Screen, Color Dodge, Linear Dodge (Add)；Overlay, Soft Light, Hard Light, Vivid Light, Linear Light, Pin Light, Hard Mix；Difference, Exclusion, Subtract, Divide；Hue, Saturation, Color, Luminosity。

> 注：先前口头说的「26 种」是笔误，源码 `LayerBlendMode` 实为 **24 种**，本台账以源码为准。

## 3. 蒙版

| 项 | 原版 | 本版 |
|---|---|---|
| 图层蒙版（8 位灰度，白显黑隐） | ✅ | ✅ 添加（全白或按选区）、删除、反相、应用（烘焙进 alpha）、启用/停用 |
| 文件夹蒙版（乘进所有后代） | ✅ | ✅ 合成器已支持；UI 暂无创建入口 |
| 剪贴蒙版（`maskSourceID`，整栈按基底模式混合） | ✅ | ✅ |
| 蒙版独立变换（`maskPlacement` / `maskLinked`） | ✅ | ✅ |
| 蒙版启用/禁用状态 | ✅ | ✅ |
| 蒙版绘制、反相、模糊、羽化、载入选区 | ✅ | ✅ 绘制（Layer › Paint on Mask + 画笔/橡皮）、反相、应用、**Blur Mask…**（可分离高斯，羽化即同一操作）、**Select Mask**（蒙版经图层变换映射回文档空间成为选区） |

## 4. 调整层（12 种）

源文件 `LayerAdjustment.swift`。**12 种全部实现**并可应用（`canApply` 对每一种都为真），逐条可测。

| 种类 | 实现方式 | 状态 |
|---|---|---|
| Invert | 自身逻辑（α − 通道） | ✅ |
| Levels | 原版 C 内核 `levels_apply` + `LevelRange` 公式 | ✅ |
| Curves | 原版 Hermite 保形插值 → 256 表 → `levels_apply` | ✅ |
| Exposure | 原版线性光/偏移/gamma 表 → `levels_apply` | ✅ |
| Gradient Map | 原版 C 内核 `adjust_gradient_map` | ✅ |
| Black & White | 原版 C 内核 `adjust_black_white`（六族权重 + 着色） | ✅ |
| Color Balance | 原版 C 内核 `adjust_color_balance`（保亮度） | ✅ |
| Grain | 原版 C 内核 `adjust_grain`（种子固定于文档空间） | ✅ |
| Hue/Saturation | 33³ 颜色立方 + `cube_apply`；含六色带权重、Colorize、范围反选 | ✅ |
| Gaussian Blur | 可分离真高斯（σ = radius），预乘 alpha 下运算 | ✅ |
| Motion Blur | 沿线均匀 smear（Photoshop 语义，见 PORTING 近似说明） | ✅ |
| Add Noise | 原版 `noise_add_at` 内核（同一哈希与 Box–Muller，种子确定） | ✅ |

合成语义（与原版 `LiveMaskRenderer.adjust` 一致）：作用于其**下方已合成的一切**；自身蒙版、祖先文件夹蒙版、剪贴基底覆盖共同乘入；不透明度按比例回退到原图；非 Normal 混合模式先按满覆盖混色再取回原 alpha，避免半透明边缘被加厚。

## 5. 图层效果（6 种）

全部 ✅（CPU 实现，`core/Effects.cpp`），参数、顺序与形状算法对齐原版：形状取自图层 alpha；外发光 = 模糊 alpha × (1 − 形状)；描边 = 方形 reach 的膨胀/腐蚀与原形状之差；内发光/内阴影 = 1 − 模糊（或位移后模糊）的 alpha；颜色叠加与内发光/内阴影用 source-atop 着色并保留 alpha。

| 效果 | 参数 | 状态 |
|---|---|---|
| Color Overlay | 颜色、不透明度 | ✅ |
| Stroke | 大小、颜色、不透明度、内/外侧 | ✅ |
| Drop Shadow | 角度、距离、模糊、颜色、不透明度 | ✅ |
| Inner Shadow | 同上 | ✅ |
| Outer Glow | 大小、颜色、不透明度 | ✅ |
| Inner Glow | 同上 | ✅ |

遮蔽关系与原版一致：图层自己的蒙版先塑造形状（效果跟随该形状），文件夹蒙版与剪贴覆盖则连效果一起裁切。

## 6. 滤镜（19 种）

19 种里有 **18 种**走 `applyFilter`（`core/Filters.cpp` 的 `canApplyFilter` 仍对 `RemoveBackground` 返回 false，理由是原版用 Apple Vision）；第 19 种 **Remove Background** 由界面层用 **CPU 近似**（`Selection::subjectEstimate`）单独实现，菜单名与状态栏都写明"近似、非分割模型"。**Camera Raw 滤镜**已接通：它把显影面板那套引擎（`applyRawDevelop`）作用在图层像素上，as-shot 设置下不改画面，设了滑杆就按实测表显影（`filters` 组断言曝光 +1 让 120 变亮到 170 以上）；菜单项打开**同一个显影面板**（新增 QImage 模式：不解码、直接给图层像素打分，`--developshot` 截图实证）。唯一不可运行的是 **Remove Background**，它需要 Apple Vision 分割模型，`canApplyFilter` 会返回明确原因（“needs Apple Vision”），绝不静默无事发生。

| 种类 | 实现 | 状态 |
|---|---|---|
| Gaussian Blur / Motion Blur / Add Noise | 与调整层同一套邻域实现 | ✅ |
| Vignette | 圆角矩形距离场 + 平滑渐变 + 高光保护（近似） | ✅ |
| Bloom / Glow | 高光阈值 → 模糊 → 屏幕叠加 | ✅ |
| Lens Correction | 原版 `lens_distort` 内核（k=0 恒等） | ✅ |
| Curves / Exposure / Gradient Map / Grain / Black & White / Color Balance | 与调整层**同一引擎**，不会各自漂移 | ✅ |
| Dither / Scanlines | 已搬原版 `dither_apply` / `scanlines_apply`（`DitherPixels.c`，去 block 化）；Filter 菜单已接入（Dither：Levels/Cell/Diffusion；Scanlines：Spacing/Thickness/Glow） | ✅ |
| Tonal Contrast | 原版 `adjust_tonal_contrast`（含 `rec709`/`tonal_smooth`/`camera_clamp` 辅助），逐字搬入 | ✅ |
| Progressive Blur | CPU 近似（8 级高斯分层 + 按线性/径向斜坡插值），对应 CI 的 `CIMaskedVariableBlur`；**非逐像素等同**。Filter 菜单已接入（From / To / Radial 对话框），**线默认落在图层上**（图层顶部中点到底部中点），画布绘制该线并带两端手柄、**可拖动手柄改变斜坡方向**，Enter 应用 / Esc 原样取消（`filterline` 校验），`progressive blur ramp` 以原版探针断言（起点前 >230、中点更软、终点后 <40；径向中心锐/四角糊，反转互换） | 🔶 |

选区支持：滤镜结果按选区覆盖度回退到原图（图层像素经其变换映射到文档坐标后查询选区）。

## 7. 工具（15 个）

| 工具 | 本版 |
|---|---|
| Brush（B） | ✅ 直径/硬度/不透明度/颜色、擦除模式、笔触是**到路径的距离场**（整笔算一次覆盖率、单次混入），因此软笔触沿程完全平坦、长笔无周期性条带（`raster snapshot rules` 以原版容差断言）；**稀疏采样沿 Catmull-Rom 曲线**而非直线弦（`paintStrokePath`/`paintStrokeSpan`，活笔触/蒙版笔触/平铺笔触均已接入，`brush curve` 断言圆弧被画出而弦不画）；**键盘**：`[`/`]` 改大小（下限 1 像素）、Shift+`[`/`]` 按四分之一档改硬度（上限/下限夹紧）、数字键改不透明度（单个数字为十分位、`0` 为满值；半秒内连按两位按百分位，`45`=0.45、`05`=0.05），数字键在渐变工具上改**渐变不透明度**、其他工具上无动作（`brush keys` 断言；按键按字符匹配而非键码，与键盘布局无关）；默认硬度 1（与原版一致）；**活笔触**即时到达最新采样点、提交时折叠 patch **逐像素不变**、被曲线替换掉的直线尾迹不留痕（`brush live and tiles`），大画布上记录的 patch 只与被触及面积相关（**有意偏差**：本实现在建层时就分配像素，原版是首次提交前完全无 asset）；**拒绝绘制**：文件夹/隐藏图层/禁用蒙版（`canPaintOn`，状态栏提示）；选区限幅、按图层缩放保持文档尺寸、一笔一条撤销 |
| Eyedropper（I） | ✅ 从合成结果取色（8 位 sRGB） |
| Hand（H） | ✅ 空格 / 中键拖动平移 |
| Zoom（Z） | ✅ 点击放大、Shift 点击缩小、滚轮缩放、Ctrl+0/1 |
| Marquee（M） | 🔶 矩形 + 椭圆（Shift+M），并/减/交**已接线**：拖框时 Shift=并、Alt=减、Shift+Alt=交、无修饰=替换（`selectionModeFor` + `combinedSelection`，`selection` 组有断言；魔棒暂仍替换） |
| 魔棒 / 对象选区 | ✅ | 🔶 魔棒（W）**直接用原版 C 内核 `wand_mask`**：容差 0–255、参考色可选按半径平均、可切"全局"非连通；**对象选区已用 CPU 近似**（`Selection::subjectEstimate`：边框均色 → 归一化 RGB 距离 → 最大 8 连通块 → 3×3 模糊柔化），`subject estimate` 组有断言；这不是分割模型，UI 接线进行中 |
| Lasso（自由/多边形） | 🔶 自由套索（L）与多边形套索（Shift+L，双击闭合）→ `Selection::polygon` |
| Move（V） | 🔶 拖动移动当前图层（抬起记为一条历史）；**移动时吸附已接**（参考线/画布边缘与中线，6 屏幕像素，见第 8 节） |
| Spot Healing（J） | ✅ 直径/硬度/不透明度画笔涂出的区域，抬起时用原版 PatchMatch 内核修复（Content-Aware 模式）；**工具条已有模式下拉**（Content-Aware / Proximity；当前只有 Content-Aware 真正影响修复，tooltip 已注明） |
| Gradient（G） | ✅ 线性/径向，拖拽定义起止；画笔色 → 透明；受选区限幅；一条历史 |
| Shape（U） | ✅ 矩形/圆角矩形/椭圆，超采样抗锯齿，用画笔色填充，受选区限幅；**工具条有 Fill / Stroke / Fill + Stroke 下拉与描边宽度**（默认 Fill + 2 px，保持旧行为）；**Smoothing（连续转角）**已实现：`shapePath` 按原版代码移植 Figma 的「三次–圆弧–三次」60% 平滑（iOS 方圆形），边界严格等于外框、切线沿边伸出 1.6×半径、整体关于两中轴对称、半径为 0/夹成胶囊/椭圆时忽略该开关（`shape smoothing` 断言）；圆弧用三次贝塞尔而非 Qt 的 arcTo（实测落点不符）。**活形状记录**已实现：图层保存 `ShapeStyle`（类型/颜色/**文档像素单位的半径**/平滑），写入 `.comp`（格式 **16**），缩放图层时按新尺寸重画（圆角不拉伸）、拖动时用 ≤2048 的预览（半径同比缩放）、保存重开后仍为活形状；一旦像素被其他方式改动（画笔/滤镜等）即按 FNV 哈希判定「不再是该形状」（`shape live` 断言）。**直线也已支持**（`ShapeKind::Line`：沿拖框对角线从左上到右下，**always stroked** —— 线没有内部，`fillShape` 明确返回不画任何东西；工具条有 Line 复选框；`shapes` 组断言路径两个端点与"填充一条线不产生像素"），填充/描边切换见上 |
| Smudge（R） | ✅ 沿笔触把颜色拖向笔刷下方，强度由工具条 **Strength 滑杆**（0–100，默认 50）控制、受选区限幅 |
| Blur（B） | ✅ **按半径柔化**，与笔刷大小/强度无关：`core/BlurBrush` 的每个 dab 从**笔触起始快照**读取并按其覆盖率混入模糊结果，因此同一笔不会反复叠加模糊；`blur brush` 断言半径 12 的扩散 > 2×半径 2、直径 60/80 的扩散完全一致、低强度不扩大扩散、远端不受影响。原版的 sharpen 模式未实现 |
| Crop（C） | ✅ 拖拽框选后立即裁切画布（图层/蒙版/参考线随画布平移）；**确认对话框含比例约束**（Free/1:1/4:3/3:2/16:9/Original，固定比例时以选框中心调整并保证不越界），Cancel 不裁切 |
| Clone Stamp（S） | ✅ Alt+点击设源点，对齐采样（偏移整笔固定），从**笔触开始时的快照**取样（不会复制刚画上去的像素），受选区限幅；**仿制源面板已加**（Clone Source dock：源点坐标、Aligned 复选框、Reset；其中 Aligned 目前只显示既有行为并在面板里注明） |
| Type（T） | ✅ 点击位置放置文字，**点击已有文字层则编辑它**（对话框含文本/字号/颜色/对齐/段落框），编辑后按记录重绘并作为一步历史（`text editing` + `edittext`）；**逐字符颜色**已可用（`TextRun`：记录里的样式段，渲染按段取色/字体与字宽，写入 `.comp`；对话框的 **Color selection** 给文本框中的选区上色，`text runs` 断言）。**字体/字号的段级设置已接入**（对话框 **Font…** 设全层字体/字号、**Font selection** 给选区设置），并修正「段内更大字号被裁切」——逐行按该行最高字符的度量排版。**取色器实时预览已接入**：选色时画布即时显示草稿，取消则**逐字节还原**、确定则提交（`textpreview` 校验）。**画布内光标编辑已接**：点击文字层即进入编辑、光标落在点击处，键入/退格原地重绘，Enter 或切换工具保留、Esc 逐字节还原（`text caret` / `texttype`）；**画布内双击选词**已做（复用 `textCaretIndexFor`/`textCaretPointFor` 同一套测量；选中后输入即替换、退格整词删除、半透明高亮），**Shift+Enter 插入段落**（Enter 仍提交）；顺带修好一个缺陷：`setTextCaret` 过去只存点而从不绘制，插入光标现在真的可见。PSD 侧只保留首个样式段并给出提示，与原版一致。点击位置放置文字（内容/字号/颜色）为新图层；**文字层现在可再编辑**：`TextLayerRecord`（字符串/字体/字号/颜色/行距/字距/段落框）写入 `.comp`（格式版本 **15**），`renderTextLayer` 按记录重绘（段落框自动换行）；PSD 的 `TySh` 类型层经 `core/PsdDescriptor` + `core/PsdText` 导入为**可编辑文字层**（字符串保留、像素按 Qt 绘制、竖排等不可表示者回退为像素并明示）。排版与 macOS Core Text 不同（非逐像素等同）；`core/EngineData` 读取引擎字典，取首个样式段的**字体/字号/颜色/字距/行距**（含伪粗体、多段样式的提示）；**对齐**（左/中/右，取自 `Justification`；两端对齐按左对齐并给出提示）已贯通记录、渲染与 PSD 导入 |
| 剩余工具 | 对象选择（需分割模型） | ⬜ |

## 8. 选区、变换、画布

| 项 | 原版 | 本版 |
|---|---|---|
| 矩形/椭圆/套索/魔棒/对象选区 | ✅ | 🔶 矩形、椭圆、自由套索、多边形套索、魔棒均可用；**并/减/交已在 UI 接线**（Shift/Alt/Shift+Alt，见第 7 节；魔棒仍为替换），羽化/扩展/收缩**已在 Select 菜单接线**（Feather…/Expand…/Contract…，各记一步历史）；**对象选区已接**（Select › Subject，用 `subjectEstimate` 近似，空结果不改选区并提示） |
| Select Subject、扩展/收缩/羽化 | ✅ | ⚠️ 语义选区需模型；扩展/收缩/羽化已实现 |
| 色彩范围（Color Range） | ✅ | ✅ Edit › Color Range…：取色 + 模糊度 + 反相，走原版 `color_range_mask` 内核；**排除色已进 core**（`Selection::colorRange(…, excluded)`，规则与 `WandPixels.c` 的 `color_range_mask` 逐字一致：在 include 范围内**且不在**任何 exclude 范围内，不做距离比较；**对话框里已加排除色列表**（Add… / Remove，色块 + 十六进制），执行时传给内核） |
| 选区像素剪贴板 | ✅ | ✅ Edit › Cut（Ctrl+X）/ Copy Pixels（Ctrl+Shift+C）/ Paste Pixels（Ctrl+Shift+V）：按选区覆盖度复制，剪切清除该区域，粘贴成新图层并记住原位置 |
| 选区蚂蚁线 | ✅ | ✅ 魔棒/色彩范围选区用原版 `wand_trace` 的**真实轮廓环**（外环顺时针、洞逆时针）绘制；太复杂时回退包围盒；**蚂蚁线动画**已实现（120 ms 定时器推动虚线相位，只在有选区时运行，且只重绘轮廓包围盒） |
| 内容感知填充 | ✅ | ✅ core：原版 `patch_fill`（多尺度 PatchMatch + texture-aware 匹配）与 `spot_heal` 三模式，逐字移植；UI 作为 Spot Healing 工具的内容感知模式已接上 |
| 移动/缩放/旋转/翻转/自由扭曲（非破坏） | ✅ | 🔶 数值变换 + 图层翻转 + 画布翻转 + **画布上的变换手柄**（8 个缩放柄 + 旋转柄，拖动即改 origin/size/rotation）；**自由扭曲已可用**：`core/Geometry` 的 `FreeTransformCorners` + `applyFreeTransform`（单应性 + 双线性逆采样），画布上四个角柄可拖（预览每次从原图重算），**Edit › Transform › Distort（Ctrl+T）** 进入，Enter 提交写回像素并记一步历史、Esc 取消；`free transform` 组断言恒等/翻转/缩放/退化，`distortcheck`（ctest）端到端断言"角可移、其余三角不动、预览跟随、Enter 结束、图层尺寸不变且像素确实改变" |
| 吸附、参考线、网格、标尺 | ✅ | ✅ 标尺（10/50/250 自适应）、网格（50px）、参考线（读 `.comp` 的 guides）；**移动图层时吸附**到参考线与画布边缘/中线（6 屏幕像素内，View › Snap to Guides 可关）；View › New Guide… / Clear Guides 可增删，**从标尺拖出新建、拖动移动、拖回标尺删除**，参考线随 `.comp` 保存 |
| 裁切、画布大小、图像大小、裁剪透明边 | ✅ | 🔶 画布大小 / 图像大小（重采样）/ 按选区裁切 / 翻转画布 / **Trim（按可见图层实际绘制范围收边）** / **旋转画布 90°·180°·270°**（图层随画布转动、参考线换轴、像素不重采样）；比例约束**已在裁切对话框提供**（Free/1:1/4:3/3:2/16:9/Original）；**任意角度裁切已进 core**（`Geometry::rotatedCrop`，绕图像中心逆旋转 + 双线性采样，0° 时与 `copy` 逐像素相同，`rotated crop` 组断言 0/90/180/270/30 度）；**任意角度裁切已接线**：裁切对话框新增 Angle（-45°..45°，先转图再裁，图层像素不重采样，`Edits::rotateCanvasBy` + `rotated crop`/`rotate canvas by` 两组断言）；**对称拖拽（Alt 从中心拉伸选框）已接线**：`Geometry::marqueeRect(anchor, current, fromCenter)` 由 `marquee rect` 组断言，预览与松手都用同一函数（此前预览不应用 Alt、松手才应用，两者不一致，已修） |
| 导航器缩略图、像素网格、降采样缓存 | ✅ | ✅ Navigator 停靠面板（与 Layers 同页签）：整幅缩略图 + 橙色视口框 + `1200 × 800 · 91%` 信息行，点击/拖动缩略图即平移画布（`CanvasView::centerOnDocument`，并按视图范围钳制）；**像素网格**（View › Pixel Grid，缩放 ≥ 4× 时逐像素画线）；**降采样缓存**（`DownsampleCache`：逐级 2× 半尺寸副本，第 k 级像素 i 精确覆盖源像素 i·2^k..，缩放 < 0.5 时按级绘制，LRU 像素预算淘汰） |
| 滚动 / 缩放 / 适配画布 | ✅ | ✅ |
| 撤销 / 重做 | ✅ | ✅ 快照式（QImage 写时复制），带像素预算与命名 |

## 9. 输入输出

| 项 | 原版 | 本版 |
|---|---|---|
| 打开 `.comp`、另存、导出 PNG | ✅ | ✅ |
| 导出 JPEG | ✅ | ✅（去透明压白底，质量 90） |
| 导出 JPEG / PDF / 16 位 PNG / EXR / TIFF(CMYK) | ✅ | 🔶 JPEG、PDF、16 位 PNG（逐字节 ×257）、TIFF、**EXR（自写非压缩 half 写入器）** 与 **CMYK TIFF（手写标签 + 朴素黑版生成）** 均已实现；CMYK 不带 ICC，属设备色，UI 已明示 |
| 导入 JPEG/PNG/HEIC/TIFF/WebP/SVG | ✅ | 🔶 File › Import Images…（多选，每个文件一层，失败逐条报告）；HEIC/SVG 取决于 Qt 插件 |
| RAW 示波器/统计 | ✅ | ✅ **CPU 等价统计**已实现并断言（`core/Scopes`）：`histogramSummary`（每通道 256 档计数 + 均值 + 近黑/近白裁剪计数，规则与 `clippingWarning` 一致）、`waveformColumns`（按列分档的波形数值核心）、`vectorScopeCloud`（有符号 BT.601 色度采样云）；GPU **绘制**仍属平台偏差 |
| 相机 RAW | ✅ | ✅ 自带解码（`core/Raw.{h,cpp}`）：TIFF/DNG 结构、CFA 采样、黑白电平、AsShotNeutral → 线性去马赛克 → 白平衡/曝光/色调/高光滚降 → sRGB；导入时打开显影面板（`app/RawDevelopDialog`：曝光 ±3 EV、色温 2000–12000 K、色调 ±150、Boost、降噪、高光恢复、保留 16 位），带实时预览与 Reset；16 位时同时存深像素与抖动 8 位副本。**有意偏差**：原版用 Apple `CIRAWFilter`（30 种厂商格式 + 镜头配置文件），此处只解无压缩 DNG，厂商 RAW 在导入时报明原因；`camera raw` 与 `rawsheet` 覆盖解码与面板 |；**滑轨底色**：温度（冷蓝→暖黄）、色调（绿→紫红）、彩度（灰→红）与色彩平衡三对互补色按原版关系绘制（`raw tracks` 断言），双击只在旋钮上复位。**直方图**已实现（`core/Histogram`：每通道与视觉亮度各 256 档、透明像素不计、选区按覆盖率加权）；GPU/Metal 基准与作用域（原版 11 项）属平台性偏差；**显影引擎已按原版实测表实现**：`core/RawTables` 载入原版录制的 `assets/rawtables.bin`（17³ 表 × 763 张，逐条电平变化），按 Camera Raw 顺序组合曝光/白平衡/对比度/高光（均按画面亮度自适应）/白色/黑色/饱和度/自然饱和度，再以 33³ 查表逐像素应用；`raw develop` 直接断言原版记录的 **7 组 Photoshop 参考值**（温度 +100 → [235,189,117] 等，容差 ±4）。滑杆改为原版口径（−100…100 偏移，非开尔文）；**手动畸变与镜头轮廓已实现**：`rawOpticsDistortionK`（手动滑杆 + profile 各自乘 0.35 后相加）与 `rawOpticsVignetteAmount`（profile 落角份额满值 35 加到滑杆量上），与原版 `distortionK(profileStrength:)` 与 `vignette = vignetteAmount + profileVignette * 35` 一致；`raw effects` 断言多组算术与「纯灰角落变亮、中心不动」；面板加 Lens Profile 开关与两条 profile 强度滑杆；**镜头畸变与色差去除已实现**：`lensDistortion`（绕中心径向缩放 + 双线性读取，正 k 收角、负 k 外扩）与 `chromaticShift`（红取自更外、蓝取自更内，强度 0.45），顺序为畸变 → 色差 → 去边 → 暗角；`raw effects` 断言零值恒等、中心不动、正负方向、中心不变/通道分离、经设置生效；面板加 Lens Distortion 滑杆与 Remove Chromatic Aberration 复选框；**Geometry 已实现（角点部分）**：`core/Geometry` 复刻原版四角点（垂直/水平透视、长宽比、缩放、位移、拉直）并用**单应性重采样**实现透视变换（透视 1.0 / 仿射 0.55），Constrain Crop 裁空回原尺寸；`geometry` 断言恒等、绕中心旋转、正负 vertical 方向、仿射与透视差异、裁边后四角不透明、位移出框、极端尺寸；未移植 Upright/引导线/手动畸变
| PSD / PSB 导入 | ✅ | ✅ 见下；PSB（版本 2、64 位长度）由 `psb import` 覆盖；8/16/32 位与四种通道压缩均已覆盖；**支持灰度（mode 1）与索引色（mode 2，读 color mode data 的 768 字节调色板，缺失时按灰度处理）**；**内嵌 ICC 配置经 lcms2 转到 sRGB**（`ColorConvert`，CMake 找到 lcms2 时编译 lcms2 版、否则编译空实现版，共享代码里没有任何特性宏）；**调整层记录**（`levl` Levels / `curv` Curves / `hue2` Hue-Saturation）按原版同一套解析导入为可编辑的调整层 |
| 大文档内存预算 | ✅ | ✅ 历史记录以**整文档快照**存储（QImage 写时复制，未改动的图层只占指针），默认上限 **512 兆像素**，超出后从最旧的开始丢，始终保留最近两帧以便撤销一次；`history budget` 组按 600×600 逐帧验证 1 MP 预算下深度稳定为 2 |

### PSD / PSB 导入现状

已实现（`core/Psd.cpp`，按 Adobe 2019 File Formats Specification 独立实现）：

- 8BPS v1/v2（PSB 的 8 字节长度字段）、8/16/32 位、**RGB 与 CMYK**（RGB 走三通道、CMYK 走四色版并按 `R = C·K / 255` 朴素转换，无 ICC；Lab/灰度/索引/双色调/多通道仍拒绝并报出具体 mode）
- 图层记录：位置、名称（Pascal + `luni` Unicode）、可见性、不透明度、填充（`iOpa`）、混合模式（24 种键全映射）
- 图层文件夹（`lsct`/`lsdk` 分隔符 3 / 1 / 2），并重排为「文件夹后紧跟内容」的 manifest 顺序
- 图层蒙版（含禁用、链接/未链接、独立位置）
- 剪贴蒙版（PSD 的 clipping 标志 → 绑到下方最近的未剪贴图层）
- 通道解码：RAW(0) / PackBits(1) / ZIP(2) / ZIP+预测(3) 四种压缩（`decodePlane` 全覆盖），含 PSB 的 4 字节行计数
- 图像资源：分辨率（1005）

已支持：**Photoshop 调整记录**（`levl`/`curv`/`hue2`/`hue ` → 本版调整层）、**贝塞尔矢量路径与活形状**（`core/PsdVector`）、**文字富文本（部分）**（按 `StyleRun/RunLengthArray` 逐段导入颜色/字体/字号到 `TextRun`；tracking、leading、横纵缩放、粗斜体、段落对齐未导入并明确 note）、**智能对象**（按光栅化层导入并 note；`SoLd`/`SoLE`/`PlLd` 的内嵌源文件会被识别，`liFD` 内嵌 / `lnkE` 外部路径，但不递归导入内嵌文档）。仍未实现（以 `notes` 明确报告，不静默丢弃）：灰度/索引/Lab/双色调/多通道 PSD（会报出具体 mode）、竖排文字。原版 2,543 行里这部分约 1,100 行。

## 10. 界面

| 项 | 原版 | 本版 |
|---|---|---|
| 命令面板（⌘F 模糊搜索全部命令） | ✅ | ✅ Ctrl+F：枚举全部启用命令（含快捷键显示），分层模糊匹配（词首 > 词内 > 缩写），回车执行 |
| Photoshop 快捷键全集 + 可重绑定 | ✅ | 🔶 Edit › Keyboard Shortcuts…：27 条命令按组列出、逐条改键、按键冲突会指出已占用者、单条/全部可复位；改键立即生效并写入 QSettings（`shortcuts` 键，JSON）。"全集"仍差尚未实现的命令 |
| 面板浮动、工具头、数值拖拽 | ✅ | ✅ Layers 与 Navigator 是可拖动/可浮动/可关闭的 `QDockWidget`（ctest `panels`）；工具条左侧是**加粗工具名**（切换工具即更新），其后的 Size/Hardness/Opacity/Wand 数值都是**可拖拽**的 `ScrubSpinBox`（左右拖动改值、单击仍可输入，ctest `scrub` 断言 30 → 130） |
| 全屏画布（F） | ✅ | ✅ View › Full Screen（F）切换；没有 macOS 的隐藏工具栏行为 |
| 图层树（可见性/嵌套） | ✅ | ✅ 基础版 |
## 11. 构建与验收

| 项 | 原版 | 本版 |
|---|---|---|
| 三平台同源构建 | —（macOS 专用） | ✅ `CMakePresets.json`（`windows-msys` / `macos` / `linux`）+ `.github/workflows/build.yml` 三平台 CI + `docs/BUILD.md`；三平台共用是本版 `universal/` 的目标，由 `core_purity` 与 `platform_audit` 强制。**只有 Windows 实测**，mac/Linux 待 CI 首跑 |
| GPU 画布 | ✅ Metal | 🔶 **已有真实 GPU 合成路径**（`GpuCanvasRhi` 走 Qt RHI：Vulkan 优先、D3D11 次之；`--gpucheck` 与 CPU 合成器逐通道对比，本机两个后端最大差 1）。目前只处理无蒙版、无剪贴、Normal 混合的普通图层；画布本身的日常渲染仍走 CPU |
| 算法层纯度门禁 | ✅（Swift/C 分层） | ✅ `core_purity` 构建目标：`core/` 只许 Qt Core + Qt Gui，禁 Widgets/QML/平台 ifdef |
| 平台中立审计 | — | ✅ `platform_audit`（CMake 目标 + CTest 测试）：扫描源码树（跳过所有 `build*` 目录与 `core_tests_output`，`tools/` 不参与）中的平台宏、平台头、硬编码 Windows 路径、外部进程调用 |
| 金标准像素回归 | ✅（XCTest + 基准图） | 🔶 `tools/golden_test.py` + `tests/golden/<platform>/Demo.png`（默认逐字节自比，`ctest` 里是 `golden_demo`）；**与原版 macOS 渲染的跨实现基线仍需在 Mac 上生成** |
| 渲染确定性 | — | ✅ 同一构建两次渲染 SHA-256 相同（已实测） |