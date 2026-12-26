# OP-024：调试输出治理（ISR / 热路径 / PrintTask）

- 分支：`opt/op-024-debug-output`（base `3e197bc`）
- 固件 commit：`cef6e4e` "op024: defer ISR logging to lock-free ring, rate-limit status prints"（10 文件 **+254/−24**）
- 文档 commit：本文件（hash 见 `git log -1 -- audit/03-design-OP-024.md`）
- 风险级别：低（只改日志投放方式与频率；故障标记文本逐字保留；PANIC/异常处理路径不变；无 NAND/引导区/OTP 改动）
- 基线：`3e197bc`（与本分支同一 `build-125-opt` 线）
- 证据目录（仓外、不提交）：`D:/github/HP39GLL/out/op024/`（`isr_printf_count.py`/`.txt`、`serial_ab2.py`、`base/` 基线构建、构建日志）；EMU 产物见下文 §3
- 工具链/环境：arm-none-eabi-gcc 10.3.1、CMake 3.31.6 + Ninja、`SOURCE_DATE_EPOCH=1700000000`、EmuGII `c1d2400` / QEMU 10.1.5（`verification/emulator-lock.json`）

## 1. 问题定义

### 1.1 ISR 内阻塞式 printf（正确性 + 中断延迟）

基线固件在中断上下文里有 **18 处** `printf`/`INFO`（静态计数，见 `out/op024/isr_printf_count.txt`）：

| ISR 函数 | 基线位置 | 条数 |
| :--- | :--- | :---: |
| `up_isr`（未处理向量） | `OSLoader/HAL/interrupt_up.c:150` | 1 |
| `portDISP_ISR`（LCDIF 溢出/下溢） | `OSLoader/drivers/display/stmp_lcdif.c:338-341` | 1 |
| `portPowerIRQ`（USB5V/掉电/汇总） | `OSLoader/drivers/stmp_power.c:32,35,38,41,44,59` | 6 |
| `port_LRADC_IRQ` | `OSLoader/drivers/stmp_lradc.c:75` | 1 |
| `portMTD_ISR`（TIMEOUT/DEV） | `OSLoader/drivers/stmp_gpmi.c:1250-1253` | 2 |
| `portMTD_DMA_ISR`（DMA_ERR + 5 个 psense） | `OSLoader/drivers/stmp_gpmi.c:1267-1270,1278-1282,1287-1291,1295-1299,1304-1322` | 6 |
| `IRQ_ISR`（键盘，跨 SWI/VM） | `System/core/SysIRQ.c:53` | 1 |
| `portMTD_ECC_ISR` | （无 printf，本来就干净） | 0 |

机制链（全部为基线源码）：`OSLoader/debug.h:15` `#define INFO(...) do{printf(__VA_ARGS__);}while(0)` →
newlib stdio → `OSLoader/stub.c:175` `_write_r()`：先把字节写入共享 `log_buf`（`stub.c:171-187`），
再在 `stub.c:189-191` **逐字节** `uart_putc()`；`OSLoader/drivers/stmp_uartdbg.c:9-15`
的 `uartdbg_putc()` 用 `while(is_uartdbg_busy());` 忙等 UART FIFO 空。

后果：
1. 每个字节都在**关中断的 IRQ 上下文**里等 UART 发送，单条 20~60 B 的诊断行会让中断延迟膨胀到远超 ISR 预算，且耗时取决于调试串口状态；
2. newlib stdio 全局状态与 `stub.c:171-187` 的 `log_buf/log_i/log_j` 无原子保护，ISR 与任务（`TaskUSBLog`）并发时会撕裂/覆盖日志行（正确性/可观测性受损）；
3. 电源掉电、GPMI TIMEOUT 等错误若成串发生，会在 ISR 内形成日志风暴。

### 1.2 热路径/周期性打印

| 位置 | 基线行为 |
| :--- | :--- |
| `System/core/main.c:104-145`（PrintTask dump） | 全局 `char pcWriteBuffer[4096]`，每次 `vTaskList()` + `vTaskGetRunTimeStats()` + OP-039 栈高水位扫描（`main.c:52-87`，扫 4 KiB `.sys_stack` 区），全量打印任务/栈/内存统计 |
| `System/core/main.c:147-151,262` | `vTask1`（"PrintTask"）以 `configMAX_PRIORITIES-1` 最高优先级每 **10 s** 打印一次 |
| `OSLoader/start.c:208-221,1141` | loader "Status Print" 任务（最高优先级、**无任何延时**的忙循环）每 30 圈调用 `printTaskList()`，同时每圈 `check_frequency()` 读 HCLK |
| `OSLoader/start.c:955,987-1040` | `vBatteryMon` 1 Hz 采样 LRADC，但每 **3 s** 触发 10+ 行电池/温度/各类统计打印（`Batt. voltage`/`VDDIO`/`Core Temp`/PF/Queue/Disp/Key/Mem…） |
| `System/core/main.c:174-175` | `vApplicationIdleHook` → `ll_system_idle()`（空闲唤醒路径，本项未改，见 §4.4） |

### 1.3 目标

按 `audit/02-summary.md` 的 OP-024：消除 ISR 内阻塞式 printf；削减空闲/周期性打印量 [估]；
**不得破坏故障可观测性**——`System Panic` / `MTD Waiting Timeout` / `psense compare ERROR` /
电源掉电等关键标记必须仍能打印；`debug.h` 既有等级宏保持兼容。

## 2. 最小修改

### 2.1 新增 IRQ 延迟日志 API（`OSLoader/debug.h:23-57`、`OSLoader/debug.c:118-271`）

- 固定 32 槽事件环 `dbg_isr_evt_ring[32]`（每槽 16 B = 512 B .bss），**单生产者/单消费者**：
  ARM9 单核、IRQ handler 内关中断，生产者（ISR）写满事件后最后发布 `head`；
  消费者（`TaskUSBLog`）快照 `head` 后聚合。发布/消费处用编译器屏障 `__asm volatile("" ::: "memory")`，
  **无锁、ISR 内不阻塞、不调用 printf**。
- 环满时只 `dbg_isr_log_drop++`（不阻塞），下次 drain 打印
  `ISRLOG: N event(s) dropped (ring full)`，丢日志本身可观测。
- drain 对同一事件 id 聚合为 `原文标记 xN`（保留首次参数与次数），**原文标记串逐字保留**
  （如 `GPMI_OPA_READ psense compare ERROR`、`LCDIF ERR IRQ, Overflow:%lu, Underflow:%lu`、
  `USB 5V Connect\\Disconnect`、`portPowerIRQ`、`GPMI_TIMEOUT_IRQ`、`LRADC IRQ:%lu, val:%lu`）。
- 聚合表 `cnt/arg_a/arg_b` 为函数内 `static`（不占 260 词任务栈，见 §3.6）。
- 兼容性：`PANIC/INFO/MTD_*/FTL_*/VM_*/LLAPI_*` 全部原样保留，仅新增声明与 `<stdint.h>` include。

### 2.2 修改点（基线行号 → 现行为）

| 文件 | 基线 | 改为 |
| :--- | :--- | :--- |
| `OSLoader/HAL/interrupt_up.c` | `:150` `INFO("ERR IRQNum:%d\n", ...)` | `:151` `dbg_isr_log(DBG_EVT_IRQ_UNKNOWN, IRQNum, 0)` |
| `OSLoader/drivers/display/stmp_lcdif.c` | `:338-341` `INFO("LCDIF ERR IRQ, ...")` | `:340-344` `dbg_isr_log(DBG_EVT_LCDIF_ERR, overflow, underflow)`；`BF_CLR` 保持 |
| `OSLoader/drivers/stmp_power.c` | `:32,35,38,41,44,59` 6 处 `INFO` | `:33,36,39,42,45,60` 6 个 `dbg_isr_log`；寄存器清零/switch 幂等逻辑不变 |
| `OSLoader/drivers/stmp_lradc.c` | `:75` `INFO("\n\nLRADC IRQ:%ld, val:%d\n")` | `:76` `dbg_isr_log(DBG_EVT_LRADC_IRQ, ch, value)`；`HW_LRADC_CTRL1_CLR` 保持 |
| `OSLoader/drivers/stmp_gpmi.c` | `:1250-1253`（TIMEOUT/DEV）、`:1267-1270`（DMA_ERR）、`:1278-1322`（5 个 psense） | `:1252,1254,1270,1282,1291,1299,1310,1316` 共 9 个 `dbg_isr_log`；`MTD_upOpaFin()` 调用与顺序**逐一保留** |
| `System/core/SysIRQ.c` | `:53` `printf("Key:%d, %d\n", ...)`（跨 SWI/VM 打印） | `:20` 新增 `volatile uint32_t g_key_irq_cnt`，`:57` 改为计数；键值赋值不变 |
| `System/core/main.c` | `:150` `vTaskDelay(pdMS_TO_TICKS(10000))`；无 IRQ 计数输出 | `:157` 改为 30 s；`:122` 在 PrintTask dump 中打印 `Key IRQ:%lu`（保留首轮启动立即 dump，EMU-02 "SYSTEM STATUS" 依赖） |
| `OSLoader/start.c` | `:987` `if (t % 3 == 0)`；`TaskUSBLog` 无 drain | `:990` `t % 15`（1 Hz 采样与充电指示不变）；`:1079` `TaskUSBLog` 循环顶调用 `dbg_isr_log_drain()`（唯一消费者） |

### 2.3 明确保留、未改

- `OSLoader/debug.h:11` `PANIC(...)` 与 `OSLoader/vectors.c:251,253,255,294` 的异常处理 printf：
  终止性故障路径，必须同步打印（此时系统已不可恢复），保留。
- `stmp_gpmi.c` 中 `#ifdef PR_NAND_WR_TIMING_STATUS` 包裹的 `printf("prd=…")`/`printf("pwr=…")`：
  仅该调试宏开启时存在，release 构建不编入，未改（残余见 §4.5）。
- `portMTD_ECC_ISR` 无 printf，未改。
- 未改 tick/idle 策略、未改 PrintTask 优先级/4 KiB 缓冲、未删任何既有打印文本。

### 2.4 选择理由

- **不上 printk 自旋锁**：ISR 内不能阻塞、不能抢任务持有的锁（优先级反转/死锁风险）；
  单核 ARM9 上 SPSC 环形缓冲 + 编译器屏障已足够（无第二个观察者，程序序即内存序）。
- **聚合而非逐条**：电源/GPMI 错误常成串发生，聚合成一行 `xN` 既防日志风暴又保留次数与首参数。
- **PrintTask 降频而非删除**：首次 dump 是 EMU-02 的 `SYSTEM STATUS` 标记来源，保留启动立即打印；
  30 s 仍提供周期性现场快照。
- **电池报告 3 s→15 s**：1 Hz 采样（充电安全判断）不变，只降打印频率；现场诊断无需 3 s 粒度的 10+ 行统计。

## 3. 实测数据（A/B 同构建参数，证据在 `D:/github/HP39GLL/out/op024/`）

### 3.1 构建（本分支 HEAD `cef6e4e`，工作树干净）

- 配置/构建 `rc=0`，**0 error / 9 warning**；9 条全部是基线既有的
  `warning: ISO C++17 does not allow 'register' storage class specifier [-Wregister]`（与基线逐条一致，无新增）。
- `build/OSLoader/rom.elf`：text `95208 → 95952`（**+744 B**），data `2116 → 2116`（**0**），
  bss `386796 → 386052`（**−744 B**），text+data+bss 合计 `484120 → 484120`（**0**）。
  [估] loader 链接脚本把镜像与 bss 放在同一 SRAM 预算内，新增代码 744 B 由 bss 起点/大小调整吸收；
  新增 32×16 B 事件环 + 聚合表 ≈ 728 B 计入 bss（具体布局以 `size` 合计不变为准）。
- `build/OSLoader/rom.bin`：**97,324 → 98,068 B（+744 B，+0.76%）**
  sha256 `6367857d6ba0b0bc62e99336fd8d7fd95207b7605136bf5f88154f31fe7bbfff`
  （基线 `9ca4b4056d09fa44aa32e6854a5d460046f7362ab1f7e63f23f09ee3aecbb163`）。
- `build/System/ExistOS.sys`：**4,658,592 → 4,658,608 B（+16 B）**
  sha256 `fa3ca2c8c992d606fac9da923ca41154f957ee5c5b3aafe529855e4e8648e14b`
  （基线 `871c9130f9103ab56c8fcf37aeae77034795140b33d4d4dedcd5f9f316f2896c`）；
  `sys.elf` text `4,654,067` data `4,532` bss `28,896` dec `4,687,495`，`System Symbol Hash:10cc060f`。

### 3.2 ISR 内 printf 静态计数 A/B（脚本 `out/op024/isr_printf_count.py`）

| 指标 | BASE `3e197bc` | HEAD `cef6e4e` |
| :--- | ---: | ---: |
| ISR 函数体内活跃 `printf/INFO` | **18** | **0** |
| ISR 函数体内 `dbg_isr_log` | 0 | **17** |
| `#ifdef` 调试宏内保留（不计入上表） | 2 | 2 |

逐函数：`up_isr` 1→0、`portDISP_ISR` 1→0、`portPowerIRQ` 6→0、`port_LRADC_IRQ` 1→0、
`portMTD_ISR` 2→0、`portMTD_DMA_ISR` 6→0、`portMTD_ECC_ISR` 0→0、`IRQ_ISR`（键盘）1→0。

### 3.3 EMU-02（90 s，tag `op024-emu02`，同一次调用内 A/B，head=`cef6e4e` dirty=False）

命令：`"$PY" verification/emugii_gate.py --tag op024-emu02 --skip-build --seconds 90
--rom build/OSLoader/rom.bin --sys build/System/ExistOS.sys
--baseline-rom out/op024/base/build/OSLoader/rom.bin --baseline-sys out/op024/base/build/System/ExistOS.sys`

| 指标 | BASE | HEAD |
| :--- | ---: | ---: |
| 串口行数 `serial_lines` | 115 | **95（−20，−17.4%）** |
| 串口字节 | 3,376 | **2,445（−931 B，−27.5%）** |
| 电池/温度报告块（`Batt. voltage`） | 2 | **0**（90 s 窗口内未到 15 s 门限） |
| `VDDIO/VDD5V/Core Temp/Power Speed/PF/Queue/Disp/Key/Mem Stats` 各 | 3 | **1（−66.7%）** |
| PrintTask 新增 `Key IRQ:` 行 | 0 | **1** |
| `SYSTEM STATUS` / `Task Name` / `Status:` | 1 / 2 / 1 | **1 / 2 / 1（不变）** |
| `System Panic`/`MTD Waiting Timeout`/`psense compare ERROR`/`No System Installed`/`Boot Interrupted` | 0 | **0** |
| QEMU stderr 字节 | 40,210 | 41,808（+1,598，QEMU 侧噪声，非固件指标） |

- verdict **PASS**，`exit_code=0`，10 项 checks 全 true；markers 两侧完全一致：
  `Booting...=2, System Booting...=1, SYSTEM STATUS=1, Virtual Memory Enable.=1`，其余 5 项 0。
- 稳定性：同一构建重复运行 base 117/115 行、head 99/95 行（差异来 USB CDC 枚举时序），
  差值稳定在 **−15%~−18%**；本报告取 post-commit 那次数字。
- 产物：`D:/github/HP39GLL/wt/out/emu02/runs/op024-emu02/`（`result.json`、`serial.log`、`serial-baseline.log`、
  `serial.log.stderr.txt`、`flash-injected.bin`；注入 `sys_bytes=4658608` sha256 `fa3ca2c8…`，
  image sha256 `3f1aebd5d24531abbb0b440f8e190444201593da4964cc2afa51957e69c75fcb`，
  NAND page 1984 / offset 4,063,232 / magic `EF E0 5A EF DE AF CD FE` OK）。

### 3.4 EMU-03 视觉门禁（含 base A/B）

1. **任务给定命令**（`--tag op024-emu03 --seconds 250 --qmp-port 43462 --golden-set desktop2 --diff-crop 22,190,553,409`）：
   verdict **PASS**，`serial_lines=105`，4 shots、3 个不同帧，markers 全绿；但默认 schedule
   （`20,45,75,100`）与 desktop2 golden（`shot-200/230/260`）**不对齐**，golden 比对状态为 missing
   （像素门禁实际未生效）——如实记录，不把它当作视觉证据。
2. **golden 有效复跑**（README 口径，`schedule="f2@142,200,230,260"`、`--key-hold-ms 600`、`--seconds 285`，
   tag `op024-emu03-golden`）：verdict **PASS**，t=200/230/260 三帧
   **ratio 0.0000（changed 0 / 116,289 px）全部 match**，3 帧互不相同；动作注入 1 次（F2 格式化）；
   markers：`Booting...=2, System Booting...=1, SYSTEM STATUS=1, Virtual Memory Enable.=1`，5 项错误 0。
3. **base A/B**（同参数、注入基线 `rom/sys`，tag `op024-emu03-base`）：verdict **PASS**，
   三帧同样 **ratio 0.0000**；`serial_lines` base 173 vs head 116（**−57，−33%**），
   串口字节 base 5,524 vs head 3,060（**−45%**）；base 窗口内多出 1 次 PrintTask dump
   （`SYSTEM STATUS` base 2 次 vs head 1 次，均 ≥1，门禁要求 ≥1）。即：**像素输出与基线逐像素一致，
   日志量显著下降**。
- 产物：`D:/github/HP39GLL/wt/out/emu03/runs/op024-emu03{,-golden,-base}/`（`result.json`、`serial.log`、
  `shot-200/230/260.png`、`flash-injected.bin`）。

### 3.5 故障可观测性核对

- EMU gate 的 9 个关键标记两侧一致（§3.3）；电源/USB/psense/TIMEOUT 文本在 `debug.c:dbg_isr_print_evt()`
  中**逐字保留**，仅投放从 ISR 改为 `TaskUSBLog`（循环末 `vTaskDelay(pdMS_TO_TICKS(200))`，
  最坏延迟 ≈200 ms + UART 排空时间）。
- 环满丢日志可观测（`ISRLOG: N event(s) dropped (ring full)`）。
- `PANIC`/异常（`vectors.c`）仍同步打印，未降级。

### 3.6 栈安全

- 基线串口日志：`Stk Stats: Min:Battery Mon Free:151 Size:260`（全部任务中最小余量是 260 词栈的
  Battery Mon，它已在该栈上执行 10+ 行含浮点的 printf）；改后同区域该行仍出现（head 285 s 日志 1 次），
  即任务栈行为未变。
- drain 的聚合表为 `static`（`cnt/arg_a/arg_b` 共 204 B），不占 260 词任务栈；
  EMU-02 head 90 s 与 EMU-03 head 285 s 均无 panic/栈溢出迹象。

## 4. 风险与残余

1. **日志完整性**：环深 32；风暴下丢事件但可观测。EDB PING 路径会 `vTaskSuspend(pUSBLOGTask)`
   （`OSLoader/start.c`），挂起期间事件只能堆 32 条后丢弃，恢复后打印 drop 行——需真机验证。
2. **时序**：延迟投放使电源/psense 标记最多晚 ~200 ms（不含串口排空）；终止性故障不受影响。
3. **任务间 console 竞争（既有，非本项引入）**：`stub.c:171-187` 的 `log_buf/log_i/log_j` 无保护，
   guest 打印与 loader 打印本就会撕裂；head/base 日志同一区域都能看到既有撕裂行。本项 ISR 只写独立环
   （不再新增 ISR 写者），消费者唯一为 `TaskUSBLog`。
4. **未实现子项（边界）**：`audit/02-summary.md` OP-024 里的「削减空闲唤醒 [估]」**未做**——
   tick/tickless/降频/空闲策略不在本最小改动内；loader "Status Print" 最高优先级无延时忙循环
   （`start.c:208-221`）与 PrintTask 4 KiB 缓冲/优先级也保持原样（留给后续 OP）。
5. **`#ifdef PR_NAND_WR_TIMING_STATUS` 内 2 处 ISR printf** 未改（release 构建不编入；若用该调试宏
   抓时序，ISR 内仍有阻塞打印）。
6. **电池报告粒度** 3 s→15 s：现场诊断时间分辨率下降；如需更细可按运行期开关恢复（未实现）。
7. **`vectors.c:251/253/255/294` 异常处理 printf** 保留（终止性路径，同步输出是正确的）。
8. QEMU `stderr_bytes` 有 ±2 KB 抖动，不作为固件指标。

## 5. 回滚

```
git revert cef6e4e                 # 固件（也可 git reset --hard 3e197bc）
git revert <本文件 docs commit>    # 文档
```

回滚后按 §3.1 命令重建即可恢复基线 `rom.bin`（sha256 `9ca4b405…`）与 `ExistOS.sys`（sha256 `871c9130…`）。
本项无 NAND/OTP/引导区/模拟器改动。

## 6. 真机建议（供 Lead 统一编号进 `audit/09-device-pending.md`）

1. 按键时确认 PrintTask dump 的 `Key IRQ:n` 随按键递增，且串口不再出现每键一行 `Key:%d, %d`；
   若现场需要单键明细，需另加可开关的调试打印。
2. USB 插拔/掉电：确认 `USB 5V Connect\\Disconnect` 与各 brownout 行延迟 ≤ ~200 ms 出现且不丢。
3. EDB PING 挂起 `USB Log` 任务后制造电源/按键事件，恢复后核对 `ISRLOG: N event(s) dropped` 与实际事件数
   （验证 32 深环是否够用）。
4. 格式化/大批 MTD 操作下确认 psense/TIMEOUT 标记仍可见（延迟投放）。
5. 长跑观察串口日志总量下降与电池报告 15 s 粒度是否满足现场诊断。
