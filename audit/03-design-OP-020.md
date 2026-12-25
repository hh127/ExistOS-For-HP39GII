# OP-020：KhiCAS 文件桩四处缺陷修复（memory_load 返回值反转 / 读未初始化 fr / FIL 句柄泄漏 / OOM 野指针 free）

- 分支：`opt/op-020-khicas-stub`（base `34b2fb1` = `build-125-opt` 收口；主工作树 `D:/github/HP39GLL/ExistOS-For-HP39GII` 未改动）
- 固件 commit：`b66735c` "op020: fix KhiCAS stub memory_load/file_exists/read-fr defects and OOM wild free"（2 文件 **+3/−4**）
- 文档 commit：本文件（hash 见 `git log -1 -- audit/03-design-OP-020.md`）
- 风险级别：低（只改错误/回滚路径与两处返回值判定；正常路径二进制布局不变：sys/rom 字节数、`.text/.data/.bss`、`size` 全同基线）
- 基线：`34b2fb1`；改动仅 `System/applications/user/khicas/khicas_stub.cpp` 与 `System/applications/user/khicas/kcasporing_gl.c`；未触碰 `Libs/` 预编译库、FreeRTOS 内核、链接/构建脚本、UI。
- 证据目录（仓外、不提交）：`D:/github/HP39GLL/out/op020-build-{base,clean}.log`、`D:/github/HP39GLL/wt/out/emu02/runs/op-020-emu02b/`、`D:/github/HP39GLL/wt/out/emu03/runs/op-020-emu03{,-gold}/`、`.../op-020-khicas/`。

## 1. 动机

### 1.1 缺陷来源

模块审计 `audit/modules/system-fs-apps.md:19` 已把 KhiCAS 胶水的四处正确性缺陷登记为「KhiCAS 文件桩缺陷集」，`:177` 的 C10 行再次登记（行号是 OP-036 前的旧编号）；`audit/03-design-OP-036.md:309-311` 在收口时明确「`screen_1bpp` 是固定 VRAM 地址，OOM 分支 `vPortFree(screen_1bpp)` 属野指针 free，留 OP-020」。

本项对应 task-1 描述：`memory_load` 返回值反转、`Bfile_ReadFile_OS` 的 `fr` 未初始化、`file_exists` 句柄泄漏、`vGL_Initialize` OOM 野指针 free。

### 1.2 四处缺陷的实际后果

**① `memory_load` 返回值反转（改前 `khicas_stub.cpp:1019`）**。FATFS 分支 `f_read` 成功后 `fr == FR_OK == 0`，但代码写成 `if(!fr) { free(mem); free(f); return NULL; }` —— 成功路径主动释放缓冲并返回 NULL，失败路径反而把（内容未定义的）缓冲返回给调用方。下游两处直接受害：

- `Libs/src/khicas/console.cc:2239-2260` 的 `Console_FMenu_Init()` 用 `memory_load("\\fls0\\FMENU.cfg")` 读 F 菜单配置；返回值恒 NULL ⇒ 每次启动都判定「配置不存在」，用内置 `conf_standard` 覆盖写 `FMENU.cfg` 并只用默认 F 菜单，用户自定义 F 菜单永远不生效（还带来每次启动的写盘）。
- `Libs/src/khicas/memory.c:395-406` 的 `memory_user_select()` 中 `data = memory_load(adr);` ⇒ 通过文件选择加载脚本/内容的功能恒拿到 NULL，加载恒失败。

**② `FRESULT fr` 未初始化（改前 `khicas_stub.cpp:822`）**。`fr` 仅在 `readpos >= 0` 时由 `f_lseek` 赋值（:828-829），`readpos < 0` 时 :830 直接读未初始化值（UB）。而 `readpos=-1` 是库里的真实用法——「从当前位置读、不 seek」：`Libs/src/khicas/console.cc:237`（读变量数/模式长度）与 `:245`（读变量与模式正文）。改前 `fr` 的值取决于进入函数时的栈残留：非 0 时打印 `f_lseek failed.` 并 `return -1`（加载失败、`dconsole_mode` 等不恢复），恰为 0 时才能继续 `f_read`——同一输入的结果不确定。

**③ FIL 句柄泄漏（`file_exists`，改前 :583-584）**。函数 `f_open(FA_OPEN_EXISTING | FA_READ | FA_WRITE)` 成功后直接 `return true`，从不 `f_close`。本构建 `FF_FS_REENTRANT 1`、`FF_FS_TIMEOUT 3000`（`System/filesystem/fatfs/ffconf.h:283-284`）：`f_open` 经 `validate()` 锁卷（`ff.c:4223`），`f_close` 才 `unlock_fs()`（`ff.c:4231-4233`）。每次成功探测泄漏一次卷锁；反复探测（界面刷新/文件回退检查）累计后，后续文件操作在 3000 tick 超时后失败。

**④ OOM 分支野指针 free（`vGL_Initialize`，改前 :571 / :582）**。`screen_1bpp` 是固定 VRAM 地址 `(char *)0x02000000`（`kcasporing_gl.c:35`），:559-562 的 `pvPortMalloc` 回退因指针恒非空而永不执行。两个 OOM 回滚分支却调用 `vPortFree(screen_1bpp)`；本固件 `vPortFree` 就是 `free(pv)`（`System/kernel/scheduler/freertos/memory/memMang.c:88-100`）。对非堆指针 `free()` 是 UB：newlib 堆元数据被破坏或立即硬 fault——最坏的是它只在内存紧张（OOM）时触发，即最不该再出错的时候。

### 1.3 目标与非目标

目标：四处按**最小改动**修复，正常路径行为不变（构建产物布局与画面均不变）。非目标：不改 `0x02000000` VRAM 固定映射语义、不重建 `Libs/` 预编译库、不重构 `Bfile_*` 的其他 C10 缺陷（`!handle` 只打印、`Bfile_OpenFile_OS` mode 语义等）、不引入 C++ 异常/RTTI、不在任务栈上放大对象。

## 2. 修复（2 文件 +3/−4）

### 2.1 修改清单（最终行号）

| 文件:行 | 改前 | 改后 |
|---|---|---|
| `System/applications/user/khicas/khicas_stub.cpp:584`（`file_exists` 576-586） | 成功路径不关文件：改前 :582-584 `if (fr != FR_OK) return false; return true;` | 成功路径在 `return true` 前插入 `f_close(&handle);`（现 :584；`return true` 后移 :585）。失败路径无句柄可关 |
| `.../khicas_stub.cpp:823`（`Bfile_ReadFile_OS` 819-841） | `FRESULT fr;`（改前 :822，`readpos<0` 时读取未初始化值） | `FRESULT fr = FR_OK;` |
| `.../khicas_stub.cpp:1020`（`memory_load` 999-1029） | `if(!fr)`（改前 :1019）：`FR_OK==0` 时进入「失败」分支，成功路径 `free(mem)+free(f)+return NULL` | `if(fr != FR_OK)`：仅真失败时释放并返回 NULL，成功路径 `vPortFree(f)` 后 `return mem` |
| `System/applications/user/khicas/kcasporing_gl.c:569-574` | `!khicas_1bpp` 且 `vGL_vscreen()` 失败时 `vPortFree(screen_1bpp); return -1;`（改前 :571） | 删除 `vPortFree(screen_1bpp)`，保留 `return -1` |
| `.../kcasporing_gl.c:578-583`（`#if SCALE_ENABLE`） | `scale_vir_screen` 分配失败时 `vPortFree(virtual_screen); vPortFree(screen_1bpp);`（改前 :581-582） | 只保留 `vPortFree(virtual_screen);`（真正的堆分配），`virtual_screen=0; return -1;` 不变 |

### 2.2 改前/改后行为对照

| # | 缺陷 | 触发场景 | 改前行为 | 改后行为 | 依据 |
|---|---|---|---|---|---|
| ① | memory_load 返回值反转 | `f_open`+`f_read` 成功（如读 `/fls0/FMENU.cfg`） | 释放 mem/f 后 `return NULL`；调用方走「文件不存在」，F 菜单每次用默认配置覆盖写；文件选择式加载恒失败 | `return mem`（调用方接管 fSize 字节），只有真失败才 NULL | `ff.h:277 FR_OK = 0`；改前 :1019 vs 现 :1020 |
| ② | fr 未初始化 | `readpos < 0`（库内 `console.cc:237/245` 传 -1） | 读栈残留：非 0 打印 `f_lseek failed.` 并返回 -1；0 才继续读 | 初值 `FR_OK`，跳过 `f_lseek`，按当前位置 `f_read` 并返回 `bw` | 改前 :822/:828-830 vs 现 :823 |
| ③ | FIL 句柄泄漏 | 每次 `file_exists` 成功 | 返回 true 但卷锁不释放；重复探测累积，后续文件操作超时 | `f_close` 释放卷锁（只读探测无脏页，`f_sync` 无写） | `ffconf.h:283-284`；`ff.c:4231-4233` |
| ④ | OOM 野指针 free | KhiCAS 初始化 OOM（`vGL_vscreen` / `scale_vir_screen` 分配失败） | `free(0x02000000)`：堆元数据损坏/硬 fault | 只释放真堆指针 `virtual_screen`；固定 VRAM 指针不释放 | `kcasporing_gl.c:35`；`memMang.c:88-100`；`kcasporing_gl.c:127-133` |

### 2.3 未改（刻意保留，残余见 §5）

- `khicas_stub.cpp:1045`（lfs 的 `#else` 分支）仍为 `if(!fr)`：`FS_TYPE == FS_FATFS`（`System/third_party/freertos/include/SysConf.h:15,17`）下该分支不参与编译。
- `kcasporing_gl.c:559-562` 的 `pvPortMalloc` 回退是死代码（`screen_1bpp` 恒非空）、`0x02000000` 语义未动。
- `Bfile_ReadFile_OS` 的 `!handle` 只 printf 不返回（改前 :824-827）、`Bfile_OpenFile_OS` 的 mode 语义（C10 其余项）不在本项。

## 3. 证据（本会话实测）

### 3.1 clean build A/B

同一容器、同一工具链（`arm-none-eabi-gcc 10.3`、Ninja、`SOURCE_DATE_EPOCH=1700000000`），两个提交各自 `--clean-first` 全量重建：

| 指标 | 基线 `34b2fb1` | 本项 `b66735c` | 差 |
|---|---:|---:|---:|
| `build/System/ExistOS.sys` | 4,658,528 B | 4,658,528 B | 0 |
| sys sha256 | `bc922bd4…c87fdc` | `9a4b1d19…0730d59` | 变化（等长指令改写） |
| `build/OSLoader/rom.bin` | 97,008 B | 97,008 B | 0 |
| rom sha256 | `bb7cc0db…e06209` | `bb7cc0db…e06209` | **字节一致** |
| `sys.elf` text / data / bss / dec | 4,653,987 / 4,532 / 28,896 / 4,687,415 | 同左 | 0 / 0 / 0 / 0 |
| System Symbol Hash | `7ec8620f` | `7e9c62cf` | 布局不变，符号地址微调 |
| 编译 warning / error | 9 / 0 | 9 / 0 | 无新增 |
| ninja 步数 | 122 | 122 | 0 |

- 9 条 warning 全部是既有 `Libs/src/khicas` 预编译头 `-Wregister`，与本项改动无关。
- 确定性：先 `touch` 两个改动文件再增量重建（4 步）得到的 sys 与本表 clean rebuild 的 sys **sha 相同**（`9a4b1d19…`），说明产物可复现。
- 过程记录：编辑工具保留原 mtime 会让 ninja 误判「无需重建」（首轮增量 0 编译、产物与基线逐字节相同，假阴性）；本项所有 A/B 数字均来自 `touch` 后的增量重建与 `--clean-first` 全量重建两次一致结果。A/B 日志：`out/op020-build-base.log`、`out/op020-build-clean.log`。

### 3.2 每处修复的证据类别

| 缺陷 | 动态门禁是否覆盖 | 证据 |
|---|---|---|
| ① memory_load | 否（EMU 冒烟串口无 `memLoad:` 行；见 3.3） | 源码判定对照 + `FR_OK==0` 定义（`System/filesystem/fatfs/ff.h:277`）+ 调用方行为推演（`console.cc:2239-2260`、`memory.c:395-406`） |
| ② fr 未初始化 | 间接（KhiCAS 会话保存/退出路径经过 `save_console_state`/`write_file`，未触发 -1） | 源码判定对照 + 库内 `readpos=-1` 调用点（`console.cc:237/245`） |
| ③ f_close | 间接（冒烟中 `file_exists` 被调用，无超时/panic） | FatFs 锁语义（`ffconf.h:283-284`、`ff.c:4211-4237`）+ 冒烟 PASS |
| ④ OOM 野指针 free | 否（门禁无 OOM 注入） | 指针来源（`kcasporing_gl.c:35`）+ `vPortFree→free` 实现（`memMang.c:88-100`）+ 两个回滚分支行号 |

> 说明：本 OP 的缺陷集中在错误/回滚/返回值路径，EMU 门禁只能证明「正常路径未回归 + 无 panic」，不能逐条动态复现缺陷（尤其 ④ 需要内存压力注入）。这一点列入 §5 残余。

### 3.3 正常路径未回归

- 构建产物布局与基线完全一致（§3.1：sys/rom 字节数、text/data/bss、size 全同）。
- EMU-02/EMU-03/golden/KhiCAS 冒烟全部 PASS（§4），无 panic/timeout。
- KhiCAS 冒烟串口无 `memLoad:` 行（三份门禁串口日志 grep 计数均为 0），即本次门禁未覆盖 `memory_load` 动态路径；见 §5。

## 4. 门禁

### 4.1 EMU-02（qemu 10.1.5，`--skip-build`）

| tag | 代码状态 | 结果 |
|---|---|---|
| `op-020-emu02` | 修复后、未提交（dirty=True，head 34b2fb1） | PASS：serial_lines=116，Booting=2，SystemBooting=1，STATUS=1，VMEnable=1，panic/timeout/psense/noSystem/interrupted=0 |
| **`op-020-emu02b`** | **`b66735c` 干净树（dirty=False）** | **PASS：serial_lines=114，Booting=2，SystemBooting=1，STATUS=1，VMEnable=1，五个负向 marker 全 0；sys sha `9a4b1d19…`、image sha `3b6808e3…`，90 s** |

结果：`D:/github/HP39GLL/wt/out/emu02/runs/op-020-emu02b/result.json`（`git_head=b66735c`、`git_dirty=false`、`rom_present=true`）。

### 4.2 EMU-03 视觉/输入门禁

| tag | 参数 | 结果 |
|---|---|---|
| **`op-020-emu03`** | 默认 schedule `20,45,75,100`，`--seconds 250 --qmp-port 43440`，干净树 `b66735c` | **PASS**：serial_lines=161，shots=4（distinct_frames=3），frame 576×1152，markers `Booting...=2; System Booting...=1; SYSTEM STATUS=2; Virtual Memory Enable.=1; System Panic=0; MTD Waiting Timeout=0; psense compare ERROR=0; No System Installed=0; Boot Interrupted=0` |

结果：`.../wt/out/emu03/runs/op-020-emu03/result.json`（`git_dirty=false`）。

### 4.3 EMU-03 golden 门禁（desktop2）

| tag | 参数 | 结果 |
|---|---|---|
| **`op-020-emu03-gold`** | `--schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600 --seconds 250 --qmp-port 43440` | **PASS**：serial_lines=174，shots=2，`golden set=desktop2 ok=True`；`t=200 ratio=0.0000 (0/116289)`、`t=230 ratio=0.0000 (0/116289)`，均 ≤ 0.005；markers 全 0 |

结果：`.../wt/out/emu03/runs/op-020-emu03-gold/result.json`。即本项改动对桌面/启动画面**零像素差异**。

### 4.4 KhiCAS 进/退冒烟

| tag | 参数 | 结果 |
|---|---|---|
| **`op-020-khicas`** | `--schedule "f2@142,enter@165,enter@178,shift@200,esc@202,home@210,213,216,219,222,235,250,260" --key-hold-ms 600 --seconds 300 --qmp-port 43440` | **PASS**：serial_lines=227，shots=7，actions=6，markers 全 0（panic/timeout/psense/noSystem/interrupted=0） |

串口证据（`.../wt/out/emu03/runs/op-020-khicas/serial.log`）：

- 进入：`:141 KhiCAS STACK ADDR:02030a78`、`:148 open[1]:/xcas/session`（会话打开）、`:173 KhiCAS         	R	2	14184	5`（KhiCAS 任务出现在调度表）。
- 退出：`:199 save_console_state session.xw 96`、`:200 write_file session.xw 159` … `:209 Quit: done home=0 evt=3`（SHIFT+ON 后 HOME 确认退出，任务正常收尾；`home=0` 即 HOME 键触发的退出路径）。
- 退出后画面：`t=235/250/260` 三帧对 golden `desktop2/shot-200`、`shot-230` 用同一 `frame_diff(crop=22,190,553,409, threshold=24)` 计算，比值均为 **0.001462（170/116289）**，处于 `verification/README.md:94-96` 记录的 OP-009d 视觉基线（170/116,289），远低于 0.005 ⇒ 退出后回到与基准一致的桌面，无残留花屏/黑屏。

### 4.5 复现命令

`§bash
# 构建（期望 0 error / 9 warning，基线同值）
cd D:/github/HP39GLL/wt/op020
export PATH=/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:$PATH
export SOURCE_DATE_EPOCH=1700000000
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release '-DCMAKE_EXE_LINKER_FLAGS=-Wl,-L,D:/github/HP39GLL/wt/op020/build/System'
cmake --build build

# EMU-02
python verification/emugii_gate.py --repo D:/github/HP39GLL/wt/op020 --skip-build --tag op-020-emu02b --seconds 90
# EMU-03
python verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op020 --tag op-020-emu03 --seconds 250 --qmp-port 43440
# EMU-03 golden
python verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op020 --tag op-020-emu03-gold --seconds 250 --qmp-port 43440 \
  --schedule 'f2@142,200,230' --golden-set desktop2 --diff-crop '22,190,553,409' --key-hold-ms 600
# KhiCAS 进/退冒烟
python verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op020 --tag op-020-khicas --seconds 300 --qmp-port 43440 \
  --schedule 'f2@142,enter@165,enter@178,shift@200,esc@202,home@210,213,216,219,222,235,250,260' --key-hold-ms 600
# 编码门禁
python Script/check_encoding.py
`§

> 注：QMP 端口同时只能服务一台 EmuGii（并行开第二台会报 `Failed to find an available port`）；上述 4 条 EMU 命令须串行执行。

## 5. 残余与风险

1. **lfs 分支遗留反转判定**：`khicas_stub.cpp:1045` 的 `if(!fr)` 未改。当前 `FS_TYPE == FS_FATFS` 不编译；若未来切到 lfs，同一返回值反转会在该分支重现。修复需随 FS 切换一并验证。
2. **`screen_1bpp` 固定 VRAM 指针与死回退保留**：仍未改 `(char *)0x02000000`（`kcasporing_gl.c:35`）与 :559-562 的 `pvPortMalloc` 回退（恒不执行）。这符合「不改 0x02000000 语义」的最小改动约束，但意味着该缓冲永远无法真正由堆分配；OOM 分支现在只回收真堆的 `virtual_screen`。
3. **`memory_load` 的 fSize==0 路径仍泄漏 FIL**：`f_open` 成功后若 `f_size(f)==0`，函数直接 `return NULL`，未 `vPortFree(f)`（改前改后同）。它是缺陷①的邻接问题，为保持最小改动未并入；空文件场景才触发。
4. **`Bfile_*` 其他 C10 缺陷未修**：`!handle` 只打印不返回（改前 :824-827）、`Bfile_OpenFile_OS` mode 语义/错误统一 -1 等，仍在 `audit/modules/system-fs-apps.md:177` 的 C10 清单中。
5. **动态覆盖有限**：EMU 门禁未走 `memory_load`（串口无 `memLoad:`），也无 OOM 注入，故缺陷①④的修复只有静态/构建证据；真机或后续注入测试应验证：F 菜单配置修改后重启仍保留（①）、堆接近耗尽时进出 KhiCAS 不再 fault（④）。 2026-12-26：④ OOM 注入已补做（`audit/11-offline-tail.md` §2：修复臂 PASS、负向对照命中 `Access Invalid Address`/`System Panic![MEMORY UNMAP]`）；① 的 F 菜单持久化仍待真机。
6. **真机未验**：本项仅在 EMU（qemu 10.1.5 + NAND fixture）验证，未在真机 HP 39gII 上跑。风险低（改动只涉及错误路径与一次 `f_close`），按流程记入 `audit/09-device-pending.md` 待 lead 汇总。
7. **无新增约束违反**：无 C++ 异常/RTTI；无任务栈对象放大（`f_close` 调用不新增栈上大对象、`fr` 初始化 1 字、删除 2 行 free）；未改 `Libs/`；源码 UTF-8+CRLF（`Script/check_encoding.py` OK）。
8. **回滚命令**：`git revert --no-edit b66735c`（固件修复）与 `git revert --no-edit <doc-commit>`（本文档）；或整体 `git checkout build-125-opt && git branch -D opt/op-020-khicas-stub`。`Libs/` 未被修改，回滚后无需重编预编译库，按 §4.5 重新构建即可。
