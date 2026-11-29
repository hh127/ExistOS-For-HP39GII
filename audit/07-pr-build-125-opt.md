# PR：`build-125-opt` — 审计驱动的 8 项单点修复 + 3 条验证链

> 状态：**评审就绪（可合并）** ｜ 生成时间：2026-11-29 12:20（Asia/Shanghai；v3，含 OP-009）
> 基线：`af62335`（`upstream/build-125` = tag `build-125`） ｜ 头：`9e6d14c`（分支 `build-125-opt`，29 commits）
> 审计基线文档：`audit/00-baseline.md`、`audit/02-summary.md`、`audit/TASKS.md`

---

## 0. 一句话摘要

把阶段 0–2 审计（44 条 OP、275 项风险）中优先级最高的 7 个缺陷族（**OP-001/002/003/004/005a/006/008**）与阶段 5 的显示帧缓冲生命周期缺陷族（**OP-009**）做成**逐点独立、可单独回滚**的 commit，并配套 **EMU-01/02/03** 三条可复现验证链（全链路启动、统一回归门禁、图形/按键注入）与完整审计文档。

- **30 个提交**：12 个固件/观测 commit、17 个验证链/文档 commit、本 PR 文档 commit（其后的纯文档修订不改变计数）。
- **源码净改动**：16 files **+549 / −161**（`OSLoader/` 14 files +499/−129；`System/` 5 files +156/−32）。
- **二进制影响**：`ExistOS.sys` 5,274,932 → **5,275,852 B（+920）**；`rom.bin` 93,012 → **94,372**（+1,360 B）、`OSLoader.sb` 93,248 → **94,608**（+1,360 B）。
- **门禁**：clean build **0 error / 9 warning（与基线同 9 条，零新增）**；EMU-02/03 全链路 **PASS**（详见 §4）。

---

## 1. 基线与范围

| 项目 | 值 |
| :--- | :--- |
| 基线 commit | `af62335`（`upstream/build-125`，tag `build-125`） |
| 本 PR 头 | `9e6d14c`（实现头 `c0bb0bd`；其后仅 `audit/` 文档提交，含本 PR 文档 commit） |
| 提交数 | 30（29 个实现/验证链/文档 commit + 本 PR 文档 commit；纯文档修订不改变计数） |
| 改动文件 | 41：源码 16、审计文档 23、`AGENTS.md` 1、`.gitignore` 1 |
| 源码改动 | `OSLoader/`：`Config/SystemConfig.h`、`HAL/display_up.h`、`HAL/mtd_up.c`、`LowLevelAPI/llapi.c`、`VmMgr/vmMgr.c`、`drivers/display/display_up.c`、`drivers/stmp_gpmi.c`、`msc_disk.c`、`start.c`、`vectors.c`；`System/`：`graphics/UICore.h`、`graphics/UICore.cpp`、`graphics/SystemUI.c`、`utils/sys_llapi.c`、`utils/sys_llapi.h`；仓库根 `llapi_code.h` |
| 工具链 | arm-none-eabi-gcc 10.3（锁定）、CMake + Unix Makefiles、`-j8` |
| 编码/换行 | 16 个源码文件全部 `i/lf w/crlf`（仓库 blob LF、工作区 CRLF，与上游一致，无整文件行级 diff；`UICore.cpp` 为 GBK，采用字节级替换，未整体重编码） |
| 分支策略 | 每个 OP 一个 `opt/op-*` 分支 → 1–2 个 commit → 快进汇总到 `build-125-opt`；`out/pr/` 内含按 commit 生成的 `.patch` 与 `build-125-opt.bundle` |

---

## 2. 提交清单

| # | Commit | 类型 | 内容 |
| :--- | :--- | :--- | :--- |
| 1 | `fca3aa2` | 固件 | msc: harden MSC callbacks against untrusted USB host input (**OP-001**) |
| 2 | `63caa01` | 固件 | mtd: bound MTD operation retries on timeout (**OP-002**) |
| 3 | `95f8133` | 固件 | gpmi: fix psense error-descriptor comparison for write/erase (**OP-003**) |
| 4 | `8220f95` | 固件 | panic: stop writing into string literals in `VM_Unconscious` (**OP-004**) |
| 5 | `4d75862` | 固件 | llapi: make slow-SWI queue drops observable and report failure to guest (**OP-005a**) |
| 6 | `00ae3a3` | 文档 | docs(audit): 阶段 0–4 审计报告、OP 设计与 EMU-01 全链路记录 |
| 7 | `ad75108` | 工程 | chore: ignore local `out/`、`build/` 与验证产物 |
| 8 | `3201337` | 工具 | docs(audit): EMU-02 统一验证 harness（build/inject/run/assert/JSON） |
| 9 | `4eccca0` | 设计 | docs: OP-006 阶段 3 设计与阶段 5 看板快照 |
| 10 | `84c93da` | 固件 | vm: unify page-fault exit handling and make IRQ stalls observable (**OP-006**) |
| 11 | `77d66a3` | 文档 | docs: OP-006 实施记录、EMU-02 已知缺陷、看板更新 |
| 12 | `ff9408e` | 固件 | obs: sample page-fault and queue counters from the battery monitor (**OP-006b**) |
| 13 | `ef16a92` | 文档 | docs: EMU-02 build 模式修复与 OP-006b 采样通道 |
| 14 | `e66ab9a` | 工具 | docs: EMU-03 图形/按键验证链（QMP screendump + 输入注入） |
| 15 | `8884ab5` | 固件 | vm: drop unused `g_pagefault_stuck_cnt` counter（评审清理，−1 行） |
| 16 | `03bde63` | 文档 | docs: OP-006 D4 最终落点记录 |
| 17 | `fe31f60` | 文档 | docs: PR package for build-125-opt（v1，已被本文件取代） |
| 18 | `59062e1` | 文档 | docs: EMU-03 V1/V3 首次验证（**结论已于 #22 更正**） |
| 19 | `5d48736` | 设计 | docs: OP-008 阶段 3 设计（8 缺陷、M1–M6、D1–D5） |
| 20 | `b82ba80` | 固件 | ui: bound title and GBK drawing buffers in UICore (**OP-008a**) |
| 21 | `5eb5ecc` | 固件 | ui: bound file-manager names/paths and check allocations (**OP-008b**) |
| 22 | `e43ac52` | 文档 | docs: OP-008 实施记录、EMU-03 点击/golden 更正、看板更新 |
| 23 | `f74483e` | 文档 | docs: record OP-008 merge into build-125-opt |
| 24 | `6bb44bf` | 文档 | docs: refresh PR package for 23 commits (adds OP-008) |
| 25 | `2de6c4f` | 设计 | docs: OP-009 stage-3 design（9 缺陷、M1–M7、D1–D6）与看板更新 |
| 26 | `86da719` | 固件 | disp: remove dangling stack waiter and bound display waits (**OP-009a**) |
| 27 | `c0bb0bd` | 固件 | ui: gate display buffer release behind a suspend barrier (**OP-009b**) |
| 28 | `1b85217` | 文档 | docs: OP-009 implementation record, EMU-03 golden seeding fix, task board update |
| 29 | `9e6d14c` | 文档 | docs: correct OP-009 build artifact sizes |

> 合并建议：源码 commit 为 #1–5、#10、#12、#15、#20、#21、#26、#27（12 个），其余为工具/文档；若上游只想要最小修复集，可只 cherry-pick 这 12 个。**不要 squash**，保留逐点 revert 粒度。

---

## 3. 逐项修复（缺陷 → 修法 → 证据 → 行为变化 → 回滚）

> 逐条缺陷的源码行号与补丁草案见对应设计文档 §2/§3（行号以 `af62335` 基线标注）；本节只给结论与验收证据。

### 3.1 OP-001 — MSC 回调对不可信 USB 主机输入的边界加固
- **缺陷**：INQUIRY 的 11 B vendor 串拷入 `vendor_id[8]`（越界写 3 B）；`MscSetCmd` 无条件从源读 32 B（读字符串字面量越界）；LBA40 写路径 `bufsize-1`、`strlen(...)-1` 在 `bufsize==0`/首字节 0 时按 `uint32_t` 回绕成 `0xFFFFFFFF` 越界写；`binBuf` 写无上界（lba=167、bufsize=2048 时越过 32 KiB 缓冲区 1,536 B）；cluster3 读缺 `binBuf == NULL` 判空；case40 读忽略 `offset`；`FTL_*`/`MTD_*` 返回码被丢弃且恒 `return bufsize`（向主机谎报成功）。另修 SCSI `resplen` 为 `uint16_t` 导致 `-1` 变 65535 的失败态丢失。
- **修法**：`sizeof(...)−1` 拷贝（依赖 TinyUSB 调用前空格预填）；`MscSetCmd` 改长度受限手写循环并 `const` 化；LBA40 读按 `offset` 分片、写拒绝 `bufsize==0`/`offset!=0` 并规整 `\r\n`；cluster3 读写加 `NULL` + `off+bufsize > CDC_BINMODE_BUFSIZE` 双判（宏上移至 `SystemConfig.h`）；SYS_DATA 读写检查 FTL/MTD 返回码（RAW 读 `<0` 失败、`1`=空页正常）；`resplen` 改 `int32_t` 并对截断加显式转换。
- **验收**：clean build 0 error/9 warning；EMU-02 全链路 PASS（USB 回调在启动早期即被枚举路径覆盖）；**真机 USB 枚举与主机端边界用例待验证**（§7）。
- **行为变化**：主机侧读写失败现在返回 `-1` → TinyUSB 置 CSW FAILED/STALL（原为静默成功）；`INQUIRY` 的 vendor/product/rev 以空格填充至定长。
- **回滚**：`git revert fca3aa2`（3 files，+74/−41）。

### 3.2 OP-002 — MTD 超时重试计数死循环
- **缺陷**：`mtd_up.c` 超时分支 `if(retry_cnt) { goto retry; retry_cnt--; }` —— **递减位于 `goto` 之后**，`retry_cnt` 恒为 5 → 单次 NAND 操作失败可无限重发（硬件看门狗失效即永久挂起）；且重发前不清 GPMI 完成/错误中断挂起位。
- **修法**：递减移到 `goto` 之前并将 `retry_cnt` 由 5 改为 **1（最多 2 次尝试）**；重试与最终失败前均先关 `HW_IRQ_GPMI`/`HW_IRQ_GPMI_DMA`、清 `APBH_CTRL1` 的 CH4 CMDCMPLT/AHB_ERROR 挂起位再重新使能（D2-A）；新增 `g_mtd_timeout_cnt` 并在 `printTaskList` 输出。
- **验收**：TEMP 注入（`pdMS_TO_TICKS(1)` + 屏蔽 READ DMA）实测每 op 恒 `MTD Waiting Timeout! 1`→`! 0` 两条，无 panic、系统继续运行（原实现会无限重发）；TEMP 已还原（`TEMP` 标记 0）。
- **回滚**：`git revert 63caa01`（2 files，+27/−2）。

### 3.3 OP-003 — GPMI 写/擦完成判定比较错链
- **缺陷**：`portMTD_DMA_ISR()` 中 WRITE 与 ERASE 分支拿 **读链** 错误描述符 `&chains_read[8]` 与完成指针比较（写/擦错误链尾实为 `chains_write[10]` / `chains_erase[8]`），错误分支永不命中 → 一律走 `MTD_upOpaFin(0)`：**psense 失败被报成功**。COPY 的写相位同样错比。
- **修法**：3 处常量替换为正确链尾（`&chains_write[10]`×2、`&chains_erase[8]`）；失败码保持既有 `1`，COPY 写相位保留 `0x0E0E0E0E`；读链行为不变。
- **验收**：正常路径 EMU-02 冒烟 `psense compare ERROR` 0（无误报）；**真机/EMU 的 psense 失败注入待验证**（§7）。
- **回滚**：`git revert 95f8133`（1 file，3+/3−）。

### 3.4 OP-004 — `VM_Unconscious` 向字符串字面量 `strcat`
- **缺陷**：panic 路径 `DisplayPutStr(240 - 8*strlen(res), 5, strcat(res, " "), ...)` 对传入的 `.rodata` 字面量做 `strcat` 写操作（8 个调用点全部传字面量）→ 只读段写：可能触发二次 fault、破坏相邻常量，且 panic 现场不可信。
- **修法**：形参改 `const char *`；组串改本地 `char msg[24]`（`strlen` 截断到 `sizeof(msg)-2`、`memcpy`、补空格+0）；x 坐标用有符号钳位 `int32_t x = 240 - 8*(int32_t)(n+1); if (x < 0) x = 0;`；`sprintf` 寄存器 dump 路径不变。3 个文件的原型同步。
- **验收**：clean build 0 error/9 warning；EMU-02 全链路 PASS；panic 面板视觉回归**待专门触发**（§7）。
- **回滚**：`git revert 8220f95`（3 files，+17/−4）。

### 3.5 OP-005a — 慢速 SWI 队满静默丢
- **缺陷**：`arm_vector_swi` 慢速路径 `xQueueSendFromISR(LLAPI_Queue, ...)` 返回值未检查且 case 落穿到 `default: vTaskSwitchContext()`；队满（深度 8）时调用被**静默丢弃**，guest 收到的 R0 是陈旧值。
- **修法**：检查 `!= pdTRUE` → `g_llapi_drop_cnt++` 且 `*pRet = (uint32_t)-1` 明确告知 guest；`llapi.c` 新增 `g_llapi_drop_cnt`/`g_llapi_queue_max`（`volatile`）并在接收后用 `uxQueueMessagesWaiting` 采样深度；`printTaskList` 输出 `SWI Queue MaxDepth/Drops`；`llapi.h` 契约扩展留 005b（本次不改 ABI）。
- **验收**：FreeRTOS 语义已核对（`queue.c` 成功 `pdPASS`、满队 `errQUEUE_FULL`）；正常路径零回归（EMU-02 PASS，`SWI Queue Drops:0` 实测可见）；**队满注入未完成**（§7）。
- **回滚**：`git revert 4d75862`（3 files，+19/−1）。

### 3.6 OP-006 + OP-006b — 缺页标志出口统一收口（8 个出口）
- **缺陷**：`g_vm_in_pagefault` 置位后，**8 个**出口中只有 5 处成功路径清零；E1（DFLPT 重载命中 resume）、E4/E6/E7（静默 printf/VM_ERR）等残留标志 → 虚拟中断/LLIRQ 路径永久停摆（guest 假死）；ISR 队满丢帧同样不复位；标志为普通 `bool`，跨 ISR/task 无 `volatile`。
- **修法**：新增 `pagefault_end()`/`pagefault_fail()` 两个内联收口（计数+panic+清标志），替换 5 处手写清零；E1 补清零；E2/E3/E5 改走 `pagefault_fail`；E4/E6/E7 由静默改为 panic；`vectors.c` DAB/PAB 两处队满 → `g_pagefault_drop_cnt++` + 复位标志；标志与计数 `volatile` 化；`PageFault Entries/Panics/Drops` 经 OP-006b 挪到每 3 s 必跑的 `vBatteryMon` 周期块（`PF Stats:` 行）。
- **验收**：A/B（新 vs 基线 `3201337`）串口行数 95 vs 93、标记全等 → 非回归；TEMP 注入（`LLIRQ_task` 内置位标志）100 s 复现"虚拟中断停摆"且 `PageFault Entries:554 / Panics:0 / Drops:0`，还原后签名恢复；EMU-02 `PF Stats` 实测 `E:0→573`、`Queue Stats` 24 次采样。
- **回滚**：`git revert 84c93da ff9408e 8884ab5`（后者为 −1 行清理）。

### 3.7 OP-008 — UI 堆/字符串安全批修（8 条缺陷）
- **缺陷**：① 窗口标题 `pvPortMalloc(strlen(title))` 少 1 B 且 `strcpy` 无判空 → **堆越界写 1 B**；② `refreshTitle()` 把标题当**格式串**传给 `draw_printf`（`%` 注入/读栈）；③ `draw_printf` 用 `vsprintf` 写 256 B 栈缓冲，文件管理器把 2048 B `pathNow` 格式化进去 → **栈缓冲可溢出 ≤1791 B**；④ `draw_char_GBK16` 的 `lv/hv = (c & 0xFF)-0xa1` 无下界、上界只比较末地址（`94*hv+lv` 增大后可能越过 `offset+32`）；⑤ 目录项 `calloc(255)` 对 FatFs `FF_LFN_BUF+1 = 256` 差 1–2 B；⑥ 路径 `strcat(pathNow, name)`、`getWholePath` 的 `memset(ans,0,512)` 与 2048 缓冲不一致且 `strcat` 无界；⑦ 进入目录 `calloc(strlen(name)+1)` 后 `strcat("/")` → **每次进入目录必然越界 1 B**（正常路径）；⑧ `getSuffix` 对超长扩展名 `strncpy` 无界且可能不补 NUL；另有多处分配未判空。
- **修法**：标题 `+1` 分配 + `memcpy` + 判空；`refreshTitle` 走 `"%s"`；`vsnprintf` + 截断；GBK 双边界（`0xA1..0xFE`）+ `offset+32 <= end-start`；新增 `UI_DIR_NAME_MAX (FF_LFN_BUF+1)`、`UI_PATH_MAX 2048`、`ui_path_append()`，目录项 256 B、有界 `strncpy`+NUL、进目录先分配后挂链（`strlen+2`）、`getSuffix` 截断 63+NUL；三处分配块判空并释放已分配项（`printf("VMM: UI alloc failed\n")`）。
- **验收**：clean build **0 error / 9 warning（=基线）**，`ExistOS.sys` **+840 B**（5,275,772）；EMU-02 PASS（`op008-verify` 100 行 / `op008-final` 94 行，错误标记全 0）；**EMU-03 稳定态 golden match ratio 0.0011（136/124785，<0.5%）**=视觉零回归；**文件管理器路径实测跑通**（F2 格式化 → F5：`1 item(s) [./] (1/1)`、`exitos_config.json`，串口 152 行、无 panic）→ 验证了 M5/M6 的目录分配/有界拷贝/路径拼接/格式化截断路径。
- **回滚**：`git revert 5eb5ecc && git revert b82ba80`（先新后旧）。

### 3.8 OP-009 — 显示帧缓冲生命周期与异步 flush 解耦（9 条缺陷）
- **缺陷**：① `DisplayFlushArea/DisplayReadArea/DisplayBoxBlock/DisplayFillBoxBlock` 把**栈上** `bool fin` 的地址塞进队列项，函数返回后驱动侧仍会写该地址 → 栈悬垂（S1/S6）；② 全部 `xQueueSend` 用 `portMAX_DELAY`，display 队列满时调用方永久阻塞（S2）；③ `UI_Suspend` 释放 `disp_buf` 时队列中最多 4 个未处理 flush 仍持该缓冲裸指针 → UAF（S3）；④ guest flush 以 `block=false` 异步读 guest VRAM，SWI 返回后 guest 可继续改写/换页 → 撕裂（S4）；⑤ 挂起期无闸门，新 flush 可继续入队（S5）；⑥ `DisplayPutStr` `pvPortMalloc(strlen(s))` 少 1 B（S7）；⑦ 无任何丢帧/等待计数，问题不可观测（S8）；⑧ `emergencyBuffer()` 返回静态地址却会被 `releaseBuffer()` `vPortFree`（S9）。
- **修法**：M1 通知化（新增 `disp_notify/disp_prepare_wait/disp_wait_done/disp_send` 四个 helper，队列项 `pars[5]` 存 waiter 句柄，四个显示 API 改 `bool` 返回）；M2 `LL_SWI_DISPLAY_FLUSH` 改同步（`block=true`）；M3 发送超时 100 ms + `g_disp_drop_cnt/g_disp_wait_to_cnt/g_disp_max_pending` 计数；M4 `DisplayBeginSuspend(timeout_ms)`/`DisplayEndSuspend()` drain barrier（guest 侧 500 ms；`SystemUI.c` 在 `vTaskSuspend(pUITask)` 与 `UI_Resume()` 两侧调用，新增 SWI `LL_SWI_BASE+104/105` 即 `0xEE68/0xEE69`）；M5 `DisplayPutStr` `strlen+1` + 判空；M6 `UICore` 增加 `disp_emergency` 所有权标志；M7 `Disp Stats: Max/Drops/WaitTO` 经每 3 s 必跑的 `vBatteryMon` 周期块输出。
- **验收**：clean build **0 error / 9 warning（=基线）**，21 s；`ExistOS.sys` **+80 B**（5,275,852）、`rom.bin` +612（94,372）、`sb` +624（94,608）；EMU-02 `op009-verify`(398 行)/`op009-wait1s`(222)/`op009-final`(178) 全 PASS；EMU-03 `op009-c3` 三段 `ratio=0.0000`、`op009-c3-final` t=200 `ratio=0.0000`（changed 4/124785）= **视觉零回归**；`Disp Stats WaitTO` 由 200 ms 的 7 次降为 1000 ms 的 0 次 ⇒ 等待超时取 **1000 ms**。
- **行为变化**：guest flush 由异步变同步（SWI 返回即完成，单次延迟增加至多一帧读取时间）；新增两条 SWI（旧 guest 不受影响）；`DisplayPutStr`/`DisplayReadArea` 为内部 API 签名变化。
- **回滚**：代码 `git revert c0bb0bd 86da719`（先 guest 后驱动，最后 `git revert 1b85217 9e6d14c` 回滚文档）。

---

## 4. 验证矩阵

| 场景 | 手段 | 结果 | 证据 |
| :--- | :--- | :--- | :--- |
| 编译门禁 | 删 `build/` 后 clean build | **0 error / 9 warning**（=基线 9，零新增） | `out/emu02/runs/op008-final/build.log` |
| 全链路启动 | EMU-01：本 PR `rom.bin` + 本 PR `ExistOS.sys` 注入 NAND 页 1984，120 s | A/B/C 三组均到 guest 状态；PR 组串口 318 行、`STATUS`×6、panic/timeout/psense 全 0 | `audit/04-emu01-fullchain.md`、`out/phase4/emu01/` |
| 统一回归门禁 | EMU-02 `-Tag op008-final`（120 s，clean 构建） | **PASS**：Booting 2 / SystemBooting 1 / STATUS 1 / VMEnable 1；panic·timeout·psense·noSystem·interrupted = 0；串口 94 行 | `out/emu02/runs/op008-final/result.json` |
| OP-009 回归 | EMU-02 `-Tag op009-final`（60 s，clean 构建） | **PASS**：178 行、Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1；错误标记全 0 | `out/emu02/runs/op009-final/result.json` |
| OP-009 视觉 | EMU-03 `-Tag op009-c3-final`（235 s，`desktop2` 稳定态 golden） | **PASS**：t=200 `ratio=0.0000`；t=225 `missing`（无 golden，跳过）；686 行、STATUS 11、panic 0 | `out/emu03/runs/op009-c3-final/` |
| 观测通道 | EMU-02 `-Tag op006b-counters`（120 s） | 369 行；`PF Stats` 24 采样（`E:0→573`）、`Queue Stats` 24 采样 | `out/emu02/runs/op006b-counters/` |
| 图形/视觉门禁 | EMU-03 稳定态 golden（`desktop2`，200/230/260 s，crop `22,190,553,425`） | 键盘对照 **match 0.0011**；mismatch → verdict FAIL；F2 格式化 → KhiCAS 桌面 | `audit/06-emu03-graphics-keys.md`、`out/emu03/runs/emu03-k-cmp` |
| 交互/文件管理 | EMU-03 键盘注入（F2/F5） | F5 打开文件管理器：`1 item(s) [./] (1/1)`、`exitos_config.json`，无 panic | `out/emu03/runs/emu03-filemgr2/` |
| 机制注入 A/B | OP-002 超时注入；OP-006 标志残留注入 | 均复现目标机制，还原后签名/产物恢复（`TEMP`=0） | `audit/03-design-OP-002.md` §11、`03-design-OP-006.md` §11.5 |

**镜像指纹**：`ExistOS.sys` SHA256 `6D024FE4…`（OP-009 clean 产物；每次构建的 build stamp 不同，尺寸恒 5,275,852 B）；注入偏移 4,063,232（页 1984），回读魔数 `EF E0 5A EF DE AF CD FE`。

> 注：本 PR 头的**实现树**与 `c0bb0bd` 完全一致（`git diff c0bb0bd..9e6d14c -- OSLoader System llapi_code.h` 为空，差异仅为 `audit/` 文档），因此 §4 的 EMU 证据直接引用该实现头的运行结果（`git_dirty=false`）。

> 说明：EMU-03 早期“鼠标点击 ≡ 键盘”结论已**更正**——本 build 不响应 QMP 点击（400/800 ms hold 均无效），交互验证一律用键盘；详见 `audit/06-emu03-graphics-keys.md` §4.3。

---

## 5. 行为变化（合并前须知）

1. **MSC/USB**：主机读/写失败现在返回失败（STALL/CSW FAILED），不再"静默成功"；非法 `bufsize`/`offset`/越界 LBA 明确拒绝。对正常 U 盘挂载无影响。
2. **NAND**：单次操作最多 2 次尝试（原为无限）；超时最终返回 `0x0E0E0E0E` 失败码，上层 FTL 会据此报错而非挂死。
3. **NAND 错误可见性**：写/擦 psense 失败现在如实上报（原来恒成功）——**这是本次最可能暴露既有坏块的改动**，真实硬件上可能首次出现写失败日志，属预期（此前被吞）。
4. **慢速 SWI**：队满时 guest 收到 `-1`（原为静默丢+陈旧 R0）；契约/队列深度未改。
5. **虚拟内存**：E4/E6/E7 由"静默继续"改为 panic（可回退为仅计数）；`g_vm_in_pagefault` 变 `volatile`；新增 `PF Stats` 行。
6. **panic 文案**：`VM_Unconscious` 组串方式变化（输出格式不变），x 坐标钳位到 ≥0。
7. **UI（OP-008）**：标题/目录名/路径改为有界处理，标签/路径在超长时截断而非越界写；格式串注入面关闭。正常使用外观不变（EMU-03 golden 0.11% 差异，<0.5% 阈值）。
8. **显示（OP-009）**：guest flush 同步化（SWI 返回即完成）；挂起/恢复加 drain barrier（500 ms 超时仅计数、不阻塞恢复）；`DisplayPutStr` 判空；新增 `Disp Stats` 行；两条新 SWI 为纯增量，旧 guest 无影响。
9. **镜像体积**：`rom.bin` +1,360 B、`OSLoader.sb` +1,360 B、`ExistOS.sys` **+920 B**。

---

## 6. 评审关注点（建议按序看）

| # | 位置 | 关注点 |
| :--- | :--- | :--- |
| 1 | `OSLoader/vectors.c` DAB/PAB 两处 | ISR 内 `g_pagefault_drop_cnt++` 与 `g_vm_in_pagefault=false` 的可见性/顺序；`volatile` 是否足够（单核 ARM926，无 SMP）；`SwitchContext` 局部变量正确性 |
| 2 | `OSLoader/VmMgr/vmMgr.c` `pagefault_fail()` | 从 task 上下文调用 `VM_Unconscious`（内部挂起 LLIRQ/LLAPI 并 `LLIRQ_enable(false)`）路径是否与既有 E2/E3/E5 一致；计数是否会重复 |
| 3 | `OSLoader/HAL/mtd_up.c` 超时分支 | `BF_CLR(APBH_CTRL1, CH4_CMDCMPLT_IRQ/CH4_AHB_ERROR_IRQ)` 位定义；关/开 IRQ 顺序与重发操作的时序窗口 |
| 4 | `OSLoader/msc_disk.c` 主机输入路径 | `(lba-104)*512 + bufsize` 上界、`bufsize==0`、`offset!=0`、`strlen` 回绕；`resplen int32_t` 与 TinyUSB 契约 |
| 5 | `OSLoader/drivers/stmp_gpmi.c` ISR | 3 处链尾常量与链构造（`chains_write[10]`、`chains_erase[8]`）一一对应 |
| 6 | `OSLoader/LowLevelAPI/llapi.c` | `volatile` 计数与 `uxQueueMessagesWaiting` 采样点不改变调度；`pRet` 在 ISR 置 `-1` 与 task 侧写回顺序 |
| 7 | `System/graphics/UICore.h` / `UICore.cpp` | 标题生命周期（`pvPortMalloc`/`vPortFree` 成对）；`vsnprintf` 截断后 GBK 双字节是否可能被切断（截断在 `sizeof-1`，绘制侧对尾 NUL 已跳过）；`UI_DIR_NAME_MAX` 与 `FF_LFN_BUF` 同步；GBK 源文件是否保持编码（`git diff` 不应出现整文件行级差异） |
| 8 | 编码/换行 | 16 个文件 `i/lf w/crlf`；`UICore.cpp`、`SystemUI.c` 为 GBK，合并后建议复查 `file` 输出与 `git ls-files --eol` |
| 9 | `OSLoader/drivers/display/display_up.c` | 通知值复用（`ulTaskNotifyTake`/`xTaskNotify` 是否与 LLAPI/其它任务的其它通知源冲突）；`disp_in_flight` 与 `disp_suspended` 的置位顺序；等待超时后队列项所有权仍归 display task；barrier 与 `vTaskSuspend(pUITask)` 的先后 |
| 10 | `System/graphics/SystemUI.c` | GBK 文件中新增 `#include` 与两行 barrier 调用是否保持编码；`ll_disp_begin_suspend()` 失败（500 ms 超时）仍继续挂起是否可接受 |

---

## 7. 未覆盖 / 需真机或后续专项验证

| 项 | 现状 | 建议 |
| :--- | :--- | :--- |
| OP-001 真机 USB MSC | EMU 不模拟 USB 主机控制器，仅验证不崩溃 | 真机枚举 + `INQUIRY` 检查 + LBA40/边界模糊用例 |
| OP-001 RAW 分支 | `RAW_FLASH_ACCESS` 默认关闭，仅编译验证 | 打开后跑一次读路径冒烟 |
| OP-002 真机 NAND 超时 | EMU 注入已复现 | 真机人为超时观察重试上限 |
| OP-003 真机 psense 失败 | EMU ECC 模型恒无错 | 真机坏块注入，确认失败码 `1` 上报且无挂死 |
| OP-004 panic 面板 | EMU-03 已具备截图能力，尚未专门触发 panic | 用 EMU-03 触发 UND/DAB 并截图核对文案 |
| OP-005a 队满注入 | 脚本注入未完成 | 降 `LLAPI_Queue` 深度或压 API 调用频率做 TEMP 注入 |
| OP-006 计数下限 | 计数器已可采样，未见非 0 panic/drop | 长时间压测观察 `P`/`D` |
| OP-008 V4–V8 | 长目录列表、`fonts_hzk` 实际长度、GBK 往返、`getSuffix` 下标、稳定态 136 px 差异 | 构造大量文件/深层路径边界用例；V7 不可达可关闭 |
| EMU-03 V1b/V2/V4/V5 | 点击无效根因、按键映射全表、镜像持久化、并入 EMU-02 | 见 `audit/06-emu03-graphics-keys.md` §10 |
| OP-009 C4/C5/C6 | barrier 压测、`&fin` 悬垂注入、跳过 barrier 注入均未执行（需先确定 KhiCAS 挂起/恢复键序） | 先摸清 KhiCAS 挂起键序，再用 TEMP 注入验证 barrier 与悬垂 |
| OP-009 真机显示 | EMU 下 LCDIF 为模型，时序/带宽未经真实硬件验证 | 真机跑桌面/文件管理器/挂起恢复，观察 `Disp Stats` 与画面 |

---

## 8. 合并与回滚

**合并**（推荐 fast-forward 或 `--no-ff`，**不要 squash**，以保留逐点可 revert 的粒度）：

```bash
git fetch upstream
git checkout upstream/build-125
git merge --no-ff build-125-opt \
  -m "merge build-125-opt: audit-driven MSC/MTD/GPMI/panic/SWI/page-fault/UI fixes"
```

**回滚**：逐点 revert 见 §3；整批回滚 `git revert --no-commit af62335..HEAD` 或直接回到 `af62335`。

**离线物料**（`D:\github\HP39GLL\out\pr\`，2026-11-29 重生成）：
- `patches/`：每个 commit 一个 `.patch`（`git format-patch af62335..HEAD -o patches`；含本 PR 文档 commit，按序可 `git am`）
- `build-125-opt.bundle`（`af62335..build-125-opt`，需本地已有 `af62335`；体积以 `out/pr/` 实际为准）
- `evidence/`：**13 份 JSON** —— `emu02-pr-validate-final`、`emu02-op006b-counters`、`emu02-op008-verify`、`emu02-op008-final`、`emu02-op009-verify`、`emu02-op009-wait1s`、`emu02-op009-final`、`emu03-emu03-verify`、`emu03-emu03-f2c`、`emu03-emu03-k-cmp`、`emu03-emu03-filemgr2`、`emu03-op009-c3`、`emu03-op009-c3-final`
- `PR.md`：本文件副本

---

## 9. 文档索引

| 文档 | 内容 |
| :--- | :--- |
| `audit/00-baseline.md` | 构建/运行/模拟器基线（工具链、产物大小、EmuGII 版本） |
| `audit/02-summary.md` | 阶段 2 总表：44 条 OP 排序、Top10、模块风险汇总 |
| `audit/03-design-OP-001/002/003/004/005a/006/008/009.md` | 8 个单点设计（缺陷证据、补丁草案、A/B、回滚）+ 实施记录 |
| `audit/04-emu01-fullchain.md` | EMU-01：镜像注入全链路（偏移、SHA256、三组对照） |
| `audit/05-emu02-harness.md` | EMU-02：统一验证入口（参数、JSON、已知缺陷） |
| `audit/06-emu03-graphics-keys.md` | EMU-03：QMP 截图 + 键盘注入 + 稳定态 pixel golden（V1–V5 状态） |
| `audit/07-pr-build-125-opt.md` | 本文件：PR 正文 |
| `audit/TASKS.md` | 动态看板：阶段门、决策点、commit/实测记录 |
| `audit/coverage.md`、`audit/modules/*.md` | 阶段 0–2 覆盖与六个模块的完整审计结论 |
