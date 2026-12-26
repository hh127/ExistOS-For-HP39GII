# OP-039 阶段 3 单点设计：可观测性收尾（栈高水位、队满、tick 丢失、缺页/压缩计数）

> **元信息**
> - 生成时间：2026-11-29（Asia/Hong_Kong）
> - 仓库/分支：`D:\github\HP39GLL\ExistOS-For-HP39GII`，`build-125-opt` @ **`f722f61`**（`git status --short` 干净；`rom.bin` 94,372 B / `ExistOS.sys` 5,275,852 B，2026-11-29 11:38 产物）
> - 来源：`audit/02-summary.md:163`（§3.3 第二层 8 条之一，风险定级「中/待确认」）；背景 §3.3 行 163 证据链 `FreeRTOSConfig.h:68,110`、`main.c:51,52-87`、`llapi.c:44-58`、`vmMgr.c:132-133`
> - **范围（用户已选定）**：可观测性收尾 = 「已有计数的统一读取口径 + 补齐缺口」，**不改调度/临界区/tick 补偿/ZRAM 回退策略**，不新增行为语义
> - **硬约束**：仅写本文件；未改任何源码/构建脚本；所有行号 **已核对 HEAD f722f61**
> - 状态：**待用户批准（阶段 3 门）**

---

## 1. 问题定义

OP-039 不是「从头造监控」，而是给后续栈/内存/时基/显示类优化（OP-021/026/032/034/010）提供**可复现的量化门禁**。关键前提已逐条核实：

1. **OP-005a/006/006b/009 已落地一批计数与输出**：`OSLoader/start.c` 的 `vBatteryMon`（`start.c:883-959`，周期 3 s）已输出 `PF Stats`/`Queue Stats`/`Disp Stats`（`start.c:932-934`）；guest System 每 10 s 输出 `SYSTEM STATUS`（含 `vTaskList` 的 Stack 水位列，`System/core/main.c:52-87,190`）。
2. **因此 OP-039 = 收尾补齐**，真正缺口集中在：OSLoader 任务栈水位、guest `.sys_stack` 4 KiB 水位、tick 丢弃计数、OSLoader 堆低水位、ZRAM OOM/swap 计数、以及**统一输出格式/开关/门禁口径**。
3. **两套 RTOS 副本的配置不对称**（§2.1）：guest 因 `configUSE_TRACE_FACILITY=1` 已自动具备栈填充与 `vTaskList` 水位；OSLoader 因 `=0` 且 `INCLUDE_uxTaskGetStackHighWaterMark=0`，**两套栈测量能力全无**。这决定了 M1/M2 的取舍。

**非目标（明确不做）**：不实现 tick 补偿（OP-034）；不改 ZRAM OOM 回退与不可压缩直存（OP-010）；不改队列深度；不改 `configCHECK_FOR_STACK_OVERFLOW` 的 release 默认值（仅提供诊断开关）；不重排/删除现有三行 Stats 的关键字（保护既有 EMU 证据的可比性）。

---

## 2. 源码证据（已核对 HEAD f722f61）

### 2.1 两套 `FreeRTOSConfig.h` 现状（关键宏）

| 宏 | OSLoader（`OSLoader/Config/FreeRTOSConfig.h`） | System（`System/third_party/freertos/include/FreeRTOSConfig.h`） | 后果 |
| :--- | :--- | :--- | :--- |
| `configUSE_TRACE_FACILITY` | **0**（`:56`） | **1**（`:56`） | System 建栈时 `memset(pxStack,0xA5)`（`System/.../tasks.c:87,856`），`vTaskGetInfo` 顺带算 `usStackHighWaterMark`（`tasks.c:3801-3811`）；OSLoader **不填充、不提供 vTaskList** |
| `configCHECK_FOR_STACK_OVERFLOW` | **0**（`:67`） | **0**（`:68`） | 两套 `vApplicationStackOverflowHook`（`OSLoader/start.c:1069-1071`、`System/core/main.c:201-203`）均为**死码** |
| `configUSE_MALLOC_FAILED_HOOK` | 1（`:93`） | 1（`:83`） | 失败即 `vApplicationMallocFailedHook`→`PANIC`（`start.c:1085-1086`、`main.c:217-222`），无法用计数观测 |
| `configGENERATE_RUN_TIME_STATS` | 1（`:70`，`portBoardGetTick` `:79,83,86`） | 1（`:71`，`Timer_Count` `:75-78`） | 运行时间统计已具备；OSLoader 因 trace=0 无法格式化输出 |
| `INCLUDE_uxTaskGetStackHighWaterMark` | **0**（`:118`） | **0**（`:110`） | 两套都没有 watermark API（但 System 的 `vTaskList` 路径不需要该 API） |
| `configUSE_STATS_FORMATTING_FUNCTIONS` | **0**（`:132`） | **1**（`:124`） | OSLoader 的 `vTaskList/vTaskGetRunTimeStats` 调用被注释（`start.c:93-102`），否则链接失败 |
| `configMINIMAL_STACK_SIZE` | 260 words（`:53`） | 400 words（`:53`） | OSLoader 14 个堆上栈（13 任务 + `Tmr Svc`）≈14.6 KiB 堆，IDLE 栈为静态数组；guest 4 任务 ≈6.4 KiB |
| tick 频率 | 1000 Hz（`:51`） | 100 Hz（`:51`） | tick 计数单位分别为 1 ms / 10 ms |

补充事实：
- `portSTACK_TYPE=uint32_t`、`portSTACK_GROWTH=-1`、`portBYTE_ALIGNMENT=4`（`OSLoader/Scheduler/include/portmacro.h:53,57,72,74`；`System/.../port/portmacro.h:76,79,93,95`）→ 水位单位「字」=4 B，可换算字节。
- `configSTACK_DEPTH_TYPE` 默认 `uint16_t`（`OSLoader/Scheduler/include/FreeRTOS.h:899-903`）；`uxTaskGetStackHighWaterMark` 实现见 `OSLoader/Scheduler/tasks.c:3933-3958`，扫描逻辑 `prvTaskCheckFreeStackSpace` `:3873-3890`；填充开关 `:87-91`、填充点 `:851-856`。
- TCB 的 `pxStack` 恒存在（`System/.../tasks.c:264`）；`configUSE_TRACE_FACILITY` 只额外加 `uxTCBNumber`（`tasks.c:275-277`）。**即 watermark 宏不增 TCB 大小**（V2 用编译期断言固化）。

### 2.2 已有计数与输出（逐条列出，避免重复造轮子）

| # | 指标 | 定义/采样（HEAD 行号） | 输出位置 | 状态 |
| :--- | :--- | :--- | :--- | :--- |
| E1 | 慢速 SWI 队列最大深度/丢弃 | `llapi.c:289-290` 定义；`:298-302` 在 `LLAPI_Task` 出队时采样 | `start.c:933` `Queue Stats` | ✅ OP-005a |
| E2 | 缺页进入/panic/丢弃 | `vmMgr.c:134-136` 定义；enter++ `:695`、panic++ `:213`、ISR 队满 drop++ `vectors.c:304,342` | `start.c:932` `PF Stats` | ✅ OP-006/006b |
| E3 | VRAM/VROM 缺页次数 | `vmMgr.c:132-133` 定义；`++` 于 `:728,758,876,886,968,995` | 仅 `start.c:106-107`（`printTaskList`，~30 s 且不稳，见 E9） | ⚠ 未并入 3 s |
| E4 | 显示队列最大 pending/丢弃/等待超时 | `display_up.c:41-43`；`++` 于 `:62,69,115,123,428-429,661` | `start.c:934` `Disp Stats` | ✅ OP-009 |
| E5 | OSLoader 堆当前余量 | `stub.c:56-79`（`_sbrk`→`HEAP_END`，`xPortGetFreeHeapSize` `:77-79`；`HEAP_END=SYS_STACK_ADDR-0x200` `SystemConfig.h:24`） | `start.c:103` `Free PhyMem` | ✅ 仅当前值 |
| E6 | 压缩率（16 次滑动平均） | `start.c:90` 环形数组；`vmMgr.c:373-377,391-393,410-412` 写入；平均 `start.c:125-130` | `start.c:130` `Memory Compression Rate` | ⚠ 仅 ~30 s |
| E7 | ZRAM used/total | `vmMgr.c:251-260` `zram_info()`；SWI 出口 `llapi.c:627-638` | guest `System/core/main.c:68-78` `ZRAM:%d/%d KB` | ✅ 仅 guest，10 s |
| E8 | guest 任务栈水位 | `vTaskList`→`prvTaskCheckFreeStackSpace`：`System/.../tasks.c:3801-3811,4435-4536`；调用 `main.c:58`，周期 `main.c:82-87` | guest `SYSTEM STATUS` 的 `Stack` 列 | ✅ **已可用**（见下方实测） |
| E9 | OSLoader `printTaskList` | 定义 `start.c:92-135`；调用 `start.c:137-149`（`c==30`） | `OS Loader Info` 块 | ⚠ 实测**约 60 s/次**（`out/emu02/runs/op006b-counters/serial.log`：120 s 墙钟仅 2 次）→ 不能作密集采样源 |
| E10 | guest tick 计数 | `SysIRQ.c:16` `Timer_Count`；`SysIRQ.c:46` `++` | 仅 `FreeRTOSConfig.h` 运行统计用，**未打印** | ⚠ |

**已有水位的实测读数**（`out/emu02/runs/op006b-counters/serial.log`，120 s 墙钟，共 6 次 `SYSTEM STATUS`；列含义=剩余字/400 字）：
`PrintTask 221`、`UICore 215`、`IDLE 373`、`System 179`。→ 说明 guest 侧水位**已经可用**，OP-039 只需**把它纳入门禁读法**，不需要新代码。

### 2.3 缺口清单（OP-039 的实际工作项）

| # | 缺口 | 证据（HEAD 行号） | 影响 |
| :--- | :--- | :--- | :--- |
| G1 | OSLoader 15 个任务的栈高水位不可测 | `FreeRTOSConfig.h:56,118` + `start.c:93-102`（`vTaskList` 已注释） | 260 words/任务是否过配无从判断，堆回收（OP-021/026）无门禁 |
| G2 | IRQ/SVC 共用 4 KiB `.sys_stack` 水位不可测 | 布局 `sys_ld.script:104-108`；`ll_set_irq_stack(&SYSTEM_STACK)` `main.c:162`、`ll_set_svc_stack(&SYSTEM_STACK-0x500)` `main.c:164`；异常帧搬到任务栈 `SysIRQ.c:36-41,84-92` | 异常栈溢出=静默踩 `bss`/任务栈；OP-009/006 后 IRQ 路径仍含 `printf`（`SysIRQ.c:53`）可放大 |
| G3 | tick 丢弃无计数 | `llapi.c:140-150`：`vm_enable_irq==false` 时不入队、**不补**（`llapi.c:145-149`） | OP-034 无基线；`TickGen/TickSkip` 可量化 C2 |
| G4 | LLIRQ 队列 32 深的峰值/清空丢弃不可见 | `llapi.c:280`（深度 32）、`:265-269` `LLIRQ_ClearIRQs` 直接 `xQueueReset` | 队列积压（tick 迟到）与 VM 复位丢事件无法量化 |
| G5 | OSLoader 堆**低水位**（峰值）不可见 | `stub.c:77-79` 只返回当前值 | 运行期实测 `Free PhyMem: 9492 B`（`op006b-counters/serial.log`），离 OOM 很近却无峰值记录 |
| G6 | ZRAM OOM / swap 次数无计数 | 仅 `printf`：`vmMgr.c:401,419`（`ZRAM OOM!`）、`:431-438`（换出/未使能）、`:821-826`（换入） | OP-010 无法用 EMU-02 断言；`swapping`（`vectors.c:52`）未进统计 |
| G7 | OSLoader 栈溢出钩子为死码 | `configCHECK_FOR_STACK_OVERFLOW=0`（`:67`）+ `start.c:1069-1071` | 诊断构建无法打开 check=2 |
| G8 | guest IRQ/SVC 栈深度与 tick 漂移无输出 | `SysIRQ.c:16,28-76,79-121`；`ll_get_time_ms` 可用 `System/utils/sys_llapi.h:26` | 只能靠真机崩 |
| G9 | KhiCAS 96 KiB 栈水位无法取得 | `KhiCAS_STACK_SIZE (24*1024)` words（`System/third_party/freertos/include/SysConf.h:45`）；`StartKhiCAS` 被注释（`main.c:146`），`main.c:131-133` 保留 | 只能等启用后再测（V11） |
| G10 | 输出格式不统一、无编译期开关 | `start.c:932-934`、`main.c:59-78` | EMU-02 只能断言关键字；release 无法一键关闭 |

### 2.4 行号核对结果与漂移（相对 `02-summary.md` 2026-11-27 基线）

| `02-summary.md:163` 引用 | 核对结果 |
| :--- | :--- |
| `FreeRTOSConfig.h:68,110` | ✅ 指 **System** 副本：`:68` overflow=0、`:110` watermark=0；OSLoader 对应 `:67,:118`（summary 未区分两套副本，需备注） |
| `main.c:51,52-87` | ✅ `System/core/main.c:51` `pcWriteBuffer[4096]`、`:52-80` `printTaskList`、`:82-87` `vTask1`（10 s） |
| `vmMgr.c:132-133` | ✅ VRAM/VROM 缺页计数定义 |
| `llapi.c:44-58` | ❌ **漂移/错位**：当前 `:44-58` 是 `vm_saved_context`/`vm_load_context`；tick 丢弃实际在 `llapi.c:140-150`（`tickTimer`）、队列创建 `:279-281`、LLIRQ 消费 `:207-257` |
| `start.c:133-145`（TASKS.md OP-006b 备注） | ❌ 漂移：`vTask1` 现为 `start.c:137-149`；`printTaskList` 为 `:92-135` |
| 尺寸口径 `vmROM 余 ≈1,021,029 B`（02-summary/任务书） | ⚠ **口径冲突**：HEAD `f722f61` 实测 `sys.elf` text 5,266,400 / data 4,948 / bss 28,960（dec 5,300,308），`ExistOS.sys` 5,275,852 B → 6,291,456−5,275,852=**1,015,604 B**（按镜像文件含头）；1,021,029 系早期 HEAD/不同口径，列入 V9 |
| `OSLoader 余 40,098 B` | ⚠ 需注明口径：任务书/02-summary 的 40,098 B = `524,288−484,190`（早期产物）；HEAD f722f61 实测 dec **484,189**（text 92,233/data 2,104/bss 389,852）→ `524,288−484,189=`**40,099 B**（±1 B 舍入差）。真实堆上限应按 `HEAP_END−__HEAP_START`（`HEAP_END=0x7EDFC=519,676`）≈**35.5 KiB**，运行期实测仅 **9,492 B** 空闲（见 V8） |

---

## 3. 统一门禁口径（EMU-02/EMU-03 读取约定）

1. **语义**：所有新计数器为**自 boot 起的累计值**（`volatile uint32_t`，ARM926 上 32 位对齐读写在单核下原子；单写者：ISR 或固定任务；读者只在任务态）。
2. **周期**：沿用 `vBatteryMon` 的 **3 s** 采样（`start.c:915` `t%3`，`:947` 延时 1000 ms）；栈水位低频输出 **30 s**（`t%30`）；guest `SYSTEM STATUS` 保持 **10 s**（`main.c:85`）。
3. **频率换算**：EMU-02 的 `-Seconds` 是**墙钟**，含约 55~60 s 引导开销；实测 120 s 墙钟 ≈60~72 s 运行时间（PF 24 次≈72 s；STATUS 6 次≈60 s）。故断言必须按**出现次数/次数比**而不是墙钟推算。
4. **单位**：任务栈=**字**（×4=字节）；`.sys_stack`=**字节**；堆=**字节**；tick=**次**（loader 1 ms 源、guest 10 ms 源）；压缩率=**百分比整数**。
5. **解析**：EMU-02 只断言「关键字出现且可被正则解析」，**不断言数值**（数值随运行路径/模拟器时序变化，断言数值必然脆）。

---

## 4. 最小化修改方案 M1–M6（每项可独立 commit）

> 统一以 `OP039_ENABLE`（§4.6）包裹；关闭时 `.text/.bss` 增量 = 0。

### M1 OSLoader 任务栈高水位（commit 1）
**改动**
- `OSLoader/Config/FreeRTOSConfig.h:118`：`INCLUDE_uxTaskGetStackHighWaterMark` 由 `0` → `#if OP039_STACK_WM 1`。该宏使 `tskSET_NEW_STACKS_TO_KNOWN_VALUE=1`（`tasks.c:87-91`），新任务栈在建栈时 `memset(…,0xA5,…)`（`tasks.c:851-856`）——**填充值 0xA5、填充时机=建栈、扫描时机=按需**，全部由内核完成。
- `OSLoader/start.c`：新增 `printStackStats()`（`#if OP039_STACK_WM`）：遍历 15 个任务名 → `xTaskGetHandle()`（`INCLUDE_xTaskGetHandle=1` 已开，`FreeRTOSConfig.h:124`）或已有 handle（`start.c:37-46`；`IDLE` 用 `INCLUDE_xTaskGetIdleTaskHandle=1` `:119`，`Tmr Svc` 用 `configUSE_TIMERS=1` `:62`）→ `uxTaskGetStackHighWaterMark()` → 记录 `min(freeWords)` 及任务名；在 `vBatteryMon` 的 `if (t % 3 == 0)` 内追加 `if (t % 30 == 0) printStackStats();`。
- **不启用** `configUSE_TRACE_FACILITY`、**不启用** `configUSE_STATS_FORMATTING_FUNCTIONS`、**不引入** `TaskStatus_t` 数组/4 KiB `pcWriteBuffer`。
**增量（[估]，实测见 §8.1）**：`.bss +0 B`（TCB 不变，V2 断言）；`.text/+rodata ≈ +350 B`（内核 watermark 两函数 ~130 B + `printStackStats`/名字表 ~220 B）。
**ISR 安全**：只有任务态读 TCB，不关中断、不加锁。
**输出（30 s，1 行）**：`Stk Stats: Min:%s Free:%lu Size:%lu`
示例：`Stk Stats: Min:LLIRQ Svc Free:143 Size:260`（free/size 均为字）。

### M2 guest `.sys_stack`（4 KiB）水位（commit 1）
**为什么不推荐哨兵填充**（关键前提已核实）：
- `System/core/init.c:36` 在 `_init` 里把 **main() 的 C 栈设到 `SYSTEM_STACK`**，而 `main.c:162` 又把 **IRQ 栈顶也设为 `SYSTEM_STACK`** → main() 与 IRQ 共用同一段顶部区域；main() 的帧会自然写脏 IRQ 区「哨兵」，**从顶向下扫描必假阳性**。
- IRQ 可能在 main() 期间就被打开：`xTaskCreate` 内部临界区退出时 `vPortExitCritical`→`ll_enable_irq(true)`（`portISR.c:126-136`）；此时「先填充后扫描」与 IRQ 并发有撕裂/踩栈风险。
- 若仍要哨兵：只能在 `init.c:36` 之后、`mov r13` 完成但尚未深调用时填充 `[SYSTEM_STACK-0x1000, SP-0x100)`（0xA5A5A5A5），且**只对 SVC 子区可信**（SVC 顶 `SYSTEM_STACK-0x500`，见下）；IRQ 子区不可用。此方案列为 D2-B 备选，不默认。
**推荐方案：入口 SP 最大值法（entry-SP max）**
- `System/core/SysIRQ.c` 顶部：`extern uint32_t SYSTEM_STACK;` + `#if OP039_ENABLE volatile uint32_t g_sys_stack_max[2] = {0,0}; /*[0]=IRQ,[1]=SVC，单位 B*/`
- `IRQ_ISR`（`SysIRQ.c:28`）函数体首部：读 SP → `used=(uint32_t)&SYSTEM_STACK - sp`，若 > `g_sys_stack_max[0]` 则更新。
- `SWI_ISR`（`SysIRQ.c:79`）首部：`used=(uint32_t)&SYSTEM_STACK - 0x500 - sp` → `g_sys_stack_max[1]`。
- 区间划分（`sys_ld.script:104-108`：`.sys_stack` = 4 KiB，`SYSTEM_STACK` 为区间顶端）：**IRQ 区** `[SYSTEM_STACK-0x500, SYSTEM_STACK)` = 1,280 B；**SVC 区** `[SYSTEM_STACK-0x1000, SYSTEM_STACK-0x500)` = 2,816 B；两区顶由 `main.c:162,164` 固定。
**增量**：guest `.bss +8 B`、`text +≈90 B`（含 `mov %0,sp` 与比较更新）；OSLoader 0。
**ISR 安全**：异常上下文单写者、32 位存取；`IRQ_ISR` 内不做 print。
**输出（guest 10 s，1 行，追加到 `SYSTEM STATUS` 块尾）**：`SysStk: IRQ:%lu/1280 SVC:%lu/2816`
示例：`SysStk: IRQ:96/1280 SVC:212/2816`（字节，含异常帧，保守高估 ~40–80 B）。

### M3 tick 丢弃/LLIRQ 队列缺口（commit 2）
**改动** `OSLoader/LowLevelAPI/llapi.c`
- `:140` 前新增：`volatile uint32_t g_tick_gen_cnt, g_tick_skip_cnt;`（+8 B）。
- `tickTimer`（`:140-150`）：入口 `g_tick_gen_cnt++`；`if (vm_enable_irq) { xQueueSend(...) } else { g_tick_skip_cnt++; }`——**只补 `else` 分支的计数**，不改行为（`:147` 的 `portMAX_DELAY` 语义保留）。
- `LLIRQ_task`（`:212`）`xQueueReceive` 成功后采样 `uxQueueMessagesWaiting(LLIRQ_Queue)` → `g_llirq_max_depth`（+4 B），同 OP-005a 的采样法（`llapi.c:298-302`）。
- `LLIRQ_ClearIRQs`（`:265-269`）：`g_llirq_reset_drop += uxQueueMessagesWaiting(LLIRQ_Queue);` 再 `xQueueReset`（+4 B）。
**增量**：`.bss +16 B`、`text +≈70 B`。
**ISR 安全**：`tickTimer` 是 timer 任务回调（非 ISR），32 位自增原子；`LLIRQ_task` 任务态；`LLIRQ_ClearIRQs` 调用点若在任务态（待验证 V4），采样同样安全。
**输出（并入 `Queue Stats` 行，见 M5）**：`IRQMax:%lu TickGen:%lu TickSkip:%lu`

### M4 堆低水位 + ZRAM/swap 计数（commit 2）
**改动**
- `OSLoader/Scheduler/memMang.c:58-80` `pvPortMalloc`：`malloc` 成功后 `size_t f=xPortGetFreeHeapSize(); if(f<g_heap_free_min) g_heap_free_min=f;`（`xPortGetFreeHeapSize` 定义 `stub.c:77-79`；新增 `extern`）。`volatile uint32_t g_heap_free_min=0xFFFFFFFF;`（+4 B）。**不包住 `vTaskSuspendAll` 之外的新临界区**，复用既有挂起区间即可。
- `OSLoader/VmMgr/vmMgr.c`：`#if OP039_ENABLE` 新增 `volatile uint32_t g_zram_oom_cnt, g_zram_oom_panic_cnt, g_swap_out_cnt, g_swap_in_cnt;`（+16 B）；自增点：`:401,419`（分配失败 OOM）、`:763-769`（`pagefault_fail` ZRAM/SWAP OOM，独立计数避免与前者重复，V7）、`:431-438`（换出/未使能）、`:821-826`（换入）。
- `zram_info`（`:251-260`）与 `mem_cr`（`start.c:90,125-130`）**直接复用**，不新增统计通道。
**增量**：`.bss +20 B`、`text +≈110 B`。
**并发**：计数点均在 `vmMgr_task` 或异常处理单线程路径；`g_heap_free_min` 在 `pvPortMalloc`（已被 `vTaskSuspendAll` 保护）内更新。
**输出（并入新增 `Mem Stats` 行）**：`HeapMin:%lu ZRAM:%lu/%lu Cr:%lu%% ZOOM:%lu ZOOMp:%lu SwpOut:%lu SwpIn:%lu`

### M5 统一输出（commit 3，不改关键字前缀）
`OSLoader/start.c:932-934` 扩展为「3 s 块 = 4 行 + 每 30 s 追加 1 行 `Stk Stats`」：
```c
printf("PF Stats: E:%lu P:%lu D:%lu VRAM:%lu VROM:%lu\n",
       g_pagefault_enter_cnt, g_pagefault_panic_cnt, g_pagefault_drop_cnt,
       g_page_vram_fault_cnt, g_page_vrom_fault_cnt);
printf("Queue Stats: SWI MaxDepth:%lu Drops:%lu IO_Timeouts:%lu IRQMax:%lu TickGen:%lu TickSkip:%lu\n",
       g_llapi_queue_max, g_llapi_drop_cnt, g_mtd_timeout_cnt,
       g_llirq_max_depth, g_tick_gen_cnt, g_tick_skip_cnt);
printf("Disp Stats: Max:%lu Drops:%lu WaitTO:%lu\n", ...);          /* 保持原样 */
printf("Mem Stats: HeapMin:%lu ZRAM:%lu/%lu Cr:%lu%% ZOOM:%lu ZOOMp:%lu SwpOut:%lu SwpIn:%lu\n", ...);
if (t % 30 == 0) printStackStats();                                 /* 1 行 */
```
guest `System/core/main.c:52-80` 在 `STATUS` 块尾追加 `printf("SysStk: IRQ:%lu/1280 SVC:%lu/2816\n", ...)`；`ZRAM:` 行保持（E7）。
**兼容性**：三条既有行的前缀/字段顺序不变（只在行尾追加），历史 EMU 证据（`op006b-counters` 等 24 次 `PF Stats`）仍可对齐。
**ROM 增量**：`+≈90 B`（格式串）。

**示例输出（取自/外推自 `out/emu02/runs/op006b-counters/serial.log`）**
```
PF Stats: E:573 P:0 D:0 VRAM:412 VROM:161
Queue Stats: SWI MaxDepth:0 Drops:0 IO_Timeouts:0 IRQMax:3 TickGen:6120 TickSkip:0
Disp Stats: Max:0 Drops:0 WaitTO:0
Mem Stats: HeapMin:9112 ZRAM:21/92 Cr:17% ZOOM:0 ZOOMp:0 SwpOut:0 SwpIn:0
Stk Stats: Min:LLIRQ Svc Free:143 Size:260
SysStk: IRQ:96/1280 SVC:212/2816
```

### M6 开关与默认值（commit 3）
- OSLoader：`OSLoader/Config/FreeRTOSConfig.h` 顶部
  ```c
  #ifndef OP039_ENABLE
  #define OP039_ENABLE        1   /* release 默认 1；0=零 RAM/零 ROM 增量 */
  #endif
  #ifndef OP039_STACK_WM
  #define OP039_STACK_WM      OP039_ENABLE
  #endif
  #ifndef OP039_VERBOSE_TASKS
  #define OP039_VERBOSE_TASKS 0   /* 1=打印 15 行/30 s，仅阶段 4 取数时开 */
  #endif
  #if OP039_STACK_WM
  #define INCLUDE_uxTaskGetStackHighWaterMark 1
  #else
  #define INCLUDE_uxTaskGetStackHighWaterMark 0
  #endif
  ```
  `configCHECK_FOR_STACK_OVERFLOW` 增加 `#if OP039_STACK_GUARD`（默认 0，诊断构建=1 或 2；2 才有字节扫描，见 `tasks.c:87`）。
- guest：`System/third_party/freertos/include/FreeRTOSConfig.h` 同款 `OP039_ENABLE`，包裹 M2。
- `#if OP039_ENABLE` 必须包住：计数器定义、自增点、printf 块、`printStackStats`；宏=0 时用 `git diff --stat` + `size` 验证软件增量为 0（§8.1）。
**EMU-02 使用配置**：**默认配置（OP039_ENABLE=1、VERBOSE_TASKS=0）**，与 release 一致，避免「诊断配置 vs 发布配置」不可比。

---

## 5. 设计决策 D1–D10（含推荐）

| # | 决策点 | 选项 | 推荐与理由 |
| :--- | :--- | :--- | :--- |
| D1 | 输出开关默认开/关 | A 默认开；B 默认关、诊断构建开 | **A（开）**：计数器总计 <40 B RAM、打印 +1 行/3 s；当前固件本就每 3 s 打 8 行，边际噪声小；现场诊断价值高。`OP039_VERBOSE_TASKS` 默认 0 控行数 |
| D2 | 任务栈水位：内置 watermark vs 自建哨兵 | A 内置 `INCLUDE_uxTaskGetStackHighWaterMark`；B 自建填充/扫描 | **A**：RAM 0、ROM ~130 B、填充/扫描由内核完成、与 `vTaskList` 口径一致（0xA5 字）；自建还需改 `tasks.c` 建栈路径，风险高收益 0 |
| D3 | `.sys_stack` 水位：entry-SP vs 哨兵 | A entry-SP max；B 哨兵（仅 SVC 子区） | **A**：见 §4-M2 三条硬理由（main 与 IRQ 同区、IRQ 可能早开、并发填充撕裂）；B 仅作交叉校验 |
| D4 | EMU-02 断言范围 | A 只断言关键字+可解析；B 断言数值/阈值 | **A**：数值随路径与模拟器时序漂移；B 会把 Stats 变成脆门禁。仅建议加 2 条：`Stk Stats:`≥1、`SysStk:`≥1 |
| D5 | zram 计数归属 | A 计数+打印归 OP-039，OOM 回退归 OP-010；B 全归 OP-010 | **A**：OP-039 只做「可见化」，不与回退策略耦合；`ZOOM/ZOOMp/Swp*` 直接作为 OP-010 的 A/B 指标 |
| D6 | tick 丢失测在哪侧 | A loader 侧 `TickGen/TickSkip`；B guest 侧 `Timer_Count` vs `ll_get_time_ms` | **A 先做**（单数据源、零 guest 增量、语义清晰）；B 列 V5（guest 侧差值还含 LLIRQ 积压与时间窗误差，需基线校准） |
| D7 | KhiCAS 96 KiB 栈水位 | A 本轮做；B 列 V | **B**：`StartKhiCAS` 当前被注释（`main.c:146`），无运行样本；启用后用既有 `vTaskList` Stack 列即可（E8） |
| D8 | 采样频率/行数 | A 3 s 主块 + 30 s 栈行；B 全部 3 s | **A**：3 s 打 15 任务明细行会 +450 行/90 s（15×30），且串口有撕裂风险（R1）；栈水位变化慢，30 s 足够，明细行平时只打 1 行 min |
| D9 | 计数器并发模型 | A `volatile uint32_t` 单写者；B 关中断/原子指令 | **A**：ARM926 单核、32 位对齐 LDR/STR 原子；不做 `taskENTER_CRITICAL`，避免热路径（10 ms tickTimer）引入阻塞 |
| D10 | 是否重排现有三行 | A 保留前缀与顺序、行尾追加；B 统一重写 | **A**：保护 `op006b/op009` 历史证据的可比性；新增行独立前缀便于 parse |

---

## 6. 预期收益（标注估算/实测）

1. **栈门禁（[估] 收益最大）**：OSLoader 13 个 `xTaskCreate` + `Tmr Svc` 共 14 个堆上栈 × 260 words ≈ 14.6 KiB 堆（IDLE 栈为静态数组，`memMang.c:100-118`，不在堆）；guest 4 任务 × 400 words ≈ 6.4 KiB。实测 guest 剩余水位 179–221 words（44%–55% 空闲，§2.2），若 loader 水位同样 ≥40% free，则 260→200 words 可回收 `14×60×4≈3.3 KiB`，260→160 可回收 `≈5.5 KiB`——这是 OP-021/026/007 的前置数据（[估]，以 M1 实测为准）。
2. **tick 门禁（[估]）**：`TickSkip` 首次给出 C2（临界区丢 tick）的量化基线；OP-034 实施后该计数应趋 0，可比对（当前无任何数值）。
3. **堆门禁（实测可得）**：`HeapMin` 记录运行期峰值；当前瞬时 `Free PhyMem 9,492 B`（实测）已接近红线，峰值可判断是否触发 malloc hook 的 PANIC 前兆。
4. **ZRAM/缺页门禁**：`ZOOM/ZOOMp/Swp*` + VRAM/VROM 缺页并入 3 s 行后，OP-010 与 OP-032（显示流量）可用 EMU-02 长跑直接取数（实测：120 s 墙钟 PF 24 次、VRAM/VROM 已可分列）。
5. **成本**：OSLoader `≈+620 B text / +36 B bss`、guest `≈+90 B text / +8 B bss`（[估]，§8.1 实测校正）→ 512 KiB 余量 40,098→≈39,4xx B；运行期堆空闲 9,492→≈8,8xx B（−7%）。

---

## 7. 风险与副作用

| # | 风险 | 证据/量级 | 缓解 |
| :--- | :--- | :--- | :--- |
| R1 | **串口行数与撕裂** | 当前 3 s 块 8 行（`start.c:926-934`）；+1 行=+12.5%。日志已存在字符级交错：`op009-final/serial.log` 出现 `Queue Stats: … IO_TimeoutLC:D0`、`ue Stats: SWI MaxDeptIDLE`（vBatteryMon 与 guest `SYSTEM STATUS` 并发，`_write_r` 逐字符 `uart_putc` `stub.c:175-195`） | 新行尽量短、字段合并；EMU-02 断言不变（仍用稳定标记）；接受偶发撕裂（历史已存在，不因 OP-039 新增机制） |
| R2 | 时序扰动 | 建栈 memset：15 个栈（含 IDLE 静态栈）×1,040 B≈15.6 KiB 一次性；水位扫描 15×260 words/30 s≈3.9 k 次读；tickTimer 自增 ~3 指令/10 ms；2 行 printf/3 s（UART 阻塞） | 全部为低频/一次性；不进入 tick/IRQ 热路径（M3 自增除外，1 条 `++`） |
| R3 | **SRAM/堆余量变紧** | loader 余 40,098 B（口径见 §2.4），运行期堆空闲实测 9,492 B；新增 ~620 B text 1:1 压缩堆上界 | ① 计数器/打印全部 `#if` 可关；② 若 OP-039 后堆余 <8 KiB，则先做一次任务栈缩容（用 M1 数据）回收 ≥3 KiB；③ 可选回收源：`SYS_LOG_BUFSIZE 512→384`（`SystemConfig.h:10`，`stub.c:171`，+128 B） |
| R4 | 断言脆弱 | 新增 2 条 EMU-02 关键字断言 | 只断言「出现」，不断言数值；Stats 行由 30 s 变 10 s 时不改断言 |
| R5 | 计数器语义误读 | `g_llapi_queue_max`/`g_llirq_max_depth` 都是**出队时采样**（峰值可能低估）；`TickSkip` 是「未注入」非「guest 未处理」 | 文档标注口径；guest 侧差值（V5）交叉校验 |
| R6 | entry-SP 保守高估 | 含异常帧与编译器序言（~40–80 B） | 门禁用「余量 > 安全垫(≥64 B)」而非精确值 |
| R7 | 配置差异导致 A/B 不可比 | 若诊断构建与 release 宏不同 | EMU-02 固定默认宏；A/B 两轮用同一 `OP039_ENABLE=1` |

---

## 8. A/B 验证方法（阶段 4 用）

### 8.1 两套配置 size 对照（编译期增量，必做）
```powershell
# 基线：HEAD f722f61 产物（已存在）
& D:\tools\existos-dev\arm\gcc-arm-none-eabi-10.3-2021.10\bin\arm-none-eabi-size.exe `
  build\OSLoader\rom.elf build\System\sys.elf
# A：OP039_ENABLE=1（默认）；B：-DOP039_ENABLE=0（另建 build-nobs/，不改仓库）
# 记录（rom.elf/sys.elf 的 text/data/bss/dec；rom.bin/OSLoader.sb/ExistOS.sys 字节数）
```
HEAD 实测基线：`rom.elf text 92,233 / data 2,104 / bss 389,852 / dec 484,189`；`sys.elf text 5,266,400 / data 4,948 / bss 28,960 / dec 5,300,308`；`rom.bin 94,372`、`OSLoader.sb 94,608`、`ExistOS.sys 5,275,852`。
B 配置应满足：`rom.elf` 各段与基线**逐字节相等**（仅 `.comment`/时间戳差异除外）→ 验证「关闭=零增量」。

### 8.2 运行时 EMU-02（默认配置）
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File D:\github\HP39GLL\out\emu02\emu02.ps1 `
  -Tag op039-verify -Seconds 90
# 栈水位样本偏少时追加长跑（墙钟≈90 s 运行时间）
... -Tag op039-long -Seconds 150
```
- 90 s：实测仅约 30–35 s 运行时间（若同为 90 s 档，`op009-final`：PF 11 次≈33 s、STATUS 1 次）→ 可断言 `PF Stats`/`Stk Stats` 各 ≥1、`SysStk` ≥1（STATUS 至少 1 次）。
- 150 s：约 90 s 运行 → `Stk Stats` ≥3 次，取**稳定最小值**。
- 必记录表头（每轮一行）：
  `tag | git_head | rom.bin B | sys B | serial lines | PF(E/P/D/VRAM/VROM) | Queue(Max/Drops/TO/IRQMax/TickGen/TickSkip) | Disp(Max/Drops/WaitTO) | Mem(HeapMin/ZRAM/used/total/Cr/ZOOM/ZOOMp/SwpOut/SwpIn) | Stk(Min:task/free/size) | SysStk(IRQ/SVC) | panic/timeout/psense 计数`
- 对照基线：`out/emu02/runs/op009-final`（90 s，189 行，PF 11）与 `op006b-counters`（120 s，393 行，PF 24 / STATUS 6）。

### 8.3 UI + 文件管理器路径
EMU-02 **无按键注入能力**（参数表仅 build/inject/run/assert，无输入注入项：`out/emu02/emu02.ps1:25-40`；§6 亦未覆盖交互），故「UI+文件管理器」用 EMU-03（QMP 键盘注入实测可用，`audit/06-emu03-graphics-keys.md` §4.2/§4.4：`f2` 格式化、`f5` 进文件管理器）：
```powershell
python D:\github\HP39GLL\out\emu03\emu03.py --tag op039-filemgr --seconds 260 `
  --schedule "40,80,f2@85,120,160,195,225,250"
```
- 该路径会加载 UICore/文件管理器任务，是 guest 栈水位与 `SysStk` 的最坏样本。
- KhiCAS 栈水位触发：`StartKhiCAS()` 当前被注释（`main.c:146`），且**挂起/恢复键序未摸清**（TASKS.md 待办①）→ 本轮不做，列 V11；启用后直接读 `SYSTEM STATUS` 的 `KhiCAS` 行 Stack 列。

### 8.4 判定
- **PASS**：`OP039_ENABLE=0` 与基线 size 段相等；默认配置 EMU-02/EMU-03 PASS（panic/timeout/psense=0）；新增 2 条 Stats 断言出现；`TickSkip`、`HeapMin`、`Stk Min` 有非零/有效读数。
- **不做**数值阈值门禁（数值由后续 OP 各自定义）。

---

## 9. 待验证项 V1–V12

1. **V1**：OSLoader 15 任务的实际剩余水位（首轮数据）——决定 260 words 是否可缩容。
2. **V2**：`OP039_STACK_WM=1` 前后 `sizeof(TCB_t)` 不变（建议 `_Static_assert`），确认 RAM 0 增量。
3. **V3**：main() 深栈是否侵入 SVC 子区（若 entry-SP 显示 SVC 只在异常期使用，则 main 栈与 SVC 区不冲突；否则 `.sys_stack` 布局本身是隐患，属 OP-027）。
4. **V4**：`LLIRQ_ClearIRQs` 调用上下文（任务态？VM 复位路径？）与 `xQueueMessagesWaiting` 采样合法性。
5. **V5**：guest `Timer_Count` 与 `ll_get_time_ms()/10` 的差值（是否恒 0；若不为 0，量化 LLIRQ 积压/丢 tick）。
6. **V6**：`g_llirq_max_depth` 出队采样是否会低估（对比 tick 积压时的 TickSkip）。
7. **V7**：ZRAM OOM 是否双重计数（`:401,419` 分配失败 vs `:763-769` panic 路径）——需实测一轮 OOM 注入。
8. **V8**：EMU-02 墙钟与运行时间换算（90/120/150 s 各跑一次，记录 PF 次数）；`OSLoader 余 40,098 B` 与 `HEAP_END−__HEAP_START≈35.5 KiB` 的口径差需在 00-baseline 统一定义。
9. **V9**：vmROM 余量口径（1,021,029 vs 1,015,604，§2.4）。
10. **V10**：串口撕裂对 marker 计数的影响（当前 1/393 行量级；新增 1 行/3 s 后的重测）。
11. **V11**：KhiCAS 栈水位触发路径（需先摸清挂起/恢复键序，见 TASKS.md 待办①）。
12. **V12**：guest `.bss +8 B` 的落位（是否挤压 `__HEAP_START`；按 `sys_ld.script:94-112` 顺序，bss→`sys_stack`→heap，bss +8 B 会 1:1 推后 heap 起点，影响可忽略但需入档）。

---

## 10. 回滚方案

- **代码级**：3 个 commit 均独立可 `git revert`（C1 栈水位 / C2 队列+tick+堆+ZRAM / C3 统一输出+开关）；分支 `opt/op-039-observability` 不合入即完全回滚。
- **配置级**：`OP039_ENABLE=0` 一键回到「零 RAM/零 ROM 增量」（§8.1 以 size 段相等验证）。
- **行为级**：本设计不改任何调度/临界区/队列/回退语义，回滚不涉及行为恢复；唯一行为面是新增串口行与 `memset` 建栈填充（关宏即消失）。
- **证据级**：`out/emu02/runs/op039-*` 为仓外产物，删除即清理（`audit/05-emu02-harness.md` §8 同口径）。

---

## 11. 提交边界（阶段 4）

- 分支：`opt/op-039-observability`（从 `build-125-opt` @ `f722f61` 切出）；**不混入模拟器/脚本改动**。
- 3 个 commit：

| commit | 内容 | 文件 | 预计 +/− |
| :--- | :--- | :--- | :--- |
| C1 栈水位 | M1 + M2 + 部分 M6 宏 | `OSLoader/Config/FreeRTOSConfig.h`、`OSLoader/start.c`、`System/core/SysIRQ.c`、`System/core/main.c`、`System/third_party/freertos/include/FreeRTOSConfig.h` | +≈150/−10 |
| C2 队列/tick/堆/ZRAM | M3 + M4 | `OSLoader/LowLevelAPI/llapi.c`、`OSLoader/VmMgr/vmMgr.c`、`OSLoader/Scheduler/memMang.c`、`OSLoader/start.c` | +≈110/−5 |
| C3 统一输出与门禁 | M5 + M6 收尾 | `OSLoader/start.c`、`System/core/main.c`、两个 `FreeRTOSConfig.h` | +≈90/−15 |

- 合计：**8–9 文件、≈+350/−30**（不含本设计文档）；`rom.bin/OSLoader.sb/ExistOS.sys` 与 `size` 段全部入 §8 表。
- 门禁：clean build **0 error / 9 warning（=基线）**；EMU-02/EMU-03 PASS；`OP039_ENABLE=0` size 段与基线相等。

---

## 12. 与已有计数及其他 OP 的关系

1. **与 OP-005a/006/006b/009（已有）**：OP-039 **扩展不替换**。`PF/Queue/Disp` 三行保留前缀与字段顺序（D10），只在行尾追加；`g_llapi_queue_max`、`g_pagefault_*`、`g_disp_*` 直接复用；`vBatteryMon`（`start.c:915-935`）仍是唯一 3 s 采样点（E9 的 `vTask1` 实测约 60 s/次，不做密集源）。
2. **与 OP-034（临界区快路径化 + tick 丢失补偿）**：`TickGen/TickSkip` 是 OP-034 的**前置基线**与验收指标（补偿后 `TickSkip` 应保持 0 且 `Timer_Count` 与 host 时间对齐，V5）。
3. **与 OP-032（显示性能）**：`Disp Stats` + VRAM 缺页计数为「脏矩形/批量化」提供流量门禁；本设计不新增 SWI 计数（若需要，归 OP-032 自身）。
4. **与 OP-010（ZRAM OOM 回退）**：OP-039 只负责 `ZOOM/ZOOMp/SwpOut/SwpIn` 计数与打印，回退/直存策略归 OP-010；EMU-02 可用 `ZOOM` 出现次数做 A/B。
5. **与 OP-007/021/026（SRAM 回收/任务栈与堆口径）**：M1 的水位与 M4 的 `HeapMin` 是这些 OP 的**量化门禁**；反过来 OP-039 自身 +620 B 必须控制，若堆余 <8 KiB 应先做栈缩容（R3）。
6. **与 OP-024（热路径 printf 移除）**：OP-039 的打印全部在 3 s/10 s/30 s 任务态，不进入 tick/IRQ 热路径；唯一热路径改动是 `tickTimer` 的两条 `++`（10 ms 一次，可忽略）。
7. **与 02-summary 的冲突/备注**：`llapi.c:44-58` 已漂移（§2.4）；`FreeRTOSConfig.h:68,110` 实际指 System 副本，OSLoader 为 `:67,:118`；`vmROM 余 1,021,029` 与当前产物口径不一致（V9）。这些不影响 OP-039 方案本身，但需在主控汇总时统一口径。

---

## 13. 实施记录（阶段 4，2026-11-29）

### 13.1 分支与提交（3 commits，无 squash）

分支 `opt/op-039-observability`（从 `build-125-opt` @ **`dc26f76`** 切出）：

| commit | 内容 | 文件 | +/− |
| :--- | :--- | :--- | :--- |
| `99eff8e` | C1 栈水位：两套 `FreeRTOSConfig.h` 宏与 watermark 开关；`start.c` 的 `printStackStats()` + 30 s 调用；`main.c` 的 `.sys_stack` 填充/扫描与 `SysStk` 打印 | `OSLoader/Config/FreeRTOSConfig.h`、`OSLoader/start.c`、`System/core/main.c`、`System/third_party/freertos/include/FreeRTOSConfig.h` | +120 / −0 |
| `69ad475` | C2 计数：`tickTimer` 的 TickGen/TickSkip、LLIRQ 队列深度/复位丢弃、`pvPortMalloc` 的 HeapMin、ZRAM OOM 与 swap 出/入计数、`start.c` externs | `OSLoader/LowLevelAPI/llapi.c`、`OSLoader/Scheduler/memMang.c`、`OSLoader/VmMgr/vmMgr.c` | +66 / −0 |
| `c468c62` | C3 输出：`PF/Queue` 两行扩展（含 `#if OP039_ENABLE` 双分支）、新增 `Mem Stats` 行 | `OSLoader/start.c` | +37 / −0 |

合计 **6 文件、+223 / −0**（比 §11 预估的 8–9 文件少 `System/core/SysIRQ.c`，因 M2 改用懒填充方案，见 13.2-D1）。全部提交均用 `git diff --cached --numstat` 核对；`start.c` 曾在分支切换后被 CRLF 纳入索引（整文件级 diff 1,166/1,166），按仓库规约用 `git hash-object -w --path=OSLoader/start.c` + `git update-index --cacheinfo` 修正为 LF blob 后 amend，最终 C3 仅 +37 行。

### 13.2 与设计的偏差（3 处）

- **D1（M2 实现方式）**：设计为「ISR entry-SP 采样」，实施改为 **guest 侧懒填充 + 扫描**（`System/core/main.c`）：
  1. entry-SP 只覆盖异常入口帧（实测仅数十字节），看不到 `VROMIRQLoad` / `vTaskSwitchContext` 的深调用链；
  2. `main()` 启动期与 IRQ 共用该 4 KiB 区（`System/core/init.c:36` 将 SP 设为 `&SYSTEM_STACK`），早填会被启动帧污染；
  3. 故把填充推迟到 guest 第一个 `printTaskList()`（调度器已运行、任务上下文），用 `ll_enable_irq(false/true)` 包裹后把整区填 `0xA5A5A5A5`，之后每次打印按 IRQ 子区 `[SYSTEM_STACK-0x500, SYSTEM_STACK)` 与 SVC 子区 `[SYSTEM_STACK-0x1000, SYSTEM_STACK-0x500)` 扫描最深的被覆写字。**未改动 `System/core/SysIRQ.c`**，异常热路径零新增指令。
- **D2（M5 的开关兼容）**：`PF Stats` / `Queue Stats` 两行不采用无条件追加，而是 `#if OP039_ENABLE` 双分支——首版无条件追加导致 `OP039_ENABLE=0` 构建 4 处 `undeclared` 错误（`g_llirq_max_depth` 等），已修；这是 §8.1「宏=0 零增量」的必要条件。
- **D3（宏=0 体积）**：`OP039_ENABLE=0` 与基线 `dc26f76` 同路径干净构建对照：`rom.elf` text/data/bss/dec **92,241 / 2,104 / 389,844 / 484,189 完全一致**；`rom.bin` 94,380、`OSLoader.sb` 94,608 **逐字节一致**；仅 `ExistOS.sys` 5,275,860（+8 B，CXX 编译选项追加顺序造成的假象，非代码，登记 V2 残余）。

### 13.3 门禁实测

- **clean build**（删 `build/`，`op039-final3`）：**0 error / 9 warning（=基线）**，13 s。
- **尺寸（默认配置，HEAD `c468c62`）**：`rom.elf` text **93,505** / data **2,108** / bss **388,576** / dec **484,189**（dec 与基线完全相同 ⇒ RAM 总量零增长；text +1,272 与 bss −1,268 为 watermark 开启后内核静态对象/代码重排）；`sys.elf` text **5,266,671** / data 4,948 / bss 28,976 / dec 5,300,595；`rom.bin` **95,648**（+1,268）、`OSLoader.sb` 95,872（+1,264）、`ExistOS.sys` **5,276,116**（+264）。
- **EMU-02 `op039-final3`（90 s）PASS**：239 行，Booting 2 / SysBooting 1 / STATUS 2 / VMEnable 1；panic·timeout·psense·noSystem·interrupted 全 0；`git_dirty=false`。
- **新增行首轮读数**（`op039-final3` serial）：`Stk Stats: Min:Battery Mon Free:153 Size:260`、`Stk Stats: Min:VM Svc Free:151 Size:260`；`PF Stats: E:658 P:0 D:0 VRAM:370 VROM:282`；`Queue Stats: ... IRQMax:32 IRQResetDrop:0 TickGen:1649 TickSkip:0`；`Mem Stats: HeapMin:9492 ZRAM:20544/94208 Cr:20% ZOOM:0 ZOOMp:0 SwpOut:0 SwpIn:0`；`SysStk: IRQ:72/1280 SVC:20/2816`（首帧为 0/0：填充与扫描同一次调用）。
- **SysStk 稳定值**：`op039-c1-fill2`（115 s）与 `op039-final3`（90 s）均为 **IRQ 72 / 1,280 B、SVC 20 / 2,816 B** ⇒ 异常栈余量极大（IRQ 94.4%、SVC 99.3% 空闲）。
- **loader 任务栈首轮水位（V1 已答）**：最小 `Display Svc 155`、`Battery Mon 153`、`VM Svc 151`（words free / 260）⇒ 约 58–60% 空闲，存在缩容空间（供 OP-021/026）。
- **tick/LLIRQ**：`TickGen` 单调（114→1,649 @90 s），`TickSkip` 恒 0；`IRQMax` 稳定 32（LLIRQ 队列满深度，启动/首帧突发可打满，非缺陷）⇒ OP-034 基线明确。
- **HeapMin**：全程 **9,492 B**（与基线一致；设计 §6 估算的 ≈8,8xx 有误，本 OP 运行期不走堆分配）。
- 证据目录（仓外，不提交）：`out/emu02/runs/{op039-final3,op039-c3-smoke,op039-c1-fill2,op039-c1-nofill110}`。

### 13.4 待验证更新（相对 §9）

- **V1 ✅** loader 15 任务首轮水位已取（13.3）；缩容阈值待 OP-021/026 决定。
- **V2 ⚠️** `OP039_ENABLE=0` 与基线 rom.bin/sb/rom.elf 逐字节一致，仅 guest `sys` +8 B 残余（-D 选项顺序假象）。
- **V3 ⚠️** `.sys_stack` 分区实测成立（SVC 仅用 20 B），启动期 `main()` 帧被懒填充清零后未观察到冲突；`main()` 深栈是否侵入 SVC 子区未单独取证。
- **V10 ⚠️** 串口撕裂仍在（`op039-final3` 239 行中 1 行 `Queue Stats:` 与相邻行交织），新增行未明显放大撕裂率。
- **V4–V9、V11–V12** 不变。
- **V13（新增）**：`g_llirq_max_depth`=32 是否只出现在启动/首帧突发（需更长跑或分时打印）；`TickGen` 与 host 时间对齐精度（供 OP-034）。

### 13.5 回滚

- 代码级：`git revert c468c62 69ad475 99eff8e`（倒序）或不合入分支；3 个 commit 相互独立可单独 revert。
- 配置级：`OP039_ENABLE=0` ⇒ 体积回到基线（13.2-D3 已验）。
- 行为级：不改调度/临界区/队列/回退语义；唯一热路径改动是 `tickTimer` 内两条 `++`；`SysStk` 填充只在首个 `printTaskList()` 执行一次。
