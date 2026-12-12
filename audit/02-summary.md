# ExistOS 固件与模拟器审计：阶段 2 全量总表、瓶颈扫描与 OP 候选清单

- **仓库/基线**：`D:\github\HP39GLL\ExistOS-For-HP39GII`，分支 `upstream/build-125`，HEAD=`af6233575451e3a6420320223734e35674069d54`（源码零改动；`git status --short` 仅未跟踪 `AGENTS.md`/`audit/`/`out/`）。
- **范围**：阶段 1 六份模块报告（T1 **139/139** 文件、35,045 行；T2 **356/356** 文件、243,519 行，均 100%）＋ `audit/00-baseline.md`（基线数值）＋ `audit/coverage.md`（统计口径）＋ `audit/TASKS.md`（EMU 队列与批次快照）。
- **方法**：只读汇总、跨模块比对、去重排序。模块报告的 `file:line` 为一级证据；本文只做横向归并与排序，不重复模块细节。编制者对 12 条关键行号做了源码抽样复核（§6）。
- **零复用声明**：未引用 git 历史/其他分支/`out/` 产物/历史会话结论；全仓检索排除 `Libs/`、`System/KLib/`、`build/`、`out/`、`.git/`。
- **标记**：`✔`=报告/编制者已直接核对源码行；`○`=报告采信的子审计行号；**待验证**=需构建/实测/数据手册；`[实]`=基线或报告实测字节，`[估]`=源码推算，`[待测]`=待 A/B。
- **风险计数口径**：C/P/W/M = 正确性/性能/功耗/可维护性；"高"=各报告 §5 严重度=高（含 C19 条件性"高-待验证"单列）。六份报告合计 **275 项（C140/P54/W23/M58），高严重度 56 项（另 1 项条件性）**；分模块见 §1 与 §6。

## 0. 阶段 2 结论摘要（先读这里）

1. **覆盖与规模闭合**：T1 139/139、T2 356/356（100%）；六批合计 275 项风险、56 项高严重度（§1、§6）。本阶段首次把 OSLoader 与 System 两侧证据放入同一张表比对，识别出 **11 组跨模块同源缺陷**（§3.5），它们不应按模块重复计入优化清单。
2. **内存是三维硬约束而非单点问题**：vmROM 6 MiB 已用 83.8%（余 1,021,029 B，`00-baseline.md:123`）、vmRAM 链接窗口 200 KiB（`Script/sys_ld.script:3`）、OSLoader 512 KiB SRAM 已用 92.3%（余 40,099 B，`00-baseline.md:136`）；同时 VmMgr 静态 **355.5 KiB（69.4% SRAM）**（`osloader-core.md` §0-8）与 guest 堆三口径 200/160/276 KiB ＋ `_sbrk` 越窗 **60 KiB**（`System/utils/newlib_stub.c:43,62`）并存 → 任何新增缓冲必须先回收（§2-①）。
3. **最高风险族是"静默失效"**：慢 SWI 队满静默丢（`OSLoader/vectors.c:207-209`）、缺页标志 4 类出口不清零致 VM 中断停摆（`OSLoader/VmMgr/vmMgr.c:683-699,925,953-996`）、GPMI 写/擦失败一律报成功（`OSLoader/drivers/stmp_gpmi.c:1286-1299`）、MTD 超时重试死循环（`OSLoader/HAL/mtd_up.c:144-169`）、FS 错误坍缩（`System/filesystem/fatfs/diskio.c:24-38`）——共同后果是**永久挂起/静默数据损坏，且无错误码可观测**。
4. **确定的内存安全越界 ≥8 处，集中在 glue 层**：MSC（`OSLoader/msc_disk.c:176-182,367-370,384-388`）、显示（`OSLoader/drivers/display/display_up.c:112-133`）、UI（`System/graphics/UICore.h:426-427,219-222,1041-1051`）、FS 桩（`System/applications/user/khicas/khicas_stub.cpp:941-947`）。均静态可证、修复面隔离，是阶段 3 首选材料。
5. **显示链路是第一性能结构瓶颈**：每图元整宽 flush ＋ 慢 SWI ＋ 队列，无脏矩形/双缓冲；控制台整屏 ≈614 SWI / 1.064 MB（**32.7× 整帧，估算**，`system-graphics.md` §0-3）；KhiCAS 每帧 127 次 SWI 且 300 ms 无条件全刷（`system-fs-apps.md` §2.5）。
6. **临界区模型是性能与正确性的共同瓶颈**：客态每次 `taskENTER/EXIT_CRITICAL` = 2 次慢 SWI ＋ 宿主入队 ＋ 挂起/恢复（`System/kernel/scheduler/freertos/port/portmacro.h:240-241`、`portISR.c:116-138`）；临界区期间宿主 tick 直接丢弃且不补偿（`system-kernel.md` C2）。
7. **时基与键盘是两条"低精度输入链"**：宿主 1000 Hz tick 由 `us/32` 截断产生 **+2.4%~5.7%** 系统偏差（`OSLoader/drivers/timer/stmp_timer.c:65-73`）；键盘 20 ms 轮询、无去抖、单槽变化键、ON 极性存疑、键上报 SWI 消费者被注释（`stmp_gpio.c:221,230`、`llapi.c:433-435`）。
8. **构建/验证链是最薄弱的环境面**：SB 打包失败不进构建门禁（`tools/sbtools/elftosb.c:456,460`）、镜像无签名（零密钥 SB ＋ 32 位弱哈希，`tools/sys_signer/main.c:27-68,129`）、C++ 红线未落实（`System/CMakeLists.txt:73,79`）、产物不可复现（`System/CMakeLists.txt:94-107`）、仓库无模拟器源码且全链路联合冒烟未达成（`00-baseline.md` §8-S4）。
9. **去重后形成 44 条 `OP-001..OP-044`**：高优先级 27 条、中 16 条、低 1 条；Top10 用 AGENTS §6 模板展开（§3.6），原始 147 条模块候选的合并/降级/剔除判定见 §3.5。
10. **阶段 2 阶段门建议**：首推 **OP-001（MSC 边界加固）**，备选 **OP-005（慢速 SWI 可观测/错误通道）** 与 **OP-003（GPMI 完成判定）**（§5）；三者均满足"确定性证据 ＋ 隔离改动 ＋ 可静态验证"，正确性门禁不需要真机。

## 1. 全量优缺点总表（按模块）

| 模块（批次） | 覆盖 T1/T2 | 核心能力 | 主要优点（1-2 条带证据） | 主要缺点/风险（高严重度 1-3 条带证据） | 风险计数 C/P/W/M（高） | 阶段 2 定级 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **osloader-core**（批1：启动/VM/MMU/SWI） | 41 文件/6,564 行；9/12,262 | 上电→SB→13 任务启动、18 字异常帧、快/慢 SWI、MMU＋DFLPT 分页、双 LRU 压缩页、swap、MSC 维护通道 | ① 上电/打包/复位三处钉死 0x0，逐向量 ±4 自洽（`Script/build_fw.bd:26,30`、`OSLoader/vectors.c:33-46`）② 快/慢 SWI 分层＋页读写属性分离双 LRU（`vectors.c:88-193`、`vmMgr.c:91-110`） | ① 缺页标志 4 类出口不清零→VM 中断可长期停摆（`vmMgr.c:683-699,925,953-996`）② ZRAM 3:1 硬编码、OOM 直接杀 guest（`SystemConfig.h:52`、`vmMgr.c:365-392,742-753`）③ `<512KB` 无条件放行越权读写 loader RAM（`vmMgr.c:529-532`） | 23/13/4/12（**11**） | **高关注**（VM/SWI 核心，跨模块影响最大） |
| **osloader-drivers**（批2：显示/输入/时基/电源/NAND-FTL/USB） | 30/6,925；158/118,183 | 显示链路、键扫、TIMROT 时基、PLL/分频、GPMI/ECC8、MTD/FTL(dhara)、USB DCD/MSC/CDC、电源/RTC | ① 分层清晰：LL_SWI→显示队列→LCDIF DMA，描述符静态（`stmp_lcdif.c:152-185`、`display_up.h:24-50`）② NAND 引导三冗余＋三段流水/硬件 ECC8（`stmp37xxNandConf.c:190-203`、`stmp_gpmi.c:81-95`）③ USB 静态分配＋FS/HS 双配置（`usb_descriptors.c:122-173`） | ① MSC 应用层 4 类确定越界/同源缓冲（`msc_disk.c:176-182,367-370,384-388`；`start.c:412-425`）② GPMI 完成判定比较错链→写/擦失败静默成功（`stmp_gpmi.c:1286-1299`）③ MTD 重试死循环＋`FTL_Sync` 绕队列并发（`mtd_up.c:144-169`、`FTL_up.c:405-420`） | 52/12/6/11（**19**） | **高关注**（内存安全面最集中） |
| **system-kernel**（批3：System 启动/RTOS/堆栈） | 23/2,987；24/24,079 | 客态 C 运行时、50 条 SWI 包装、IRQ/SWI 注入、heap_3＋`_sbrk`、任务栈/帧、配置与崩溃钩子 | ① 客/宿隔离彻底（客态零 MMIO），内核近上游原样（`sys_llapi.c:12-18`、`queue.c` diff=0）② 单一堆＋静态 idle＋`--wrap` 串行化（`memMang.c:29-38`、`newlib_stub.c:185-205`） | ① 慢 SWI 队满静默丢且无错误码（`vectors.c:207-209`、`llapi.c:279,455-457`）② 临界区 tick 丢弃＋nesting 双状态（`llapi.c:145-149,325-328`、`portISR.c:46,116-138`）③ 栈保护全关＋IRQ/SVC 共用 4 KiB `.sys_stack`（`FreeRTOSConfig.h:68,110`、`sys_ld.script:104-108`） | 14/6/3/7（**5**） | **高关注**（临界区/栈是全局约束） |
| **system-graphics**（批4：UI/渲染/字体） | 12/7,607；0 | 自造 UICore 8bpp 画布、窗口/消息框/控制台、页面路由、GBK 字库直绘、CrashLog | ① 抽象面极小：整栈只依赖 5 参 `drawf` 回调（`UICore.h:23,32`）② 裁剪集中在 `buf_set`，野坐标不写坏缓冲；语言成对持久化（`UICore.h:24-29`、`UICore.cpp:138-179`） | ① 帧缓冲生命周期与异步 flush 冲突（UAF/撕裂/`fin` 栈地址）（`UICore.cpp:343-345`、`display_up.c:69-93`、`llapi.c:479`）② 无界 `vsprintf`/标题 malloc 少 1 B/GBK 字模越界（`UICore.h:219-222,426-427,175-181`）③ 渲染放大 ≈32.7×/帧、无脏矩形（`UICore.h:61,93,117,170,213`） | 15/9/3/9（**8**） | **高关注**（UAF＋带宽） |
| **system-fs-apps**（批5：FatFs/应用胶水/ABI） | 10/4,333；140/80,540 | FatFs 适配/挂载、递归删除补丁、KhiCAS 桩与虚拟 1bpp 屏、ABI 边界、键盘/数学头 | ① 扇区语义三层自洽（`diskio.c:111-125`、`llapi.c:566-575`）② 卷级可重入已启用且正确（`ffsystem.c:122-142`、`ff.c:3355-3357`）③ 1bpp 虚拟屏省内存（`kcasporing_gl.c:53-103`） | ① 挂载双入口半成品＋CrashLog 必然失效（`SystemFs.c:104-140`、`CrashLog.c:44-59`）② guest `f_sync` 与 MSC 并发同一 FTL 映射（`ff.c:1099-1100`、`FTL_up.c:405-420`）③ `memory_load` 条件反转致恒失败（`khicas_stub.cpp:941-947`） | 19/9/5/9（**7**＋1 条件） | **高关注**（数据一致性＋写放大） |
| **build-and-emu**（批6：构建/链接/SB/签名） | 23/6,629；25/8,455 | 双 ELF→裸镜像/SB2/`.sys` 头哈希、链接脚本、CI/nix、sbtools/sysigner、EDB 刷写接口 | ① 双目标职责清晰、loader 有分段回收＋IPO（`OSLoader/CMakeLists.txt:6,91,101-102`）② 4 字启动头＋自动哈希回填＋符号表随发版（`init.c:31-34`、`sys_signer/main.c:129`）③ SB 工具开源可重放（`tools/sbtools/Makefile:23-33`） | ① SB 打包失败无门禁（`elftosb.c:456,460`、`sb.c:500-511`）② 镜像无签名/可重打包（`sb.c:313,371-377`、`sys_signer/main.c:27-68`）③ 产物不可复现＋CI 缺口（`System/CMakeLists.txt:94-107`、`build.yml:82-83`） | 17/5/2/10（**6**） | **中关注**（不改运行时，但决定 A/B 可信度；先补门禁） |

> 定级说明：前五批直接决定固件运行时正确性/性能，定"高关注"；批次 6 不改变运行时行为，但决定后续所有 A/B 的可信度，故"中关注、先补门禁"。风险计数与各报告 §5 统计一致；批次 1 报告无统计行，按其 §5 严重度标记逐项计数（§6）。

## 2. 跨模块结构性瓶颈扫描（10 主题）

### ① 内存峰值与三维约束
- **现象**：vmROM（6 MiB，83.8%）、vmRAM（链接 200 KiB）、OSLoader SRAM（512 KiB，92.3%）三域同时吃紧；guest 堆实际允许到 276 KiB，越过链接窗口 60 KiB。
- **证据链**：批次 1 VmMgr 静态 364,028 B≈355.5 KiB/69.4% SRAM（`osloader-core.md` §0-8、§3.2）＋批次 3 三口径 200/160/276 KiB 与 `_sbrk` 上界 `0x02045000`（`newlib_stub.c:43,62`、`SysConf.h:16-18`、`OSLoader/Config/SystemConfig.h:42,51-52`）＋批次 6 窗口末 `0x02036000`（`sys_ld.script:3`）＋批次 4 帧缓冲 32,512 B 占 VRAM 缓存 32/40 页（`UICore.h:34`、`SystemConfig.h:50`）。
- **影响**：新增任何静态缓冲/大栈都需先回收；堆越过窗口依赖宿主 3 MB VA 按页后备（**待验证**）；OSLoader `HEAP_END` 是 C 宏而非链接符号，bss 增长可静默侵占堆与模式栈（`SystemConfig.h:24`、`ldr_ld.script:39-54`）。
- **量化**：vmROM 余 1,021,029 B `[实]`；vmRAM 静态 33,908 B/16.6%（堆起点 `0x0200c2d0`，窗口内余约 166,892 B）`[实]`；`_sbrk` 越窗 **61,440 B** `[实/推算]`；OSLoader 余 40,099 B `[实]`；UI 帧缓冲 32,512 B、CrashLog 5,000 B、KhiCAS 栈 98,304 B（19.2% SRAM）、KhiCAS 虚拟屏闲置 32,512 B、CP936 双表 ≈174 KB、HZK16 261,696 B `[实/推算]`。
- **验证方法**：`-Wl,-Map`＋`readelf -S/-l` 固化四条不变量；诊断构建开栈高水位；EMU-01 后读 `zram_info`/`g_page_*_fault_cnt`。

### ② 显示链路（UI 帧缓冲→LLAPI→LCD）
- **现象**：1 B/px 帧缓冲逐图元整宽 flush → 慢 SWI → 8 深 LLAPI 队列 → 4 深显示队列 → 逐行 DMA；无脏矩形、无双缓冲、无行缓冲合并。
- **证据链**：批次 4 `UICore.h:61,93,117,170,213`（每原语整宽 `drawf`）→ `sys_llapi.c:42-44` → `llapi.c:279,447-481,479`（`block=false`、面积上限 33 KiB）→ `display_up.c:69-93,346-359`（裸指针＋栈上 `fin`）→ 批次 2 `stmp_lcdif.c:469-515,187-259`（逐行重开窗＋每次 DMA 双 spin）。
- **影响**：SWI/上下文切换/24 B 堆分配按图元线性放大；UI 被显示吞吐反向阻塞（`display_up.c:87` `portMAX_DELAY`）；帧缓冲生命周期与异步 flush 冲突（UAF）。
- **量化**：整帧 32,512 B；16 px 字符一次 flush 4,096 B（12.6% 帧）；控制台整屏 ≈614 SWI/1,064 KB（**32.7× 帧**）`[估]`；page3 ≈0.64 MB/900 ms≈0.71 MB/s `[估]`；16 px 字符 ≈64 次 DMA 事务 `[估]`；KhiCAS 127 SWI/帧＋300 ms 全刷（`kcasporing_gl.c:57-78,351-356`）。
- **验证方法**：`EMU-PROFILE` 的 `lcdif/dma/SVC-HIST`＋`g_page_vram_fault_cnt`＋EMU-03 截图回归；阶段 4 对 OP-032 做 SWI 次数/字节数 A/B。

### ③ SWI 与临界区
- **现象**：慢 SWI 同步语义依赖宿主 `vTaskSuspend`；队满静默丢；客态临界区映射为 2 次慢 SWI；缺页/IRQ 注入与业务 SWI 共用队列/轮询。
- **证据链**：批次 3 `portmacro.h:240-241`、`portISR.c:116-138`、`sys_llapi.c:12-18,41`、`llapi.c:279,294,634`（2 次 SWI＋挂起/恢复）＋批次 1/2/3/5 同一根因：`vectors.c:207-209`（返回值未检查、case 落穿 `vTaskSwitchContext`）、`llapi.c:455-457`（失败不写 `pRet`）、批次 5 `llapi.c:520-523,545-548`（多查一页＋不写返回值）。
- **影响**：临界区是性能与正确性共同瓶颈；内核队列/信号量内部 40+ 处临界区（○）按数量级放大；一次坏 fault/丢调用即永久等待。
- **量化**：队列深 8（`llapi.c:279`）；每次临界区 2 次慢 SWI＋1 次挂起/恢复 `[实]`；单次慢 SWI ≥2 次任务切换 `[估]`；每图元 1 次慢 SWI（见 ②）。
- **验证方法**：宿主加队满计数/最大时延打点（诊断构建）；`EMU-PROFILE` 的 `excp_svc`/`SVC-HIST`；压力测试（长临界区＋高频 `ll_*`）。

### ④ 时基与调频
- **现象**：宿主 1000 Hz＋guest 100 Hz＋10 ms 注入定时器三层时基；TIMROT 重载值 `us/32` 截断；PLL/分频切换无 LOCK/BUSY 等待，VM 可下发分频。
- **证据链**：批次 2 `stmp_timer.c:65-73`（`timer0ReloadVal=us/32`）、`timer_up.c:20`、`OSLoader/Config/FreeRTOSConfig.h:51`（1000 Hz）＋`stmp_clkctrl.c:17-20,79-106`（20 µs 延时、BUSY 轮询被注释）＋`llapi.c:496-513`（VM 可分频）＋批次 3 `llapi.c:145-149`（临界区丢 tick 不补偿）、`System/.../FreeRTOSConfig.h:51`（guest 100 Hz）。
- **影响**：所有延时/超时/`pdMS_TO_TICKS` 系统性偏快；A/B 计时需计入该偏差；超频/欠压复位风险。
- **量化**：32.768 kHz 下 reload=31 → 946 µs（≈1057 Hz）或按"+1 计数"976.6 µs（≈1024 Hz）→ **+2.4%~+5.7%** `[实/计算，精确值待测]`；PLL 使能仅 20 µs 延时；VM 可设 CPU_DIV=1、FRAC=35（`stmp_clkctrl.c:79-106`、`llapi.c:496-513`）。
- **验证方法**：guest tick 计数 vs 宿主 10 ms 定时器计数；GPIO 翻转/模拟器计时；读 `CLKCTRL_*` 寄存器核对 LOCK/BUSY 位。

### ⑤ 键盘输入
- **现象**：20 ms 轮询＋单槽 `ChangedKey`＋无去抖；ON 键极性未取反；键上报 SWI 的唯一消费者被注释；UI 自行做边沿/长按，KhiCAS 忙等读键。
- **证据链**：批次 2 `stmp_gpio.c:221,230`（ON 未取反）、`:196-208`（单槽）、`keyboard_up.c:150-162`（只同步被上报格）、`llapi.c:433-435,151-171`（消费者注释）＋批次 4 `UICore.cpp:1193-1225`（20 ms 采样/长按）、`UICore.h:576-590`（msgbox 旧电平）＋批次 5 `keyboard_up.c:66-74`（ON 组合态停更）、`kcasporing_gl.c:478-483`（忙等）。
- **影响**：丢键/组合键整体失效（待验证）/长按计时继承；键事件链断开使"事件化"改造缺少宿主通道。
- **量化**：采样 20 ms = 50 次唤醒/s；51 键矩阵；长按重复间隔 100 ms（`UICore.cpp:1197-1223`）；单槽最多同时报 1 个变化键。
- **验证方法**：EMU-03 按键注入＋逻辑分析仪（真机）；对 OP-017 构造"同按/先后按"矩阵回归。

### ⑥ 存储与文件系统
- **现象**：FTL 无锁并发、写/擦失败静默成功、错误坍缩、SWI 队满丢、全路径 `portMAX_DELAY` 无超时；每次 KhiCAS 写后强制 `f_sync`。
- **证据链**：批次 2 `FTL_up.c:405-420`（绕队列直调 dhara）、`:341,343,367,373`（`portMAX_DELAY`）、`stmp_gpmi.c:1286-1299`、`mtd_up.c:144-169`＋批次 5 `ff.c:1099-1100`（`CTRL_SYNC→FTL_Sync`）、`diskio.c:24-38,53-57`（恒 OK/一律 PARERR）、`khicas_stub.cpp:702-708`（每次写后 `f_sync`）、`msc_disk.c:259,268`（同源调用点）。
- **影响**：文件系统数据损坏、任务永久挂起、USB 主机写入被谎报成功；写放大与 NAND 寿命。
- **量化**：2 KiB 扇区；FTL 数据区起点扇区 4096（8 MiB 保留，`OSLoader/Config/SystemConfig.h:140`）；每写一次 `f_sync`＋串口 "Sync." 打印；TRIM 逐扇区 O(扇区)；`FIL`≈2,060 B/句柄、`FATFS`≈2,108 B `[推算]`；LFN 每次调用 512 B malloc/free。
- **验证方法**：guest 写＋MSC 写并发压测（EMU）；NAND 错误/超时注入（挂起任务计数）；掉电一致性只能静态论证＋受限真机测试。

### ⑦ USB DMA 与 MSC
- **现象**：MSC 应用层 4 类确定越界；`binBuf` 与 VM 页缓存同源；EP0 忙等最长 3 s；拔出检测缺失；CDC FIFO 无锁且 768 B 写被静默截断。
- **证据链**：批次 2 `msc_disk.c:176-182`（11 B→8 B）、`:367-370`（32 B 定长读）、`:384-388`（`buffer[0xFFFFFFFF]`）、`:312-317`（读未判空）、`start.c:386-388,412-425`（`binBuf=VMMGR_GetCacheAddress()`）、`vmMgr.c:92,139-145`（即 200 KB VM 缓存池）＋`stmp_usbdcd.c:412-420`（拔出分支注释）、`:595-607`（EP0 忙等）＋`start.c:767-768`、`cdc_device.c:63-66`、`tusb_config.h:109-110`（无 mutex/截断）。
- **影响**：USB 主机可触发越界读写、泄漏宿主 rodata；VM 换页与 USB 写互相踩踏；`tud_task` 阻塞导致 USB 事件积压。
- **量化**：`vendor_id` 8 B vs 11 B（+3 B）；`MscSetCmd` 32 B 读 16 B 源；binBuf 32 KB 窗口 `lba=167`→34,304 B（越界 1,536 B）`[估]`；EP0 最长 3 s；CDC 768 B vs FS 64 B/HS 512 B FIFO。
- **验证方法**：主机脚本枚举 INQUIRY/WRITE10 边界 LBA（模拟器）；`tusb` 队列计数；CDC 分块写回归。

### ⑧ 构建/镜像/验证链
- **现象**：SB 打包失败不进构建门禁、镜像无签名、C++ 红线未落实、堆三口径、产物不可复现；仓库无模拟器源码、无全链路冒烟。
- **证据链**：批次 6 `elftosb.c:456,460`（忽略返回值＋`return 0`）、`sb.c:305-309,500-511`、`OSLoader/CMakeLists.txt:134-138`（无产物校验）、`sb.c:313,371-377,479-486`（零密钥/可重打包）、`sys_signer/main.c:27-68,129`（32 位弱哈希）、`System/CMakeLists.txt:73,79`（注释红线/`-lrdimon`）、`:94-107`（当前 UTC 时间戳）＋批次 3 C10＋`00-baseline.md` §7.3/§8-S4。
- **影响**：交付完整性/安全不可验证；CI 无法阻止坏镜像；A/B 只能分侧做，功耗仅估算。
- **量化**：`OSLoader.sb` 93,248 B vs `rom.bin` 93,012 B（+236 B）`[实]`；`ExistOS.sys` 5,274,932 B；基线 9 warnings 全第三方；100 编译步骤/`-j8`≈9 s `[实]`；CI 仅 `push: main`、无 `--parallel`（`build.yml:3-6,88`）。
- **验证方法**：两次构建 SHA256 对比；`sbtoelf` 回环＋前 16 B 魔数校验；`readelf/objdump` 查 `BKPT` 与库来源；EMU-01/EMU-02。

### ⑨ 栈与并发安全网缺失
- **现象**：栈保护全关、无高水位；IRQ/SVC 共用 4 KiB `.sys_stack`；跨任务标志非 `volatile`；无锁无断言。
- **证据链**：批次 3 `FreeRTOSConfig.h:68,110`（overflow=0/high-watermark=0）、`main.c:201-203`（钩子成死代码）、`sys_ld.script:104-108`、`main.c:162-165`（IRQ 顶/SVC 顶-0x500）、`SysIRQ.c:21-22`＋批次 2/4 `M9`（显示指示位与 `UIForceRefresh` 非 volatile）＋批次 5 `C13`（`khicasRunning`/`ImmediateRefrush` 非 volatile）。
- **影响**：栈溢出/并发撕裂只能现场暴露；所有栈/内存类优化无法量化验证。
- **量化**：`.sys_stack` 4 KiB（两栈间隔 1,280 B）；任务栈 400/400/800/1,600 words；每异常额外 17+1 字（72 B）压任务栈；KhiCAS 栈 96 KB；`vm_saved_context[17*5]` 无硬上限（`llapi.c:44-58`）。
- **验证方法**：诊断构建打开 overflow=2＋high-watermark，跑 UI/FS 压力后读水位（OP-039）。

### ⑩ 编码与可维护性债务
- **现象**：GBK/CRLF 混用、死代码/影子框架、双份维护、构建面污染。
- **证据链**：`00-baseline.md` §9（139/139 CRLF，2 个非 UTF-8：`UICore.cpp`/`UI_Chinese.h`）＋批次 4 `M1/M2/M3/M4`（`GuiLite.h` 4,313 行/120,705 B、`UICore.h` `#if 0` 369 行、`SystemUI.c:80-292` LVGL 注释、无 `-finput-charset`）＋批次 3 `M4`（`DECDEF_LLSWI` 50 条双份维护）＋批次 6 `M5`（`System/KLib/CMakeLists.txt` 死文件、`quicklz`/`llapi` 死目标）＋批次 5 `M5`（三份键码枚举）。
- **影响**：误改/误启用影子框架风险；FatFs/FreeRTOS 升级冲突；工具链默认行为依赖（GBK 字节透传、`char` 默认无符号，`UICore.h:226`）。
- **量化**：非现役代码 ≈5,000+ 行 `[估]`；字库文本脚本 3,140,352 B 参与每次链接 `[实]`；CP936 双表 174 KB `[实]`；死目标 ≥4 个。
- **验证方法**：全仓引用面 grep（排除黑名单）＋删除前后 `size`/构建时间对比；编码治理须 `-finput-charset` 与 `-fexec-charset` **成对**（`system-graphics.md` §0-8）。

## 3. 去重后的 `OP-XXX` 候选排行

### 3.1 排序原则与层级
1. **第一层（OP-001..OP-031）**：正确性/内存安全/安全/构建正确性修复。权重 = 确定性 × 隔离性 × 静态可验证性；结构性改动（OP-005 契约变更、OP-009 生命周期重构）虽收益更大，但风险加权后排在"确定性小修"之后。
2. **第二层（OP-032..OP-039）**：性能/内存/功耗优化，须先消除第一层静默失效，否则 A/B 数据不可信。
3. **第三层（OP-040..OP-044）**：可维护性/验证链，投入产出比最低但为长期前提（含 EMU 队列）。
4. **优先级定义**：**高**=高严重度缺陷或直接支撑阶段 4 门禁；**中**=特定负载/配置下劣化或收益需实测；**低**=纯债务清理。全部 OP 状态为「待确认」。

### 3.2 第一层：正确性/内存安全/安全/构建正确性（31 条）

| 编号 | 标题 | 模块 | 类型 | 证据（file:line） | 预期收益（估算/实测） | 风险与副作用 | 验证方法 | 优先级 | 状态 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| OP-001 | MSC 应用层边界加固（INQUIRY/MscSetCmd/LBA40/返回值） | 批2 | 正确性/安全 | `OSLoader/msc_disk.c:176-182,367-370,384-388,336,417` | 消除 3 处确定越界＋2 处谎报成功；无运行时开销 `[待测]` | 极低：仅入参校验，不改 ABI | 静态断言＋主机枚举 INQUIRY/WRITE10 边界；编译零新增告警 | 高 | 待确认 |
| OP-002 | MTD 超时重试计数死循环 | 批2 | 正确性 | `OSLoader/HAL/mtd_up.c:144-169` | 消除 NAND 异常时任务永久挂起；兜底 `ECCResult` 生效 `[待测]` | 极低：单行重排；需确认超时策略 | 超时计数单测/错误注入；代码审查 | 高 | 待确认 |
| OP-003 | GPMI 写/擦完成判定比较错链 | 批2 | 正确性 | `OSLoader/drivers/stmp_gpmi.c:1286-1299` vs `:602,665,682,855` | 写/擦失败不再静默成功；保住 dhara 坏块标记 `[待测]` | 低：仅错误分支判定；需 NAND 异常验证 | 静态比对链数组；NAND 错误注入（受限） | 高 | 待确认 |
| OP-004 | `VM_Unconscious` 对字符串字面量 `strcat` | 批1 | 正确性 | `OSLoader/vectors.c:252`、`OSLoader/start.c:337` | 消除 panic 路径写 `.rodata` 的 UB 与重复越界写 | 极低：改为局部缓冲/只读输出 | 代码审查＋重复 panic 压测（模拟器） | 高 | 待确认 |
| OP-005 | 慢速 SWI 队满静默丢（统一可观测/错误通道） | 跨模块（批1/2/3/5） | 正确性/性能 | `OSLoader/vectors.c:207-209`、`LowLevelAPI/llapi.c:279,455-457`、`System/utils/sys_llapi.c:12-18` | 恢复同步 API 语义；消除丢帧/丢写/永久等待 `[估]` | 中：改两侧契约，需 guest 错误码约定 | 队满注入＋计数打点；全链路冒烟 | 高 | 待确认 |
| OP-006 | 缺页标志 4 类出口统一收口清零 | 批1 | 正确性 | `OSLoader/VmMgr/vmMgr.c:683-699,925,953-996`、`llapi.c:233-240` | 消除虚拟中断长期停摆与故障任务永久挂起 `[待测]` | 低-中：VM 热路径，需回归缺页压力 | 缺页计数/中断注入；压力测试 | 高 | 待确认 |
| OP-007 | `binBuf` 与 VM 页缓存解耦＋LBA 范围校验 | 批2 | 正确性/安全 | `OSLoader/start.c:386-388,412-425`、`msc_disk.c:312-317,392-397`、`vmMgr.c:139-145` | 消除 USB 与 VM 换页互踩；消除 1,536 B 越界 `[估]` | 中：需 32 KB 独立缓冲（SRAM 仅余 40 KB） | 并发压测（MSC 写＋VM 访问）；越界 LBA 回归 | 高 | 待确认 |
| OP-008 | UI 堆/字符串安全批修（title+1、vsnprintf、GBK 双边界、路径/目录上限） | 批4 | 正确性/内存安全 | `UICore.h:426-427,219-222,175-181`、`UICore.cpp:525,546-576,1027,1056-1060` | 消除堆溢出/栈溢出/越界读；崩溃面显著收窄 `[待测]` | 低：定点小改，逐项可独立验证 | 边界输入（长路径/深目录/异常 GBK）回归 | 高 | 待确认 |
| OP-009 | 显示帧缓冲生命周期与异步 flush 解耦 | 批4＋批2 | 正确性 | `System/graphics/UICore.cpp:343-345`、`UICore.h:46-51`、`display_up.c:69-93,346-359`、`llapi.c:479` | 消除 UAF/撕裂/失效栈帧写；恢复可靠性 `[待测]` | 中高：涉及挂起/恢复与队列排空策略 | 挂起-恢复压测＋EMU-03 截图；ASAN 类不可用→哨兵 | 高 | 待确认 |
| OP-010 | ZRAM OOM 回退与"不可压缩直存" | 批1 | 正确性 | `OSLoader/VmMgr/vmMgr.c:365-392,742-753,779-788`、`SystemConfig.h:52` | 把设计级 OOM（≈80 页即耗尽）降级为可恢复 `[估]` | 中高：压缩池/swap 策略改动，需 RAM 预算复核 | 构造不可压缩页压力；`zram_info` 计数 | 高 | 待确认 |
| OP-011 | `FTL_Sync`/`FTL_ClearAllSector` 队列化 | 批2＋批5 | 正确性 | `FTL_up.c:187-189,405-420,434`、`ff.c:1099-1100`、`msc_disk.c:259,268` | 消除 journal/map 数据竞争（guest f_sync × MSC）`[待测]` | 中：需补 `FTL_SYNC` 队列分支与超时 | 并发写压测（guest 写＋MSC 写） | 高 | 已实现并合并（`c575789`/`3c7959e`，08 §41） |
| OP-012 | swap 区/数据区边界约束（编译期/运行期） | 批1＋批2 | 正确性 | `vmMgr.c:757-760,802-810,1033`、`SystemConfig.h:140`、`msc_disk.c:219` | 防 guest RAM 扩展时静默覆写 FS 数据区 `[估]` | 低：断言/上限检查 | 编译期断言＋边界单元测试 | 中 | 待确认 |
| OP-013 | `checkAddressValid` 取消 `<512KB` 白名单并按 perm 校验 | 批1 | 正确性/安全 | `vmMgr.c:529-532`、`llapi.c:354,384,400,455,484-486,520-521,545-546` | 堵住 guest→loader RAM 越权读写（页池/TLSF/TCB） | 中：所有 LLAPI 入口行为变化，需全量回归 | 越权地址用例＋全链路冒烟 | 高 | 已实现并合并（`e5ad9d2`/`a0d63a4`，08 §38） |
| OP-014 | LL_SWI 地址/坐标校验补齐（MEM_PHY_INFO/SET_CONTEXT/DISPLAY_FLUSH） | 批1 | 正确性/安全 | `llapi.c:607-617,367-381,465-476` | 关闭任意写通道与驱动越界入口 | 低：加校验分支 | 非法指针/坐标用例 | 高 | 已实现并合并（`cc91457`/`3ff7b19`，08 §35） |
| OP-015 | 显示层内存/阻塞批修（DisplayPutStr、innerDisp*、忙等死锁、DMA 超时语义） | 批2 | 正确性 | `display_up.c:112-133,280-295,373-381,165-183,202-220`、`HAL/board_up.c:17-34` | 消除堆溢出、NULL memset、永久自旋、超时被吞 | 低-中：逐项小改 | 边界尺寸/失败注入；空指针路径 | 高 | 待确认 |
| OP-016 | SimpShell `\b` 无符号下溢与编辑键映射 | 批4 | 正确性 | `UICore.h:915,1041-1051`、`UICore.cpp:903,906` | 消除 ≈4 GB 偏移越界写；退格恢复可用 `[实]` | 极低：类型/分支修正＋映射修正 | 第 0 列按 MATH 用例；按键表回归 | 高 | 已实现并合并（`714a7a1`/`3c3ecda`，08 §36） |
| OP-017 | 键盘 ON 极性/去抖/事件链（含键序列号） | 批2＋批4＋批5 | 正确性 | `stmp_gpio.c:221,230,196-208`、`keyboard_up.c:66-74,150-162`、`llapi.c:433-435,151-171`、`UICore.cpp:1193-1225` | 恢复 ON 组合键与丢键（同批 ON+Fx 已生效，`672956c`） | 中：涉及宿主键通道与 UI 双方 | 按键注入矩阵（同按/先后按/长按） | 中 | 已实现并合并（`672956c`/`11726ec`，08 §45） |
| OP-018 | FS 就绪契约统一（mount/mkfs/crash 目录/重试） | 批5＋批4 | 正确性 | `System/drivers/SystemFs.c:104-140`、`UICore.cpp:936-963,1099-1108`、`CrashLog.c:44-59` | 消除启动竞态与"静默无日志"；基线 S2 的 13 可解释 `[实]` | 中：改初始化顺序，需 UI 启动回归 | 断 FS/格式化异常场景回归 | 高 | 待确认 |
| OP-019 | CrashLog 硬化（故障 SP、`f_sync`、异常上下文不落 FS） | 批5＋批4 | 正确性 | `System/crush/CrashLog.c:64-81,127,143-149,176-195,317-352`、`main.c:201-222` | 崩溃可取证且不二次破坏 `[待测]` | 中：异常上下文策略需设计 | 注入 panic/断言；模拟器检查落盘 | 中 | 待确认 |
| OP-020 | KhiCAS 桩缺陷集（memory_load 反转、fr 未初始化、句柄泄漏、OOM 野指针 free） | 批5 | 正确性 | `khicas_stub.cpp:941-947,745-755,555-565`、`kcasporing_gl.c:27,412-425` | 修复核心功能恒失败与堆损坏 `[实]` | 低：逐项独立可验证 | 功能冒烟（F1 进 KhiCAS）＋OOM 注入 | 高 | 已实现并合并（`01d8402`/`4c06499`，08 §34；OOM 注入未做） |
| OP-021 | 调频 LOCK/BUSY 等待与 VM 分频上限 | 批2 | 正确性 | `stmp_clkctrl.c:17-20,79-106`、`llapi.c:496-513` | 消除超频/欠压复位风险；分频可控（默认写值不变，EMU-PROFILE `[实测]`） | 中：时钟树改动需示波器/真机验证 | 频率实测＋压力/复位回归 | 高 | 已实现并合并（`150073c`/`a3664df`，08 §44） |
| OP-022 | tick 精度校准（reload 四舍五入＋实测标定） | 批2 | 正确性 | `stmp_timer.c:65-73`、`timer_up.c:20` | 时基偏差 +2.4%~5.7% → 可标定到 <1% `[待测]` | 低：单点常量修正；需实测确认 | GPIO 翻转/计时对照 | 中 | 已实现并合并（`9026750`/`6aaf543`，08 §39） |
| OP-023 | 定时器守护任务内 `portMAX_DELAY` 阻塞 | 批1＋批2 | 正确性 | `llapi.c:140-150,281` | 消除队列满时全部软件定时器停摆 | 低-中：改非阻塞投递＋溢出策略 | 队列满注入；tick 计数 | 高 | 已实现并合并（`76e8d22`/`7578d2d`，08 §33） |
| OP-024 | 调试输出治理（ISR/热路径/PrintTask） | 跨模块（批1/2/3/5） | 正确性/性能/功耗 | `HAL/interrupt_up.c:150`、`stmp_lcdif.c:330-332`、`stmp_power.c:32-59`、`stmp_lradc.c:75`、`stmp_gpmi.c:1248-1312`、`SysIRQ.c:53`、`debug.h:15`、`stub.c:189-191`、`main.c:51,52-87,190` | 消除 ISR 内阻塞式 printf；削减空闲唤醒 `[估]` | 低：改计数/环形缓冲；日志完整性下降 | 串口日志回归＋中断时延测量 | 高 | 已实现并合并（`e32b1ac`/`8f38e15`，08 §40） |
| OP-025 | C++ 红线落实（`-fno-exceptions -fno-rtti`，评估去 `-lrdimon`） | 批3＋批4＋批6 | 正确性/ROM | `System/CMakeLists.txt:73,79`、`System/applications/user/khicas/CMakeLists.txt:16-24`、`sys_ld.script:71-80` | 消除异常/UB 路径与半主机风险；`.exidx` 可缩减 `[估]` | 低-中：需先确认无 throw/typeid；可能改变错误路径行为 | 编译选项抓取＋`readelf` 查符号/BKPT | 高 | 待确认 |
| OP-026 | 堆三口径统一＋单一内存配置头＋链接期断言 | 批3＋批6 | 正确性/可维护性 | `sys_ld.script:3`、`SysConf.h:16-18`、`OSLoader/Config/SystemConfig.h:42,51-52`、`newlib_stub.c:43,62`、`ldr_ld.script:39-54` | 消除 60 KiB 越窗与"200/160/276"三义；RAM 预算可审 `[实/推算]` | 中：跨 guest/host 常量重排 | map 断言＋分配压力测试 | 高 | 待确认 |
| OP-027 | 链接脚本与启动契约加固（通配/ASSERT/头校验 `&&`→`||`） | 批6＋批1＋批3 | 正确性/可维护性 | `Script/ldr_ld.script:16-54`、`Script/sys_ld.script:55-112`、`OSLoader/start.c:216,248`、`sys_signer/main.c:117-121` | orphan 段落点与 bss/堆边界可控；启动头语义一致 `[待验证]` | 低-中：可能暴露既有 orphan 布局变化 | `.map`＋`readelf` 对照；构建回归 | 高 | 待确认 |
| OP-028 | SB 打包失败门禁＋产物存在性/格式校验 | 批6 | 正确性/可复现 | `tools/sbtools/elftosb.c:456,460`、`sb.c:305-309,500-511`、`OSLoader/CMakeLists.txt:134-138` | 消除"构建成功但镜像缺失/半写" `[待测]` | 极低：仅返回码与后置检查 | 故障注入（只读输出目录）＋产物头校验 | 高 | 待确认 |
| OP-029 | 镜像完整性策略显式化（SB 零密钥/弱哈希/威胁模型） | 批6 | 安全/决策 | `sb.c:313,371-377,479-486`、`sys_signer/main.c:27-68,129`、`OSLoader/CMakeLists.txt:124,136` | 安全属性可审计；避免误以为"已签名" `[实]` | 高（决策项）：需用户确认威胁模型 | 文档化＋重打包演示（只读镜像） | 高 | 已决策：选项 B 已实施（`881af96`） |
| OP-030 | USB DCD/CDC 健壮性（拔出检测/EP0 忙等/CDC 768 B/DeviceAddr） | 批2 | 正确性 | `stmp_usbdcd.c:412-420,595-607,291-326`、`start.c:767-768,960-961`、`cdc_device.c:63-66` | 消除 3 s 阻塞、截断与 1 B 越界；插拔状态可靠 `[待测]`（静态修复已合并，`54598da`） | 中：DCD 行为改动需 USB 主机回归 | 插拔/大包 CDC/EP0 异常回归 | 中 | 已实现并合并（`54598da`/`4abc68d`，08 §43） |
| OP-031 | 宿主工具加固（sysigner/sbtools 不可信输入） | 批6 | 安全/正确性 | `sys_signer/main.c:27-68,79-80,114-135`、`sb.c:739-774,982-983,1154-1168`、`elf.c:672-684` | 消除栈溢出/32 位回绕/下溢读；工具可安全处理外部镜像 `[实]` | 低：只影响宿主工具 | 畸形镜像/符号表用例＋模糊测试（允许范围内） | 中 | 待确认 |

### 3.3 第二层：性能/内存/功耗优化（8 条）

| 编号 | 标题 | 模块 | 类型 | 证据（file:line） | 预期收益（估算/实测） | 风险与副作用 | 验证方法 | 优先级 | 状态 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| OP-032 | 显示性能：脏矩形＋批量窗口＋状态栏整行＋初始化忙等 | 批2＋批4＋批5 | 性能/功耗 | `UICore.h:61,93,117,170,213`、`display_up.c:325-359,432-482`、`stmp_lcdif.c:490-527,558-578`、`kcasporing_gl.c:57-78` | SWI 次数 ↓1–2 个数量级、数据量 ↓8–32×，空闲显示流量 ↓≈95% `[估]` | 中：需保证直写/兜底刷新正确性；显示时序依赖模拟器偏差 | 前后 SWI 计数/字节数/EMU-PROFILE＋截图回归 | 高 | 待确认 |
| OP-033 | 缺页与页表性能（去冗余 TLB flush、页缓存哈希、整扇区读、首次写双缺页） | 批1 | 性能 | `mmu.c:359,429`、`vmMgr.c:733,823,914,947,308-328,722-727`、`mtd_up.c:339-341` | 缺页固定成本与 boot 期 9,216 次 flush 显著下降 `[估]` | 中：VM 热路径改动，需压力回归 | `g_page_*_fault_cnt`＋启动耗时＋压力测试 | 中 | 待确认 |
| OP-034 | 临界区快路径化＋per-task nesting＋tick 丢失补偿 | 批3 | 性能/正确性 | `portmacro.h:240-241`、`portISR.c:46,116-138`、`llapi.c:325-328,145-149` | 内核临界区 SWI 数量级下降；tick 不再丢（180 s 压测 Rep 43/Lost 0）`[实测]` | 高：双状态合并/快路径涉及调度器语义 | 临界区压测＋tick 计数＋调度时序回归 | 高 | 已实现并合并（`82a6f09`/`e27a5bd`，08 §46） |
| OP-035 | FS 写放大/同步/TRIM/错误分层 | 批5＋批2 | 性能/寿命 | `khicas_stub.cpp:702-708`、`ff.c:1099-1100`、`diskio.c:101-110,53-57`、`FTL_up.c:341,343,367,373` | 显著降写放大与延迟；错误可诊断 `[估]` | 中：掉电丢数据窗口增大，需策略确认 | 写入字节数/耗时 A/B＋掉电策略评审 | 中 | 已确认（≤4096 B/≤500 ms 窗口接受；参数 4096 B/500 ms 定版） |
| OP-036 | KhiCAS 内存收敛（32.5 KB 闲置虚屏、96 KB 栈语义） | 批5 | 内存 | `kcasporing_gl.c:51,101,419-420`、`SysConf.h:45`、`main.c:132` | 直接回收 32,512 B 堆；栈语义澄清后可评估大幅回收 `[实/推算]` | 低：`khicas_1bpp=1` 时跳过分配；栈需高水位实测 | `size`/堆剩余量＋KhiCAS 功能冒烟 | 中 | 已确认（保持 `VGL_BAND_ROWS=4`，净回收 31,488 B） |
| OP-037 | 构建体积/速度（System `--gc-sections`、字库二进制化、libc 口径、`--parallel`） | 批6＋批5 | ROM/构建 | `System/CMakeLists.txt:56,70-72,79`、`sys_ld.script:62-69`、`build.yml:88`、`fonts/fonts_hzk16s.ld` | vmROM 余量提升（数 KB~数十 KB，估）；链接/CI 时间下降 `[估]` | 中：gc-sections 可能误删强保留符号；需 `size`/map 对照 | 前后 `size`＋`.map`＋功能冒烟 | 中 | 待确认 |
| OP-038 | 可复现构建与 CI 门禁（SOURCE_DATE_EPOCH、PR 触发、工具链断言、产物 SHA256） | 批6 | 可复现/质量 | `System/CMakeLists.txt:94-107`、`sb.c:148-157,191-192,313`、`build.yml:82-83` | 两次构建可比；A/B 与回归可信 `[待测]` | 低：只改构建脚本/CI | 两次构建 SHA256 一致；PR 触发验证 | 中 | 待确认 |
| OP-039 | 可观测性（栈高水位、队满计数、tick 丢失、缺页/压缩计数） | 跨模块（批1/3/5） | 可观测性 | `FreeRTOSConfig.h:68,110`、`main.c:51,52-87`、`llapi.c:44-58`、`vmMgr.c:132-133` | 为所有栈/内存/时基优化提供量化门禁 `[估]` | 低：仅诊断构建/计数；发布版开关控制 | 诊断构建跑 UI/FS 压力后读计数 | 中 | 待确认 |

### 3.4 第三层：可维护性/验证链（5 条）

| 编号 | 标题 | 模块 | 类型 | 证据（file:line） | 预期收益（估算/实测） | 风险与副作用 | 验证方法 | 优先级 | 状态 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| OP-040 | 死代码与影子框架清理（GuiLite、`#if 0`、LVGL 注释、死目标/死文件、`stream_buffer.c`） | 批1＋批2＋批4＋批5＋批6 | 可维护性 | `GuiLite.h` 全文件、`UICore.h:247-384,599-664,666-896`、`SystemUI.c:80-292`、`System/KLib/CMakeLists.txt`、`VmMgr/CMakeLists.txt:4`、`LowLevelAPI/CMakeLists.txt:3`、`System/CMakeLists.txt:33` | 维护面 ↓≈5,000 行 `[估]`；消除误启用/误改 | 低：纯删除，需引用面确认 | 全仓 grep 引用面＋`size` 对比＋构建回归 | 中 | 待确认 |
| OP-041 | 编码治理（GBK 成对 `-finput/-fexec-charset`、CRLF 门禁） | 批4＋批1＋批6 | 可维护性 | `System/CMakeLists.txt:67-74`、`UICore.cpp:2`、`UI_Chinese.h:1`、`UICore.h:226` | 消除工具链默认行为依赖与乱码风险 `[实]` | 中：必须成对设置，否则屏显乱码 | 构建日志＋中英文屏显截图回归 | 中 | 待确认 |
| OP-042 | 契约边角统一（VROMLoader 死代码、`LL_IRQ_MMU/SERIAL`、`LL_SWI_PWR_*`、`basic_api` 边界） | 批1＋批3 | 正确性/可维护性 | `VROMLoader.c:18-37,110-143`、`SysIRQ.c:58-63,107-108`、`llapi_code.h:44-46`、`basic_api.c:17,44,85,147,156,178,225-226,250-252`、`llapi.c:313-323` | 消除缺失 `break`/空往返/未实现号段与边界歧义 `[待测]` | 低-中：需确认调用面 | 静态审查＋边界用例 | 中 | 待确认 |
| OP-043 | 头文件自洽与枚举/语言表单一来源 | 批4＋批5 | 可维护性 | `UICore.h` 缺 include、`UI_Language.h:5-39`、`UI_Config.h:29-31`、`keyboard.h:30-128`、`keyboard_gii39.h:32-134`、`OSLoader/HAL/keyboard_up.h:42-94`、`UI_Chinese.h:24-26,29` | 消除重复定义/包含顺序/三份键码漂移 | 低：编译期化 | 全仓 include 面核对＋编译回归 | 低 | 待确认 |
| OP-044 | EMU 验证链固化（EMU-01..04，见 §4.2） | 批6＋环境 | 验证链 | `00-baseline.md` §7.3/§8/§10；`TASKS.md` EMU-01..04 | 建立可复现全链路冒烟与视觉/按键回归 `[待测]` | 中：模拟器为仓外工具，需固定版本/差异登记 | EMU-01 联合启动通过＋脚本断言 | 中 | 待确认 |

### 3.5 合并、降级、剔除说明
- **跨模块合并（11 组，原始候选从 147 降为 44）**：① 慢 SWI 队满/错误码：批1 §7-3、批2 C41、批3 OP-SWI-01、批5 OP-FS-07 → **OP-005**；② ISR/热路径 printf：批1 §7-19、批2 OP-DRV-07/OP-STO-06、批3 OP-SWI-04、批3 OP-RT-01 → **OP-024**；③ 显示链路：批2 OP-DRV-01/02/08/11/12/13、批4 OP-UI-01/02/03/04/09/10、批5 OP-APP-02 → **OP-009（生命周期）＋OP-032（性能）**；④ 键输入：批2 OP-DRV-10、批4 OP-UI-05、批5 OP-MATH-03 → **OP-017**；⑤ FTL/FS 写：批2 OP-STO-03、批5 OP-FS-04/07 → **OP-011＋OP-035**；⑥ C++ 红线：批3 OP-RT-02、批4 M6、批6 OP-BLD-02 → **OP-025**；⑦ 堆口径：批3 OP-KRN-01、批6 OP-BLD-01/C5、批1 M8 → **OP-026**；⑧ 链接脚本/启动契约：批6 OP-BLD-01/C7、批3 OP-KRN-02/03 → **OP-027**；⑨ 可复现/CI：批6 OP-BLD-04/06、M1/M2 → **OP-038**；⑩ 死代码：批4 OP-UI-13、批1 §7-21/22、批2 M1/M6、批6 OP-BLD-07、批5 OP-APP-04/M4 → **OP-040**；⑪ 构建体积：批5 OP-APP-04、批6 OP-BLD-03/08 → **OP-037**。
- **降级**：OP-012（swap 边界当前不可达，仅防御扩展）、OP-017（ON 极性属"待验证"，需先复现）、OP-019（崩溃路径概率低）、OP-022（偏差已定性，修复为标定）、OP-030/031（宿主工具/USB 细节）→ 中。
- **剔除/不单列**：① `SetTimer/KillTimer` 死代码与 `kcas_timer` 缺陷 → 并入 OP-020/OP-040；② tjpgdec 空链接 → 并入 OP-037；③ GMP ABI 漂移（`gmp.h:2319-2320`，待验证）与数学库使用面 → 挂 OP-031 上游核实项，证据不足以单列；④ `AP=00+R=1` 语义、DFLPT、PLL LOCK 硬件真值 → 待《ARM926EJ-S TRM》，不产生 OP；⑤ 旧模拟器版本号/`PrintWindow` 抓屏 → 环境事实，并入 OP-044/§4.3。

### 3.6 Top10 详情（AGENTS §6 模板）

### OP-001：MSC 应用层边界加固
- **模块/文件**：批次 2，`OSLoader/msc_disk.c`；`OSLoader/start.c` 的 `binBuf` 提供点仅做引用（解耦见 OP-007）。
- **问题**：INQUIRY 把 11 B 拷进 `vendor_id[8]`；`MscSetCmd` 定长 32 B 读 16 B 源；WRITE10 空首字节触发 `buffer[0xFFFFFFFF]=0`；MSC 回调丢弃 FTL 返回值仍报成功。
- **证据**：`msc_disk.c:176-182`、`:367-370`、`:384-388`、`:336,363,417,441`；`start.c:404,427-432,444`。
- **当前行为**：3 处越界/越界读由主机命令直接可达；`MscSetCmd` 越界内容可经 LBA40 READ 回传主机；FTL 失败被掩盖为主机写入成功。
- **建议方案**：所有拷贝改 `memcpy(dst, src, MIN(sizeof(dst), len))` 并显式截断；`MscSetCmd` 加长度参数并在调用点传 `sizeof`；LBA40 解析先判 `strlen>0 && bufsize>0` 再索引；MSC 回调检查 `FTL_Read/WriteSector` 返回值并置 SCSI sense/返回错误长度。
- **预期收益**：消除确认的 3 处内存安全缺陷＋2 处谎报成功；运行期零开销 `[待测]`。
- **风险与副作用**：极低。仅应用层入参校验，不改 USB 描述符与 FTL 语义；需回归主机枚举与读写。
- **验证方法**：编译零新增 warning；静态断言/代码审查；主机脚本对 INQUIRY、WRITE10（lba 0/40/167）与 CDC 边界回归。
- **回滚方案**：`msc_disk.c` 单文件 `git checkout -- OSLoader/msc_disk.c`。
- **优先级**：高 ｜ **状态**：待确认

### OP-002：MTD 超时重试计数死循环
- **模块/文件**：批次 2，`OSLoader/HAL/mtd_up.c`。
- **问题**：超时分支 `goto retry;` 位于 `retry_cnt--;` 之前，递减不可达 → `retry_cnt` 恒为 5，NAND 卡死时无限重发 DMA 链；`ECCResult=0x0E0E0E0E` 兜底永不生效。
- **证据**：`mtd_up.c:144-169`（`goto retry;`/`retry_cnt--;` 顺序）、`:75-76`（初值）。
- **当前行为**：NAND 异常时 MTD 任务永久挂起，FS/USB 所有依赖方一起挂死。
- **建议方案**：`retry_cnt--` 前移（或改为 `for` 循环），超时后置 `mtd_opa_done=true` 并返回明确错误码；重试次数/超时值放入可配置宏。
- **预期收益**：消除永久挂起；错误可上报 `[待测]`。
- **风险与副作用**：极低。仅循环控制重排；需确认重试语义（5 次/2000 ms 是否合理）。
- **验证方法**：代码审查＋超时路径单元测试（打桩 `mtd_opa_done` 永不置位）；NAND 错误注入（受限）。
- **回滚方案**：`mtd_up.c` 单文件回滚。
- **优先级**：高 ｜ **状态**：待确认

### OP-003：GPMI 写/擦完成判定比较错链
- **模块/文件**：批次 2，`OSLoader/drivers/stmp_gpmi.c`。
- **问题**：WRITE/ERASE 的 psense 错误判定都拿 `CURCMDAR == &chains_read[8]` 比较，而写/擦错误链分别是 `chains_write[10]`/`chains_erase[8]` → 错误分支永不命中，写/擦失败一律 `MTD_upOpaFin(0)` 报成功。
- **证据**：`stmp_gpmi.c:1286-1299` vs `:602,665,682,778,840,855`。
- **当前行为**：NAND 写/擦错误被静默吞掉；叠加 MTD 重试死循环（OP-002）时任务永久挂起；dhara 无法标记坏块（`FTL_up.c:68-79`）。
- **建议方案**：按操作类型分别比较正确链尾/错误描述符；把链数组与操作类型绑定为静态表；错误路径统一经一次 `MTD_upOpaFin(err)` 上报。
- **预期收益**：写/擦错误可见，坏块管理恢复有效 `[待测]`。
- **风险与副作用**：低。仅错误分支判定；需确认 NAND 完成语义与链数组下标（`stmp_gpmi.c:81-95`）。
- **验证方法**：静态比对链数组定义与四类操作；受限 NAND 错误注入（或模拟器侧 GPMI 状态注入）；FS 写压测。
- **回滚方案**：单文件回滚 `stmp_gpmi.c`。
- **优先级**：高 ｜ **状态**：待确认

### OP-004：`VM_Unconscious` 对字符串字面量 `strcat`
- **模块/文件**：批次 1，`OSLoader/vectors.c`、`OSLoader/start.c`。
- **问题**：`VM_Unconscious(NULL,"[UND]",…)`（`vectors.c:252`）→ `strcat(res," ")`（`start.c:337`）直接改写 `.rodata` 字面量；异常处理器路径内重复 panic 持续越界写。
- **证据**：`vectors.c:252`、`start.c:337`。
- **当前行为**：panic 显示路径写只读段，属未定义行为；重复触发可破坏相邻字面量/常量。
- **建议方案**：`VM_Unconscious` 使用局部有界缓冲拼接（或传长度并只读输出），不修改入参字面量；补编译期 `const` 告警核对。
- **预期收益**：消除 UB 与异常路径越界写 `[实]`（代码事实）。
- **风险与副作用**：极低。局部缓冲上限（≤32 B）足以覆盖 panic 文本。
- **验证方法**：代码审查＋重复 panic 压测（模拟器）；编译零新增 warning。
- **回滚方案**：`vectors.c`/`start.c` 单点回滚（两处必须同 commit）。
- **优先级**：高 ｜ **状态**：待确认

### OP-005：慢速 SWI 队满静默丢（统一可观测/错误通道）
- **模块/文件**：跨模块；`OSLoader/vectors.c`、`OSLoader/LowLevelAPI/llapi.c`、50 条包装 `System/utils/sys_llapi.c/.h`。
- **问题**：`xQueueSendFromISR` 返回值未检查且 case 落穿到 `vTaskSwitchContext()`；队满时调用既不返回错误也不唤醒服务方；guest 侧无错误码/超时，失败分支不写 `pRet` → 应用读陈旧 `R0`。
- **证据**：`vectors.c:207-209`、`llapi.c:279,294,455-457,520-523,620-631,634`、`sys_llapi.c:12-18`；同源后果见批次 5 `llapi.c:520-523,545-548`。
- **当前行为**：显示丢帧、Flash 写丢失、FS 写失败无感知；一次队满可能让 guest 永久等待（配合批 3 C1）。
- **建议方案**：分两步——(a) 最小可见化：检查返回值、维护满队列计数与 `-EAGAIN`，失败时写 `pRet` 并唤醒调用者；(b) 契约扩展：guest 增加统一错误返回通道与有限重试策略，慢 SWI 改"可失败"语义并更新 50 条包装。
- **预期收益**：恢复同步 API 语义，消除静默丢帧/丢写/永久等待 `[估]`；为渲染批量化（OP-032）提供背压基础。
- **风险与副作用**：中-高。改跨 VM 契约需两侧同步；错误路径可能暴露既有调用者不检查返回值的缺陷（需全量审计调用点）。
- **验证方法**：诊断构建注入队列满（压测 `ll_*`）＋计数断言；全链路冒烟；`EMU-PROFILE` SVC-HIST 对照。
- **回滚方案**：分两个独立 commit（可见化/契约扩展），任一可单点 revert；`vectors.c`/`llapi.c`/`sys_llapi.*` 文件级回滚。
- **优先级**：高 ｜ **状态**：待确认

### OP-006：缺页标志 4 类出口统一收口清零
- **模块/文件**：批次 1，`OSLoader/VmMgr/vmMgr.c`、`OSLoader/LowLevelAPI/llapi.c`。
- **问题**：`g_vm_in_pagefault` 只在页级成功路径清零；段重载成功、非法地址、未知 map、未知 FSR 四类出口均不复位；`LLIRQ_task` 以该标志让路 → 一次坏 fault 后虚拟中断永久停摆。
- **证据**：`vmMgr.c:683-699,925,953-996`、`llapi.c:233-240`。
- **当前行为**：故障任务永久挂起，VM 中断停摆，且无计数/日志退出通道。
- **建议方案**：把 flag 管理收敛到单一 `pagefault_begin/end` 收口（或改用事件组/计数）；全部出口统一 resume＋计数＋有限重试/panic 策略；补 `volatile` 与编译屏障。
- **预期收益**：消除 VM 永久停摆；异常可观测 `[待测]`。
- **风险与副作用**：低-中。改动 VM 热路径；错误策略需与批 3 的 tick/堆语义一致。
- **验证方法**：缺页压力＋非法地址注入；`g_page_*_fault_cnt` 与中断计数对照。
- **回滚方案**：`vmMgr.c`/`llapi.c` 文件级回滚。
- **优先级**：高 ｜ **状态**：待确认

### OP-007：`binBuf` 与 VM 页缓存解耦＋LBA 范围校验
- **模块/文件**：批次 2，`OSLoader/start.c`、`OSLoader/msc_disk.c`；引用 `VmMgr/vmMgr.c`。
- **问题**：`binBuf = VMMGR_GetCacheAddress()` 实为 200 KB VM 页缓存池基址；LBA104-167 无长度校验（`lba=167` 可写至 34,304 B，越 32 KB 区 1,536 B）；读路径未判空；CDC BIN 模式与 VM 换页可互踩。
- **证据**：`start.c:386-388,412-425`、`msc_disk.c:312-317,392-397`、`vmMgr.c:92,139-145`。
- **当前行为**：USB 写入直接覆盖 VM 页缓存；越界 LBA 覆盖相邻缓存页/元数据。
- **建议方案**：为 BIN/MSC 缓冲分配独立静态区（需 SRAM 预算；优先从 OP-036 回收的 32,512 B 或 OP-040 死区中划出），或按需临时 malloc + 拷贝；LBA/长度做范围校验并返回错误。
- **预期收益**：消除 USB↔VM 互踩与 1,536 B 越界 `[估]`。
- **风险与副作用**：中。SRAM 余量仅 40,099 B（`00-baseline.md:136`），32 KB 独立缓冲必须先从 OP-036/040 回收。
- **验证方法**：并发压测（MSC 写＋VM 访问）；越界 LBA 用例；`rom.elf`/`sys.elf` 尺寸对照。
- **回滚方案**：`start.c`/`msc_disk.c` 文件级回滚。
- **优先级**：高 ｜ **状态**：待确认

### OP-008：UI 堆/字符串安全批修
- **模块/文件**：批次 4，`System/graphics/UICore.h`、`UICore.cpp`。
- **问题**：窗口标题 `pvPortMalloc(strlen)`＋`strcpy` 恒定少 1 B；`char buffer[256]`＋无界 `vsprintf`（实参可来自 2,048 B `pathNow`）；GBK 字模下标无下界与合法性校验；文件管理器堆/字符串无界（`calloc/malloc` 不判返回值、目录项/路径无长度上限）。
- **证据**：`UICore.h:426-427,219-222,175-181`、`UICore.cpp:318,525,546-576,1027,1056-1060`。
- **当前行为**：每次建窗写坏 1 B 堆元数据；长路径踩 3,200 B UI 栈；异常 GBK 字节产生野读与字形错误。
- **建议方案**：`+1` 分配并以 `vsnprintf` 替换；GBK 下标做 `0xA1..0xFE` 全边界校验与上界 `>=`；文件管理路径/目录项加长度上限并统一判空；标题改用 `"%s"`（格式串漏洞一并修）。
- **预期收益**：崩溃面显著收窄 `[待测]`；无正常运行期成本变化。
- **风险与副作用**：低。逐项小改、可独立验证；长路径上限需与 FatFs `FF_MAX_LFN` 对齐。
- **验证方法**：边界输入（超长路径/深目录/非法 GBK/空返回）；模拟器 UI 冒烟＋截图回归。
- **回滚方案**：`UICore.h`/`UICore.cpp` 文件级回滚（GBK 文件须保留编码编辑）。
- **优先级**：高 ｜ **状态**：待确认

### OP-009：显示帧缓冲生命周期与异步 flush 解耦
- **模块/文件**：批次 4＋批次 2，`System/graphics/UICore.cpp`、`UICore.h`、`OSLoader/drivers/display/display_up.c`、`OSLoader/LowLevelAPI/llapi.c`。
- **问题**：`UI_Suspend` 直接 `vPortFree(disp_buf)`，而显示队列（4）＋LLAPI 队列（8）中最多 12 个 flush 请求仍持有该缓冲裸指针，且 `fin` 是调用者栈上变量地址；`block=false` 使 VM 可在再次改写/释放后仍被驱动读取。
- **证据**：`UICore.cpp:343-345`、`UICore.h:46-51,61`、`display_up.c:69-93,346-359`、`llapi.c:479,455`。
- **当前行为**：UAF/撕裂/失效栈帧写；4 个以上请求时队列满阻塞（`display_up.c:87`）。
- **建议方案**：三选一（阶段 3 定）——(a) 挂起前排空两队列（同步 barrier）；(b) 提交时拷贝矩形到驱动侧缓冲（成本换安全）；(c) 双缓冲＋队列持有引用计数。`fin` 改为堆事件或信号量。
- **预期收益**：消除 UAF/撕裂；恢复路径可靠 `[待测]`。
- **风险与副作用**：中-高。(b) 增加拷贝/内存；(c) 改动面大；需与 OP-032 脏矩形方案联合设计。
- **验证方法**：挂起-恢复循环压测（KhiCAS 反复进出）；EMU-03 截图；哨兵/魔术字检查帧缓冲。
- **回滚方案**：按方案粒度独立 commit；`display_up.c`/`UICore.*` 可分开回滚。
- **优先级**：高 ｜ **状态**：待确认

### OP-010：ZRAM OOM 回退与"不可压缩直存"
- **模块/文件**：批次 1，`OSLoader/VmMgr/vmMgr.c`、`OSLoader/Config/SystemConfig.h`。
- **问题**：ZRAM 容量按 3:1 硬编码；`save_cache_page` 只有"压缩后 realloc"或"≥276 走 swap"两条路，无"不可压缩直存/回退"分支；OOM 返回 -2 直接杀 guest；realloc 失败丢指针。
- **证据**：`vmMgr.c:365-392,742-753,779-788,380-387`、`SystemConfig.h:52`。
- **当前行为**：LZO 最坏输出 > 输入，按最坏 ~1.13 KB/页估算约 80 页不可压缩数据即耗尽 92 KB 池 → guest 被 OOM 杀死。
- **建议方案**：压缩失败/超阈值走"原页直存（带长度头）"或快速回退 swap；修 realloc 失败回滚；OOM 路径改为可恢复错误＋可观测计数；容量参数与页缓存配比可配置。
- **预期收益**：设计级 OOM 降级为可恢复 `[估]`；`zram_info` 可量化。
- **风险与副作用**：中高。压缩页格式/生命周期改动，需 RAM 预算与断电一致性复核。
- **验证方法**：构造不可压缩页压力（随机数据写 VRAM）；`zram_info`/`Compression_rate` 前后对照；长跑稳定性。
- **回滚方案**：`vmMgr.c` 压缩路径分 commit 回滚；配置宏恢复默认。
- **优先级**：高 ｜ **状态**：待确认

> Top10 = 第一层排名前 10 条（OP-001..OP-010），均给出完整模板；其余 OP 仅列表（阶段 3 选定后再展开）。

## 4. 构建门禁、验证链与 EMU 队列

### 4.1 构建门禁建议（批次 6 §9 的 5 条，按投入排序）
1. **map 断言门禁**：构建必产 `.map`，脚本断言 `_init`@0x0、`__init_data == LOADADDR(.data)`、`__bss_end <= HEAP_END`、`__HEAP_START` 不与 orphan 相交（对应 OP-027；证据 `Script/ldr_ld.script:16-54`、`Script/sys_ld.script:55-112`）。
2. **产物存在性/格式门禁**：`OSLoader.sb`、`ExistOS.sys` 存在且头部 `STMP`/魔数/段数/非零 hash（OP-028；证据 `tools/sbtools/elftosb.c:456,460`、`OSLoader/CMakeLists.txt:134-138`）。
3. **选项门禁**：抓取编译命令断言 `-fno-exceptions -fno-rtti` 生效（OP-025；证据 `System/CMakeLists.txt:73,79`）。
4. **可复现门禁**：`SOURCE_DATE_EPOCH` 两次构建产物 SHA256 一致（OP-038；证据 `System/CMakeLists.txt:94-107`、`sb.c:148-157,191-192`）。
5. **PR 门禁**：`pull_request` 触发＋`--parallel`＋工具链版本断言（OP-038；证据 `build.yml:3-6,88`）。

### 4.2 EMU-01..04 现状与建议实施顺序（引用 `TASKS.md:161-168`，不重复其结论）
| 编号 | 现状（TASKS） | 与本文关系 | 建议顺序 |
| :--- | :--- | :--- | :--- |
| EMU-04 | **已完成登记**（`out/phase0/emugii-local-diff.patch`） | 显示时序结论的偏差前提（`00-baseline.md` §7.1/§10.1） | 已具备，保持 |
| EMU-02 | 进行中（构建入口已固化 `out/phase0/build.ps1`） | OP-038 的脚本宿主 | **1**：先补"构建→超时冒烟→日志断言→机器可读结果" |
| EMU-01 | **已批准，待实施**；S4 全链路未达成 | 解锁 OP-005/006/007/010 等所有跨侧 A/B | **2**：flash 注入或 host 文件桥，联合启动 `rom.bin`+`ExistOS.sys` |
| EMU-03 | **已批准，待实施**（批次 4/6） | 支撑 OP-009/032/017 的视觉与按键回归 | **3**：LCD 截图＋按键注入 |
> 顺序理由：EMU-02 是所有脚本的入口（投入最小）；EMU-01 是跨侧 A/B 的前提；EMU-03 依赖前两者且只服务显示/输入类。对应统一候选 OP-044。

### 4.3 验证链缺口（引用 `00-baseline.md`）
- **无真机**（ENV-06，`00-baseline.md:256`）：所有资源/性能结论只能"模拟器实测/估算"，功耗类只能估算。
- **EmuGII 外部修改**：`stmp3770_lcdif.c` +4 行未提交（`00-baseline.md:189,255`，ENV-05），显示时序结论须注明偏差。
- **全链路联合冒烟未达成**：S3 不兼容本次 `rom.bin`、S4 未达成（`00-baseline.md:219-220`）。
- **仓库内无模拟器源码/无自动化验证脚本**（`00-baseline.md:208`）；`devkit/` 为未跟踪遗留，不可复现。
- **单测缺失**：仓库无 test 目标；正确性门禁暂只能"编译零新增 warning＋静态检查＋边界用例"。
- **基线门禁值**：9 warnings 全为第三方 KhiCAS 头 `-Wregister`（`00-baseline.md:167-177`）→ 阶段 4 "零新增 warning" 以此为准；Ninja 生成器在本仓不可用（`00-baseline.md:67-73`）。

## 5. 阶段 2 阶段门与推荐（前 3 优化点）

**阶段门**：请用户从 §3 的 44 条候选中**选定 1 条**进入阶段 3（单点方案设计，不改源码）。推荐如下：

1. **首推 OP-001：MSC 应用层边界加固**。理由：证据最硬（3 处确定越界/越界读＋2 处谎报成功，均为静态可证）；改动隔离在 `msc_disk.c`（仅少量调用点长度参数），不触碰 VM/RTOS 契约；正确性门禁不需要真机或模拟器（编译零新增 warning＋主机枚举边界即可）；回滚为单文件。适合作为"第一个单点单提交"。
2. **次选 OP-005：慢速 SWI 队满可观测/错误通道**。理由：跨模块杠杆最高（显示丢帧、Flash 写丢失、FS 错误不可见、临界区压测均以此为观察面）；但需两侧契约变更，建议阶段 3 先设计"最小可见化"（返回值检查＋计数＋`pRet` 写入），把契约扩展留作第二阶段。
3. **第三选 OP-003：GPMI 写/擦完成判定错链**。理由：数据损坏类、修复点极小且静态可证；但验证需要错误路径（NAND 异常注入或 GPMI 状态注入），比 OP-001 门槛略高。
- **备选（零运行时风险、立即可做）**：OP-002（MTD 重试计数）与 OP-004（字符串字面量 `strcat`）——均为数行修改、可由代码审查闭环，适合并行小批。
- **暂不建议先做**：OP-034（临界区快路径化，已实现并合并，见 08 §46）与 OP-009（帧缓冲重构）收益最大但改动面/回归成本高，应在前述确定性修复与 EMU-01 就绪后再进入。

## 6. 编制者抽样复核记录与数据口径说明

### 6.1 抽样复核（10 条要求，实际复核 12 条关键行号，对照当前源码）
| # | 行号 | 报告来源 | 复核结果 |
| ---: | :--- | :--- | :--- |
| 1 | `OSLoader/LowLevelAPI/llapi.c:279` | 批1 §5-C2、批3 §2.2 | ✔ `LLAPI_Queue = xQueueCreate(8, sizeof(LLAPI_CallInfo_t))`，队列深 8 属实 |
| 2 | `OSLoader/vectors.c:207-209` | 批1 C2、批2 C41、批3 C1 | ✔ `xQueueSendFromISR(...)` 返回值未使用，随后 `default: vTaskSwitchContext()`，case 落穿属实 |
| 3 | `OSLoader/VmMgr/vmMgr.c:529-532` | 批1 C4 | ✔ `if (address < MEMORY_SIZE) return true;` 先于 mapList 权限检查 |
| 4 | `OSLoader/HAL/mtd_up.c:144-169` | 批2 C7 | ✔ `goto retry;` 先于 `retry_cnt--;`，递减不可达、`retry_cnt` 恒 5 |
| 5 | `OSLoader/drivers/stmp_gpmi.c:1286-1299` | 批2 C5 | ✔ WRITE/ERASE 分支均比较 `&chains_read[8]`（非写/擦链） |
| 6 | `OSLoader/msc_disk.c:176-182` | 批2 C1 | ✔ `"ExistOS USB"` 11 B 经 `memcpy` 写入 `vendor_id[8]`（+3 B 越界） |
| 7 | `System/graphics/UICore.h:426-427` | 批4 C2 | ✔ `pvPortMalloc(strlen(title))` 后 `strcpy`（恒定少 1 B） |
| 8 | `System/graphics/UICore.h:1041-1051` | 批4 C5 | ✔ `cx` 为 `uint32_t`，`cx--` 后 `if (cx<0)` 恒假，`lin[cy].col[cx]=0` 越界写 |
| 9 | `System/core/SysIRQ.c:53` | 批3 C4 | ✔ `LL_IRQ_KEYBOARD` 分支内 `printf("Key:%d, %d\n", ...)` |
| 10 | `System/drivers/SystemFs.c:104-140` | 批5 C1 | ✔ `f_mount`/`f_mkfs` 整段注释，`SystemFSInit` 仅 `pvPortMalloc(sizeof(FATFS))` |
| 11 | `System/utils/newlib_stub.c:43,62` | 批3 C5、批6 C5 | ✔ `_sbrk` 以 `RAM_BASE + OnChipMemorySize`（=0x02045000）为上界，越链接窗口 60 KiB |
| 12 | `Script/sys_ld.script:3` | 批3 §3.2、批6 §3.2 | ✔ `vmRAM (rwx) : ORIGIN = 0x02004000, LENGTH = 200K` |
> 复核方法：`read` 工具按行号直读当前源码（未构建、未改动）。12/12 与报告一致，无偏差需要修正；其余未逐条复核的行号沿用模块报告标记（`✔`/`○`/待验证）。

### 6.2 数据口径说明与仍存差异
1. **风险计数**：各模块严格取报告 §5 统计（批 2/3/4/5/6 有统计行）；批次 1 报告无统计行，按其 §5 逐项严重度标记计数得 C23/P13/W4/M12（高 11）。六批合计 **C140/P54/W23/M58=275，高 56**；与 `TASKS.md` 各批次快照的"高严重度"记录逐一吻合（批1 未记总数，由本文补算）。
2. **覆盖数**：T1 139 文件/35,045 行、T2 356/243,519，与 `coverage.md` §1/§5 一致；分批凑齐 41+30+23+12+10+23=139、9+158+24+0+140+25=356。
3. **仍存口径差异（不改动 TASKS/coverage，留待用户确认后回填）**：① `TASKS.md:73` 批次 6 的"26/8,475"为未回填旧值，`coverage.md`/批次 6 报告已修正为 **25/8,455**（`OSLoader/Component3rd/CMakeLists.txt` 20 行归批次 2）；② 批次 2 T2 由原 157/118,163 修正为 **158/118,183**（同源修正）；③ 批次 1 报告未给统计合计行，本文补算的高严重度 11 需在 TASKS 回填时同步。
4. **标注纪律**：`[实]` 仅用于基线实测字节或报告实测计数；`[估]` 为源码路径推算；`[待测]` 为需阶段 4 A/B 或真机；寄存器手册依赖项（AP=00+R=1、DFLPT、PLL LOCK、NAND 时序）一律继承模块报告"待验证"。
5. **自检**：本文件为阶段 2 唯一新增/修改文件（`audit/02-summary.md`）；未改模块报告/coverage/TASKS/源码；`git status --short` 预期仍仅未跟踪 `AGENTS.md`/`audit/`/`out/`；UTF-8 无 BOM；行数 ≤700。

---

## 7. 阶段 5 实施状态收口（2026-11-30，增量）

- 本文档为阶段 2 快照，**状态已推进**：§3 的 44 条 OP 中，OP-001/002/003/004/005a/006（含 006b）/007/008/009（含 009b/009c/009d）/010（经 010b 修复）/032/039 已实施并合并；EMU-01/02/03 验证链与 OP-009 C4-b/C5/C6 验证完成。
- 实施总表（commit、门禁、尺寸、实测、证据索引、遗留 V1–V5、44 条候选取舍）见 **`audit/05-stage5-wrapup.md`**；逐 OP 细节见各 `03-design-OP-*.md` 的「实施记录」章节。
- 基线保持：`upstream/build-125` 与 `tag build-125` 仍 `af62335` 零改动；阶段 5 全部工作在 `build-125-opt`（**55 commits ahead**，HEAD `b3031c8`），未推送 upstream。
