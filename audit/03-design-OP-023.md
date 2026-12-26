# OP-023：定时器守护任务非阻塞投递（LLIRQ 队列满时不再阻塞 Tmr Svc）

- 分支：`opt/op-023-timer-daemon`（从 `34b2fb1` 切出，工作树 `D:/github/HP39GLL/wt/op023`）
- 固件 commit：`76e8d22` "llapi: drop timer IRQ when the queue is full instead of blocking (OP-023)"（2 文件 **+11/−2**）
- 文档 commit：本文件（hash 见 `git log -1 -- audit/03-design-OP-023.md`）
- 风险级别：低（只在 `LLIRQ_Queue` 已满时改变投递行为；被丢弃的是周期性 tick，新增 `IRQFul` 计数使其可观测）
- 基线：`34b2fb1`；改动只涉及 `OSLoader/LowLevelAPI/llapi.c` 与 `OSLoader/start.c`，未触碰 `Libs/`、guest 固件（`ExistOS.sys` 字节一致）、显示/UI 行为。
- 证据目录（仓外、不提交）：`D:/github/HP39GLL/out/op023/`（`fix.patch`、`A2/`、`B2/`、构建配置与编译日志）、`D:/github/HP39GLL/out/emu02/runs/{op-023-tempA,op-023-tempB,op-023-emu02}/`、`D:/github/HP39GLL/out/emu03/runs/op-023-emu03/`。

## 1. 动机（问题定义）

`tickTimer()` 是 FreeRTOS 软件定时器回调（`llapi.c:149`），由定时器服务任务 Tmr Svc 串行执行；
Tmr Svc 的优先级是 `configTIMER_TASK_PRIORITY = configMAX_PRIORITIES - 1 = 9`
（`OSLoader/Config/FreeRTOSConfig.h:65,76`，`configMAX_PRIORITIES = 10`），即本系统最高优先级任务。
改前它在 `llapi.c:158`（基线 `34b2fb1` 行号）用

```
xQueueSend(LLIRQ_Queue, &curIRQ, portMAX_DELAY);
```

把 `LL_IRQ_TIMER` 投递给 guest 中断队列。队列容量为 32（`llapi.c:316`
`LLIRQ_Queue = xQueueCreate(32, sizeof(LLIRQ_Info_t));`），消费者是 `LLIRQ_task`
（`start.c:1154`，`xTaskCreate(LLIRQ_task, "LLIRQ Svc", …, configMAX_PRIORITIES - 6, …)`，优先级 4）。

于是只要队列满（= 已有 32 个 pending IRQ、消费者落后），Tmr Svc 就**阻塞在定时器回调里**：

1. FreeRTOS 的软件定时器回调在服务任务里串行执行。回调不返回，后续所有软件定时器到期事件都
   只能排在 `configTIMER_QUEUE_LENGTH = 4` 的定时器命令队列后（`FreeRTOSConfig.h:77`），
   系统级定时器随之全面停摆，延迟无上界；`Tmr Svc` 被阻塞期间也不响应 `xTimer*` 命令。
2. 若消费者本身停转或被长期抢占（本项用 TEMP 探针 suspend 消费者人为复现，§3.2），停摆即变成
   永久：`g_tick_gen_cnt` 冻结，tick 不再产生。

审计记录见 `audit/02-summary.md:142`。目标很明确：**Tmr Svc 永远不在 IRQ 投递上阻塞**。
队列满时丢弃本次周期 tick（满队列已意味着至少 32 个 pending tick，再排一个没有收益），并计数。

## 2. 修复（修改）

### 2.1 修改清单（最终行号，2 文件 +11/−2）

| 文件:行 | 改前 | 改后 |
|---|---|---|
| `llapi.c:144` | （无） | 在 `#if OP039_ENABLE` 观测块（`llapi.c:140-147`）内新增 `volatile uint32_t g_llirq_overflow_cnt = 0;` |
| `llapi.c:157-167` | `xQueueSend(LLIRQ_Queue, &curIRQ, portMAX_DELAY);`（基线 :158） | `if (xQueueSend(LLIRQ_Queue, &curIRQ, 0) != pdTRUE) {` 计数 `g_llirq_overflow_cnt++` `}`；带 3 行注释说明「满队列已 ≥32 pending，阻塞会连 Tmr Svc 一起停摆」 |
| `start.c:95` | （无） | 在 `#if OP039_ENABLE` extern 块（`start.c:90-101`）内新增 `extern volatile uint32_t g_llirq_overflow_cnt;` |
| `start.c:1010` | `printf("Queue Stats: … TickGen:%lu TickSkip:%lu\n", …);` | 格式串追加 `" IRQFul:%lu"` 并追加实参 `g_llirq_overflow_cnt` |

`OP039_ENABLE` 默认即为 1（`FreeRTOSConfig.h:45-46`），因此计数与统计行在本构建中生效。
未被本项改动：`LLIRQ_Queue` 容量与任务优先级、`LLIRQ_task` 消费路径、
`g_llirq_reset_drop`/`xQueueReset` 路径（`llapi.c:299-303`）、`Libs/` 预编译库、构建/链接脚本。

### 2.2 语义

- `xQueueSend(..., 0)`：队列满时立即返回 `errQUEUE_FULL`，调用者不进入阻塞态，
  因此 Tmr Svc 的这次回调按时返回，后续软件定时器继续被调度。
- 被接受的 IRQ 顺序不变（仍是 FIFO，未使用 `xQueueSendToFront`）；丢弃只发生在「已积压 ≥32」时。
  guest 恢复消费后从队列里既有 pending IRQ 继续；tick 是周期事件，下一个 tick 自然续上，
  不会越序或重复投递。
- 计数语义：`TickGen`（回调次数）= 成功入队次数 + `IRQFul`（满丢弃）+ `TickSkip`（`vm_enable_irq==0` 未投递）。
  本项后三个计数器仍各自单调递增，可区分「guest 消费落后」与「guest 未启用 IRQ」。

## 3. 证据（本会话实测）

### 3.1 clean build A/B

同一容器、同一工具链（`arm-none-eabi-gcc 10.3`，Ninja，`SOURCE_DATE_EPOCH=1700000000`，
`rm -rf build` 后全量重建）：

| 指标 | 基线 `34b2fb1` | 本项 `76e8d22` | 差 |
|---|---:|---:|---:|
| 编译 warning / error | 9 / 0 | 9 / 0 | 无新增 |
| `build/System/ExistOS.sys` | 4,658,528 B | 4,658,528 B | **0（字节一致）** |
| sys sha256 | `dc686f5c76c649241e1b26cb605c7d1a4681d3f9c24e29f773fe9ccebe19ff2e` | 同左 | 不变 |
| `build/OSLoader/rom.bin` | 97,008 B | 97,052 B | **+44 B** |
| rom sha256 | `a344cebb9a1c0e052676a0b8b6802617bc1fb2d3cd185b3f25a07f32b0ba19e8` | `ea05abbd0edebd72f2345876b61b2fd5279bf8db310386a64117e60e5c1e7644` | 变化 |
| `sys.elf` size 行 text/data/bss/dec | 4,653,987 / 4,532 / 28,896 / 4,687,415 | 同左 | 0 |
| TEMP 探针字符串残留 | — | `strings build/OSLoader/rom.bin | grep -c 'TEMP-OP023'` = 0 | 无 |

`llapi.c` / `start.c` 链接进 OSLoader（`rom.bin`），guest 固件 `System/ExistOS.sys` 不在改动链上，
所以 sys 字节一致；rom +44 B 是计数器变量、`IRQFul` 格式串与一条分支/比较的净增量。
warning 9 条全部是基线既有的 `Libs/src/khicas/gausspol.h:293` `-Wregister` 一类，本项未新增。

### 3.2 TEMP 注入 A/B（探针代码不提交，构建后已回退）

为制造并证明「队列满 + 消费者停转」这一最坏条件，用**不提交**的临时构建注入两处探针：

1. `LLIRQ_task` 处理完 50 个 IRQ 后 `vTaskSuspend(NULL)`（模拟 guest/消费者停转，队列不再被排空）；
2. 一个低优先级探针任务每 2 s 打印 `uxQueueMessagesWaiting(LLIRQ_Queue)` 与
   `g_tick_gen_cnt` / `g_tick_skip_cnt`（B 侧再加 `g_llirq_overflow_cnt`）。

A = 基线 `34b2fb1` 源码 + 探针，B = `76e8d22` + 同一探针；两边各跑 100 s EMU-02
（`--skip-build`，显式指定归档 rom/sys）。串口观测：

| 观测 | A：基线 + 探针 | B：本项 + 探针 |
|---|---|---|
| 消费者状态 | 处理 50 个 IRQ 后 suspend | 同左 |
| 队列深度（探针） | **32（满）** | **32（满）** |
| `TickGen` 首/末次探针 | **83 → 83（冻结）** | **121 → 326（+205）** |
| `IRQFul` | 无该计数 | **39 → 244（+205）** |
| loader `Queue Stats` 行 | `IRQMax:33 IRQResetDrop:0 TickGen:83 TickSkip:0` | `IRQMax:32 IRQResetDrop:0 TickGen:226 TickSkip:0 IRQFul:144` |
| EMU-02 门禁 | PASS | PASS |

A 侧 `TEMP-OP023: suspend LLIRQ_task after 50 IRQs` 之后 `TickGen` 冻在 83：Tmr Svc 永久停在
`portMAX_DELAY`，所有软件定时器停摆；B 侧在同样队列满（深度 32）且消费者停转的条件下，
`TickGen` 仍增长 205，且 `IRQFul` 同步增长 205（1:1 丢弃），证明 daemon 不再阻塞、丢弃策略生效。
注：探针/`vBatteryMon` 打印受串口与任务调度挤压而稀疏，表中是累计采样值，单调性即可证明；
运行 tag 为 `op-023-tempA` / `op-023-tempB`（100 s，PASS）。

### 3.3 真实启动路径（未注入）

干净提交树上跑官方 EMU-02 全链路（qemu 10.1.5，`--skip-build`，90 s）：

| tag | head / dirty | 结果 |
|---|---|---|
| **`op-023-emu02`** | `76e8d22` / **False** | **PASS**：serial_lines=117，Booting...=2，System Booting...=1，SYSTEM STATUS=1，Virtual Memory Enable.=1，panic/timeout/psense/noSystem/interrupted 全 0 |

真实启动负载就足以把队列打满并触发丢弃，串口 `serial.log:114`：

```
Queue Stats: SWI MaxDepth:1 Drops:0 IO_Timeouts:0 GPMIWaitTO:0 IRQMax:32 IRQResetDrop:0 TickGen:231 TickSkip:0 IRQFul:24
```

即未注入 TEMP 的正常启动里，`IRQMax` 到达容量上限 32、24 个 tick 因满被丢，且无 panic/超时，
说明丢弃路径在真实路径中确实被覆盖，并且没有破坏启动。

### 3.4 画面门禁 EMU-03

| tag | head / dirty | 结果 |
|---|---|---|
| **`op-023-emu03`** | `76e8d22` / **False** | **PASS**：250 s，shots=2（t=200/230，动作 `f2@142`），576×1152；golden set `desktop2`，crop `22,190,553,409`，`max_ratio=0.005` |

两帧均 `match ratio=0.000000`（changed=0/116289），即画面与 golden 逐像素一致；markers 全 0
（Booting...=2，System Booting...=1，SYSTEM STATUS=2，Virtual Memory Enable.=1，panic/timeout/psense/noSystem/interrupted 全 0）。
本项只改 loader 的 IRQ 投递，未改变 guest 渲染与 UI 行为，与「sys 字节一致」互相印证。

## 4. 门禁（复现命令）

### 4.1 构建

```bash
export PATH=/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:$PATH
export SOURCE_DATE_EPOCH=1700000000
cd /d/github/HP39GLL/wt/op023
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release '-DCMAKE_EXE_LINKER_FLAGS=-Wl,-L,D:/github/HP39GLL/wt/op023/build/System'
cmake --build build 2>&1 | tail -20          # 期望 0 error / 9 warning
sha256sum build/System/ExistOS.sys build/OSLoader/rom.bin
# 期望 dc686f5c…ff2e（4,658,528 B）/ ea05abbd…7644（97,052 B）
```

`-DCMAKE_EXE_LINKER_FLAGS` 只补链接脚本搜索路径（沿用本仓库容器既有做法），不改仓库文件。

### 4.2 编码门禁

```bash
C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe Script/check_encoding.py
# 期望：encoding gate: OK (352 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)
```

### 4.3 EMU-02 全链路冒烟

```bash
cd /d/github/HP39GLL/wt/op023
C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe \
  verification/emugii_gate.py --repo D:/github/HP39GLL/wt/op023 --skip-build \
  --tag op-023-emu02 --seconds 90 --out-root D:/github/HP39GLL/out/emu02/runs
# 期望 verdict=PASS, git_dirty=false, panic/timeout/psense/noSystem/interrupted=0
```

### 4.4 EMU-03 画面门禁（干净树上执行，故 dirty=False）

```bash
cd /d/github/HP39GLL/wt/op023
C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe \
  verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op023 --tag op-023-emu03 \
  --seconds 250 --qmp-port 43442 --out-root D:/github/HP39GLL/out/emu03/runs \
  --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop 22,190,553,409
# 期望 golden set=desktop2 ok=True frames=2，两帧 ratio=0.0000；markers 全 0
```

golden 集与 crop 取自 `verification/golden/manifest.json`（`desktop2` 记录
`--golden-set desktop2 --diff-crop 22,190,553,409`）；`--qmp-port 43442` 是本 OP 专属端口。

## 5. 残余风险与后续

1. **丢弃策略的语义边界**：队列满时 tick 被丢，意味着积压期间 guest 看到的定时器中断被合并；
   这是「消费者落后于 32 个 pending IRQ」时的既定取舍。若后续实测显示丢 tick 影响 guest 时间片
   或定时精度，正确方向是加大 `LLIRQ_Queue` 深度或让 `LLIRQ_task` 更快排空，**不能**把
   `portMAX_DELAY` 阻塞语义加回 Tmr Svc（否则回到本 bug）。
2. **只覆盖 Tmr Svc 上下文**：`llapi.c:201` `LLIO_NotifySerialRxAvailable()`（调用点
   `start.c:671` `tud_cdc_rx_cb`）与 `llapi.c:210` `LLIO_NotifySerialTxAvailable()`（树内无调用点，
   仅 `llapi.h:59` 声明）仍用 `portMAX_DELAY`。它们不在定时器服务任务里，队列满时阻塞的是
   USB CDC 回调所在任务，属既有行为；不在本 OP 最小改动范围内，记录待后续按需评估。
3. **计数可见性依赖观测开关**：`IRQFul` 只在 `OP039_ENABLE=1`（默认）时编译与打印；关闭该开关后
   丢弃仍然发生但不可见，投递行为不变。若需要长期诊断，可在非 OP039 构建也保留该计数（本项未做，
   保持最小改动）。
4. **未做真机验证**：EMU-02/EMU-03 已 PASS，真机串口与长时间负载下 `IRQFul`/`TickGen` 的复核
   留给 device 阶段（由 Lead 汇总，本工作树不改 `audit/09-device-pending.md`）。
5. **回滚**：代码回滚 `git revert 76e8d22`（或整支回退 `git reset --hard 34b2fb1`）；
   文档提交单独 revert 本文件即可。
