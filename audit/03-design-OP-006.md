# OP-006 设计：缺页标志 4 类出口统一收口清零（阶段 5 第 1 点）

> **状态**：阶段 3 设计完成，**待阶段门批准**后进入阶段 4 实施。
> **写权限**：本文件只读源码得出，未改任何源码；源码基线为 `build-125-opt` / `3201337`（= `upstream/build-125` `af62335` + OP-001…OP-005a + audit 文档）。
> **优先级**：高（02-summary §3.6 排第 6，属正确性类）。

---

## 1. 问题定义

页错误（DAB/PAB）由 `OSLoader/vectors.c` 的异常入口投递到 `PageFaultQueue`，由 `OSLoader/VmMgr/vmMgr.c` 的 `vmMgr_task()` 串行处理。处理开始前先把故障任务 `vTaskSuspend`，同时置全局标志 `g_vm_in_pagefault = true` 作为"VM 正在处理缺页"的互斥信号；`OSLoader/LowLevelAPI/llapi.c` 的虚拟中断投递循环以该标志为让路条件（`llapi.c:233-240`）。

问题在于：**该标志只在"页级装填成功"的 5 个出口被清零**，其余出口既不复位标志，也不对已挂起的故障任务做 resume/panic 决策。后果分三类：

1. **虚拟中断永久停摆**：标志一旦残留为 `true`，`LLIRQ_task` 的等待循环永不退出，guest 再也收不到定时器/键盘等虚拟中断（系统表面存活、实际冻结）；`g_vm_in_pagefault` 又是 **非 `volatile`** 的 `bool`，ISR 写、任务读，编译器无义务跨调用重读。
2. **故障任务永久挂起**：`vmMgr.c:678` 已 `vTaskSuspend(currentFault.FaultTask)`，但若干出口只 `printf` 或直接 `break`，既不 `vTaskResume` 也不 panic——该任务永久 `S` 状态。
3. **完全无观测**：出口残留没有任何计数/日志，运行时无法判断是否发生过这种残留（`start.c` 现有 `VRAM/VROM PageFault` 计数只统计成功装填）。

02-summary 把该点概括为"4 类出口"，本次逐行复核后确认**实际 8 个出口（含 1 个 ISR 侧、1 个编译死码）**，见 §3。

冲突焦点：这不是缺页装填逻辑错误，而是**控制流收口缺失**——每新增一个出口就要记得手写 `g_vm_in_pagefault = false;`，当前已有 5 处手写清零、8 处漏写。

---

## 2. 关键事实与编译生效范围

生效配置（`OSLoader/Config/SystemConfig.h`）：

- `:29 #define USE_TINY_PAGE (1)`；`:30 #define VMRAM_USE_FTL (1)`；`:31 #define USE_HARDWARE_DFLPT (1)`；`:33 #define SEPARATE_VMM_CACHE VMRAM_USE_FTL` → 三者均为 1，因此：
  - `vmMgr.c:683` 的 `#if USE_HARDWARE_DFLPT` 分支生效（DFLPT 段重载路径存在）；
  - `vmMgr.c:707` 的 `#if SEPARATE_VMM_CACHE` 分支生效，`:836-923` 的 `#else`（单一 cache 池实现）**不参与编译** → `:921 "Remap Failed."` 为死码；
  - `vmMgr.c:934` 的 `#if SEPARATE_VMM_CACHE` 生效，`:956-981` 的 `#else` 不参与编译 → `:983 "Memory can not be written."` 为死码。
- 结论：设计只对**生效分支**收口；死码分支可选同步（D5），不纳入本次改动（避免无验证路径的"顺手改"）。

标志的生命周期（当前代码）：

| 位置 | 代码 | 说明 |
| :--- | :--- | :--- |
| `OSLoader/LowLevelAPI/llapi.c:38` | `bool g_vm_in_pagefault = false;` | **定义，非 volatile** |
| `OSLoader/vectors.c:53` | `extern bool g_vm_in_pagefault;` | DAB 入口声明 |
| `OSLoader/VmMgr/vmMgr.c:135` | `extern bool g_vm_in_pagefault;` | 处理任务声明 |
| `OSLoader/vectors.c:300` | `g_vm_in_pagefault = true;`（`arm_do_dab`，随后 `:301 xQueueSendFromISR`） | ISR 置位 |
| `OSLoader/vectors.c:334` | `g_vm_in_pagefault = true;`（`arm_do_pab`，随后 `:335 xQueueSendFromISR`） | ISR 置位 |
| `OSLoader/LowLevelAPI/llapi.c:233-240` | `do{ vTaskDelay(2); }while((g_vm_in_pagefault) \|\| (vm_enable_irq == false) \|\| vm_in_exception);` | LLIRQ 让路条件 |
| `OSLoader/VmMgr/vmMgr.c:736,826,918,952,979` | `g_vm_in_pagefault = false;` | 仅 5 个成功出口清零 |
| `OSLoader/VmMgr/vmMgr.c:1002` | `PageFaultQueue = xQueueCreate(32, sizeof(pageFaultInfo_t));` | 队列深度 32 |

`vmMgr_task()` 骨架（`OSLoader/VmMgr/vmMgr.c`）：

- `:672` `void __attribute__((optimize("-Os"))) vmMgr_task()`
- `:677` `while (xQueueReceive(PageFaultQueue, &currentFault, portMAX_DELAY) == pdTRUE) {`
- `:678` `vTaskSuspend(currentFault.FaultTask);`（**先挂起，后面所有出口都必须给决策**）
- `:996` `swapping = 0;`（单个 fault 处理末尾）
- `:997` `}` 收 `while`

`taskAccessFaultAddr()`（`vmMgr.c:160`）会把 FSR 映射到 `VM_Unconscious()`（`vmMgr.c:172-198`；`VM_Unconscious` 定义在 `OSLoader/start.c:324`：`:330-332` 挂起 `pLLIRQTask`/`pLLAPITask` 并 `LLIRQ_enable(false)`，随后画 panic 面板——OP-004 已修其字面量 strcat）。**因此 panic 类出口之后 LLIRQ 本来就被挂起，残留标志不再是主要风险；真正的风险在"不发生 panic 的出口"。**

---

## 3. 缺陷清单（逐条 `文件:行号`）

### S1（高）DFLPT 段重载成功出口不清零

- `OSLoader/VmMgr/vmMgr.c:683-688`：
  ```c
  #if USE_HARDWARE_DFLPT
              if (reload_DFLPT_seg(currentFault.FaultMemAddr >> 20) == 2) {
                  vTaskResume(currentFault.FaultTask);
                  continue;
              }
  #endif
  ```
- `reload_DFLPT_seg()`（`OSLoader/VmMgr/mmu.c:450-471`）：命中 8 个硬件 MPTE 槽返回 `1`；命中软件 `MPTE_Table[j].seg` 时装入 L1PTE 并返回 `2`；否则 `0`。返回 `2` 表示**故障已被硬件页表重载解决**，是正常路径。
- 缺陷：`resume` + `continue` 后没有 `g_vm_in_pagefault = false;` → LLIRQ 此后永久让路。这是**唯一"非 panic 且非成功装填"的正常路径**，也是最不可接受的残留点。
- 触发频率**待验证**（见 §8-V1）：若 MPTE 软件表在运行期经常命中，本缺陷即为"历史性冻结"根因。

### S2（中）非法地址出口不清零

- `vmMgr.c:690-699`：`if (vmMgr_CheckAddrVaild(currentFault.FaultMemAddr) == false) { taskAccessFaultAddr(&currentFault, "Area is not mapped."); ... continue; }`
- 该路径会 panic（`taskAccessFaultAddr` → `VM_Unconscious`），LLIRQ 随即被挂起；残留标志不直接致命，但破坏"标志只在故障处理期置位"的语义，且 `continue` 后循环继续处理下一个 fault 时判断逻辑失真。

### S3（中）ZRAM OOM / SWAP 未启用出口不清零

- `vmMgr.c:742-753`：`save_cache_page()` 返回 `-2` 时置 `FSR_ZRAM_OOM` 并 `taskAccessFaultAddr(..., "ZRAM OUT OF MEMORY")`；返回 `-3` 时置 `FSR_SWAP_NOTENABLE` 并 `taskAccessFaultAddr(..., "SWAP NOT ENABLE")`；两处均 `break;`（跳出 `switch (mapinfo->part)`）。
- panic 类，但同样为残留点；另注意 `break` 之后控制流继续走到 `:834 break;` 再退出 FSR switch，标志未复位。

### S4（中）未知 map 分区出口：只打印，既不 resume 也不 panic

- `vmMgr.c:830-834`：
  ```c
                      default:
                          printf("VMMGR: Unknown map!\n");
                          break;
                      }
                      break;
  ```
- 故障任务已在 `:678` 被挂起，此后既无 `vTaskResume` 也无 `taskAccessFaultAddr` → **任务永久挂起 + 标志永久残留**，且输出只有一行 `printf`（无 panic 面板、无计数）。

### S5（高）未知 FSR 出口：只打印错误

- `vmMgr.c:992-995`：
  ```c
              default:
                  VM_ERR("Unknown Task Fault Reason.\n");
                  break;
  ```
- 同上：任务永挂 + 标志残留。`FSR_UNKNOWN`（`vmMgr.h:31` 值 `0xF`）理论上会被 `taskAccessFaultAddr` 映射到 `"[UNK]"` panic，但该出口走不到 `taskAccessFaultAddr`（直接落在 FSR switch 的 default）。

### S6（中）WR_RDONLY 分支 cache 查找失败出口：只打印

- `vmMgr.c:934-955`（`#if SEPARATE_VMM_CACHE` 生效分支）：
  ```c
                          CachePageInfo_t *gotCache = search_vram_cache_page_by_vaddr(currentFault.FaultMemAddr & 0xFFFFFC00);
                          if (gotCache) { ... vTaskResume(...); g_vm_in_pagefault = false; }
                          else {
                              printf("search_vram_cache_page_by_vaddr failed\n");
                          }
  ```
- 失败分支：任务永挂 + 标志残留（仅一行 `printf`）。
- 对照：`:982-985 "Memory can not be written."` 位于 `#else`（本配置死码），不纳入。

### S7（中）ISR 投递失败静默丢

- `OSLoader/vectors.c:299-305`（DAB）与 `:330-338`（PAB）：
  ```c
  BaseType_t SwitchContext;
  g_vm_in_pagefault = true;
  xQueueSendFromISR(PageFaultQueue, &FaultInfo, &SwitchContext);
  ```
- 返回值未检查：队列满（32）时 fault 信息被丢弃，但 `g_vm_in_pagefault` 已置 `true` 且无处理者 → 标志残留 + 故障任务未挂起（返回 ISR 后重试同一条指令 → 再次 fault，形成 fault storm，直到队列腾空；期间 LLIRQ 一直让路）。
- 与 OP-005a 的"静默丢"同类模式：**丢弃必须可见**。

### S8（中）跨上下文标志非 volatile

- `OSLoader/LowLevelAPI/llapi.c:38` `bool g_vm_in_pagefault = false;`：ISR 写（`vectors.c:300/334`）、任务读（`llapi.c:236`）、任务写（`vmMgr.c` 5 处）。
- `llapi.c:233-240` 的 `do/while` 中虽有 `vTaskDelay(2)` 函数调用（实践中往往迫使重读），但语言层面无保证；`vmMgr.c` 已用 `-Os` 优化，属"靠运气正确"。

### 汇总

| 出口 | 位置 | 当前行为 | 是否 panic | 是否清标志 | 是否 resume |
| :--- | :--- | :--- | :--: | :--: | :--: |
| E1 DFLPT 重载成功 | `vmMgr.c:684-687` | resume + continue | 否 | **否** | 是 |
| E2 非法地址 | `vmMgr.c:690-699` | panic + continue | 是 | **否** | 否 |
| E3 ZRAM OOM/SWAP | `vmMgr.c:742-753` | panic + break | 是 | **否** | 否 |
| E4 未知 map 分区 | `vmMgr.c:830-834` | printf + break | 否 | **否** | **否** |
| E5 未知 map | `vmMgr.c:925` | panic + break | 是 | **否** | 否 |
| E6 cache 查找失败 | `vmMgr.c:953-955` | printf | 否 | **否** | **否** |
| E7 未知 FSR | `vmMgr.c:992-995` | VM_ERR + break | 否 | **否** | **否** |
| E8 ISR 队满 | `vectors.c:301/335` | 静默丢弃 | 否 | **否** | 不适用 |
| （成功） | `vmMgr.c:736/826/918/952/979` | resume + 清标志 | 否 | 是 | 是 |

---

## 4. 最小化修改方案

原则：**不动缺页装填/映射逻辑**，只做三件事——(a) 单点收口标志生命周期；(b) 每个出口给出明确决策（resume 或 panic）；(c) 加计数使残留可见。全部改动限定 4 个文件，单 commit。

### M1 引入统一收口（`OSLoader/VmMgr/vmMgr.c`，新增 static 辅助）

```c
/* OP-006: single exit point for the page-fault critical section. */
static inline void pagefault_end(void) {
    g_vm_in_pagefault = false;
}

static inline void pagefault_fail(pageFaultInfo_t *info, char *res) {
    g_pagefault_panic_cnt++;
    taskAccessFaultAddr(info, res);
    g_vm_in_pagefault = false;
}
```

- `pagefault_end()` 用于成功/恢复路径，**替换现有 5 处手写 `g_vm_in_pagefault = false;`**（`:736/826/918/952/979`）。
- `pagefault_fail()` 用于"无法恢复"路径：先计数、再 panic、最后清标志（panic 后 LLIRQ 已被挂起，清零只为语义一致）。
- 注意声明顺序：`taskAccessFaultAddr` 定义在 `:160`，辅助函数放在其后、`vmMgr_task`（`:672`）之前。

### M2 补齐 4 个"静默残留"出口

| 出口 | 改动 |
| :--- | :--- |
| E1 `:684-687` | `vTaskResume(...); pagefault_end(); continue;` |
| E4 `:830-834` | `default:` 改为 `pagefault_fail(&currentFault, "Unknown Map Part."); break;` |
| E6 `:953-955` | `else { pagefault_fail(&currentFault, "VRAM Cache Miss."); }`（去掉裸 `printf`） |
| E7 `:992-995` | `default:` 改为 `pagefault_fail(&currentFault, "Unknown Task Fault Reason."); break;` |

- panic 类出口 E2/E3/E5：把 `taskAccessFaultAddr(...)` 统一替换为 `pagefault_fail(...)`（保持原 `res` 文案不变：`"Area is not mapped."`/`"ZRAM OUT OF MEMORY"`/`"SWAP NOT ENABLE"`/`"Unknown Map."`），从而获得 `g_pagefault_panic_cnt` 计数。

### M3 ISR 侧队满可见（`OSLoader/vectors.c`）

DAB `:299-305`、PAB `:330-338` 两处改为：

```c
    g_vm_in_pagefault = true;
    if (xQueueSendFromISR(PageFaultQueue, &FaultInfo, &SwitchContext) != pdTRUE) {
        g_pagefault_drop_cnt++;        /* OP-006: queue full must be visible */
        g_vm_in_pagefault = false;     /* let LLIRQ proceed; faulting task will re-fault */
    }
```

- 不引入 ISR 内 panic（`VM_Unconscious` 会画屏/挂任务，不适合 ISR 上下文，**待验证**）。
- 语义：丢弃后故障任务返回原指令重试，队列腾空后下一次投递成功；期间 LLIRQ 不被永久阻塞。
- 备选（D3-B）：`PageFaultQueue` 深度 32→64（RAM +约 512 B），降低丢弃概率；二者可叠加。

### M4 计数器定义与观测

- `OSLoader/VmMgr/vmMgr.c`（紧随 `:132-133` 现有 `g_page_vram_fault_cnt/g_page_vrom_fault_cnt`）新增：
  ```c
  uint32_t g_pagefault_enter_cnt = 0;   /* faults dequeued by vmMgr_task */
  uint32_t g_pagefault_panic_cnt = 0;   /* exits that ended in VM_Unconscious */
  uint32_t g_pagefault_drop_cnt  = 0;   /* ISR queue-full drops */
  uint32_t g_pagefault_stuck_cnt = 0;   /* expected 0 after OP-006 (regression hook) */
  ```
  `g_pagefault_enter_cnt++` 放在 `:678` 之后（每次 `vTaskSuspend` 后）；`g_pagefault_stuck_cnt` 不在正常路径自增——它由 §7 的 TEMP 注入验证使用（或留作外部置位），也可省略，若省略则从设计移除（D4）。
- `OSLoader/start.c:98-113` 的 `OS Loader Info` 段（`printf` 群，现有 `:99-100` VRAM/VROM PageFault、`:108` Flash IO_Timeouts、`:109-110` SWI Queue）追加：
  ```c
  printf("PageFault Entries:%lu\n", g_pagefault_enter_cnt);
  printf("PageFault Panics:%lu\n",  g_pagefault_panic_cnt);
  printf("PageFault Drops:%lu\n",   g_pagefault_drop_cnt);
  ```
  （`start.c:66-67` 已有 `extern uint32_t g_page_*` 先例，按同风格加 3 行 extern。）
- 这样 EMU-02 的串口断言可直接检查 `PageFault Drops:0` / `PageFault Panics:0`（正常路径），无需新工具。

### M5 `volatile` 修正（`llapi.c:38` + 两处 extern）

```c
volatile bool g_vm_in_pagefault = false;           /* llapi.c:38 */
extern volatile bool g_vm_in_pagefault;            /* vectors.c:53, vmMgr.c:135 */
```

- 三处必须同步改类型，否则编译不过（`extern` 与定义不一致）。

### 不做的事（明确边界）

- 不改 `vmMgr_task` 的装填/映射/压缩/换页逻辑（`vmMgr.c:701-991` 主体）；
- 不改 `PageFaultQueue` 深度（M3 备选 B 另议）；
- 不修 `#else` 死码分支（`:921`、`:983`，见 D5）；
- 不改 `VM_Unconscious` 面板（OP-004 已完成）；
- 不引入事件组/计数器替代 `bool`（D1 备选 B，单独评估）。

---

## 5. 决策点（需用户批准）

- **D1 收口机制**：A（推荐）`pagefault_end()` 内联 + `volatile bool`，最小改动、语义与现状一致；B 用 `volatile uint32_t pending` 计数替代 `bool`（更严谨地处理"多 fault 排队时提前清标志"，但改动面扩大到 `llapi.c` 等待条件与 ISR 原子性）。**建议 A**，B 留作后续（若 §8-V3 证实多 fault 并发有实际风险）。
- **D2 panic 策略**：E4/E6/E7 由"静默永挂"改为 panic（可见、可维护），E1 保持 resume 并清标志。**建议全部按 §4 M2 执行**——静默永挂没有可恢复性，且与"可观测性"目标冲突。
- **D3 队满**：A（推荐）计数 + 清标志 + 让任务重试；B 扩容队列；A+B 亦可。**建议 A**（不增加 RAM）。
- **D4 `stuck` 计数**：是否保留 `g_pagefault_stuck_cnt`（仅用于 TEMP 注入验证的可观测钩子，正常路径恒 0）。**建议保留**（成本 1 个 uint32 + 无运行时开销），便于 §7 验证。
- **D5 死码分支**：是否同步修改 `#else` 分支（`:921`/`:983`）。**建议不改**（无编译/无验证路径，违反"最小化"）。

---

## 6. 预期收益（估算/实测）

| 指标 | 改动前 | 改动后 | 标注 |
| :--- | :--- | :--- | :--- |
| E1 路径触发后的虚拟中断 | 永久停摆（LLIRQ 等待循环不退出） | 正常恢复 | **估算**（基于控制流静态分析；需 §7 注入实测） |
| E4/E6/E7 出口 | 任务永挂 + 标志残留，无日志 | panic 面板 + 计数，可定位 | 估算 |
| ISR 队满 | 静默丢，标志残留 | 计数可见，LLIRQ 不阻塞 | 估算 |
| 正常运行期开销 | — | 每次 fault 多 1 次 store + 1 个分支（估算 <10 cycles）；每 32 次 fault 多一次 ISR 分支 | **估算**，fault 频率由 EMU 实测（`VRAM/VROM PageFault` 计数）对照 |
| ROM/RAM | — | ROM +约 150-250 B（4 个 printf + 辅助函数）；RAM +12 B（3 个计数器） | 实施后 `size` 实测对照 |

注意：**正常路径无功能收益**——收益全部在异常路径（"永久冻结"→"恢复或可见 panic"）。这符合 OP-006 的定性（正确性 + 可观测性），A/B 门禁按"正确性修复"口径执行（编译零新增 warning + 注入验证 + 边界无崩溃），不要求性能提升。

---

## 7. A/B 验证方法

### C1 构建门禁

- clean build（`out/emu02/emu02.ps1` 会执行构建并记录）：**0 error / ≤9 warning**（基线 9 条 KhiCAS `-Wregister`）；`rom.bin`/`OSLoader.sb`/`ExistOS.sys` 尺寸对照；`rom.elf` 的 bss 变化（预期 +12 B 级）。

### C2 正常路径回归（EMU-02）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File D:\github\HP39GLL\out\emu02\emu02.ps1 -Seconds 120 -Tag op006-verify
```

- 断言：`Booting...`/`System Booting...`/`SYSTEM STATUS`/`Virtual Memory Enable.` ≥1；`System Panic`/`MTD Waiting Timeout`/`psense compare ERROR` = 0；
- 新观测：串口出现 `PageFault Entries:N`、`PageFault Panics:0`、`PageFault Drops:0`；`VRAM/VROM PageFault` 数量与改动前同量级（对照 `out/emu02/runs/selftest-withbuild/serial.log`）。

### C3 异常路径注入（TEMP，验证后必须还原）

目的：证明"E1 残留确实导致 LLIRQ 停摆"，以及修复后不再停摆。

1. 临时在 `vmMgr.c:684-687` 的 E1 分支**移除** `pagefault_end()`（还原缺陷），构建并 EMU-02 运行；在 `llapi.c:233-240` 等待循环内临时计数/打印"IRQ wait rounds"，观察是否持续增长且 `SYSTEM STATUS` 后的中断不再投递（或直接观察 guest 时间/键无响应）。
2. 恢复 M2 后重跑：`PageFault Drops/Panics` 正常、LLIRQ 恢复投递、无 panic。
3. 临时把 `PageFaultQueue` 深度改为 1 并构造连续 fault（或在 ISR 注入失败）验证 M3: `PageFault Drops` 递增且系统不冻结。
4. 验证完成后：`grep TEMP`/`grep OP006_INJECT` 必须为 0，重建产物尺寸回到干净构建值（AGENTS §2.5 临时诊断零残留）。

### C4 边界与交叉审查

- ISR 并发：`g_pagefault_drop_cnt++` 在 ISR 中单写者（仅两个 fault 入口、同核、IRQ 关闭），任务侧只读 → 无需原子（**但需在结论中注明"单核单写者"前提**）。
- `pagefault_fail()` 在 `vmMgr_task` 上下文调用 `VM_Unconscious`（内部 `vTaskSuspend(NULL?)`/画屏/挂 LLIRQ）——确认与现有 `taskAccessFaultAddr` 的调用上下文完全一致（现网已是这样，无变化）。
- `volatile` 对 `-Os` 的影响：仅影响该标志的读写，不改热路径其它变量。
- 栈/堆：无新增局部大对象（辅助函数无栈开销）。

---

## 8. 待验证项

- **V1（关键）**：`reload_DFLPT_seg() == 2`（`vmMgr.c:684`）的实际触发频率。若 MPTE 软件表（`mmu.c:212-222/264` 填充）在运行期经常命中，则 E1 残留是历史性冻结根因；若几乎不命中，本点属"潜在"缺陷。验证：在 E1 分支加 TEMP 计数跑 EMU-02 120 s。
- **V2**：`xQueueSendFromISR` 队满概率（32 深度，两入口）；M3 的"重试"语义是否会在极端场景形成长时间 fault storm。
- **V3**：多个任务同时 fault 时，`bool` 语义是否会把"仍有排队 fault"误判为"处理完毕"（D1-B 的动机）。
- **V4**：E4/E6/E7 由静默改为 panic 是否与批 3（tick/堆/错误策略）语义冲突——当前无批 3 实现，按 OP-004 既有 panic 面板为准。
- **V5**：`VM_Unconscious` 全流程是否会返回（`start.c:324-...` 末尾未逐行确认；若其内部 `for(;;)` 或 `vTaskSuspend(NULL)`，则 `pagefault_fail` 里的 `g_vm_in_pagefault = false` 为不可达，仅作防御）。
- **V6**：死码分支（`#else`）是否可能在其它配置（`VMRAM_USE_FTL=0`）下被启用——本设计不改，登记缺口。

---

## 9. 回滚方案

- 单 commit：`vm: unify page-fault exit handling and make IRQ stalls observable (OP-006)`，改动 4 文件：`OSLoader/VmMgr/vmMgr.c`、`OSLoader/vectors.c`、`OSLoader/LowLevelAPI/llapi.c`、`OSLoader/start.c`。
- 回滚：`git revert <sha>`；或文件级 `git checkout <sha>^ -- OSLoader/VmMgr/vmMgr.c OSLoader/vectors.c OSLoader/LowLevelAPI/llapi.c OSLoader/start.c`。
- 风险低：不涉及持久化数据格式、不改配置/链接脚本、不改映射逻辑；panic 策略变化是本设计唯一的行为语义变化（D2 已单列）。

---

## 10. 提交边界

| 内容 | 文件 | 说明 |
| :--- | :--- | :--- |
| 标志收口 + 出口决策 + 计数 | `OSLoader/VmMgr/vmMgr.c` | 主体 |
| ISR 队满可见 | `OSLoader/vectors.c` | 两处 ISR |
| `volatile` 定义 | `OSLoader/LowLevelAPI/llapi.c` | 1 行 |
| 计数观测输出 | `OSLoader/start.c` | `OS Loader Info` 段 3 行 + extern |

不涉及：`System/`、`Script/`、`CMakeLists.txt`、模拟器（EMU-02 脚本在仓库外，不提交）；不新增/删除文件。

---

## 11. 实施记录（阶段 4，2026-11-28）

**Commit**：`84c93da` `vm: unify page-fault exit handling and make IRQ stalls observable (OP-006)`
**改动量**：4 files **+53/−19**（`vmMgr.c` 32/13、`vectors.c` 14/5、`start.c` 6/0、`llapi.c` 1/1）；`git ls-files --eol` 全 `i/lf w/crlf`，无整文件行级 diff。

### 11.1 缺陷 → 补丁映射

| 编号 | 缺陷 | 补丁（当前源码位置） |
| :--- | :--- | :--- |
| S1 | `g_vm_in_pagefault` 非 `volatile`，ISR 置位/任务清零跨上下文无同步 | `llapi.c:41` `volatile bool`；`vectors.c:53`、`vmMgr.c:141` extern 同步 |
| S2 | E1（DFLPT 段重载成功，唯一"resume 且不清零"的非 panic 出口）残留标志 | E1 分支末尾补 `pagefault_end()` |
| S3 | E2/E3/E5 各自手写 panic、无统一收口 | 统一改 `pagefault_fail()`（内部 `g_pagefault_panic_cnt++` → `taskAccessFaultAddr()` → 清标志） |
| S4 | E4/E6/E7 仅 printf 后**永久挂起**且无标志清除 | 改 `pagefault_fail("Unknown Map Part." / "VRAM Cache Miss." / "Unknown Task Fault Reason.")` |
| S5 | ISR 队满静默丢，标志永久为真 | `vectors.c` DAB/PAB 两处检查 `xQueueSendFromISR() != pdTRUE` → `g_pagefault_drop_cnt++` + 清标志 |
| S6 | 5 处手写 `g_vm_in_pagefault = false` 分散 | 全部替换为 `pagefault_end()` |
| S7 | 无任何运行时可见性 | `g_pagefault_enter_cnt/panic_cnt/drop_cnt/stuck_cnt` + `start.c` `OS Loader Info` 段 3 行（`Entries/Panics/Drops`） |

### 11.2 构建门禁（clean build，手工 recipe）

- `cfg=0 build=0`，**0 error / 9 warning**（与基线同 9 条 KhiCAS `-Wregister`，零新增），11 s。
- `rom.bin` 93,336 → **93,580 B（+244）**；`OSLoader.sb` 93,568 → 93,808 B；`System/ExistOS.sys` 5,274,932 B 不变。
- `rom.elf`：text 91,198 → **91,440**、data 2,104、bss 390,888 → **390,644（−244）**、dec 484,190 → **484,188**（SRAM 余 **40,100 B**）。

### 11.3 A/B（EMU-02，同 fixture、同 120 s 窗口）

| 组 | loader / system | 串口行 | Booting | SysBooting | STATUS | VM Enable | panic / timeout / psense |
| :--- | :--- | --: | --: | --: | --: | --: | :--- |
| A 新构建 `84c93da` | rom 93,580 / sys 5,274,932 | 95 | 2 | 1 | 1 | 1 | 0 / 0 / 0 |
| B 基线 `3201337`（临时 worktree） | rom 93,320 / sys 5,274,908 | 93 | 2 | 1 | 1 | 1 | 0 / 0 / 0 |

两臂尾部停在同一条 guest 打印（`Core Temp` 块），**95 vs 93 行判定为无回归**（早先"95 行疑似停摆"经此 A/B 排除）。证据：`out/emu02/runs/op006-ab/`（`serial.log` / `serial-baseline.log` / `result.json`）、`out/emu02/runs/op006-final/serial.log`。

**观测限制（待验证）**：`printTaskList()` 由 `vTask1` 每 ~30 s 调用一次（`start.c:133-145`：`check_frequency()` 内含 1 s `vTaskDelay`，30 次后打印），在 guest 满载的 EMU-02 窗口内该任务未被调度到，240 s 运行（103 行）仍无 `OS Loader Info` 块 ⇒ **新增计数器在正常路径上未被采样**。

### 11.4 TEMP 机制注入（已还原，`TEMP` 残留 0）

- 注入：`llapi.c` `LLIRQ_task()` 取队列后无条件 `g_vm_in_pagefault = true;`（模拟任一出口残留）。
- 结果（100 s）：串口 **205 行**，guest 失去全部虚拟中断、停在早期初始化；loader 侧 `OS Loader Info` 块出现，`PageFault Entries:554` / `Panics:0` / `Drops:0`，`System Panic` 标记 0。
- 还原：`git checkout-index -f -- OSLoader/LowLevelAPI/llapi.c` → `TEMP` 计数 0 → 重建（rom 93,580 B）→ 90 s 复跑 **86 行、STATUS=1、Info=0**，判据签名恢复。
- 结论：**标志残留 ⇒ 虚拟中断永久停摆（guest 冻结）** 的因果链被直接证实；但 E1 本身（`reload_DFLPT_seg()==2`）无法从镜像外部构造，仍属 V1 待真机/专项验证（未伪造为"E1 复现"）。

### 11.5 回归与回滚

- 最终 clean build 后再跑 EMU-02 120 s：**PASS**（标记全中、panic/timeout/psense 全 0、95 行），`result.json` 见 `out/emu02/runs/op006-final/`。
- 回滚：`git revert 84c93da`（单 commit、4 文件，无持久化/配置/链接脚本影响）。
- 遗留待验证：V1（E1 触发频率）、V2（队满概率/fault storm）、V3（多任务并发 `bool` 语义）、V5（`VM_Unconscious` 是否返回）、§11.3 的计数器采样限制。
- 顺带发现（工具链，非本 OP）：EMU-02 `build` 模式在 PS 5.1 下会把 cmake 的 gcc stderr 首行当 `NativeCommandError`，配合 `$ErrorActionPreference='Stop'` 产生假失败（产物其实已生成）；已记入 `audit/05-emu02-harness.md`，本次用「手工 clean build + `-SkipBuild`」绕行。

### 11.6 计数器采样通道（OP-006b follow-up，2026-11-28）

**动机**：§11.3 暴露的观测限制——`printTaskList()`（`vTask1`，"Status Print"，`start.c:133-145`）在 guest 满载的 EMU-02 窗口内**不稳定被调度**（同一镜像多次运行：95/103 行无 `OS Loader Info`，偶发 237/369 行才有），使新增计数器无法作为确定性门禁。

**补丁**：`OSLoader/start.c` +3 行（**commit `ff9408e`** `obs: sample page-fault and queue counters from the battery monitor (OP-006b)`，1 file +3/−0）：
- `start.c:73` 追加 `extern uint32_t g_mtd_timeout_cnt;`（与既有 `start.c:66-72` extern 块同处）。
- `start.c` `vBatteryMon()` 周期打印块（`if (t % 3 == 0)`，`start.c:915-935`）在 `Power Speed` 之后追加两行：
  - `PF Stats: E:<entries> P:<panics> D:<drops>`
  - `Queue Stats: SWI MaxDepth:<n> Drops:<n> IO_Timeouts:<n>`
- 理由：`vBatteryMon` 与 `vTask1` 同优先级（`configMAX_PRIORITIES - 1`，`start.c:1051`）但**每 3 秒必打印 Batt/VDDIO/VDD5V/CoreTemp**，在既有全部 EMU-02/EMU-01 运行中 100% 出现 → 作为采样通道可靠。

**门禁与实测**：
- clean build：`cfg=0 build=0`，**0 error / 9 warning**（同基线），7 s；`rom.bin` 93,580 → **93,760 B（+180）**、`OSLoader.sb` 93,984 B、`ExistOS.sys` 5,274,932 B 不变。
- EMU-02 带 build 模式（build 段修复后）`-Seconds 120 -Tag op006b-counters`：**PASS**、串口 **369 行**、`Booting...`2 / `System Booting...`1 / `SYSTEM STATUS`6 / VMEnable 1、panic·timeout·psense 全 0；`PF Stats` 采样 **24 次**、`Queue Stats` 24 次、`OS Loader Info` 2 次。
- 计数一致性：`PF Stats` 从 `E:0` 递增到 `E:573`（guest 启动后首次采到 573，与同期 `OS Loader Info` 的 `PageFault Entries:573` 一致），`P:0`、`D:0` → 正常路径无 panic/drop。
- 证据：`out/emu02/runs/op006b-counters/{serial.log,result.json}`、`out/phase4/build-op006b-clean.log`。

**回滚**：`git revert ff9408e`（单 commit、单文件 3 行，纯观测输出，无行为语义）。

### 11.7 PR 前评审清理（D4 最终落点）

设计 §11 D4 曾建议「保留 `g_pagefault_stuck_cnt`」作为 TEMP 注入验证钩子（§7 允许省略，省略则从设计移除）。实施后发现该变量**没有任何自增点、也没有输出**：

- `git grep -n g_pagefault_stuck_cnt` 在 `OSLoader/`、`System/` 下仅命中**声明本身**（`vmMgr.c:136`）；
- §7 的 TEMP 机制注入验证实际使用 `g_pagefault_enter_cnt`（`PF Stats: E:…`）与「guest 虚拟中断停摆」判定，无需该变量。

因此 PR 前按「省略」分支处理：**删除该 1 行声明**（commit `vm: drop unused g_pagefault_stuck_cnt counter (OP-006 review cleanup)`，1 file / −1 行），D4 记为「不保留」。此改动不改变任何行为路径，`PageFault Entries/Panics/Drops` 三个输出与 §11.6 采样通道不受影响。
