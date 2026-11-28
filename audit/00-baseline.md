# 00 基线档案：工具链、干净构建与模拟器冒烟

> **性质**：阶段 0 纯净基线。所有数据均来自**当前 `upstream/build-125` 提交**在本机的一次干净构建与本地模拟器实测。
> **零复用声明**：本文不引用任何历史分支、旧报告、其他会话的结论或数据；工作区 `out/` 下的历史产物一律未作为证据（其中历史 `build/` 目录已移出仓库留档，见 §3.3）。外部目录 `D:\tools\existos-dev\` 仅作为**环境与工具**使用，不视为本项目分析结论来源。
> **写入边界**：阶段 0 仅写 `audit/`；构建产物写入 Git 忽略的 `build/`，构建日志写入仓库外 `D:\github\HP39GLL\out\phase0\`。已校验 `git diff`/`git diff --cached` 为空。

---

## 1. 基线摘要（一屏版）

| 项目 | 基线值 | 证据 |
| :--- | :--- | :--- |
| 分支 / Commit | `upstream/build-125` / `af6233575451e3a6420320223734e35674069d54`（tag `build-125`，与 `origin/main` 同一提交） | `git rev-parse`、`git describe` |
| 被跟踪文件数 | 8,531 | `git ls-files \| measure` |
| 工具链 | `arm-none-eabi-gcc 10.3.1`（GNU Arm Embedded 10.3-2021.10） | `arm-none-eabi-gcc --version` |
| 构建结果 | **成功**，0 error / 9 warning（全部来自第三方 KhiCAS 头文件） | `out/phase0/build-make.log` |
| 固件产物 | `ExistOS.sys` **5,274,932 B**；`OSLoader.sb` **93,248 B**；`rom.bin` **93,012 B** | 构建产物实测 |
| 代码/数据规模 | sys.elf: text 5,265,479 / data 4,948 / bss 28,960；rom.elf: text 90,873 / data 2,104 / bss 391,212 | `arm-none-eabi-size` |
| ROM 余量 | System vmROM 6 MiB 已用 **83.8%**（余 1,021,029 B）；OSLoader 512 KiB SRAM 已用 **92.3%**（余 40,099 B，按 rom.elf dec） | §5 计算 |
| 模拟器冒烟 | ① 本次 `rom.bin` 在 EmuGII 启动至 `Booting...`；② 本次 `ExistOS.sys` 在旧版模拟器完整启动至 `SYSTEM STATUS`，耗时 **4.2 s**；③ 全链路联合冒烟**未达成** | §8 冒烟矩阵 |
| 编译告警 | 9 条，均为 `-Wregister`，源文件全部是 `Libs/src/khicas/*.h`（经 `System/utils/test.cpp` 触发） | §6 |
| 编码基线 | T1 139 个文件中 **139 个为 CRLF**（全部），其中 **2 个非 UTF-8**（`UICore.cpp`、`UI_Chinese.h`，疑 GBK 中文注释），其余 137 个 UTF-8/ASCII 可解码 | §9 |

---

## 2. 主机与工具链

### 2.1 主机环境（实测）

| 项目 | 值 |
| :--- | :--- |
| OS | Microsoft Windows 11 专业版 10.0.26200 build 26200 |
| CPU | AMD Ryzen 9 7940H（8 核 16 线程） |
| RAM | ~15.2 GB |
| Shell | Windows PowerShell 5.1.26100.9444（脚本需 UTF-8 BOM 或改用 `-Encoding`） |
| Git | `git version 2.51.0.windows.2` |
| Python | `Python 3.12.10`（系统 PATH，仅辅助统计） |

### 2.2 交叉工具链（AGENTS 1.1 锁定项）

| 工具 | 版本 | 绝对路径 | 是否在系统 PATH |
| :--- | :--- | :--- | :--- |
| arm-none-eabi-gcc | **10.3.1**（GNU Arm Embedded Toolchain 10.3-2021.10，20210824 release） | `D:\tools\existos-dev\arm\gcc-arm-none-eabi-10.3-2021.10\bin` | **否**（每次构建需显式注入 PATH） |
| CMake | 3.31.6 | `D:\tools\existos-dev\cmake-3.31.6-windows-x86_64\bin\cmake.exe` | 否 |
| Ninja | 1.13.2（Python wheel 版） | `D:\tools\existos-dev\pyninja\bin\ninja.exe` | 否（**本仓构建不可用**，见 §3.2） |
| GNU Make | 4.4.1（MSYS2） | `C:\msys64\usr\bin\make.exe` | 否 |
| GNU objcopy/size/nm | 随 GCC 10.3.1 | `…\arm\gcc-arm-none-eabi-10.3-2021.10\bin` | 否 |
| sysign / sb 工具 | 预编译：`tools/sysigner.exe`、`tools/sbtools_win/elftosb.exe`、`tools/edb.exe` | 仓库内（Windows 分支直接使用） | 无需 PATH |

> 与 AGENTS 1.1 的一致性：**满足** `arm-none-eabi-gcc 10.3` 锁定要求（10.3.1）。工具链由 CMake `toolchain.cmake` 按名称查找，因此构建必须在 PATH 中注入上述目录。
> 与 CI 的差异：GitHub Actions 使用 Linux + 系统 `make` 默认生成器（`.github/workflows/build.yml:80-88` 仅 `cmake -S . -B build` + `cmake --build build`）；本机用 **MSYS2 GNU Make + Unix Makefiles 生成器**等价复现。

---

## 3. 构建系统与生成器约束

### 3.1 构建入口（源码事实）

- 顶层 `CMakeLists.txt`：`include(ExternalProject)`，`set(CMAKE_TOOLCHAIN_FILE toolchain.cmake)`，仅 `add_subdirectory(System)` + `add_subdirectory(OSLoader)`。
- `System/CMakeLists.txt`：`aux_source_directory` 收 core/drivers/graphics/utils/kernel(freertos core,port,memory)/filesystem/fatfs/crush；`add_subdirectory(KLib/tjpgdec)`、`add_subdirectory(applications/user/khicas)`；链接 4 个预编译库 + `libkhicas_lib.a`；后处理 `objcopy → sysigner → ExistOS.sys`。
- `OSLoader/CMakeLists.txt`：收根目录 `.c`、`LowLevelAPI/`、`boot/{core,services}/`；`add_subdirectory(Component3rd,HAL,Scheduler,VmMgr)`；`rom.elf → rom.bin → elftosb → OSLoader.sb`（Windows 用 `tools/sbtools_win/elftosb.exe`，第 121-131 行）。
- 链接脚本：`Script/sys_ld.script`（System，`vmROM 6M@0x00100000` / `vmRAM 200K@0x02004000`，第 1-5 行）与 `Script/ldr_ld.script`（OSLoader，无 MEMORY 段）。
- `System/graphics/UI_build_stamp.h` 为**被跟踪文件**（52 B），因此干净检出即可构建，无需像 CI 那样临时生成（CI 仍会覆盖它，见 `build.yml:82-83`）。

### 3.2 生成器约束（关键环境发现）

`Script/sys_ld.script:67` 使用 **`INCLUDE "../../fonts/fonts_hzk16s.ld"`**；GNU ld 按**链接命令的当前工作目录**解析该相对路径，只有 CWD=`<repo>/build/System` 时才能命中 `<repo>/fonts/`。

- **Unix Makefiles（CI 等价）**：每个子目录的 `link.txt` 在该子目录内执行 → CWD=`build/System` → **成功**。
- **Ninja**：所有规则在 `build/` 根执行（命令行前缀 `cd .`）→ `../../fonts` 解析到 `<repo>/../fonts` → **链接失败**：
  `cannot open linker script file ../../fonts/fonts_hzk16s.ld: No such file or directory`
  （证据：`out/phase0/build-clean.log`；首次仓外构建 `out/phase0/build.log` 同样失败，说明构建目录也必须在 `<repo>/build/`）。
- 结论：**本仓当前提交的可复现构建方式是 Unix Makefiles（或任何按子目录执行链接的生成器）**；Ninja 需额外 `-L` 参数或修改源码，阶段 0 不采用（不修改源码）。此点已列入 `TASKS.md` 的待确认环境信息。

### 3.3 干净构建的执行步骤（本次实际命令）

```powershell
# 工具链注入（本次会话临时 PATH，未写入系统）
$env:PATH = "C:\msys64\usr\bin;D:\tools\existos-dev\arm\gcc-arm-none-eabi-10.3-2021.10\bin;" +
            "D:\tools\existos-dev\cmake-3.31.6-windows-x86_64\bin;D:\tools\existos-dev\pyninja\bin;" + $env:PATH

# 历史遗留 build/（未跟踪、来自此前会话）已移出仓库留档，避免混入
Move-Item D:\github\HP39GLL\ExistOS-For-HP39GII\build D:\github\HP39GLL\out\phase0\prev-build-20261127

# 干净配置 + 构建（仓库根）
cmake -S . -B build -G "Unix Makefiles" `
      -DCMAKE_MAKE_PROGRAM=C:/msys64/usr/bin/make.exe `
      -DCMAKE_TOOLCHAIN_FILE=D:/github/HP39GLL/ExistOS-For-HP39GII/toolchain.cmake `
      -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 8
```

**结果**：configure/生成 0 错误；build 退出码 0；100 个编译步骤（102 个 `.obj`/`.o`）；主机墙钟约 **9 s**（`-j8`，仅本机参考值，不作为性能基准）。

---

## 4. 干净构建产物（实测）

| 产物 | 字节 | 说明 |
| :--- | ---: | :--- |
| `build/System/sys.elf` | 10,099,500 | 含调试信息 |
| `build/System/ExistOS.sys` | **5,274,932** | `objcopy -O binary -S` 后经 `sysigner` 签名 |
| `build/System/sys_symtab.txt` | 1,658,621 | `nm -n` 全符号表（签名工具输入） |
| `build/OSLoader/rom.elf` | 237,768 | 含调试信息 |
| `build/OSLoader/rom.bin` | **93,012** | OSLoader 原始镜像（QEMU `-bios` 可直接加载） |
| `build/OSLoader/OSLoader.sb` | **93,248** | `elftosb -z -c Script/build_fw.bd` 打包 |

`arm-none-eabi-size`（Berkeley 格式，权威口径）：

| 映像 | text | data | bss | dec |
| :--- | ---: | ---: | ---: | ---: |
| `System/sys.elf` | 5,265,479 | 4,948 | 28,960 | 5,299,387 |
| `OSLoader/rom.elf` | 90,873 | 2,104 | 391,212 | 484,189 |

---

## 5. 内存占用基线

### 5.1 System（链接脚本口径：`Script/sys_ld.script:1-5`）

| 区域 | 容量 | 已用（实测） | 占用率 | 余量 |
| :--- | ---: | ---: | ---: | ---: |
| vmROM（Flash 执行域，`0x00100000`） | 6,291,456 B（6 MiB） | 5,270,427 B（text 5,265,479 + data LMA 4,948） | **83.8%** | 1,021,029 B |
| vmRAM（`0x02004000`） | 204,800 B（200 KiB） | 静态 33,908 B（`.data` 4,948 + `.bss` 24,864 + `.sys_stack` 4,096） | **16.6%** | `.heap` 起点 `0x0200c2d0`，约 166,892 B 供堆/动态分配 |

`objdump -h` 关键段：`.text` 0x21410、`.rodata` 0x6fae8、`.ARM.extab` 0x702e、`.ARM.exidx` 0x3be8、`.data` @0x02004000、`.bss` 0x6120、`.sys_stack` 0x1000、`.heap` 0。
> 注意：sys.elf 中 5 MiB 级内容主要由**预编译 KhiCAS 库**贡献；其段名形如 `.rodata._ZN4giac…`，按 `*(.rodata)` 精确匹配后成为 orphan 段。此现象仅登记为基线事实，阶段 1 再判定影响。

### 5.2 OSLoader（`Script/ldr_ld.script`，无 MEMORY 段，自 0x0 连续放置）

| 项目 | 值 |
| :--- | ---: |
| text + data（≈`rom.bin`） | 92,977 B（rom.bin 实测 93,012 B，按 4 B 对齐） |
| `.bss` | 391,212 B |
| `size dec` 合计 | **484,189 B** |
| 相对 512 KiB On-Chip SRAM（524,288 B） | **92.3%**，余 **40,099 B** |

> OSLoader 已占用约 472.8 KiB SRAM（其中 382 KiB 为 `.bss`），是后续内存类优化的硬约束基线。

---

## 6. 符号分布与编译告警

### 6.1 `nm -S --size-sort build/System/sys.elf`

| 符号类型 | 个数 | Σ size（B） | 说明 |
| :--- | ---: | ---: | :--- |
| T（全局代码） | 17,621 | 3,470,656 | 主体为 KhiCAS（giac/xcas） |
| R（只读数据） | 9,022 | 531,147 | 含字模/翻译表 |
| W（弱符号） | 3,985 | 614,270 | 主要来自预编译库模板实例化 |
| B（bss） | 515 | 24,292 | |
| V（弱对象） | 294 | 6,630 | |
| D（已初始化数据） | 236 | 4,411 | |
| 合计 | **31,673** | — | |

最大符号 Top 10（字节）：
`_ZN4xcas7Graph2d9glsurfaceEiiiPKN4giac7contextEiiii` 138,798；
`oem2uni936` / `uni2oem936` 各 87,172（FatFs CP936 双表）；
`_ZL23aspen_giac_translations` 34,092；
`_Z10giac_yylexPN4giac3genEPv` 29,576；
`_ZN4giacL7yycheckE` / `_ZN4giacL7yytableE` 各 28,444；
`_ZN4giac12giac_yyparseEPv` 26,904；
`_ZN4giac16integrate_id_rem…` 25,488；
`_ZN4giac23builtin_lexer_functionsE` 18,612；
`_ZN4xcas7Graph2d5_in_uiEv` 17,516。

### 6.2 告警（9 条，全部第三方；第一方源码 0 告警）

全部为 `-Wregister`（C++17 下 `register` 存储类），均经 `System/utils/test.cpp:14` include KhiCAS 头文件触发：

| 文件 | 行号 |
| :--- | :--- |
| `Libs/src/khicas/threaded.h` | 1303, 2727, 2796, 2805, 3241, 3336, 3355 |
| `Libs/src/khicas/gen.h` | 768 |
| `Libs/src/khicas/gausspol.h` | 293 |

> 阶段 4 的正确性门禁“编译零新增 Warning”以此为基线：**当前基线即 9 条**，新增告警须为 0。

---

## 7. 模拟器环境（本机实测）

### 7.1 EmuGII（QEMU 10.1.5，STMP3770 机器模型）

| 项目 | 值 |
| :--- | :--- |
| 位置 | `D:\tools\existos-dev\EmuGII`（独立 Git 仓库，非本仓内容） |
| 版本 | `master` @ `c1d2400`；QEMU 子模块 `ThirdParty/qemu` @ `29e39cbd`；`qemu-system-arm --version` = **QEMU 10.1.5** |
| **环境洁净度** | 该外部仓库存在**未提交本地修改**：`src/hw/display/stmp3770_lcdif.c`（+4 行）。引用其行为时须标注此偏差 |
| 运行依赖 | 需 `C:\msys64\mingw64\bin` 在 PATH（否则 `qemu-system-arm.exe` 报 0xC0000135 DLL 缺失） |
| 机器参数 | `-M stmp3770` |
| 无头命令 | `qemu-system-arm.exe -M stmp3770 -bios <rom.bin> -drive file=<flash.img>,if=none,format=raw,snapshot=on -display none -monitor none -serial stdio` |
| Boot fixture | `tests/ExistOS/hypervisor-rom.bin`（91,777 B）、`flash.initial.bin`（128 MiB，含既有 System/FTL）、`flash.initial.bin` SHA256 见其 `MANIFEST.txt` |
| 观测能力 | ① 串口 stdout；② **stderr 自带 `EMU-PROFILE`**（speed / real_ns / virt_ns / timrot / dma / lcdif / fp_render / usb_otg1ms / arm_except / excp_svc / excp_irq）与 `SVC-HIST` 直方图；③ 首次 `EMU-PROFILE` 出现在启动后 **3.23 s**（本机单次测量，粗粒度） |

### 7.2 旧版 ExistOS Emulator v2.2（GUI，仓库文档所述验证途径）

| 项目 | 值 |
| :--- | :--- |
| 位置 | `D:\tools\existos-dev\emu-release\ExistOSEmu-v2.2`（另一份副本在 `build/emu-legacy`，已随历史 build 移出） |
| 组成 | `qemu-system-arm.exe` 54,477,428 B + `ui.dll` 7,725,056 B + 运行库 DLL + `OSLoader.bin` 11,420 B + `flash.img` 64 MiB |
| 行为 | 以**工作目录**为基准读取 `OSLoader.bin` / `ExistOS.sys` / `flash.img`；串口日志输出到 stdout；GUI 窗口标题 `Exist OS Emulator (ARM)`（可获取窗口句柄） |
| 系统更新方式 | 仓库 `README.md` 载明“直接替换 `ExistOS.sys`”，本次实测成立（见 §8） |
| 局限 | 无版本号输出（自定义 `main` 忽略 `--version`）；精确版本号**待确认** |

### 7.3 验证链现状

- **仓库内无模拟器源码、无自动化验证脚本**（`git ls-files` 无 emulator/test 相关；`README.md` 将模拟器指向独立 releases）。
- `devkit/run-emulator-legacy.cmd` 为**未跟踪遗留**文件：内容仅调用同目录 `run-emulator-legacy.ps1`，而该 `.ps1` 在本仓不存在；`devkit/` 未被 Git 跟踪（`.gitignore:51` 的 `*.cmd` 使其在 Git 视角为空目录）。**不可作为可复现验证链**，阶段 1 需自建（EMU-01）。

---

## 8. 模拟器冒烟测试（全部带硬超时）

| # | 组合 | 模拟器 / 超时 | 结果 | 证据 |
| ---: | :--- | :--- | :--- | :--- |
| S1 | **本次构建 `rom.bin`（OSLoader）+ fixture flash** | EmuGII / 25 s 超时后主动 kill | **通过（OSLoader 全链路）**：串口 77 行，含 `OSLoader starting...` → NAND/FTL 初始化 → `Virtual Memory Enable.` → `Booting...`；System 侧出现 SVC/LCDIF/fp_render 活动（fixture 内既有 System） | `out/phase0/emu/smoke1-serial.log`、`smoke1-stderr.log` |
| S2 | **本次构建 `ExistOS.sys`（System）+ fixture `OSLoader.bin`** | 旧版 Emulator / 20 s 超时 | **通过（System 全链路）**：`Booting...` → `System Booting...` → `SYSTEM STATUS` + 任务表（PrintTask/System/IDLE，栈 356/380/380）→ `Allocate MEM:10/512 KB`、`ZRAM:0/0 KB`、`Compression_rate: 0.00`、`SRAM Heap Pre-allocated: 11 KB` → `Create UI Display.` → `Crash log system initialized` | `out/phase0/legacy-emu/run2-out.log` |
| S3 | 本次 `rom.bin` 替换旧版模拟器 `OSLoader.bin` | 旧版 Emulator / 20 s | **不通过（工具兼容性）**：仅打印 `Set PC:00000000` 与 `Freq:~10 MHz`，未进入 `Booting...` | `out/phase0/legacy-emu/run3-out.log` |
| S4 | 本次 `rom.bin` + 本次 `ExistOS.sys` 于**同一**模拟器 | — | **未达成**（环境缺口，见 §10） | — |

启动耗时（本机墙钟，单次测量；仅作阶段 4 A/B 的相对基线，**不是**真机数据）：

| 场景 | 指标 | 值 |
| :--- | :--- | ---: |
| 旧版 Emulator + 本次 `ExistOS.sys` | 进程启动 → 日志出现 `SYSTEM STATUS` | **4.2 s** |
| EmuGII + 本次 `rom.bin` | 进程启动 → stderr 首条 `EMU-PROFILE` | 3.23 s |

> S2 中出现 `Failed to create crash directory: 13`（errno 13 = EACCES）。这是一条**待验证观察**，不构成缺陷结论；阶段 1 审计 `System/crush/CrashLog.c` 与文件系统挂载时序时复核。

---

## 9. 编码与文件格式基线（GBK 门禁依据）

对 T1 全部 139 个文件做字节级检测：

| 检测项 | 结果 |
| :--- | :--- |
| 行尾 | **139/139 为 CRLF**（含 `CMakeLists.txt`、脚本、链接脚本） |
| 非 UTF-8（严格解码失败） | **2 个**：`System/graphics/UICore.cpp`、`System/graphics/UI_Chinese.h`（疑 GBK 中文注释） |
| 其余 | 137 个文件为 ASCII/UTF-8 可解码 |

> **阶段 1 及以后强制规则**：编辑任何 T1 文件前先确认其编码；改后必须 `git diff --stat` + 中文注释抽查，发现整文件行级 diff 或乱码立即 `git checkout` 回退，改用保留原编码的字节级编辑。

---

## 10. 环境缺口与待确认项（需用户决策）

| 编号 | 事项 | 影响 | 建议 |
| :--- | :--- | :--- | :--- |
| ENV-01 | **全链路联合冒烟不可得**：EmuGII 的 `flash.initial.bin` 内 System/FTL 替换方法未知；旧版模拟器不兼容本次 `rom.bin`（S3） | 无法在单一模拟器内同时验证 loader+sys 的本构建版本；性能 A/B 只能分侧做 | 阶段 1 批次 6/EMU-01 建立“flash 注入或 host 文件系统桥”可复现流程 |
| ENV-02 | EmuGII 无头模式无 LCD 截图/按键注入能力验证 | 图形层（批次 4）缺视觉回归手段 | 阶段 1 验证 QEMU monitor `screendump`/GUI 抓屏 + 按键注入脚本 |
| ENV-03 | 旧版模拟器精确版本号未知；`PrintWindow` 抓屏尝试挂起 | 外部工具可追溯性不足 | 若采用该工具，阶段 1 记录其 SHA256；或统一改用 EmuGII |
| ENV-04 | 工具链/CMake/Make 均不在系统 PATH；Ninja 生成器在本仓不可用 | 每轮构建需手工注入环境；自动化脚本需固化 | 建议阶段 1 提供 `audit/` 外的最小构建脚本（待用户批准写权限后） |
| ENV-05 | EmuGII 外部仓库存在未提交修改（`stmp3770_lcdif.c` +4 行） | 模拟器侧观测可能与上游不一致 | 涉及显示时序的结论须注明该偏差；必要时记录 diff |
| ENV-06 | 无真机（HP39gII）可用 | 所有资源/性能结论只能来自模拟器，模拟器与真机器时序/功耗存在偏差 | 阶段 1–2 结论统一标注“模拟器实测”；功耗类优化只能估算 |
| ENV-07 | `tools/edb-unix` 子模块未初始化（`git submodule status` 前缀 `-`） | Linux 侧 `edb` 路径不可用（Windows 用 `tools/edb.exe`） | 阶段 1 确认是否需要 `git submodule update --init` |

### 10.1 用户确认记录（2026-11-27）与由此产生的环境变更

- **A（T3 排除）**：用户接受 `coverage.md` §4 全部 26 类 / 8,036 文件的排除口径；`Libs/*.libcpp/libc` 仅做符号级核对。
- **B（环境决策，按建议执行）**：ENV-01 允许阶段 1 只读研究 EmuGII flash 注入；ENV-02 允许仓外验证脚本做截图/按键注入；ENV-03 统一 EmuGII 为基准模拟器；ENV-04 固化仓外构建脚本；ENV-05 先登记 EmuGII 本地修改；ENV-06 接受“模拟器实测/估算”标注；ENV-07 暂不初始化 `edb-unix` 子模块。
- **已落地的环境资产（均在仓库外）**：
  - `out/phase0/build.ps1`：固定构建入口（注入工具链 PATH、Unix Makefiles、可选 `-Clean`），对应 ENV-04。
  - `out/phase0/emugii-local-diff.patch`：EmuGII 本地未提交修改（`src/hw/display/stmp3770_lcdif.c`，+4 行）的完整 diff；基准仓库 `master@c1d2400`，对应 ENV-05。取数时若涉及显示时序，须注明该 diff 仍处于应用状态。
- **C（遗留文件）**：`audit/modules/coverage.md` 经用户确认为有用模板，保留；本会话未读取其内容。

---

## 11. 证据与日志索引（均在仓库外，保持仓库纯净）

| 路径 | 内容 |
| :--- | :--- |
| `out/phase0/git-baseline.txt` | 提交/分支/状态快照 |
| `out/phase0/configure-make.log`、`build-make.log` | 本次干净构建配置与编译日志（成功，9 warning） |
| `out/phase0/configure.log`、`build.log`、`build-clean.log` | 失败尝试日志（仓外/Ninja 生成器的证据） |
| `out/phase0/emu/smoke1-serial.log`、`smoke1-stderr.log` | S1 EmuGII 冒烟串口与 profile 输出 |
| `out/phase0/emu/emugii-timing*.log(s)` | EmuGII 启动计时尝试 |
| `out/phase0/legacy-emu/run1-out.log`、`run2-out.log`、`run3-out.log`、`run2-err.log` | 旧版模拟器三次冒烟（fixture sys / 本次 sys / 本次 loader） |
| `out/phase0/legacy-emu/timing-robust.log` | 4.2 s 启动计时 |
| `out/phase0/tier-classification-final.csv`、`tier-lines-final.csv` | 8531 文件分级底表、T1/T2 行数 |
| `out/phase0/gen-coverage.ps1` | `audit/coverage.md` 的可复现生成脚本 |
| `out/phase0/prev-build-20261127/` | 被移出仓库的历史 `build/` 留档（不作为证据） |

---

## 12. 复现清单（摘要）

1. 注入工具链 PATH（§2.2、§3.3）。
2. `git status` 确认工作树无被跟踪文件改动（阶段 0 应为空 diff）。
3. 干净 `cmake -G "Unix Makefiles"` 配置 + `cmake --build build --parallel 8`，核对 §4 的 6 个产物字节数。
4. `arm-none-eabi-size` 核对 §4；`nm -S --size-sort` 核对 §6.1 符号量级。
5. EmuGII：按 §7.1 无头命令加载本次 `rom.bin` + fixture flash，25 s 超时，核对 §8-S1 的串口关键行。
6. 旧版模拟器：按 §7.2 替换 `ExistOS.sys` 为本次产物，20 s 超时，核对 §8-S2 的 `SYSTEM STATUS` 系列行；启动计时预期 ~4 s 量级。

> **基线冻结**：以上数值为阶段 0 的参照点。阶段 4 起任何性能/内存/告警对比均以本文档为准，若需重新基线必须在 `TASKS.md` 留痕。
