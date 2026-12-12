# OP-021 设计：时钟树 PLL LOCK/BUSY 有界等待与分频参数防线

## 0. 结论摘要

- 把时钟树初始化/改频路径中的 **3 处无界等待**（PLL LOCK 无检查、HBUS BUSY 两处自旋、CPU BUSY 被注释）改为 1 ms 有界等待；超时**保留旧分频/旧时钟源并继续启动**，不再可能因时钟未就绪而永久挂起。
- 在**驱动层**（`setHCLKDivider`/`setCPUDivider`/`setCPUFracDivider`）与 **SWI 层**（`LL_SWI_CLKCTL_SET_DIV`）对分频参数做双重范围拦截，裁剪到硬件允许集合：`DIV_CPU 1..1023`、`HBUS.DIV 1..31`、`CPUFRAC 18..35`；越界值不再经位掩码静默回绕成别的分频（如 1024→0、33→1，后者反而提速）。
- **默认启动序列与默认分频值完全未改**：`portCLKCtrlInit()` 仍依次 `setCPUDivider(5)`、`setHCLKDivider(4)`、`setCPU_HFreqDomain(true)`、`setHCLKDivider(2)`、`setCPUFracDivider(22)`、`enableUSBClock(true)`。`System/` 侧二进制逐字节相同（`ExistOS.sys` sha256 不变），只有 OSLoader 的 `rom.bin` 因新增守卫代码 +96 B。
- A/B 实测（EMU-02 profile 285 s）：启动里程碑跨度 VM Enable→SYSTEM STATUS 基线 19.218 s vs 加固 19.323 s（+0.105 s，+0.55 %）；TickGen 末值同为 1125、TickSkip 0；EMU-03 golden 三帧全部 `ratio=0.0000 (0/116289)`。默认路径行为无可见变化。
- 本 OP **只加防线、不上调频率**。“真正超频/欠压复位风险”需真机示波器 + 供电（Buck/LDO）实测，见第 7 节真机验证建议；离线只能证明“有界等待 + 参数防线”，不能证明超频结论。

## 1. 问题定义（基线 76bb3be 源码证据）

### 1.1 PLL 使能后不检查 LOCK

`OSLoader/drivers/stmp_clkctrl.c:17-20`（基线）

```c
static void PLLEnable(bool enable) {
    BF_SETV(CLKCTRL_PLLCTRL0, POWER, enable);
    portDelayus(20);
}
```

- 只置 `PLLCTRL0.POWER`（`regsclkctrl.h:159-167`，bit16）并固定延时 20 µs，**从不读 `PLLCTRL1.LOCK`**（`regsclkctrl.h:172-235`，bit31）。
- 后果：若 20 µs 后 PLL 未锁定（低温/欠压/晶振起振慢/器件批次差异），后续所有分频写入都建立在未锁定时钟源上，启动可能进入不可预期状态；反过来若 LOCK 迟迟不来，代码也无从观测。

### 1.2 HBUS 分频：两处无界 BUSY 自旋

`OSLoader/drivers/stmp_clkctrl.c:22-32`（基线）

```c
void setHCLKDivider(uint32_t div) {
    if (!div) return;
    while(BF_RD(CLKCTRL_HBUS, BUSY));      /* 无超时 */
    BF_SETV(CLKCTRL_HBUS, DIV, div);
    while(BF_RD(CLKCTRL_HBUS, BUSY));      /* 无超时 */
    BF_CLRV(CLKCTRL_HBUS, DIV, BF_RD(CLKCTRL_HBUS, DIV) ^ div);
}
```

- `HBUS.BUSY` 为 bit29（`regsclkctrl.h:413-418`）；`HBUS.DIV` 仅 5 bit（`regsclkctrl.h:548-551`，mask `0x1F`）。
- 后果：真机上 BUSY 若因时钟切换未完成/外设总线异常而长期置位，**启动/改频直接死等**（watchdog 前的硬挂）。模拟器“读即清 BUSY”掩盖了该风险（见 2.2）。

### 1.3 CPU 分频：BUSY 等待被注释掉

`OSLoader/drivers/stmp_clkctrl.c:79-92`（基线，原文两行 `//while (BF_RD(CLKCTRL_CPU, BUSY_REF_CPU));`）

```c
void setCPUDivider(uint32_t div) {
    if (!div) return;
    //while (BF_RD(CLKCTRL_CPU, BUSY_REF_CPU));
    BF_SETV(CLKCTRL_CPU, DIV_CPU, div);
    //while (BF_RD(CLKCTRL_CPU, BUSY_REF_CPU));
    BF_CLRV(CLKCTRL_CPU, DIV_CPU, BF_RD(CLKCTRL_CPU, DIV_CPU) ^ div);
}
```

- `CPU.BUSY_REF_CPU` 为 bit28（`regsclkctrl.h:296-301`），`DIV_CPU` 10 bit（`regsclkctrl.h:347-352`，mask `0x3FF`）。
- 后果：前一次分频切换尚未生效就写第二次分频，`SETV` 之后的 `CLRV` 可能读到新旧混合值；该行是“写入后再清掉旧位”的必要步骤，不是 no-op。

### 1.4 分频参数无范围校验（驱动层 + SWI 层）

- 驱动层：三个 setter 只判 `!div`（`setCPUFracDivider` 甚至只判 0），不检查硬件位宽；`BF_SETV`/`BF_CLRV` 会按字段掩码截断，**1024→0、33→1 这类回绕不会报错**，33 会让 HCLK 实际变快（与调用者意图相反，也可能越过硬件额定）。
- SWI 层 `OSLoader/LowLevelAPI/llapi.c:588-605`（基线）：`CPU_DIV > 1024`、`HCLK_DIV > 35` 才拒绝，恰好放过 1024 和 32..35 两个回绕区间；`CPU_FRAC 18..35` 的检查本身正确。
- 硬件允许集合依据：`CPU.DIV_CPU` 10 bit（`regsclkctrl.h:250`、`:347-352`，max 1023）、`HBUS.DIV` 5 bit（`:548-551`，max 31）、`FRAC.CPUFRAC` 6 bit 但仅 18..35 有效（`regsclkctrl.h:1569`、`:1692-1697`；模拟器同口径 `stmp3770_clkctrl.c:83-84` `FRAC_MIN_DIV 0x12`/`FRAC_MAX_DIV 0x23`）。

## 2. EmuGII 时钟模型证据（决定离线验证口径）

模拟器源码 `D:\tools\existos-dev\EmuGII\src\hw\misc\stmp3770_clkctrl.c`（verification/emulator-lock.json 锁定链）：

- `:585-587` `REG_PLLCTRL1` 读回 `s->pllctrl1`；`:789-795` reset 置 `s->pllctrl1 = 0`；`:675-679` 写只允许 `PLLCTRL1_RW_MASK`（bit30 FORCE_LOCK）。**⇒ 模拟器中 `LOCK`(bit31) 恒为 0，加固后的“有界等待 → 超时 → 继续启动”分支在每次 EMU-02 启动时都被真实执行**，这是“超时不挂死”的正向证据。
- `:589-597` 读 `REG_CPU`/`REG_HBUS` 时同时清 `CPU_BUSY_REF_CPU`/`HBUS_BUSY`。**⇒ 基线 `while(BUSY)` 在模拟器中第一次读即退出，只有真机才可能长期置位**；因此该缺陷的“挂死”后果无法在模拟器复现，只能证明加固后不再引入额外阻塞。
- `:368-379` `stmp3770_clkctrl_restore_invalid_divider()`：写入分频为 0 或 > max 时**回退旧值**；`:388-391` CPU 两字段 max `0x3FF`；`:427` HBUS max `HBUS_DIV_MASK`；`:487-500` FRAC 三字段 max `0x23` 且 `<0x12` 回退。⇒ 与第 1.4 节“硬件允许集合”一致；命令头文件与模拟器模型互证。
- `:172-214` `stmp3770_clkctrl_get_hclk_rate()`：非 BYPASS 时 `cpu_hz = 480 MHz * 18 / cpu_frac`，再除 `DIV_CPU`，再除 `HBUS.DIV`。默认写入 `CPUFRAC=22`、`HBUS.DIV` 最终为 2，故模型值 HCLK ≈ 480×18/22/div_cpu/2；**该公式不依赖本次改动**，A/B 频率等价性由此公式 + 第 3 节“默认写入值不变”共同保证。
- 频率打印不可得的原因：guest 的 `HCLK Freq`/`CPU Freq` 仅由 `printTaskList()` 输出（`OSLoader/start.c:121-138`），而它由 `vTask1` 每 30 次 `check_frequency()` 触发一次（`start.c:208-219`），每次 `vTaskDelay(pdMS_TO_TICKS(1000))`（`start.c:113`）。当前锁定链下 EMU-02 串口 `TickGen`（`g_tick_gen_cnt`，`OSLoader/LowLevelAPI/llapi.c:141-157`）在 285 s 窗口只有 1125 次 ⇒ 模型 tick ≈5.15 Hz，30 个 1 s 周期 ≫ 285 s，故 **A/B 两次 profile 运行 `freq` 均为空**（`profile.json` 可查）。离线改用“启动里程碑时序 + 默认写入值不变 + `sys` 逐字节相同”证明默认路径不变；真实 MHz 必须真机测（第 7 节）。

## 3. 修改方案（提交 8f02a25，固件）

| 位置（改后行号） | 改动 | 默认路径影响 |
| :--- | :--- | :--- |
| `OSLoader/drivers/stmp_clkctrl.c:14-29` | 新增 6 个只读常量：`CLK_PLL_LOCK_TIMEOUT_US=1000`、`CLK_BUSY_TIMEOUT_US=1000`、`CLK_CPU_DIV_MAX=0x3FF`、`CLK_HCLK_DIV_MAX=0x1F`、`CLK_CPUFRAC_MIN=18`、`CLK_CPUFRAC_MAX=35`，及 OP-021 说明注释 | 无（纯常量） |
| `:34-61` | 新增 `clkctrl_wait_hbus_idle()`/`clkctrl_wait_cpu_idle()`：以 `portDelayus(1)` 计步的 1 ms 有界轮询，返回 false 表示仍 busy | 无（默认路径一次读即 idle） |
| `:63-80` | `PLLEnable()` 改 `static bool`：置 POWER 后轮询 `PLLCTRL1.LOCK`，超时 1 ms 返回 false 并保持原时钟源；disable 分支保留 `portDelayus(20)` | 模拟器中恒走超时分支（见 2.1），真机锁定快于 1 ms 时行为与原来一致 |
| `:82-97` | `setHCLKDivider()`：先验 `1..31`，写前有界等 idle（失败则保留旧分频），写后有界等待 `(void)` 忽略、仍执行 `BF_CLRV` 完成字段落位 | 默认写 4、2 均在范围内，写序列与原来相同 |
| `:144-159` | `setCPUDivider()`：先验 `1..1023`，**恢复**被注释的 `BUSY_REF_CPU` 有界等待（写前失败则不写，写后忽略失败） | 相同 |
| `:161-173` | `setCPUFracDivider()`：`div < 18 || div > 35` 直接返回 | 相同（默认 22） |
| `:192-212` | `portCLKCtrlInit()` 仅把 `PLLEnable(true)` 改为 `(void)PLLEnable(true)` + 注释；**所有默认分频值未改** | 相同 |
| `OSLoader/LowLevelAPI/llapi.c:588-605` | `LL_SWI_CLKCTL_SET_DIV` 上限收紧：`CPU_DIV > 1023`、`HCLK_DIV > 31`（`CPU_FRAC 18..35` 不变），加 3 行 ASCII 注释说明位宽回绕 | UI 滑块范围（`System/applications/system/clockman.c`：CPU DIV 1..16、Frac 18..35、HCLK DIV 1..12）全部在内，正常路径不受影响 |

字节级复核：`git diff --stat` 为 2 文件 +83/−12；`git diff --check` 通过；`stmp_clkctrl.c` 仍为 ASCII+CRLF，`llapi.c` 仍为 UTF-8+CRLF，中文注释无乱码。

## 4. 默认路径不变性论证（三层）

1. **写入序列不变**：`portCLKCtrlInit()` 的寄存器写入集合与顺序、默认值逐条未改（第 3 节表）；新增守卫对默认值全部“放行且不改变调用”。
2. **产物等价**：`System/` 字节级相同（`ExistOS.sys` 4,658,608 B、sha256 `32d45f47…0172b002` 与基线一致，`elf` text/data/bss 全部相同）；只有 OSLoader 的 `rom.bin` 因守卫代码从 98,404 B 变 98,500 B（+96 B）。
3. **运行行为等价**：EMU-02 285 s profile A/B 的启动里程碑跨度差 0.105 s（0.55 %），TickGen/TickSkip 末值相同，全部门禁标记零回归；EMU-03 golden 三帧像素差异为 0。

## 5. A/B 实测表

测试环境：EmuGII 锁定链（QEMU 10.1.5、fixture sha256 `f0d0917d…`），`SOURCE_DATE_EPOCH=1700000000`，同一工具链 arm-none-eabi 10.3；A=基线 `76bb3be`，B=加固 `8f02a25`。

| 指标 | A 基线 | B 加固 | Δ / 说明 |
| :--- | :--- | :--- | :--- |
| `build/OSLoader/rom.bin` | 98,404 B / `10ca5444d15ca9f017c95ececf240a06f7b8837469f236ef6c97ffa576481133` | 98,500 B / `ca9bd15c6fefe4fcd753fc2a8b5844bf0e3ad813da239f0ca3d61220d7974efb` | +96 B（新增守卫代码） |
| `build/System/ExistOS.sys` | 4,658,608 B / `32d45f47cf97a05f5b7d7829f6851cf5381abc4c7fb6dc61bd93bf6f0172b002` | 同 A（逐字节相同） | 0 |
| `sys.elf` text/data/bss | 4,654,067 / 4,532 / 28,896 | 同 A | 0 |
| 构建 error / warning | 0 / 9（全部既有 `-Wregister`） | 0 / 9（全部既有 `-Wregister`） | 0 / 0 |
| EMU-02 285 s profile（tag） | PASS（`op021-emu02-base`） | PASS（`op021-emu02-b`） | 两跑 `git_dirty=false` |
| serial_lines（285 s） | 107 | 107 | 0 |
| markers（285 s，Booting/SystemBooting/STATUS/vmEnable） | 2/1/1/1 | 2/1/1/1 | 全部回归标记为 0 |
| milestone VM Enable（s） | 22.846 | 21.934 | 绝对差 −0.912 s（宿主机时间波动） |
| milestone Booting（s） | 23.016 | 22.106 | −0.910 s |
| milestone System Booting（s） | 39.763 | 38.937 | −0.826 s |
| milestone SYSTEM STATUS（s） | 42.064 | 41.257 | −0.807 s |
| **启动跨度 VM→STATUS（s）** | **19.218** | **19.323** | **+0.105 s（+0.55 %）** |
| TickGen / TickSkip（末次采样） | 1125 / 0 | 1125 / 0 | 0 |
| profile tick_rate_hz（窗口换算） | 5.149 | 5.13 | 窗口端点差异，非频率结论 |
| `HCLK/CPU Freq` 打印 | 无（freq=[]） | 无（freq=[]） | 见第 2 节：模型 tick≈5.15 Hz，285 s 内不触发 30 周期打印 |
| 强制门禁 EMU-02 90 s（tag `op021-emu02`） | — | PASS，serial_lines=97，9 项检查全 true | 仅 B 跑（A 无独立 90 s 产物） |
| 强制门禁 EMU-03 285 s golden（tag `op021-emu03`） | 基准=golden 集（2026-12-11 于同一锁定链采集） | PASS，shots=3，`ok=True`，t=200/230/260 各 `ratio=0.0000 (0/116289)` | 像素零差异 |

注：

- 285 s A/B 两次运行的**绝对**里程碑差 0.8–0.9 s 属宿主机调度噪声（同架构、QEMU 虚拟时钟随宿主推进）；判据用**跨度**（VM→STATUS）与标记/计数，A/B 跨度差 0.105 s 远小于绝对差，且 B 落在自然波动内。
- 串口日志存在跨运行不可复现差异（多任务 `printf` 交错、`HeapMin`/`LCDWaitTO` 等运行时计数），因此不逐字节比较串口文本，只比较门禁标记、行数与本表指标；`sys` 二进制相同是更强的等价证据。
- `audit/TASKS.md` 记录的 canonical 基线为 `sys 4,658,640`/`rom 98,436`（各比本地同 HEAD 重建大 32 B，属构建环境记录差异）；本表 A/B 均用**本地同命令重建**的产物，保证可比性。

## 6. 风险与副作用

| 风险 | 影响 | 缓解/现状 |
| :--- | :--- | :--- |
| 真机 `PLLCTRL1.LOCK` 极性/时序未实测 | 若 LOCK 语义与假设不符，`PLLEnable` 可能在有界超时后返回 false | 返回 false 时行为等价于基线（基线从不检查），仅最多增加 1 ms 启动延时；不会比基线更易挂死。EMU-02 中该分支每跑必走且启动正常，证明“超时后继续”路径无害 |
| 真机 BUSY 长期置位 | 改频请求被静默丢弃（保留旧分频） | 比基线的“死等挂起”安全；SWI 调用者会看到频率未变。建议真机验证时观察是否出现（第 7 节 D-46） |
| SWI 上限收紧（1024→1023、35→31） | 越界调用从“静默回绕”变为“拒绝” | 属预期修复；UI 正常范围（CPU 1..16、HCLK 1..12、frac 18..35）不受影响；越界调用原本会得到错误分频（33→1 提速） |
| `rom.bin` +96 B | ROM 占用略增 | 仍远低于容量上限；`sys` 与 RAM 占用不变 |
| 未加 `CPU_STABLE`/`FRAC_STABLE` 等状态位等待 | 某些硬件时序可能仍有边角 | 缺少硬件时序确证，按“最小加固、不臆断”原则不做；留待真机示波器验证后再评估 |

## 7. 真机验证建议（供 Lead 统一编号 D-44+）

- **D-44 频率基线比对**：示波器/频率计测 HCLK/CPU 输出（默认配置下），与基线固件对照，确认默认频率不变；同时测 PLL LOCK 建立时间，验证 1 ms 超时余量合理。
- **D-45 冷启动/复位压力**：≥100 次上电 + 软复位循环，观察启动时间分布与是否出现时钟等待相关挂起（基线风险点）。
- **D-46 非法分频注入**：通过脚本/SWI 注入 `CPU_DIV=1024`、`HCLK_DIV=32..35`、`CPU_FRAC=17/36`，确认被拒绝且系统不崩溃、频率不变；再验证正常 UI 滑块值仍生效。
- **D-47 欠压/低压上电**：限流电源或低电量电池下上电，观察 PLL 未锁定时的启动路径（本加固应继续启动，日志/行为可观测）。
- **D-48 功耗/复位回归**：默认路径功耗与基线对照（本 OP 不应引入额外功耗或唤醒）。

## 8. 回滚

```bash
# 只回滚固件加固（保留验证脚本与文档）
git revert --no-edit 8f02a25
# 或整体回滚本 OP 分支到基线
git reset --hard 76bb3be
```

回滚后需重新构建（`cmake --build build`）并复跑 EMU-02/EMU-03 门禁确认回到基线。

## 9. 复现命令

```bash
export PATH="/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:$PATH"
export SOURCE_DATE_EPOCH=1700000000
rm -rf build
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-L,$PWD/build/System"
cmake --build build

PY="C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe"
# EMU-PROFILE（A/B 观测，默认关闭；本次由 edc25ab 引入）
$PY verification/emugii_gate.py --tag op021-emu02-b --skip-build --seconds 285 --profile
# 强制门禁
$PY verification/emugii_gate.py --tag op021-emu02 --skip-build --seconds 90
$PY verification/emu03_visual.py --tag op021-emu03 --seconds 285 \
  --schedule "f2@142,200,230,260" --golden-set desktop2 \
  --diff-crop "22,190,553,409" --key-hold-ms 600 --qmp-port 43451
```

## 10. 相关提交与产物

- `edc25ab` verification: `verification/emugii_gate.py` 新增 opt-in `--profile`（EMU-PROFILE，默认关闭，仅附加观测；不影响门禁判定）。
- `8f02a25` firmware: `OSLoader/drivers/stmp_clkctrl.c`、`OSLoader/LowLevelAPI/llapi.c`（本 OP 唯一固件改动）。
- 本文件（docs）。
- 产物：`out/emu02/runs/op021-emu02-base/`（A，`profile.json`）、`out/emu02/runs/op021-emu02-b/`（B）、`out/emu02/runs/op021-emu02/`（强制 90 s）、`out/emu03/runs/op021-emu03/`（golden）。
