# 在 macOS 与 Linux 上第一次跑（以及重录金标准）

这份文档记录**只能在外平台做**的两件事：三平台 CI 的第 2、3 条腿，以及金标准像素基线的重录。
它们在本机（Windows）做不了，所以这里给的是**可照抄的步骤 + 预期结果 + 失败时看哪里**，
而不是"已完成"。

当前状态：`universal/` 的构建与 26 项 ctest **只在 Windows / MinGW + Qt 6.11.2 上跑过**；
macOS 与 Linux 从未真机验证。`.github/workflows/build.yml` **已经**是三平台矩阵
（Windows MSVC / macOS 14 / Ubuntu 24.04，Qt 6.7.2 + Ninja），所以缺的不是工作流，而是**第一次真实运行**。

一处必须先验证的版本差：本机是 **Qt 6.11.2**，CI 固定 **6.7.2**（项目最低要求是 6.5，见
`CMakeLists.txt` 的 `find_package(Qt6 6.5 REQUIRED ...)`）。**代码只用 6.5 就有的 API 这一点没有被
6.7.2 真机验证过**，首跑若报某个符号不存在，就是这里。

---

## 1. macOS 首跑

### 1.1 依赖

- Qt 6.9 或更高（`brew install qt`，或官方安装器）。ARM 与 Intel 都要能编。
- CMake ≥ 3.24、Ninja（`brew install cmake ninja`）。
- 不需要 Xcode 工程：这条腿用 CMake + Ninja，与原版 `.xcodeproj` 无关。

### 1.2 配置与构建

```bash
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH="$(brew --prefix qt)" -DBUILD_TESTING=ON
cmake --build build
```

预期的第一处风险：**`core_purity` 与 `platform_neutrality` 两道门禁**。

- `core_purity`（`cmake/CheckCorePurity.cmake`）检查 `core/` 只用 Qt Core/Gui/STL、且无平台 ifdef；
- `platform_neutrality`（`tools/check_platform_neutrality.py`）扫整棵树，禁止 `_WIN32`/`__APPLE__`/
  `_MSC_VER`、平台头（如 `<windows.h>`）与 `QProcess`/`system()`/`popen()`。

> 这两个目标在**每个平台构建时都会跑**，所以 macOS 上它们应当是**绿的**；如果红了，说明有人加进了
> 平台相关代码，按报错的文件:行删掉即可——这正是它们存在的意义。

### 1.3 跑测试

```bash
ctest --test-dir build --timeout 120 --output-on-failure
```

预期 **26/26 通过**。已知会因平台不同而表现不同的两项：

| 测试 | 可能的表现 | 处理 |
|---|---|---|
| `golden_demo` / `golden_scenes` | **几乎必然失败**：字体栅格（FreeType vs CoreText）、HarfBuzz 版本、抗锯齿都不同 | 见第 3 节重录基线 |
| `rawsheetshot` | 若 Qt 的 `QT_QPA_PLATFORM=offscreen` 在 macOS 不可用，需要改用 `minimal` | `QT_QPA_PLATFORM=minimal ctest ...` |

### 1.4 需要记录下来的信息

首跑通过后，把这几项写回本文：

- Qt 版本、编译器版本、macOS 版本、CPU 架构；
- `ctest` 的最终计数与失败项；
- 若 `golden_*` 需要重录，记录重录前后的差异像素数与目视结论。

---

## 2. Linux 首跑

### 2.1 依赖

```bash
sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-base-dev-tools
```

（或 `dnf`/`pacman` 的同名包；Qt ≥ 6.9。）

### 2.2 配置、构建、测试

```bash
cmake -S . -B build -G Ninja -DBUILD_TESTING=ON
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --timeout 120 --output-on-failure
```

### 2.3 Linux 特有的预期差异

- **`QT_QPA_PLATFORM=offscreen` 需要有 `libqt6gui` 的 offscreen 插件**；若报
  "could not find or load the Qt platform plugin offscreen"，装 `qt6-base-dev` 的插件包，
  或改用 `-platform minimal`。
- 无显示服务器时，任何 `window.show()` 都依赖 offscreen/minimal；CI 里不要用 `xvfb-run` 掩盖问题，
  优先确认 offscreen 可用。
- 字体：容器里常缺少 CJK 字体，涉及中文的截图测试会不一样（本仓库的测试里没有依赖中文字形的断言，
  但 `textpreview` 一类若新增断言需注意）。

---

### 2b. Linux 已经在本机 WSL 里跑通了核心（2026-10 记录）

本机 WSL 原本没有任何发行版，`wsl --install -d Debian` 与 `--web-download` 都在下载阶段被重置。
最后走的路子是：从 Docker Hub 拉官方 Debian rootfs 层，再 `wsl --import` 导入（不需要管理员），
然后 `tools/setup-linux.sh` 装依赖。实测环境：**Debian 13.7 / Qt 6.8.2 / GCC 14.2 / CMake 3.31.6**。

跑通的命令与结果：

```
cmake -S . -B build-linux -DBUILD_TESTING=ON
cmake --build build-linux --target core_tests -j"$(nproc)"
QT_QPA_PLATFORM=offscreen ./build-linux/tests/core_tests
  -> 136 组，PASS: 0 failure(s)
python3 tools/check_doc_counts.py        -> 136 组 / 29 项
python3 tools/check_tests_registered.py  -> 136 runners
python3 tools/check_platform_neutrality.py -> 157 文件
```

WSL 没有桌面，所以这里只覆盖核心与文档自检；GUI 的部分仍需真实 Linux 桌面会话。
**GCC 在这里还抓到一个 MSVC/MinGW 没报的错**：新增 `ShapeKind::Line` 后 `shapeKindName()` 的
switch 没有对应分支（`-Wswitch`），已补上，否则直线形状存盘时名字会是空的。
## 3. 重录金标准（像素基线）

### 3.1 它是什么

`tools/golden_test.py` 用 `compositor --render` 渲染固定工程，与 `tests/golden/<platform>/Demo.png`
（以及场景图）逐像素比较。基线**与平台绑定**：不同平台的字体栅格必然产生差异。

```bash
python tools/golden_test.py            # 比较，任何差异都 exit 1
python tools/golden_test.py --record   # 重写 tests/golden/<platform>/Demo.png
```

### 3.2 什么时候该重录

1. **换平台**（macOS / Linux 首跑）——这是本文的主要场景；
2. 有意改变渲染结果（新的混合公式、色彩处理、缩放算法）；
3. Qt / FreeType / HarfBuzz **大版本**升级。

**不该**因为"测试红了"就重录。先看差异规模：

- 差异集中在**文字与细线边缘** → 字体栅格差异，属跨平台正常现象，重录该平台的基线；
- 差异在**整块色域**或**几何位移** → 是真实回归，去查代码，不要重录。

### 3.3 重录步骤

```bash
# 1) 先看差异在哪（不要直接 --record）
python tools/golden_test.py

# 2) 确认差异可归因于平台之后，重录
python tools/golden_test.py --record

# 3) 重新比较，必须绿
python tools/golden_test.py

# 4) 把新基线连同"哪个平台、哪个 Qt 版本重录的"一起记录
```

第 4 步很重要：基线文件本身不带平台标记，所以**必须在提交信息或本文第 4 节写下重录环境**，
否则下一个人在另一个平台重录时无法判断该不该覆盖。

### 3.4 基线按平台分目录（**已完成**）

基线现在放在 `tests/golden/<platform>/`，`<platform>` 由 `tools/golden_test.py` 的 `platform_tag()`
算出稳定短名：

| 来源 | 映射 |
|---|---|
| `sys.platform` | `win32`/`cygwin` → `windows`，`darwin` → `macos`，其它原样 |
| `platform.machine()` | `amd64`/`x86_64`/`x64` → `x86_64`，`i386`/`i686` → `x86`，`arm64`/`aarch64` → `arm64`，空 → `unknown` |

本机是 `windows-x86_64`；`tools/golden_scenes.py` 用同一个 `platform_tag()`，所以
`tests/golden/<platform>/scenes/` 也按平台分开。

三条行为要记住：

1. **缺基线就失败**，不会静默通过。提示里带平台名与它查找的确切路径，以及重录命令。
2. **CI 不再自动重录**（`.github/workflows/build.yml` 里原先的 `|| --record` 已删）。理由很实际：
   CI 现场录出来的基线会"祝福"当次渲染，等于把回归固化。新平台必须在安静机器上手动 `--record`
   并把基线提交进去。
3. **`--baseline <path>`** 仍可显式指定文件，用于排查某个具体基线。

新平台第一次接入的顺序：在本机跑一次 `python tools/golden_test.py --record`（以及
`golden_scenes.py --record`），确认输出与目视一致后提交 `tests/golden/<platform>/`，再让 CI 跑。
---

## 4. 重录记录

| 平台 | 日期 | Qt | 编译器 | 重录人 | 备注 |
|---|---|---|---|---|---|
| Windows 11 | 会话内 | 6.11.2 | MinGW GCC 16.2.0 | 本会话 | 初始基线（1200×800 Demo） |
| macOS | — | — | — | 待跑 | 未验证 |
| Linux | — | — | — | 待跑 | 未验证 |

---

## 5. 与平台的其它关系

- **没有平台宏**：整个 `universal/` 禁止 `#ifdef _WIN32`/`__APPLE__` 一类写法，所以"平台差异"只能通过
  (a) Qt 自己的跨平台 API，(b) **构建系统**选择不同源文件（`if(APPLE) target_sources(...)`），
  (c) 运行时查询能力。任何试图用宏分叉的改动都会被 `platform_neutrality` 拦下。
- **GPU 相关**：原版的 Metal 合成、warp kernel、GPU scope 仍未移植；当前是 CPU 合成
  （`docs/ACCEPTANCE.md` 里对应的 3 行仍是 ⬜）。若将来在 macOS 上补 Metal 后端，正确做法是
  独立的源文件 + CMake 条件编译，而不是在共享文件里加宏。