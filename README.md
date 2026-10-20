# Compositor Universal

Compositor 的 Qt 6 / C++20 跨平台实现，位于原 Swift 工程内的 `universal/`，与原版并存、互不影响。

原版（macOS，SwiftUI + AppKit + Metal）：`../Compositor.xcodeproj`
本版（Windows / macOS / Linux，Qt 6 + QRhi）：本目录

## 设计要点

- **算法层（`core/`）只有一份源码**，三平台同源编译。它允许 Qt Core 与 Qt Gui（`QImage`、`QPainter`、`QTransform`），**禁止** Qt Widgets、QML、`QPixmap`、以及任何 `_WIN32` / `__APPLE__` 平台分支——由 `core_purity` 构建目标强制检查，违反即编译失败。
- **alpha 约定**：文档画布是直通（非预乘）RGBA8888，因为 Photoshop 的混合模式定义在直通颜色上；QPainter 画进预乘表面，混合器逐像素除回 alpha。两者只在 `Surface.h` 一处相遇。
- **文件格式与原版完全一致**：`.comp` 是「manifest.json + images/」，版本 1–14 可读，写版本 14。本版尚未实现的字段（调整层、图层效果、可编辑文字、形状样式）原样透传，保存时不丢失。
- **合成语义**按原版实现：自下而上、直通 alpha、sRGB 伽马域混合、文件夹直通而透明度相乘、蒙版相乘覆盖、剪贴蒙版整栈按基底模式一次性混合。

## 构建

```sh
# Windows (MSYS2 UCRT64 工具链，本机已验证 g++ 16.2 / Qt 6.11.2 / CMake 4.4)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DCMAKE_PREFIX_PATH=A:/msys64/ucrt64 -DBUILD_TESTING=ON
cmake --build build

# macOS / Linux 同一份 CMakeLists，把 CMAKE_PREFIX_PATH 指向 Qt 6 安装位置即可
```

产物：

- `build/app/compositor.exe` —— 应用；可直接 `compositor path/to/Project.comp` 打开工程
- `build/tests/core_tests.exe` —— 算法回归（`ctest --test-dir build`）

## 依赖

必需：CMake ≥ 3.21、支持 C++20 的编译器、Qt 6.5 以上（`Core` + `Gui`；`Widgets` 只有 `app/` 用）。

可选的两块能力由 CMake 探测，**找到就编译对应实现文件，找不到就编译空实现**——共享源码里没有任何特性宏：

| 能力 | 需要的组件 | 没有时的表现 |
|---|---|---|
| 内嵌 ICC 配置 → sRGB（`ColorConvertLcms.cpp`） | lcms2 | `ColorConvertPlain.cpp`：配置不应用，PSD 数字按 sRGB 读，并给一条提示 |
| GPU 画布（`GpuCanvasRhi.cpp`） | Qt RHI 私有头 + `qsb` + Vulkan | `GpuCanvasNone.cpp`：`--gpucheck` 打印 `skipped` 并通过 |

### Windows（MSYS2 UCRT64）

```sh
# 在 MSYS2 的 UCRT64 终端里
bash tools/setup-msys2.sh
```

装的包：`mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,python,qt6-base,lcms2}`，可选的 GPU 部分是
`{vulkan-headers,vulkan-loader,shaderc,glslang,qt6-shadertools}`（`qsb.exe` 来自 qt6-shadertools）。

### Linux（Debian/Ubuntu）

```sh
sudo bash tools/setup-linux.sh
```

同等内容：`build-essential cmake ninja-build qt6-base-dev qt6-base-dev-tools libgl-dev python3`，
可选 `liblcms2-dev libvulkan-dev glslang-tools`。

**WSL 上的无桌面运行**（本机实测：Debian 13.7 / Qt 6.8.2 / GCC 14.2）：

```sh
wsl --install -d Debian                 # 首次；本机是导入 Docker 官方 rootfs 后用 wsl --import 装上的
sudo bash tools/setup-linux.sh          # 装依赖（脚本会为 WSL 打开 apt 的 IPv4）
cmake -S . -B build-linux -DBUILD_TESTING=ON
cmake --build build-linux --target core_tests -j"$(nproc)"
QT_QPA_PLATFORM=offscreen ./build-linux/tests/core_tests    # 136 组，全绿
```

WSL 里没有桌面，所以只跑核心测试；GUI 部分需要 X/Wayland 会话。


## 当前状态（里程碑 1）

| 能力 | 状态 |
|---|---|
| `.comp` 读取 / 保存（原子替换） | ✅ |
| 图层、文件夹、可见性、透明度 | ✅ |
| 24 种混合模式（PS 公式） | ✅ |
| 图层蒙版 / 文件夹蒙版 / 剪贴蒙版 | ✅ |
| 画布：缩放、平移、适配、棋盘透明 | ✅ |
| 图层树（勾选可见性，实时重绘） | ✅ |
| 多文档 | ✅ 一个工程一个标签页，各自的撤销栈与选区，关闭前询问保存 |
| 标尺/网格/参考线 | ✅ View 菜单开关；标尺随缩放换刻度，参考线来自 `.comp` 的 guides |
| 变换手柄 | ✅ 选中图层显示缩放/旋转手柄，拖动即改几何（一次拖动一条历史） |
| 旋转画布 | ✅ 90°/180°/270°，图层随动、参考线换轴、不重采样 |
| Trim | ✅ Image › Trim，按可见图层实际绘制范围收边 |
| 全屏 / 参考线 | ✅ View › Full Screen（F）；New Guide… / Clear Guides，参考线存档到 `.comp` |
| 吸附 | ✅ 移动图层吸附参考线与画布边缘/中线（6 屏幕像素，可关） |
| 参考线拖动 | ✅ 从标尺拖出新建、拖动移动、拖回标尺删除 |
| 像素剪贴板 | ✅ Ctrl+X / Ctrl+Shift+C / Ctrl+Shift+V，按选区覆盖度复制、剪切、粘贴成新图层 |
| 图层复制粘贴 | ✅ Ctrl+C / Ctrl+V，可跨工程；文件夹连内容、剪贴关系重映射、重名自动编号 |
| 图层管理 | 🔶 新建/复制/删除/重命名/Merge Down（⌘E）/Flatten Image；树内拖放与跨工程复制待做 |
| 图层蒙版 | 🔶 添加（全白或按选区）/删除/反相/应用/启用；可在蒙版上直接画笔（Layer › Paint on Mask） |
| 导出 JPEG | ✅ 去透明压白底，质量 90（File › Export JPEG…） |
| 调整层 | ✅ 12 种全部（Invert / Levels / Curves / Exposure / Gradient Map / Grain / Black & White / Color Balance / Hue-Saturation / Gaussian Blur / Motion Blur / Add Noise） |
| 图层效果（描边/投影/发光…） | ✅ 6 种全部（CPU 渲染；原版在 Metal 上跑，本版后续接 QRhi） |
| PSD / PSB 导入 | 🔶 8 位 RGB：图层、文件夹、蒙版、混合模式、剪贴、RAW/PackBits 通道；ZIP/16 位/CMYK/Photoshop 调整记录未实现（导入时会明确提示） |
| 滤镜 | 🔶 19 种里 18 种可运行（含内容识别填充滤镜）；Camera Raw 与 Remove Background 需外部解码/模型 |
| 选区 | 🔶 矩形/椭圆/自由套索/多边形套索 + 并/减/交/羽化/扩展/收缩（core 全覆盖） |
| 命令面板 | ✅ Ctrl+F 模糊搜索全部命令并执行 |
| 快捷键 | ✅ Edit › Keyboard Shortcuts…：分组列出、逐条改键、冲突检测、单条/全部复位，立即生效并持久化 |
| 魔棒 | ✅（W）容差 + 参考色半径 + 全局/连通；**直接用原版 C 内核 `wand_mask`**，选区结果与原版一致 |
| 色彩范围 | ✅ Edit › Color Range…（取色/模糊度/反相），原版 `color_range_mask` 内核 |
| 导出 | ✅ PNG、JPEG、16 位 PNG、TIFF、PDF、EXR（自写 half 写入器）、CMYK TIFF（设备色，无 ICC） |
| 三平台构建 | ✅ CMake presets + GitHub Actions 三平台 CI（Windows 实测，mac/Linux 待首跑） |
| 金标准像素回归 | ✅ 两个 ctest 门槛：`golden_demo`（示例工程）与 `golden_scenes`（混合模式矩阵/蒙版剪贴/几何/笔刷四场景，逐字节自比）；跨实现基线待 Mac |
| 选区轮廓 | ✅ 原版 `wand_trace` 描边环（外环顺时针、洞逆时针），比包围盒更精确 |
| 导入图片 | ✅ File › Import Images… 多选，每个文件成一层 |
| 移动图层 | 🔶 Move 工具拖动（一条历史），吸附待做 |
| 撤销 / 重做 | ✅ 快照式（写时复制 + 像素预算），Ctrl+Z / Ctrl+Shift+Z |
| 画笔 / 橡皮 | ✅ 直径、硬度、不透明度、颜色；选区限幅；图层缩放换算；一笔一条历史 |
| 吸管 / 抓手 / 缩放 | ✅ |
| 画布与图像几何 | ✅ Canvas Size、Image Size（重采样）、Crop to Selection、Flip Canvas/Layer；图层数值变换（位置/尺寸/角度） |
| 修复画笔 | ✅ Spot Healing（J）：原版 PatchMatch 内核（内容感知/纹理/邻近三模式在 core），UI 用内容感知模式 |
| 渐变工具 | ✅（G）线性/径向拖拽，画笔色淡出到透明，受选区限幅 |
| 形状工具 | ✅（U）矩形/椭圆、抗锯齿填充、受选区限幅 |
| 涂抹 | ✅（R）沿笔触拖动颜色，受选区限幅 |
| 裁切工具 | ✅（C）拖拽框选后裁切画布 |
| 图层排序 | ✅ 图层树拖放，按视觉顺序重写 manifest（非法顺序自动回滚） |
| 仿制图章 | ✅（S）Alt+点击设源，对齐采样，从笔触快照取样，受选区限幅 |
| 文字工具 | 🔶（T）放置文字为光栅图层；文字不可再编辑，排版与 Core Text 非逐像素等同 |
| 选区轮廓 | ✅ 魔棒/色彩范围用原版 `wand_trace` 真实轮廓环绘制 |
| 对象选择 | ⬜ 需分割模型，不属可移植范围 |

功能总台账见 [docs/FEATURES.md](docs/FEATURES.md)，移植方法与取舍见 [docs/PORTING.md](docs/PORTING.md)。
