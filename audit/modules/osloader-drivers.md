# OSLoader 外设驱动与 HAL：显示/输入/时基/电源/NAND-FTL/USB（批次 2 审计报告）

- **仓库 / 基线**：`D:\github\HP39GLL\ExistOS-For-HP39GII`，分支 `upstream/build-125`，HEAD=`af6233575451e3a6420320223734e35674069d54`（纯净上游；抽检时 `git status --short` 仅有未跟踪 `AGENTS.md`/`audit/`/`out/`）。
- **批次范围**：`audit/coverage.md` 批次 2 —— **T1 30 文件 / 6,925 行（100% 逐行）** + **T2 158 文件 / 118,183 行（100% 结构化）**。T2 权威口径为机器清单 `out/phase0/batch2-files.csv`（158/118,183）；`coverage.md` 的 157/118,163 少计 `OSLoader/Component3rd/CMakeLists.txt` 20 行，差异见 §8.2。
- **审计性质**：**只读静态审计**。未构建、未运行模拟器、未反汇编；未引用 git 历史 / 其它分支 / 其它会话结论 / 既有报告结论。批次 1 `osloader-core.md` 仅用于格式与衔接线索，结论不复用。
- **数据来源分工**：5 份只读子审计草稿（T1「显示/输入/时基/电源/板级」、T1「GPMI/NAND/MTD/FTL/USB DCD」、T2「tinyusb 0.7.0 + dhara」、T2「OSLoader FreeRTOS 10.4.3 + 移植层」、T2「STMP3770 寄存器头」）+ 合并者按域重组、去重、统一编号与直接源码抽检。
- **标记**：`✔` = 合并者本次已直接核对到该源码行；`○` = 来自子审计草稿、合并者未逐行重读（可复核）；**待验证** = 需实测 / 数据手册 / 跨模块源码才能定性。
- **路径约定**：除特别注明外，路径相对 `OSLoader/`；寄存器头相对 `OSLoader/HAL/Hardware/registers/`。为节省篇幅，§5/§6 证据列对已在 §1 表出现的文件用短名：`stmp_lcdif.c`=`drivers/display/stmp_lcdif.c`、`display_up.c`=`drivers/display/display_up.c`、`keyboard_up.c`=`drivers/input/keyboard_up.c`、`stmp_gpio.c`=`drivers/input/stmp_gpio.c`、`stmp_timer.c`=`drivers/timer/stmp_timer.c`、`timer_up.c`=`drivers/timer/timer_up.c`、`FTL_up.c`=`HAL/FTL_up.c`、`mtd_up.c`=`HAL/mtd_up.c`、`usb_service.c`=`boot/services/usb_service.c`；根目录文件（`start.c`/`msc_disk.c`/`vectors.c`/`stub.c`）与 `Component3rd/tinyusb/**`、`Scheduler/**` 保持完整相对路径。
- **基线引用**：`audit/00-baseline.md` —— `rom.elf text 90,873 / data 2,104 / bss 391,212 / dec 484,189`，相对 512 KiB SRAM 占 **92.3%**（余 40,099 B）。本报告由基线推导的数值标「推算」。

---

## 0. 结论摘要（先读这里）

1. **驱动面架构闭合**：全部外设驱动在 OSLoader 侧；System 经 LL_SWI 契约访问显示/键盘/时钟/存储/USB/电源（`LowLevelAPI/llapi.c:447-599`）。中断分发无注册表：`up_isr` 直接用 `ICOLL_VECTOR.IRQVECTOR` 的值比较 `HW_IRQ_*`（`HAL/interrupt_up.c:78-153`）——**仅当 VBASE.TABLE_ADDRESS=0 且 VECTOR_PITCH=DEFAULT_BY4 时成立**（`HAL/Hardware/stmp_irqController.c:28-29`；IRQVECTOR 位域从 bit2 起，`regsicoll.h:93-94`）。✔ 该隐式前提必须写入维护约束。
2. **NAND/FTL 栈闭合但失败路径不可信**：写/擦完成判定拿 `chains_read[8]` 与写/擦链比较（`drivers/stmp_gpmi.c:1286-1299`），错误分支实际是 `chains_write[10]`/`chains_erase[8]`（`:602,665,682,855`）→ 写/擦失败一律按成功上报；叠加 MTD 重试死循环（`HAL/mtd_up.c:154-157`），NAND 异常时任务永久挂起。✔
3. **USB MSC 应用层是本批最集中的内存安全面**：INQUIRY 11 B 拷入 8 B `vendor_id`（`msc_disk.c:176-182`）、`MscSetCmd` 32 B 定长拷贝（`:367-370`）、WRITE10 空首字节触发 `buffer[0xFFFFFFFF]=0` 任意写（`:384-388`）、`binBuf` 是 **VM 页缓存池基址**且 LBA104-167 无界（`start.c:386-388,412-425`；`msc_disk.c:312-317,392-397`）。✔
4. **显示层无帧缓冲**：逐图元入队、逐行开窗、逐字节 DMA；存在异步刷新 TOCTOU、阻塞式自旋、右缘漏刷、DMA 超时被吞、初始化约 820 ms 忙等（§5 C22-C29、P1-P5）。✔
5. **时基 1000 Hz 由 32.768 kHz TIMROT 分频**：`reload=us/32=31`（`drivers/timer/stmp_timer.c:69`）→ tick 偏快 **2.4%–5.7%**（精确值待实测）；PLL/分频切换无 LOCK/BUSY 保护，VM 可直接改 CPU/HCLK 分频（`drivers/stmp_clkctrl.c:17-20,79-106`；`llapi.c:496-513`）。✔
6. **键盘**：ON 键单独直读 GPIO 且未取反（`drivers/input/stmp_gpio.c:221 vs :230`）→ ON 组合键可能整体失效（待验证）；`LL_SWI_SET_KEY_REPORT` 唯一消费者已被注释（`llapi.c:433-435,151-171`），VM 只能轮询。✔
7. **第三方库 / 寄存器面（两轮复核）**：tinyusb 0.7.0 与工作树内归档一致、dhara 有少量本地改动；FreeRTOS 实际混用 10.3.1/10.4.0/10.4.3 三段文件。寄存器头**宏路径 122/122 自洽、0 错**，`DACVOLUME` 整寄存器写保留位为 0；问题集中在休眠/生成面：**APBX_CHn 地址公式整体偏移 0xC0（高置信：`+0x40` 与 `APBX_DEVSEL` 冲突，注释 `+0x100` 与 `VERSION@0x800` 精确衔接）**、APBX_CTRL1 union 仅 8 通道（APBH 模板复制）与 16 通道宏冲突、ICOLL 注释/count 为 128 向量变体残留（运行路径已论证正确）、7 处生成宏错配 0 引用（§5 C43–C46）。
8. **最高优先级修复**（阶段 3 候选，均无需硬件即可做）：C1/C2/C3/C4/C5/C7/C8/C24/C25/C35/C38/C40，以及 APBX 地址/union 与寄存器宏自检（OP-LIB-01/02/04）。✔
9. **覆盖与自检**：T1 30/30、T2 158/158；合并者直接核对 52 处行段/符号（§8.3），并修正草稿 13 处表述（A–M）；报告行号已随机复核 5 处仍准确。

---

## 1. 模块职责与关键文件 / 核心函数

### 1.1 显示 / 输入 / 时基 / 电源 / 板级（T1，21 文件 3,136 行）

| 文件 | 职责 | 核心函数（行号） |
|---|---|---|
| `drivers/display/display_up.c` | 显示服务层：操作队列、绘图原语、ASCII 字模、任务循环 | `DisplayTask` :325-555；`DisplayFlushArea` :69-93；`DisplayPutStr` :112-133；`DisplayPutChar` :95-110；`DisplayBoxBlock/FillBoxBlock` :165-183/:202-220；`DisplayReadArea` :47-67；`DisplayInit` :557-560 |
| `drivers/display/stmp_lcdif.c` | LCDIF/APBH-DMA 位级驱动、面板初始化、状态栏、读回 | `portDispDeviceInit` :534-643；`portDispFlushAreaBuf` :469-515；`portDispReadBackVRAM` :445-467；`portDispSetIndicate` :367-443；`portDISP_ISR` :328-340；`LCDIF_WriteCMD/DAT/ReadDAT` :187-308 |
| `drivers/input/keyboard_up.c` | 键队列任务、ON 组合键状态机、`g_latest_key_status` | `key_task` :98-171；`key_task_capt` :32-91；`key_svcInit` :13-15 |
| `drivers/input/stmp_gpio.c` | 5×11 键盘矩阵扫描与键值编码 | `portKeyScan` :215-238；`portGetChangedKey` :196-208；`set_row_line` :94-175 |
| `HAL/display_up.h` / `keyboard_up.h` / `timer_up.h` | HAL 接口与键值编码表 | `keyboard_up.h:42-94`；`display_up.h:15-21` |
| `drivers/timer/stmp_timer.c` / `timer/timer_up.c` | TIMROT 32.768 kHz 时基与 FreeRTOS tick | `portTimerInit` :16-34；`portSetTimerPeriod` :65-73；`up_TimerSetup` :14-27；`up_TimerTick` :31-38（死代码） |
| `drivers/stmp_power.c` | PMU：LDO/DCDC、充电、欠压中断、关机 | `portPowerInit` :80-260；`portChargeEnable` :12-25；`portPowerIRQ` :27-63；`portBoardPowerOff` :66-77 |
| `drivers/stmp_board.c` | 板级时基/忙等延时/外设复位/电池电压/板级初始化 | `portBoardInit` :293-312；`portDelayus/ms` :51-67；`portGetBatterVoltage_mv` :264-269；`portGetPWRSpeed` :276-291 |
| `drivers/stmp_clkctrl.c` | PLL、CPU/HCLK/FRAC 分频、slow-down | `portCLKCtrlInit` :125-144；`setCPUDivider` :79-92；`setHCLKDivider` :22-32；`setCPUFracDivider` :94-106 |
| `drivers/stmp_lradc.c` / `drivers/stmp_rtc.c` | LRADC 采样；RTC 时钟源与秒计数 | `portLRADCConvCh` :48-70；`port_LRADC_IRQ` :72-82；`portRTC_init` :9-31 |
| `drivers/stmp_audioout.c` | DAC 音频（`ENABLE_AUIDIOOUT` 未定义，整文件条件排除） | `stmp_audio_init` :113-224；`portDAC_IRQ` :56-84 |
| `drivers/stmp_uartdbg.c/.h`、`HAL/uart_up.c/.h`、`HAL/rtc_up.c/.h` | 调试串口单字节输出（`uartInit` 空实现） | `uartdbg_putc` :13-17 |

### 1.2 存储 / USB DCD（T1，8 文件 3,655 行）

| 层 | 文件 | 核心函数（行号） | 职责 |
|---|---|---|---|
| 硬件驱动 | `drivers/stmp_gpmi.c` | `GPMI_ReadPage` :974、`GPMI_WritePage` :1079、`GPMI_EraseBlock` :1038、`portMTD_ISR` :1244、`portMTD_DMA_ISR` :1256、`portMTD_ECC_ISR` :1329 | STMP3770 GPMI + APBH CH4 + ECC8 驱动 NAND；ND 命令由 4 组硬编码描述符链完成 |
| MTD 抽象 | `HAL/mtd_up.c` | `MTD_Task` :65、`MTD_ReadPhyPage` :325、`MTD_WritePhyPage` :364、`MTD_ErasePhyBlock` :416、`MTD_ReadPhyPageMeta` :461 | 单线程队列化物理页操作，ECC 状态经任务通知返回 |
| FTL | `HAL/FTL_up.c` | `FTL_init` :205、`FTL_task` :244、`FTL_ReadSector` :321、`FTL_WriteSector` :348、`FTL_Sync` :405、`dhara_nand_*` :42-163 | dhara 日志映射层适配（GC/掉电恢复/坏块），对上提供 2 KB 逻辑扇区 |
| USB Device | `drivers/stmp_usbdcd.c` | `dcd_init` :468、`dcd_int_handler` :384、`bus_reset` :291、`dcd_edpt_xfer` :588、`dcd_set_address` :511 | TinyUSB DCD 移植（DWC-OTG 风格寄存器 + QHD/QTD） |
| 描述符/配置 | `HAL/usb_descriptors.c`、`Config/tusb_config.h` | `desc_device` :41、`desc_fs/hs_configuration` :122/:140；`CFG_TUD_*` :36-113 | CDC+MSC 复合设备，HS 优先 |

### 1.3 第三方库 / 寄存器头（T2，158 文件 118,183 行，结构化）

| 组 | 文件数/行数 | 职责与落点 |
|---|---|---|
| FreeRTOS 10.4.3 + ARM926 移植 | 28 / 25,318 | `Scheduler/{tasks,queue,timers,list,event_groups,memMang}.c`、`Scheduler/porting/{port,portISR}.c`、`Scheduler/include/*`；OSLoader 私有改动集中在 TCB 帧（§2.3、C42/C50） |
| tinyusb 0.7.0 设备子集 | 69 / 22,906 | 实际编译 12 个 TU（其中 3 个 host TU 为空对象），有效代码 9 个；`host/` 与 8 个未用 class 目录不参与构建（`Component3rd/CMakeLists.txt:1-20`）✔ |
| dhara | 12 / 2,200 | `map.c/journal.c/error.c/*.h`；journaling FTL，`map.c` 有本地 `#include <stdio.h>` 与注释掉的 GC 打印（本地改动，`○`） |
| STMP3770 寄存器头 | 48 / 67,739 | `regs.h/regs_i.h`（BF/BM/BP 宏）、`hw_irq.h/hw_dma.h`（编号）、43 个 `regs*.h`（union + 地址 + 位域同文件）。第二轮：宏路径 122 个被引用字段 **122/122 自洽**；ICOLL `PRIORITYn` 0x60+16×0x10=0x160 与 VBASE 精确衔接；APBX `CHn` 公式 +0x40 与 `DEVSEL@0x40` 冲突（注释 +0x100 与 `VERSION@0x800` 衔接，见 §5 C43） |
| 构建清单 | 1 / 20 | `Component3rd/CMakeLists.txt`（`coverage.md` 遗漏项，见 §8.2） |

---

## 2. 数据流与控制流

### 2.1 显示链路（✔）
`LL_SWI_DISPLAY_FLUSH`（`llapi.c:447-481`）校验像素缓冲/SP 地址、`bufSize=(y1-y0+1)*(x1-x0+1)` 限 ≤33×1024，随后 **`DisplayFlushArea(...,false)` 异步入队**（`:479`）→ `DisplayOpaQueue`（深度 4，`display_up.c:558`）→ `DisplayTask`（50 ms 轮询，`:337`）→ `portDispFlushAreaBuf`（`stmp_lcdif.c:469-515`，逐行 `0x2A/0x2B/0x2C` 开窗 + 写 `x_end-x_start+1` 字节）→ APBH CH0 描述符 + 信号量（`LCDIF_WriteCMD/DAT`，`:187-259`）。**无帧缓冲**：仅 260 B 行缓冲 `lineBuffer`（`:81`）；列地址以 3 像素为单位（`:491`、`:509`），每像素 1 字节 8 bit 灰度。状态栏：全局静态位变量（`display_up.c:264-278`）→ DisplayTask 比较后 `portDispSetIndicate`（`:331-335`）→ 逐像素单字节刷 24×86 像素（`stmp_lcdif.c:397-442`，草稿 25×86 为误，见 §8.3-K）。读回/截图：`DisplayReadArea` → `portDispReadBackVRAM`（`:445-467`）逐行 `0x2E` 读 `units*3` 字节 → `start.c:760-770` 经 CDC 传 256×3 B。中断：`up_isr` 分发 `HW_IRQ_LCDIF_DMA/ERROR` → `portDISP_ISR`（`:328-340`，仅置 `opaFinish`，无消费者）。✔

### 2.2 键盘链路（✔）
`Keys Svc` 任务（优先级 9，`start.c:1019`）→ `key_task`（`keyboard_up.c:98-171`）**每 20 ms** 轮询 `portKeyScan`（`:150-151`）→ 10 行逐行拉低、5 列读 DIN 取反（`stmp_gpio.c:215-238`），编码 `key=(y<<3)+x`；ON 键单独读 `PINCTRL_DIN0[14]`（`:230`）→ 单槽 `ChangedKey` → `(press<<16)|key` 入 `keyQueue`（深度 32，`keyboard_up.c:108,156-162`）→ `key_task_capt`（优先级 8，`:110`）状态机写 `g_latest_key_status`；ON 按住期间其它键走 `capt_ON_Key`（`start.c:785-835`：ON+F3 关机、ON+F6 复位、ON+F5 维护菜单、ON+F2 截图、ON± 调对比度）。VM 侧 `LL_FAST_SWI_CHECK_KEY` 直接返回该全局变量（`vectors.c:113-115`）；`LL_SWI_SET_KEY_REPORT` 只写 `vm_key_input_enable`（`llapi.c:433-435`），消费者 `LLIO_ScanTask` 已整体注释（`:151-171`）→ **当前无键盘 IRQ 事件，VM 只能轮询**。✔

### 2.3 时基与调频（✔/○）
ROM 启动链（批次 1）→ `xPortStartScheduler`（`Scheduler/porting/port.c:193-236`）→ `up_TimerSetup`（`timer/timer_up.c:14-27`）→ `portTimerInit` 复位 TIMROT 并选 `32KHZ_XTAL`（`drivers/timer/stmp_timer.c:16-34`），`portSetTimerPeriod(1000 µs)` 得 `timer0ReloadVal=1000/32=31`（`:65-73`）；`up_isr` 清 TIM0 IRQ 后直接 `xTaskIncrementTick()` + 必要时 `vTaskSwitchContext()`（`interrupt_up.c:81-89`），最后 `portAckIRQ`（`:153`）。调频只有分频器：`portCLKCtrlInit` 依次 `PLLEnable(true)`（仅 20 µs 延时、无 LOCK）→ `setCPUDivider(5)` → `setHCLKDivider(4)` → 清 BYPASS_CPU → `setHCLKDivider(2)` → `setCPUFracDivider(22)` → `enableUSBClock(true)`（`stmp_clkctrl.c:125-144`）；实际 CPU/HCLK 频率需实测（`start.c:124-126` 有自测路径，`○`）。slow-down：模式 0/1/2（`:43-75`），`waitIRQ` 在 WFI 前后进入/退出（`start.c:981-993`），MTD 读写路径亦包围（`mtd_up.c:72,255`），VM 可经 `LL_SWI_SLOW_DOWN_ENABLE` 设置（`llapi.c:586-589`）。✔

### 2.4 存储 MTD/FTL 链路（✔）
读：`FTL_ReadSector`（`FTL_up.c:321-346`，含 `sector+num>max_ftl_pages` 检查）→ `FTL_Operates_Queue`（深度 32，`:208`）→ `FTL_task`（`:244-311`）→ `dhara_map_read` → `dhara_nand_read`（`:111-132`）→ `MTD_ReadPhyPage`（`mtd_up.c:325-362`，偏移/非对齐走 `MTD_PageBuffer` bounce）→ `MTD_Operates_Queue`（深度 4，`:599`）→ `MTD_Task`（`:65-260`，进入即 `enterSlowDown`，2 s 轮询 + 重试）→ `portMTDReadPage` → `GPMI_ReadPage`（`stmp_gpmi.c:974-1036`）→ `chains_read[0..8]`；ECC8 完成走 `portMTD_ECC_ISR`（`:1329-1352`）写 `ECCResult` 并 `MTD_upOpaFin`（`mtd_up.c:54-62`）。写：`dhara_nand_prog`（`FTL_up.c:81-102`，OOB 首 4 B `DATA_BLOCK=0xDADADADA`）→ `MTD_WritePhyPageWithMeta` → `GPMI_WritePage` → `chains_write[0..10]`。擦：`dhara_nand_erase`（`:68-79`）→ `MTD_ErasePhyBlock` → `GPMI_EraseBlock` → `chains_erase[0..8]`。同步：`FTL_Sync` **绕过队列直接 `dhara_map_sync`**（`:405-420`）。分区：FTL 物理偏移由适配层加 `DATA_START_BLOCK=160`（`:44,59,62,71,89,106,117,147,153`）；swap 与数据区靠调用层 `FLASH_FTL_DATA_SECTOR=4096` 分开（`Config/SystemConfig.h:140`；`msc_disk.c:219,336,417`；`llapi.c:552,566,570`），FTL 层不知道数据区起点。✔

### 2.5 USB 链路（✔）
`vTaskTinyUSB`（优先级 6，`start.c:1015`）→ `usb_service.c:5-9`：`tusb_init()`（返回值被忽略）→ `dcd_init`（`stmp_usbdcd.c:468-496`：开 IRQ、`usb_phy_enable(true)`、控制器软复位、USBMODE=DEVICE、OTGSC、ENDPTLISTADDR、开 6 类中断、RUN_STOP）；主循环 `tud_task()`。DCD ISR：`usb_dcd_isr`→`dcd_int_handler`（`:384-459`）→ `dcd_event_*` → TinyUSB OSAL 队列；拔出分支被注释（`:412-420`，代码内 TODO）。MSC：主机 READ10/WRITE10 → `tud_msc_read10_cb`/`write10_cb`（`msc_disk.c:281-364/376-442`）→ `FTL_Read/WriteSector(FLASH_FTL_DATA_SECTOR+lba,1,…)`；EDB 模式为 FAT12 虚拟盘（LBA0/4/6/8）+ **LBA40 命令通道 + LBA104-167 二进制下载缓冲**（`binBuf`）。CDC：loader 命令（`start.c:565-603`）、日志转发 `TaskUSBLog`（`:938-978`）、截屏（`:751-772`）、`line_state` 切路径（`:516`）。✔

### 2.6 电源与电池（✔）
`portPowerInit`（`stmp_power.c:80-260`）：开 PMU 时钟、使能 VDD5V/四类欠压/63 号 IRQ（`:97-102`）、DCDC 目标 1.5/1.8/3.3 V（`:107-109`，仅用于 `DCFUNCV` :185-186）、LDO `TRG` 1.44/1.8/3.3 V（`:250-254`）、`DISABLE_FET=1` 使 VDDD 走 LDO（`:238`）、`PWDN_BATTBRNOUT=1`（`:210`）。充电：`portChargeEnable` 控制 `PWD_BATTCHRG`/`DISABLE_FET`/`ENABLE_DCDC`（`:12-25`），VM 经 `LL_SWI_CHARGE_ENABLE`（`llapi.c:581-584`）。电池：`vBatteryMon`（优先级 9，`start.c:1027`）每 1 s 用 LRADC 通道 7/5/4/3/6 采样（`stmp_lradc.c:48-70`；`start.c:872-875`），充电阈值 1420/1500 mV（`:877-889`），电量条按 800–1500 mV 分 4 档写状态栏（`:913-930`）。关机 `POWER_RESET` 解锁 0x3E77 + `PWD_OFF/PWD`（`stmp_power.c:66-77`）；复位 `CLKCTRL_RESET.CHIP=1`（`drivers/stmp_board.c:259-262`）。电源 IRQ 仅 printf + 清标志（`stmp_power.c:27-63`）。✔

---

## 3. 资源占用（静态可判部分；未实测字节数均标「推算」）

| 项 | 事实/推算 | 证据 |
|---|---|---|
| GPMI 静态 RAM | 描述符 `chains_cmd[4]+chains_read[9]+chains_write[11]+chains_erase[9]=33` 个 ≈792 B（按 24 B/个推算）+ 数据/辅助缓冲 2048+512+128 B + 命令/ID 缓冲 64 B ≈ **3.5 KB** | `stmp_gpmi.c:81-95` ✔ / sizeof 待实测 |
| MTD 静态 RAM | `MTD_PageBuffer[2048]` + 队列 4 项 + `mtdinfo`/`curOpa` ≈ **2.2 KB（推算）** | `mtd_up.c:14-42,599` ✔ |
| FTL 静态 RAM | `PageBuffer[2048]` + 队列 32 项 + `dhara_map`/`dhara_nand` 结构 ≈ **2.5–3 KB（推算）** | `FTL_up.c:5-11,167,179,208` ✔ |
| USB DCD 静态 RAM | `_dcd_data` = QHD 8×64 + QTD 8×32 = 768 B，强制 2 KB 对齐（对齐浪费 ≤1.3 KB） | `stmp_usbdcd.c:246-261` ✔ |
| USB 类缓冲 | `_mscd_buf[2048]`（=FTL 页大小）、CDC RX/TX FIFO 各 512 B（HS）或 64 B（FS）、EP 缓冲 | `msc_device.c:69`；`Config/tusb_config.h:109-113` ✔ |
| 显示静态 RAM | `lineBuffer[260]` + 2 个 16 B DMA 描述符 + `LCDIFFreq` | `stmp_lcdif.c:74-81` ✔ |
| 键盘/队列 | `key_matrix[5][11]`×2 ≈110 B、`g_latest_key_status` 4 B、keyQueue 32×4 B | `stmp_gpio.c`；`keyboard_up.c:10,27,108` ✔ |
| 任务栈 | `configMINIMAL_STACK_SIZE=260` words=1040 B；14 个动态任务 + idle + timer = 16 栈 ≈ **16.3 KB（推算）** | `Config/FreeRTOSConfig.h:53`；`start.c:1009-1035`；`keyboard_up.c:110` ✔ |
| TCB 扩展 | TCB 增加 `REGFrame[68]` + 指针 = 276 B/任务，其中实际只用 72 B 帧 → **200 B/任务闲置 ≈3.2 KB（推算）** | `FreeRTOSConfig.h:74-75`；`vectors.c:33-46` ✔ |
| 堆 | newlib `_sbrk` 单一增长指针，上界 `HEAP_END=SYS_STACK_ADDR-0x200`；OOM 直接 `portBoardReset()` | `stub.c:59-75`；`SystemConfig.h:24` ✔ |
| 模式栈 | ABT/UND/FIQ/IRQ/SVC/SYS 各段 0x200–0x400，位于 SRAM 顶端 | `SystemConfig.h:16-21` ✔ |
| 中断/DMA | TIM0 1000 Hz；USB_CTRL；GPMI/GPMI_DMA/ECC8；LCDIF_DMA/ERROR；电源欠压；LRADC IRQ 未使能；APBH CH0=LCDIF、CH4=GPMI；APBX CH1=音频（未编译） | `interrupt_up.c:78-153`；`stmp_gpmi.c`；`stmp_lcdif.c:540-542` ✔ |
| ROM/RAM 总量 | `rom.elf` text+data≈92,977 B（rom.bin 93,012 B）、`.bss` 391,212 B、dec 484,189 B；SRAM 512 KiB 已用 92.3%（基线引用） | `audit/00-baseline.md` §4/§5.2 |

---

## 4. 优点（带证据）

1. **分层清晰**：`LL_SWI`→显示服务队列→`portDisp*`→LCDIF 位级驱动→面板命令，逐层只依赖下一层；HAL 头集中接口（`display_up.h:24-50`）。✔
2. **APBH DMA + 信号量驱动 8080 总线**，描述符为静态对象（无 DMA 描述符 malloc），CPU 不逐字节 PIO（`stmp_lcdif.c:152-185,187-259`）。✔
3. **读改写处理 3 像素列对齐**，非 3 对齐矩形不破坏相邻像素，并有 `lineBuffer` 哨兵自检（`stmp_lcdif.c:494,500-513`）。✔
4. **显示队列解耦绘制与慢速面板传输**，支持异步/阻塞两种语义（`display_up.c:69-93`）。✔
5. **ON 组合键放在独立捕获任务**，VM 挂起/卡死时仍可关机、复位、调对比度（`keyboard_up.c:32-91,110`；`start.c:785-835`）。✔
6. **tick 直接由 32.768 kHz 晶振 TIMROT 计数**，不受 CPU 分频/PLL 影响，适合作为 RTOS 时基（`stmp_timer.c:30-31`）。✔
7. **板级外设复位模板统一**：「清 SFTRST/CLKGATE→置 SFTRST→等 CLKGATE→释放」，10 个外设一致、易审查（`stmp_board.c:192-256,293-312`）。✔
8. **GPMI 三段流水 + 硬件 ECC8**：命令/数据/状态链式，主核只做短配置；ECC 状态按 512 B 子块汇总为 32 位 `ECCResult`，可区分坏块/空页/正常（`stmp_gpmi.c:81-95,1329-1352`；`mtd_up.c:188-204`）。✔
9. **MTD/FTL 双层队列 + 任务通知**把慢速 flash 操作与调用者解耦，接口简单（`mtd_up.c:354-358,406`；`FTL_up.c:341-343,373`）。✔
10. **dhara 日志式写/checkpoint/掉电恢复/GC** 天然磨损均衡，坏块按 OOB 首 4 B 识别（`FTL_up.c:42-50,191-203`；dhara API `○`）。
11. **USB 静态分配 + 描述符齐全**：FS/HS 双配置按 `tud_speed_get()` 选择、IAD、MSC 缓冲 2048 B 恰为 FTL 页大小、端点未超 DCD 上限（`usb_descriptors.c:122-173`；`stmp_usbdcd.c:246-250`；`tusb_config.h:113`）。✔
12. **电源/电池/温度真实采样**并集中阈值逻辑；音频代码宏隔离，未启用不占体积（`start.c:859-932`；`stmp_audioout.c:16,226`）。✔
13. **寄存器访问层宏路径干净（第二轮）**：122 个被引用字段的 `HW_/BM_/BF_/BW_/BV_` 生成名 0 缺失，`BF` 位移==`BP`、单 bit `BM` 位号==`BP`，122/122 自洽；`DACVOLUME.U=0x00ff00ff` 只置 VOLUME_LEFT(bit16-23)/VOLUME_RIGHT(bit0-7)、保留位为 0（`stmp_audioout.c:219`；`regsaudioout.h:483-536`）。✔/○（第二轮脚本结论）

---

## 5. 缺点与风险（统一编号：C 正确性 / P 性能 / W 功耗 / M 可维护性）

### 5.1 正确性（C）

| 编号 | 严重度 | 风险 | 证据 | 标记 |
|---|---|---|---|---|
| C1 | 高 | **INQUIRY 溢出**：`"ExistOS USB"` 11 B 经 `strlen` 拷入 8 B `vendor_id` → 3 B 越界（UB；当前被后续 product_id 拷贝覆盖而无独立崩溃） | `msc_disk.c:176-182`；`Component3rd/tinyusb/class/msc/msc.h:218-220` | ✔ |
| C2 | 高 | **`MscSetCmd` 定长越界读**：`memcpy(MscCmdBuf,cmd,32)`，调用点常传 `char res[16]` 或短字面量 → 16 B+ 栈/rodata 越界读，内容随后经 LBA40 READ 回传主机 | `msc_disk.c:367-370,305-306`；`start.c:404,427-432,444` | ✔ |
| C3 | 高 | **WRITE10 LBA40 任意地址写**：`strlen(buffer)==0` 时 `strlen-1=SIZE_MAX`，`(uint32_t)SIZE_MAX=0xFFFFFFFF` → `buffer[0xFFFFFFFF]=0`；`bufsize==0` 时 `buffer[bufsize-1]` 同类下溢 | `msc_disk.c:384-388` | ✔ |
| C4 | 高 | **`binBuf` 与 VM 页缓存同内存**：`binBuf=VMMGR_GetCacheAddress()` 返回 `CachePageTotal`（1024×(160+40)=200 KB VM 缓存池）；LBA104-167 写 `&binBuf[512*(lba-104)]` 无长度校验（lba=167 可写至 34,304 B，越 32 KB 区），读路径未判空；CDC BIN 模式与 VM 换页可互相踩踏 | `start.c:386-388,412-425`；`msc_disk.c:312-317,392-397`；`VmMgr/vmMgr.c:92,139-145` | ✔ |
| C5 | 高 | **写/擦完成判定比较错链**：`portMTD_DMA_ISR` 对 WRITE/ERASE/COPY 都以 `CURCMDAR==&chains_read[8]` 判错，而各链错误/完成描述符为 `chains_write[10]`/`chains_erase[8]` → 错误分支永不命中，写/擦一律报成功 | `stmp_gpmi.c:1286-1299` vs `:602,665,682,778,840,855` | ✔ |
| C6 | 高 | **写完成两次通知 + `ECCResult` 跨操作污染**：ECC 编码完成即 `MTD_upOpaFin(ECCResult)`，PAGEPROG 状态阶段又 `MTD_upOpaFin(0/1)`；上层第一次通知即返回（程序完成状态无人等）；第二次通知改写全局 `ECCResult` | `stmp_gpmi.c:1286-1291,1329-1352`；`mtd_up.c:19,54-58,406` | ✔ |
| C7 | 高 | **MTD 超时重试死循环**：`goto retry; retry_cnt--;` 中递减不可达 → `retry_cnt` 恒为 5，NAND 卡死时无限重发 DMA 链，`ECCResult=0x0E0E0E0E` 兜底永不生效，任务永久挂起 | `mtd_up.c:75-76,144-169` | ✔ |
| C8 | 高 | **`FTL_Sync`/`FTL_ClearAllSector` 绕过 FTL 队列**：直接 `dhara_map_sync`/`dhara_map_clear`，与 `FTL_task` 中 `dhara_map_read/write` 无互斥 → journal/map 数据竞争；调用点分布在 TinyUSB 任务、主线程、LLAPI 任务 | `FTL_up.c:187-189,405-420,434`；`msc_disk.c:259,268`；`start.c:196,594`；`llapi.c:578` | ✔ |
| C9 | 中 | 擦除链不启用 ECC，`ECCResult` 不因擦除刷新；MTD_Task 仍把该全局值当擦除结果通知 → 擦除失败永久"成功"，dhara 无法标记坏块 | `mtd_up.c:218-220`；`FTL_up.c:68-79` | ✔/○ |
| C10 | 中 | MSC 回调忽略 `FTL_Read/WriteSector` 返回值仍 `return bufsize` → 主机认为读写成功；读失败时回送旧缓冲数据 | `msc_disk.c:336,363,417,441` | ✔ |
| C11 | 中 | WRITE10 `block_sz = total_bytes/blockcount` 无零除保护（READ10 路径有 `TU_ASSERT`） | `Component3rd/tinyusb/class/msc/msc_device.c:509` vs `:648-652` | ✔ |
| C12 | 中 | `FTL_init` 即使 `dhara_map_resume` 失败也置 `inited=true`；`FTL_GetSectorCount` 无 inited 保护，未初始化时 `dhara_map_capacity` 解引用空 `journal.nand` | `FTL_up.c:191-203,239,313-315`；`msc_disk.c:218-220` | ✔/○ |
| C13 | 中 | `dhara_nand_mark_bad` 先整页读再"写整页+OOB"（对已编程页再次 PAGEPROG 受 NAND 增量编程限制），且两次 `pvPortMalloc` 未判空 | `FTL_up.c:54-66` | ✔ |
| C14 | 中 | `dhara_nand_copy` 每页 `pvPortMalloc(2048)` 未判空（NULL 时写侧填 0xFF → 静默写空页），且目的页 OOB 元数据丢失；已实现的 `MTD_CopyPhyPage` 未使用 | `FTL_up.c:143-160`；`mtd_up.c:562` | ✔ |
| C15 | 高 | **USB 拔出检测缺失**：`INTR_PORT_CHANGE` 已使能但处理分支被注释，DCD 从不产生 `DCD_EVENT_UNPLUGGED` → `tud_umount` 永不回调，插拔状态依赖下一次 bus reset | `stmp_usbdcd.c:412-420,492` | ✔ |
| C16 | 中 | `bus_reset` 不清 `DEVICEADDR`（仅 dcd_init 中注释），重枚举时可能仍以旧地址过滤 SETUP | `stmp_usbdcd.c:291-326,486,516` | ✔（待验证） |
| C17 | 中 | `dcd_edpt_xfer` 对 EP0 忙等 `ENDPTSETUPSTAT` 最长 3 s，阻塞整个 `tud_task` | `stmp_usbdcd.c:595-607` | ✔ |
| C18 | 低 | `tusb_init()` 返回值被忽略；失败后任务仍以优先级 6 空转 | `boot/services/usb_service.c:6`；`start.c:1015` | ✔ |
| C19 | 中 | 单次向 CDC 写 768 B（截屏行），TX FIFO 上限 512 B（HS）/64 B（FS）→ `tud_cdc_write` 静默截断，且未检查返回值/可用空间 | `start.c:767-768`；`tusb_config.h:109-110` | ✔ |
| C20 | 中 | CDC FIFO 无锁：`CFG_FIFO_MUTEX` 未在 `tusb_config.h` 定义，而 `tud_cdc_*` 同时被 TinyUSB 任务与主/日志任务调用 → 数据竞争 | `Component3rd/tinyusb/class/cdc/cdc_device.c:63-66`；`start.c:767,938-978` | ✔ |
| C21 | 中 | CDC 日志缓冲两处 1 B 越界：`TaskUSBLog` 写 `SYS_LOG_BUFSIZE-log_j+1` 字节；`_write_r` 在 `log_i==SYS_LOG_BUFSIZE` 时先写后清零 | `start.c:960-961`；`stub.c:171,183-186` | ✔ |
| C22 | 高 | **`DisplayPutStr` 堆溢出**：`pvPortMalloc(strlen(s))` 后 `strcpy`（少 1 B）；`str`/`pars` 分配失败未判空、`pars` 失败时 `str` 泄漏 | `display_up.c:112-133` | ✔ |
| C23 | 高 | `innerDispHLine/VLine`、`DisplayPutChar` 对 `pvPortMalloc` 不判空即 `memset`；`innerDispVLine` 未检查 `y1<y0`（`pvPortMalloc(y1-y0+1)` 巨大值/耗尽） | `display_up.c:280-295,373-381` | ✔ |
| C24 | 高 | **异步刷新 TOCTOU**：SWI 以 `block=false` 入队即返回，`DisplayTask` 稍后才读 guest 像素缓冲 → VM 可在此期间改写/释放，画面撕裂或越界读；坐标未做范围校验（校验代码被注释） | `llapi.c:455-479`；`display_up.c:69-93,346-358`；`stmp_lcdif.c:504` | ✔ |
| C25 | 高 | **忙等死锁**：`DisplayBoxBlock`/`DisplayFillBoxBlock` 以 `while(fin==false);` 自旋；引导后 Display 任务优先级降为 5，调用者 ≥5 时任务无法运行 → 永久自旋；malloc 失败时同样永不置 `fin` | `display_up.c:165-183,202-220,88-92`；`start.c:258` | ✔ |
| C26 | 中 | **DMA 超时被吞**：`driverWaitTrueF` 超时返回 **true**（语义反转），LCDIF 六处调用点全部忽略返回值 → 总线异常时静默继续并覆盖仍在使用的描述符 | `HAL/board_up.c:17-34`；`stmp_lcdif.c:198-199,216-217,235-236,251-252,270-271,291-292` | ✔ |
| C27 | 中 | **右侧漏刷**：窗口起点 `3*floor(x_start/3)`，但始终从 `lineBuffer[0]` 起写 `x_end-x_start+1` 字节 → `x_start%3≠0` 时最右 1–2 像素不更新 | `stmp_lcdif.c:490-509` | ✔ |
| C28 | 低 | 清屏循环上界 86×137×3=35,346、步长 32 → 实际写 35,360 B，越界 14 B（同色填充，影响小） | `stmp_lcdif.c:360-362` | ✔ |
| C29 | 低 | Y 越界判定用 `y_start>SCREEN_END_Y`，但实际面板行=`y_start+8` → `y_start=129..136` 会写到面板 137 行之外（正常 UI 路径 ≤126） | `stmp_lcdif.c:473-488` | ✔ |
| C30 | 中 | 状态栏开窗 `0x2B` 设 0..24 共 25 行，数据只写 24 行（y<24）×86 列 → 面板窗口少收 86 B，可能与下一条命令产生窗口/数据错位（待验证面板容忍度） | `stmp_lcdif.c:389-393,397-442` | ✔（待验证） |
| C31 | 中 | **ON 键极性存疑**：其它列 `!read_col_line(x)`，ON 键直接取 `DIN0.14` 未取反；若按下为低则 `press=0`，`ck==KEY_ON && cp` 永不成立 → ON 组合键整体失效 | `stmp_gpio.c:221,230`；`keyboard_up.c:47` | ✔（待验证） |
| C32 | 中 | 键盘无去抖（仅 20 ms 轮询）；单槽 `ChangedKey` 一次扫描只报一个变化键，`key_matrix_last` 只同步被上报格 → 同时按/快速切换丢键 | `stmp_gpio.c:196-208,222-226`；`keyboard_up.c:150-162` | ✔ |
| C33 | 中 | `LL_SWI_SET_KEY_REPORT` 失效：只写标志，唯一消费者 `LLIO_ScanTask` 已注释；`key_register_notify`/`KeyCheckList` 为死代码 | `llapi.c:433-435,151-171`；`keyboard_up.c:11-19` | ✔ |
| C34 | 低 | `g_latest_key_status=0`（BSS 初值）被解释为"F1 释放"，VM 首轮轮询可能误判 | `keyboard_up.c:10`；`vectors.c:113-115` | ✔ |
| C35 | 高 | **调频无保护**：PLL 使能后仅 20 µs 延时、无 LOCK 等待；`setCPUDivider`/`setCPUFracDivider` 无 BUSY 等待（BUSY 轮询被注释）；VM 可下发 CPU_DIV=1、FRAC=35，无电压联动 → 超频/欠压复位风险 | `stmp_clkctrl.c:17-20,79-106`；`llapi.c:496-513`；`stmp_power.c:250-254` | ✔ |
| C36 | 中 | LRADC 转换 `while(TOGGLE==0);` 无超时；LRADC 失时钟则高优先级 Battery 任务永久自旋 | `stmp_lradc.c:57-66` | ✔ |
| C37 | 低 | RTC 多处 `while(NEW_REGS)`、UART busy 等待、`portDelayus/ms` 回绕比较均无超时/回绕保护 | `stmp_rtc.c:11-43`；`stmp_uartdbg.c:15`；`stmp_board.c:55,64` | ✔ |
| C38 | 高 | **ISR 内 printf**：LCDIF 错误、电源多数分支、LRADC、GPMI DMA/ECC 均在中断上下文 `INFO(...)`→`printf`（`INFO` 已启用）→ `_write_r`→`uart_putc` 忙等 UART，无界阻塞 | `stmp_lcdif.c:330-332`；`stmp_power.c:32-59`；`stmp_lradc.c:75`；`stmp_gpmi.c:1248-1312`；`debug.h:15`；`stub.c:189-191` | ✔ |
| C39 | 高 | **IRQ/UND 返回地址约定不一致**：SWI 入口 `ADD LR,#4`、DAB 入口 `SUB LR,#4`、PAB 不调整，与恢复端 `SUBS PC,LR,#4` 自洽；但 IRQ/UND 入口未做 ±4 → 若内核 LR 语义为"下一条指令"则每 1 ms tick 重放一条指令（待仿真验证） | `vectors.c:216,228-236,240-257,306,339`；`portmacro.h:112` | ✔/○（待验证） |
| C40 | 高 | **定时器回调内阻塞**：`tickTimer` 以 `xQueueSend(LLIRQ_Queue,...,portMAX_DELAY)` 运行在优先级 9 的定时器守护任务中；队列满即阻塞守护任务 → `vm_timer` 及所有软件定时器停摆（FreeRTOS 明确禁止） | `llapi.c:140-150,281` | ✔ |
| C41 | 高 | **队列满时静默丢请求**：LLAPI/缺页入口 `xQueueSendFromISR` 非阻塞（LLAPI 队列仅 8 深），失败既不返回错误也不唤醒服务方 → guest 可能永久等待 | `vectors.c:199-210,296,330`；`llapi.c:279` | ✔/○ |
| C42 | 中 | 移植层不自洽：`portSAVE_CONTEXT` 在 TCB 分支为空（保存由应用层 `SAVE_CONTEXT` 承担）；`vectors.c` 的 `naked` 函数内含 C 语句/函数调用，依赖 GCC 10.3 未定义行为，换编译器/优化级可能栈帧失配 | `portmacro.h:158-160`；`vectors.c:214-224` | ○（待验证） |
| C43 | 高 | **APBX_CHn 地址公式偏移 0xC0（休眠代码）**：`HW_APBX_CHn_{CURCMDAR,CMD,NXTCMDAR,SEMA}_ADDR(n)` 公式 `+0x40/+0x50/+0x60/+0x70/+0x80 + n*0x70`，使 CH0_CURCMDAR(@0x40) 与 `APBX_DEVSEL(@0x40)` 冲突；生成注释 base=0x80024100（即 +0x100）与 `VERSION@0x800` 精确衔接（0x100+16×0x70=0x800），反证公式应为 +0x100。若启用音频，`stmp_audioout.c:50-51` 的 NXTCMDAR/SEMA 全部指向错地址 | `regsapbx.h:1081,1229,1249,1356,1502,1749`；`stmp_audioout.c:50-51` | ✔（地址冲突/衔接已复核；硬件真值待 TRM） |
| C44 | 中 | **APBX_CTRL1 union 错位（休眠代码）**：union 为 8 通道复制（IRQ@0-7/EN@8-15/ERROR@16-23，与 APBH 模板逐位相同），而 APBX 实为 16 通道（`CHn_*_COUNT=16`、`hw_dma.h` 0..15）且宏按 16 通道定义（EN@16-31）；驱动混用两路径：宏路径 `BF_CLR(...,CH1_CMDCMPLT_IRQ)` 正确（`:59`），union 直写 EN/ERROR 落错位（`:204-205`，CH1 EN union bit9 vs 宏 bit17） | `regsapbx.h:124-156 vs :275-355`；`regsapbh.h:194-219,717-718`；`hw_dma.h:30-47`；`stmp_audioout.c:59,204-205` | ✔（union/宏冲突已复核；真值布局待 TRM） |
| C45 | 低 | **ICOLL 注释/count 为 128 向量变体残留（维护性；运行路径正确）**：注释 `RAWn` base 0x800000A0（宏 `_ADDR=+0x40`）、`RAWn_COUNT=4` 使 RAW2/3 撞 PRIORITY0/1、`PRIORITYn` 注释 count=128/base=0x120（宏 COUNT=16/base 0x60）；按宏 0x60+16×0x10=0x160 与 VBASE 精确衔接，运行时只访问 `PRIORITYn`，当前无害；风险是"照注释改代码"会破坏中断，另 `portEnableIRQ` 未限 IRQNum（上限检查被注释） | `regsicoll.h:350,427,446-447,472,506-510`；`HAL/Hardware/stmp_irqController.c:28-29,131-141` | ✔（注释/公式矛盾已复核；运行路径已论证） |
| C46 | 低 | **7 处生成宏错配（0 引用/休眠）**：PSWITCH_IRQ_SRC、POLARITY_PSWITCH、POWER_STS_VDDA_BO、CLKCTRL_PIX_DIV_FRAC_EN、PINCTRL_DRIVE0_BANK0_PIN00_V、LCDIF SHIFT_NUM_BITS/DATA_SWIZZLE；全仓 3,144 字段中仅此 7 处 BM/BP/BF 不一致，其余 3,137 自洽，当前驱动未引用 | `regspower.h:139-153,1774-1777`；`regsclkctrl.h:826-829`；`regslcdif.h:191-194,224-227`；`regspinctrl.h:2070-2073` | ✔/○（5 处直接复核，另 2 处 ○；引用数由子审计全量扫描） |
| C47 | 中 | 页几何硬编码/不校验：`Blocks=1024`、`MetaSize_B=19` 写死，PageSize 由 NAND ID 解码；若 ID 异常解出 4 KB/8 KB 页 > 全部 2048 B 静态缓冲则溢出 | `stmp_gpmi.c:1228-1234` | ○（待验证：BOM 唯一性） |
| C48 | 中 | 坏块管理：厂商坏块标记按 OOB[0..3]==0 识别，`dhara_nand_erase` 会清掉标记且擦后不重写 OOB → 块再分配时标记丢失（dhara 是否存在记录逻辑待验证） | `FTL_up.c:44-50,68-79` | ○（待验证） |
| C49 | 低 | 电源欠压配置互补矛盾：`HW_IRQ_BATT_BRNOUT` 已使能但 `POWER_BATTMONITOR.PWDN_BATTBRNOUT=1`（关闭电池欠压检测）→ 该中断可能永不触发 | `stmp_power.c:101,207-210` | ✔（待验证） |
| C50 | 中 | **swap 区与数据区无隔离**：FTL 扇区 0 起被 vmMgr swap 使用，数据区从 4096 起（8 MB）由调用层约定；FTL 层无分区边界检查。当前 3 MB guest RAM 安全余量 5 MB，但若 `VM_RAM_SIZE>8 MB`，swap 将静默覆写文件系统数据区 | `vmMgr.c:759,1033`；`SystemConfig.h:102,140`；`msc_disk.c:219` | ✔（设计缺陷/扩展约束） |
| C51 | 中 | tick 周期误差 2.4%–5.7%：32.768 kHz 晶振下 reload=31 对应 946 µs（≈1057 Hz）或按"+1 计数"976.6 µs（≈1024 Hz），`vTaskDelay`/超时/`pdMS_TO_TICKS` 全部偏快 | `stmp_timer.c:65-73`；`timer_up.c:20`；`FreeRTOSConfig.h:51` | ✔（精确值待实测） |
| C52 | 中 | 任务栈 8 B 对齐缺失：`portBYTE_ALIGNMENT=4` + 栈顶 `-1` 计算；同仓 System 副本另有 `+16`/8 B 对齐补丁，OSLoader 未同步（AAPCS 接口处要求 SP 8 B 对齐） | `portmacro.h:74`；`Scheduler/tasks.c:864` | ○（待验证） |

### 5.2 性能（P）

| 编号 | 严重度 | 风险 | 证据 | 标记 |
|---|---|---|---|---|
| P1 | 中 | 每次 `LCDIF_CMD8/DAT8` = 写描述符+信号量+**两次 1 ms 级轮询**；单字节数据也走一整套 DMA | `stmp_lcdif.c:187-259,310-324` | ✔ |
| P2 | 中 | 无脏矩形合并：每个绘图原语单独入队、单独开窗刷新，一次 UI 刷新产生大量队列切换与堆分配 | `display_up.c:325-359,432-482` | ✔ |
| P3 | 低 | 状态栏变化刷 24×86=2,064 次单字节 DMA，且不区分"仅位变化的部分" | `stmp_lcdif.c:397-442`；`display_up.c:331-335` | ✔ |
| P4 | 低 | 清屏 1,105 次 32 B DMA 启动 | `stmp_lcdif.c:342-363` | ✔ |
| P5 | 中 | 显示初始化累计约 820 ms 忙等（120+100+100+500 ms） | `stmp_lcdif.c:558,568,572,578` | ✔ |
| P6 | 中 | `portCONTEXT_FRAME_SIZE=272` 而实际帧 72 B → 200 B/任务闲置（16 任务 ≈3.2 KB） | `FreeRTOSConfig.h:75`；`vectors.c:44` | ✔（推算） |
| P7 | 中 | 1000 Hz tick + 时间片 + 5 个任务同处优先级 9，每 tick 都可能切换 | `FreeRTOSConfig.h:44-51`；`start.c:1009,1012,1019,1027,1028` | ✔ |
| P8 | 中 | 每次 2 KB 读写经两级队列 + 两次任务切换 + `xTaskNotifyWait`；dhara 读路径还要查 journal 目录树 | `mtd_up.c:354-358`；`FTL_up.c:341-343,373` | ✔ |
| P9 | 中 | GC 成本高：`dhara_nand_is_free` 整页读 2 KB 判空；`dhara_nand_copy` 堆分配 + 两次 MTD 事务，未用硬件 copy | `FTL_up.c:104-109,143-160`；`mtd_up.c:562` | ✔ |
| P10 | 中 | MSC READ/WRITE 回调在 TinyUSB 任务内同步阻塞等待 FTL/GC，且回调内 `printf`；大块传输时 USB 事件队列（16）可能积压 | `msc_disk.c:316,341,336,417`；`Component3rd/tinyusb/device/usbd.c:13-17` | ✔/○ |
| P11 | 低 | LCDIF 每次传输完成都进一次 IRQ，ISR 只置无消费者的 `opaFinish`，纯中断开销 | `stmp_lcdif.c:79,161,328-340,542` | ✔ |
| P12 | 低 | `BF_CSn` 为"先 CLR 整掩码再 SET"两次总线写（仅初始化/低频路径） | `regs.h:59-61` | ✔ |

### 5.3 功耗（W）

| 编号 | 严重度 | 风险 | 证据 | 标记 |
|---|---|---|---|---|
| W1 | 中 | 延时/驱动等待全为忙等（`portDelayus`、DMA 轮询、`driverWaitTrueF`），显示初始化与刷新期间 CPU 全速空转 | `stmp_board.c:51-67`；`HAL/board_up.c:17-53`；`stmp_lcdif.c:198-199` | ✔ |
| W2 | 低 | tick 偏快 2.4–5.7%，所有延时/超时缩短，间接提高唤醒频率 | `stmp_timer.c:65-73` | ✔（待实测） |
| W3 | 中 | 面板刷新/状态栏写入期间无动态降频；slow-down 只用于 MTD 与 WFI 路径，VM 显示刷新路径不触发 | `mtd_up.c:72,255`；`start.c:981-993` | ✔ |
| W4 | 中 | USB PHY 在 `dcd_init` 即常开，无 suspend 低功耗处理；`dcd_remote_wakeup` 空实现却在配置描述符声明 REMOTE_WAKEUP；`usb_phy_enable(false)` 全仓无调用点 | `stmp_usbdcd.c:474-475,520-523`；`usb_descriptors.c:125,143` | ✔/○（空实现与声明已复核；"全仓无调用点"为子审计 grep 结论） |
| W5 | 低 | 电池监视 1 Hz 触发多通道 LRADC（每通道 5 样本忙等），且每 3 s 一次多行 printf | `start.c:872-875,891-908`；`stmp_lradc.c:48-70` | ✔ |
| W6 | 低 | 定时器守护任务优先级 9、`vm_timer` 10 ms 周期，即使 guest 定时器关闭也周期性唤醒 | `llapi.c:281`；`FreeRTOSConfig.h:63` | ✔ |

### 5.4 可维护性（M）

| 编号 | 严重度 | 风险 | 证据 | 标记 |
|---|---|---|---|---|
| M1 | 低 | 大段注释代码/死代码：显示圆/指示灯任务、键盘 notify 与 `kb_*`、MTD/FTL 的 EventGroup/StatusBuf、FreeRTOS 非 TCB 移植分支、双份 tick 实现、`up_TimerTick`、`DisplayOperatesFin` 声明无实现 | `display_up.c:239-323,483-490,562-580`；`keyboard_up.c:20-25,173-208`；`mtd_up.c:12-17,261-323`；`FTL_up.c:12-17,231-237,441-477`；`timer_up.c:31-38`；`interrupt_up.c:83,88`；`display_up.h:32` | ✔ |
| M2 | 低 | 接口注释与实现不符：`DisplayHLine(y0,y1,x)` vs 实现 `(x0,x1,y)`；`DisplayReadArea` `parNum=5` 却 malloc 6 个；`boardInit` 实际 9 步（描述 8 步）；`SCREEN_HEIGHT` 定义未用 | `display_up.h:41` vs `display_up.c:135`；`display_up.c:54,64`；`board_up.c:55-82`；`stmp_lcdif.c:25` | ✔ |
| M3 | 低 | 拼写/类型瑕疵：`ENABLE_AUIDIOOUT`（拼写错）、`void volatile portCLKCtrlInit`、`LCDIF_Timing_t defaultTiming` 非 const | `stmp_audioout.c:16`；`stmp_clkctrl.c:125`；`stmp_lcdif.c:65` | ✔ |
| M4 | 低 | 两条 tick 实现（`timer_up.c` 与 `up_isr` 内联）并存，`portAckTimerIRQ`/`up_TimerTick` 成死路径，易误改 | `interrupt_up.c:81-89`；`timer_up.c:22,31-38` | ✔ |
| M5 | 中 | 寄存器头维护面：48 个中仅 19 个被 include，`chip_io_map.h` 无 include guard/无消费者且与 27 个 `regsX.h` 重复定义；`hw_irq.h` 重复 `HW_IRQ_RESERVED_101`；`HW_IRQ_*` 与 `VECTOR_IRQ_*` 命名漂移；驱动中多处裸魔法数（`case 63`、`(1<<16)<<ch`、`0x4<<…`；`0x00ff00ff` 写 DACVOLUME 值正确但建议改位域宏） | `chip_io_map.h:1-23,55`；`hw_irq.h:127-128,89`；`interrupt_up.c:140`；`stmp_lradc.c:41-43`；`stmp_irqController.c:137-139`；`stmp_audioout.c:219` | ✔/○ |
| M6 | 中 | tinyusb 构建面污染：`host/`（11 文件）与 8 个未编译 class 目录、两个上游归档（0.7.0.7z/0.14.0.zip）并存，死文件 `Component3rd/dhara/CMakeLists.txt`，死宏 `TUP_DCD_ENDPOINT_MAX=5`（真实 DCD 上限 4）；升级 0.14 需重做 DCD | `Component3rd/CMakeLists.txt:1-20`；`tusb_config.h:41`；`stmp_usbdcd.c:250`；`tusb_option.h:30-33` | ✔ |
| M7 | 低 | MTD/FTL 调试计数器只增不清零（`g_mtd_*_cnt`、`g_mtd_read_cnt`），`MTD_ReadPhyPageMeta` 依赖 case 穿透，`ReservedBlock/pMetadata` 等未使用 | `mtd_up.c:28-34,173-177`；`stmp_gpmi.c:95,1359-1362` | ✔ |
| M8 | 中 | FreeRTOS 同一内核目录混用 10.3.1/10.4.0/10.4.3 三段文件，`port.c` 头注释仍写 "STR75x ARM7 port"；应用直接读 TCB 布局（`[pSysTask][1]`）形成隐式 ABI，TCB 调整需三处同步 | `Scheduler/porting/port.c:29-31`；`portmacro.h:92-95`；`start.c:328-329`；`llapi.c:132-133` | ✔/○ |
| M9 | 中 | 显示指示位经全局静态变量跨任务传递（`DispIndicatorBit/DispBatteryBit` 非 volatile），依赖函数调用屏障，优化/LTO 下存在缓存风险 | `display_up.c:37-38,264-278,331-335` | ○（低概率） |
| M10 | 低 | GPMI 四条描述符链约 700 行全硬编码且注释为外部示例风格，ND 时序/命令修改需逐条改 | `stmp_gpmi.c:260-861` | ○ |
| M11 | 低 | `llapi.c` 中 `FTL_Sync`/`FTL_ClearAllSector` 同步语义被注释掉的重构残留（`return ret` 后仍有代码、`retVal` 未初始化），易误判为已完成队列化 | `FTL_up.c:405-435` | ✔ |

---

## 6. 疑点与待验证项（可验证方法）

| # | 疑点 | 依据 | 验证方法 |
|---|---|---|---|
| 1 | 面板控制器与像素打包：列地址=3 像素、1 字节=1 像素、玻璃 258×137/可见 256×128/偏移 8 行；`0x3A=7` 的真实位宽 | `stmp_lcdif.c:18-25,491,509,607-608` | 面板 datasheet / 逻辑分析仪抓 8080 总线 |
| 2 | 状态栏窗口 25 行 vs 数据 24 行是否造成命令/数据错位（C30） | `stmp_lcdif.c:389-393,397-442` | 模拟器截屏对比 + 面板手册；真机示波器看 0x2C 后是否等待 |
| 3 | APBH `RESET_CHANNEL` 是否自清；DMA 完成判定提前通过的窗口；D-Cache 是否开启 | `stmp_lcdif.c:126-141,213-217`；`stmp_usbdcd.c:578,615,621` | MMU/缓存初始化（批次 1）+ 真机/EmuGII 总线时序 |
| 4 | ON 键按下电平极性（C31）与 PINCTRL 内部上拉配置 | `stmp_gpio.c:84-91,221,230` | 原理图 / 真机万用表 / EmuGII 按键注入 |
| 5 | TIMROT `FIXED_COUNT=31` 的计数边界（31 还是 32 个周期）→ tick 误差 2.4% 或 5.7% | `stmp_timer.c:56,69` | 用 RTC/GPIO 打点实测 `ll_get_time_ms` 与墙钟偏差 |
| 6 | LRADC `ACCUMULATE/NUM_SAMPLES/TOGGLE` 语义与单次转换时间；电池/VDD5V/温度系数标定 | `stmp_lradc.c:48-70`；`start.c:872-875` | 数据手册 + 高精度电源实测 |
| 7 | 电池欠压：`PWDN_BATTBRNOUT=1` 与 `HW_IRQ_BATT_BRNOUT` 使能是否互斥（C47） | `stmp_power.c:101,207-210` | 数据手册 + 拉低电池电压观察 IRQ |
| 8 | ICOLL 实际向量数与 RAW 宽度：64 源（STAT 6bit + PRIORITY 16×4 + VBASE 0x160 自洽）vs `hw_irq.h` 仍定义 0..127；RAW 应为 2 个（0x40/0x50）而宏 count=4 | `regsicoll.h:350,420-421,427,446-447,472,506-510`；`hw_irq.h` | TRM 确认向量数/RAW 宽度；读回 0x800000A0/0x80000120 与 VBASE |
| 9 | APBX_CTRL1 真值布局：16 通道时 IRQ/EN/ERROR 位段如何排布；union（8 通道）是否为 APBH 模板复制残留；是否另有 AHB_ERROR 位 | `regsapbx.h:124-156,275-355`；`regsapbh.h:194-219` | TRM + 静态断言；启用音频前用宏路径实测中断 |
| 10 | APBX_CHn 公式偏移（+0x40 vs 注释 +0x100）→ 若注释为真，音频 NXTCMDAR/SEMA 指向错地址 | `regsapbx.h:1081,1229,1249,1749`；`stmp_audioout.c:50-51` | TRM 核对寄存器表；模拟器 dump `HW_APBX_CHn_*_ADDR` |
| 11 | LCDIF DATA_SWIZZLE/SHIFT_NUM_BITS 正确掩码（人工改写的 union 显示 2bit → 高置信 0x00600000/0x06000000） | `regslcdif.h:55-99,191-194,224-227` | 对照 i.MX28 类手册 |
| 12 | DIGCTL MPTEn_LOC 实际生效槽位数（头文件 count=16，`mmu.c` 只用 1..7、`MAX_SEG_SUPPORTED=15`）；L1 RAM@0x800C0000 行为无头文件文档 | `regsdigctl.h:3129-3174`；`VmMgr/mmu.c:17-23,188-198,479-481` | 数据手册 + MMU/DFLPT 压测 |
| 13 | `up_isr` 直比 `HW_IRQ_*` 的成立前提（VBASE=0 + BY4）是否在其它入口被破坏 | `interrupt_up.c:78`；`stmp_irqController.c:28-29`；`regsicoll.h:93-94` | 静态断言 + 改配置后回归中断计数 |
| 14 | USB：bus_reset 不清 DEVICEADDR 对重枚举的影响；HS 模式 FIFO 深度是否满足 512 B 包 + MSC 2048 B | `stmp_usbdcd.c:291-326,516`；`tusb_config.h:49-56,113` | 反复插拔/主机重启枚举日志；大文件吞吐 |
| 15 | 官方 tinyusb 0.7.0 与本仓库归档的差异是否仅 `OPT_MCU_STMP3770` 等移植补丁 | `tusb_option.h:54`；工作树内 `tinyusb0.7.0.7z` | 离线对照上游 release（当前树与归档一致已由子审计确认） |
| 16 | `FTL_Sync` 并发在实际使用模式下是否已发生（C8）；guest 是否可能同时触发 MSC eject 与写盘 | `msc_disk.c:259,268`；`start.c:196`；`llapi.c:578` | 在 MSC eject 同时压测 guest 写盘 |
| 17 | 扩展 `VM_RAM_SIZE>8 MB` 时 swap 覆写数据区（C50） | `SystemConfig.h:102,140`；`vmMgr.c:1033` | 静态断言 + 改配置后的 FTL 数据校验 |
| 18 | 页几何由 NAND ID 解码与 2048 B 静态缓冲一致性（C47）；坏块标记擦除后丢失（C48） | `stmp_gpmi.c:1228-1234`；`FTL_up.c:68-79` | 读实际 NAND ID；制造坏块后擦除再读 OOB |
| 19 | 异常入口/出口 ±4 约定与 stack 8 B 对齐（C39/C52） | `vectors.c:216,229-236,242`；`portmacro.h:74,112`；`Scheduler/tasks.c:864` | 仿真器断点记录 LR/目标 PC；`%f` 压测 |

---

## 7. 初步优化候选（仅候选；阶段 2 统一编号与排序，本表不排序不实施）

> 表列：编号 / 候选 / 理由（含证据）/ 预期类型 / 优先级。收益需阶段 3 设计 + 阶段 4 A/B 实测。

### 7.1 显示 / 输入 / 时基 / 电源（OP-DRV）

| 编号 | 候选 | 理由（证据） | 预期类型 | 优先级 |
|---|---|---|---|---|
| OP-DRV-01 | 用现成 `DisplayPrepareBatchIn/DisplayBatchIn` 整矩形一次开窗写入，替代逐行开窗 | 全屏 127 行 → 约 4 次命令；接口已存在但无调用者（`stmp_lcdif.c:495-527`） | 性能 | 高 |
| OP-DRV-02 | 增加脏矩形合并，`DisplayTask` 每轮最多刷一次 | 每图元独立入队/刷新（`display_up.c:325-359,432-482`） | 性能 | 高 |
| OP-DRV-03 | 显示操作参数改静态/固定对象池，去掉每操作 malloc/free | 消除碎片与失败即挂起（`display_up.c:54,71,97,114,137,152,168,187,205,224`） | 性能/健壮 | 中 |
| OP-DRV-04 | 修 `DisplayPutStr` 溢出、字模越界、`innerDisp*` 判空与 VLine 下溢 | C22/C23（`display_up.c:114-119,280-295,373-381,412-426`） | 正确性 | 高 |
| OP-DRV-05 | 忙等改带超时阻塞/通知，驱动等待函数返回真实错误 | C25/C26（`display_up.c:181-182,218-219`；`board_up.c:17-34`） | 正确性 | 高 |
| OP-DRV-06 | tick 重载按 32768/Hz 四舍五入并实测校准 | C51（`stmp_timer.c:65-73`；`timer_up.c:20`） | 正确性 | 高 |
| OP-DRV-07 | 去掉 ISR 内 printf，改环形缓冲/计数标志 | C38（`stmp_lcdif.c:330`；`stmp_power.c:32-59`；`stmp_lradc.c:75`） | 正确性/性能 | 高 |
| OP-DRV-08 | 状态栏改 86 B 行缓冲整行写入，并仅在位变化时刷新 | 2,064 次单字节 DMA（`stmp_lcdif.c:397-442`） | 性能 | 中 |
| OP-DRV-09 | 时钟切换补 LOCK/BUSY 等待，收紧 VM 分频范围并联动电压 | C35（`stmp_clkctrl.c:17-20,79-106`；`llapi.c:496-513`） | 正确性 | 高 |
| OP-DRV-10 | 键盘 2–3 次一致采样去抖 + 小事件队列；确认/修正 ON 极性 | C31/C32（`stmp_gpio.c:215-238,230`） | 正确性 | 中 |
| OP-DRV-11 | SWI 刷新改同步（`block=true`）或驱动侧拷贝矩形 | C24（`llapi.c:479`；`display_up.c:69-93`） | 正确性 | 高 |
| OP-DRV-12 | 显示初始化延时改 `vTaskDelay`/异步，缩短启动期 820 ms 忙等；关闭无消费者的 LCDIF 完成 IRQ | P5/P11（`stmp_lcdif.c:558-578,79,339,542`） | 性能/功耗 | 中 |
| OP-DRV-13 | 修状态栏窗口/数据行数不一致（25 vs 24 行）与右缘漏刷、清屏越界 | C27/C28/C30（`stmp_lcdif.c:356-362,389-442,490-509`） | 正确性 | 中 |

### 7.2 存储（OP-STO）

| 编号 | 候选 | 理由（证据） | 预期类型 | 优先级 |
|---|---|---|---|---|
| OP-STO-01 | 修正 psense 比较描述符为各链错误分支，按操作类型归一化返回 | C5（`stmp_gpmi.c:1286-1299` vs `:602,665,682,855`） | 正确性 | 高 |
| OP-STO-02 | 修 MTD 重试计数（`retry_cnt--` 移到 `goto` 前），超时兜底生效 | C7（`mtd_up.c:154-161`） | 正确性 | 高 |
| OP-STO-03 | `FTL_Sync`/`FTL_ClearAllSector` 统一走 `FTL_Operates_Queue`（补完 `FTL_SYNC` 分支） | C8（`FTL_up.c:187-189,405-435`） | 正确性 | 高 |
| OP-STO-04 | swap 层加编译期/运行期上限检查：`VM_RAM_SIZE ≤ FLASH_FTL_DATA_SECTOR*2048` 且 `onSector<4096` | C50（`vmMgr.c:759,1033`；`SystemConfig.h:102,140`） | 正确性 | 高 |
| OP-STO-05 | `dhara_nand_copy` 改用 `MTD_CopyPhyPage` 或读改写保留 OOB，去每页 malloc/NULL 风险 | C14（`FTL_up.c:143-160`；`mtd_up.c:562`） | 正确性/性能 | 中 |
| OP-STO-06 | ISR 去 printf；`ECCResult` 加 volatile + 编译器屏障；写完成只用单一通知 | C6/C38（`stmp_gpmi.c:1286-1291,1329-1352,90`；`mtd_up.c:54-58`） | 正确性 | 高 |
| OP-STO-07 | MSC 回调检查 FTL 返回值并置 SCSI sense/返回负值 | C10（`msc_disk.c:336,417,363,441`） | 正确性 | 高 |
| OP-STO-08 | 擦除路径补显式状态（ECC 未启用时用 GPMI 状态/OOB 校验），不再复用 `ECCResult` | C9（`mtd_up.c:218-220`） | 正确性 | 中 |
| OP-STO-09 | `dhara_nand_is_free` 改读 OOB 4 B 判空页；GC 扫描成本下降 | P9（`FTL_up.c:104-109`） | 性能 | 中 |
| OP-STO-10 | 页几何自检：ID 解码 PageSize/PagesPerBlock 与 2048 B 缓冲一致性校验，否则拒绝初始化 | C47（`stmp_gpmi.c:1226-1234`） | 稳健性 | 中 |
| OP-STO-11 | `FTL_init` 失败不置 `inited`；`FTL_GetSectorCount` 增加初始化保护 | C12（`FTL_up.c:191-203,239,313`） | 正确性 | 中 |

### 7.3 USB（OP-USB）

| 编号 | 候选 | 理由（证据） | 预期类型 | 优先级 |
|---|---|---|---|---|
| OP-USB-01 | MSC 应用层边界加固：INQUIRY 定长拷贝、`MscSetCmd` 带长度参数、LBA40 解析改有界、binBuf 判空/限长 | C1/C2/C3/C4（`msc_disk.c:176-182,367-370,384-388,312-317`） | 正确性 | 高 |
| OP-USB-02 | CDC 并发与截屏写入：定义 `CFG_FIFO_MUTEX=1` 或收敛到 TinyUSB 任务；768 B 分块并检查返回值/可用空间 | C19/C20（`start.c:767`；`cdc_device.c:63-66`） | 正确性 | 高 |
| OP-USB-03 | 实现拔出检测（PORT_CHANGE 或 SOF 超时）上报 `DCD_EVENT_UNPLUGGED`；修复 `TaskUSBLog` 与 `_write_r` 的 1 B 越界 | C15/C21（`stmp_usbdcd.c:412-420`；`start.c:960-961`；`stub.c:183-186`） | 正确性 | 高 |
| OP-USB-04 | EP0 忙等改为有超时且不阻塞事件循环；`tusb_init` 失败处理/重试 | C17/C18（`stmp_usbdcd.c:595-607`；`usb_service.c:6`） | 正确性 | 中 |
| OP-USB-05 | `binBuf` 与 VM 页缓存解耦（独立静态 32 KB 或专用池），并加 LBA 范围校验 | C4（`start.c:386-388,412-425`） | 正确性 | 高 |
| OP-USB-06 | 修 `bus_reset` 清 `DEVICEADDR`（验证后） | C16（`stmp_usbdcd.c:291-326,516`） | 正确性 | 中 |
| OP-USB-07 | 分配正式 VID/PID 与芯片唯一序列号；移除静态 `"CNA00000000"` | `usb_descriptors.c:55,185` | 合规 | 低 |
| OP-USB-08 | remote wakeup 实装或去掉 REMOTE_WAKEUP 声明；补 device qualifier 或明确仅 HS | `usb_descriptors.c:125,143`；`stmp_usbdcd.c:520-523` | 合规/功耗 | 低 |
| OP-USB-09 | 构建面清理：排除 `host/` 与未编译 class 目录，删死 `dhara/CMakeLists.txt`/归档/死宏 | M6（`Component3rd/CMakeLists.txt`；`tusb_config.h:41`） | 可维护性 | 低 |

### 7.4 第三方库 / 寄存器（OP-LIB）

| 编号 | 候选 | 理由（证据） | 预期类型 | 优先级 |
|---|---|---|---|---|
| OP-LIB-01 | 修 APBX_CHn 地址公式（+0x40 → +0x100），并加"模块内地址不冲突 + 注释/公式衔接"自检（DEVSEL@0x40、VERSION@0x800 邻接校验） | C43（`regsapbx.h:1081,1249,1749`；`stmp_audioout.c:50-51`） | 正确性 | 高（休眠代码，启用音频前必须） |
| OP-LIB-02 | APBX_CTRL1 union 按 16 通道修正（或驱动统一走宏/union 单一路径）；启用音频前必须完成 | C44（`regsapbx.h:124-156 vs :275-355`；`stmp_audioout.c:59,204-205`） | 正确性 | 中（休眠代码） |
| OP-LIB-03 | 清理 ICOLL 注释/count 污染（RAWn base/count、PRIORITYn 注释 128→16）并补"64 源"注释；`portEnableIRQ` 加 IRQNum 上限 | C45（`regsicoll.h:427,446-447,472,506-510`；`stmp_irqController.c:131-141`） | 可维护性 | 低（运行路径已正确；防误改） |
| OP-LIB-04 | 修 7 处生成宏错配，并把 `BM=((1<<w)-1)<<BP`、`BF shift==BP`、union pos==BP、模块地址不冲突加入 CI 静态自检 | C46（`regspower.h:139-153,1774-1777`；`regsclkctrl.h:826-829`；`regslcdif.h:191-194,224-227`） | 正确性 | 低（0 引用） |
| OP-LIB-05 | 驱动裸魔法数改宏（`case 63`→`HW_IRQ_SY`、LRADC 位、ICOLL 优先级位；`0x00ff00ff` 写 DACVOLUME 值正确但建议用位域宏） | M5（`interrupt_up.c:140`；`stmp_lradc.c:41-43`；`stmp_irqController.c:137-139`；`stmp_audioout.c:219`） | 可维护性 | 中 |
| OP-LIB-06 | 死寄存器头治理：`chip_io_map.h` 补 guard 或移出、未 include 头归档；先做许可证与上游对比 | M5（`chip_io_map.h`；48 文件中 29 个未 include） | 可维护性 | 低 |
| OP-LIB-07 | `portCONTEXT_FRAME_SIZE` 由 272 降为 72（或 18 字+对齐），同步 `FreeRTOS.h` dummy/汇编偏移 | P6（`FreeRTOSConfig.h:75`；`vectors.c:44`） | 内存 | 中 |
| OP-LIB-08 | 打开 `configCHECK_FOR_STACK_OVERFLOW=2`（至少调试构建）；评估 tick 降至 100–250 Hz/关时间片 | C52/P7（`FreeRTOSConfig.h:51,67,74`） | 健壮性/性能 | 中 |
| OP-LIB-09 | 统一异常入口 LR 约定（IRQ/UND 按需 `ADD LR,#4`）并加静态断言/注释 | C39（`vectors.c:216,229-236,242`；`portmacro.h:112`） | 正确性 | 高（需仿真验证） |
| OP-LIB-10 | FreeRTOS 统一到 V10.4.3（或锁定组合并加版本静态断言）；补 8 B 栈对齐补丁 | C52/M8（`Scheduler/*`；`portmacro.h:74`；`tasks.c:864`） | 可维护性/正确性 | 中 |
| OP-LIB-11 | 清理死代码/死宏并对 kernel 启用 `-ffunction-sections`；精简 `configASSERT`（发布版） | M1/M6（`portISR.c:58-88,126-163`；`event_groups.c`；`start.c:1046-1048`） | ROM/可维护性 | 低 |

---

## 8. 覆盖与证据

### 8.1 T1 逐行精读清单（30/30，共 6,925 行；与 `coverage.md` 批次 2 一致）

| 文件 | 行数 | 文件 | 行数 |
|---|---:|---|---:|
| `drivers/display/display_up.c` | 580 | `drivers/display/stmp_lcdif.c` | 643 |
| `drivers/input/keyboard_up.c` | 208 | `drivers/input/stmp_gpio.c` | 239 |
| `drivers/stmp_audioout.c` | 228 | `drivers/stmp_board.c` | 312 |
| `drivers/stmp_clkctrl.c` | 151 | `drivers/stmp_gpmi.c` | 1,419 |
| `drivers/stmp_lradc.c` | 84 | `drivers/stmp_power.c` | 261 |
| `drivers/stmp_rtc.c` | 44 | `drivers/stmp_uartdbg.c` | 24 |
| `drivers/stmp_uartdbg.h` | 6 | `drivers/stmp_usbdcd.c` | 649 |
| `drivers/timer/stmp_timer.c` | 82 | `drivers/timer/timer_up.c` | 40 |
| `HAL/display_up.h` | 56 | `HAL/keyboard_up.h` | 117 |
| `HAL/timer_up.h` | 22 | `HAL/uart_up.c` | 8 |
| `HAL/uart_up.h` | 11 | `HAL/rtc_up.c` | 8 |
| `HAL/rtc_up.h` | 12 | `HAL/FTL_up.c` | 477 |
| `HAL/FTL_up.h` | 67 | `HAL/mtd_up.c` | 615 |
| `HAL/mtd_up.h` | 81 | `HAL/usb_descriptors.c` | 228 |
| `Config/tusb_config.h` | 119 | `Config/FreeRTOSConfig.h` | 134 |
| **合计** | **6,925** | | |

### 8.2 T2 结构化精读清单与口径（158/158，共 118,183 行）

| 组 | 文件数 | 行数 | 覆盖口径 / 代表文件 |
|---|---:|---:|---|
| STMP3770 寄存器头 | 48 | 67,739 | 全量符号解析（18,878 个 `#define`、700 union、1,328 `HW_*_ADDR`、3,144 BM/BP）+ 使用面反查 + 6 组高风险外设精读；`regs.h/regs_i.h/chip_io_map.h/hw_irq.h/hw_dma.h` 逐行 |
| OSLoader FreeRTOS | 28 | 25,318 | port/memMang/CMake/Config 逐行；core 与头文件按宏/调用路径/默认值结构化；与同仓 System 副本 diff 核对 |
| tinyusb 0.7.0 | 69 | 22,906 | 只读被编译子集（根/common/device/class{cdc,msc}），其余目录仅核 `#if` 编译门判定不参与构建；与工作树内归档比对一致 |
| dhara | 12 | 2,200 | `map.c/journal.c/error.c/*.h` 逐行主体；`map.c` 本地改动 2 处 |
| `Component3rd/CMakeLists.txt` | 1 | 20 | 构建清单（`coverage.md` 遗漏项） |
| **合计** | **158** | **118,183** | 与机器清单 `out/phase0/batch2-files.csv` 的 T2 行一致 |

- **口径差异（供回填 `coverage.md`）**：`coverage.md` 批次 2 记 157/118,163，少计 `OSLoader/Component3rd/CMakeLists.txt`（20 行）；本报告按 **158/118,183** 记。另：T2 子审计草稿自报 82 文件/25,602 行是 tinyusb+dhara 子集口径（且把 T3 `map_internals.txt` 496 行计入 dhara），非本批 T2 全量。
- **实际参与构建的 TU**：tinyusb 12 个 `.c`（其中 `cdc_host.c`/`cdc_rndis_host.c`/`msc_host.c` 因 host 未启用为空对象），有效代码 TU 9 个；dhara 3 个（`map.c/journal.c/error.c`）。`host/` 11 文件与 8 个未编译 class 目录不计入当前固件代码（T3 维护面）。构建清单 ✔；各 TU 的 `#if` 编译门与空对象判定为子审计核对（○）。
- **未做**：构建/运行/反汇编/面板与 PMU 数据手册核对；"实测/字节数/时序"类结论均为源码推导或标注估算。

### 8.3 合并者抽检记录（直接核对 52 处行段/符号；✔ 为主，保留 ○ 者单列）

| # | 位置 | 核对结果 |
|---:|---|---|
| 1 | `msc_disk.c:176-182` | `vid="ExistOS USB"` 11 B、`memcpy(vendor_id,vid,11)` 入 `vendor_id[8]` → **3 B 溢出**（修正草稿 12 B 表述）✔ |
| 2 | `msc_disk.c:305-306` | LBA40 READ 回传 `sizeof(MscCmdBuf)=32` B ✔ |
| 3 | `msc_disk.c:367-370` | `memset(32)+memcpy(...,32)` 定长拷贝 ✔ |
| 4 | `start.c:404,427-432,444` | 调用点传 `"PONG\n"` 字面量、`char res[16]` → 越界读成立 ✔ |
| 5 | `msc_disk.c:384-388` | `strlen==0` → `(uint32_t)(SIZE_MAX)=0xFFFFFFFF` → `buffer[0xFFFFFFFF]=0` ✔ |
| 6 | `msc_disk.c:312-317,392-397` | binBuf 读无判空、LBA104-167 写无长度校验 ✔ |
| 7 | `start.c:386-388` | `CDC_BINMODE_BUFSIZE=32768`、`char *binBuf=NULL`（非静态数组）✔ |
| 8 | `start.c:412-413,424-425` | `binBuf=VMMGR_GetCacheAddress()` ✔ |
| 9 | `VmMgr/vmMgr.c:92,139-145` | `CachePageTotal[1024*(160+40)]=200 KB`；返回 VM 缓存池基址 ✔ |
| 10 | `FTL_up.c:405-420,434` | `return ret` 后仍存代码；`retVal` 未初始化；`:415` 直调 `dhara_map_sync` ✔ |
| 11 | `mtd_up.c:75-76,144-169` | `goto retry; retry_cnt--;` 递减不可达，重试恒 5 ✔ |
| 12 | `stmp_usbdcd.c:412-420,492` | 拔出分支整段注释、`INTR_PORT_CHANGE` 仍使能 ✔ |
| 13 | `stmp_usbdcd.c:291-326,486,516` | `bus_reset` 未清 DEVICEADDR（`:486` 注释，`:516` 仅设置）✔ |
| 14 | `stmp_timer.c:65-73` | `timer0ReloadVal=us/32`，1000 µs→31 ✔ |
| 15 | `timer_up.c:14-27` | `portSetTimerPeriod(1000000/1000)`、32.768 kHz TIMROT ✔ |
| 16 | `board_up.c:20-34` | `driverWaitTrueF` 超时返回 **true**、成功返回 false ✔ |
| 17 | `stmp_lcdif.c:328-340` | ISR 内 `INFO(...)` 且 `opaFinish=true`（无消费者）✔ |
| 18 | `stmp_lcdif.c:198-199,216-217,235-236,251-252,270-271,291-292` | 六处忽略等待返回值 ✔ |
| 19 | `Component3rd/tinyusb/class/msc/msc_device.c:509` vs `:648-652` | WRITE10 除法无 `TU_ASSERT`，READ10 有 ✔ |
| 20 | `boot/services/usb_service.c:6` | `tusb_init()` 返回值丢弃 ✔ |
| 21 | `tusb_config.h:36,41,49-56,68,97,109-113` | MCU=OPT_MCU_STMP3770、死宏 5、HS 优先、FREERTOS OSAL、EP0=64、CDC 512、MSC 2048 ✔ |
| 22 | `Component3rd/tinyusb/class/cdc/cdc_device.c:63-66` + `tusb_config.h` | `CFG_FIFO_MUTEX` 未定义 → FIFO 无锁 ✔ |
| 23 | `start.c:767-768` | 单次 768 B CDC 写 > HS 512 B FIFO ✔ |
| 24 | `start.c:960-961`；`stub.c:171,183-186` | 两处 +1 越界写 ✔ |
| 25 | `display_up.c:112-133` | `pvPortMalloc(strlen)`+`strcpy`；`pars` 失败时 `str` 泄漏 ✔ |
| 26 | `display_up.c:280-295,373-381` | malloc 未判空即 memset；VLine 未检 `y1<y0`；字模索引 `c-' '` 可下溢 ✔ |
| 27 | `display_up.c:165-183,202-220` | 阻塞式自旋等 `fin` ✔ |
| 28 | `llapi.c:455-479` | 地址校验 + bufSize≤33 KB，但坐标未限（`:465-471` 注释）且 `block=false` ✔ |
| 29 | `stmp_lcdif.c:490-509` | 窗口起点 3*floor(x/3)、从 `lineBuffer[0]` 写 `x_end-x_start+1` → 右缘漏刷 ✔ |
| 30 | `stmp_lcdif.c:356-362` | 35,360 B vs 35,346 B，越界 14 B ✔ |
| 31 | `stmp_lcdif.c:389-393,397-442` | 窗口 25 行、数据 24 行×86 列；**循环 2,064 次（修正草稿 25×86=2,150）**，并新增疑点 C30 ✔ |
| 32 | `stmp_gpio.c:221 vs 230` | 列 `!read`、ON 直读未取反 ✔ |
| 33 | `keyboard_up.c:10,47,108,110,150-162` | `g_latest_key_status` 初值 0；ON 组合条件；20 ms 轮询、队列 32、捕获任务优先级 8 ✔ |
| 34 | `stmp_clkctrl.c:17-20,79-106` | PLL 仅 20 µs、CPU/FRAC 无 BUSY；`setHCLKDivider` 末尾 XOR 清位写法可疑 ✔ |
| 35 | `stmp_power.c:12-25,27-63,101,207-210,250-254` | 充电开关；ISR printf；BATT_BRNOUT 使能 vs `PWDN_BATTBRNOUT=1`；LDO 1.44/1.8/3.3 V ✔ |
| 36 | `stmp_lradc.c:23-29,41-43,57-66,75` | LRADC7 的 BV 赋给 5/4/3/2；裸位宏；TOGGLE 忙等无超时；ISR printf ✔ |
| 37 | `stmp_gpmi.c:1286-1298,602,665,682,855` | 与 `&chains_read[8]` 比较；写/擦错误/完成描述符在各自链末尾 ✔ |
| 38 | `stmp_gpmi.c:1329-1352` | ECC ISR 汇总 4 字节状态并 `MTD_upOpaFin` ✔ |
| 39 | `mtd_up.c:19,26,54-62,218-225` | `ECCResult` 非 volatile、先写 ECC 后置 done；擦除返回 ECCResult ✔ |
| 40 | `interrupt_up.c:78-153`；`stmp_irqController.c:28-29`；`regsicoll.h:93-94` | `up_isr` 直比 `HW_IRQ_*` 的结构性前提（VBASE=0/BY4/IRQVECTOR bit2）成立 ✔ |
| 41 | `regsapbx.h:1081,1229,1249,1356,1502,1749`；`stmp_audioout.c:50-51` | **APBX_CHn 公式与注释差 0xC0**：公式 +0x40 使 CH0_CURCMDAR 撞 `APBX_DEVSEL@0x40`；注释 +0x100 与 `VERSION@0x800` 精确衔接（0x100+16×0x70=0x800）→ 高置信公式错（C43）✔ |
| 42 | `regsicoll.h:350,420-421,427,446-447,472,506-510`；`stmp_irqController.c:28-29,131-141` | **ICOLL 运行路径正确**：PRIORITY base 0x60+16×0x10=0x160=VBASE；RAW base 0xA0/COUNT=4 与 PRIORITY 注释 count=128/base 0x120 属 128 向量变体残留（维护性，C45）；`portEnableIRQ` 未限 IRQNum ✔ |
| 43 | `regsapbx.h:124-156 vs :275-355`；`regsapbh.h:194-219,717-718`；`hw_dma.h:30-47` | APBX_CTRL1 union 8 通道与 APBH 模板逐位相同，与 16 通道宏冲突（C44）；APBH 自身 8 通道 union/宏/COUNT 自洽 ✔ |
| 44 | `SystemConfig.h:29-33,49-52,88-104,126-128,135-140` | 活动配置（MINILZO、VMRAM_USE_FTL、SEPARATE cache）、`NUM_CACHEPAGE_VROM/VRAM=160/40`、VM_RAM 3 MB、`FLASH_DATA_BLOCK=160`、`FLASH_FTL_DATA_SECTOR=4096` ✔ |
| 45 | `FreeRTOSConfig.h:44-75,90-100` | tick 1000、优先级 10、栈 260 words、`portCONTEXT_FRAME_SIZE=272`、断言/静态分配配置 ✔ |
| 46 | `portmacro.h:74-75,83-116` | `portYIELD=SWI 0xECFE`、TCB+4 帧指针、`SUB R0,#72/SUB LR,#68`、`SUBS PC,LR,#4` ✔ |
| 47 | `vectors.c:33-46,216,229-236,242` | `memcpy(...,18*4)` 帧；SWI `ADD LR,#4`、IRQ 不调整、UND `SUB LR,#4` ✔（DAB/PAB 行号保留 ○） |
| 48 | `tusb_option.h:30-33,54` | 版本 0.7.0；`OPT_MCU_STMP3770=12` 且注释误写 "NXP LPC55xx" ✔ |
| 49 | `Component3rd/CMakeLists.txt:1-20` | AUX_SOURCE 仅 tinyusb 5 目录 + dhara；无 host/、无其它 class ✔ |
| 50 | `hw_irq.h:89,127-128` | `HW_IRQ_SY=63`；`HW_IRQ_RESERVED_101` 重复定义 ✔ |
| 51 | `vmMgr.c:759,1033` | swap `onSector` 从 0 起按 2 KB 递增；FTL 分区 map 起始扇区 0 ✔ |
| 52 | `drivers/stmp_gpmi.c:81-95` | 33 个描述符 + 2048/512/128/64 B 缓冲（RAM 表推算依据）✔ |

#### 寄存器第二轮复核（采用更新后的 `_draft-t2-registers.md`，2026-11-27 第二轮）

- **正面结论**：`BF_*(REG,FIELD)`/`BF_CS*/BV_FLD` 反推的 **122 个被引用字段 122/122 自洽、0 错**（生成名 0 缺失、`BF` 位移==`BP`、单 bit `BM`==`BP`、union 偏移==`BP`）；`DACVOLUME.U=0x00ff00ff` 仅置左右音量、保留位为 0（`regsaudioout.h:483-536`）。全仓 3,144 字段中仅 7 处宏级缺陷，其余 3,137 自洽（子审计全量扫描 ○）。
- **ICOLL 更正**：`PRIORITYn` base 0x60、COUNT=16 → 0x60+16×0x10=0x160 与 `VBASE=0x160` 精确衔接，**运行路径正确**。注释 RAW base 0xA0 / PRIORITY base 0x120 / count=128 属 **128 向量变体残留**；RAW2/3 撞 PRIORITY0/1 只在"照注释改代码"时有害，降级为维护性/待验证（C45），不再列运行时高危。
- **APBX 新结论（高置信）**：`APBX_CHn` 公式 `+0x40` 与 `APBX_DEVSEL@0x40` 冲突，注释 `+0x100` 与 `VERSION@0x800` 精确衔接（0x100+16×0x70=0x800）→ 公式整体偏移 0xC0，`stmp_audioout.c:50-51` 的 NXTCMDAR/SEMA 指错地址（当前 `ENABLE_AUIDIOOUT` 未启，休眠；C43）。`APBX_CTRL1` union 与 APBH 8 通道模板逐位相同、与 16 通道宏冲突 → `stmp_audioout.c:204-205` union 直写落错位，宏路径 `:59` 正确（C44）。
- **风险重分级**：① APBX_CHn 地址缺陷=**高**（休眠代码）；② APBX_CTRL1 union 错位=**中**（休眠代码）；③ ICOLL 注释/公式不一致=**低**（维护性，运行路径已佐证正确）；④ 生成宏错配=**低**（0 引用）。原 C43/C44 合并项据此拆分并顺延编号，C45–C50 顺延为 C47–C52。

**对草稿的关键修正（A–M）**：

- **A** 草稿「INQUIRY 11 字符+NUL=12 B」不准确：`memcpy` 用 `strlen` 拷 **11 B**（不含 NUL）到 8 B `vendor_id` → **3 B 溢出**（`msc_disk.c:176-182`）。
- **B** `binBuf` **不是** 32 KB 静态数组：`char *binBuf=NULL`（`start.c:388`），由 `VMMGR_GetCacheAddress()`（`start.c:412-413,424-425`）指向 **VM 页缓存池**（`vmMgr.c:92,139-145`，200 KB）；32 KB 只是 `CDC_BINMODE_BUFSIZE`（`start.c:386`）。风险升级：USB 二进制下载缓冲与 VM 页缓存**同一内存**（C4）。
- **C** `MscSetCmd` 固定拷 32 B（`msc_disk.c:367-370`），调用点传 `char res[16]`（`start.c:427,432`）或短字面量（`:404,444`）→ **16 B+ 栈/rodata 越界读**，内容经 LBA40 READ 回传主机（`:305-306`）。
- **D** `msc_disk.c:384-388`：`strlen==0` 时 `(size_t)-1` 强转 `uint32` 为 `0xFFFFFFFF` → `buffer[0xFFFFFFFF]=0` **任意地址写**（主机可发空首字节 WRITE10/LBA40 触发）。
- **E** T2 权威计数以机器清单 `out/phase0/batch2-files.csv` 为准：**158 文件 / 118,183 行**；`coverage.md` 的 157/118,163 少计 `Component3rd/CMakeLists.txt` 20 行，需回填（§8.2）。
- **F** `FTL_Sync`：`:420 return ret` 后仍有注释块与不可达 `return retVal`（`:434`，`retVal` 未初始化）；`:415` 直调 `dhara_map_sync` 绕过 `FTL_Operates_Queue`（无锁）。
- **G** `msc_device.c:509`：WRITE10 `total_bytes/blockcount` 无零除保护（READ10 `:648-652` 有）。
- **H** `usb_service.c:6`：`tusb_init()` 返回值被忽略。
- **I** 寄存器流按第二轮复核更新：宏路径 **122/122 自洽**；ICOLL 运行路径正确（PRIORITY 0x60+16×0x10=VBASE 0x160），注释/COUNT 为 128 向量变体残留；APBX_CHn 公式整体偏移 0xC0（高置信）、APBX_CTRL1 union 为 APBH 模板复制；7 处生成宏错配 0 引用。风险按高/中/低重分级见 §8.3「寄存器第二轮复核」与 C43–C46。
- **J** `up_isr` 直比 `HW_IRQ_*` 的结构性成立条件（VBASE.TABLE_ADDRESS=0 且 VECTOR_PITCH=DEFAULT_BY4，IRQVECTOR 从 bit2 起）已写入 §0-1/§2.3/§8.3-40。
- **K** 状态栏刷新次数应为 **24×86=2,064** 次（`stmp_lcdif.c:397-399`），草稿「25×86=2,150」为误；并据此新增「窗口 25 行 vs 数据 24 行」疑点 C30。
- **L** 寄存器草稿「`PRIORITYn_COUNT=128` 会覆盖 VBASE」表述不准确：宏实为 `COUNT=16`（`regsicoll.h:506`），128/0x120 只出现在生成注释（`:472`）；第二轮进一步确认 0x60+16×0x10=0x160 与 VBASE 精确衔接，运行路径正确（降级为 C45 维护性）。
- **M** 按第二轮草稿更新寄存器结论：APBX_CHn 公式偏移 0xC0（C43，高，休眠）、APBX_CTRL1 union 错位（C44，中，休眠）、ICOLL 注释/count 残留（C45，低）、7 处生成宏错配（C46，低，0 引用）；新增正面结论 122/122 宏路径自洽与 DACVOLUME 保留位为 0；§6 待验证 8–12 与 OP-LIB-01..05 已同步重写。

---

## 9. 与基线、前后批次的衔接

- **承接批次 1**：`osloader-core.md` 移交的 4 条线索已在本批闭环：①`msc_disk.c` 固定缓冲（INQUIRY/MscSetCmd/binBuf）确认为 C1/C2/C4；②`FTL_up.c` 扇区编号与 swap 重叠（批次 1 §6-3）确认为 C48；③`mtd_up.c` bounce 拷贝与 ECC 处理确认为 C5/C6/C9（`MTD_PageBuffer` 路径 `mtd_up.c:339-344`）；④`Component3rd/tinyusb` MSC 缓冲落点确认为 C4/C10（`_mscd_buf=2048` 与 FTL 页大小一致）。
- **与基线**：本批模块静态 RAM（GPMI/MTD/FTL/USB/显示/键盘，§3）均落在基线 `.bss 391,212 B` 内；ROM 驱动力全部位于基线 `rom.elf text 90,873 B`。基线 92.3% SRAM 占用意味着任何新增静态缓冲都必须先回收（优先 P6 的 3.2 KB REGFrame 闲置）。display/tick/键盘类结论需 EmuGII 实测（`audit/00-baseline.md` ENV-05/ENV-06：无真机、模拟器 LCDIF 有本地 +4 行改动，显示时序结论须注明偏差）。
- **给批次 3–6 的验证点**：
  1. **批次 3（System 内核/RTOS 适配）**：本批 C39/C42/C52 的移植层证据（`vectors.c`/`portmacro.h`/`Scheduler/tasks.c`）与 System 侧 `System/kernel/scheduler/freertos` 副本对照，确认 8 B 栈对齐补丁与异常 ±4 约定是否在两套 RTOS 中一致。
  2. **批次 4（图形/UI）**：C24/C25/C27/C30 的上层表现（刷新撕裂、右缘像素、状态栏窗口）可通过 UI 帧对比与模拟器截屏回归；OP-DRV-01/02 的收益需先有 UI 刷新计数。
  3. **批次 5（文件系统/应用胶水）**：C50 的 swap/数据区边界需与 `SystemFs`/FatFs 的 FTL 扇区假设对齐；C10 的 MSC 数据完整性需与系统侧文件系统写回策略联合验证。
  4. **批次 6（构建/打包/验证链）**：M6 的 tinyusb 归档/未编译目录与 `OSLoader/CMakeLists.txt` 链接顺序；可把 §8.3 的抽检命令固化为静态断言脚本（OP-LIB-01/03/04）。
- **建议回填 `audit/coverage.md`**：批次 2 状态改为「已完成（2026-11-27）」；T2 行数由 157/118,163 修正为 **158/118,183** 并注明 `Component3rd/CMakeLists.txt` 20 行；本报告作为批次 2 产出 `audit/modules/osloader-drivers.md`。
