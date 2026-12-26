# OP-034：临界区快路径化与 tick 丢失补偿（实现记录）

| 项 | 内容 |
| :--- | :--- |
| 优化点 | OP-034 临界区快路径化 + per-task nesting + tick 丢失补偿（02-summary 批3，性能/正确性） |
| 分支 | opt/op-034-crit-sched |
| 基线 commit | 76bb3be（build-125-opt 之后的 docs 批3 合并点） |
| 实现 commit | 77c99a0（op034: fast-path the ll_enable_irq SWI and compensate dropped ticks） |
| 改动范围 | 仅 OSLoader（loader/内核侧）：5 文件 +114/−8；System 未改动 |
| 门禁 | EMU-02 PASS（tag op034-emu02）/ EMU-03 PASS（tag op034-emu03），均在 77c99a0 干净树（git_dirty=false）上运行 |
| 状态 | 快路径 + tick 补偿：已实现并验证；per-task nesting：经源码核对当前 port 已具备，未新增代码（见 §3.3） |

## 1. 结论摘要

- **已实现（快、可独立验证的子集）**：guest 的 `ll_enable_irq()`（进出临界区）SWI 在 loader 的 SWI 异常入口直接改一个 loader 侧标志，不再入 LLAPI 队列、不再 suspend/resume guest 任务、不再强制一次调度器 pass。
- **已实现（正确性修复）**：tick 因 guest 关中断或 LLIRQ 队列满而被丢弃时改为「记账（owe）」并在队列空闲、guest 可接收时重放，丢失计数 Lost 可观测；重置路径清账。
- **实测收益**：慢速 SWI 中 `ll_enable_irq` 占比约 25%；这些 SWI 的慢路径分发在 OP-034 构建中降为 0（Disp = SWISlow − EIRQ 恒成立）。tick 丢失由基线每 180 s 墙钟 40 个（占 guest tick 数约 5.2%）降为 0 丢失、43/43 重放。
- **成本**：rom.bin +368 B（98404 → 98772 B）；sys 二进制逐字节不变（sha256 相同）；ELF dec +4096 B，其中 +368 B 为代码、其余为 .bss 内 4 KiB 页对齐填充（非新增缓冲，证据见 §5.2）。SRAM 余量 36072 B。
- **门禁**：EMU-02（90 s）serial_lines=99、markers 全绿；EMU-03（285 s，desktop2 金标）serial_lines=118、3 帧均匹配 ratio=0.0000、max_ratio=0.005（阈值内）。
- **未做/否决**：guest 侧 per-task nesting 改造与「每个临界区嵌套层级只发一次 SWI」的进一步优化（需改 System guest port 并复编译 guest 二进制，回归面大）；见 §3.3。

## 2. 问题定义与源码证据

行号基线为 76bb3be（实现后行号左移/右移见 §4）。

### 2.1 guest 临界区 = 每条 SWI 一次慢路径

- `System/kernel/scheduler/freertos/port/portmacro.h:240-241`：
  `#define portENTER_CRITICAL() vPortEnterCritical();` / `#define portEXIT_CRITICAL() vPortExitCritical();`
- `System/kernel/scheduler/freertos/port/portISR.c:116-138`：`vPortEnterCritical()` 无条件执行 `ll_enable_irq(false)` 再 `ulCriticalNesting++`；`vPortExitCritical()` 仅在嵌套归零时执行 `ll_enable_irq(true)`。
  即：**每次进入临界区（含嵌套层）都是 1 条 SWI；仅最外层退出是 1 条 SWI**。
- `System/kernel/scheduler/freertos/port/portmacro.h:217,226`：`portDISABLE_INTERRUPTS()`/`portENABLE_INTERRUPTS()` 同样落到 `ll_enable_irq()`。
- `System/utils/sys_llapi.c:12-18,41`：`DECDEF_LLSWI` 把 `ll_enable_irq` 生成为裸 `swi` 指令；`llapi_code.h:8,25`：`LL_SWI_BASE=0xEE00`、`LL_SWI_ENABLE_IRQ=(LL_SWI_BASE+7)`。

### 2.2 loader 慢路径代价（基线）

- `OSLoader/vectors.c:85-218` `arm_do_swi()`：`case 0xAC/0/0xEE`（vectors.c:197-213）构造 `currentCall` 后 `xQueueSendFromISR(LLAPI_Queue,…)`；**随后无 break，贯穿到 `default: vTaskSwitchContext();`**（vectors.c:214-216），即每条慢速 SWI 的返回都强制一次调度器 pass。
- `OSLoader/LowLevelAPI/llapi.c:330-341` `LLAPI_Task_thumb_entry()`：每条慢速 SWI 先 `vTaskSuspend(currentCall.task)`（挂起 guest），处理完再唤醒。
- 结论：一次「进入临界区」= SWI trap + 入队 + guest 挂起 + LLAPI 服务任务调度 + guest 恢复 + 强制 yield。对单字标志写入而言代价极高，且集中在调度器热路径。

### 2.3 tick 丢失（基线）

- `OSLoader/LowLevelAPI/llapi.c:150-175` `tickTimer()`：10 ms 周期软件定时器；`vm_enable_irq == false` 时走 `g_tick_skip_cnt++`（直接丢）；`xQueueSend(LLIRQ_Queue,…,0)` 失败（队列满）时 `g_llirq_overflow_cnt++`（直接丢）。
- `llapi.c:314-326` `LLAPI_init()`：`LLIRQ_Queue` 深度 32；`llapi.c:232-291` `LLIRQ_task()` 逐条处理。32 深度在 guest 长时间关中断/页错误等待时必然打满。
- 实测（§6）：基线 180 s 墙钟内 IRQFul=40，即 40 个 tick 被丢弃，guest 时间比真实时间慢 400 ms（TickGen 772 → 5.2% tick 丢失）。

### 2.4 02-summary 中的风险标注

- `audit/02-summary.md:158`：OP-034「临界区快路径化＋per-task nesting＋tick 丢失补偿」，模块证据 `portmacro.h:240-241`、`portISR.c:46,116-138`、`llapi.c:325-328,145-149`。
- `audit/02-summary.md:338`：「OP-034（临界区快路径化）与 OP-009 收益最大但改动面/回归成本高」。
- 因此本轮先落地**语义等价、可独立 A/B 验证**的子集（快路径 + tick 补偿），高风险部分（guest 二进制/per-task nesting 改造）不实施。

## 3. 设计

### 3.1 临界区快路径（语义等价论证）

实现（77c99a0）：`OSLoader/vectors.c:200-210`，在慢速组 `case 0xAC/0/0xEE` 构造 `currentCall` 之前拦截：

```c
if (SWINum == LL_SWI_ENABLE_IRQ) {
    LLAPI_SetVMIRQEnable(pRegFram[0 + 2]);
    break;
}
```

`LLAPI_SetVMIRQEnable()`（llapi.c:357-368）只做 `vm_enable_irq = (enable != 0)`；原慢路径 `case LL_SWI_ENABLE_IRQ`（现 llapi.c:393-396）作为兜底保留。

等价性论证：
1. **唯一副作用**：慢路径对该 SWI 的全部效果就是写 `vm_enable_irq`（外加一条 `LLAPI_INFO` 日志）。参数经 `pRegFram[0+2]` 传入，与慢路径 `currentCall.para0` 同源。
2. **原子性**：代码运行在 SWI 异常上下文，host 中断被屏蔽；`vm_enable_irq` 是单字、单写者语义，与 `tickTimer()`（定时器任务）/`LLIRQ_task()` 的相对次序由该屏蔽保证，与慢路径「guest 被挂起直到标志写入完成」等价。
3. **可见性/顺序**：guest 只有在异常返回后才继续执行，而返回前 store 已提交（与慢路径相同：guest 恢复前标志必已生效）。
4. **调度语义**：慢路径的 yield 来自 vectors.c:214-216 的 `vTaskSwitchContext()`；该调用本是「每个慢速 SWI 都强制让出」的副作用，不是 `ll_enable_irq` 的语义要求。去掉它对 guest 可见状态无影响（guest 不能观察「自己被让出」），且实时性更好。
5. **可回退**：`OP034_ENABLE` 置 0 即恢复原慢路径，无 ABI/数据结构变化；guest System 二进制无需改动（sys sha256 与基线相同）。

### 3.2 tick 丢失补偿

实现：`llapi.c:150-170`（owed 计数与上限）、`llapi.c:185-206`（tickTimer 记账）、`llapi.c:265-299,342-347`（LLIRQ_task 重放）、`llapi.c:370-384`（reset 清账）、`llapi.h:64-65`（声明）、`start.c:90-95,1021-1023`（Tick Stats 观测）。

算法：
1. `tickTimer()` 中 tick 被丢弃的两种情况（guest 关中断 / 队列满）都调用 `llapi_tick_owe()`：`g_tick_pending_cnt++`（上限 `OP034_TICK_PENDING_MAX=64`），超限计入 `g_tick_lost_cnt`。
2. `LLIRQ_task()` 每轮：若 `g_tick_pending_cnt != 0`，**先非阻塞尝试取真实 IRQ**；取不到才以 `LL_IRQ_TIMER` 合成一次重放，并置 `from_pending`。否则维持原 `portMAX_DELAY` 阻塞取真实 IRQ。→ 真实 IRQ 优先，欠账不会饿死外设中断。
3. 原有 `do{vTaskDelay(2);}while(pagefault_pending || !vm_enable_irq || vm_in_exception)` 保持不变：补偿 tick 同样只在 guest 可接收时投递。
4. 投递成功后 `g_tick_pending_cnt--; g_tick_replay_cnt++`（llapi.c:342-347）。
5. `LLIRQ_ClearIRQs()`（guest 上下文重置）把 `pending` 计入 `g_llirq_reset_drop`（OP039 下）并清零：重置后的 guest 不得继承上一上下文的欠账。
6. 上限 64 = 640 ms guest 时间：过载 guest 不会陷入无限补 tick 活锁；超限部分计入 `g_tick_lost_cnt`，可观测而非静默。

### 3.3 per-task nesting：现状核对与不实施的理由

- 原提案假设「临界区嵌套计数不是 per-task」。本仓库核对结果：**已经是 per-task**。
  - `portISR.c:46` `volatile uint32_t ulCriticalNesting = 9999UL;` 是全局镜像，但每个任务的切换帧首字保存了它：`portmacro.h:109-143` `portRESTORE_CONTEXT()` 从任务栈取出并写回 `ulCriticalNesting`；`portISR.c:66-69`、`System/core/SysIRQ.c:78,126` 在启动/异常返回时从任务栈重载。
  - 即「per-task nesting」已由 port 的任务栈帧机制实现，无需新增代码。
- 进一步的「同一任务嵌套多层临界区时只在外层发 SWI」需要在 guest `vPortEnterCritical/vPortExitCritical` 里判断嵌套层级后再决定是否发 SWI（guest 侧改动、需复编译 System、影响所有 guest 应用与调度时序）。本 worktree 的验收范围是 loader 侧，且该改动无法用现有 EMU 门禁证明语义等价，故**不实施**，仅在本文记录设计结论。

## 4. 修改清单（commit 77c99a0）

| 文件 | 行数 | 内容 |
| :--- | :--- | :--- |
| `OSLoader/Config/FreeRTOSConfig.h` | +4 | `OP034_ENABLE` 开关（:45-46），默认 1 |
| `OSLoader/LowLevelAPI/llapi.h` | +3 | `void LLAPI_SetVMIRQEnable(uint32_t enable);`（:64-65） |
| `OSLoader/LowLevelAPI/llapi.c` | +94/−8 | owed 计数/上限（:150-170）、tickTimer 记账（:185-206）、LLIRQ_task 重放（:265-299,:342-347）、快路径写入函数（:357-368）、reset 清账（:370-384）；新增全局 12 B |
| `OSLoader/vectors.c` | +11 | SWI 入口 `LL_SWI_ENABLE_IRQ` 快路径（:200-210） |
| `OSLoader/start.c` | +10 | 计数 extern 与 `Tick Stats: Pend/Rep/Lost` 观测打印（:90-95,:1021-1023） |

合计 5 文件 +114/−8；无调试残留（测量期 instrumentation 已全部删除，`OP034_MEASURE|g_m_` 在 OSLoader 下 0 命中，构建产物哈希与删除前测量构建不同、与最终复现构建一致）。

## 5. 构建与产物对照

### 5.1 构建命令与结果

```sh
export PATH="/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:$PATH"
export SOURCE_DATE_EPOCH=1700000000
rm -rf build
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXE_LINKER_FLAGS="-Wl,-L,D:/github/HP39GLL/wt/op034/build/System"
cmake --build build
```

结果：**0 error / 9 warnings**（9 条均为基线已有的 `-Wregister`，无新增）；三次干净重建（final3/final4/final5）rom.bin sha256 完全一致，可复现。

### 5.2 产物对照（实测）

| 产物/项 | 基线 76bb3be | OP-034 77c99a0 | Δ |
| :--- | ---: | ---: | ---: |
| `build/OSLoader/rom.bin` | 98404 B | 98772 B | +368 B |
| rom.bin sha256 | `67f59814bb39513f65d4a5dddc41b07e343497bd92086f82c3527c4b26a49341` | `d09e09fce0162a90ee4c74277ef864bca7b38c330b527651a9c9e8f111ff4650` | — |
| `build/System/ExistOS.sys` | 4658608 B | 4658608 B | 0 |
| sys sha256 | `0fd74c5e95349152747093efb6da39211b34263066d4df137d710d01972657e8` | 同左（逐字节不变） | 0 |
| rom.elf text / data / bss / dec | 96288 / 2116 / 385716 / 484120 | 96656 / 2116 / 389444 / 488216 | +368 / 0 / +3728 / +4096 |
| sys.elf text / data / bss / dec | 4654067 / 4532 / 28896 / 4687495 | 同左 | 0 |
| SRAM(524288 B) 占用 / 余量 | 484120（92.3%）/ 40168 B | 488216（93.1%）/ 36072 B | +4096 |

**+3728 B .bss 的归因（非新增缓冲）**：新增全局仅 12 B（`g_tick_pending_cnt/g_tick_replay_cnt/g_tick_lost_cnt` 各 uint32）。.bss 内页对齐区（VM 页表/缓存页数组）因代码段增长 368 B 被推高一个 4 KiB 页，内部对齐填充增加 4096−368=3728 B。符号级证据（地址 +4096、size 不变）：

| 符号 | 基线地址 | OP-034 地址 | size |
| :--- | ---: | ---: | ---: |
| `L2PTE_BLOCK` | 151552 | 155648 | 53372（同） |
| `CachePageInfoVRAM` | 210060 | 214156 | 1280（同） |
| `CachePageTotal` | 311296 | 315392 | 172032（同） |
| `ZRAM` | 216540 | 220636 | 94208（同） |

`vBatteryMon` text 1244 → 1292 B（+48，含 Tick Stats 打印）。

## 6. A/B 实测（测量构建，实测）

方法：在基线与基线+OP-034 上分别加入**同一份**临时 instrumentation（SWI 总数/快慢分类、`ll_enable_irq` on/off 次数、LLAPI 分发次数、tick owed/replay/lost），各跑 EMU-02 门禁采集串口统计；测量后 instrumentation **全部删除**再出正式提交（见 §4 末）。下表数字均为串口实测计数，非估算；「换算/性能」结论标注为估算。

构建/运行：A = 基线 + instrumentation（tag `op034-meas-a3`，180 s）；B = 基线 + instrumentation + OP-034（tag `op034-meas-b3`、`op034-meas-b3b`，180 s / 120 s）。

### 6.1 临界区快路径（按 guest 进度对齐，实测）

| 指标（guest TickGen） | A：TickGen 772 | B：TickGen 781 | 结论 |
| :--- | ---: | ---: | :--- |
| SWI 总数 SWITot | 23,181,271 | 22,992,229 | 大量快 SWI（GET_TIME 等），与 OP-034 无关 |
| 慢速 SWI SWISlow | 3398 | 3616 | 随 guest 进度增长 |
| 其中 `ll_enable_irq`（EIRQ） | 810（23.8%） | 858（23.7%） | 临界区 SWI 占比稳定约 1/4 |
| LLAPI 慢路径分发 Disp | 3398（=SWISlow） | 2758（=SWISlow−EIRQ：3616−858） | **`ll_enable_irq` 慢路径分发降为 0** |
| tick 生成 TickGen / 丢失 IRQFul | 772 / 40 | 781 / 40（全部补偿，见 6.2） | — |

另一组按进度对齐（A TickGen 420 vs B TickGen 432）：A SWISlow 1811 / EIRQ 456 / Disp 1811；B SWISlow 2045 / EIRQ 508 / Disp 1537（2045−508），关系一致。

**估算**：每条被消除的慢路径 SWI 省去 1 次 ISR 入队、guest 任务 suspend/resume 两次上下文切换、1 次 LLAPI 服务任务分发与 SWI 返回的强制 `vTaskSwitchContext()`。临界区密集时约 1/4 的慢速 SWI 不再走该链路（实测比例 + 结构分析，绝对 cycles 未测）。

### 6.2 tick 丢失补偿（实测）

| 指标 | A（基线，180 s 墙钟） | B（OP-034） |
| :--- | ---: | ---: |
| TickGen | 772 | 781 / 432（b3b） |
| `xQueueSend` 失败（IRQFul，即丢弃数） | 40 | 43（b3b） |
| 补偿记账 peak（Pend） | 无此机制 | 34（b3b :109） |
| 重放 Rep / 丢失 Lost | 无 / 40 永久丢失 | 43 / 0（b3b :111：`Pend:0 Rep:43 Lost:0`） |
| 关中断跳过 TickSkip | 0 | 0 |

- 基线 180 s 内 40 个 tick 被丢 → guest 时间少 400 ms（TickGen 772 的 5.2%），且不可观测、不可恢复。
- OP-034 构建中同一批 tick 全部计入 owed 并在 guest 可接收后重放：**Lost=0**；上限 64 从未触顶（peak 34）。
- 正式构建（77c99a0）EMU-03 串口亦实测到 `Tick Stats: Pend:0 Rep:24 Lost:0`（285 s 运行，见 §7），证明补偿在最终产物中生效。

### 6.3 测量期说明

测量构建带打印，曾出现一次 EMU-02 断言 FAIL：instrumentation 的多行打印与门禁 marker 行在串口交错，导致 marker 匹配假阴性；正式构建（无 instrumentation）复跑 PASS（§7），测量期串口日志保留在 `out/emu02/runs/op034-meas-*` 可复核。

## 7. 门禁结果（77c99a0，git_dirty=false）

### 7.1 EMU-02 引导/稳定性（tag `op034-emu02`）

- 命令：`python verification/emugii_gate.py --tag op034-emu02 --skip-build --seconds 90`
- verdict **PASS**；serial_lines=99；killed_alive=true（90 s 硬超时正常终止）。
- markers：Booting...=2、System Booting...=1、SYSTEM STATUS=1、Virtual Memory Enable.=1；System Panic / MTD Waiting Timeout / psense compare ERROR / No System Installed / Boot Interrupted 均为 0。
- inject：sys_bytes=4658608、sys_sha256=`0fd74c5e…26e8`（与基线一致）、image_sha256=`6fffef31307ce5a00dd8ef6bbd7044e0f35aacf8b1e60ea6346f0e51a32375ad`；QEMU 10.1.5；fixture sha256=`f0d0917d2ef82c68b63d0be5f3beb75564426d71fdd693ef1b8e959d6bf3bada`。

### 7.2 EMU-03 视觉/调度时序（tag `op034-emu03`）

- 命令：`python verification/emu03_visual.py --tag op034-emu03 --seconds 285 --schedule "f2@142,200,230,260" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600 --qmp-port 43453`
- verdict **PASS**；serial_lines=118；shots=3（576×1152），distinct_frames=3，actions=1。
- golden：desktop2 ok=True，max_ratio=0.005（阈值内）；t=200/230/260 match ratio=0.0000（changed=0/116289）。
- markers 与 EMU-02 相同（Booting...=2、System Booting...=1、SYSTEM STATUS=1、Virtual Memory Enable.=1，风险 marker 全 0）。

## 8. 风险与回滚

### 8.1 残余风险

| 风险 | 等级 | 说明/缓解 |
| :--- | :--- | :--- |
| 快路径原子性/可见性 | 低 | 运行于 SWI 异常、host IRQ 屏蔽；单字 store，guest 返回前生效；原慢路径保留兜底；sys 二进制未变 |
| tick 补偿造成 catch-up 突发 | 低-中 | 上限 64（640 ms guest 时间），超限计入 Lost 可观测；只在 LLIRQ 队列空闲时补投，真实 IRQ 优先；长时间关中断场景最多补 64 个 tick |
| `vm_enable_irq` 非 volatile | 低（既有） | `llapi.c:35` 原实现即非 volatile；本改动未增加访问者（异常上下文单字写 + 任务上下文单字读） |
| LLIRQ 深度统计偏差 | 低 | 补偿投递（`from_pending`）时跳过 `g_llirq_max_depth` 采样，仅影响观测 |
| 重置后欠账 | 已处理 | `LLIRQ_ClearIRQs()` 清 Pend 并计入 reset_drop |
| SRAM 余量 | 低 | 余量 36072 B（6.9%），其中 +4096 为对齐填充 |
| per-task nesting 未做 | 无（不改） | 现状已 per-task；进一步 guest 侧优化未实施，不影响本次语义 |

### 8.2 回滚

- 代码回滚：`git revert 77c99a0`（或 `git checkout 76bb3be -- OSLoader/Config/FreeRTOSConfig.h OSLoader/LowLevelAPI/llapi.c OSLoader/LowLevelAPI/llapi.h OSLoader/start.c OSLoader/vectors.c`）后重新按 §5.1 构建。
- 一键软关闭：`OSLoader/Config/FreeRTOSConfig.h:46` 的 `OP034_ENABLE` 置 0 重建——快路径、tick 补偿、Tick Stats 打印全部退出，回到基线行为（保留代码）。
- 无数据/格式兼容问题：sys 二进制与 SWI 编号均未变，loader 可单独回退。

## 9. 建议真机验证条目（供 Lead 统一编号，建议 D-44 起）

1. **D-44 临界区压测**：guest 侧循环 ≥10^4 次 `taskENTER_CRITICAL/taskEXIT_CRITICAL` 并叠加定时器/键盘中断；串口 Tick Stats 应 `Rep` 递增、`Lost:0`、无 panic。
2. **D-45 时间漂移**：对比基线与本固件运行 10 min 的 TickGen 与实际时间偏差；本固件偏差应 ≤1 tick（10 ms）量级，Pend 峰值 < 64。
3. **D-46 并发正确性**：设置菜单 + 按键连发 + 电量 ADC 同时运行，检查无丢键、无显示撕裂、无卡顿。
4. **D-47 睡眠/唤醒**：`LL_SWI_PWR_*` 唤醒后 Tick Stats Pend 应为 0（重置清账），系统时间连续。
5. **D-48 长稳 30 min**：`Lost:0`、SWI MaxDepth 不增长、IRQMax 不超过 32 上限的预期范围（补偿不放大 IRQ 队列）。

## 10. 复现与验收清单

- [x] 0 error / 9 warnings（=基线），三次干净重建 rom.bin 哈希一致。
- [x] EMU-02 PASS（op034-emu02，77c99a0，git_dirty=false）。
- [x] EMU-03 PASS（op034-emu03，77c99a0，git_dirty=false，desktop2 金标 ratio 0.0000）。
- [x] A/B 计数实测：慢路径 `ll_enable_irq` 分发 → 0；tick 丢失 40/180 s → 0，Rep 43/Lost 0。
- [x] sys 二进制逐字节不变；无调试残留；无 Libs/、共享看板改动。
- [ ] 真机验证（§9，需硬件，本轮离线未做）。

## 11. 参考

- 门禁脚本：`verification/emugii_gate.py`、`verification/emu03_visual.py`。
- 运行产物：`out/emu02/runs/op034-emu02/result.json`、`out/emu03/runs/op034-emu03/result.json`（worktree 外共享 out 目录）。
- 测量运行：`out/emu02/runs/op034-meas-a3|op034-meas-b3|op034-meas-b3b/result.json`。
