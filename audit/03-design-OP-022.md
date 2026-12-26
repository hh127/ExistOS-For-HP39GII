# OP-022：tick 精度校准（reload 按 32.768 kHz 四舍五入 + 实测标定）

- 分支：`opt/op-022-tick-calib`（从 `3e197bc` = batch-2（OP-023/020/014/016）合并点切出）
- 固件 commit：`4ff7c28` "op022: calibrate the 1 kHz tick reload to the 32.768 kHz XTAL"（1 文件 **+19/−1**）
- 文档 commit：本文件（hash 见 `git log -1 -- audit/03-design-OP-0022.md`）
- 风险级别：低（单点常量修正；不动时基架构、中断路径、调度器、寄存器初始化顺序；唯一外部假设见 §2.2，真机待 D-33）
- 基线：`build-125-opt` @ `3e197bc`；改动只涉及 `OSLoader/drivers/timer/stmp_timer.c`，未触碰 `Libs/`。
- 证据目录（仓外、不提交）：`D:/github/HP39GLL/wt/out/op022/`（`ab-build.sh`、`build-baseline.log`、`build-final.log`、`sha-baseline.txt`、`sha-final.txt`、`size-baseline.txt`、`size-final.txt`、`op022-fix.patch`、`commit-msg.txt`）；EMU-02 `D:/github/HP39GLL/wt/out/emu02/runs/op022-emu02-{baseline,final3}/`；EMU-03 `D:/github/HP39GLL/wt/out/emu03/runs/op022-emu03-final/`。

## 1. 问题定义

### 1.1 现象与目标

`audit/02-summary.md:141`（OP-022）与 `audit/modules/osloader-drivers.md:19,184` 记录：系统时基名义 1000 Hz，实测偏快 **+2.4%~+5.7%**（精确值待测），要求「reload 四舍五入 + 实测标定」，目标 <1%。本项只改 reload 换算与标定常量，不重排时基架构。

### 1.2 时基链路与源码证据（file:line）

tick 由 TIMROT 定时器 0 产生：`OSLoader/Scheduler/porting/port.c:199` `up_TimerSetup();` → `OSLoader/drivers/timer/timer_up.c:14-27` 的 `up_TimerSetup` → `:20` `portSetTimerPeriod(LFTimer, 1000000 / (LF_TimerFreq));`（`LF_TimerFreq = configTICK_RATE_HZ`，`:7`）→ `OSLoader/Config/FreeRTOSConfig.h:64` `#define configTICK_RATE_HZ ((TickType_t) 1000)`，即请求周期 **1000 us**。

TIMROT 时钟源：`OSLoader/drivers/timer/stmp_timer.c:43-44`（`portTimerInit`）把 timer0/1 的 `SELECT` 写成 `BV_TIMROT_TIMCTRLn_SELECT__32KHZ_XTAL`；该常量 = `0x8`（`OSLoader/HAL/Hardware/registers/regstimrot.h:455`，SELECT 表 `:447-459`）。`PRESCALE` 未写，即 `DIV_BY_1`（`regstimrot.h:431-434`）。32 kHz 时钟门控为 `CLKCTRL_XTAL.TIMROT_CLK32K_GATE`（`OSLoader/HAL/Hardware/registers/regsclkctrl.h:740-746`，位 26，复位默认使能）。

reload 写入路径：`stmp_timer.c:65-76` `portEnableTimer` 把 `timer0ReloadVal` 写进 `TIMCOUNT0.FIXED_COUNT`（低 16 位，`regstimrot.h:466-475`）再置 `RELOAD`/`UPDATE`；`timer0ReloadVal` 的唯一写者是 `portSetTimerPeriod`。改前（HEAD `3e197bc`，`stmp_timer.c:65-73`）：

```c
bool portSetTimerPeriod(int timer, unsigned int us)
{
        timer0ReloadVal = us/32;
        return true;
}
```

即 1000 us → `1000/32 = 31`。

### 1.3 误差推导：两个独立错误叠加

1. **时钟常数取错**：时钟实为 32.768 kHz XTAL（`regstimrot.h:455` 语义为 32 kHz 域 RTC 晶振；32.768 kHz 为 RTC 标准频率），而换算按 32 kHz 做，本身少算 2.4%。
2. **整数截断**：1000/32 截断为 31，而理想值是 `1000 us × 32.768 kHz = 32.768` 个时钟 → 再少算 3.1%。
3. **wrap 语义**（见 §2.2）：TIMROT 计数器是「计数值本身」语义，一个周期 = `FIXED_COUNT + 1` 个时钟。改前 FC=31 → **32 个时钟 = 976.5625 us → 1024.000 Hz → +2.4000%**；若错误地按 FC 个时钟算，31 个时钟 = 946.0449 us → 1057.03 Hz → **+5.7032%**。审计记录的 +2.4%~+5.7% 区间端点正好对应这两种假设；§3.3 实测落在 +2.4% 一侧，证明 `+1` 语义成立。

## 2. 修改（1 文件 +19/−1）

### 2.1 修改清单（最终行号）

| 文件:行 | 改前 | 改后 |
|---|---|---|
| `OSLoader/drivers/timer/stmp_timer.c:15-27` | （无） | 新增 `#define TIMROT_XTAL_HZ 32768u` + 11 行注释（时钟来源 = `portTimerInit` 选择的 32KHZ_XTAL、旧 `us/32` 的两个错误、wrap 语义出处、实测数字） |
| `stmp_timer.c:78-91` | `timer0ReloadVal = us/32;` | `uint32_t counts;`（`:82`）→ `counts = (uint32_t)(((uint64_t)us * TIMROT_XTAL_HZ + 500000u) / 1000000u);`（`:85`，四舍五入）→ `timer0ReloadVal = counts ? counts - 1u : 0u;`（`:87`，按 wrap 语义减 1） |

未改：`timer_up.c`（仍每 tick 请求 1000 us）、`FreeRTOSConfig.h`（`configTICK_RATE_HZ` 仍 1000）、`portTimerInit`/`portEnableTimer`/`portAckTimerIRQ`/ISR 路径、FreeRTOS 内核、`System/`、`Libs/`、任何构建/链接脚本。

### 2.2 关键语义：为什么是 `counts - 1`

模型证据取自 EmuGII checkout（`D:/tools/existos-dev/EmuGII`，非本仓，仅作 TIMROT 周期语义依据）：

- `src/hw/timer/stmp3770_timer.c:848-857`：policy = `PTIMER_POLICY_NO_COUNTER_ROUND_DOWN | TRIGGER_ONLY_ON_DECREMENT | WRAP_AFTER_ONE_PERIOD`，注释「Counter represents actual value (not value-1); Trigger only when decrementing to 0; Wrap after one period at 0 in periodic mode」。
- `ThirdParty/qemu/hw/core/ptimer.c:19` `#define DELTA_ADJUST 1`；`:95-99` 周期 wrap 时 `delta += delta_adjust`；`:173-191` tick 中 `delta_adjust = DELTA_ADJUST` 后 `s->delta = s->limit`；`include/hw/ptimer.h:67-69`「Periodic timer counter stays with "0" for a one period before wrapping around」；`ptimer_set_limit(limit, reload=1)` 置 `delta = limit`（`ptimer.c:398-407`）。
- 结论：稳态周期 = **(FIXED_COUNT + 1) 个 32 kHz 时钟**（上电后第一个周期例外 = FIXED_COUNT 个时钟，属一次性相位，不影响长期速率）。基线实测 976.5829 us 与 32 个时钟的 976.5625 us 相差 +0.0021%，进一步确认。

因此「周期 N 个时钟 → 写 FIXED_COUNT = N−1」。

### 2.3 标定取值与量化极限

理想 N = 1000 us × 32.768 kHz = 32.768 → 四舍五入 **33** → FC = 33 − 1 = **32**。周期 33 clocks = **1007.0801 us = 992.9697 Hz = −0.7030%**。

32.768 kHz 的量化步长 = 1 count = 30.5176 us（3.05%）：

| N（clocks） | FC | 周期 us | 频率 Hz | 误差（host） |
|---:|---:|---:|---:|---:|
| 31 | 30 | 946.0449 | 1057.030 | +5.7032% |
| **32** | **31（改前）** | **976.5625** | **1024.000** | **+2.4000%** |
| **33** | **32（改后）** | **1007.0801** | **992.9697** | **−0.7030%** |
| 34 | 33 | 1037.5977 | 963.765 | −3.6235% |

33 是单点常量能达到的最优（|−0.703%| < |+2.4%|），满足 <1% 目标；但整数分频无法再逼近 0，若要求 <0.1% 需在 ISR 中交替装载 32/33 计数（小数分频/抖动），属「重排时基架构」，超出本 OP 边界（§5.6）。另注意理想值 32.768 不是整数：**必须四舍五入**；若沿用截断（32）则 FC=31，与改前完全相同，等于没改。

### 2.4 为什么用 uint64 中间量

`us × 32768` 在 `us > 131072` 时溢出 32 位（接口接受任意 `unsigned int`），`uint64_t` 乘加后整除 1e6 安全；该函数仅在启动时调用一次（`timer_up.c:20`），soft-div 开销与栈占用可忽略。代价是 `rom.elf` text +40 B（§3.1）。

## 3. 证据（A/B 实测）

### 3.1 clean build A/B（SDE=1700000000，Ninja，arm-none-eabi-gcc 10.3）

| 项 | 基线 `3e197bc` | 改后 `4ff7c28` | Δ |
|---|---:|---:|---:|
| `build/System/ExistOS.sys` | 4,658,568 B | 4,658,568 B | **0**（逐字节不变） |
| `sys` sha256 | `fb8283af…63ccb7` | `fb8283af…63ccb7` | 0 |
| `build/OSLoader/rom.bin` | 97,308 B | **97,348 B** | **+40 B** |
| `rom.bin` sha256 | `fd2bb0fe…98d3b7` | `8769e28b…addd885e` | — |
| `rom.elf` text/data/bss | 95,192 / 2,116 / 386,812 | **95,232** / 2,116 / **386,772** | +40 / 0 / −40 |
| `rom.elf` dec | 484,120 | 484,120 | 0 |
| `sys.elf` text/data/bss | 4,654,027 / 4,532 / 28,896 | 同 | 0 |
| warning / error | **9 / 0** | **9 / 0** | =基线 |

`sys` 逐字节不变因为 `System/` 未改；`rom.bin` +40 B 全部来自 uint64 除法所需的 libgcc 辅助例程进入 loader，bss 相应 −40 B（`dec` 不变）。两次构建均 **0 error / 9 warning（=基线）**，日志 `out/op022/build-baseline.log`、`build-final.log`。

### 3.2 host 计算：reload 误差前/后

| 方案 | 换算 | FC | 周期 us | 误差 |
|---|---|---|---:|---:|
| 改前（按 FC 计，名义） | `1000/32 = 31` | 31 | 946.0449 | **+5.7032%** |
| 改前（含 wrap +1，实测语义） | 同上，N=32 | 31 | 976.5625 | **+2.4000%** |
| 改后（+1，四舍五入 32.768→33，N−1） | `round(1000×32768/1e6)−1 = 32` | 32 | 1007.0801 | **−0.7030%** |

### 3.3 EMU 实测：tick 周期（QEMU 时基可信度与局限）

**通道**：EmuGII 每秒向 stderr 输出 `EMU-PROFILE speed=… real_ns=… virt_ns=… timrot=<count>[<avg ns>]`（`D:/tools/existos-dev/EmuGII/src/hw/arm/stmp3770-board.c:1314-1403` 的 `stmp3770_profile_dump`；计数源 `src/include/hw/stmp3770_profile.h:16-63` 的 `EMU_PROF_TIMROT_TICK`，每次 TIMROT tick 原子自增）。因此**每窗 tick 周期 = `virt_ns / timrot`**，零固件探针。

**局限（必须与结论一起读）**：
- `virt_ns` 是 QEMU 虚拟时钟，不是真机晶振的计量；本项能证明的是「TIMROT 编程值在模型内产生的 tick 周期」，不能代替真机秒表标定（→ §6 D-33）。
- 但 TIMROT 与虚拟时钟同源，故周期比值在模型内是精确量；`speed = 0.998~1.000` 说明虚拟时间推进≈真实时间，排除了「虚拟机跑得太慢/太快」导致的假偏差。
- 取 87 个稳态窗口的中位数（丢弃启动前 2 窗，首窗含 tick 使能前的空窗）；窗口内 sd 约 1.7 us，说明统计稳定。

| 构建 | tag（git head / dirty） | 窗口 | tick 周期中位数 | 频率 | 相对 1000 Hz | mean ± sd | min / max |
|---|---|---:|---:|---:|---:|---:|---:|
| 基线 `3e197bc` | `op022-emu02-baseline`（`3e197bc` / false） | 89（稳态 87） | **976.5829 us** | **1023.979 Hz** | **+2.3979%** | 976.7254 ± 1.6694 us | 974.787 / 990.808 us |
| 改后 `4ff7c28` | `op022-emu02-final3`（`4ff7c28` / false） | 89（稳态 87） | **1007.0840 us** | **992.966 Hz** | **−0.7034%** | 1007.2404 ± 1.6669 us | 1005.101 / 1021.132 us |

- 绝对误差 **2.3979% → 0.7034%（改善 3.41×）**，周期 **+3.124%**；实测 −0.7034% 与 host 预测 −0.7030% 相差 0.0004 个百分点，模型与实测互相印证。
- 中间证据：工作树未提交状态（dirty=True）的 `op022-emu02-final` 测得 1007.1153 us / 992.935 Hz / −0.7065%，与干净树 `final3` 一致；正式记录以 `final3` 为准。
- 串口无 `HCLK Freq`/`CPU Freq` 行（`start.c:121-168` 的 `printTaskList` 未在本 gating 时长内输出这两行），故 HCLKCOUNT 旁证不可用；EMU-PROFILE 是主通道。

### 3.4 门禁 verdict

| 门禁 | tag | head / dirty | verdict | serial | 关键标记 | 产物 |
|---|---|---|---|:--:|---|---|
| EMU-02（基线） | `op022-emu02-baseline` | `3e197bc` / false | **PASS** | 117 行 | Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1 / panic·timeout·psense·noSystem·interrupted = 0 | 注入 sys sha `fb8283af…`、image sha `a0f66343…`、stderr 40,240 B；`result.json` |
| EMU-02（改后） | `op022-emu02-final3` | `4ff7c28` / **false** | **PASS** | 115 行 | 同上（逐项相同） | 同 sys sha `fb8283af…`、image sha `a0f66343…`、stderr 40,549 B；`result.json` |
| EMU-03（改后） | `op022-emu03-final` | `4ff7c28` / false | **PASS** | 173 行 | 2 帧 t=200/230，desktop2 金标，crop `22,190,553,409`：两帧 diff ratio **0.0000（0/116,289 px）** | shots=2 actions=1、576×1152、STATUS 2 / panic 0、`result.json` |

EMU-02 两次的 serial 行数差 2 行属串口并发打印交错/统计行（如 `Mem Stats`/`Disp Stats` 的计数行），功能性标记逐项一致，无 panic/timeout。门禁脚本入口：`verification/emugii_gate.py`（EMU-02，`verification/README.md:52-77`）与 `verification/emu03_visual.py`（EMU-03，`verification/README.md:79-96`；注意 EMU-03 不是 `emugii_gate.py` 的参数）。

### 3.5 EMU-03 视觉回归

`op022-emu03-final`（head `4ff7c28`，dirty=False）：250 s 运行、2 帧（t=200/230）、1 次按键动作，帧尺寸 576×1152；desktop2 金标对比区 `22,190,553,409`，两帧 changed=0/116,289 → **ratio 0.0000**（阈值 0.005），verdict **PASS**。即 tick 周期 +3.12% 未造成可见 UI 差异（本项只改节拍换算，不涉及绘制）。产物 `D:/github/HP39GLL/wt/out/emu03/runs/op022-emu03-final/`（`result.json`、帧 PNG）。

## 4. 复现命令

### 4.1 clean build（A/B 可复现）

```bash
cd /d/github/HP39GLL/wt/op022
export PATH="/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:/d/tools/existos-dev/pyninja/bin:$PATH"
export SOURCE_DATE_EPOCH=1700000000
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_EXE_LINKER_FLAGS=-Wl,-L,/d/github/HP39GLL/wt/op022/build/System
cmake --build build        # 期望 0 error / 9 warning
sha256sum build/OSLoader/rom.bin build/System/ExistOS.sys
# 改后期望 rom.bin 97,348 B / 8769e28b…；sys 4,658,568 B / fb8283af…
```

### 4.2 EMU-02

```bash
PY=C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe
"$PY" verification/emugii_gate.py --skip-build --tag op022-emu02-final3 --seconds 90
# 期望 verdict=PASS, git_dirty=false, panic/timeout/psense/noSystem/interrupted=0
```

### 4.3 EMU-03

```bash
"$PY" verification/emu03_visual.py --tag op022-emu03-final --seconds 250 \
  --schedule "f2@142,200,230" --golden-set desktop2 \
  --diff-crop "22,190,553,409" --key-hold-ms 600
# 期望 verdict=PASS，两/三帧 diff ratio < max-diff-ratio(0.005)，产物 out/emu03/runs/<tag>/
```

### 4.4 tick 周期解析（零探针）

```bash
grep -o 'virt_ns=[0-9]* timrot=[0-9]*' out/emu02/runs/<tag>/serial.log.stderr.txt
# 每窗 virt_ns/timrot 即 tick 周期(ns)；丢弃前 2 窗后取中位数
```

## 5. 风险与副作用

1. **唯一的硬件假设**：TIMROT 稳态周期 = FIXED_COUNT+1 个时钟。证据是 EmuGII 模型（§2.2）与基线实测吻合（976.58 vs 976.5625 us）。若真机实际是「周期 = FIXED_COUNT 个时钟」，则 FC=32 会得到 32 clocks = 976.56 us（+2.4%），仍好于名义 +5.7%，但不满足 <1%；此时一行改 `counts - 1u`→`counts` 即可（§6 D-33）。
2. **全局节拍变化**：tick 从 976.58 us 拉长到 1007.08 us（+3.12%）。所有基于 tick 的延时/超时/统计窗口的**真实时长**相应变化；相对名义 1000 Hz，改前偏快 2.4%，改后偏慢 0.70%，绝对误差变小。未见依赖「tick 恰好=1 ms」的代码（`configTICK_RATE_HZ` 仅 `timer_up.c:7` 引用）；若上层打印 uptime/tick 计数，其与墙钟的对应关系会随之修正。
3. **HCLKCOUNT 频率测量**：`start.c:110-116` 用「1000 tick」当 1 s 读 `HCLKCOUNT` 得 `HCLK_Freq`。改前 1000 tick = 976.58 ms → HCLK/CPU 频率读数偏低约 2.4%；改后 = 1007.08 ms → 偏高约 0.70%（推导；本 gating 未输出该行，未实测）。绝对误差同样由 2.4% 降到 0.70%。
4. **成本**：仅 `rom.bin` +40 B（loader），`sys` 逐字节不变；无 RAM/栈/heap 变化（`dec` 不变），无新增外设访问，无 ISR 新增工作。
5. **并发/ISR 安全**：换算只在启动时执行一次（`timer_up.c:20`），写 `timer0ReloadVal` 后由 `portEnableTimer` 主上下文读取，无 ISR 竞争（与改前相同的写-读顺序）；没有改变 `RELOAD/UPDATE` 时序或中断优先级。
6. **残余误差下限**：单点常量在 32.768 kHz 下最优为 ±0.703%，无法达到 <0.1%；<0.1% 需要小数分频/ISR 交替装载（架构级改动），本 OP 不做，记为残余。
7. **真机晶振容差与温度**：32.768 kHz 晶振典型 ±20 ppm，相对本项 0.70% 可忽略；未计入。
8. **加载区余量**：`rom.bin` +40 B（97,308→97,348），仍在 D-28 记录的引导区余量观测范围内（本项不改变布局，只 +40 B 代码）。

## 6. 真机待验（新增 D-33）

新增 `D-33`（`audit/09-device-pending.md`）：**OP-022 真机 tick 标定** —— 用串口 tick 计数（或 `HCLK Freq` 行）对照秒表/外部计时 10 分钟以上，确认：（a）真机 TIMROT 周期是否 = FIXED_COUNT+1 个 32 kHz 时钟（预期 1007.08 us ≈ 992.97 Hz）；（b）若实测仍为 ~976.56 us（+2.4%），说明周期 = FIXED_COUNT，需把 `stmp_timer.c:87` 的 `counts - 1u` 改为 `counts`（一行）并对 reload 重新标定。真机标定无法离线完成，本设计**不宣称**已完成真机标定。

## 7. 回滚

```bash
cd /d/github/HP39GLL/wt/op022
git revert --no-edit 4ff7c28          # 单点固件提交，独立可回滚
cd build && ninja -t clean && SOURCE_DATE_EPOCH=1700000000 ninja
sha256sum OSLoader/rom.bin System/ExistOS.sys
# 期望 rom.bin 97,308 B / fd2bb0fe…98d3b7；sys 4,658,568 B / fb8283af…63ccb7
```

回滚影响：tick 恢复 976.58 us（+2.4%），无数据/配置迁移、无残留状态。

## 8. 实施记录（2026-12-12）

1. 读源码定位链路：`port.c:199`→`timer_up.c:14-27,20`→`stmp_timer.c:43-44,65-76`→`regstimrot.h:455,466-475`；确认 `configTICK_RATE_HZ=1000`（`FreeRTOSConfig.h:64`），全仓无其它 TIMROT 使用者。
2. 核对 EmuGII TIMROT 模型（`stmp3770_timer.c:848-857` + QEMU `ptimer.c`/`ptimer.h`），确定「周期 = FIXED_COUNT+1」语义；据此计算 1000 us 理想值 = 32.768 clocks。
3. 基线门禁：`3e197bc` clean build（0 error/9 warning；rom 97,308 B/sys 4,658,568 B）+ EMU-02 `op022-emu02-baseline` **PASS**；从 stderr EMU-PROFILE 解析 87 稳态窗，tick 中位数 976.5829 us（+2.3979%），确认 +2.4% 一侧。
4. 固件修改（commit `4ff7c28`，1 文件 +19/−1）：uint64 四舍五入 + `N−1`；编码门禁 `Script/check_encoding.py` OK（353 firmware files，UTF-8+CRLF）、`git diff --check` 干净。
5. clean build A/B（SDE=1700000000）：`rom.bin` 97,348 B（+40）/ sha `8769e28b…`；`sys` 逐字节不变；0 error/9 warning。
6. 改后门禁：EMU-02 `op022-emu02-final3`（干净树）**PASS**，tick 中位数 1007.0840 us（−0.7034%）；EMU-03 `op022-emu03-final`（干净树）**PASS**（2 帧 diff ratio 0.0000）。
7. 证据全部存于仓外 `out/op022/` 与 `out/emu02|emu03/`，未提交临时探针；提交树 `git status --porcelain` 为空。
8. 未 push、未合并 `build-125-opt`、未触碰其它 worktree/分支。
