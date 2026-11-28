# OSLoader 核心：启动链、异常/SWI 边界与虚拟内存（批次 1 审计报告）

- **仓库 / 基线**：`D:\github\HP39GLL\ExistOS-For-HP39GII`，分支 `upstream/build-125`，HEAD=`af6233575451e3a6420320223734e35674069d54`（纯净上游）
- **批次范围**：`audit/coverage.md` 批次 1 —— **T1 41 文件 / 6,564 行（100% 逐行读毕）** + **T2 9 文件 / 12,262 行（结构化读毕，回调用点核对）**
- **审计性质**：**只读静态审计**。本批未构建、未运行模拟器、未反汇编、未读取 `git` 历史 / 其它分支 / `out/` / `audit/` 既有报告（零复用）。
- **数据来源分工**：两个独立只读审计流（启动/SWI 链；虚拟内存/MMU）+ 合并者逐条抽检。文中标记：
  - `✔` = 合并者本次已直接核对到该源码行；
  - `○` = 子审计给出的行号（可复核，合并者未逐行重读）；
  - **待验证** = 需构建产物 / 模拟器实测 / 数据手册 / 跨模块源码才能定性。
- **基线引用**：构建产物与内存数值引用 `audit/00-baseline.md`（`OSLoader rom.elf dec=484,189 B`、512 KiB SRAM、`text 90,873 / data 2,104 / bss 391,212`）；凡由此推导的数值均标「推算」。

---

## 0. 结论摘要（先读这里）

1. **上电链完全闭合且自洽**：SB 镜像 `load > 0x0000; jump 0x0000`（`Script/build_fw.bd:26,30`）→ `.init` 向量表（`OSLoader/boot/core/boot_manager.c:24-51`）→ `_boot`（关中断/建 6 模式栈/关 MMU+D-Cache/清 BSS，`:70-114`）→ `b _startup`（`:113`）→ `start.c:1000` → 13 个任务 → `vTaskStartScheduler()`（`start.c:1035`）。✔
2. **整个启动期运行在 MMU off / D-Cache off 环境**（`boot_manager.c:100-103`）；虚拟地址空间（VROM/VRAM/SYS_ROM）由 VmMgr 之后建表（`mmu.c:475-551`），分层自洽。✔
3. **异常上下文方案是本模块最强的设计**：统一 18 字帧 `{nesting,SPSR,R0-R15}`（`vectors.c:33-46`）↔ TCB 内固定帧区 ↔ `portRESTORE_CONTEXT` 的 `SUBS PC,LR,#4`（`portmacro.h:83-115`）；逐向量 ±4 调整全部匹配，未发现错位。✔（帧布局）/ ○（port 侧细节）
4. **SWI 契约两侧一致**：快/慢/SYS 三段编号（`llapi_code.h:7-101`），`swi imm` + `bx lr`、返回 R0、第 5 参走 `[sp]`；18 个快号全覆盖。✔（Loader 侧）/ ○（System 侧）
5. **发现 3 处高危"静默失效"类缺陷**（详见 §5）：① 缺页标志 `g_vm_in_pagefault` 在 4 类出口不清零 → VM 中断可长期停摆（`vmMgr.c:683-699,925,953-955,992-996`）；② 慢速 SWI 队列满即静默丢调用（`llapi.c:279`、`vectors.c:207-209`）；③ `vmMgr_checkAddressValid` 对 `<512KB` 无条件放行且忽略 `perm` → guest 可越权读写 loader RAM（`vmMgr.c:529-532`）。
6. **ZRAM 压缩页存在设计级 OOM 风险**：容量按 3:1 硬编码（`SystemConfig.h:52`），无"不可压缩直存/回退"分支，OOM 直接杀 guest（`vmMgr.c:365-392,742-753`）；按 LZO 最坏 ~1.13 KB/页估算约 **80 页**即耗尽（guest 有 200 页）。✔（代码路径）/ 计算（估算）
7. **两处前提修正**（相对任务书措辞）：`boot_manager` **不是**引导状态机（仅向量表+复位初始化，真决策在 `start.c:159-283`）；`boot/services` **无注册机制**（仅 `xTaskCreate` 顺序+优先级，`start.c:1009-1028`）。✔
8. **合并修正**：① 子审计中"`LLAPI_init` 早于 `pSysTask` 创建导致 NULL"为**误报**（所有 `xTaskCreate` 先于 `vTaskStartScheduler`，`start.c:1009-1035`）；② VmMgr 静态占用求和修正为 **364,028 B ≈ 355.5 KiB（69.4% SRAM）**（子审计草稿漏计 compress/comp_wrk 两个缓冲）；③ `services.h` 为 UTF-8 中文注释（非 GBK）。

---

## 1. 模块职责与关键文件 / 核心函数

### 1.1 启动与入口（ASM 级）

| 文件 | 关键符号/函数 | 作用 | 行号 |
| :--- | :--- | :--- | :--- |
| `Script/ldr_ld.script` | `ENTRY(_init)`；`.init.text : AT(0x0000)`；`__HEAP_START` | 链接入口；`.init` 固定在 0（向量表）；堆起点= BSS 末尾 | `:3`、`:7-10`、`:54` |
| `Script/build_fw.bd` | `load … > 0x0000` / `jump 0x0000` | SB 段加载地址与跳转 | `:26,30` |
| `boot/core/boot_manager.c` | `_init`（naked，`.init` 段） | 生成 ARM 8 槽向量表（含 `bootTimes`) | `:24-51` |
| 同上 | `_boot`（naked） | 关 IRQ/FIQ → 6 模式栈 → 关 MMU/D-Cache → 清 BSS → `b _startup` | `:70-114` |
| 同上 | `switch_mode` / `set_stack` | 改 CPSR 模式 / 设当前模式 SP | `:53-68` |
| `boot/core/boot_manager.h` | 6 个栈地址 `#ifndef` 兜底 | **全部兜底为 `0x0080000`**（危险，见 §5-M6） | `:11-33` |

### 1.2 启动主体、任务与服务层

| 文件 | 关键函数 | 作用 | 行号 |
| :--- | :--- | :--- | :--- |
| `start.c` | `_startup` | `printf`→`boardInit`→13×`xTaskCreate`→`vTaskStartScheduler` | `:1000-1040` |
| 同上 | `System(void*)` | 引导决策（魔术字校验/F2 MSC/F3 中断）+ 交 CPU 给 System | `:159-283` |
| 同上 | `VMSuspend` / `VMResume` / `VM_Unconscious` | 挂起/恢复/panic 显示 | `:286-316` / `:318-376` |
| 同上 | `parseCDCCommand` / `tud_cdc_*_cb` | EDB 维护命令通道 / CDC 回调 | `:392-512` / `:516-603` |
| 同上 | `vMainThread_thumb_entry` / `capt_ON_Key` / `waitIRQ` | 维护菜单 / 组合键 / idle WFI | `:609-779` / `:785-835` / `:981-997` |
| `stub.c` | `_sbrk` / `xPortGetFreeHeapSize` / `_write_r` | newlib 堆（`__HEAP_START..HEAP_END`，越界复位）/ 日志环形缓冲 | `:59-79` / `:175-195` |
| `msc_disk.c` | 3 张伪 FAT12 表 + 6 个 MSC 回调 + `MscSetCmd` | EDB/SYS_DATA 双用途 U 盘 | `:39-167` / `:173-442` |
| `stmp37xxNandConf.c` | `mkNCB/mkDBBT/mkLDLB/RestoreLDLB2/mkSTMPNandStructure` | NAND 引导结构（NCB/LDLB/DBBT + LDLB2 冗余） | `:28-203` |
| `boot/services/*`（7 个 .c + `services.h`） | `vMTDSvc/vFTLSvc/vDispSvc/vKeysSvc/vVMMgrSvc/vLLAPISvc/vTaskTinyUSB` | 每任务"init + 死循环 task"外壳 | 各 `:5-15` |
| `HAL/board_up.c` | `boardInit` | 8 步板级初始化 | `:55-82` |
| `HAL/interrupt_up.c` | `up_isr` / `IRQInit` | ICOLL 向量分发（TIMER/USB/GPMI/ECC/LCDIF/LRADC/PWR/DAC） | `:39-154` / `:156-158` |
| `HAL/Hardware/stmp_irqController.c` | `portIRQCtrlInit` / `portEnableIRQ` / `portAckIRQ` | ICOLL 软复位/BY4/NO_NESTING/优先级使能/应答 | `:9-31` / `:131-141` / `:123-129` |
| `HAL/clkctrl_up.c` | `CLKCtrlInit`；`setCoreFreq` 为空函数 | 时钟胶水 | `:5-14` |

### 1.3 异常 / SWI / 虚拟化边界

| 文件 | 关键函数 | 作用 | 行号 |
| :--- | :--- | :--- | :--- |
| `vectors.c` | `SAVE_CONTEXT()` | 异常栈构造 18 字帧 → memcpy 进 TCB 帧 → 推进帧指针 → 回写任务 SP | `:33-46` |
| 同上 | `arm_vector_swi` / `arm_do_swi` | SWI 入口与分发（快 `0xEF` 就地处理 / `0xEE|0xAC|0x00` 入队 / 其它 yield） | `:214-224` / `:83-212` |
| 同上 | `arm_vector_irq` | IRQ 入口 → `up_isr` | `:228-236` |
| 同上 | `arm_vector_und` / `arm_vector_dab` / `arm_vector_pab` / `arm_vector_fiq` | 异常处理（UND panic；DAB/PAB 入 PageFaultQueue；FIQ 死循环） | `:240-257` / `:303-313` / `:336-344` / `:346-361` |
| `LowLevelAPI/llapi.c` | `LLAPI_init` | 建 `LLAPI_Queue(8)`、`LLIRQ_Queue(32)`、10 ms 虚拟 tick 定时器 | `:277-282` |
| 同上 | `LLAPI_Task_thumb_entry` | 慢速 SWI 服务循环：挂起调用者 → 分发 → 回写 R0 → 恢复 | `:289-638` |
| 同上 | `vm_save_context` / `vm_load_context` / `vm_jump_irq` / `vm_jump_svc` / `vm_set_irq_num` | 17 字上下文存取、伪造 IRQ/SVC 入口、入参注入 | `:51-138` |
| 同上 | `LLIRQ_task` / `tickTimer` / `LLIRQ_enable` | 虚拟中断投递（`vTaskDelay(2)` 轮询）/ 定时器投递 / 开关 | `:207-257` / `:140-150` / `:259-263` |
| `llapi_code.h` | SWI 号表 | `0xEF00` 快 / `0xEE00` 慢 / `0xAC00` SYS；`LL_IRQ_*` 0..3 | `:7-101` |

### 1.4 虚拟内存 / MMU / 压缩页

| 文件 | 关键函数 | 作用 | 行号 |
| :--- | :--- | :--- | :--- |
| `VmMgr/mmu.c` | `mmu_init` | L1/L2 页表、域权限、`mmu_set_rs(2)`、使能 MMU | `:475-551` |
| 同上 | `SetL1PTE` / `mmu_map_page` / `mmu_unmap_page` / `reload_DFLPT_seg` | 页表项维护、页映射/解映射、硬件 DFLPT 段重载 | `:200-269` / `:362-430` / `:311-360` / `:450-471` |
| 同上 | `mmu_set_rs` / `mmu_SetDomainPermCheck` / `mmu_enable` | CP15 控制（R/S 位、域、TTBR+使能） | `:144-150` / `:152-168` / `:170-186` |
| 同上 | cache/TLB 维护族 | `clean/invalidate/drain`（32B 行步进） | `:62-142` |
| `VmMgr/vmMgr.c` | `vmMgr_init` / `vmMgr_task` | 初始化（页队列/ZRAM/MMU/分区表）/ 缺页服务主循环 | `:1001-1061` / `:672-999` |
| 同上 | `save_cache_page` | 脏 VRAM 页写回（LZO 压缩→TLSF 池 / FTL RMW） | `:338-453` |
| 同上 | `vmMgr_ReleaseAllPage` | 清零页池 + 逐页 unmap（9,216 次） | `:576-629` |
| 同上 | `vmMgr_checkAddressValid` | 地址/权限校验（**低 512KB 直接放行**） | `:529-546` |
| 同上 | `taskAccessFaultAddr` / `zram_info` | 故障分类 panic / 压缩池统计 | `:160-200` / `:235-245` |
| 同上 | LRU 族（`*_page_and_move_to_tail` / `search_*_by_vaddr`） | VROM 160 / VRAM 40 双 LRU（线性查找） | `:247-328` |
| `VmMgr/vmMgr.h` | `PERM_*` / `FSR_*` / `pageFaultInfo_t` | 权限与故障语义、队列元素（16 B） | `:20-39` |
| `VmMgr/mapList.{c,h}` | `MapList_t` / `MAP_PART_*` | 分区描述表（**实现已内联进 vmMgr.c，本文件仅剩注释**） | `mapList.h:5-18`、`mapList.c:10-33` |
| `VmMgr/tlsf/{tlsf.c,tlsf.h,target.h}` | `init_memory_pool` / `tlsf_realloc` / `get_used_size` | 92 KB ZRAM 池分配器（TLSF 2.4.6，`TLSF_USE_LOCKS=0`） | `tlsf.c:457-501`、`:660-678`、`:583-591` |
| `VmMgr/minilzo.c` | `lzo1x_1_compress` / `lzo1x_decompress` | 压缩后端（生效）；`minilzo.c:5214-5278` / `:5397-5823` | ○（结构化） |
| `VmMgr/quicklz.c` | `qlz_compress` / `qlz_decompress` | 备选后端（`ADD_LIBRARY` 但**未链接**） | `quicklz.c:731,811`；`OSLoader/CMakeLists.txt:84` |

---

## 2. 数据流与控制流

### 2.1 上电/复位 → C 入口（✔）

```
STMP3770 片内 ROM
  └ SB: load rom.bin > 0x0000 ; jump 0x0000        Script/build_fw.bd:26,30
      └ 0x0000 = .init（ENTRY(_init)，ldr_ld.script:3,7-10）
          8 槽向量：reset→_boot, und→arm_vector_und, swi→arm_vector_swi,
                    pab/dab→arm_vector_*, irq→arm_vector_irq, fiq→arm_vector_fiq
                                                  boot_manager.c:28-43
          └ _boot: CPSR|=0xC0(关IRQ/FIQ)；SP=0x0080000；
                   switch_mode+set_stack ×6（ABT/UND/FIQ/IRQ/SYS/SVC，栈顶见 §3.1）；
                   bic c1 的 bit13(高向量)/bit2(D-Cache)/bit0(MMU)；清 .bss；
                   bootTimes++；b _startup                       boot_manager.c:70-113
                └ _startup: printf → boardInit()（CLK/UART/IRQ/MTD/Display/Key/RTC）
                             → 13×xTaskCreate → vTaskStartScheduler
                                                  start.c:1000-1035；board_up.c:55-82
```

- 执行环境：复位→`_startup` 全程 **MMU off / D-Cache off**（I-Cache 未动）；调度后任务跑 **SYS(0x1F) 特权模式**（`port.c:43,74` ○），System VM 被 `vm_load_context` 强制为 **USR(0x10)**（`llapi.c:65-66` ✔）。
- `_startup` 开头 `printf` 早于 `uartInit`（`board_up.c` 内）→ 输出为何可用 **待验证**（§6-7）。

### 2.2 异常帧与 ±4 契约（✔）

- 帧布局：`{nesting, SPSR, R0-R15}` 共 18 字；`SAVE_CONTEXT` 把 `.bss` 的 `ulCriticalNesting` 一并入帧（`vectors.c:33-46`）。
- 每异常在模式栈临时占 68 B（`SUB SP,#68` `:41`），出口 `ADD SP,#68`（`:222,234,255,311,342`）；同时 `memcpy` 进 TCB 内固定帧区并把 TCB.frame 指针 +72（`:44-45`），`portRESTORE_CONTEXT` 复位帧指针（`portmacro.h:97-108` ○）→ 无共享栈、无泄漏。
- ±4 调整（终点 `SUBS PC,LR,#4`）：IRQ 无调整；SWI `ADD LR,#4`（`:216`）→ 返回 SWI 下一条；DAB `SUB LR,#4`（`:306`）→ 重试访存；PAB 无调整（`:336-343`）→ 重试取指；UND `SUB LR,#4`（`:242`）但随后 `vTaskSuspend`（`:253`）不返回，无实害。

### 2.3 任务集与服务启动顺序（✔）

13 个任务（全部 `configMINIMAL_STACK_SIZE=260` 字，`start.c:1009-1028`）：

| 优先级 | 任务（MAX_PRIORITIES=10） |
| ---: | :--- |
| 9 | Status Print、Display Svc、Keys Svc、Battery Mon、Main Thread |
| 8 | MTD Svc |
| 7 | FTL Svc |
| 6 | TinyUSB、VM Svc |
| 5 | LLAPI Svc |
| 4 | LLIRQ Svc |
| 3 | USB Log、**System** |

- 依赖顺序 MTD(8)→FTL(7)→VMMgr(6)→System(3) **仅靠优先级隐式保证**，无信号量/事件等待；`g_vm_inited` 全仓**只写不读**（`vm_service.c:5,11`；`services.h:32`、`start.c:155` 仅 extern）。✔（grep 全仓）
- `LLAPI_init(pSysTask)` 在 LLAPI 任务体内执行，此时 `pSysTask` 已在 `start.c:1025` 赋值、调度器 `:1035` 才启动 → **顺序安全**（修正子审计误报）。

### 2.4 SWI/SVC 虚拟化边界（✔ Loader 侧）

- 编号：`0xEFxx` 快（异常内直接处理，18 个号全覆盖 `vectors.c:88-193`）、`0xEE00/0xAC00/0x00` 慢（入 `LLAPI_Queue`，`vectors.c:195-207`）、其它 = yield（`vectors.c:208-210`，`portYIELD` 走 `SWI 0xECFE`）。
- **慢路径关键细节**：入队后**没有 `break`**，会落入 `default:` 的 `vTaskSwitchContext()`（`vectors.c:207-209`）→ 每次慢 SWI 必切上下文；`xQueueSendFromISR` 返回值**未检查**（`:207`）→ 队满静默丢（§5-C2）。
- 返回契约：`pRet = &pRegFram[0+2]`（虚拟 R0，`vectors.c:206`）；第 5 参走 `currentCall.sp`（`llapi.c:205,464`）；System 侧 `swi imm; bx lr`（`System/utils/sys_llapi.c:14-20` ○）。
- 上下文：`vm_saved_context[17*5]` 软件栈（`llapi.c:44`）；`vm_save_context` 写侧**无上限检查**（`:85-87`），仅读侧检查（`:91-95`）→ 6 层嵌套越界（§5-C6）。
- 中断注入链：定时器回调 `tickTimer` → `LLIRQ_Queue`（`llapi.c:140-150`）→ `LLIRQ_task` 等待 `!g_vm_in_pagefault && vm_enable_irq && !vm_in_exception`（`:233-240`）→ `vm_save_context+vm_jump_irq+vm_set_irq_num`（`:247-251`）→ guest 落在其注册的 IRQ_ISR。

### 2.5 虚拟机交接（✔ / ○ 混合）

`System()`（`start.c:159-283`）→ 校验 `VM_ROM_BASE` 处魔术字 `0xEF5AE0EF`/`0xFECDAFDE`（`:216`）→ `bootAddr=VM_ROM_BASE+16`、atags 页地址（`:248-251`）→ 切 USR、设 SP/R0-R2（`:260-267`）→ `mov pc,r4`（`:277-279`）→ System 首任务经 `ll_set_context` 进入 `LL_SWI_SET_CONTEXT` → `vm_load_context` + `vm_enable_irq=para1`（`llapi.c:367-381`）。
- 跨模块隐性约定（**待验证**）：`LL_SWI_SET_SVC_VECTOR` 存 `para0+4`（`llapi.c:309`），System 注册 `SWI_ISR+4`（`System/core/main.c:165` ○）并依赖 `SysIRQ.c:80-82` 的 3 条 NOP 填充 → 删除填充即跳错指令（§6-15）。

### 2.6 缺页处理链与压缩页生命周期（✔）

- 入口：DAB/PAB 异常读 DFAR/DFSR → 分类（`vectors.c:259-301`）→ `g_vm_in_pagefault=true` → `xQueueSendFromISR(PageFaultQueue, 32×16B)`（`:294-296`）→ `vmMgr_task` `xQueueReceive` → `vTaskSuspend(fault task)`（`vmMgr.c:677-678`）。
- 硬件段重载优先：`reload_DFLPT_seg(addr>>20)==2` 直接 `vTaskResume+continue`（`:683-688`）——**该路径不清 `g_vm_in_pagefault`**（§5-C1）。
- VROM/RAWFLASH（`:701-737`）：LRU 取头 → unmap 旧页 → `onSector = PartStartSector + ((addr-VMemStart)&0xFFFFFC00)/2048`、`sectorOffset = (addr/1024)%2 ? 1024:0` → `MTD_ReadPhyPage(...)`（1 KB，**返回值被丢弃**）→ `mmu_map_page(AP_READONLY, C=1, B=1)` → cache/TLB 维护 → resume + `g_vm_in_pagefault=false`。
- VRAM/FTL（`:739-827`）：`save_cache_page` 写回旧页（`-2` ZRAM OOM / `-3` swap 未开 → **直接打死 guest**）→ `zram_ind=(onSector*2048+sectorOffset)/1024` = VRAM 页号 → `<276` 且表项非 0 则 LZO 解压（`src_len` 固定 `PAGE_SIZE`，且把 `INPUT_OVERRUN/NOT_CONSUMED` 当成功，`:779-788`）→ `≥276` 走 FTL swap 分支（当前不可达，见 §3.6）。
- 写保护升级（`FSR_DATA_WR_RDONLY`，`:929-991`）：找到缓存页 → `dirty=true` → unmap 后以 `AP_SYSRW_USRRW` 重映射 → resume。**找不到缓存页只 printf，不恢复任务、不清标志**（`:953-955`）；`mapinfo==NULL` 同样无动作（§5-C3/C4）。因此**首次写 = 读缺页 + 写缺页两次异常**。
- 压缩页写回：`save_cache_page`（`:338-453`）：`clean+invalidate` GMVA → `lzo1x_1_compress`（`:366`）→ 记录压缩率环形 16 项（`:375-378`）→ `tlsf_realloc` 到精确 `sz`（`:380`）→ `memcpy`（`:383`）；`≥276` 走 2 KB FTL 扇区 RMW（`:416-419`）。失败返回 `-2/-3`，由上层杀 guest。
- 统计与暴露：`g_page_vrom/vram_fault_cnt`（`:132-133`）、`zram_info`（`:235-245`）、guest SWI `LL_SWI_MEM_PHY_INFO`（`llapi.c:607-618`）。

### 2.7 USB MSC 维护通道（✔）

- 上电默认 `MSC_CONF_OSLOADER_EDB`（`start.c:57`）→ 主机写 LBA 40 触发 `parseCDCCommand`（`msc_disk.c:384-390`）：`PING`（挂起 6 任务+VMSuspend，`start.c:393-408`）、`RESETDBUF/BUFCHK`（32 KB `binBuf`）、`ERASEB:n`、`PROGP:p,m`（16 页物理写）、`MKNCB`、`REBOOT/ERASEALL/MSCDATA`（`start.c:410-511`）。
- LBA 104..167 映射 32 KB `binBuf` 窗口（`msc_disk.c:311-318,392-397`）；SYS_DATA 模式映射 FTL 数据区（`:325-346,400-425`）。
- 定位：**不是引导链环节，而是产线/救砖维护通道**，运行在 TinyUSB 任务上下文、同步阻塞调用 `MTD_*`（绕过 FTL 均衡）。

---

## 3. 资源占用

### 3.1 模式栈（静态，SRAM 顶端；✔ 由 `SystemConfig.h:16-24` 计算）

| 模式 | 栈顶 | 可用 | | 模式 | 栈顶 | 可用 |
| :--- | ---: | ---: | :-- | :--- | ---: | ---: |
| ABT | `0x0007FFFC` | 1,024 B | | SVC | `0x0007F3FC` | 1,024 B |
| UND | `0x0007FBFC` | 512 B | | SYS | `0x0007EFFC` | 512 B |
| FIQ | `0x0007F9FC` | 512 B | | 合计 | — | **4,608 B** |
| IRQ | `0x0007F7FC` | 1,024 B | | | | |

- 无任何水位检测；`configCHECK_FOR_STACK_OVERFLOW=0`（`FreeRTOSConfig.h:67`）→ 溢出只能表现为随机崩溃。

### 3.2 VmMgr 静态占用（✔，合并修正后）

| 对象 | 计算 | 字节 | 证据 |
| :--- | :--- | ---: | :--- |
| VROM+VRAM 页池 `CachePageTotal` | 1024×(160+40) | **204,800** | `vmMgr.c:92`；`SystemConfig.h:49-50` |
| ZRAM 压缩池 | 92 KiB | **94,208** | `vmMgr.c:95`；`SystemConfig.h:51` |
| L2 页表 `L2PTE_BLOCK` | `13×1024 + (8×15)/4 + 1 = 13,343` 字 ×4 | **53,372** | `mmu.c:44`（`TOTAL_VM_SEG=13`，`SystemConfig.h:121`） |
| `ZRAMAddress_Tab[276]` | 276×4 | **1,104** | `vmMgr.c:97` |
| `CachePageInfoVROM/VRAM` | 200×32 B | **6,400** | `vmMgr.c:23-33,98-99` |
| `compress_buffer` | (2×1024/4+12)×4 | **2,096** | `vmMgr.c:331` |
| `comp_wrkbuffer` | 2048/4×4 | **2,048** | `vmMgr.c:334` |
| **合计** | | **364,028 B ≈ 355.5 KiB = 512 KiB SRAM 的 69.4%** | 上表求和 |

补充：`L1PTE` 指向硬件窗口 `0x800C0000`（`mmu.c:18-21`，不占 SRAM 的定量属 **待验证**）；`maplist` 2 节点 ≈ 48 B、PageFaultQueue ≈ 0.6 KiB 未计入；`.bss` 实际 391,212 B（基线），其余 ≈27 KiB 分布在 llapi/vectors/任务队列/TCB 等。

### 3.3 其它静态与队列（✔ 抽样）

| 对象 | 字节 | 证据 |
| :--- | ---: | :--- |
| `data_page_buffer[512]`（LLAPI 页缓冲） | 2,048 | `llapi.c:284` |
| `vm_saved_context[17*5]` | 340 | `llapi.c:44` |
| `log_buf[512]` | 512 | `stub.c:171`、`SystemConfig.h:10` |
| `vm_temp_storage[16]` / `_dump_REGS[16]` / `IRQ_REGS_Frame[18]`(未用) | 64 / 64 / 72 | `vectors.c:74,56,226` |
| `LDLB2[144]` / `MscCmdBuf[32]` / MSC 伪 FAT 表 | 144 / 32 / 151 | `stmp37xxNandConf.c:14`、`msc_disk.c:169,39-167` |
| `LLAPI_Queue`（8×32 B）/ `LLIRQ_Queue`（32×16 B） | ≈256 / ≈512 + 对象 | `llapi.c:279-280`、`llapi.h:21-40` |

### 3.4 任务栈与堆（推算）

- 15 个任务（13 创建 + Idle + Timer）×1040 B ≈ **15,600 B**；TCB 含 72 B 帧区（`FreeRTOSConfig.h:75`），`sizeof(TCB_t)` **待验证**。
- 堆 = `[__HEAP_START, HEAP_END)`；`HEAP_END = 0x0007EDFC` → 上限 **519,676 B**（`SystemConfig.h:24`）。若取基线 `dec=484,189 B` 且各段自 0 连续布局，`__HEAP_START≈484,189` → 堆净余量 ≈ **35.5 KB**（**推算，待构建实测**）；扣除任务栈/队列/TCB 后余量约万字节级。
- 失败路径不统一：`_sbrk` 越界 → `!!!!OOM!!!!` + `portBoardReset()`（`stub.c:66-71`）；`vApplicationMallocFailedHook` → `PANIC` 死循环（`start.c:1058-1060`）。

### 3.5 guest 地址空间与页缓存覆盖率（✔）

| 项 | 值 | 证据 |
| :--- | :--- | :--- |
| VROM | `0x00100000` / 6 MiB（段 1-6） | `SystemConfig.h:96-99` |
| VRAM | `0x02000000` / 3 MiB（段 0x20-0x22） | `SystemConfig.h:101-104` |
| SYS_ROM | `0x03000000` / 4 MiB（**未注册分区**，`vmMgr.c:1045` 被注释） | `SystemConfig.h:106-109` |
| guest 实际 RAM | `vmRAM ORIGIN=0x02004000 LENGTH=200K` | `Script/sys_ld.script:3` |
| VROM 缓存覆盖率 | 160 KB / 6 MiB ≈ **2.6%** | `SystemConfig.h:49` |
| VRAM 缓存覆盖率 | 40 KB / 200 KB = **20%（超订 5:1）** | `SystemConfig.h:50` |
| ZRAM 逻辑容量 | 276 页 = 276 KB ≥ guest 200 KB ⇒ **全部 guest 页走 ZRAM；`mem_swap_enable` 的 FTL swap 分支对当前 guest 布局不可达** | `vmMgr.c:762-763`；`SystemConfig.h:52`；`sys_ld.script:3` |
| Flash VROM 起点 | sector 1984 ×2 KB，长 3072 sectors | `SystemConfig.h:135-137`、`vmMgr.c:1030` |

### 3.6 时基、中断与 DMA/cache（✔ 抽样）

| 项 | 值 | 证据 |
| :--- | :--- | :--- |
| FreeRTOS tick | **1000 Hz**，无 tickless | `FreeRTOSConfig.h:51` |
| 虚拟 tick | 10 ms 初始 → System 启动改 1 ms；投递再经 `vTaskDelay(2)` 轮询 ⇒ 抖动 ≥2 tick | `llapi.c:281`、`:313-323`、`:233-240` |
| ICOLL | `NO_NESTING` + `VECTOR_PITCH=BY4` + `VBASE=0` | `stmp_irqController.c:21-29` |
| 虚拟中断 | `LLIRQ_Queue` 32 深、`vm_in_exception`/`g_vm_in_pagefault` 双门控 | `llapi.c:191,238` |
| DMA/cache | 页加载/写回全 CPU 拷贝（无 DMA）；页池为**非 cache 别名**，guest 侧为 cache 别名，靠 clean/invalidate 维持一致 | `mtd_up.c:325-362`、`vmMgr.c:346-347,510-511,730,820`、`mmu.c:486` |

---

## 4. 优点（带证据）

1. **上电路径在链接、打包、复位三处都钉死在 0**：`ENTRY(_init)` + `.init.text AT(0x0000)`（`ldr_ld.script:3,7-10`）、SB `load>0x0000; jump 0x0000`（`build_fw.bd:26,30`）、`_boot` 清高向量位（`boot_manager.c:101`），无歧义。✔
2. **异常上下文方案完整且自洽**：18 字统一帧 ↔ TCB 固定帧区 ↔ `SUBS PC,LR,#4`；每异常无泄漏、无共享栈；逐向量 ±4 全部匹配（§2.2）。✔
3. **临界区嵌套计数随上下文保存**：`ulCriticalNesting` 入帧[0]并随恢复回写（`vectors.c:38-40`、`portmacro.h:99-101` ○），临界区可跨任务切换安全延续。
4. **快/慢 SWI 分层合理**：18 个快号（时间/按键/电量/频率/RTC/临时寄存器/PCM 查询）在异常内完成、零任务切换（`vectors.c:88-193`）；仅外设/长时间操作入队。✔
5. **SWI 契约两侧对称**：`swi imm; bx lr`（`sys_llapi.c:14-20` ○）、返回 R0、第 5 参走 `[sp]`、17 字上下文格式两侧一致（`llapi.c:44`、`SysIRQ.c:20-21` ○）。
6. **服务层极薄**：7 个 `boot/services/*.c` 各 9~15 行，只有"init + 死循环"（如 `vm_service.c:8-15`），无业务逻辑渗入。✔
7. **NAND 引导结构三冗余**：NCB@块 0/4、LDLB@块 8/12、DBBT@块 16/19（`stmp37xxNandConf.c:190-203`）+ `LDLB2` 硬编码恢复块（`:167-187`），针对引导区损坏有自愈设计。✔
8. **页缓存按读写属性分离双 LRU**：VROM 160 页只读、VRAM 40 页可写（`vmMgr.c:91-110,247-328`），避免写回污染代码页。✔
9. **写保护 + 惰性升级**：页初始 `AP_READONLY`，首次写异常后仅该页升级 `AP_SYSRW_USRRW`（`vmMgr.c:722-727,929-952`），无脏页只读访问不产生写回。✔
10. **只读页机制不额外占位**：依赖 `mmu_set_rs(2)` 的 R 位把 AP=00 解释为只读（`mmu.c:16,538`），实现"整段 AP 统一、按页再授权"。（ARM 语义 **待验证**，§6-1）
11. **硬件 DFLPT 降低 L1 压力**：7 个硬件槽 + 15 项影子 MPTE（`mmu.c:18-23,44-46,450-471`），为 13 段大地址空间提供实现可能。✔
12. **压缩后端与容量宏可调、预算自洽**：`TOTAL_MEM_PAGE=292=160+40+92`（`SystemConfig.h:42,49-52`），没有隐式超额。✔（但配置矩阵已位腐，见 §5-M2）
13. **cache 维护封装完整**：按 MVA 的 clean/invalidate 以 32 B 行步进（`mmu.c:60-142` ○），页级路径只操作 1 KB。○
14. **维护通道完善**：F2 强制 USB MSC（`start.c:179-211`）、F3 中断引导（`:216`）、F5 维护菜单、F6 复位、CDC 文本命令（`:583-597`）、EDB/SYS_DATA 双伪盘 —— 无外置调试口的设备具备完整现场恢复面。✔
15. **低功耗有主动动作**：idle 钩子条件性执行 `MCR p15,c7,c0,4`（WFI，`start.c:984-990`），CPU/HCLK 分频与 slowdown 参数通过 SWI 交给 System（`llapi.c:483-513,586-599`）。✔
16. **IRQ 分发集中且有未知兜底**：`up_isr` switch 覆盖全部已知源，default 打印未知号（`interrupt_up.c:149-150`）。✔（但 printf-in-ISR 是问题，§5-C15）

---

## 5. 缺点与风险（分类 + 证据 + 严重度）

> 严重度为本模块视角：**高**=可致崩溃/数据损坏/安全隐患或长期停摆；**中**=特定负载/配置下失效或显著劣化；**低**=健壮性/可维护性问题。

### 5.1 正确性（C）

- **C1（高）缺页标志在 4 类出口不清零 → VM 中断可长期停摆** ✔：段重载成功路径 `vmMgr.c:683-688` 直接 resume+continue，而 `g_vm_in_pagefault=false` 只在页级成功路径（`:736,826,952,979`）；非法地址（`:690-699`）、未知 map（`:925`）、未知 FSR（`:992-994`）同样不恢复/不清标志；`LLIRQ_task` 以该标志让路（`llapi.c:233-240`）⇒ 一次坏 fault 后虚拟中断永久停摆，故障任务永久挂起。
- **C2（高）慢速 SWI 队满静默丢失** ✔：`LLAPI_Queue` 深 8（`llapi.c:279`），`xQueueSendFromISR` 返回值未检查且随即 `vTaskSwitchContext()`（`vectors.c:207-209`）；调用者不会被 `vTaskSuspend`，恢复后读陈旧 R0，且该 SWI 永不执行（显示刷新丢帧、FLASH 写丢失）。
- **C3（高）ZRAM 无"不可压缩/回退"路径，OOM 直接杀 guest** ✔：容量按 3:1 硬编码（`SystemConfig.h:52`），`save_cache_page` 只有"压缩后 `tlsf_realloc`"或"≥276 走 swap"两条路（`vmMgr.c:365-392`），OOM 返回 -2 → `:745-747` 杀 VM；LZO 最坏输出 > 输入，**估算 ~80 页不可压缩数据即耗尽 92 KB**（计算）。
- **C4（高）`vmMgr_checkAddressValid` 对 `<512KB` 无条件放行且忽略 perm** ✔：`vmMgr.c:529-532` 先 `if (address < MEMORY_SIZE) return true;`（`MEMORY_SIZE=512*1024`，`SystemConfig.h:8`），之后才检查 mapList 权限；该函数是 LLAPI 全部缓冲区校验入口（`llapi.c:354,384,400,455,484-486,520-521,545-546`）⇒ guest 传任意 <512 KB 地址即可让 loader 越权读写自身 RAM（页池/TLSF/TCB/堆）。
- **C5（高）解压长度固定且把 overrun 当成功，非 safe LZO 可能写越界** ✔（Loader 侧）：`vmMgr.c:779-788` 以 `src_len=PAGE_SIZE` 解压，`LZO_E_INPUT_OVERRUN/NOT_CONSUMED` 均视为成功；非 safe 版无输出越界检查（`minilzo.c` 配置，○）⇒ 块损坏时可写越 1 KB 目标页。
- **C6（中）`vm_saved_context` 写侧无上限** ✔：数组 `17*5`（`llapi.c:44`），写侧 `context_ptr += 17` 无判断（`:85-87`）；第 6 层嵌套保存即越界写。
- **C7（高）对字符串字面量 `strcat`** ✔：`VM_Unconscious(NULL,"[UND]",…)`（`vectors.c:252`）→ `strcat(res," ")`（`start.c:337`）写 `.rodata`；重复 panic 持续越界写，且在异常处理器路径内。
- **C8（中）`LL_SWI_MEM_PHY_INFO` 完全不做地址校验** ✔：`zram_info((uint32_t*)para0,(uint32_t*)para1)`（`llapi.c:607-617`）直接按 guest 指针写两个 u32；同类接口均有校验（`:455,484-486,520-521,545-546`）。
- **C9（中）`LL_SWI_SET_CONTEXT` 缺校验且不清异常态** ✔：`llapi.c:367-381` 无 `vmMgr_checkAddressValid`（对比 RESTORE_CONTEXT `:354-357`），也不清 `vm_in_exception/curExp`（对比 `:361-362`）⇒ 运行期误用会永久关闭中断注入。
- **C10（中）`LL_SWI_DISPLAY_FLUSH` 只校验面积不校验坐标** ✔：坐标范围检查被注释（`llapi.c:465-471`），仅 `bufSize 1..33 KiB`（`:473-476`）⇒ 极端 x/y 可通过并送入 `DisplayFlushArea`（`:479`）。
- **C11（中）`LL_FAST_SWI_GET_STVAL` 忽略索引** ✔：恒返回 `vm_temp_storage[0]`（`vectors.c:92-96`），而 SET 用索引（`:97-101`）；当前 System 只用 0 号槽（○）→ 潜伏缺陷。
- **C12（中）VRAM 段用了 `VM_ROM_DOMAIN`** ✔：`mmu.c:504-517` 两处 `VM_ROM_DOMAIN`；`VM_RAM_DOMAIN` 从未写入 L1 项（`mmu.c:535` 仍为其配权限）⇒ 域隔离设计未生效（当前 4 域全 client，功能等价）。
- **C13（中）`mmu_enable` 硬编码 R0 且忽略形参** ✔：`mmu.c:170-186` 用无约束操作数的 `R0`，`base` 未引用 ⇒ 依赖调用瞬间 r0 值，属未定义行为。
- **C14（中）队列/分配错误未检查** ✔：`maplist` 未判 NULL 即 memset（`vmMgr.c:43-44`）、`PageFaultQueue`（`:1002`）、`init_memory_pool`（`:1006`）返回值未判；NAND 结构写入函数 `pvPortMalloc` 未判（`stmp37xxNandConf.c:32-34,88-89,119-120,170-171`，○）。
- **C15（中）ISR 内 `printf` + newlib 非重入 + 日志环无原子保护** ✔：`INFO=printf`（`debug.h:15`）；ISR 打印点：`interrupt_up.c:150`、`vectors.c:245-250,288`；`_write_r` 直接改 `log_i/log_j`（`stub.c:183-187`）⇒ 任务/ISR 并发破坏 newlib 状态与环形缓冲。
- **C16（中）缺页队列满被静默丢弃** ✔：`xQueueSendFromISR` 返回值未处理（`vectors.c:296`）⇒ fault 丢失后任务无人恢复（与 C1 同类后果）。
- **C17（中）USB MSC 固定缓冲区越界/判空不对称** ✔：INQUIRY `vendor_id[8]` 拷 11 字节（`msc_disk.c:180`）；`MscSetCmd` 定长 32 B 拷贝短字面量（`:367-371`，越界读）；`binBuf` 读路径**无判空**（`:311-318`）、写路径判空但**无容量检查**（`:392-397`），32,768 B 缓冲可被 `lba=167,bufsize=2048` 访问到 34,304 B（越界 1,536 B）。
- **C18（中）LBA 40 命令解析的无符号下溢** ✔：`strlen(...)-1 > 0` 对空串成立 → `buffer[-1]` 写（`msc_disk.c:386-388`）。
- **C19（中）EDB 命令通道无鉴权且为默认** ✔：上电默认 EDB（`start.c:57`），写 LBA 40 即可擦块/16 页写/整片擦除/重建引导结构（`start.c:442,466-472,498,486`），无任何校验确认。
- **C20（中）压缩率统计失真** ✔：`mem_cr` 为全局（`start.c:79`），每次 `printTaskList` 把 16 项**累加进同一全局且不清零**（`:109-114`），该值再经 `vectors.c:144-146` 透传给 guest ⇒ 数值随时间漂移失真。
- **C21（低）日志环形缓冲 ±1 越界** ✔（抽样）：写 `log_buf[512]` 越界（`stub.c:183-186`）、读长度 `SYS_LOG_BUFSIZE-log_j+1`（`start.c:961`）多 1。
- **C22（低）`LL_SWI_FLASH_PAGE_READ/WRITE` 边界多算一页** ✔：`(para1+1)*2048-1`（`llapi.c:520-521,545-546`）会误拒地址空间末尾合法缓冲；读失败仍先 memcpy 再判 ret（`:526-528`）。
- **C23（低）快 SWI 中若干写操作未校验目标指针**：如 `LL_FAST_SWI_...` 族按 ○ 记录，待 System 侧使用面确认。

### 5.2 性能（P）

- **P1（高）每次缺页 2–3 次全 TLB flush** ○：`mmu_map_page/unmap_page` 内部各 flush（`mmu.c:359,429`），`vmMgr_task` 映射后再 flush（`vmMgr.c:733,823,914,947`）。
- **P2（高）单次缺页固定成本高** ✔：ISR→队列→`vTaskSuspend`→任务切换→flash 读（跨任务队列 + `xTaskNotifyWait`，`mtd_up.c:325-362`；1 KB 读强制 bounce 拷贝 `:339-341`）→映射→再切回 ⇒ ≥2 次任务切换 + 1 次跨任务 IO。
- **P3（中）页缓存查找线性 O(160)** ✔：LRU 从 MRU 向 LRU 逐项比较（`vmMgr.c:308-328`），写缺页每次跑一遍（`:935`）。
- **P4（中）首次写 = 双缺页** ✔：读缺页映射 `AP_READONLY`（`:722-727`），写指令再触发 `WR_RDONLY` 升级（`:929-952`）⇒ 写密集冷启动异常数翻倍。
- **P5（中）页池/压缩缓冲全在非 cache 别名** ✔：页池位于 seg 0（C=0,B=0，`mmu.c:486`）⇒ LZO 压缩源/解压目标与 MTD bounce 都是 uncached 访问（带宽损失为**推断**，待实测）。
- **P6（中）启动期 9,216 次逐页 unmap + flush** ✔：`vmMgr.c:616-624` 对 6 MB+3 MB 每 1 KB 调 `mmu_unmap_page`（内部 flush）⇒ boot 固定开销。
- **P7（中）虚拟 tick 抖动 ≥2 ms** ✔：1 ms 定时器 → 队列 → `vTaskDelay(2)` 轮询（`llapi.c:233-240`）⇒ 对 System 的 1 ms 时基系统性偏差。
- **P8（中）慢速 SWI 成本压在渲染主路径** ○：`ll_disp_put_area` 每区域一次同步 RPC（`sys_llapi.c:41-44` → `llapi.c:447-481`），含 2 次上下文切换。
- **P9（中）ISR 全串行（NO_NESTING）** ✔：`stmp_irqController.c:26` ⇒ 最长 ISR（USB/NAND/显示 DMA）直接决定 tick 抖动。
- **P10（中）每异常固定 72 B memcpy + 5 条汇编** ✔：`vectors.c:33-46`，含 1 kHz tick。
- **P11（低）boot 期无条件 23 行串口打印** ○：`mmu.c:546-549` 调 `dump_DFLPT_rec`(15 行)+`dump_MPTE`(8 行)。
- **P12（低）缺页热路径 `-Os`、`printf` 在错误路径**：`vmMgr.c:672` `optimize("-Os")`；错误路径多处 printf（`:371,385,403,422,691-697,785,808,831,954`）。
- **P13（低）压缩率统计开销在写回路径**：每次写回一次除法/取模（`:375-378`），量级小但无必要。

### 5.3 功耗（W）

- **W1（中）缺页风暴放大 CPU/flash 活跃时间** ✔/推断：P1/P2/P4/P10 叠加 → 频繁唤醒与 flash 访问。
- **W2（中）1 kHz 常开 tick、无 tickless** ✔：`FreeRTOSConfig.h:51`（未定义 tickless）⇒ 空闲期至少每毫秒唤醒。
- **W3（低）USB 常驻任务** ✔：`vTaskTinyUSB` 无条件 initialize + 死循环（`boot/services/usb_service.c:5-9`）；PHY 常开电流 **待验证**。
- **W4（低）周期采样不止**：电池/温度 1 s ×4 通道（`start.c:872-875` 附近 ○）、`vTask1` 1 Hz MMIO。

### 5.4 可维护性（M）

- **M1（高）裸地址/魔数遍布关键路径** ✔：`0x8001C020`、`0x80040030`、魔术字 `0xEF5AE0EF/0xFECDAFDE`、`4234/1984` 页算式（`start.c:73,126,216,249-251`）、`[sp]` 取第 5 参（`llapi.c:464`）、栈地址（`SystemConfig.h:16-24`）、`33*1024`（`llapi.c:474`）。
- **M2（高）配置矩阵位腐** ○：`SystemConfig.h:35-83` 五层宏嵌套，仅一条组合被编译验证；`vmMgr.c:355-364,393-409,771-773` 的非 MINILZO 分支引用已注释变量/未初始化 `sz`（修改宏即编译失败）。
- **M3（高）大面积注释死代码与声明未实现** ✔/○：`debug.c` 整文件注释；`utilities.c:46-199`；`llapi.c:151-171,332-353,450-453,465-471,622-626`；`stmp_irqController.c:33-122`（`portIRQDecode` 整实现）；`mapList.c` 全文注释；`llapi.h` 声明 `LLIO_ScanTask/LL_Scheduler_/LLIRQ_PostIRQ` 无定义；`LLAPI_KBDQueue` 只定义不创建（`llapi.c:26,277-282`）；`g_llapi_fin` 只写不读；`g_vm_inited` 只写不读 ✔。
- **M4（中）死分支中的缺陷会误导** ✔：`vmMgr.c:505-525`（`#else` 分支）用全局 `CachePageCur->sectorOffset` 代替形参 `cache_page`（`:514`）——当前 `SEPARATE_VMM_CACHE=1` 不生效，但切换配置即引入错误。
- **M5（中）`AP_READONLY=0` 语义依赖 `mmu_set_rs(2)`**：`mmu.h:16` 与 ARMv5 标准 AP 表冲突，必须配 R=1 才是只读（**待验证**）；`mmu_set_rs` 未在 `mmu.h` 声明（`mmu.c:144`）。
- **M6（中）`boot_manager.h` 静默兜底错误** ✔：6 个栈地址默认全为 `0x0080000`（`:11-33`），未包含 `SystemConfig.h` 时"能编译但必然错"。
- **M7（中）页表初始化依赖 `.bss` 清零且无断言**：`mmu.c:477` memset 被注释，硬件 L1 RAM 不在 `.bss`（§6-2）；`L2PTE_BLOCK` 长度表达式手工对齐 `MPTE_Table`，全模块无 `_Static_assert`。
- **M8（中）guest/loader 链接脚本与代码常量无关联**：`sys_ld.script:3` 的 200 KB 与 ZRAM 覆盖 276 KB 无编译期关联；`ldr_ld.script` 无 `.sys_stack/.heap` 段，`HEAP_END` 为硬编码宏（`SystemConfig.h:24`）。
- **M9（中）构建双轨**：`OSLoader/CMakeLists.txt` 用 `aux_source_directory` 收一部分，同时 `add_subdirectory` 建库；`LowLevelAPI/CMakeLists.txt:1-3` 定义的 `llapi` 库**未链接**（靠 aux 兜底）○。
- **M10（低）`volatile` 用法错乱**：`volatile void _startup()`、`void volatile arm_do_swi()`、`volatile uint32_t isIRQAllowed()` 等，掩盖真正该 volatile 的标志（`g_llapi_fin`、`vm_in_exception`、`g_vm_inited`）。
- **M11（低）`.bak` 源文件存在**：`OSLoader/boot.c.bak`、`services.c.bak`（T3）易被误认为现役实现。
- **M12（低）编码混用**：T1 全部 CRLF；批次内 `services.h` 为 UTF-8 中文注释（其余多为英文）——与基线 §9 一致，无 GBK 文件在本批。

---

## 6. 疑点与待验证项（需构建/实测/数据手册/跨模块）

1. **AP=00 + R=1 的精确语义**：`mmu.h:16` + `mmu.c:144-150,538`；需 ARM926EJ-S TRM 权限表确认"R=1,S=0 时 AP=00=特权/用户只读"。若否，则只读机制不成立（与 guest 能启动矛盾）。
2. **硬件 DFLPT/MPTE 语义**：`0x800C0000` L1 RAM 大小、`DIGCTL_MPTEn_LOC` 7 槽替换语义、未被 MPTE 引用的 L1 项是否被忽略（`mmu.c:17-23,188-198,450-471`、`SystemConfig.h` 无相关定义）。
3. **FTL swap 区边界**：`mem_swap_enable` 开启后 VRAM >276 页分支按 `onSector` 直接读写（`vmMgr.c:757-760,802-810`），而 FTL 数据区起点为 `FLASH_FTL_DATA_SECTOR=4096`（`SystemConfig.h:140`）⇒ 未做偏移/互斥；当前 guest 200 KB 不可达，**扩 guest RAM 即静默覆写 flash 数据区**。
4. **扇区大小假设**：`compress_buffer` 2,096 B 被当 2,048 B 扇区 RMW 缓冲（`vmMgr.c:331,417`），仅余 48 B；若 NAND 页 4 KB 则越界（`SystemConfig.h:130-134` 注释称 2 K，无编译期断言）。
5. **首次访问页的零页保证**：`vrAM 页 <276 且表项为 0` 时不做填充（`vmMgr.c:763-801`），依赖 `vmMgr_ReleaseAllPage`——后者全仓只在 `vmMgr_init` 调用一次（`vmMgr.c:1012`，○）⇒ guest 重新加载存在跨实例数据泄漏风险。
6. **ICOLL `VECTOR_PITCH=BY4` 与 `IRQVECTOR` 原始值是否匹配 `HW_IRQ_*`**：`stmp_irqController.c:29` 设 BY4，而 `interrupt_up.c:78-79` 直接用原始值比较；同文件被注释的旧实现 `/4`（`:36`）⇒ 需寄存器手册确认。
7. **`portAckIRQ` 恒写 `IRQLEVELACK=1`**（`stmp_irqController.c:128`）与所有 IRQ 优先级 0（`:137`）的一致性 ⇒ 电平中断是否重复/丢失。
8. **`_startup` 开头 `printf` 早于 `uartInit`**（`start.c:1002` vs `board_up.c` 内）——模拟器冒烟确有输出，需确认 UART 默认态或缓冲行为。
9. **1 KiB IRQ 栈 / 1 KiB SVC 栈水位**：无观测手段（`configCHECK_FOR_STACK_OVERFLOW=0`）；需实测高水位。
10. **`sizeof(TCB_t)` 与 72 B 帧区**：需 `Scheduler/include/task.h` 补丁确认；`portCONTEXT_FRAME_SIZE` 分配点未定位。
11. **`__HEAP_START` 实测与堆峰值**：本报告 35.5 KB 为推算，需 `rom.elf` 的 `size`/`map` 实测（基线已有 `size`，但 `.map` 未生成）。
12. **tinyusb INQUIRY 3 B 溢出的真实落点**：需读 `Component3rd/tinyusb/class/msc`（批次 2 T2 范围）。
13. **`binBuf` 与运行中 VM 是否共享页**：`VMMGR_GetCacheAddress()` 返回页池首地址（`vmMgr.c:139-145`），USB 写入与 VM 访问存在竞争（跨模块）。
14. **`LDLB2[144]` 格式来源**：无结构映射（`stmp37xxNandConf.c:14-24`），首字 `0x00010203` 与 `mkLDLB` 的 `0x504D5453` 不同 ⇒ 格式不明。
15. **NAND 结构注释偏移与实际不符**：`stmp_NandControlBlock.h:26,42` 注释 offset 10/20 与成员实算不符（○）⇒ 需 STMP3770 启动 ROM 的 NCB 布局文档。
16. **`SWI_ISR+4` 入口依赖 System 侧 3 条 NOP 填充**：`llapi.c:309` + `System/core/SysIRQ.c:80-82`（○）⇒ 跨模块隐性契约。
17. **`vm_in_exception`/`g_vm_in_pagefault` 跨任务读写的内存序**：非 `volatile` 声明位置（`vmMgr.c:135`、`llapi.c:38`）与检查/置位无锁 ⇒ ARM926 单核下 32 位读写原子，但编译器可能缓存。
18. **看门狗**：本批未发现 WDT 初始化；若 ROM 开启，长擦除（1024 块）是否喂狗 ⇒ 待 drivers 层确认。
19. **`LL_SWI_ENABLE_TIMER` 的 `period_ms=0`**：无校验（`llapi.c:313-323`），`pdMS_TO_TICKS(0)=0` 可能触发 RTOS 断言。
20. **`FTL_GetSectorCount()-FLASH_FTL_DATA_SECTOR` 下溢**：`msc_disk.c:219`，FTL 未就绪时回绕成极大值。

---

## 7. 初步优化候选（候选 + 理由 + 证据；阶段 2 统一编号与排序）

> 仅候选，不含方案；收益需阶段 3 设计 + 阶段 4 A/B 实测。优先级为本模块视角。

| # | 候选 | 理由 | 证据 | 类型/优先级 |
| ---: | :--- | :--- | :--- | :--- |
| 1 | 缺页标志改为"每次 fault 处理统一收口清零"（或事件组/计数），覆盖全部出口 | 修复 C1/C16，避免 VM 中断永久停摆 | `vmMgr.c:683-699,925,953-955,992-996`；`llapi.c:233-240` | 正确性 / 高 |
| 2 | ZRAM 增加"不可压缩直存 + 长度头"、OOM 回退 swap 而非杀 guest；修 realloc 失败丢指针 | 修复 C3/C5，把设计级 OOM 降级 | `vmMgr.c:365-392,742-753,779-788,380-387`；`SystemConfig.h:52` | 正确性 / 高 |
| 3 | 慢速 SWI 增加投递失败可观测性并复核队列容量 | 修复 C2，恢复同步 API 语义 | `llapi.c:279`；`vectors.c:207-209` | 正确性 / 高 |
| 4 | 去掉 `checkAddressValid` 的"低 512KB 直接放行"或强制按 perm 校验 | 修复 C4，堵住 guest→loader 越权读写 | `vmMgr.c:529-532`；`llapi.c:354-546` | 正确性/安全 / 高 |
| 5 | 消除定时器回调内 `xQueueSend(portMAX_DELAY)` | 修复 C2 同类 RTOS 反模式，防定时器子系统卡死 | `llapi.c:140-150,233-240` | 正确性 / 高 |
| 6 | 修 MSC 固定缓冲区长度/判空/边界（inquiry、MscSetCmd、binBuf） | 修复 C17，已有确定越界 | `msc_disk.c:180,314,367-371,392-397`；`start.c:386` | 正确性/安全 / 高 |
| 7 | 移除对字符串字面量的写入（`VM_Unconscious`） | 修复 C7（UB + 异常路径越界写） | `start.c:337`；`vectors.c:252` | 正确性 / 高 |
| 8 | 统一 `LL_SWI_*` 地址校验覆盖面（MEM_PHY_INFO/SET_CONTEXT） | 修复 C8/C9，关闭任意写通道 | `llapi.c:607-617,367-381` vs `:455,484-486,520-521` | 正确性/安全 / 高 |
| 9 | 补 `DISPLAY_FLUSH` 坐标合法性校验 | 修复 C10，防驱动越界 | `llapi.c:465-476` | 正确性 / 中 |
| 10 | 页表更新批量化：map/unmap 内部去 flush，缺页路径只 flush 一次；`ReleaseAllPage` 批处理 | 修复 P1/P6（缺页与 boot 固定开销） | `mmu.c:359,429`（○）；`vmMgr.c:733,823,914,947,616-624` | 性能 / 高 |
| 11 | 页缓存查找改哈希/直接映射表 | 修复 P3（O(160)→O(1)） | `vmMgr.c:308-328,935` | 性能 / 中高 |
| 12 | 消除"首次写双缺页"（按 mapinfo perm 直接映射 RW 或保留写权限策略） | 修复 P4，写密集异常数减半 | `vmMgr.c:722-727,812-817,929-952` | 性能 / 中 |
| 13 | 1 KB 页读改 2 KB 整扇区读 + 同扇区预取 | 去 bounce 拷贝、利用扇区含 2 页 | `mtd_up.c:339-341`；`vmMgr.c:720` | 性能 / 中 |
| 14 | 重新平衡 `NUM_CACHEPAGE_VROM/VRAM` 与 ZRAM 容量（先读缺页计数实测） | VROM 2.6%/VRAM 20% 覆盖率结构性偏低 | `SystemConfig.h:49-52`；`vmMgr.c:132-133` | 性能 / 中高（需实测） |
| 15 | 降低虚拟 tick 注入抖动（事件驱动替代 `vTaskDelay(2)` 轮询） | 修复 P7，System 全时基上游 | `llapi.c:233-240,281` | 性能 / 高 |
| 16 | 修压缩率统计（清零 `mem_cr`、记录样本数/字节数） | 修复 C20，避免误导后续优化 | `start.c:79,109-114`；`vmMgr.c:357-378`；`vectors.c:144-146` | 可观测性 / 中 |
| 17 | 为异常模式栈与任务栈建立水位观测（打开 high-watermark / 栈溢出检测） | 修复 C1x 风险盲区 | `FreeRTOSConfig.h:67,118`；`SystemConfig.h:16-24` | 可观测性/健壮性 / 中 |
| 18 | 启动序显式化（等待 FTL/VM 就绪事件，替代优先级隐式依赖） | 修复 M/§2.3 的脆弱耦合 | `services.h:32`；`vm_service.c:5-11`；`start.c:1009-1028` | 健壮性 / 中 |
| 19 | 收敛 ISR 内 `printf`（改为异步/环形缓冲无锁写） | 修复 C15 | `interrupt_up.c:150`；`vectors.c:245-250,288`；`stub.c:183-192` | 正确性/性能 / 中 |
| 20 | EDB 维护通道的开放策略（仅按键态/维护模式开放，或加简单口令） | 缓解 C19（产线便利 vs 安全） | `start.c:57,437-500`；`msc_disk.c:384-390` | 安全 / 中（需用户决策） |
| 21 | 清理死代码/未实现声明/失效配置分支，加 `_Static_assert`（ZRAM 容量、L2 表尺寸、扇区大小） | 修复 M2/M3/M4/M7 | `vmMgr.c:137,330-333,393-409,505-525`；`mapList.c`；`SystemConfig.h:35-83` | 可维护性 / 中 |
| 22 | `mmu_enable` 改带约束内联汇编；补 `VM_RAM_DOMAIN`；`mmu_map_page` 拦 0x800 段；boot 打印加宏开关 | 修复 C12/C13、P11、M5 | `mmu.c:170-186,504-517,535,370-374,546-549` | 可维护性 / 低中 |
| 23 | `boot_manager.h` 去掉静默兜底（改为 `#error` 或包含断言） | 修复 M6 | `boot_manager.h:11-33` | 可维护性 / 中 |
| 24 | `vmMgr_task` 错误路径统一"resume + 计数 + 有限重试/panic 策略" | 修复 C1/C3 类静默挂起 | `vmMgr.c:690-699,925,953-955,992-996` | 正确性 / 高 |

---

## 8. 覆盖与证据

### 8.1 T1 逐行精读清单（41/41，共 6,564 行；与本批口径一致）

| # | 文件 | 行数 | | # | 文件 | 行数 |
| ---: | :--- | ---: | :-- | ---: | :--- | ---: |
| 1 | `OSLoader/CMakeLists.txt` | 163 | | 22 | `boot/services/vm_service.c` | 15 |
| 2 | `OSLoader/start.c` | 1,060 | | 23 | `HAL/board_up.c` | 84 |
| 3 | `OSLoader/vectors.c` | 361 | | 24 | `HAL/board_up.h` | 51 |
| 4 | `OSLoader/stub.c` | 229 | | 25 | `HAL/clkctrl_up.c` | 16 |
| 5 | `OSLoader/debug.c` | 114 | | 26 | `HAL/clkctrl_up.h` | 14 |
| 6 | `OSLoader/debug.h` | 48 | | 27 | `HAL/interrupt_up.c` | 158 |
| 7 | `OSLoader/utilities.c` | 199 | | 28 | `HAL/interrupt_up.h` | 49 |
| 8 | `OSLoader/msc_disk.c` | 486 | | 29 | `HAL/Hardware/stmp_irqController.c` | 143 |
| 9 | `OSLoader/stmp37xxNandConf.c` | 204 | | 30 | `HAL/CMakeLists.txt` | 22 |
| 10 | `LowLevelAPI/llapi.c` | 645 | | 31 | `Config/SystemConfig.h` | 147 |
| 11 | `LowLevelAPI/llapi.h` | 72 | | 32 | `Include/stmp37xxNandConf.h` | 15 |
| 12 | `LowLevelAPI/CMakeLists.txt` | 6 | | 33 | `Include/stmp_NandControlBlock.h` | 105 |
| 13 | `boot/core/boot_manager.c` | 115 | | 34 | `llapi_code.h`（仓库根） | 104 |
| 14 | `boot/core/boot_manager.h` | 35 | | 35 | `VmMgr/vmMgr.c` | 1,065 |
| 15 | `boot/services/display_service.c` | 13 | | 36 | `VmMgr/vmMgr.h` | 61 |
| 16 | `boot/services/ftl_service.c` | 11 | | 37 | `VmMgr/mmu.c` | 552 |
| 17 | `boot/services/key_service.c` | 11 | | 38 | `VmMgr/mmu.h` | 54 |
| 18 | `boot/services/llapi_service.c` | 12 | | 39 | `VmMgr/mapList.c` | 33 |
| 19 | `boot/services/mtd_service.c` | 9 | | 40 | `VmMgr/mapList.h` | 26 |
| 20 | `boot/services/services.h` | 38 | | 41 | `VmMgr/CMakeLists.txt` | 10 |
| 21 | `boot/services/usb_service.c` | 9 | | | **合计** | **6,564** |

### 8.2 T2 结构化精读清单（9/9，共 12,262 行）

| 文件 | 行数 | 读取方式 |
| :--- | ---: | :--- |
| `VmMgr/tlsf/tlsf.c` | 1,015 | 配置/结构/参数（55-219）、`init_memory_pool`（440-501）、`get_used_size` 与 alloc/free/realloc（583-888）；其余上游模板未逐行 |
| `VmMgr/tlsf/tlsf.h` | 39 | 全文（API 契约） |
| `VmMgr/tlsf/target.h` | 12 | 全文（当前 `TLSF_USE_LOCKS=0` 不引入） |
| `VmMgr/minilzo.c` | 6,369 | LZO1X 配置/dict（4595-4740,4800-4920）、压缩（5185-5280）、解压 overrun 宏（5305-5444）、返回码（5730-5830） |
| `VmMgr/minilzo.h` | 106 | 全文（公开 API 与 `LZO1X_1_MEM_COMPRESS`） |
| `VmMgr/quicklz.c` | 851 | 符号级：`qlz_compress`(731)/`qlz_decompress`(811)/`QLZ_MEMORY_SAFE` 分支 |
| `VmMgr/quicklz.h` | 149 | 全文（级别/流缓冲/状态结构/API） |
| `VmMgr/lzoconf.h` | 453 | 符号级：`lzo_sizeof_dict_t`(326-327)、版本/配置宏 |
| `VmMgr/lzodefs.h` | 3,268 | 符号级：ARM 检测(830-834)、字节序/内存拷贝路径(2449-2472,2606-2620) |

### 8.3 交叉验证与合并者抽检

- 子审计额外通读 12 个支撑文件（1,636 行）用于跨模块契约核对：`Script/ldr_ld.script`、`Script/build_fw.bd`、`OSLoader/Config/FreeRTOSConfig.h`、`Scheduler/include/portmacro.h`、`Scheduler/porting/port.c`、`Scheduler/memMang.c`、`drivers/timer/timer_up.c`、`System/utils/sys_llapi.{c,h}`、`System/core/SysIRQ.c`、`System/core/main.c`、`System/kernel/.../portISR.c`。
- **合并者直接核对并确认的源码行**（本报告 `✔`）：`boot_manager.c:24-114`；`vectors.c:1-100,180-313`；`llapi.c:1-645` 中关键路径；`vmMgr.c:1-1009` 的变量/结构/save_cache_page/缺页主循环/校验函数；`mmu.c:1-60,140-219,440-552`；`msc_disk.c:160-229,300-409`；`start.c:1-90,90-149,315-374,378-507`；`debug.h`；`llapi_code.h`；`SystemConfig.h`；`vmMgr.h`；`mmu.h`；`mapList.h`；`interrupt_up.c`；`stmp_irqController.c`。
- **未做**：构建/运行/反汇编/寄存器手册核对；因此所有"实测/字节数/时序"类结论均为源码推导或标注估算。

---

## 9. 与基线、后续批次的衔接

- **基线**：本批资源数值与 `audit/00-baseline.md` 一致（`rom.elf text 90,873 / data 2,104 / bss 391,212 / dec 484,189`；SRAM 512 KiB）。VmMgr 静态 364,028 B 与 `.bss 391,212 B` 的差额 ≈27 KiB 属 llapi/vectors/队列/TCB 等，需批次 3 复核任务对象精确尺寸。
- **阶段 4 的可验证性**：缺页计数 `g_page_vrom/vram_fault_cnt`、压缩池 `zram_info`、MTD/ECC 计数均已存在，可作为 A/B 观测点；但需先完成 EMU-01（全链路冒烟）与 EMU-03（图形/按键自动化）才能端到端对照。
- **移交下一批的线索**（不属本批范围，批次 2 处理）：`FTL_up.c` 的 `FTL_Read/WriteSector` 扇区编号与 swap 区重叠（§6-3）、`mtd_up.c` 的 bounce 拷贝与 ECC 错误处理（§5-C5 的 720 行读错误丢弃）、`drivers/` 的 UART/LCD/MTD/KEY/电源实现、`Component3rd/tinyusb` 的 MSC 缓冲落点（§6-12）。
- **状态**：批次 1 T1/T2 覆盖 **100%**；阶段 1 总覆盖进度 41/139 T1 文件（29.5%）、9/356 T2 文件（2.5%）。下一批：批次 2「OSLoader 外设驱动与 HAL」（T1 30 文件/6,925 行 + T2 157 文件/118,163 行）。
