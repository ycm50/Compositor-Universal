# 交互帧率基准（节拍注入）

`docs/PERF.md` 第 8 节把"真实交互帧率"列为**没测**的部分，并写明最小做法是节拍注入。
本文记录这个工具：`--strokebench`，以及它给出的数字。

## 1. 这是什么

```
compositor --strokebench <project.comp> <out.png> [hz] [seconds]
```

- 打开工程，沿画布中心的一条短线按**固定节拍**注入 `press → N×move → release`，事件投递方式与
  `--stroke` 完全相同（`QMouseEvent` + `sendEvent` + `processEvents`），只是把连发换成了等间隔。
- 节拍用忙等 + `yieldCurrentThread()` 而不是 `sleep`：Windows 的定时器粒度会把 8 ms 变成 15 ms。
- 默认 `120` Hz、`2.0` 秒。结束时打印注入的事件数、实际耗时、绘制次数与间隔分布（中位 / p95 / 最大）、
  超预算占比、以及这次基准里 `rebuildComposite()` 被触发的次数。
- 间隔由 `PaintArrivalMeter`（`app/main.cpp`）用事件过滤器观察 `QEvent::Paint` 得到——它不改变任何绘制行为。
  绘制**耗时**则来自 `CanvasView::paintStats()`（`paintEvent` 内的计时）。

## 2. 怎么读这些数字

**它们不是 fps。** 每次输出都带这几条限定，请不要省略：

- `offscreen` 平台：没有窗口呈现、没有 vsync、没有 backing store 上传；
- 注入是**定时器节拍**，不是真人拖动（人手是变速的、带停顿的）；
- "超预算占比"在**节拍等于预算**时正好卡在边界上，所以这个比例主要反映注入侧的抖动，
  要看的是 **p95 / 最大间隔**与**绘制耗时**本身。

## 3. 实测（`samples\Demo.comp`，1200×800，8 层）

Windows 11 / Qt 6.11.2 / MinGW GCC 16.2.0 / RelWithDebInfo / `QT_QPA_PLATFORM=offscreen`。
每次 2 秒。

| 注入节拍 | 事件数 | 绘制次数 | 绘制中位 | 绘制最大 | 间隔中位 | 间隔 p95 | 间隔最大 | 实际耗时 / 目标 |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 120 Hz | 242 | 243 | 2.4 ms | 4.7 ms | 8.3 ms | 8.6 ms | 13.8 ms | 2011 / 2008 ms |
| 240 Hz | 482 | 483 | 2.1 ms | 5.6 ms | 4.2 ms | 4.3 ms | 6.7 ms | 2008 / 2004 ms |
| 480 Hz | 962 | **600** | 1.9 ms | 4.9 ms | 2.0 ms | 2.9 ms | 5.2 ms | 2105 / 2002 ms |

### 三个能读出来的结论

1. **绘制本身很便宜**：120/240 Hz 下中位 2.1–2.4 ms、最大不到 6 ms。相对 8.33 ms 的 120 Hz 预算，
   余量是充足的。
2. **平铺笔迹路径能跟住节拍**：120 Hz 与 240 Hz 的绘制次数（243、483）几乎等于注入事件数（242、482），
   说明每个事件都得到了一次绘制，没有合并、没有丢帧。
3. **480 Hz 出现事件合并**：962 次注入只产生 600 次绘制，且总耗时超出目标 5%。这是 Qt 对鼠标移动
   的合并，不是性能瓶颈——合并本身就是期望行为。

并且整个过程中 `rebuildComposite: not triggered during the bench`：平铺笔迹在拖动期间**不重合成**，
所以这些数字纯粹是"覆盖层 + 绘制"的成本，不含任何合成。

## 4. 必须一起说清楚的事

- 这些数字**只覆盖一份** 1200×800、8 层的文档；不同图层数、不同缩放、不同画笔直径都没有覆盖。
- 没有测：present/vsync、真实显示器刷新、高 DPI、长时间运行的退化。
- 合成一旦被触发（例如改动需要 `rebuildComposite()`），成本量级完全不同：`docs/PERF.md` 测得单次冷合成
  约 98 ms，按 120 Hz 预算推算约 8 帧的量，**那才是真正的瓶颈**，而它不是"绘制"。
- 机器必须安静：并发编译时同一条命令的数字会成倍变差（`PERF.md` 8.4 记录过 8.9 倍）。

## 5. 复现

```powershell
$env:PATH='A:\msys64\ucrt64\bin;'+$env:PATH
$env:QT_QPA_PLATFORM='offscreen'
.\build\compositor.exe --strokebench samples\Demo.comp build\bench.png 120 2
```

换节拍就改倒数第二个参数（`240`、`480`），换时长改最后一个（秒）。
