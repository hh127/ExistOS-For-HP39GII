# OP-019 崩溃日志故障路径加固：设计与实施记录

> 分支：`opt/op-019-crashlog`（父 `b263783`，OP-018 文档提交）  
> 固件提交：`e6e4c71`（本文件由随后的 docs 提交引入）  
> 工具链：arm-none-eabi-gcc 10.3.1（锁定），`SOURCE_DATE_EPOCH=1700000000`  
> 日期：2026-12-11

## 1. 问题定义

CrashLog 的故障路径（`crash_handler()` → `crash_log_save()` → `crash_log_create_file()`）是整个日志系统里唯一"在系统已经不可信时仍要执行"的代码。OP-019 依据 `audit/modules/` 的 M 级发现（CrashLog 不校验 SP、不检查 f_write/f_sync、在故障上下文访问文件系统），做最小化加固，不改变正常路径的日志格式与 RAM 环形缓冲语义。

### 1.1 32 位越界/回绕读（真实缺陷）

改前 `System/crush/CrashLog.c:75-91`（旧版行号）：

- `:82` `mov %0, sp` 取的是**当前**SP（已进入 handler 的栈帧），`:90` 直接 `memcpy(buffer, (void*)sp, stack_size)`，只检查了 `buffer_size`，没有任何地址窗口校验。
- SP 落在 RAM 窗口末端时，256 B 拷贝会跨过 `RAM_BASE + OnChipMemorySize`；SP 本身非法（0、外设地址、被破坏的值）时在故障处理中再次触发异常，崩溃现场永久丢失；`sp + 256` 在 32 位上回绕时同样越界。
- `:138` 使用上述接口，丢弃了调用方送进来的故障 `sp` 参数，栈回溯实际采到的是 handler 自己的栈，证据价值下降。

### 1.2 短写与落盘失败被静默接受（真实缺陷）

改前 `System/crush/CrashLog.c:149-206`：

- `:160` `f_open` 的返回值 `res` 被赋值后再未使用；
- `:187`、`:191`、`:202` 三处 `f_write` 的返回值与 `bytes_written` 全部丢弃（`:191` 的 13 字节固定长度写同样不查）；
- `:206` `f_close` 不查返回值，整个函数**没有 `f_sync`**，`:141` 也不看 `crash_log_create_file()` 的 bool；
- 结果：卷满、卡被拔掉、写入只成功一部分时，`:145` 仍打印 `Crash log saved`，日志文件可能被截断且无任何提示。

### 1.3 故障上下文进入文件系统（兼容性风险）

- 改前 `:141` 无条件调用 `crash_log_create_file()`，后者在未初始化时还会先走 `crash_log_init()` → `f_mkdir()`。
- FatFs 配置 `System/filesystem/fatfs/ffconf.h:283-285`：`FF_FS_REENTRANT=1`、`FF_FS_TIMEOUT=3000`、`FF_SYNC_t=SemaphoreHandle_t`；`ffsystem.c:122-138` 用**非递归** `xSemaphoreTake(...,3000)`。若崩溃任务恰好持有卷互斥量，handler 会在故障上下文里阻塞 3000 tick 再失败；若故障来自中断或堆已损坏，文件系统调用本身即不安全，可能把损坏的目录写回 NAND。

### 1.4 重入无保护（真实缺陷）

改前 `:328-383` 的 `crash_handler()` 没有重入标记：handler 内再次触发异常（例如打印时堆已损坏）会递归进入，栈很快耗尽，第二次崩溃覆盖第一次现场。

### 1.5 可达性与验证方式

故障路径无法在 EMU 中端到端驱动（`crash_handler()` 最后 `while(1)` 停住 CPU，NAND 镜像也要 F2 之后才格式化），因此采用"真实源码 + 宿主 FatFs stub"的 A/B 测试台：同一份 `CrashLog.c` 分别编译改前/改后两棵树，用故障注入式 stub 覆盖短写、`f_sync` 失败、故障上下文等分支（见 §3.2）。

## 2. 修改方案

### 2.1 修改表（行号为改后工作区）

| 文件:行 | 改动 |
| --- | --- |
| `System/crush/CrashLog.c:28-36` | 新增 `static volatile bool crash_log_in_fault`、`static volatile int crash_handler_active`；`extern uint32_t OnChipMemorySize`（RAM 窗口来源，见 `SystemConfig.h` 的 SWAP/RAM 布局） |
| `System/crush/CrashLog.c:91-114` | 新增 `crash_log_capture_stack(buffer, size, sp)`：`sp==0` / `sp<RAM_BASE` / `offset>=ram_limit` 返回 0；`ram_limit = OnChipMemorySize`，为 0 或大于 `GUEST_RAM_LOGICAL_SIZE`（282624，`include/MemLayout.h:19/25`）时回退到后者；长度 clamp 到窗口末端且上限 256，再 `memcpy` |
| `System/crush/CrashLog.c:116-121` | `crash_log_get_stack_trace()` 改为取当前 SP 后转调 `crash_log_capture_stack()`，保持旧 API 语义 |
| `System/crush/CrashLog.c:128-130` | `crash_log_init()`（内部 `f_mkdir`）仅在 `!crash_log_in_fault` 时调用 |
| `System/crush/CrashLog.c:168-170` | 栈采样改用调用方传入的故障 `sp`（`crash_log_capture_stack(..., sp)`） |
| `System/crush/CrashLog.c:172-180` | 故障上下文只写 RAM 环形缓冲 + 串口，不调用 `crash_log_create_file()`；正常上下文保持原行为 |
| `System/crush/CrashLog.c:184-185` | 统一打印 `Crash log saved: %s (persisted|RAM only)` |
| `System/crush/CrashLog.c:228-237` | 头部 `f_write` 检查 `res != FR_OK || bytes_written != expected`，失败打印 `Failed to write crash log header` 并 `f_close` 返回 false |
| `System/crush/CrashLog.c:240-246` | `Stack Trace:` 13 字节固定写同样检查 |
| `System/crush/CrashLog.c:248-265` | 每行十六进制栈数据写检查长度与返回值，失败返回 false |
| `System/crush/CrashLog.c:268-275` | 新增 `f_sync()`；失败打印 `Failed to sync crash log file`，关闭后返回 false（`f_close` 不保证数据落介质） |
| `System/crush/CrashLog.c:277-281` | `f_close` 返回值检查，失败返回 false |
| `System/crush/CrashLog.c:313-360` | littlefs 分支做等价加固（`lfs_file_write` 长度、`lfs_file_sync`、`lfs_file_close` 返回值）；该分支当前未编译，只保持语义 parity |
| `System/crush/CrashLog.c:435-447` | `crash_handler()` 重入守卫（已置位则 `while(1)` 停住，不再递归）；进入即置 `crash_log_in_fault = true` |
| `System/crush/CrashLog.c:482-483` | 从 handler 调 `crash_log_save()` 时已带 fault 标志，从而走 RAM-only 路径 |
| `System/crush/CrashLog.h:62` | 新增 `crash_log_capture_stack()` 声明（供宿主测试台与后续正常上下文调用方使用） |

### 2.2 语义取舍

1. **故障上下文不落盘**：`FF_FS_REENTRANT=1` 且互斥量不可递归，故障时进入 FS 可能死锁 3000 tick 或写坏卷；RAM 环形缓冲 + 串口 dump 已足够定位问题，故 fault 上下文只保留 RAM 记录。
2. **正常上下文保持原格式与行为**：仅新增 `f_sync` 与失败返回 false；日志文件内容格式不变。
3. **串口输出只改一行**：`Crash log saved` 增加 `(persisted|RAM only)` 后缀，便于区分是否真正落盘；`SYSTEM CRASH` 块格式未动。
4. **不新增日志类型/字段**：`crash_log_t` 布局不变，RAM 环形缓冲语义不变。
5. **littlefs 分支**：本板构建走 `FS_FATFS`（`SystemConfig.h`），littlefs 分支不编译；只做同构修改，避免两套实现行为分叉，未纳入验证口径。

## 3. 证据

### 3.1 干净 SDE 构建（0 新增告警，尺寸增量）

`rm -rf build` + `SOURCE_DATE_EPOCH=1700000000` 完整构建（`out/op019/logs/sde-{config,build}.log`）：

| 产物 | 结果 |
| --- | --- |
| 编译告警 | **0 error / 9 warning**（与基线一致，均为 Libs/khicas 既有 `register` 告警） |
| `build/System/ExistOS.sys` | **4,657,856 B**，sha256 `303c67bc992d0ae603a1318492277c544de2aa4f4e3bbaa5458e515df2520574`（OP-018 基线 4,657,064 B ⇒ +792 B） |
| `build/System/sys.elf` | text **4,653,315** / data 4,532 / bss 27,856 / dec 4,685,703（text +792，data/bss 不变） |
| `System Symbol Hash` | `65e019c3`（新增 `crash_log_capture_stack` 等符号导致，符合预期） |
| `build/OSLoader/rom.bin` | **96,600 B**，sha256 `f1962a506c0659227e82bd4033705e348b4c4203d622a50c5a319f46d8283d39`（与 OP-018 逐字节相同；OSLoader 不链接 `System/`） |
| `build/OSLoader/rom.elf` | text 94,484 / data 2,116 / bss 387,520 / dec 484,120（不变） |
| `build/OSLoader/OSLoader.sb` | 96,832 B，`verify_sb: OK (96832 B, 6052 blocks, v1.1, 1 sections, first tag block 9)` |

说明：`OSLoader.sb` 的 sha256 在不同次构建间会变化（本机三次构建分别得到 `39da93ac…`/`7bbe260e…`/`957b389f…`，而 `rom.bin` 与块数 6052 始终相同）。这是 `tools/sbtools_win/elftosb` 打包器自身写入的构建时信息，属既有行为，与本次改动无关；因此字节一致性锚点使用 `ExistOS.sys` 与 `rom.bin`，`OSLoader.sb` 只用 `verify_sb` 的结构性校验。

### 3.2 宿主 A/B 测试台（关键证据）

`out/op019/host/`：同一份真实 `CrashLog.c` 编译两棵树（改前 = `git show HEAD:System/crush/CrashLog.c`，改后 = 工作区），仅把 3 行 ARM 内联汇编替换为宿主变量（`pc`/`lr` 置 0、`mov %0, sp` 改为 `sp = host_test_sp`），其余逻辑逐字未改。FatFs/SystemFs/FreeRTOS 由 `out/op019/host/stub_fs.c` 提供，可注入短写、`f_sync` 失败并统计 `f_open/f_write/f_sync/f_close/f_mkdir` 调用次数；测试台在 `0x02000000` 用 `VirtualAlloc` 预留 282624 B，使 32 位 guest SP 在宿主机上成为合法地址。

改前树（`out/op019/results/test_old.log`，13 项 PASS）与改后树（`test_new.log`，20 项 PASS）对照：

| 检查项 | 改前 | 改后 |
| --- | --- | --- |
| SP = 0 / 低于 RAM / 越过 RAM 末端 / `0xFFFFFFFF` 回绕 | 无此 API，未校验 | 全部拒绝，返回 0 字节 |
| 合法 SP 采样 256 B | 采样当前 SP（handler 帧） | 按传入 SP 采样，内容与填充模式一致 |
| RAM 末端附近采样 256 B | 越过窗口 | clamp 到窗口内 8 B |
| 正常保存 `f_sync` 次数 | 0 | 1 |
| 短写结果 | 接受（返回 true） | 拒绝（返回 false） |
| `f_sync` 失败结果 | 接受（返回 true） | 拒绝（返回 false）并 `f_close` |
| 故障上下文文件系统调用 | 有（`f_open`/`f_write`/`f_close`） | **0 次**，只打印 RAM-only 提示 |
| 故障日志 SP / 栈字节 | `0x02002000` / 256 B | `0x02002000` / 256 B（与改前一致） |

两棵树均为 `RESULT PASS (failures=0)`：改前树的 PASS 表示"旧行为符合旧预期"，其测试本身记录了缺陷（无 `f_sync`、短写被接受、故障路径进 FS）；改后树的 PASS 才代表加固目标达成。`out/op019/README.md` 记录了测试台用法与同一张 A/B 表。
### 3.3 EMU-02 冒烟门禁：PASS

`out/op019/logs/emu02.log`：`tag=op019-final1 verdict=PASS`，注入 `sys_bytes=4,657,856`、`sys_sha256=303c67bc…`、`image_sha256=73df9fcdf193220adf9a915d331dc0435a9640004a053cda7ce64f00f8144fb0`、magic `EF E0 5A EF DE AF CD FE`；串口 484 行，`Booting...=2`、`System Booting...=1`、`SYSTEM STATUS=6`、`Virtual Memory Enable.=1`，`System Panic/MTD Waiting Timeout/psense compare ERROR/No System Installed/Boot Interrupted` 全 0；run 目录 `out/emu02/runs/op019-final1`。

### 3.4 EMU-03 桌面 golden 门禁：PASS

`out/op019/logs/emu03.log`：`tag=op019-golden1 verdict=PASS`，250 s、串口 1310 行、2 张截图、`distinct_frames=1`，golden set `desktop2` 两帧 `t=200`/`t=230` 的 match ratio 均为 **0.0000（changed=0/116,289）**；markers 中 `System Panic=0`、`MTD Waiting Timeout=0`、`psense compare ERROR=0`、`No System Installed=0`、`Boot Interrupted=0`；run 目录 `out/emu03/runs/op019-golden1`。

### 3.5 编码与空白门禁

- `python Script/check_encoding.py` → `encoding gate: OK (351 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)`；
- `git diff --check` 无输出；新增代码全部 ASCII，未触碰 GBK 文案。

### 3.6 未进入固件镜像的边界

`tools/sys_signer/`、`tools/sbtools/` 未改动；`OSLoader/` 产物逐字节不变（§3.1）。本次改动只影响 `System/` 镜像内的 `CrashLog` 代码与符号表。

## 4. 门禁命令

构建（干净、固定时间戳）：

```bash
cd ExistOS-For-HP39GII
export PATH=/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:$PATH
export SOURCE_DATE_EPOCH=1700000000
rm -rf build && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
```

验证链：

```bash
python verification/emugii_gate.py --skip-build --tag op019-final1 --seconds 90
python verification/emu03_visual.py --tag op019-golden1 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600
bash out/op019/host/build.sh
python Script/check_encoding.py
```

宿主 A/B 测试台的具体结果见 `out/op019/README.md` 与 `out/op019/results/test_{old,new}.log`。

## 5. 风险与副作用

1. **故障后日志不落盘**：RAM 记录随复位/断电丢失，只能依赖串口 dump。这是刻意的安全取舍——故障上下文进入 FS 的死锁/写坏卷风险更高；真机排障时需抓串口（§6）。
2. **`OnChipMemorySize` 依赖**：外部变量若为 0 或异常大，回退到 `GUEST_RAM_LOGICAL_SIZE`（282624），仍保证窗口合法；该变量在启动早期由内存探测赋值，崩溃发生在更早阶段时走回退值。
3. **RAM 窗口内读取不会二次 fault**：`memcpy` 只在 `[RAM_BASE, RAM_BASE+ram_limit)` 内进行，该区间为片上 SRAM，无 MMU 缺页路径。
4. **重入守卫会停住 CPU**：第二次故障不再输出串口信息，第一次的 dump 已完整打印；若未来需要记录第二次故障，需要无锁的串口直写路径，超出本 OP 范围。
5. **串口文案变化**：`Crash log saved` 增加 `(persisted|RAM only)` 后缀；仓库内无解析该文本的工具，EMU 门禁按 marker 计数不受影响。
6. **littlefs 分支未编译验证**：只做语义 parity 修改，若将来切到 littlefs，需要重新跑宿主/真机验证。
7. **宿主测试台不等价于真机**：stub 的 FatFs 行为是简化的（无真实 NAND 时序、无并发），它证明的是代码路径与边界处理，不证明 NAND 层行为；真机故障注入不在本离线批范围内。

## 6. 真机无新增

必须真机项保持 **32** 项不变。OP-019 不引入新的真机验证义务：正常启动/桌面/文件系统路径无行为变化（EMU-02/EMU-03 覆盖），仅崩溃后的串口输出多一行提示。可选（非必须）：在真机上触发一次已知崩溃，确认串口出现 `Crash log kept in RAM (fault context; filesystem not touched)` 与 `SYSTEM CRASH` 块——属于观察项，不计入必测清单。

## 7. 回滚

```bash
git revert e6e4c71
```

回滚只需还原 `System/crush/CrashLog.c` 与 `System/crush/CrashLog.h` 两个文件；宿主测试台在 `out/`（不入库），回滚后仍可用于回归。

## 8. 实施记录

- 2026-12-11：从 `b263783`（OP-018 文档提交）切出 `opt/op-019-crashlog`；
- 补丁脚本 `out/op019/patch_op019.py`（marker 分段替换、CRLF 安全、断言旧文本唯一），空白修正 `out/op019/fix_ws.py`；
- 宿主 A/B 测试台 `out/op019/host/{prep.py,test_crashlog.c,stub_fs.c,build.sh}` + `out/op019/README.md`；
- 构建/门禁日志：`out/op019/logs/sde-{config,build}.log`、`out/op019/logs/emu02.log`、`out/op019/logs/emu03.log`；
- 固件提交 `e6e4c71`（2 文件 +155/−31），紧随本设计文档的 docs 提交，之后 ff 合并回 `build-125-opt`。
