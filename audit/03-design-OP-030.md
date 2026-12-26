# OP-030：USB DCD/CDC 健壮性（拔出检测/EP0 忙等/CDC 768 B/DeviceAddr）

- **分支**：`opt/op-030-usb-dcd`（基线 `76bb3be`）
- **固件 commit**：`54598da`（3 文件，+36/−21）；**文档 commit**：见 `git log --oneline -- audit/03-design-OP030.md`
- **风险级别**：中。改动集中在 USB DCD/CDC 关键路径，但全部为有界化、边界检查与顺序修正；不重写 TinyUSB 栈、不改 FIFO 配置、不改 System 镜像。
- **基线 hash**：`76bb3be`
- **证据目录**：`D:/github/HP39GLL/out/op030/`
- **工具链/环境**：`arm-none-eabi-gcc 10.3.1`；`CMake 3.31.6 + Ninja`；`SOURCE_DATE_EPOCH=1700000000`；`EmuGII c1d2400 / QEMU 10.1.5`（见 `verification/emulator-lock.json`）。

## 1. 问题定义

### 1.1 四处静态缺陷（基线 `76bb3be`）

| 编号 | 缺陷 | 基线证据（file:line） | 后果 |
| :--- | :--- | :--- | :--- |
| A | DCD 拔出不上报 | `OSLoader/drivers/stmp_usbdcd.c:412-420` 整段被注释（原文 `TODO disconnection does not generate interrupt !!!!!!`）；`:492` 已使能 `INTR_PORT_CHANGE` | 主机拔出后 DCD 永不产生 `DCD_EVENT_UNPLUGGED`；`usbd.c:979-1019` 不清 connected/addressed/cfg，`usbd.c:470-477` 的 `tud_umount_cb` 不执行；CDC 继续向已断开的端点写 |
| B | EP0 SETUP 锁存忙等无界 | `stmp_usbdcd.c:595-607`：`while (ENDPTSETUPSTAT & 1)` 以 3 s 为超时，超时后 `printf("USB TIME OUT!!\n")` | 控制器异常时 `tud_task()` 最长阻塞 3 s，USB 服务完全停摆；且带调试打印残留 |
| C | CDC 768 B 单次写 + 1 B 环越界 | `OSLoader/start.c:862-863` 单次 `tud_cdc_write(vramBuf, 256 * 3)` 且不检查返回值；`CFG_TUD_CDC_TX_BUFSIZE=512`（`OSLoader/Config/tusb_config.h:96-113`；`cdc_device.c:163-175,208-211` 只写 FIFO 剩余量）→ 静默丢 256 B。`start.c:1099` 长度 `SYS_LOG_BUFSIZE - log_j + 1`；`stub.c:184` `if (log_i > SYS_LOG_BUFSIZE)` | 截屏传输静默截断/错帧；`log_buf[512]` 越界写 1 B（两处各 1 B） |
| D | DeviceAddr 设置时序 | `stmp_usbdcd.c:511-517`：先 `dcd_edpt_xfer()` prime EP0 IN status，后写 `DEVICEADDR` | `USBADRA`（bit24）暂存地址，EP0 IN 状态阶段被 ACK 后硬件才装载；基线可能在 ACK 之后才写，导致地址装载晚一拍/丢失（外部参考：i.MX93 RM `USBADRA` 字段，https://www.nxp.com.cn/docs/en/reference-manual/IMX93RM.pdf ） |

- 路径说明：任务描述中的 `System/third_party/tinyusb/src/device/cdc_device.c` 为旧路径；本仓库实际路径为 `OSLoader/Component3rd/tinyusb/class/cdc/cdc_device.c`（TinyUSB 0.7.0，`tusb_option.h:30-33`）。
- 缺陷 C 含 768 B 边界与 1 B 越界两部分：二者都在同一条 USB CDC 日志/截屏通道（`TaskUSBLog` 与截屏线程），任务将其列在同一缺陷下，本项一并修正（共 3 处，均为 ±1 行）。

## 2. 最小修改

### 2.1 方案

- **A 拔出检测**：在 `dcd_int_handler` 增加 `INTR_PORT_CHANGE` 分支：读 `PORTSC1`，用读值或 CSC 位写回（RMW）以确认 CSC（W1C），若 `CCS=0` 则调用 `dcd_event_bus_signal(rhport, DCD_EVENT_UNPLUGGED, true)`。与既有的 bus reset/suspend 事件同走 ISR 入队路径。
- **B EP0 有界等待**：等待改为 `portBoardGetTime_us()` 起点的 1000 µs 有界循环，超时 `break` 后继续原流程；删除 `printf`。
- **C CDC 边界**：768 B 帧改为分块写，直到写完或连续 100 次零进展；每块写后 flush，零进展时 `vTaskDelay(2 ms)` 让出。日志环两处下标/长度修正，消除 1 B 越界写。
- **D 地址时序**：`dcd_set_address` 先写 `DEVICEADDR = (dev_addr << 25) | TU_BIT(24)`（USBADRA 暂存），再 prime EP0 IN 状态阶段。

### 2.2 修改点（基线行号 → 现行为）

| 文件 | 基线 | 改为 |
| :--- | :--- | :--- |
| `OSLoader/drivers/stmp_usbdcd.c` | `:76-82` 枚举无 CSC 位 | `:77` 新增 `PORTSC1_CONNECT_STATUS_CHANGE = TU_BIT(1)` |
| 同上 | `:412-420` 整段注释 TODO | `:413-421` `INTR_PORT_CHANGE` → 读 `PORTSC1`、RMW ack CSC、`CCS=0` 时发 `DCD_EVENT_UNPLUGGED` |
| 同上 | `:511-517` 先 prime EP0 IN status 后写 `DEVICEADDR` | `:512-523` 先 stage `DEVICEADDR`，再 prime status |
| 同上 | `:595-607` 3 s 忙等 + `printf` | `:601-611` 1000 µs 有界等待，超时 `break`；无 `printf` |
| `OSLoader/start.c` | `:862-863` 单次 768 B 写 | `:862-874` 分块写 + flush + 100 次零进展上限 |
| `OSLoader/start.c` | `:1099` 长度 `SYS_LOG_BUFSIZE - log_j + 1` | `:1110` 长度 `SYS_LOG_BUFSIZE - log_j`（不越界） |
| `OSLoader/stub.c` | `:184` `if (log_i > SYS_LOG_BUFSIZE)` | `:184` `if (log_i >= SYS_LOG_BUFSIZE)` |

### 2.3 明确保留未改

- TinyUSB 0.7.0 栈与 `cdc_device.c` 未改（不扩 FIFO，避免 RAM 增加）；`usbd.c`/事件队列/OSAL 未改，UNPLUGGED 复用既有 `dcd_event_bus_signal → osal_queue_send` 路径。
- `bus_reset`（`stmp_usbdcd.c:291-326`）中 prime/flush 的既有自旋等待未改（本项四处缺陷之外，但见 §4 残余）。
- `DEVICEADDR` 未在 `bus_reset` 清除：外部 RM 说明 USB 控制器复位后 `DEVICEADDR` 回默认 0，故未加代码；留真机复核（§6）。
- 既有日志文本、`uart_putc` 路径、System 侧代码未改。

### 2.4 选择理由

- **有界等待而非删除等待**：保留 SETUP lockout 语义，正常路径行为不变，仅异常时不再阻塞 3 s。
- **分块写而非扩大 TX FIFO**：512 B 是 RAM 约束下的配置；768 B 帧分块发送即可，不增加静态 RAM。
- **RMW ack CSC 而非只写 CSC 位**：`PORTSC1` 含 host-mode RW 位（PP/FPR/SUSP 等），只写 CSC 会把其他 RW 位写 0，可能误清端口电源/挂起位；写回读值或 CSC 最安全。
- **顺序修正而非加延时**：按 USBADRA 语义先 stage 地址即可，不引入 delay，不影响枚举时序。

## 3. 实测数据（A/B 同构建参数；证据在 `D:/github/HP39GLL/out/op030/`）

### 3.1 构建（HEAD `54598da`，工作树干净）

- 配置/构建 rc=0，**0 error / 9 warning**；9 条全部为基线既有的 `warning: ISO C++17 does not allow register storage class specifier [-Wregister]`（与基线逐条一致，无新增）。

| 产物/指标 | BASE `76bb3be` | HEAD `54598da` | Δ |
| :--- | ---: | ---: | ---: |
| `rom.elf` text | 96,288 | 96,352 | +64 B |
| `rom.elf` data | 2,116 | 2,116 | 0 |
| `rom.elf` bss | 385,716 | 385,652 | −64 B |
| `rom.elf` dec | 484,120 | 484,120 | 0 |
| `rom.bin` 字节 | 98,404 | 98,468 | +64 B（+0.065%） |
| `rom.bin` sha256 | `67048fbd…` | `06907aad…` | 变更 |
| `sys.elf` text/data/bss | 4,654,067 / 4,532 / 28,896 | 同左 | 0 |
| `ExistOS.sys` 字节/sha256 | 4,658,608 / `71568c1a…` | 同左 | 0 |

- `rom.elf` sha256：`4246e3d6…` → `84edf5d8…`；完整值见 `out/op030/fix2-build.log` 与本节末尾产物清单。
- **System 镜像零变化**：`sys.elf`（sha256 `96fdd93e…`，text 4,654,067 / data 4,532 / bss 28,896 / dec 4,687,495）与 `ExistOS.sys`（4,658,608 B，sha256 `71568c1a…`）均与基线字节一致，即本次固件改动只进 ROM；EMU 门禁注入的 `ExistOS.sys` 与基线完全相同，A/B 差异只来自 `rom.bin`，双轨隔离成立。
- 产物：`out/op030/{fix2-configure.log,fix2-build.log}`，基线产物 `out/op030/base/{rom.bin,ExistOS.sys,sys.elf}`。

### 3.2 静态计数 A/B（`git grep -F`，BASE `76bb3be` / HEAD `54598da`）

| 指标 | BASE | HEAD |
| :--- | ---: | ---: |
| `stmp_usbdcd.c` 中 `portBoardGetTime_s` | 2 | 0 |
| `stmp_usbdcd.c` 中 `portBoardGetTime_us` | 0 | 2 |
| `USB TIME OUT` 调试打印 | 1 | 0 |
| 活跃的 `DCD_EVENT_UNPLUGGED` 发送点 | 0 | 1 |
| `start.c` 单次 `tud_cdc_write(vramBuf, 256 * 3)` | 1 | 0 |
| `start.c` 日志长度 `+ 1` 越界写法 | 1 | 0 |
| `stub.c` `log_i > SYS_LOG_BUFSIZE` | 1 | 0 |
| `stub.c` `log_i >= SYS_LOG_BUFSIZE` | 0 | 1 |

注：基线中 `DCD_EVENT_UNPLUGGED` 字符串出现 1 次但在注释块内；静态计数只作辅助证据，以 `git diff 76bb3be..54598da` 的 hunk 为准。

### 3.3 EMU-02（90 s，tag `op030-emu02`，head=`54598da` dirty=False）

命令：`"$PY" verification/emugii_gate.py --tag op030-emu02 --skip-build --seconds 90`

| 指标 | BASE（`op030-base-emu02`） | HEAD（`op030-emu02`） |
| :--- | ---: | ---: |
| `serial_lines` | 98 | 97 |
| `stderr_bytes`（QEMU 噪声，非固件指标） | 41,716 | 41,856 |
| `Booting...` / `System Booting...` | 2 / 1 | 2 / 1 |
| `SYSTEM STATUS` / `Virtual Memory Enable.` | 1 / 1 | 1 / 1 |
| 5 项错误标记（panic/timeout/psense/noSystem/interrupted） | 0 | 0 |
| verdict / exit_code | PASS / 0 | PASS / 0 |

- 两侧注入的 `sys_sha256=71568c1a…`、`image_sha256=7ef51617…` 相同，差异只在 `rom.bin`；串口行数 97/98 属 boot 日志时序噪声（基线自身重复运行亦抖动 ±1~2 行）。
- 产物：`D:/github/HP39GLL/wt/out/emu02/runs/op030-emu02/{result.json,serial.log,flash-injected.bin}`；基线产物同名目录 `op030-base-emu02`。

### 3.4 EMU-03 视觉门禁（285 s，tag `op030-emu03`，head=`54598da` dirty=False）

命令：`"$PY" verification/emu03_visual.py --tag op030-emu03 --seconds 285 --schedule f2@142,200,230,260 --golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600 --qmp-port 43452`

| 指标 | BASE（`op030-base-emu03`） | HEAD（`op030-emu03`） |
| :--- | ---: | ---: |
| `serial_lines` | 115 | 115 |
| shots / distinct_frames | 3 / 3 | 3 / 3 |
| 注入动作 | 1（F2 格式化） | 1（F2 格式化） |
| golden `desktop2`（crop 22,190,553,409） | ok，3 帧 ratio 0.0000 | ok，3 帧 ratio 0.0000（changed 0 / 116,289 px） |
| 启动/错误标记 | 4 项正常 / 5 项错误 0 | 同左 |
| verdict / exit_code | PASS / 0 | PASS / 0 |

- 产物：`D:/github/HP39GLL/wt/out/emu03/runs/op030-emu03/{result.json,serial.log,shot-200/230/260.png,flash-injected.bin}`；基线产物同名目录 `op030-base-emu03`。
- 基线门禁在源码已含本项修改、但构建产物仍为基线 `rom.bin`/`ExistOS.sys` 的状态下运行（`result.json` 记录 `head=76bb3be dirty=True`），注入镜像 sha 与产物 sha 已核对；HEAD 门禁在干净提交 `54598da` 上运行（`dirty=False`）。

### 3.5 证据边界（必须如实说明）

- EMU/EmuGII 的 stmp3770 模型对 USB **主机侧行为**覆盖有限：可覆盖启动枚举、串口/CDC 输出与渲染路径，但**不能**注入真实主机拔出、SET_ADDRESS 时序竞争、EP0 异常、主机侧 768 B 大包读取时序。
- 因此已证：编译零新增 warning、静态计数、启动/串口/渲染无回归。
- 未证（留真机，见 §6）：`INTR_PORT_CHANGE` 实际触发与 `tud_umount` 回调、重枚举后地址装载、EP0 卡死时的 1 ms 上限、768 B 帧在真实主机上的完整性。
- QEMU `stderr_bytes` 有 ±KB 抖动，不作为固件指标。

## 4. 风险与残余

1. **EP0 1 ms 上限**：若极端慢的控制器 SETUP 消费 >1 ms，等待会提前结束，最坏丢失一次 SETUP（真机异常场景需验证）；正常 USB FS 事务远小于 1 ms。
2. **PORTSC1 RMW**：CSC=1 写回时会同时清除读回为 1 的 PEC/OCC（本驱动未使能其独立中断，无功能影响）；若两次插拔在 ISR 读-写之间发生，理论上可能合并为一次事件（W1C 固有竞态）。
3. **UNPLUGGED 在 ISR 中入队**：与既有 bus reset/suspend 路径一致，不阻塞；usbd 任务处理积压事件时可能晚一个 tick。
4. **CDC 分块写**：100 次零进展上限使主机完全停读时丢弃该帧（基线是静默截断），两者都不阻塞系统；长时间停读会丢图像帧但不影响日志/系统。
5. **System 镜像不变**：USB CDC 日志/截屏在 loader 侧，本次修复不进 `ExistOS.sys`；若 System 侧存在同类调用需另评估。
6. **未覆盖**：`usb_service.c` 的 tUSB 任务调度、MSC 路径未改（本项不涉及）；`bus_reset` 中既有自旋等待未动。

## 5. 回滚

```
git revert 54598da                 # 固件（3 文件）
git revert <本文档 commit>         # 文档
```

回滚后按 §3.1 重建可恢复基线 `rom.bin`（sha256 `67048fbd…`，98,404 B）与 `ExistOS.sys`（sha256 `71568c1a…`）。本项无 NAND/OTP/引导区/模拟器改动。

## 6. 真机建议（供 Lead 统一编号，建议 D-44 起）

1. **插入/拔出循环 ≥20 次**：确认 `INTR_PORT_CHANGE` 路径被触发（可用既有 USB 状态串口行观察，或临时加一次性计数并在验证后移除），拔出后 `tud_umount` 生效、无 USB 相关崩溃/挂起。
2. **重枚举与地址**：枚举后主机侧确认 SET_ADDRESS 成功、后续控制/批量传输正常；若出现地址不响应，重点核对 `dcd_set_address` 顺序与 USBADRA 装载。
3. **EP0 异常**：人为制造 SETUP 卡死（如调试暂停内核后恢复），确认等待有界、串口不再出现 `USB TIME OUT!!`、系统可继续运行。
4. **大包 CDC**：主机侧连续读取 768 B/帧截屏数据（或大数据量日志），校验帧完整（无 256 B 丢失）；主机暂停读取时设备端不阻塞、恢复后继续。
5. **日志环边界**：长时间高频日志使 `log_i/log_j` 跨过 512 回绕点，确认无越界写导致的异常（可对照 map 中 `log_buf` 前后变量）。
6. **回归**：正常启动/运行/文件系统/按键/显示与基线一致（EMU 已覆盖启动与桌面，真机覆盖外设）。
