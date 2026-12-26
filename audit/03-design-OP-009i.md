# OP-009i（R5a）：观测与语义清理批次（VM / FTL / KhiCAS）

> 批次：**R5a**（R5「观测/语义清理」的第一批）。来源：`08-pr-review.md` §6 R5 行与 P2-4/P2-5/P2-7/P2-10/P3-1/P3-8。
> 实施日期：2026-12-11；基线：`build-125-opt` @ `8911144`（R4 文档 commit）。
> 边界：本批只做**静态可判定、可离线验证**的小修；P2-6（NAND 驱动内无界自旋）与 UI 语义类 P2-8/P2-11/P2-12/P2-13 留待 **R5b**，在 `03-design-OP-009j.md` 记录。

---

## 1. 问题定义（`file:line` 均为修改前基线）

### P2-4 FSR 8/9/10 没有文案
- OP-010 在 `OSLoader/VmMgr/vmMgr.h:31-33` 新增 `FSR_ZRAM_OVERFLOW_FAIL/LZO_FAIL/SWAP_IO_ERR`，pagefault 失败路径会设置这三个值（`vmMgr.c` MAP_PART_FTL 分支）。
- 但 `taskAccessFaultAddr()` 的 `switch (info->FSR)`（改前 `OSLoader/VmMgr/vmMgr.c:191-217`）只覆盖 0–7 + default，8/9/10 落到 `"[???]"`，panic 面板丢失根因。

### P2-5 `g_vm_in_pagefault` 用 bool 表达「队列里还有 fault」
- 改前 `OSLoader/LowLevelAPI/llapi.c:38` 定义 `volatile bool g_vm_in_pagefault`；DAB/PAB ISR 置 true（`OSLoader/vectors.c:301`、`:339`），处理结束时清 false（`vmMgr.c:223` `pagefault_end()`、`:230` `pagefault_fail()`，队满丢弃时也清 false）。
- `PageFaultQueue` 深度 > 1（`vmMgr.c` 队列创建）时，第一个 fault 处理完就把 bool 清 false，而队列里仍有 fault 待处理；`LLAPI_Task` 的 SWI 闸门（`llapi.c:260`）随即放行，SWI 可能跑在 VM 上下文里（H1 类风险）。bool 无法表达计数，必须改计数器。

### P2-7 SYS_DATA LBA 未限界 / FTL 加法回绕
- `OSLoader/msc_disk.c` SYS_DATA 读/写直接把 `FLASH_FTL_DATA_SECTOR + lba` 传给 FTL（改前 `:351`、`:458`），未校验 `lba` 是否落在 FTL 数据区容量内（`msc_disk.c:222` 已用 `FTL_GetSectorCount() - FLASH_FTL_DATA_SECTOR` 报告容量，但读写路径没用）。
- `OSLoader/HAL/FTL_up.c:330`、`:355` 用 `if (sector + num > max_ftl_pages)` 判上界；`sector + num` 为 `uint32_t`，恶意/异常 LBA 可回绕绕过检查，进入 `dhara_map` 越界访问。

### P2-10 KhiCAS 二次进入：定时任务不重建 + 指示器残留
- `System/applications/user/khicas/khicas_stub.cpp` 的 `kcas_timer` 在 `!khicasRunning` 时自杀（改前 `:1072-1077`），但 `ktimer_start` 保持 true；`SetTimer()`（`:1084-1087`）只在 `!ktimer_start` 时建任务 ⇒ 第二次进入 KhiCAS 后定时器永不工作。
- `intBit`（`khicas_stub.cpp:51`）保存上一次会话的指示器位；`vGL_keyStateReset()`（`kcasporing_gl.c:66-70`）只复位 `keyStatus/rshift`，不重置 `intBit` 也不刷新显示 ⇒ 二次进入时残留上一次的 SHIFT/ALPHA 指示。

### P3-1 / P3-8 队列高水位采样少 1
- `llapi.c` 的 SWI 队列高水位（`g_llapi_queue_max`，改前 `:326-329`）与 LLIRQ 队列高水位（`g_llirq_max_depth`，改前 `:231-235`）都在 `xQueueReceive` **之后**采样，少算刚取出的 1 条 ⇒ 打印值比真实峰值小 1。

---

## 2. 修改（当前工作树，固件 commit 待提交）

| 文件 | 改动 | 位置（修改后） |
|---|---|---|
| `OSLoader/VmMgr/vmMgr.c` | P2-4：`switch` 增加 8/9/10 三条 `VM_Unconscious` 文案（`[ZRAM OVERFLOW FAIL]`/`[LZO COMPRESS FAIL]`/`[SWAP IO ERROR]`） | `:214-225` |
| `OSLoader/VmMgr/vmMgr.c` | P2-5：`pagefault_end()` 改为 `g_pagefault_pending` 递减（带 >0 保护）；`pagefault_fail()` 复用 `pagefault_end()` | `:231-243` |
| `OSLoader/vectors.c` | P2-5：DAB/PAB ISR 入队前 `g_pagefault_pending++`，队满丢弃时 `--`（净零） | `:301-309`、`:340-348` |
| `OSLoader/LowLevelAPI/llapi.c` | P2-5：定义 `volatile uint32_t g_pagefault_pending`；SWI 闸门改判 `!= 0`。P3-8/P3-1：高水位采样 `+1` | `:38`、`:260`、`:231-235`、`:326-332` |
| `OSLoader/msc_disk.c` | P2-7：SYS_DATA 读/写在 `!RAW_FLASH_ACCESS` 下先校验 `FTL_GetSectorCount() > FLASH_FTL_DATA_SECTOR` 且 `lba < count - FLASH_FTL_DATA_SECTOR`，否则 `return -1` | `:351-358`、`:465-472` |
| `OSLoader/HAL/FTL_up.c` | P2-7：`if ((sector > max_ftl_pages) \|\| (num > max_ftl_pages - sector))` 替代加法判界（读/写各一处） | `:330-338`、`:356-363` |
| `System/applications/user/khicas/kcasporing_gl.c` | P2-10：`vGL_keyStateReset()` 复位 `intBit` 并 `ll_disp_set_indicator(0,-1)`；P2-8（提前实施）：`vGL_mark_row/vGL_mark_all` 加 `taskENTER/EXIT_CRITICAL`，`vGL_FlushVScreen` 临界区内快照+清零 `vs_dirty` 后再按快照渲染 | `:66-73`、`:80-89`、`:93-100`、`:115-131` |
| `System/applications/user/khicas/khicas_stub.cpp` | P2-10：`kcas_timer` 退出前 `ktimer_start = false` | `:1076-1078` |

> 说明：P2-8（KhiCAS 1bpp 脏位图跨任务同步）原计划进 R5b，因改动局部且与 P2-10 同文件，本批一并实施，EMU 的 KhiCAS 进入/退出用例覆盖其执行路径（见 §3.3）。

---

## 3. A/B 证据（EMU，二进制 `sys` 5,278,164 B / sha256 `17108F3A…`）

### 3.1 EMU-02 冒烟（`out/emu02/runs/op009i-r5a-final1`）
- 命令：`emu02.ps1 -Tag op009i-r5a-final1 -SkipBuild -Seconds 90`（R5a 二进制注入）。
- `verdict=PASS`，serial 103 行；Booting 2 / System Booting 1 / SYSTEM STATUS 1 / VM Enable 1；panic·timeout·psense·noSystem·interrupted 全 0；`git_dirty=true`（改动确认在树内）。

### 3.2 EMU-03 桌面 golden（`out/emu03/runs/op009i-r5a-golden1`）
- 命令：`emu03.py --tag op009i-r5a-golden1 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600`。
- `verdict=PASS`，serial 164 行；t=200/230 **ratio 0.0000（0/116,289）**；panic 0。桌面路径零回归。

### 3.3 KhiCAS 进入/退出回归（`out/emu03/runs/op009i-r5a-c4b1`）
- 命令：`emu03.py --tag op009i-r5a-c4b1 --seconds 480 --schedule "130,f2@142,enter@150,170,enter@200,215,shift@260,esc@261,home@270,273,276,300,330,360" --diff-crop 22,190,553,409 --key-hold-ms 600`。
- 结果：293 行串口、8 截图、`distinct_frames=6`、panic 0；`KhiCAS STACK ADDR` 出现（进入成功）、`Quit: enter home=0 on=1 shift=1 evt=2` → `Quit: done home=0 evt=2`（退出正常）。
- 恢复帧 t=300/330/360 与 `golden/desktop2/shot-230.png` 在 crop 内 **ratio 0.001462（170/116,289，阈值 24）**，与 OP-009d/R4 基线完全一致 ⇒ P2-8 临界区与 P2-10 复位无渲染回归。
- `Disp Stats` 全程 `WaitTO:0 Abandon:0`，`Key Stats Evt:12 Capt:12 Ovf:0`。
- P3-8 证据：`IRQMax` 由 R4 同用例的 **32** 变为 **33**，与「采样含刚取出条目」的 +1 语义一致（非回归）。

### 3.4 尺寸对照（R4 `617d17a` → R5a）
| 产物 | R4 | R5a | Δ |
|---|---|---|---|
| `ExistOS.sys` | 5,278,068 | **5,278,164** | **+96** |
| `sys.elf` text/data/bss/dec | 5,268,599 / 4,964 / 29,024 / 5,302,587 | 5,268,695 / 4,964 / 29,024 / 5,302,683 | +96 / 0 / 0 / +96 |
| `rom.bin` | 96,424 | **96,640** | +216 |
| `OSLoader.sb` | 96,656 | **96,864** | +208 |
| `rom.elf` text/data/bss/dec | 94,275 / 2,112 / 387,696 / 484,083 | 94,488 / 2,112 / 387,480 / 484,080 | +213 / 0 / −216 / −3 |

> RAM 总量（`rom.elf dec`）仍 ≤ 基线 `484,083`；`kb` 变量为静态 RAM 分配，R5a 未增加 RAM。

---

## 4. 门禁

- clean build：`out/phase0/r5a-build.log`，**0 error / 9 warning（=基线）**；增量构建 `BUILD_EXIT=0`。
- EMU-02：`op009i-r5a-final1` **PASS**（§3.1）。
- EMU-03 golden：`op009i-r5a-golden1` **PASS**（§3.2）。
- KhiCAS C4-b：`op009i-r5a-c4b1` **PASS**（§3.3）。
- TEMP 注入：本批不新增 TEMP（P2-4/P2-7/P2-10 的失败路径需硬件或真机，已登记 device-pending）；TEMP 计数 0。

---

## 5. 风险与副作用

- P2-5 计数器：ISR 先 ++ 后入队、失败 --，队列满时净零；`pagefault_end()` 用 >0 保护防下溢。若未来出现「入队成功后 vmMgr 任务先于 ISR 返回就处理」的路径，计数会暂时少 1 但不为负，最坏退化为旧行为。
- P2-7：仅 `!RAW_FLASH_ACCESS` 生效；`FTL_GetSectorCount()` 为 `int`，容量未初始化（返回 0）时直接拒绝 SYS_DATA 读写，属于安全失败。
- P2-8：`vGL_mark_row` 每次加/清位都关中断（临界区极短，仅位操作）；flush 路径多一次 16 B 快照拷贝。绘制期间被置脏的行会留到下一轮 flush，不再丢失。
- P2-10：`ktimer_start=false` 与任务自杀之间存在窗口（若立刻重入 KhiCAS，可能重复建任务）；实践上入口初始化耗时远大于该窗口，且旧任务在 `vTaskDelete` 前已清空定时器。登记真机二次进入验证（D-18）。

---

## 6. 真机待验

- **V-a（P2-4）**：真机触发 ZRAM 溢出/LZO/swap IO 故障（需注入），确认 panic 面板出现新文案而不是 `[???]`。
- **V-b（P2-7）**：真机 USB MSC 发送越界 LBA 读/写，确认返回失败且不进入 FTL（D-13）。
- **V-c（P2-10）**：真机连续两次进入/退出 KhiCAS，确认第二次会话定时器工作、指示器不残留。
- **V-d（P2-8）**：真机 KhiCAS 绘图与 flush 并发压力（D-23）。
- **V-e（P2-5）**：真机长时间 fault storm 下 SWI 不落入 pagefault 窗口（D-22）。

## 7. 回滚

- 固件：`git revert <R5a 固件 commit>`（单 commit，7 文件）；文档：`git revert <R5a 文档 commit>`。
- 逐项回滚可按文件局部 revert；P2-8 与 P2-10 同在 KhiCAS 两文件，需一并处理。

## 8. 实施记录

| 项 | 值 |
|---|---|
| 分支 | `opt/op-009i-r5a-observability` |
| 基线 | `8911144`（R4 docs，build-125-opt） |
| 固件 commit | `753d268`（7 文件 **+80/−30**） |
| 文档 commit | 本文件 + TASKS/08-pr-review/09-device-pending |
| 构建 | clean build 0 error / 9 warning；`out/phase0/r5a-build.log` |
| 门禁 | `op009i-r5a-final1` / `op009i-r5a-golden1` / `op009i-r5a-c4b1`（均 PASS） |
| 合并 | `git merge --ff-only` 进 `build-125-opt` |
