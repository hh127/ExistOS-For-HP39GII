# OP-025 设计：构建期硬约束（异常/RTTI 关闭、去 semihosting 库）

> 目标：把 AGENTS.md 的「禁止 C++ 异常/RTTI」从约定落成**构建期强制**，并清掉链接命令行里未被引用的 `-lrdimon`。
> 范围：仅构建脚本（`System/CMakeLists.txt`、`System/applications/user/khicas/CMakeLists.txt`），不改固件源码、不改链接脚本。

## 1. 问题定义

### 1.1 异常/RTTI 红线未在构建中生效

- `System/CMakeLists.txt:73` 只有注释掉的 `#-fno-exceptions`，sys.elf 的 C++ 目标实际按**默认开启异常/RTTI** 编译；`System/applications/user/khicas/CMakeLists.txt:16-24` 的 `khicas_lib` 连注释都没有。
- 后果：编译器会为每个可能抛出/需要展开的 C++ 函数生成 `.ARM.exidx`/`.ARM.extab` 记录；本轮基线 `build/System/sys.elf` 中 `.ARM.extab` = 0x702E（28,718 B）、`.ARM.exidx` = 0x3C10（15,376 B），合计约 44 KB 常驻镜像（其中大部分来自预编译库，见 §5）。
- 与 AGENTS.md「禁止 C++ 异常/RTTI（`-fno-exceptions`/`-fno-rtti`）」不一致；即使当前源码无 `throw`/`typeid`，后续新增代码也不会被编译器拦住。

### 1.2 `-lrdimon` 未被引用却留在链接行

- `System/CMakeLists.txt:79` 的链接行为 `-lm -lc -lrdimon -lgcc -lstdc++ -nostartfiles`。
- 核查：`arm-none-eabi-nm -u build/System/sys.elf` 中没有任何 `_sbrk/_write/_read/_exit/_kill/_gettimeofday/...` 未定义符号；`strings` 中无 `rdimon`/`semihost` 字样。
- 直接证据（§3.2）：用**同一批目标文件**分别以「含 `-lrdimon`」与「去 `-lrdimon`」重链，两个 ELF **sha256 完全相同**（`533f74a4…`），说明静态库 `librdimon.a` 从未被拉入镜像，链接行只是噪声/误导风险（若未来误引 semihosting 符号，会在无调试器真机上挂死）。

## 2. 修改

| 文件 | 修改 | 说明 |
|---|---|---|
| `System/CMakeLists.txt` | sys.elf 编译选项新增 `$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>`（替换原注释行 `#-fno-exceptions`） | 用生成器表达式只作用于 C++，避免对 28 个 C 文件传 C++ 专属选项产生 `-Wunused-command-line-argument` 类告警 |
| `System/CMakeLists.txt` | 链接行 `-lm -lc -lrdimon -lgcc -lstdc++` → `-lm -lc -lgcc -lstdc++` | 依据 §1.2/§3.2，rdimon 未被引用 |
| `System/applications/user/khicas/CMakeLists.txt` | `khicas_lib` 编译选项同样加 `$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>` | KhiCAS 的 C++ 桩/胶水代码（`khicas_stub.cpp` 等）同样受红线约束 |

不改：`-Os`/`-marm`/`-DHP39` 等既有优化/目标选项；链接脚本；`Libs/` 预编译 `.libcpp`（无法重编，见 §5）。

## 3. 证据（A/B 与门禁）

### 3.1 选项确实只作用于 C++

- `ninja -t commands System/CMakeFiles/sys.elf.dir/graphics/UICore.cpp.obj` → 含 `-fno-exceptions`、`-fno-rtti`；`.../core/main.c.obj` → 两者都没有；`khicas_stub.cpp.obj` → 两者都有。
- 中间态验证：先直接对 C/C++ 全体加 `-fno-exceptions -fno-rtti`，构建出现 **28 条** `command-line option '-fno-rtti' is valid for C++ but not for C` 告警（超出基线 0→28）；改生成器表达式后 **0 条**该类告警，warning 回到基线 9。

### 3.2 去 `-lrdimon` 的逐字节对照

- 取当前构建的 sys.elf 链接命令，仅替换输出文件名与去掉 `-lrdimon`，用同一批对象重链两次：`System/sys_a.elf`（含 rdimon）、`System/sys_b.elf`（去 rdimon）。
- 结果：两者 **sha256 均为 `533f74a43bc2665b89a92e7014c6b90c220129e34de58d0ee7565df5692638d1`**，`size` 均为 text 5,268,237 / data 4,964 / bss 29,024 / dec 5,302,225。即 `librdimon.a` 零贡献。

### 3.3 clean build 与尺寸（相对 R5b `b334e0f` / sys 5,278,396）

| 项 | R5b | OP-025 | Δ |
|---|---|---|---|
| clean build | 0 error / 9 warning | **0 error / 9 warning（=基线）** | 0 |
| `ExistOS.sys` | 5,278,396 B | **5,277,704 B** | **−692 B** |
| sys.elf text / data / bss / dec | 5,268,929 / 4,964 / 29,024 / 5,302,917 | **5,268,237 / 4,964 / 29,024 / 5,302,225** | text −692 |
| `.ARM.extab` / `.ARM.exidx` | 0x702E / 0x3C10 | **0x6FFA / 0x39B8** | −52 / **−600** |
| `rom.bin` / `OSLoader.sb` | 97,184 / 97,408 | **97,184 / 97,408** | 0（loader 未改） |

说明：异常表仅减少 652 B 而非 44 KB，因为 `.ARM.exidx/.extab` 主要来自 `Libs/*.libcpp`（预编译，无法重编）与 libstdc++；本 OP 只保证**本仓库新增 C++ 代码**不再产生异常表。若要进一步回收需 `--gc-sections`（属 OP-037/性能批，不在本 OP）。

### 3.4 回归门禁

- EMU-02 `op025-final1`：**PASS**（400 行串口；Booting 2 / System Booting 1 / SYSTEM STATUS 5 / VM Enable 1；panic·timeout·psense·noSystem·interrupted 全 0；`git_dirty=true`、`sys_sha256` D8AF…）。
- EMU-03 `op025-golden1`：**PASS**（250 s、791 行；`--golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600`、schedule `f2@142,200,230`；t=200/230 均 **ratio 0.0000（0/116,289）**）。
- KhiCAS C4-b ``op025-c4b2`：**PASS**（800 s、4431 行；进/出 KhiCAS，串口 3734 行 `Quit: enter home=0 on=1 shift=1 evt=2`、3768 行 `Quit: done`；恢复帧 t=700/720/740/760/780 与 golden `desktop2/shot-230.png` 在 crop 内 **ratio 0.001462（170/116,289）**=OP-009d 基线；panic 0）。注：`op025-c4b1`（620 s 原日程）因 KhiCAS 启动晚于退出按键而未产生 `Quit:`，判为无效日程；c4b2 改为 220–500 s 每 40 s 重复 `enter`、退出延后到 640/641 s。`

## 4. 门禁清单（本 OP 完成标准）

- clean build：0 error / 9 warning（=基线）。
- C++ 目标含 `-fno-exceptions -fno-rtti`，C 目标不含（`ninja -t commands` 抽查）。
- 去 `-lrdimon` 重链与含 `-lrdimon` 重链 sha256 相同（§3.2）。
- EMU-02 + EMU-03 golden + C4-b（KhiCAS C++ 目标编译选项变更，需覆盖进入/退出）。

## 5. 风险与取舍

- **`-fno-exceptions` 的语义**：本仓库源码无 `throw`/`try`/`catch`（grep 仅命中 lvgl/micropython 注释与 `Q(throw)` 字符串表）；预编译 `Libs/*.libcpp` 若在内部抛出，异常无法穿过 `-fno-exceptions` 栈帧（UB/terminate）。当前无任何 `catch`，异常逃逸本来即 `std::terminate`，故可接受。
- **`-fno-rtti`**：全仓无 `typeid`/`dynamic_cast` 使用；若未来需要，须显式评估。
- **`-lrdimon` 移除**：静态库未被引用（逐字节证据）；若未来需 semihosting 调试，应显式临时加回，而非常驻链接行。
- **收益有限但确定**：sys −692 B、异常表 −652 B；更大的意义是「红线可被构建强制」。

## 6. 真机验证

- 本 OP 不新增真机项：改动仅在编译/链接选项，运行时行为由 EMU-02/EMU-03/C4-b 覆盖；loader 未改（D-28 余量不变）。真机跑一次 OP-025 构建的 `ExistOS.sys` 属常规回归（并入后续整批真机验收）。

## 7. 回滚

- `git revert 9aac0458f96064b7d2849ceb061bde66b8fa8c6a`（单 commit 恢复原编译/链接行），无需数据迁移。

## 8. 实施记录

| 项 | 内容 |
|---|---|
| 分支 | `opt/op-025-build-hygiene` |
| 固件 commit | `9aac0458f96064b7d2849ceb061bde66b8fa8c6a`（2 文件，构建脚本） |
| 文档 commit | 本文件 + `TASKS.md`/`08-pr-review.md`/`09-device-pending.md` |
| 门禁证据 | `out/phase0/op025-build-final.log`；`out/emu02/runs/op025-final1/`；`out/emu03/runs/op025-golden1/`；C4-b `out/emu03/runs/op025-c4b2` |
| 合并 | `git merge --ff-only` 入 `build-125-opt` |

### 3.1 补充：`-lrdimon` 未引用的符号级证据

- `arm-none-eabi-nm -u build/System/sys.elf` 过滤 `_sbrk|_write|_read|_exit|_kill|_gettimeofday|_isatty|_close|_lseek|_fstat|_open|_unlink|_rename|_times|_link|_stat|_wait|_swi|_sys` → 空。
- `strings -a build/System/sys.elf | grep -iE 'rdimon|semihost'` → 空。
