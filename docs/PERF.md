# 性能实测（Windows / Qt 6 移植版）

这份文档记录**在这台机器上实测出来的数字**，不是估算。所有数据来自 `build\` 里现成的
`compositor.exe` 与 `core_tests.exe`；本文的测量本身没有改一行源码、也没有触发编译（仓库在这段时间里
被别的任务重新构建过，见第 1 节末尾的说明）。只写到证据能支撑的地方，没测的部分在第 6 节单独列。

正文里的英文是函数名/字段名（`render()`、`paintedPixels()`、`CompositeCache::surfaces` …），与源码一致。

## 1. 测量环境与方法

| 项 | 值 |
|---|---|
| CPU | 12th Gen Intel Core i7-12700H，6 P-core + 8 E-core，20 逻辑线程 |
| 内存 | 23.7 GB |
| 系统 | Windows 11 家庭版，build 26200 |
| 构建 | CMake + Ninja，`RelWithDebInfo`，MinGW-w64 GCC 16.2.0（`A:\msys64\ucrt64`） |
| Qt | 6.11.2 |
| 平台插件 | `QT_QPA_PLATFORM=offscreen`（无真实显示设备） |
| 被测程序（测量时） | `build\compositor.exe`，68,021,681 B，SHA-256 前 12 位 `3E5E93CC3A4F` |
| 测试程序（测量时） | `build\core_tests.exe`，60,092,374 B，SHA-256 前 12 位 `47144C912C3B` |

方法：用 PowerShell `Measure-Command` 包住**一次完整进程**，所以下面"耗时"是端到端的墙钟
（含进程启动、Qt 初始化、字体加载、PNG 读写）。它与程序自己打印的合成时间
（`composite <像素> in <毫秒>; <次数> 次合成平均 <毫秒>`）不是一回事：后者是进程内
`QElapsedTimer` 只量 `Compositor::render()` 那段。两者分开标注，不混用。

必须交代的背景：测量过程中仓库被其它任务重新编译过（`compositor.exe` 时间戳从 13:43 变到 14:12，
体积也变了）。第 2、3 节的**主数据**全部在最后一次重建之后、同一个二进制哈希上采集，采集前后哈希
一致（`3E5E93CC3A4F` → `3E5E93CC3A4F`）。重建正忙时采到的一批明显偏高（见 2.3 第 3 条），单独列出，
不与主数据混合。

定稿前又用当时最新的二进制复核了一遍：`compositor.exe` 换成 `AD8D9F610E0A`（14:14 重建）后跑了 3 次
`--stroke`，仍然是"2 次合成、末次 `0 px`"，自报平均 48.9–51.1 ms、墙钟 257–263 ms，与 2.2 的表一致；
`core_tests.exe` 换成 `93AD8E52D7B1` 后仍是 `PASS: 0 failure(s)`（两组性能断言都在）。也就是说**下面的
数字对重建后的版本仍然成立**，但可追溯的哈希以表里这一行为准。

同一段时间里源码也在被别的任务改（`app/CanvasView.cpp` 14:10、`core/Psd.cpp` 14:11、
`app/MainWindow.cpp` 14:13、`tests/CoreTests.cpp` 14:16）。本文引用的行号是**定稿前（14:17–14:20）核对过**
的当前树，
代码结论（合成路径、检查点条件、缓存命中条件）也照着当时读到的实现写；如果这些文件再变，行号会漂，
但第 4 节的判断依据是函数名与条件本身，不是行号。

## 2. `--stroke`：反复运行的真实数字

### 2.1 它打印什么

```
$ .\build\compositor.exe --stroke samples\Demo.comp build\out.png
opened samples\Demo.comp: 1200x800, 8 layer(s)
composite 0 px in 0.0 ms; 2 composites averaging 49.7 ms
stroked and wrote build\out.png
```

三个字段分别是 `lastCompositePixels()`（最后一次合成新建的图层像素）、`lastCompositeMillis()`
（最后一次合成耗时）、`compositeCount()` 与 `compositeAverageMillis()`（累计次数与总时/次数），
见 `app/MainWindow.cpp:1694-1697`。

### 2.2 主数据（当前二进制，12 次）

| 次 | 墙钟 ms | 自报平均 ms | 次数 |
|---:|---:|---:|---:|
| 1 | 261 | 50.4 | 2 |
| 2 | 258 | 49.6 | 2 |
| 3 | 255 | 49.1 | 2 |
| 4 | 258 | 50.3 | 2 |
| 5 | 255 | 49.9 | 2 |
| 6 | 258 | 50.7 | 2 |
| 7 | 254 | 49.3 | 2 |
| 8 | 258 | 50.1 | 2 |
| 9 | 253 | 50.0 | 2 |
| 10 | 255 | 49.1 | 2 |
| 11 | 255 | 49.6 | 2 |
| 12 | 257 | 49.7 | 2 |

| 指标 | 最小 | 中位数 | 最大 |
|---|---:|---:|---:|
| 端到端墙钟 | 253.3 ms | 255.1 ms | 260.7 ms |
| 程序自报"平均每次合成" | 49.1 ms | 49.7 ms | 50.7 ms |
| 推导：单次冷合成（见 2.4） | 98.2 ms | **99.4 ms** | 101.4 ms |

12 次里最后一次合成都打印 `composite 0 px in 0.0 ms`，次数都是 2 —— 这不是巧合，是代码决定的（2.4）。

### 2.3 抖动从哪来

1. **一次运行只合成 2 次，其中一次是 0 成本的指纹命中。** 真正被计时的是那一次冷合成 ≈ 99.4 ms，
   只占端到端 255 ms 的 **39%**；剩下 61% 是进程启动（对照 `--panels` 中位数 50 ms）、窗口/字体/样式、
   1400×900 抓图与 PNG 编码。这部分固定开销本身的抖动会直接放大到墙钟上。
2. **文件缓存冷热。** 本轮第一次运行 308.8 ms，之后同一二进制的其余运行稳定在 250–260 ms
   （7 张 1200×800 的 PNG 第一次要从磁盘读）。
3. **CPU 争抢。** 仓库正在被并发编译/其它基准占用时，同一条命令变成自报平均 52.6–64.6 ms、
   墙钟 287–358 ms。这条尤其重要：`blendPremultiplied()` 走 `parallelForRows()`
   （`core/Surface.cpp:120-144`），会开满 16 个线程，而 12700H 是 6P+8E，满载时 P-core 被抢走，
   混合时间直接被拉长。
4. **分布尾部。** 早先那个二进制（13:43 版）跑了 15 次：墙钟 247.9 / 252.5 / 322.9（min/median/max），
   自报平均 47.9 / 48.9 / 82.5。两次离群（82.5、67.1）与并发负载同时出现，只是尾部，中位数不受影响。

### 2.4 为什么只有 2 次合成（代码事实）

- `--stroke` 的流程是：`openProject()` → `selectLayerNamed("Badge")` → 1 次按下 + 12 次移动 + 1 次抬起
  → `window.grab()`（`app/main.cpp:187-231`）。
- `openProject()` 里调一次 `rebuildComposite()`（`app/MainWindow.cpp:1161`）—— **这是唯一一次真正的
  冷合成**。
- `selectLayerNamed()` 里又调一次 `rebuildComposite()`（`app/MainWindow.cpp:1475-1488`），但它只改了
  `activeLayerID`；而 `fingerprint()` 只哈希画布尺寸和每层的 `layerFingerprint()`
  （`core/Compositor.cpp:402-415`），`activeLayerID` 不在其中 → 整幅指纹命中，`render()` 在
  `Compositor.cpp:82-83` 直接返回缓存画布，**一个像素都不画、一层都不混**。这正好解释打印的
  `0 px in 0.0 ms`。
- 画笔走的是**平铺笔迹**路径：`beginStroke()` 里 `m_tiledStroke = true` 之后
  `if (!m_tiledStroke) rebuildComposite();` 被跳过（`MainWindow.cpp:2116-2122`）；`continueStroke()`
  同样跳过（`2319-2320`）；`endStroke()` 只把 `m_strokeTiles.composite()` 写回图层，**整个函数没有调用
  `rebuildComposite()`**（`2323-2423`）。
- 所以：**笔画的每次移动都不合成**，实时反馈来自 `CanvasView::setStrokeOverlay()` 的叠层。这与
  `docs/PORTING.md` 第 2 节"笔画每次移动都要付这份代价"描述的已经不是同一套行为了。

由此，2.2 里那个"平均 49.7 ms"的含义要读准：因为另一次是 0.0 ms，**平均 × 次数 = 那一次冷合成的总时**
（`m_compositeMillisTotal / m_compositeCount`，`MainWindow.cpp:1694-1697`），即 **≈99.4 ms 一次冷合成**
（1200×800、8 层、实际绘制 6 层），**不是每帧合成成本**。

### 2.5 一个没下结论的观察

用同一窗口、同一文档、未选中 Badge 的 `--screenshot` 做基线，和 `--stroke` 的抓图逐像素比对：只有
**2897 个像素**不同，差异区域就是"选中框/选择虚线"（Badge 选中前后），**没有新增的笔迹像素**。这与
"提交笔迹后画布没有再合成"一致；但本次没有单独证明笔迹是否真的写进了图层（那需要改源码加打印，本次
不允许）。它不影响 2.2 的时间结论，只说明：**这个 CLI 并没有测到"笔画帧的合成成本"**。

## 3. 其它路径各跑一遍

全部在同一二进制上采集，`n` 是次数，数字单位 ms。

| 命令 | n | 最小 | 中位数 | 最大 | 它做了什么 |
|---|---:|---:|---:|---:|---|
| `--panels` | 5 | 49 | 50 | 57 | 只建主窗口，不打开工程（**启动基线**） |
| `--screenshot samples\Demo.comp` | 5 | 246 | 250 | 254 | 打开 + 冷合成 + 抓 1400×900 + 存 PNG |
| `--navigator samples\Demo.comp … 0.75` | 5 | 245 | 247 | 252 | 打开 + 冷合成 + 导航器缩略图 + 点击平移 + 抓图 |
| `--stroke samples\Demo.comp` | 12 | 253 | 255 | 261 | 打开 + 选中 + 13 个鼠标事件 + 抓图（见第 2 节） |
| `--render samples\Demo.comp`（无窗口） | 5 | 208 | 211 | 214 | 冷合成 + 1200×800 PNG 编码 |
| `--layerthumbs samples\Demo.comp` | 3 | 176 | 178 | 179 | 打开 + 8 张图层缩略图 |
| `--navigatorzoom samples\Demo.comp` | 3 | 195 | 202 | 202 | 打开 + 拖缩放滑杆 |
| `--developshot` | 5 | 1338 | 1342 | 1347 | 显影面板（图层像素分支）+ 固定等待循环 |
| `--rawsheet build\perf_fixture.dng` | 3 | 23 | 24 | 24 | 只建显影面板，不等待、不解码 |
| `--rawsheet-shot build\perf_fixture.dng` | 5 | 1349 | 1358 | 1363 | 显影面板（RAW 分支）+ 固定等待循环 |

`--rawsheet-shot` 的输入是 `--makedng` 生成的 16×16 合成 DNG（`build\perf_fixture.dng`），不是真实相机
文件 —— 这条在第 6 节再强调一次。

### 3.1 `--rawsheet-shot`：省掉的是"重复解码"

这条路径的真正设计在 `core/RawPreview.*`：解码一次（`developRaw()`，不带任何显影滑杆），把结果缩到
需要的最长边存起来，之后每次滑杆变动只在**同一个已解码副本**上重跑 grade；`RawPreview::decodes()`
就是给测试数"到底解码了几次"用的（`core/RawPreview.h:25`）。再往上，`RawDevelopDialog` 是**两档**：

- 滑杆还在动（`m_timer` 120 ms 单次触发）→ 用 `kQuickPreview = 380` 的小图 grade；
- 手停下来（`m_refineTimer` 260 ms）→ 用 760 的图再 grade 一次覆盖上去（`app/RawDevelopDialog.cpp:312-321, 707-737`）。

省掉的是：**每动一次滑杆就重解码一次 RAW**。这个省法在本次测量里体现不出来，因为
`--rawsheet-shot` 的 1.36 s 里 **1.32 s 是 main.cpp 里写死的等待循环**：40 轮 ×（`processEvents(50)` +
`QThread::msleep(20)`），下限就是 800 ms（`app/main.cpp:330-333`）。对照 `--rawsheet`（同一个对话框、
同一个文件、但不 show 也不等）只要 **24 ms**，说明解码 + 建面板在这份样张上几乎不花钱。
**所以 1358 ms 不能当成 RAW 解码性能读。**

### 3.2 `--developshot`：完全不解码

这条走的是"图层像素"重载：`m_sourceImage` 非空，`refreshPreview()` 走 `gradePreview()` 而**不碰**
`m_previewCache`（`RawDevelopDialog.cpp:715-717`），因此一次解码都没有；`gradePreview()` 只把 240×180
的渐变按 `maxDimension` 缩一次，再 `applyRawDevelop()`（`686-705`）。同样的两档（380 快 / 760 精）。
1342 ms 里绝大部分仍是那个固定等待循环；真正的 grade 在 240×180 上小到测不出来。

### 3.3 `--navigator`：省掉的是"整幅平滑缩放"

`updateNavigator()`（`MainWindow.cpp:1614-1658`）把合成结果缩到导航器宽度再画可见框。缩放用
`comp::downsampleForDisplay()`（`core/Thumbnail.cpp:68-88`）：缩比 > 2 时先用最近邻降到目标的两倍，
再做一次平滑缩放 —— 两步降采样，把 O(1200×800 × 核半径) 的平滑卷积压到小图上。

实测 247 ms 与 `--screenshot` 的 250 ms 只差 3 ms（中位数），两者都在同一次冷合成（≈99.4 ms）之后
→ **在这份 1200×800 文档上，导航器缩略图的成本被合成和启动掩盖，测不出 5 ms 以上的量**。它的真正价值
在交互时：笔画期间 `updateNavigator()` 有 80 ms 节流（`1616-1619`），`m_stroking` 为真且距上次刷新不足
80 ms 就直接返回，笔画结束后的那次刷新再补上。

### 3.4 其余对照

- `--render` 211 ms = 进程启动 + 打开 7 张 PNG + 一次冷合成 + PNG 编码，**没有窗口**，比 `--screenshot`
  少约 40 ms，与"窗口 + 抓图 + 保存"的差额一致。
- `--layerthumbs` 178 ms：同一文档打开后做 8 张 `layerThumbnail()`（`core/Thumbnail.cpp:24-66`），
  比 `--screenshot` 少的原因是它不抓窗口、不存 1400×900。
- `--navigatorzoom` 202 ms：多了滑杆驱动的若干次 `setCanvasZoom()`。
- `--screenshot` 250 − `--panels` 50 − 冷合成 99.4 ≈ **100 ms**，是"打开工程（解码 7 张 1200×800 PNG）+
  1400×900 抓图 + PNG 编码"的合计差额（没有再往下拆）。

### 3.5 `core_tests` 的两组性能断言

`build\core_tests.exe` 全套 **924–950 ms**，`PASS: 0 failure(s)`，其中：

```
ok   composite cost
ok   composite cache
```

它们断言的是**像素预算**而不是毫秒，所以不会因为机器快慢而飘：

- `composite cost`（`tests/CoreTests.cpp:8094-8125`）：200×200 文档 + 一个 40×40 图层，`paintedPixels()`
  为 1600；再加一个 40×40、放在 (900,900) 的**画布外**图层，渲染结果与之前逐像素相同，且
  `paintedPixels()` 仍是 1600 —— 画布外的图层一个像素都不分配。
- `composite cache`（`8462-8552`）：两个 60×60 图层在 120×90 画布上，第一次 7200 像素；同一缓存第二次
  **0** 像素；只改上层 → 3600；什么都没改 → `drawnLayers() == 0` 且 `paintedPixels() == 0`（整幅指纹命中）；
  设 `pinnedBelow = 1` 后 `compositedLayers()` 从 2 变 1，改底层又变回 2。

## 4. `render()` 的成本构成（代码事实）

### 4.1 整幅指纹缓存：命中就是"什么都不做"

`Compositor::render()` 第一件事是 `fingerprint()`（`core/Compositor.cpp:81-83`）：哈希画布宽高 + 层数 +
每层的 `layerFingerprint()`，后者混入图层 id、像素 `cacheKey()`、蒙版 `cacheKey()`、可见性、混合模式、
不透明度、`imageFile`、父/剪贴 id、`Transform` 全部数值、`maskPlacement`、以及 `passthrough` 的 JSON。
全同则直接返回 `m_cache->canvas`。实测代价 **0.0 ms / 0 px**（第 2 节每次运行的第二次合成）。

注意它哈希的是 `passthrough` 整体 —— 效果/调整的参数一变就会失效，这是"缓存不会说谎"的代价：取的是
JSON 哈希，不是逐字段语义比较。

### 4.2 层表面复用：`CompositeCache::surfaces` 只省"层绘制"

`paintedLayer()`（`Compositor.cpp:417-460`）只有在**像素 `cacheKey`、放置原点、尺寸、旋转、采样方式、
目标 box 尺寸**全都相同时才复用上一次的预乘表面，否则重新 `QPainter` 变换绘制，并把
`box.width() * box.height()` 累加进 `m_paintedPixels`。完全在画布外、或没有像素的图层直接返回一张空表面，
不计像素（这条由 `composite cost` 断言守着）。

省掉的只是 QPainter 的变换/重采样那一步。**混合、覆盖、调整层的遍历都不在缓存里**（见 4.4）。

### 4.3 检查点：按"单位"生效，非平铺文档也覆盖了

> **更新（本轮之后）**：下面这段描述的是**旧行为**（只对平铺文档生效）。检查点已改为"单位"粒度：
> 一次实际绘制调用 = 一个单位（单层，或一条剪贴栈连同被剪贴的层；调整层自成单位），
> 每个单位的指纹是**累计**的。`pinnedBelow` 指向被编辑的层并映射到它所属单位，该单位之前的快照
> 即可复用，所以 `samples\Demo.comp` 这种含文件夹 + 剪贴栈 + 调整层的文档现在同样生效。
> 实测平均合成由约 48.7 ms 降到约 44 ms；`golden_demo` / `golden_scenes` 与新增的
> "非平铺文档逐像素等同"断言证明像素未变。下面的旧描述留作对照。

`Compositor.cpp:105-141`（旧实现）：

- `flat` 的定义很严格：没有任何剪贴栈基（`stackBases.isEmpty()`）、**每个**图层都 `!isGroup`、
  没有 `maskSourceID`、且**没有**调整层（`adjustmentFor(i).has_value()` 会让 `flat = false`）。
- 只有 `flat && !keys.isEmpty() && desired > 0 && desired < keys.size()` 才看检查点；`desired` 就是
  `CompositeCache::pinnedBelow`，而它只在 `m_stroking && !m_strokeLayerID.isNull()` 时被赋值
  （`MainWindow.cpp:1685-1687`），也就是说**只有笔画进行中**。
- 前缀指纹（`saved.keys[0..desired)`）全部相同才从 `saved.canvas` 起步，`startAt = desired`，
  把下面那些层整段跳过；否则 `composited` 从 0 开始，`drawStack`/`drawLayer` **自底全部重来**。
- 顺带一个边界：`desired > 0` 意味着**在最底层（索引 0）上画，检查点不会生效**。

`samples\Demo.comp` 恰好是"最不适合**旧**检查点"的形状：1 个文件夹（Decoration）、1 个剪贴栈
（Ribbon + Ribbon Stripes）、1 个调整层（Levels 1）、还有带蒙版的图层 —— 旧判据下 `flat` 一定是
false，**这份文档的检查点在改造前从来没启用过**，每次真的重合成都是自底 6 层全量。
改造后它按单位切分（约 6–8 个单位），在 `pinnedBelow` 所指单位之前的快照可以复用。

### 4.4 每一层固定要付的逐像素成本

即使表面全部命中（`paintedPixels() == 0`），每层仍然要过这几遍：

| 步骤 | 代码 | 成本 |
|---|---|---|
| 覆盖图构造 | `coverageForLayer()` | 无蒙版时**已不再分配**（`coverageLimited()` 判据不成立就返回空 `QImage`，见 9.2）；有蒙版时才分配一张 box 大小的 `Grayscale8` |
| 覆盖乘到像素 | `composedLayer()` → `multiplyAlphaInPlace()`（`Surface.cpp:65+`） | 全 box 逐像素 8 位乘，走 `parallelForRows` |
| 混合 | `blendPremultiplied()`（`Blend.cpp:246-325`） | 全 box 逐像素：先 `qRed()/α` 除回直通，再每通道 `clamp01` 两次、一次浮点除法 `/outAlpha`，`double` 全程 |
| 调整层 | `adjustLayer()`（`287-342`） | **整幅画布** `target.copy()` + 两次 `convertToFormat()` + 全画布逐像素 `double` 混合 |
| 剪贴栈 | `drawStack()`（`181-255`） | 额外一张栈表面 + `coverageFromAlpha()` 全 box + 两遍 alpha 重写 + 最后整体混一次 |

### 4.5 结论：剩余热点是**逐层混合**，不是层绘制

三条证据拼在一起：

1. 第 2 节那次 `paintedPixels() == 0` 的合成耗时 **0.0 ms** —— 但那只证明"整幅指纹命中"很便宜，
   不证明"表面命中"很便宜；一旦有任何一层变了，指纹必然不命中。
2. 表面命中省掉的只是 `paintedLayer()` 里的 QPainter（4.2），而 4.4 里那三到五遍**全 box 逐像素遍历**
   照付；`paintedPixels()` 这个指标本身只统计被 QPainter 画过的像素，对混合成本**完全不敏感**。
3. 量级对得上：Demo.comp 一次冷合成 ≈99.4 ms，各层包围盒合计约 3.5 M 像素
   （1200×800 渐变 + 620² Glow + 940×190 Ribbon 栈 + 180² Badge + 1200×800 Brush Work + 整幅调整层），
   折算 ≈ **29 ns / 层像素**（按画布 96 万像素算则是 ≈0.10 µs / 画布像素 / 全 6 层）。
   `docs/PORTING.md` 记录的旧基线是 2.94 M 像素 / ~100 ms，同一量级 —— 说明这一年里"每像素成本"没怎么变，
   变的只是"哪些像素还要重算"。

换成一句可执行的判断：**继续优化层表面缓存（`CompositeCache::surfaces`）已经没有多少油水了；
下一刀要砍的是 `blendPremultiplied()` 和它旁边那几遍全 box 遍历。**

## 5. 后续建议

每条都写清"预期收益 / 风险 / 如何验证"。收益里的数字是按本机 99.4 ms 冷合成推算的量级，落地前必须实测。

### 5.1 非平铺文档的段级检查点

现在 `flat` 一票否决（文件夹、剪贴栈、调整层任一存在就退回全量）。做法：把检查点从"整幅扁平前缀"扩展成
"绘制顺序前缀 + 段边界"，允许在 `drawStack()` 之前、在调整层之前取快照，键仍用 `layerFingerprint()` 前缀。

- **预期收益**：Demo.comp 这种文档在 Badge 上画画，只需重算 1 层而不是 6 层，按 4.5 的折算大致
  99 ms → 20 ms 量级（`compositedLayers()` 会从 6 掉到 1~2，可以直接读）。
- **风险**：文件夹的 passthrough 不透明度、剪贴栈"整体以基底模式混入"、调整层作用于**整幅**画布 ——
  这三处的语义与"前缀快照"天然冲突，取错位置会静默出错像素；每个快照是一整张画布
  （1200×800×4 ≈ 3.84 MB，4000×3000 时 48 MB），段多了内存会跳。
- **如何验证**：`tests/CoreTests.cpp:8524-8551` 已经用 `compositedLayers()` 断言了平铺文档的 2→1→1→2；
  照着它加一个"含文件夹 + 剪贴 + 调整层"的用例，断言只在目标层变化时 `compositedLayers() == 1`，
  并用 `--render` 的导出 PNG 与金标准逐位比对。

### 5.2 调整层快路径

`adjustLayer()` 现在对整幅画布 `copy()` 一次、`convertToFormat()` 两次，再逐像素 `double` 混合。
做法：直接在直通画布上就地算（或维护一份预乘副本），把 copy/convert 去掉。

- **预期收益**：每个调整层每帧省 2×96 万次像素格式转换 + 1 次 96 万像素拷贝；Demo.comp 只有一个
  Levels 1，按 4.5 的量级估计能砍掉冷合成的 15–25%（需实测）。
- **风险**：直通/预乘往返的舍入会改金标准像素；`blendColor()` 是在**直通**颜色上算的（`Blend.cpp`），
  就地改写必须保持这个语义，尤其半透明调整层不能把软边"加厚"（`Compositor.cpp:320-327` 的注释就是为此）。
- **如何验证**：对 12 种 `Adjustment` 各渲染一次，与现有金标准 PNG 逐位比较；再用 `--render` 计时。

### 5.3 覆盖图（coverage）快路径

`coverageForLayer()` 无条件分配 box 大小的灰度图并 `fill(255)`，`composedLayer()` 再无条件
`multiplyAlphaInPlace()`，哪怕这个图层既没蒙版、没有文件夹蒙版、也没剪贴。

- **预期收益**：Demo.comp 上大约 2.4 M 像素/帧的分配 + 清零 + 逐像素乘法可以整段跳过（Gradient、
  Brush Work、Glow、Badge 都属于"无蒙版无剪贴"）。
- **风险**：`maskFile` 存在但 `maskEnabled == false`、文件夹蒙版要沿 `parentID` 链继承、剪贴覆盖要
  递归取基底 —— 判断条件写漏一个就是"蒙版突然失效"。
- **如何验证**：`composite cost`、`layer masks`、`adjustment layer in composite` 三组断言不动；
  再加一条"全无蒙版时 `paintedPixels()`/输出像素与旧路径逐位相同"的对比。

### 5.4 混合内核：整数化 + 线程池

`blendPremultiplied()` 每像素做一次 `qRed()/α` 除法、三次 `clamp01`、一次 `/outAlpha` 除法，全是
`double`；`parallelForRows()` 每次调用**新建** `std::thread`，`height < 64` 直接串行
（`Surface.cpp:120-144`），线程数上限写死 16。

- **预期收益**：逐像素浮点是 4.5 认定的主成本，定点化 + 避免重复除法通常能到 2–4×（必须实测，
  尤其 6P+8E 上开 16 线程未必更快）；线程池则省掉每层几次线程创建/回收。
- **风险**：舍入差异会动金标准像素，可能要把"逐位一致"降级成"≤1 色阶"；线程池涉及生命周期与异常安全。
- **如何验证**：同一文档 `--render` 输出 PNG 逐位比较 + 计时；先用本报告第 2 节的 `--stroke` 自报平均当
  回归基准（它只量 `render()`，不受窗口/抓图干扰）。

### 5.5 大图分块与视口裁剪

现在每次合成都是整幅画布（`makeStraightImage(manifest.width, height)`）加各层包围盒。

- **预期收益**：4000×3000 是 1200 万像素，按 4.5 的 ≈0.10 µs/画布像素 × 6 层外推约 1.2 s/次全量合成；
  只算视口可见块可以把滚动/画笔的工作集压到视口大小。
- **风险**：导出、缩略图、导航器、`--render` 仍然需要整幅，缓存与失效逻辑要分两套；分块的接缝处理是
  经典 bug 源（半透明边缘最明显）。
- **如何验证**：造一个 4000×3000 的工程（本次没做，需要写盘），对比分块前后 `--render` 输出逐位一致，
  同时用 `Get-Process` 采样峰值工作集（本次也没做）。

## 6. 没有测的部分

以下都**没有**数据，本文任何地方都不该被读成对这些的结论：

1. **真实鼠标交互帧率**。`--stroke` 用 `QCoreApplication::sendEvent()` 注入事件（`app/main.cpp:202-216`），
   而且平铺笔迹路径根本不重合成（2.4）；没有测"按住拖动时每帧多少毫秒"、有没有掉到 60 Hz 预算
   （16.7 ms）以下，也没有测画笔直径/缩放比对帧时间的影响。
2. **大图（4000×3000）的内存峰值**。本机没有这样的工程；没有用 ETW/VMMap 采样峰值工作集，也没有测
   4000×3000 下 `CompositeCache` 的常驻量（按 4 字节/像素粗算，单张画布 48 MB，但**这只是算术，不是测量**）。
3. **真实相机 RAW 的解码成本**。`--rawsheet-shot` 用的是 `--makedng` 生成的 16×16 合成 DNG；真实
   CR2/NEF/ARW 的 `readRawInfo()` / `developRaw()` 路径、以及 `RawPreview` 的"解码一次"在几十兆像素文件上
   到底省多少，都没有测。
4. **16 位深 / 浮点路径**（`core/DeepLayer.*`、`core/Exr.*`）的合成成本。
5. **PSD 导入、EXR 读写、CMYK 导出、文本/形状/效果（`renderEffects`）** 这些大头路径的耗时。
6. **多文档标签页、撤销历史**的常驻内存与切换成本。
7. **线程扩展性**：没有做 1/2/4/8/16 线程的对照（`parallelForRows` 上限 16，本机 20 逻辑核），
   也没测 P-core 与 E-core 混跑的影响 —— 只知道"有并发负载时明显变慢"（2.3 第 3 条）。
8. **显示合成**：本版是纯软件 raster，没有测 backing store 上传、高 DPI 缩放、真实显示器刷新。
9. **冷启动首帧**：只观察到"首次 308.8 ms vs 之后 ~255 ms"，没有把 DLL 加载/字体缓存单独拆开。
10. **长时间运行**的泄漏与性能退化；**MSVC / Release** 构建下的数字（本文只有 MinGW `RelWithDebInfo`）。

## 7. 复现命令

在仓库根目录、同一终端里：

```powershell
$env:PATH = 'A:\msys64\ucrt64\bin;' + $env:PATH
$env:QT_QPA_PLATFORM = 'offscreen'

# 1) 笔画跑分（打印 composite ... averaging ...）
1..12 | ForEach-Object {
    $t = Measure-Command { .\build\compositor.exe --stroke samples\Demo.comp "build\perf_stroke_$_.png" }
    "{0:N0} ms" -f $t.TotalMilliseconds
}

# 2) 各路径一遍
Measure-Command { .\build\compositor.exe --screenshot samples\Demo.comp build\perf_screenshot.png }
Measure-Command { .\build\compositor.exe --navigator samples\Demo.comp build\perf_navigator.png 0.75 }
Measure-Command { .\build\compositor.exe --developshot build\perf_developshot.png }
.\build\compositor.exe --makedng build\perf_fixture.dng
Measure-Command { .\build\compositor.exe --rawsheet build\perf_fixture.dng }
Measure-Command { .\build\compositor.exe --rawsheet-shot build\perf_fixture.dng build\perf_rawsheet.png }

# 3) 无窗口冷合成 + 两组性能断言
Measure-Command { .\build\compositor.exe --render samples\Demo.comp build\perf_render.png }
.\build\core_tests.exe | Select-String 'composite cost|composite cache|PASS|FAILED'
```

## 8. 交互帧率的间接测量

第 6 节第 1 条承认"真实鼠标交互帧率"没测。这一节**不改一行源码**，用现有 CLI 把这件事里能测的部分测掉，
并把测不到的部分划清楚界线。结论先写在前面：

> **仍然没有任何帧率数字。** 但可以把"按住拖动时会不会掉出 60 Hz 的 16.7 ms 预算"收窄成两个**已测**的量：
> **一次全量冷合成 97.8 ms**（≈5.9 个 60 Hz 预算）与 **15 个注入鼠标事件的合计 0–7 ms（上界 ≤17 ms）**。
> 也就是说：在这份文档上，帧预算的敌人不是"画布重绘 + 叠层"，而是**任何一次会触发 `rebuildComposite()` 的交互**。

本节所有数字都来自 `build\compositor.exe`，68,021,681 B，14:33 重建，SHA-256 前 12 位 `EA80E958BF98`
（与第 2 节主数据的 `3E5E93CC3A4F` 不是同一个二进制）；`QT_QPA_PLATFORM=offscreen`。计时器用
`[Diagnostics.Stopwatch]`（`Measure-Command` 内部就是它）而不是 `Measure-Command` 本身，因为要在计时的同时
捕获 stdout 里的 `composite … averaging …`。每批 5 次取中位数，另用一批 7 次复核（8.3 的两列）。

### 8.1 CLI 到底能注入什么、能测什么

| CLI | 注入事件 | 打印合成统计 | 抓图/存 PNG | 能否用来测帧 |
|---|---|---|---|---|
| `--stroke` | 是：1 press + 12 move + 1 release（`main.cpp:202-216`） | 是（`main.cpp:226-228` → `MainWindow.cpp:1694-1697`） | 抓 1400×900 + 存 PNG | 只能间接，见 8.4 |
| `--screenshot` | 否 | 否 | 抓 1400×900 + 存 PNG | 作为 `--stroke` 的基线 |
| `--render` | 否 | 否 | 无窗口，写 1200×800 PNG | 用来分离"打开工程 + 编码" |
| `--panels` | 否 | 否 | 否 | 启动基线 |
| `--layerthumbs` | 否 | 否 | 否 | 打开工程的上界锚点 |
| `--navigatorzoom` | 否（只调滑杆接口） | 否 | 否 | 不用 |
| `--watch` | 否 | 否 | 否 | 不用（只等文件变更） |

三条关键限制，都是读代码确认的：

1. **没有任何 CLI 打印 `paintEvent` 的次数或耗时。** `CanvasView::paintEvent`（`app/CanvasView.cpp:161`）
   整个函数里没有任何 `QElapsedTimer`、没有计数器，`app/CanvasView.cpp` 里全局也搜不到 `elapsed` 相关代码。
   → "帧时间"这个量在现有二进制里**根本不存在**，只能靠整进程墙钟与自报合成时间相减来逼近。
2. **注入事件的 CLI 不止 `--stroke`**（`--scrub`/`--transformpress`/`--autoselect`/`--filterline`/`--texttype`
   也 `sendEvent`，见 `main.cpp:205/249/710/785`），但只有 `--stroke` 同时打印合成计数与平均耗时，
   所以只有它能"墙钟 − 合成"对得上账。
3. **`--stroke` 的事件是直接投递的，不是排队等来的**：`QCoreApplication::sendEvent(canvas, &event)`
   （`main.cpp:205`）同步调用 `CanvasView` 的处理函数，12 次 move 之后各跟一次
   `QCoreApplication::processEvents()`（`main.cpp:212-215`）。所以它测的是"13 个事件连发批处理"的成本，
   **不是**"按 60 Hz 节拍连续拖动 1 秒"的成本 —— 两者差着事件队列、定时器与 present。

### 8.2 为什么 `--stroke` 测不到笔画帧成本（复核代码）

- `beginStroke()`（`MainWindow.cpp:1985`）里 `m_tiledStroke = true;`（`2117`），紧接着
  `if (!m_tiledStroke) rebuildComposite();`（`2121`）被跳过；`continueStroke()`（`2266`）同样
  `if (!m_tiledStroke)`（`2319`）挡住；`endStroke()`（`2323`）只把 `m_strokeTiles.composite()` 写回图层，
  函数体内没有 `rebuildComposite()`。
- 因此一次 `--stroke` 只合成 **2** 次：`openProject()` 的那次真合成，加 `selectLayerNamed()` 那次
  整幅指纹命中（每次运行都打印 `composite 0 px in 0.0 ms`，次数 2）。

再用抓图交叉验证（本次复现了 2.5 的观察，两次独立批次数字完全一致）：

- 同参数下 `--screenshot` 与 `--stroke` 的抓图差异 **2897 个像素**，包围盒 `(347,169)-(1008,812)`
  —— 一个 661×643 的虚线矩形边长 + 控制点，正是"Badge 选中框"，**没有一个像素是笔迹**。
- 两次独立 `--screenshot` 的 PNG SHA-256 前缀都是 `882371F5CD425E9D`，**逐字节相同** → 抓图是确定性的，
  所以上面那 2897 是真实的语义差异，不是渲染抖动。
- 连 `endStroke()` 之后都没有重合成，所以"提交笔迹"也没进抓图。

**结论：拖动期间每帧付的钱里，合成成本 = 0。** 这也意味着 `--stroke` 的墙钟里不含任何"笔画帧合成成本"。

### 8.3 测了什么、怎么测、数字

同一台机器、同一个二进制，两个独立时间窗各采一遍（窗口 1 按任务要求 n=5；窗口 2 n=7 用于复核）：

| 命令 | 窗口 1 中位数（n=5） | 窗口 2 中位数（n=7） | 窗口 2 范围 | 窗口 2 相对窗口 1 |
|---|---:|---:|---|---:|
| `--panels`（启动基线） | 53.0 | **51.3** | 49.8 – 59.9 | −1.7 |
| `--render`（无窗口：打开 + 冷合成 + PNG 1200×800） | 215.4 | **214.7** | 210.1 – 226.5 | −0.7 |
| `--layerthumbs`（打开 + 8 张缩略图 + 冷合成） | 181.6¹ | **175.2** | 174.7 – 178.6 | — |
| `--screenshot`（打开 + 冷合成 + 抓 1400×900 + PNG） | 248.9 | **247.0** | 245.2 – 250.8 | −1.9 |
| `--stroke`（同上 + 选层 + 15 个事件） | 251.7 | **253.5** | 251.4 – 258.9 | +1.8 |
| `--stroke` 自报"平均每次合成" | 49.2 | **48.9** | 48.3 – 50.4 | −0.3 |
| 推导：一次冷合成（平均 × 2） | 98.4 | **97.8** | 96.6 – 100.8 | −0.6 |

¹ 窗口 1 的 `--layerthumbs` 只跑了 5 次但夹在别的批次之间，作参考，主表用窗口 2。

两窗差 ≤1.9 ms，说明这批数字可重复；也说明第 2、3 节的结论对 14:33 重建后的二进制仍然成立。

**配对 A/B（n=10，交替跑，抵消时间漂移）**：`--stroke` − `--screenshot` 的中位数 **6.2 ms**，单对范围
**−2.9 … +17.2 ms**（10 对里 8 对为正、2 对为负）。窗口 2 的批内差是 6.5 ms，窗口 1 是 2.8 ms，
定稿前又用 8.6 的脚本重跑一遍（窗口 3：`--screenshot` 252.4、`--stroke` 251.3）得到 **−1.1 ms**。
四个值 2.8 / 6.5 / −1.1 / 6.2 摆在一起说明：**这个差值的大半就是噪声**，只能读成"≤17 ms 的上界"，
不能读成"每次移动 0.5 ms"这种点估计。

**拆账（窗口 2 中位数）**："墙钟 − 合成时间"能拆到哪一步：

| 段 | 怎么估 | 值 |
|---|---|---:|
| 进程启动（Qt 初始化、样式、字体、建主窗口，不打开工程） | `--panels` | **51.3**（占 `--stroke` 的 20.2%） |
| 一次全量冷合成（1200×800、8 层、实绘 6 层） | `--stroke` 自报平均 × 2 | **97.8**（38.6%） |
| 打开工程（7 张 1200×800 PNG 解码 + 建图层/面板） | `--layerthumbs − --panels − 冷合成` = **上界**（含 8 张缩略图） | **≤ 26.1** |
| 抓 1400×900 窗口 + 写 1400×900 PNG | `--screenshot − --panels − 冷合成` | **97.9**（38.6%） |
| 其中"1400×900 抓图+编码"比"1200×800 编码"多出的部分 | `--screenshot − --render`（打开工程被消掉） | **32.3** |
| PNG 编码本身（单值） | 只能界定：`--render − --panels − 冷合成 − 打开` ∈ [39.5, 65.6] | **估不出** |
| 15 个注入事件（含选层与 12 次 move） | `--stroke − --screenshot`（配对中位数） | **6.5**（2.6%） |

两个"估不出"和为什么估不出：

- **打开工程 与 PNG 编码粘在一起。** `--render` 只有"打开 + 合成 + 存 1200×800"一个总数，
  `--layerthumbs` 又混了 8 张缩略图，所以只能给出"打开 ≤ 26.1 ms"，编码跟着被夹在 [39.5, 65.6]。
  要拆开，得给 `--screenshot` 加 `--no-save` / `--save-only` 这类开关 —— 那属于改代码，本次不做。
- **抓图与编码也粘在一起。** 同一段代码 `window.grab()` 之后立刻 `grab.save(...)`（`main.cpp:219-223`），
  中间没有可插桩的出口。

### 8.4 这些数字能支撑什么、不能支撑什么

能支撑的三条（都有上面的数字或代码）：

1. **一次全量冷合成 97.8 ms = 5.9 个 16.7 ms 预算。** 如果哪天笔画路径回到"每次移动都重合成"
   （`docs/PORTING.md` 第 2 节描述的行为），按这个实测值推算就是 **≈10 fps**。这是**推算，不是测量**。
2. **画布重绘这条路便宜一个数量级以上。** 12 次 move + press/release + 选层的合计在 0–7 ms 一档
   （上界 ≤17 ms；平摊到每次移动 **≤1.4 ms**，最可能的值在 0.5 ms 以下）。`paintEvent` 里那些活
   （背景、棋盘格、`drawImage(target, ...)`、叠层）在这份 1200×800 文档上量不出来。
3. **瓶颈位置可以定位到 `rebuildComposite()` 的调用点，而不是 `paintEvent`。** 这与第 4 节"剩余热点是
   逐层混合"一致：帧本身不贵，贵的是"这一帧要不要重合成"。

**明确不能代表什么：**

- **不是帧时间，不是 fps，不是"拖动时每帧多少毫秒"。** 一次 `paintEvent` 的耗时从来没有被单独量过；
  没有帧间隔分布、没有 p95、没有掉帧计数。8.4 第 2 条那个 ≤1.4 ms 是"13 个事件的总时间 ÷ 12"，
  **不是**一帧的渲染时间，也不能当成"还有 16 ms 余量"的证据。
- **不是 60 Hz 意义上的任何东西。** `--stroke` 的 12 次 move 之间没有等待，是"注入一次、`processEvents()`
  一次"的连发；真实拖动是按节拍来的，队列、定时器、合并重绘都不在这次的日志里。
- **不含呈现（present）成本。** 平台是 `offscreen`，没有真实窗口、没有 vsync、没有 backing store 上传与
  合成器。真实显示器上 swap 与合成器的钱本次**一分都没付**，所以这里任何数都不能外推到真实帧率。
- **6.5 ms 这一档只配当上界。** 跨批次的漂移就有这个量级：`--screenshot pixelgrid` 产出的 PNG 与
  `--screenshot` **逐字节相同**（同 SHA-256 `882371F5CD425E9D`，因为 pixel grid 只在 `m_zoom >= 4.0`
  时才画，`CanvasView.cpp:223`），可两批中位数仍差 **13.9 ms**（248.4 vs 262.3）。同一次实验里
  `grid` 变体（改了像素）差 +5.5 ms，两者都落在漂移范围内 —— **"画一次叠加层"的成本用这套 CLI 根本量不出来。**
  所以 `--stroke − --screenshot` 只能读作"上界"，不能读作"每次移动 0.5 ms"。
- **zoom 那批不能读成"放大后更便宜"。** 基准 248.4、`zoom=1` 249.4、`zoom=2` 234.3、`zoom=4` 221.8、
  `zoom=8` 238.4（各 n=5）。看着像"放大更快"，但 `zoom=4` 的抓图 PNG 只有 **50,754 B**，基准是
  **249,230 B**：画面从"满是内容"变成"大面积纯背景"，PNG 编码成本被搅进来了。这条差值混合了绘制与编码，
  不做结论。
- **只覆盖一种文档。** 1200×800、8 层、默认笔刷、默认缩放；没有扫笔刷直径、缩放比、层数、文档尺寸。
- **机器状态会说话。** 同一批命令在仓库并发编译时（`cc1plus` 797 MB 工作集 + `ninja` + `cmake` 同时在跑）
  变成 `--stroke` 墙钟 **1233.5 – 1539.6 ms**、自报平均 353.7 – 574.4 ms（推导冷合成中位数 **872.4 ms**，
  是 97.8 的 **8.9 倍**）。任何帧率测量都必须在安静机器上做，否则量到的是编译器。

### 8.5 要真正测帧率需要什么（**已完成：见 `docs/BENCH.md` 与本文 9.4**）

按"最小改动、最大信息"排序：

1. **在 `CanvasView::paintEvent` 里加帧统计。** 用 `QElapsedTimer` 包住整个函数体，累计
   `count / sum / min / max`，并按 2/4/8/16/33 ms 做直方图；同时记录**相邻两次 `paintEvent` 的时间戳差**
   （那才是帧间隔）。进程退出时在 `--stroke` 的日志里多打一行：
   `paints N; paint p50/p95 ms; interval p50/p95 ms; over16.7 K`。这才是能回答"稳不稳 60 Hz"的数。
   `paintEvent` 目前干净得没有一行记时（`CanvasView.cpp:161`），加这个大约十几行，且只读不改变行为。
2. **加一个 `--strokebench <comp> <seconds> <hz>`。** 复用 `--stroke` 的 `sendEvent` 注入，但按固定节拍
   （例如 60 Hz、8 ms 一步）连跑 N 秒，每步记时间戳；结束打印实际节拍 vs 目标节拍、`paintEvent` 的
   p50/p95、以及"这一秒掉了几帧"。**只有等节拍才谈得上帧率**，8.3 的连发节奏测的是吞吐不是延迟。
3. **在真实平台上重复。** `QT_QPA_PLATFORM=windows`（或 macOS 上的真实 `NSView`），并用 PresentMon/ETW
   看真实 present 间隔；`offscreen` 的数字只能做"CPU 侧"参考，不能当体验。
4. **补一个"拖动会重合成"的场景。** 8.4 已经把矛头指向 `rebuildComposite()`：真该测的是"拖图块位置"、
   "拖不透明度滑杆"、"移动图层"这类**每次移动都重合成**的交互。现在没有任何 CLI 覆盖它们。
5. **扫参数矩阵**：笔刷 1 / 50 / 300 px、zoom 0.25 / 1 / 4 / 8、文档 1200×800 与 4000×3000、层数 8 / 50。
   8.4 已证明 zoom 单独扫会被 PNG 编码干扰，所以矩阵里要**关掉存图**（配合 8.3 说的 `--no-save`）。
6. **把上面做成回归。** 像 `core_tests` 的像素预算断言那样（第 3.5 节），断言"paint p95 < X ms"与
   "拖动 N 秒内掉帧 ≤ K"，否则没人会跑。

### 8.6 复现命令

```powershell
$env:PATH = 'A:\msys64\ucrt64\bin;' + $env:PATH
$env:QT_QPA_PLATFORM = 'offscreen'

# 8.3 的主表：每批 5 次取中位数（要同时拿 stdout，所以用 Stopwatch 而不是 Measure-Command）
foreach ($cmd in @('panels','render','thumbs','screenshot','stroke')) {
    $cli = switch ($cmd) {
        'panels'     { @('--panels') }
        'render'     { @('--render','samples\Demo.comp','build\p8_render.png') }
        'thumbs'     { @('--layerthumbs','samples\Demo.comp') }
        'screenshot' { @('--screenshot','samples\Demo.comp','build\p8_shot.png') }
        'stroke'     { @('--stroke','samples\Demo.comp','build\p8_stroke.png') }
    }
    $w = 1..5 | ForEach-Object {
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $out = & .\build\compositor.exe $cli 2>&1
        $sw.Stop()
        [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
    }
    $s = $w | Sort-Object
    $med = $s[[int][math]::Floor($s.Count / 2)]
    $comp = ($out | Out-String) -replace '\s+', ' '
    "{0,-11} runs=[{1}] med={2} | {3}" -f $cmd, ($w -join ', '), $med, $comp
}

# 配对 A/B：交替跑，抵消时间漂移（8.3 的 6.2 ms 就是这么来的）
1..10 | ForEach-Object {
    $a = Measure-Command { .\build\compositor.exe --screenshot samples\Demo.comp build\p8_ab_shot.png }
    $b = Measure-Command { .\build\compositor.exe --stroke samples\Demo.comp build\p8_ab_stroke.png }
    "shot={0:N1} stroke={1:N1} delta={2:N1}" -f $a.TotalMilliseconds, $b.TotalMilliseconds,
        ($b.TotalMilliseconds - $a.TotalMilliseconds)
}

# 交叉验证"笔迹没进抓图"：两次 --screenshot 的 PNG 应逐字节相同，与 --stroke 的差应只有选中框
(Get-FileHash build\p8_ab_shot.png).Hash
(Get-FileHash build\p8_stroke.png).Hash
```

注意：跑之前先确认机器安静（`Get-Process cc1plus,ninja,cmake` 应为空），否则会得到 8.4 最后一条那种
8.9 倍的数。

## 9. 两个已落地的改进

### 9.1 截图等待改为轮询

第 3.1/3.2 节指出 `--developshot` 与 `--rawsheet-shot` 的 1.3 s 里几乎全是 `main.cpp` 写死的
40 × (processEvents(50) + msleep(20))。现已改为**轮询到预览就绪**（`RawDevelopDialog::hasPreview()`
判断预览标签是否已有 pixmap，最多等 2 s），再固定等 400 ms 让 260 ms 的 refine 定时器跑完。

| 命令 | 改前（中位数） | 改后（3 次） | 说明 |
|---|---:|---|---|
| `--developshot` | 1342 ms | 881 / 863 / 892 ms | 省约 460 ms；余下是 120 ms 快预览 + 400 ms refine + 抓图与 PNG |
| `--rawsheet-shot` | 1358 ms | 1065 / 1062 / 1067 ms | 省约 290 ms；另含一次 600×600 DNG 解码 |

等待的**目的**也随之变诚实：等的是"预览已经画出来"，不是一个猜出来的数字。

### 9.2 无蒙版图层不再分配整盒覆盖图

第 4.4 节列的"每层固定要付的逐像素成本"里，`coverageForLayer()` 对**没有蒙版**的层也会分配一张
box 大小的 `Grayscale8` 并填 255。现在加了 `coverageLimited(index, parts)` 结构判据（自身蒙版 /
祖文件夹蒙版 / 剪贴基底，条件与旧代码的三处守卫逐条对应），不满足就返回**空 `QImage`** 表示"全通"，
调用方（`multiplyCoverage` / `composedLayer` / `drawStack` / `adjustLayer`）各自按空值走恒等路径。

等价性有像素级证据（不是推理）：`--render samples\Demo.comp` 与 `make_scenes` 的六个场景
（混合模式、蒙版、几何、笔迹、调整层、滤镜）**全部逐字节相同**，`--stroke` 抓图 SHA-256 相同；
`core_tests` 124 组全过。效果是同一条 `--stroke` 命令自报的"2 composites averaging"从
约 **53.6 ms 降到约 43.8 ms**（−18%；测量时机器上有其它构建，数值取近似）。

'### 9.2b 调整层快路径（已落地）

`comp::isIdentity(const Adjustment &)` 对**能可靠判定恒等**的调整类型返回 true（HueSaturation/Levels/Curves/Exposure/Grain/ColorBalance），
对**不敢猜**的返回 false（GradientMap/Invert/BlackWhite/高斯/动感模糊/噪点）。`Compositor::noOpAdjustment()` 在
"不透明度 0"或"恒等且混合模式为 Normal"时整层跳过（非 Normal 模式不跳：Difference 会把自身折成黑）。
`adjustment fast path` 组断言：恒等调整层输出与**没有该层**逐字节相同且 `compositedLayers()` 更少；
非恒等层确实改变画面；不透明度 0 的不改变；恒等层配 Difference 仍参与合成。

### 9.3 现在能量到真正的绘制耗时了'

第 8.5 节说要真测帧时间，"最小改动是给 `paintEvent` 加计时"。这一项已经落地：
`CanvasView::paintEvent` 现在把整次绘制包起来计时（`paintStats()`），保留最近 600 个样本，
`--stroke` 结束时打印 `paints N, median ... ms, max ... ms, median gap ... ms`。

`samples\Demo.comp`（1200×800、8 层）三次运行：

| 运行 | paints | 中位 | 最大 | 相邻绘制间隔中位 | 同次自报合成平均 |
|---|---:|---:|---:|---:|---:|
| 1 | 3 | 2.0 ms | 2.3 ms | 7.5 ms | 48.7 ms |
| 2 | 3 | 2.3 ms | 3.1 ms | 8.7 ms | 54.7 ms |
| 3 | 3 | 1.7 ms | 3.1 ms | 8.0 ms | 49.3 ms |

**这张表回答了一个此前只能猜的问题：绘制本身约 2 ms，而一次冷合成约 97 ms。** 也就是说
"画面重绘"不是瓶颈，任何触发 `rebuildComposite()` 的交互才是；一旦合成进入缓存或检查点路径，
绘制这 2 ms 就是全部成本。

仍然**不能**据此说"帧率是 X"：`--stroke` 只产生 3 次绘制（注入的 12 次移动走图块覆盖层），
间隔中位数反映的是注入节奏而不是用户拖动的节奏，而且仍是 `offscreen`（没有 present/vsync）。
要得到交互帧率分布，还需要按 8.5 节那样做**节拍注入** —— 这一项也已经落地（`--strokebench`），
细节与数字见 [BENCH.md](BENCH.md)。

### 9.4 节拍注入：真实的交互帧数据

`--strokebench <project.comp> <out.png> [hz] [seconds]` 按固定节拍注入 `press → N×move → release`，
用事件过滤器观察 `QEvent::Paint` 得到间隔分布。`samples\Demo.comp`（1200×800、8 层），每次 2 秒：

| 注入节拍 | 事件 | 绘制 | 绘制中位 | 绘制最大 | 间隔 p95 | 间隔最大 |
|---:|---:|---:|---:|---:|---:|---:|
| 120 Hz | 242 | 243 | 2.4 ms | 4.7 ms | 8.6 ms | 13.8 ms |
| 240 Hz | 482 | 483 | 2.1 ms | 5.6 ms | 4.3 ms | 6.7 ms |
| 480 Hz | 962 | 600 | 1.9 ms | 4.9 ms | 2.9 ms | 5.2 ms |

三件事因此可以确定地说：**绘制中位 1.9–2.4 ms**（120 Hz 预算 8.33 ms 内余量充足）；**120/240 Hz 下
每个事件都换来一次绘制**（没有丢帧）；**480 Hz 出现事件合并**（962 → 600，是 Qt 的正常合并，不是瓶颈）。
全过程 `rebuildComposite` **一次都没被触发**，所以这些数字是纯绘制成本，不含合成。
它们**不是 fps**：`offscreen`、无 present/vsync、注入是节拍而非人手，这三点在 CLI 输出里与
[BENCH.md](BENCH.md) 里都写明了。

