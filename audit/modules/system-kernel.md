# System 启动链、FreeRTOS 内核适配与内存管理（批次 3 审计报告）

- **仓库 / 基线**：`D:\github\HP39GLL\ExistOS-For-HP39GII`，分支 `upstream/build-125`，HEAD=`af6233575451e3a6420320223734e35674069d54`（工作树仅 `AGENTS.md`/`audit/`/`out/` 未跟踪，本报告为唯一新增被写文件）。
- **批次范围**：`audit/coverage.md` 批次 3 —— **T1 23 文件 / 2,987 行**（逐行精读）+ **T2 24 文件 / 24,079 行**（5 内核源 10,098 + 19 头文件 13,981，结构化精读）。
- **审计性质**：只读静态审计。本批**未构建、未运行模拟器、未反汇编**；未引用 git 历史 / 其它分支 / `out/` / 既有报告结论（零复用）。
- **数据来源**：本会话 3 份只读草稿（`_draft-sys-core-startup.md`、`_draft-sys-port-config.md`、`_draft-t2-freertos-sys.md`）+ 合并者本次源码抽检；格式与衔接参考批次 1 `osloader-core.md` §0/§8/§9 与批次 2 `osloader-drivers.md` §0/§5（C1-C10、C39、C42、C50）/§8.2/§8.3/§9（仅衔接，不复用结论）。批次 2 报告**已生成**（442 行；T1 30/30、T2 158/158；统一编号 C50/P12/W6/M11）。
- **标记说明**：`✔`=合并者本次直接核对该源码行；`○`=来自草稿行号、本次未重读；**待验证**=需构建/实测/数据手册/跨模块才能定性。
- **基线引用**：`audit/00-baseline.md`（`sys.elf` text 5,265,479 / data 4,948 / bss 28,960；vmROM 6M / vmRAM 200K；旧版模拟器冒烟至 `SYSTEM STATUS`，任务表 PrintTask/System/IDLE、`Allocate MEM:10/512 KB`、`SRAM Heap Pre-allocated: 11 KB`）。本文凡由源码推导的数值均标「推算」。

---

## 0. 结论摘要（先读这里）

1. **启动链闭合、可校验**：主核侧 `OSLoader/start.c:159-279`（magic→切 User 模式→`pc=bootAddr`）→ 客态 `_init`（`System/core/init.c:28-69`：清 BSS/拷 .data/手工跑 `.ctors`/读头 2 字）→ `main()`（`main.c:159-193`）→ `portISR.c:62-74` 启动首任务。交接只依赖 16B 头 + 4 个寄存器约定。✔
2. **客/宿边界干净**：客态零 MMIO，全部经 50 个 `swi #imm; bx lr` 薄包装（`System/utils/sys_llapi.c:12-18`）进入宿主；`0xEF` 快路径在宿主异常内联完成（`OSLoader/vectors.c:88-193`），`0xEE/0xAC/0` 走 8 深队列 + `vTaskSuspend`（`llapi.c:279,294`）。✔
3. **FreeRTOS 内核基本上游原样**：`queue.c` 与 OSLoader 对照副本逐字节相同，`tasks.c` 仅 11 行新增/27 行删除（栈 +16B 与 8B 对齐、栈顶 `ulStackDepth-2`、移除 TCB 内寄存器帧），`memMang.c` 为带本地补丁的 heap_3。✔
4. **最大性能结构瓶颈是临界区模型**：每次 `taskENTER/EXIT_CRITICAL` = 2 次慢速 SWI + 宿主入队 + `vTaskSuspend/vTaskResume`（`portmacro.h:240-241`、`portISR.c:118,135`、`sys_llapi.c:41`、`llapi.c:279,294,634`）；内核队列/信号量内部大量使用临界区（○）。✔/○
5. **5 条高严重度风险**：C1 慢速 SWI 队满静默丢（无错误码/无超时）；C2 临界区期间 tick 直接丢弃且不补偿、临界区计数双状态；C3 栈保护全关且 IRQ/SVC 共用 4KB `.sys_stack`；C4 伪 IRQ 上下文内 `printf`/`VROMIRQLoad`/`vTaskDelete`；P1 临界区 SWI 风暴。✔
6. **内存三套口径并存**：链接 200K@`0x02004000`、`BASIC_RAM_SIZE` 160K、宿主经 `ll_mem_phy_info` 报 `ZRAM_COMPRESSED_SIZE`=276K；`_sbrk` 上限 `0x02045000` 比链接窗口末端 `0x02036000` 高 **60KiB**，当前依赖宿主 VM_RAM 3MB VA + 按页后备才不立即越界（**待验证**）。✔/待验证
7. **C++ 严格红线未落实**：`System/CMakeLists.txt:73` 的 `-fno-exceptions` 是注释行，全仓无 `-fno-rtti`，且链接 `-lrdimon`（半主机 `BKPT` 风险）；`__cxa_atexit` 为空、静态析构永不执行。✔（行号）/待验证（是否进镜像）
8. **计数口径校准**：T2 以 `coverage.md` 的 **24 文件 / 24,079 行** 为准；草稿 `t2-freertos-sys` 的「25 文件/24,204 行」= 多计了属 T1 的 `FreeRTOSConfig.h`（126 行），实测为 24,205 行（1 行统计差），见 §8.2。
9. **多项关键语义只能实测**：22/20/21 字调账与向量 +4/+8、tick 实际精度、堆上界/分页后备、任务栈真实水位——均列入 §6，需模拟器 trace / 诊断构建。

---

## 1. 模块职责与关键文件 / 核心函数

| 文件 | 层 | 职责 | 核心函数（行号） |
| :-- | :-- | :-- | :-- |
| `System/core/init.c` | T1 | 客态 C 运行时入口：校验/清 BSS、LMA→VMA 拷 .data、跑 `.ctors`、读头 2 字、跳 main | `_init`（`:28`） |
| `System/core/main.c` | T1 | 客态内核初始化：注册 IRQ/SVC 栈与向量、取宿主内存信息、建根任务、启动调度器、钩子 | `main`（`:159`）、`main_thread`（`:135`）、`printTaskList`（`:52`）、`vTask1`（`:82`）、`enableMemSwap`（`:38`） |
| `System/core/SysIRQ.c` | T1 | 虚拟 IRQ/SWI 客态入口：上下文重建、号段分发、临界区计数存取 | `IRQ_ISR`（`:28`）、`SWI_ISR`（`:79`） |
| `System/core/VROMLoader.c/.h` | T1 | 客态 VROM 文件映射与缺页补页（当前为死代码，见 C13） | `VROMLoaderCreateFileMap`（`:39`）、`VROMIRQLoad`（`:136`） |
| `System/core/SystemConfig.c/.h` | T1 | `/existos_config.json` 配置读写 | `config_init/load/save`（`:50/:70/:135`） |
| `System/core/getentropy.c` | T1 | newlib `getentropy` 桩（LCG 伪随机） | `_getentropy`（`:3`） |
| `System/kernel/scheduler/freertos/port/port.c` | T1 | 任务初始栈帧（18 字）、启动/停止调度器、空 tick 定时器初始化 | `pxPortInitialiseStack`（`:73`）、`xPortStartScheduler`（`:153`） |
| `.../port/portISR.c` | T1 | 首任务启动、临界区进出（映射为 `ll_enable_irq`） | `vPortISRStartFirstTask`（`:62`）、`vPortEnterCritical`（`:116`） |
| `.../port/portmacro.h` | T1 | 类型/对齐/tick 宏、上下文恢复宏、临界区与让出宏 | `portYIELD`（`:194`）、`portRESTORE_CONTEXT`（`:109-153`） |
| `System/third_party/freertos/include/FreeRTOSConfig.h` | T1 | 内核裁剪配置（tick 100Hz、优先级 5、栈溢出检查 0 等） | 宏配置（`:44-124`） |
| `System/CMakeLists.txt` | T1 | 客态镜像构建、裁剪开关、链接与签名打包 | `sys.elf`（`:50`）、`ExistOS.sys` 链（`:109-119`） |
| `System/utils/sys_llapi.c/.h` | T1 | 50 个 `swi` 薄包装（慢/快/应用三段） | `DECDEF_LLSWI`（`.c:13`） |
| `System/utils/newlib_stub.c` | T1 | `_sbrk` 双段堆、`--wrap=malloc/free`、ENOTSUP 桩、`abort/_exit` | `_sbrk`（`:34`）、`__wrap_malloc`（`:185`） |
| `System/utils/{atexit,pure_virtual}.cpp`、`sym_def.c`、`debug.h` | T1 | C++ 运行时桩、符号保留 hack、PANIC/ASSERT 宏 | 见 §2.5 |
| `System/utils/basic_api.c/.h`、`test.cpp` | T1 | 1bpp 帧缓冲绘制/按键 API、KhiCAS 胶水 | `api_vram_*`、`api_get_key`、`testcpp` |
| `memMang.c`、`tasks.c`、`queue.c`、`list.c`、`stream_buffer.c` | T2(5) | FreeRTOS 10.4.3 内核对象与 heap_3（`memMang.c:2` 标 10.3.1） | `pvPortMalloc`（`memMang.c:58`）等 |
| 其余 19 个 `include/*.h` | T2(19) | FreeRTOS 10.4.3 上游头（含本地 `SysConf.h`：RAM/栈/文件系统裁剪） | — |

---

## 2. 数据流与控制流

### 2.1 宿主 → 客态启动交接（✔）

- 宿主 `System()` 任务：`bootAddr=VM_ROM_BASE(0x00100000)`（`OSLoader/start.c:160`）→ 16B 头 magic 检查（`:216`）→ `bootAddr += 4` 跳过 4 个字（`:248`）→ 切 User 模式（`:260-263`）→ 临时 `r13=0x0203FFC0`（`:265-267`，`_init` 随后覆盖）→ `r0=0, r1=0x02323000(machine id), r2=atags`（`:269-275`）→ `mov pc,r4`（`:277-279`）。
- 客态 `_init` 位于 `.init.text`（`Script/sys_ld.script:8,13-17`）：头 4 字 `0xEF5AE0EF/0xFECDAFDE/0/0`（`init.c:31-34`）→ `r13=&SYSTEM_STACK`（`:36`）→ 清 BSS（`:40-42`）→ `__init_data→.data`（`:44-48`，链接脚本 `:82-92`）→ 手工遍历 `.ctors`（`:54-60`，`__libc_init_array` 在 `:52` 被注释）→ 头[2]→`g_system_in_emulator`、头[3]→`g_system_symtab_hash`（`:62-63`）→ `main()`（`:65`）。头[3] 由签名工具回填（`tools/sys_signer/main.c:129`）。
- `main()`：注册 `ll_set_irq_stack(&SYSTEM_STACK)`、`ll_set_irq_vector(IRQ_ISR+4)`、`ll_set_svc_stack(&SYSTEM_STACK-0x500)`、`ll_set_svc_vector(SWI_ISR+4)`（`main.c:162-165`）→ 关 IRQ（`:166`）→ 关自动降频（`:168`）→ 两次取宿主内存信息（`:171-174,183-188`）→ `VROMLoader_Initialize()`（`:176`，仅 printf）→ 建 PrintTask(prio 4)/System(prio 2)（`:190-191`）→ `vTaskStartScheduler()`（`:193`）→ 返回后 `symtab_def()` 死循环（`:195-198`，`sym_def.c:2-31` 的 `b <sym>` 保留 hack）。
- 首任务：`vPortISRStartFirstTask` 从 `pxCurrentTCB[0]` 取帧、`+=18*4`、读 nesting（`portISR.c:66-70`）→ `ll_set_timer(true,1000/configTICK_RATE_HZ=10ms)`（`:72`）→ `ll_set_context(SPSR 指针,true)`（`:73`）；首任务即 `main_thread`（`main.c:135`）→ `SystemUIInit/SystemFSInit/crash_log_init`（`:139-144`）。

### 2.2 IRQ / SWI 注入代换（✔）

- **慢 SWI**：客态 `swi #0xEEXX`（`sys_llapi.c:16`）→ 宿主 `arm_vector_swi` 从 `PC-8` 取 imm24（`vectors.c:219`）→ `0xEE/0xAC/0` 打包 `{task,SWINum,para0-3,sp,pRet}` 入 8 深 `LLAPI_Queue`（`llapi.c:279`；`vectors.c:195-207`）→ 宿主 `LLAPI_Task` `vTaskSuspend(调用任务)`（`llapi.c:294`）→ switch 执行驱动（`:295-632`）→ `vTaskResume`（`:634`）。**同步阻塞、无超时**。
- **未命中号段**落入 `default` → `vm_save_context()+vm_jump_svc()`（`llapi.c:620-631`），把调用注入为客态 SVC，由客态 `SWI_ISR` 处理（`SysIRQ.c:79-121`）；客态仅处理 opcode 0（`vTaskSwitchContext`）、`SYS_APP_EXIT`（`vTaskDelete(NULL)`）、`SYS_APP_SLEEP_MS`（空，`vTaskDelay` 被注释），其余忽略（`:95-109`）。
- **IRQ**：宿主 10ms 软件定时器 `tickTimer`（`llapi.c:140-150,281`）→ `LLIRQ_Queue`（32 深，`:280`）→ `LLIRQ_task` 以 `vTaskDelay(2)` 轮询直到 `!g_vm_in_pagefault && vm_enable_irq && !vm_in_exception`（`:207-256`）→ `vm_save_context()+vm_jump_irq()+vm_set_irq_num()`（`:249-251`；`:100-138`）。客态 `IRQ_ISR`：`ll_get_context(17 字)`（`SysIRQ.c:34`）→ 在被打断任务栈上重建 17 字帧 + 1 字 nesting（`:36-41`）→ 分发 TIMER/KEYBOARD/MMU（`:44-64`）→ 回退 22 字、取 nesting（`:66-71`）→ `ll_restore_context`（`:72`）→ 兜底 `while(1)`（`:74-75`）。
- **缺页注入**：宿主 `vmMgr.c:885-893` 在 `MAP_PART_SYS` 失败时 `vm_set_irq_num(LL_IRQ_MMU, virtAddr, 0, 0)`；客态 `case LL_IRQ_MMU` 调 `VROMIRQLoad`（`SysIRQ.c:58-60`），但该映射表永为 NULL（见 C13），实际缺页全部由宿主处理，客态只做一次空上下文往返。

### 2.3 tick 与调度（✔）

- 客态 100Hz（`FreeRTOSConfig.h:51`）→ 宿主定时器 10ms（`portISR.c:72`、`llapi.c:281`）；宿主自身 tick 1000Hz（`OSLoader/Config/FreeRTOSConfig.h:51`）。
- 注入链：`tickTimer` 仅在 `vm_enable_irq==true` 时入队（`llapi.c:145-149`）→ `LLIRQ_task` → 客态 `Timer_Count++`、`xTaskIncrementTick()`、必要时 `vTaskSwitchContext()`（`SysIRQ.c:45-51`）→ `ll_restore_context`。`Timer_Count` 同时供运行时统计（`FreeRTOSConfig.h:75-78`；`SysIRQ.c:16,46`）。
- 显式让出：`portYIELD()`=`SWI 0`（`portmacro.h:194`）→ 宿主 default 注入 SVC（`llapi.c:620-631`）→ 客态 SWI_ISR case 0 → `vTaskSwitchContext()`（`SysIRQ.c:97-99`）。即一次让出 = **两级软件异常往返**。
- 兼容性注意：`portYIELD_FROM_ISR()` 为无参宏且直接调用 `vTaskSwitchContext()`（`portmacro.h:193`），与 10.4.3 的 ISR 调用约定不匹配；内核/应用无调用点（○）。

### 2.4 堆与栈建立（✔）

- 链接布局：`vmRAM 200K@0x02004000`、`vmROM 6M@0x00100000`（`sys_ld.script:3-4`）；`.sys_stack` 固定 4KB、`SYSTEM_STACK` 为栈顶（`:104-108`）；`.heap` 只定义 `__HEAP_START`（`:109-112`）。
- 单一分配池：`pvPortMalloc`（`memMang.c:58-85`，heap_3）→ libc `malloc` → 链接期 `--wrap=malloc`（`System/CMakeLists.txt:55`）→ `__wrap_malloc`（`newlib_stub.c:185-195`，`vTaskSuspendAll`+`_malloc_r`）→ `_sbrk`（`:34-75`）。`__wrap_free` 对称（`:197-205`）。idle 任务用静态 TCB/栈（`memMang.c:128-147`；`task.c` 静态创建路径 ○）。
- `_sbrk`：从 `&__HEAP_START` 起，限 `RAM_BASE+OnChipMemorySize`（`:42-59`）；启用 swap 时越界后把 heap 指针直接切到 `RAM_BASE+OnChipMemorySize` 并再长到 `+SwapMemorySize`（`:44-50,60-68`）；失败打印（`ll_put_str`）后返回 `-1` 并置 `errno=ENOMEM`（`:53-55,63-65,74`）。
- 任务初始栈帧：`pxPortInitialiseStack` 生成 `{nesting,SPSR,R0-R14,retaddr=pxCode+4}` 共 18 字，`SPSR=0x10`（`port.c:73-150,89,129,143`）；`tasks.c` 为栈多申请 16B 并向上取 8 字节对齐（`:766-775`），栈顶改为 `ulStackDepth-2`（`:866`，注释 `//!! fix for sprintf float`）。
- 栈尺寸：`.sys_stack` 4KB 由 IRQ（顶）与 SVC（顶-0x500）共用（`main.c:162-165`）；任务栈 PrintTask 400 字、System 400 字（`main.c:190-191`）、UICore 800 字（`SystemUI.c:299`）、Idle 400 字静态（`memMang.c:134`）。`configMINIMAL_STACK_SIZE=400`（`FreeRTOSConfig.h:53`）。

### 2.5 日志与崩溃通道（✔）

- `printf` → newlib → `_write_r(fd<3)` → `ll_put_str2`（`System/filesystem/warpper.c:48-57`）→ 宿主逐字节 `putchar`/CDC，单串上限 400 字符（`llapi.c:383-413,386`）。
- PANIC/ASSERT/STACK_OVERFLOW/OUT_OF_MEMORY 统一到 `crash_handler`（`debug.h:7-21`）；`configASSERT→vAssertCalled`（`main.c:205-207`）、malloc 失败钩子 `UI_OOM()`+`OUT_OF_MEMORY`（`main.c:217-222`）、栈溢出钩子（`main.c:201-203`，**因 overflow=0 永不触发**）。
- `crash_handler`/`CrashLog.c` 属批次 4 范围（本批仅登记调用面，不引用其结论 ○）；崩溃路径栈开销与 `fflush` 缺失列入 §6/§9。

---

## 3. 资源占用（标注推算；基线数值引 `00-baseline.md`）

### 3.1 静态 RAM / BSS（基线口径）

| 项 | 值 | 证据 |
| :-- | ---: | :-- |
| `.data` / `.bss`（含 `.sys_stack` 4,096） | 4,948 / 28,960 B | `00-baseline.md:112-113` |
| 链接窗口已用（`.data+.bss`） | 33,908 B（200K 的 16.6%） | 基线 §5.1 |
| 源码级静态项 | `pcWriteBuffer[4096]`（`main.c:51`）、`irq/swi_saved_context[32]` 各 128B（`SysIRQ.c:21-22`）、idle 栈 1,600B（`memMang.c:134`）、`g_config`（`SystemConfig.c:10`） | ✔ |
| 内核/队列对象 | TCB（含 `_reent`，`configUSE_NEWLIB_REENTRANT=1`）、`LLAPI_Queue` 8、`LLIRQ_Queue` 32（宿主侧）、ready/blocked 链表 | `FreeRTOSConfig.h:70`、`llapi.c:279-280`；尺寸待实测 |

### 3.2 三套内存口径对照（★待验证重点）

| 口径 | 值 / 范围 | 出处 | 关系与问题 |
| :-- | :-- | :-- | :-- |
| 链接窗口 vmRAM | 200K @`0x02004000`…`0x02036000` | `sys_ld.script:3` | 客态静态段+栈+堆声明窗口 |
| 基本 RAM | `BASIC_RAM_SIZE`=160K，`BASIC_HEAP_END=0x02028000` | `SysConf.h:16-18` | 注释称 KhiCAS/应用栈默认从此区分配（`SysConf.h:21-42`），但 `_sbrk` 只用它作初值 |
| 宿主报告可用内存 | `ZRAM_COMPRESSED_SIZE`=(292-160-40)×1024×3 = **282,624B=276KiB** | `OSLoader/Config/SystemConfig.h:42,49-52`、`llapi.c:607-618` | 实际写入 `OnChipMemorySize`（`main.c:171-174,183-188`），决定 `_sbrk` 上限 `0x02045000` |
| swap | `ll_mem_swap_size()` 在 `SEPARATE_VMM_CACHE` 下返回 `VM_RAM_SIZE`=3MB（仅当 swap 开启） | `vectors.c:150-162`、`OSLoader/Config/SystemConfig.h:101-102` | 与 `SwapMemorySize/SIZE_SWAPAREA_MB` 口径需批次 1/5 复核（**待验证**） |
| 宿主物理 SRAM | 512K，另设模式栈 0x7EFFC–0x7FFFC（约 4KB） | `OSLoader/Config/SystemConfig.h:8,16-24`、`OSLoader/boot/core/boot_manager.c:65-97` | 宿主 `.bss≈382K`（基线），guest 页由 VmMgr 管理（批次 1） |

**推算**：按基线 heap 起点 `0x0200c2d0`，链接窗口内堆余量约 166KiB（基线 §5.1 记录 166,892B）；而 `_sbrk` 允许到 `0x02045000`，即**多出 60KiB**——该段位于 vmRAM 200K 窗口之外、但仍在宿主 `VM_RAM 3MB` VA 内，依赖宿主按页后备，是否安全**待验证**（V6）。
**基线旁证**：旧版模拟器冒烟 `SRAM Heap Pre-allocated: 11 KB`（`00-baseline.md:218`）与本节启动期推算（PrintTask/System/UICore 栈 6.4KB + TCB/reent）量级一致；但同日志 `Allocate MEM:10/512 KB` 的 512KB 来自 **fixture OSLoader**（非本构建），与当前源码 276K 口径不一致，须待 EMU-01 全链路复核（**待验证**）。

### 3.3 任务栈与上下文帧（推算）

| 任务 / 帧 | 尺寸 | 证据 | 备注 |
| :-- | ---: | :-- | :-- |
| Idle | 400 字=1,600B，BSS 静态 | `memMang.c:133-134,141,146` | 零 malloc 启动 |
| PrintTask / System | 各 400 字=1,600B，堆 | `main.c:190-191` | 基线冒烟该列 356/380 字为**剩余高水位**（`tasks.c:3799-3811`），即启动初期仅用 44/20 字 |
| UICore | 800 字=3,200B，堆 | `SystemUI.c:299` | 优先级表达式异常见 C11 |
| KhiCAS | `KhiCAS_STACK_SIZE`=24×1024 **作为字**传入=96KB | `main.c:132`、`SysConf.h:45` | `StartKhiCAS()` 已被注释（`main.c:146`），一旦启用严重挤压 276K 堆 |
| 异常帧 | 17 字上下文+1 字 nesting=72B；IRQ 预留/回退 22 字、SVC 预留 20/回退 21 字 | `SysIRQ.c:36-41,67,86-92,113`、`portISR.c:67` | 调账不对称，语义**待验证**（V2） |
| `.sys_stack` | 4KB；IRQ 顶=`SYSTEM_STACK`，SVC 顶=顶-0x500 | `sys_ld.script:104-108`、`main.c:162-165` | 两者非并发注入（宿主串行），但仅隔 1,280B 且无溢出检测 |

**SWI 调用深度（推算）**：客态单执行流；一次慢 SWI 在宿主最多产生 1 次挂起/恢复；客态处理虚拟 SVC 时再发 `ll_get/restore_context` 等慢 SWI，最坏嵌套约 2–3 级；宿主 `vm_saved_context[17*5]` 为 LIFO 5 帧且只在 `get_saved_context` 出栈（`llapi.c:44-47,85-98`），超深时 `isSaved` 仅打印告警不中止（`:52-58`）——无硬上限保护（**待验证** V4）。

---

## 4. 优点（带证据）

1. **客/宿隔离彻底**：客态零 MMIO、零特权指令，全部收敛为 50 个 `swi` 包装（`sys_llapi.c:12-18`）；快/慢/应用三段号（`llapi_code.h:7-10`）按访问频率分层，思路正确。✔
2. **FreeRTOS 移植面极薄**：内核源几乎原样（`queue.c` 与对照副本 diff=0；`tasks.c` 仅 11/27 行差异）；`configUSE_PORT_OPTIMISED_TASK_SELECTION=1` 的 CLZ 实现齐全（`portmacro.h:249-259`）。✔
3. **单一堆 + 静态 idle**：heap_3 复用 newlib（`memMang.c:29-38`），idle 任务零 malloc（`:128-147`），启动期 OOM 概率低；`--wrap` 使全镜像 malloc/free 串行化（`newlib_stub.c:185-205`）。✔
4. **运行时可观测性已具备**：trace facility + 运行时统计 + `vTaskList` 已接通（`FreeRTOSConfig.h:56,71,124`；`main.c:52-87`），基线冒烟已输出任务表与内存行。✔
5. **省电接口明确**：idle hook 直达宿主 `ll_system_idle()`（`main.c:109-111`），无 tickless 复杂度（代价见 W1）。✔
6. **崩溃现场统一落盘**：PANIC/ASSERT/OOM/栈溢出宏统一到 `crash_handler`（`debug.h:7-21`），比直接死机更利于现场（实现质量属批次 4）。✔/○
7. **构建产物链完整**：`size`→`objcopy`→`nm` 符号表→`sysigner` 签名（`System/CMakeLists.txt:109-119`），头 4 字契约由签名工具与宿主双向校验。✔
8. **链接布局标准**：`.data` LMA/VMA 分离（`sys_ld.script:82-92`），`-nostartfiles` 下用自写 `.ctors` 循环替代 CRT（`init.c:52-60`）。✔

---

## 5. 缺点与风险（统一编号；严重度=高/中/低；✔/○/待验证）

### 5.1 正确性（C）

| 编号 | 严重度 | 问题与结论 | 证据 | 标记 |
| :-- | :-- | :-- | :-- | :-- |
| C1 | 高 | 慢速 SWI **队满静默丢**：`xQueueSendFromISR` 返回值被忽略且 case 无 `break` 落穿到 `vTaskSwitchContext()`；队列仅 8 深；guest 侧无错误码/无超时，失败分支只 `break` 不写 `pRet` → 应用拿到陈旧 R0 且不可感知 | `OSLoader/vectors.c:207-209`、`llapi.c:279,294,455-457,520-523,620-631,634`、`sys_llapi.c:12-18` | ✔ |
| C2 | 高 | **tick 丢弃 + 临界区双状态**：宿主 `tickTimer` 见 `vm_enable_irq==false` 直接不入队、不补 tick；guest 临界区=`ll_enable_irq(false)` 慢 SWI；`ulCriticalNesting`（全局）与 TCB `uxCriticalNesting`（`portCRITICAL_NESTING_IN_TCB=1`）不同步，恢复时以栈上值回填 → 临界区保护存在裂口（条件性） | `llapi.c:140-150,325-328,354-364`、`portISR.c:46,116-138`、`SysIRQ.c:66-72,112-117`、`FreeRTOSConfig.h:73`、`tasks.c:271-273,954-958`（○） | ✔/○ |
| C3 | 高 | **栈保护全关**：`configCHECK_FOR_STACK_OVERFLOW=0`、`INCLUDE_uxTaskGetStackHighWaterMark=0`，`vApplicationStackOverflowHook` 成死代码；4KB `.sys_stack` 由 IRQ/SVC 共用且无哨兵；每异常还把 17+1 字压到任务栈 | `FreeRTOSConfig.h:68,110`、`main.c:201-203`、`SysIRQ.c:36-41,86-92`、`sys_ld.script:104-108` | ✔ |
| C4 | 高 | **伪 IRQ 上下文内做阻塞/非重入操作**：按键 IRQ 分支直接 `printf`（跨 VM `_write_r`→`ll_put_str2`）；MMU IRQ 调 `VROMIRQLoad`；SWI 分支在异常上下文 `vTaskDelete(NULL)`；`IRQ_ISR` 的 `naked` 属性被注释（当前普通函数），完全依赖宿主注入约定 | `SysIRQ.c:27-28,53,58-60,100-101`、`warpper.c:48-57`、`llapi.c:383-413` | ✔ |
| C5 | 中 | **三套内存口径 + 堆越过链接窗口**：`_sbrk` 上限 `0x02045000`（276K）比链接窗口末 `0x02036000` 高 60KiB；从片上堆跳到 swap 基址会破坏 newlib malloc top-chunk 连续性（推演）；`emergencyBuffer()` 固定 `0x0201FC00` 落在堆可分配区间 | `sys_ld.script:3`、`SysConf.h:16-18`、`OSLoader/Config/SystemConfig.h:51-52`、`llapi.c:607-618`、`newlib_stub.c:42-50,43`、`UICore.h:42-44` | ✔/待验证 |
| C6 | 中 | **启动头校验/emulator 标志**：宿主用 `&&`（签名工具用 `||`）→ 仅一个字损坏仍可能跳入客态；头[2] 全仓无写入点 → `g_system_in_emulator` 真机恒 0、模拟器是否 patch **待验证**；`check_emulator_status()` 定义后无调用者（死代码） | `OSLoader/start.c:216`、`tools/sys_signer/main.c:117-121,129`、`init.c:15,31-34,62`、`main.c:31,116,224-264` | ✔ |
| C7 | 中 | **`_init` naked 函数含 C 控制流**（for 循环、函数指针调用、`main()`；GCC 仅保证 basic asm，无 prologue/epilogue，局部变量溢出即破坏上下文）；`.sysinfo` 段名与链接脚本 `.sysinfo.data` 不匹配 → 只读字符串进 orphan 段 | `init.c:26,28-69`、`sys_ld.script:19-23` | ✔ |
| C8 | 中 | **任务栈对齐补丁释放错指针**：栈多申请 16B 后把 `pxStack` 上移到 8B 边界再存 TCB；删除任务时 `vPortFree(pxTCB->pxStack)` 释放对齐后指针而非原指针（当前 malloc 通常 8B 对齐而未爆发，属脆弱补丁） | `tasks.c:766-775,784,790,3968,3980` | ✔ |
| C9 | 中 | **帧调账/向量偏移魔法数且不对称**：IRQ 预留 22/回退 22、SVC 预留 20/回退 21、标准帧 18；guest 报 `IRQ_ISR+4`、`SWI_ISR+4`，宿主对 SVC 再加 +4（终值 `SWI_ISR+8`）；`case LL_IRQ_MMU` 缺 `break` 落穿 default；`LL_IRQ_SERIAL` 客态无 case 静默丢 | `SysIRQ.c:37,58-63,67,87,113`、`main.c:163,165`、`llapi.c:301,309`、`portISR.c:67`、`llapi_code.h:92-95` | ✔/待验证（语义） |
| C10 | 中 | **C++ 红线未落实**：`-fno-exceptions` 仅以注释存在于 `System/CMakeLists.txt:73`，全仓无 `-fno-rtti`，且链接 `-lrdimon`（半主机 `BKPT 0xAB` 风险）；`__cxa_pure_virtual` 仅 printf+死循环、`__cxa_atexit` 空实现、静态析构永不执行（`__libc_init_array` 被注释） | `System/CMakeLists.txt:73,79`、`pure_virtual.cpp:9-12`、`atexit.cpp:12-14`、`init.c:52-60` | ✔（行号）/待验证（镜像影响） |
| C11 | 中 | **UI 任务优先级表达式下溢**：`configMAX_CO_ROUTINE_PRIORITIES-3`=2-3=-1 → 传入 `UBaseType_t` 为 0xFFFFFFFF，被内核静默钳到 4（最高档），与作者意图及 PrintTask 同级 | `SystemUI.c:299`、`FreeRTOSConfig.h:52,86-87`、`tasks.c:926-929` | ✔（证据行；文件属批次 4） |
| C12 | 中 | **配置/熵源静默缺陷**：`f_read` 后先写 `buffer[bytes_read]` 再判 `res`；值截断静默；`dirty` 字段只置不读；`_getentropy` 固定种子 LCG 且 `static seed` 非线程安全 | `SystemConfig.c:13-15,30-31,41-42,66,82,89-93`、`SystemConfig.h:27`、`getentropy.c:15-20` | ✔ |
| C13 | 低 | **VROM 客态加载器三缺陷且当前为死代码**：`VROMMapCheck` 非 void 无 return 且只检查有 next 的节点；`VROMLoaderDeleteMap` 删中间节点即截断后继链表；`VROMIRQLoad` 无返回、忽略 I/O 返回值与页对齐；`CreateFileMap` 仅被未编译的 `System/disable/*` 引用 → `vmmap_list` 永为 NULL | `VROMLoader.c:18-37,110-143`、`VROMLoader.h:6`、`System/CMakeLists.txt:29-40`、`SysIRQ.c:58-60` | ✔ |
| C14 | 低 | **未实现号段与 basic_api 边界**：`LL_SWI_PWR_RESET/HIBERNATE` 已定义但 host/guest 均无实现（落 default 注入 SVC→被忽略）；`SYS_APP_SLEEP_MS` 空实现；HLine/VLine 端点判断可疑、负坐标不校验、127/128 行口径混用、`abs` 宏双求值、字体宽 5 与 8 不一致 | `llapi_code.h:44-46`、`llapi.c:620-631`、`SysIRQ.c:103-108`、`basic_api.c:17,44,85,147,156,178,225-226,250-252` | ✔（缺失）/待验证（坐标语义） |

### 5.2 性能（P）

| 编号 | 严重度 | 问题与结论 | 证据 | 标记 |
| :-- | :-- | :-- | :-- | :-- |
| P1 | 高 | **临界区风暴**：每次临界区进出 = 2 次慢速 SWI（0xEE07）× 宿主入队 + 挂起/恢复调用任务；内核队列/信号量内部 40+ 处临界区（○），相对裸机 CPSR 关中断数量级放大 | `portmacro.h:240-241`、`portISR.c:116-138`、`sys_llapi.c:41`、`llapi.c:279,294,634`、`queue.c`（○） | ✔/○ |
| P2 | 中 | **tick 路径极重**：宿主 1000Hz tick + 10ms 软件定时器 → 32 深 IRQ 队列 → `LLIRQ_task` 2 tick 轮询 → guest 17 字上下文复制 + 调度 → 2 次排队 SWI（get/restore context） | `llapi.c:281,207-256,249-251`、`portISR.c:62-74`、`SysIRQ.c:34-72`、`OSLoader/Config/FreeRTOSConfig.h:51` | ✔ |
| P3 | 中 | **慢 SWI 同步跨 VM 往返、无批量**；printf 逐字符进宿主 `putchar`，单串 400 字符上限 | `llapi.c:383-413,386`、`vectors.c:195-211` | ✔ |
| P4 | 中 | **PrintTask 以最高优先级每 10s 全量输出**：`vTaskList`+运行时统计 + `sprintf` 写 4KB 全局缓冲 + 连续 printf（产品态无必要） | `main.c:51,52-87,190`、`FreeRTOSConfig.h:56,71,124` | ✔ |
| P5 | 中 | **忙等消耗**：`softDelayMs` 自旋等时基；`api_get_key(-1)` 无延时自旋（依赖 10ms tick 抢占，阻止 idle 省电） | `main.c:89-94`、`basic_api.c:250-252`、`main.c:109-111` | ✔ |
| P6 | 低 | **ROM/代码体积**：`--gc-sections` 关闭；`stream_buffer.c`（1,314 行）无外部调用者仍编入；统计/打印/crash 代码全进生产镜像 | `System/CMakeLists.txt:56,33`、`stream_buffer.c`（○ 调用面） | ✔/○ |

### 5.3 功耗（W）

| 编号 | 严重度 | 问题与结论 | 证据 | 标记 |
| :-- | :-- | :-- | :-- | :-- |
| W1 | 中 | **常驻唤醒源多**：guest 100Hz tick、host 1000Hz tick + 10ms 定时器、LLIRQ 2 tick 轮询；未启用 tickless，省电仅靠 idle hook | `FreeRTOSConfig.h:51`、`OSLoader/Config/FreeRTOSConfig.h:51`、`llapi.c:233-240,281`、`main.c:109-111` | ✔ |
| W2 | 中 | **启动即关自动降频**：`ll_cpu_slowdown_enable(false)`，到 UI 阶段才按配置恢复；叠加 PrintTask/忙等拉高空闲功耗 | `main.c:168`、`UICore.cpp:1113-1116`（GBK 解码读取） | ✔ |
| W3 | 低 | **易变状态写 Flash**：充电状态等每次 setter 都 `config_save()`（FAT create/write，失败再 unlink）→ 写放大与寿命损耗 | `SystemConfig.c:135-169,203-216,222-225` | ✔ |

### 5.4 可维护性（M）

| 编号 | 严重度 | 问题与结论 | 证据 | 标记 |
| :-- | :-- | :-- | :-- | :-- |
| M1 | 中 | **内存常量分裂**：链接 200K、BASIC 160K、宿主 276K（3:1 假设）、VM_RAM 3MB、swap 口径；guest/host 各一份同名不同义的 `SystemConfig.h`，无共享头 | `sys_ld.script:3`、`SysConf.h:16-18`、`OSLoader/Config/SystemConfig.h:42,51-52,101-102`、`vectors.c:150-162` | ✔ |
| M2 | 中 | **FreeRTOS 版本混装 + 私改无补丁标记**：core 头 10.4.3 LTS Patch2，`memMang.c:2`/`FreeRTOSConfig.h:2` 标 10.3.1；`tasks.c` 有 `+16`/8B 对齐/`ulStackDepth-2` 私改，仅 `//!!` 注释 | `tasks.c:2,766-775,866`、`memMang.c:2`、`FreeRTOSConfig.h:2` | ✔ |
| M3 | 中 | **魔法数与调试残留**：`9999` 初值、18/20/21/22 字、`0x500`、向量 +4、`0x00FFFFFF`、`33*1024`、页 2048；`port.c:78` 每次建任务 printf（`%d` 传指针）、`mov r0,r0`×3、注释代码 | `portISR.c:46`、`SysIRQ.c:30-32,37,67,80-82,87,94,113`、`main.c:164`、`port.c:78`、`llapi.c:474,521,546` | ✔ |
| M4 | 中 | **分层破坏与契约重复**：`FreeRTOSConfig.h:31`/`portmacro.h:58` 反向 include `sys_llapi.h`；`sys_llapi.h` 与 `sys_llapi.c` 各自维护 **50** 条 `DECDEF_LLSWI`（易漂移、无生成机制） | `FreeRTOSConfig.h:31`、`portmacro.h:58`、`sys_llapi.c:12-18`、`sys_llapi.h`（实测 50/50） | ✔ |
| M5 | 中 | **死代码/无效配置**：`configUSE_TIMERS=0` 但 `TIMER_*`/`INCLUDE_xTimerPendFunctionCall` 仍定义；`configAPPLICATION_ALLOCATED_HEAP=1` 对 heap_3 无效；`vApplicationGetTimerTaskMemory` 无调用；`check_emulator_status()` 无调用；VROMLoader 死路径；`getentropy.c` 被两次加入源列表 | `FreeRTOSConfig.h:63-66,80,114`、`main.c:209-215,224-264`、`System/CMakeLists.txt:29,41-42`、`VROMLoader.c` | ✔ |
| M6 | 低 | **命名/注释/编码**：`g_ket_press`；`SysConf.h` 与 `SystemUI.h` 的 `INDICATE_*` 重复；`SysConf.h:21-42` 注释 "~400KB/~240KB" 与实际 200K/160K 不符；GBK 文件（`UICore.cpp`、`UI_Chinese.h`）与 `CrashLog.h` 双重编码（批次 4） | `SysIRQ.c:19`、`SysConf.h:4-10,21-42`、`SystemUI.h:7-13`（○）、`00-baseline.md:240` | ✔/○ |
| M7 | 低 | **移植层与 10.4.3 约定不一致**：`portYIELD_FROM_ISR` 无参宏、`portSET/CLEAR_INTERRUPT_MASK_FROM_ISR` 未实现回退 no-op、`portBASE_TYPE`/`BaseType_t` 类型不一致、`THUMB_INTERWORK` 分支未启用 | `portmacro.h:77,80,193,207-235`、`FreeRTOS.h:303-309`、`portISR.c:85-110` | ✔ |

**统计**：C 14（高 4 / 中 7 / 低 3）、P 6（高 1 / 中 4 / 低 1）、W 3（中 2 / 低 1）、M 7（中 5 / 低 2）；**高严重度合计 5**。

---

## 6. 疑点与待验证项（含验证方法）

| 编号 | 疑点 | 验证方法 |
| :-- | :-- | :-- |
| V1 | tick 实际精度与丢失：临界区期间宿主直接丢 tick、不补偿；`vTaskDelay(100)` 是否达 1s？ | 模拟器 trace/GPIO 翻转 + 客态计 tick 计数器；对照 host `ll_set_timer` 周期 |
| V2 | IRQ 22/20/21 字调账与向量 `+4`/`+8` 的真实语义（是否存在每异常 4B 错位） | `hbreak`/dump R15、SP；或在 SysIRQ 前后插内存断点；先用 `sizeof` 常量+断言固化再实测 |
| V3 | 临界区内 yield 时 `ulCriticalNesting` 是否丢失、实际后果 | 临时插桩 + 构造 queue/semaphore 调用；观察 `ll_restore_context` 的 `en_IRQ` 与后续中断使能 |
| V4 | `LLAPI_Queue`/`LLIRQ_Queue` 是否会满；`vm_saved_context[17*5]` 是否会溢出；IRQ 注入对在途慢调用是否安全 | 长临界区 + 高频 `ll_*` 压力；宿主侧加计数（需改代码→阶段 4）；观察 `isSaved` 告警日志 |
| V5 | 真实栈水位：4KB `.sys_stack`、400 字任务栈、crash 路径余量 | 诊断构建打开 `configCHECK_FOR_STACK_OVERFLOW=2`/`INCLUDE_uxTaskGetStackHighWaterMark=1`，跑 UI/FS 压力后读高水位 |
| V6 | 堆真实上界与分页后备：276K 压缩口径 vs 200K 链接窗口；`_sbrk` 跳 swap 区后 malloc 是否仍正确；`ll_mem_swap_size` 返回 3MB 与 swap 文件容量关系 | 诊断构建记录 `__HEAP_START/0x02045000/brk`；逐步压力分配至失败；启用 swap 后重复；需 EMU-01 全链路 |
| V7 | `emergencyBuffer()` 固定地址（`RAM_BASE+…-33K`=`0x0201FC00`）与堆是否实际重叠 | OOM 场景实测；或在 emergencyBuffer 前后写哨兵检查 |
| V8 | 头[2]（emulator 标志）由谁写入 | dump `_init` 前 16B：真机镜像 vs 模拟器加载后；检查 EmuGII/旧模拟器加载逻辑（仓外） |
| V9 | `-lrdimon` 是否真的引入半主机 `BKPT 0xAB`；异常/RTTI 是否进入镜像 | 构建后 `readelf -s`/map 查 `_write/_sbrk/__cxa_throw/_ZTI` 符号；objdump 查 BKPT（需构建产物，阶段 2/6） |
| V10 | `configASSERT` 生产常开；断言发生在 IRQ/SWI/Flash 忙时是否二次故障 | 注入断言做故障实验；评估发布配置是否应关闭 |
| V11 | `LL_IRQ_MMU` 在客态 VROM 加载器为死代码时是否仍必要（可省一次空上下文往返） | 宿主侧确认缺页处理已完整（批次 1 已报 `g_vm_in_pagefault` 清零问题）；模拟器统计 MMU IRQ 次数 |
| V12 | 优先级 -1 钳位后的实际调度（UICore 与 PrintTask 同占最高档的时间片/卡顿） | 模拟器观察任务切换与 UI 响应（批次 4） |
| V13 | 跨批次异常帧/栈契约一致性：批次 2 C39（IRQ/UND 入口 ±4）、C42（`vectors.c` naked 含 C 语句）、C50（OSLoader 栈无 8B 对齐）与本批 C9/C7/C8 能否统一 | 以两份报告证据行合并核对 `OSLoader/Scheduler/{portmacro.h,tasks.c}`、`OSLoader/vectors.c` 与 `System/kernel/.../port` 副本；模拟器 `hbreak`/dump R15/SP 验证两侧帧布局与对齐（`osloader-drivers.md` §8.3-46/47） |

---

## 7. 初步优化候选（仅候选；**阶段 2 统一编号与排序**）

| 编号 | 候选 | 理由 / 证据 | 预期类型 | 优先级 |
| :-- | :-- | :-- | :-- | :-- |
| OP-KRN-01 | 建立单一内存配置头（RAM_BASE、链接窗口、BASIC/ZRAM、页大小、堆上限），guest/host 共享 | M1/C5；`SysConf.h:16-18`、`OSLoader/Config/SystemConfig.h:42,51-52`、`sys_ld.script:3` | 可维护性 / 正确性 | 高 |
| OP-KRN-02 | `_init` 去 `naked`（汇编 trampoline + 正常 C 入口）、修 `.sysinfo` 段名、为头[2] 定契约 | C7/C6；`init.c:26-69`、`sys_ld.script:19-23` | 正确性 | 中 |
| OP-KRN-03 | 修 `start.c:216` 的 `&&`→`||`（跨批次 1，单点提交） | C6；`OSLoader/start.c:216`、`sys_signer/main.c:118` | 正确性 | 低-中 |
| OP-KRN-04 | 诊断构建打开 `configCHECK_FOR_STACK_OVERFLOW=2`/高水位 API，先取得基线再决定栈尺寸 | C3；`FreeRTOSConfig.h:68,110` | 正确性 / 可观测性 | 中 |
| OP-KRN-05 | 修任务栈对齐释放缺陷（申请即对齐或保存原指针），并删除多余 16B 申请 | C8；`tasks.c:766-775,790,3968` | 正确性 / RAM | 中 |
| OP-KRN-06 | 从构建排除 `stream_buffer.c`、评估重开 `--gc-sections` | P6；`System/CMakeLists.txt:33,56` | ROM / 可维护性 | 低-中 |
| OP-KRN-07 | tickless 或降低 guest tick（100Hz→50Hz）并评估定时精度损失 | W1/P2；`FreeRTOSConfig.h:51` | 功耗 | 中（风险高） |
| OP-SWI-01 | 慢速 SWI 队满可见化：检查 `xQueueSendFromISR` 返回值、定义统一满策略（计数+`-EAGAIN` 或阻塞），guest 增加错误通道 | C1；`vectors.c:207-209`、`llapi.c:279,455-457` | 正确性 / 性能 | 高 |
| OP-SWI-02 | 临界区/IRQ 开关快路径化并把 `ulCriticalNesting` 真正 per-task 化（或合并双状态） | C2/P1；`portmacro.h:240-241`、`portISR.c:46,116-138`、`llapi.c:325-328` | 性能 / 正确性 | 高 |
| OP-SWI-03 | tick 丢失补偿：`vm_enable_irq==false` 时累计 pending tick，恢复时补 `xTaskIncrementTick` | C2；`llapi.c:145-149` | 正确性 / 功耗 | 中 |
| OP-SWI-04 | 移除 IRQ 内 `printf`，改为计数/环形缓冲延后输出 | C4/P5/W；`SysIRQ.c:53` | 性能 / 正确性 | 高 |
| OP-SWI-05 | 帧常量命名 + 编译期断言 + 统一向量偏移（+4/+8 写清语义） | C9/M3；`SysIRQ.c:37,67,87,113`、`main.c:163,165`、`llapi.c:309` | 正确性 / 可维护性 | 中 |
| OP-SWI-06 | 清理 IRQ/SWI 契约边角：`LL_IRQ_MMU` 补 `break`、`LL_IRQ_SERIAL` 补 case 或明确丢弃、`LL_SWI_PWR_RESET/HIBERNATE` 补实现或删定义 | C9/C14；`SysIRQ.c:58-63,107-108`、`llapi_code.h:44-46` | 正确性 | 低-中 |
| OP-SWI-07 | 慢 SWI 批量化/异步化（显示 flush、Flash 读写合并），降低跨 VM 往返次数 | P3；`llapi.c:447-481,515-563` | 性能 | 中（改动大） |
| OP-RT-01 | PrintTask 降频/按需触发、4KB 缓冲改按需分配或降优先级 | P4/W2；`main.c:51,82-87,190` | 性能 / 功耗 | 中 |
| OP-RT-02 | 落实 C++ 红线：加 `-fno-exceptions -fno-rtti`，评估移除 `-lrdimon`，`__cxa_pure_virtual` 接 `crash_handler` | C10；`System/CMakeLists.txt:73,79`、`pure_virtual.cpp:9-12` | 正确性 / ROM | 中 |
| OP-RT-03 | panic 前 `fflush(stdout)`、修 `_isatty`/缓冲策略；`_gettimeofday_r` 接 `ll_rtc_get_sec`（`sys_llapi.h` 已有 0xEF2E） | C10/§2.5；`newlib_stub.c:140-142,160-165`、`sys_llapi.c:74` | 正确性 | 低 |
| OP-RT-04 | `_getentropy` 引入时基/电压抖动种子并注明非密码学用途 | C12；`getentropy.c:15-20` | 正确性 | 低 |
| OP-RT-05 | 配置写回合并（启用 `dirty`，退出/定时统一落盘），充电状态仅驻留内存 | C12/W3；`SystemConfig.c:66,184,195,205,215,225` | 功耗 / 寿命 | 中 |
| OP-RT-06 | `basic_api` 边界统一（127/128、负坐标、字体宽），`api_get_key` 改阻塞/延迟等待 | C14/P5；`basic_api.c:17,44,85,147,156,178,225-226,250-252` | 正确性 | 中 |
| OP-RT-07 | 增加诊断打点：队满计数、tick 丢失计数、栈高水位、SWI 最大时延 | C1/C2/C3/V1-V5；全文 | 可观测性 | 低 |
| OP-RT-08 | 清理调试 printf/死代码、统一 FreeRTOS 版本串、移除无效配置宏 | M2/M3/M5；`port.c:78`、`FreeRTOSConfig.h:63-66,80`、`main.c:209-215,224-264` | 可维护性 | 低 |

> 说明：本节编号仅本批内临时使用；跨模块去重、收益/风险排序与最终 `OP-XXX` 编号在**阶段 2** `audit/02-summary.md` 统一完成。

---

## 8. 覆盖与证据

### 8.1 T1 逐行精读清单（23/23，实测 2,987 行；与 `coverage.md` 批次 3 口径一致）

| 文件（行数） | 文件（行数） |
| :-- | :-- |
| `System/CMakeLists.txt` (127) | `System/core/getentropy.c` (27) |
| `System/core/init.c` (97) | `System/core/main.c` (264) |
| `System/core/SysIRQ.c` (121) | `System/core/SystemConfig.c` (225) |
| `System/core/SystemConfig.h` (53) | `System/core/VROMLoader.c` (143) |
| `System/core/VROMLoader.h` (23) | `System/kernel/.../port/port.c` (188) |
| `System/kernel/.../port/portISR.c` (138) | `System/kernel/.../port/portmacro.h` (266) |
| `System/third_party/freertos/include/FreeRTOSConfig.h` (126) | `System/utils/atexit.cpp` (14) |
| `System/utils/basic_api.c` (256) | `System/utils/basic_api.h` (30) |
| `System/utils/debug.h` (26) | `System/utils/newlib_stub.c` (205) |
| `System/utils/pure_virtual.cpp` (12) | `System/utils/sym_def.c` (32) |
| `System/utils/sys_llapi.c` (93) | `System/utils/sys_llapi.h` (94) |
| `System/utils/test.cpp` (427) | **合计 23 文件 / 2,987 行** |

### 8.2 T2 结构化精读清单（24/24，实测 24,079 行）与计数口径说明

- **5 个内核源（10,098 行）**：`core/tasks.c`(5,410)、`core/queue.c`(3,016)、`core/stream_buffer.c`(1,314)、`core/list.c`(210)、`memory/memMang.c`(148)。
- **19 个头文件（13,981 行）**：`FreeRTOS.h`(1,345)、`task.h`(3,053)、`queue.h`(1,716)、`semphr.h`(1,173)、`stream_buffer.h`(867)、`timers.h`(1,351)、`event_groups.h`(775)、`croutine.h`(751)、`message_buffer.h`(821)、`list.h`(417)、`atomic.h`(417)、`deprecated_definitions.h`(279)、`mpu_prototypes.h`(257)、`mpu_wrappers.h`(215)、`portable.h`(217)、`projdefs.h`(120)、`stack_macros.h`(127)、`StackMacros.h`(32)、`SysConf.h`(48)。
- **属 T1、不计入本批 T2**：`FreeRTOSConfig.h`（126 行，本批 T1）、`port/port.c`、`portISR.c`、`portmacro.h`（本批 T1）。
- **计数差异对照（草稿修正）**：

| 口径 | 文件数 | 行数 | 组成 / 差异 |
| :-- | ---: | ---: | :-- |
| `audit/coverage.md` 批次 3 T2（**基准**） | 24 | **24,079** | 5 内核源 10,098 + 19 头 13,981 |
| 草稿 `_draft-t2-freertos-sys.md` | 25 | 24,204 | = 上述 + `FreeRTOSConfig.h`（T1，126 行）；本次实测合计 **24,205** 行（差 1 行为行数统计口径） |
| 结论 | — | — | 草稿「25 文件/24,204 行」为口径偏差，**采用 coverage 的 24/24,079**；`SysConf.h` 计入 19 头，`port` 三件与 `FreeRTOSConfig.h` 计入 T1 |

### 8.3 合并者抽检记录与对草稿的修正

**抽检规模**：本次直接核对 **35 组源码段落、90+ 行**（`✔` 标记），分组如下：

1. `SysIRQ.c:21-22,28,30-32,37,46,53,58-63,67,72,87,94,100-108,113,116`；2. `main.c:51,82-87,109-111,132,146,159,162-168,171-174,183-203,209-215,224-264`；3. `init.c:15,26,28-48,52-69`；4. `VROMLoader.c:13-16,18-37,39-92,94-108,110-143` + `VROMLoader.h:6-16`；5. `SystemConfig.c:13-15,30-31,41-42,50-56,66,82,89-93,135-169,181-225` + `SystemConfig.h:11,20-28`；6. `getentropy.c:3-27`；7. `port.c:46-49,73-78,85-150,153-184`；8. `portISR.c:46,51,62-76,85-110,116-138`；9. `portmacro.h:71-95,109-139,193-194,207-241,249-259`；10. `FreeRTOSConfig.h:2,31,44-53,63-78,80-83,90-96,101-124`；11. `SysConf.h:4-18,21-45`；12. `System/CMakeLists.txt:29-50,55-57,67-74,79,109-119`；13. `newlib_stub.c:24-75,94-109,135-142,160-165,172-183,185-205`；14. `sys_llapi.c:12-18,24-88`（`.c`/`.h` 各 50 条 `DECDEF_LLSWI` 实测）；15. `atexit.cpp:5-14`；16. `pure_virtual.cpp:9-12`；17. `sym_def.c:2-31`；18. `basic_api.c:17,33,44,56-98,104,110-116,145-156,178,225-232,250-252`；19. `test.cpp:1-40,#if 0 40-277`；20. `tasks.c:2,750-798,866,926-929,3799-3811,3958-3981`；21. `memMang.c:2,58-100,102-122,128-147`；22. `OSLoader/LowLevelAPI/llapi.c:34-45,140-150,190-204,207-257,277-311,325-328,354-364,383-413,424-431,447-481,500-563,607-631,634`；23. `OSLoader/vectors.c:150-165,195-224`；24. `OSLoader/start.c:159-163,216,247-279`；25. `tools/sys_signer/main.c:117-129`；26. `llapi_code.h:7-10,44-46,92-100`；27. `OSLoader/Config/SystemConfig.h:8,16-24,42,49-52,88-92,96-104`；28. `OSLoader/Config/FreeRTOSConfig.h:44-69`；29. `OSLoader/boot/core/boot_manager.c:65-104`；30. `OSLoader/VmMgr/vmMgr.c:885-895`；31. `OSLoader/Scheduler/include/portmacro.h:90-149`；32. `FreeRTOS.h:303-309`；33. `UICore.cpp`（GBK 解码）`:1096-1133`、`UICore.h:42-44`、`SystemUI.c:296-300`；34. `warpper.c:30-57`；35. 行数复核：T1 23=2,987、T2 24=24,079（脚本逐文件统计）。

**对草稿的关键修正 / 校准**（均经本次源码核对）：

1. **T2 计数**：草稿 25 文件/24,204 行 → 采用 coverage 的 **24/24,079**；差异来自多计 `FreeRTOSConfig.h`（T1），实测 25 文件为 24,205 行（§8.2）。
2. **`tasks.c` 本地 diff 方向**：草稿称「27 增/11 删」；以 OSLoader 副本为基准、System 为右端实测为 **11 增 / 27 删**（`git diff --no-index --numstat`：`11 27`），新增内容即 `+16` 栈申请、8B 对齐、`ulStackDepth-2`；`queue.c` diff=0；`list.c` 145/133 行差异已由批次 2 对 `OSLoader/Scheduler` 副本做结构级核对（`osloader-drivers.md` §8.2/§8.3），**行级差异未逐行归因**（待阶段 2）；`memMang.c` 28/0（本地新增 28 行）。
3. **`DECDEF_LLSWI` 数量**：草稿称 44；实测 `sys_llapi.h` 与 `sys_llapi.c` 各 **50** 条（重复维护 50 份薄包装）。
4. **naked/magic/段名/hook 四项**逐条核实：`init.c:28-69` naked 含 C 控制流 ✔；`init.c:26` `.sysinfo` vs `sys_ld.script:19` `.sysinfo.data` 不匹配 ✔；`start.c:216` 用 `&&`（签名工具 `main.c:118` 用 `||`）✔；`FreeRTOSConfig.h:68` overflow=0 使 `main.c:201-203` 钩子永不触发 ✔。
5. **C++ 红线行号**：`System/CMakeLists.txt:73` 确为 `#-fno-exceptions` 注释行，`:79` 确含 `-lrdimon/-nostartfiles`；全仓 **无** `-fno-rtti` ✔。
6. **IRQ/SVC 栈描述修正**：草稿「前 0x500 字节重叠」不精确；实为 IRQ 顶=`SYSTEM_STACK`、SVC 顶=`SYSTEM_STACK-0x500`，两栈共享同一 4KB 区、仅隔 1,280B（`main.c:162-165`、`sys_ld.script:104-108`）。
7. **头[2] 无写入点**：仓库内确认无任何写入（仅 `init.c:62` 读、`g_system_in_emulator` 定义 `init.c:15`）；模拟器加载时是否 patch **待验证**（V8）。
8. **基线日志「栈 356/380/380」语义**：`vTaskList` 的 Stack 列是剩余栈高水位（`tasks.c:3799-3811` 计算 `usStackHighWaterMark`），并非分配量；启动初期 PrintTask/System/IDLE 余量充足（旁证，非本批实测）。
9. **未执行**：构建/运行/反汇编/寄存器手册核对均未做；故一切字节数、时序、水位结论均标「推算/待验证」。

---

## 9. 与基线、前后批次的衔接

- **与基线**：静态占用（`.data` 4,948 + `.bss` 28,960，链接窗口已用 33,908B）与 `00-baseline.md` §5.1 一致；启动日志顺序（`System Booting...`→`SYSTEM STATUS`→`Create UI Display.`→`Crash log system initialized`）可由 `main.c:178,190-193`、`main_thread`（`:139-144`）与 `vTask1`（`:82-87`）解释；基线 `Allocate MEM:…/512 KB` 与当前源码 276K 口径不符（fixture OSLoader 版本差），列 V6。
- **与批次 1（`osloader-core.md`）**：批次 1 已从宿主侧报「慢速 SWI 队满静默丢」「缺页标志不清零」「`checkAddressValid` 白名单」；本批从**客态侧**补充后果——慢 SWI 无错误码/无超时（C1）、`ll_restore_context` 校验失败仅 `break` 后客态进入 `while(1)` 死等（`llapi.c:354-357` + `SysIRQ.c:74-75,119-120`）、客态 VROM 加载器为死代码使 `LL_IRQ_MMU` 只做空往返（C13/V11）。两侧契约在 `llapi_code.h:7-10,85-100` 与 `sys_llapi.c:12-18` 对齐，未发现编号冲突。
- **与批次 2（`osloader-drivers.md`，已生成，442 行）**：① **宿主侧栈/上下文实现**——其 C39（IRQ/UND 入口未做 ±4、与恢复端 `SUBS PC,LR,#4` 的配合待仿真）与本批 C9（客态 22/20/21 字调账、向量 `+4`/`+8`）是同一异常帧契约的两侧证据，须合并验证；C42（`vectors.c` naked 函数内含 C 语句）、C50（OSLoader 任务栈无 8B 对齐，而 System 副本有 `+16` 补丁）与本批 C7/C8 直接对应，确认**两套 RTOS 副本的栈对齐与上下文约定不一致**。② **FTL/显示驱动最坏阻塞时间**——其 C8（`FTL_Sync` 绕过 FTL 队列、无互斥）、C16、C22-C29（显示层无帧缓冲、异步刷新 TOCTOU、自旋忙等、DMA 超时被吞）给出宿主侧毫秒级阻塞量级，会直接放大本批 P1/C2 的「guest 临界区内慢 SWI 关中断窗口」（C8 的 journal 竞争还会与 guest 的 Flash 读写互踩）。③ **ICOLL/tick 配置**——其 C40（定时器守护任务 `portMAX_DELAY` 阻塞）、C41（队满静默丢，与本批 C1 同源）、C49（tick 偏快 2.4%–5.7%）、C44 与 §0-1（ICOLL `VBASE=0/DEFAULT_BY4/IRQVECTOR bit2` 的结构性前提）已核对 1000Hz tick 前提；本批 V1/V6 的 tick 精度测量须计入其 2.4%–5.7% 系统性误差。本批不引用其结论，仅作跨侧证据对齐。
- **批次 4（UI 主循环/按键）验证点**：① `UICore.cpp:1096-1133`（GBK）——`config_init()` 早于 `checkFS()`、随后 `config_load()` 重复加载（`SystemConfig.c:50-56` 内部也 load），需确认「FS 未挂载→静默默认值」是否被第二次 load 掩盖；② `SystemUI.c:299` 优先级 -1 钳位后的实际调度；③ UI 显示缓冲 32KB（`UICore.h:32-40`，`LCD_PIX_W/H` 推算 256×128）与 `emergencyBuffer()` 固定地址（C5/V7）；④ 按键 IRQ `printf` 移除后的按键路径（OP-SWI-04）；⑤ UI 主循环的 `vTaskDelay`/tick 依赖（V1）；⑥ `CrashLog.c` 崩溃路径栈开销、`fflush` 缺失（批次 4 结论为准）。
- **批次 5（FS/应用胶水）验证点**：① `ll_flash_page_read/write` 越界与失败分支无返回值（C1）在 FatFs/配置读写路径的实际影响；② `config_save()` 每次 setter 落盘与上电/掉电一致性（C12/W3）；③ `ffconf.h`/`ffsystem.c` 互斥量与 `configUSE_MUTEXES` 的配合（本批仅确认内核互斥量能力，`queue.c` 优先级继承 ○）；④ swap 开启路径 `ll_mem_swap_size()=VM_RAM_SIZE` 与 swap 文件/FTL 区的重叠（批次 1 线索「扇区语义」）；⑤ `test.cpp` KhiCAS 胶水的栈/堆预算（96KB KhiCAS 栈若启用）。
