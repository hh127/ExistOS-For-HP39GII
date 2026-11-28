# EMU-03：EmuGII 图形帧截图 + 按键/点击注入链路

- 日期：2026-11-28
- 分支：`build-125-opt`（HEAD `ef16a92`）
- 性质：**验证基础设施**（仓库外脚本 + 本 Markdown）；**不修改 EmuGII、不修改固件**，因此没有可回滚的仓库改动
- 前置：EMU-01（`audit/04-emu01-fullchain.md`，正常路径全链路串口断言）、EMU-02（`audit/05-emu02-harness.md`，统一入口/机器可读结果）
- 参考材料：未合并分支 `opt/from-build125` 的 `devkit/` 脚本副本，存于 `D:\github\HP39GLL\out\emu03\ref\`（只读参考，不并入本审计分支）

## 1. 目的

EMU-01/02 只断言**串口**标记，看不到 LCD 画面，也无法驱动 UI。这使下列验证无法闭环：

- OP-004（panic 面板文字/列宽）、OP-009（显示帧缓冲生命周期）、OP-008（UI 堆/字符串安全）等**视觉类**改动；
- 任何需要“按键 → 界面变化”的交互路径（格式化、菜单、应用切换）。

EMU-03 提供两件事，全部通过 QMP 在 headless 下完成：

1. **帧截图**：`screendump` 导出前面板 576×1152 PPM → PNG（含 HP 39gII 机身皮肤 + LCD 画面）；
2. **输入注入**：`input-send-event` 注入 PC 键盘按键（`qcode`）与鼠标绝对坐标 + 左键点击。

## 2. 通道事实（已实测）

| 项 | 事实 | 证据 |
| :--- | :--- | :--- |
| 模拟器 | `D:\tools\existos-dev\EmuGII\build\EmuGii\EmuGii.exe`（QEMU `stmp3770`） | 三次运行均正常启动 |
| 启动方式 | `-M stmp3770 -bios <rom.bin> -drive file=<flash>,if=none,format=raw,snapshot=on -display none -monitor none -serial stdio -qmp tcp:127.0.0.1:<port>,server=on,wait=off` | run `emu03-verify`/`emu03-f2c` |
| PATH 要求 | 前置 `C:\msys64\mingw64\bin`，否则 `EmuGii.exe` 直接 `STATUS_DLL_NOT_FOUND` 退出 | 与 EMU-01 同理 |
| 截图 | QMP：`{"execute":"screendump","arguments":{"filename":"<path>.ppm"}}`，返回 576×1152 P6 PPM | `shot-020/045/075/100.ppm → .png` |
| 按键 | QMP：`{"execute":"input-send-event","arguments":{"events":[{"type":"key","data":{"down":true,"key":{"type":"qcode","data":"f2"}}}]}}` | `emu03-f2c`：85 s 注入 F2 后成功格式化并进入 UI |
| 点击 | QMP：`abs` 两轴（0..32767 映射 576×1152）+ `btn` left down/up | 脚本已实现，**尚未实测有效**（见 §6） |
| 镜像注入 | 复制 `tests/ExistOS/flash.initial.bin`（134,217,728 B）→ 在偏移 `1984×2048 = 4,063,232` 写入 `build/System/ExistOS.sys`，末页补 `0xFF`，回读魔数 `EF E0 5A EF DE AF CD FE` | run 内 `result.json` 的 `inject` 字段 |
| 关键字面尺寸 | 576×1152（含机身），LCD 区域在画面中上部 | `shot-*.png` |

## 3. 脚本

`D:\github\HP39GLL\out\emu03\emu03.py`（仓库外，Python 3 + Pillow；本机用 DSH 自带 python，`Pillow 12.3.0`。**注意**：`C:\msys64\mingw64\bin\python.exe` 无 Pillow，不要用）。

常用参数：

```text
--tag <名字>            运行目录名，产物在 out\emu03\runs\<tag>\
--seconds 200           总运行时长（到时 taskkill /T）
--schedule "40,80,f2@85,120,160,195"
                        bare 秒数 = 在该秒截图；<key>@<秒> = 按键；click:X:Y@<秒> = 面板坐标点击
--sys / --rom           覆盖镜像/loader 路径（默认 build\System\ExistOS.sys、build\OSLoader\rom.bin）
--qmp-port 43435        QMP 端口（冲突时改）
--no-inject             复用已注入镜像（当前固定为 <out-root>\flash-injected.bin）
--display none|sdl      需要人眼看窗口时用 sdl
```

产物（每次运行一个目录）：

| 文件 | 内容 |
| :--- | :--- |
| `serial.log` | guest 串口（`-serial stdio` 重定向） |
| `qemu.stderr.log` | QEMU 侧 profile/错误 |
| `shot-<秒>.ppm` / `.png` | 面板帧（PNG 供直接查看/对比） |
| `flash-injected.bin` | 本次注入后的 NAND 镜像（`snapshot=on`，运行期写入不落盘回它） |
| `result.json` | provenance、注入 SHA256、帧列表（含 `png_sha256`）、动作列表、串口标记计数、`verdict` |

退出码：`0` = 至少一帧 + 串口出现 `Booting...` 且无 `System Panic`/`No System Installed`；`1` 断言失败；`2` 前置条件缺失。

## 4. 实测（2026-11-28）

### 4.1 只截图（未注入输入）

命令：`python emu03.py --tag emu03-verify --seconds 120 --schedule "20,45,75,100"`

- 串口 398 行；`Booting...` 2、`System Booting...` 1、`SYSTEM STATUS` 6、`Virtual Memory Enable.` 1，panic/timeout/psense 均 0；
- 4 帧、其中 **3 个不同内容**（20 s 启动画面 “Exist”；45 s “Exist OS / The flash is not ini…”，75/100 s 同一画面）；
- 75/100 s 画面为 **“The flash is not initialized. Press [F2] to format.”（中英双语）**——即注入的 fixture 闪存的 FTL 文件系统未初始化，guest 等待用户按 F2。这与 EMU-01/02 只断言串口而不看画面完全一致（串口照样打印到 `SYSTEM STATUS`）。

### 4.2 截图 + F2 注入（格式化 → 进入 UI）

命令：`python emu03.py --tag emu03-f2c --seconds 200 --schedule "40,80,f2@85,120,160,195"`

- 85 s 注入 `f2`（`actions` 记录 `{"t":85,"type":"key","key":"f2"}`）；
- 串口 **668 行**（vs 4.1 的 398 行）、`SYSTEM STATUS` **11** 次、panic/timeout/psense 仍为 0；
- **5 帧全部不同**：120 s 已进入 **KhiCAS 桌面**（状态栏 `Exist OS` + 时钟 `00:01:57`，`APP | CONS | … | FILE | CONF`，KhiCAS 图标），160 s/195 s 界面持续刷新（时钟 `--:--:--` → `0` 等）；
- 结论：**按键注入链路成立**，且能驱动“格式化 → 首次开机 → UI”完整路径。

证据目录：`out\emu03\runs\emu03-verify\`、`out\emu03\runs\emu03-f2c\`（各含 `result.json`、`serial.log`、`shot-*.png`）。

## 5. 覆盖与不覆盖

**已覆盖**：

- headless 下任意时刻抓 LCD 帧（含机身皮肤），可用于视觉回归；
- 键盘按键注入（已实测 `f2`；脚本支持 f1–f6/enter/esc/space/方向键/backspace/tab 及任意 QEMU qcode 名）；
- 与串口证据同 run 对齐（同一 `result.json`：帧 + 标记 + 动作时间线）。

**不覆盖 / 待验证**：

1. **鼠标点击未实测有效**：QMP `abs`+`btn` 已实现，但本 build 的 UI 是否由鼠标事件驱动尚未确认（参考分支的 click probe 曾在 `opt/from-build125` 上验证过点击→画面变化；本分支未复验）。→ 作为 V1；
2. **按键映射只验证了 F2**：PC 键 → HP 键盘的映射表由 EmuGII 决定，其它键（数字、ENTER、方向、SHIFT/ALPHA）未逐一验证。→ V2；
3. **无像素级断言**：当前只统计帧内容哈希/张数，没有“与基线帧做 diff 超阈值即失败”的自动门禁。→ V3（下一步：首次运行存 baseline，之后 `--baseline-dir` 比对）；
4. **`snapshot=on` 使格式化结果不落盘**：每次新 run 都要重新按 F2（约 +30–40 s）。→ V4（下一步：支持 `--persist` 保存格式化后的镜像，后续 `--no-inject --image` 复用）；
5. **只验证 HP 39gII 默认外观**：未做窗口尺寸/缩放、灰度/颜色模式等面板变体；
6. 依赖固定路径的 EmuGii 构建（`D:\tools\existos-dev\EmuGII`），换机需改 `EMU_EXE`。

## 6. 已知问题与处理

| 问题 | 现象 | 处理 |
| :--- | :--- | :--- |
| 计划表解析顺序错误 | 若 `--schedule` 非法，脚本先启模拟器再解析 → 异常退出后残留 `EmuGii.exe` 持有 `serial.log`，下次同 tag 运行报 `PermissionError: 文件正被另一进程使用` | 已将 schedule 解析移到启动之前；残留进程用 `Stop-Process -Name EmuGii,EmuGii-runtime -Force` 清理 |
| 端口占用 | 同一 tag 连续运行或残留进程时 QMP 端口冲突 | 换 `--qmp-port`，或先清残留进程 |
| Python 无 Pillow | `C:\msys64\mingw64\bin\python.exe` 报 `ModuleNotFoundError: PIL` | 用 DSH 自带 python（含 Pillow 12.3.0） |
| `taskkill /T /F` 后仍有子进程 | 少数情况下 1–2 s 内仍可见 `EmuGii-runtime` | 脚本 kill 后 `proc.wait(timeout=10)`；后续 run 前清理 |

## 7. 复现

```powershell
$py = 'C:\Users\ASUS\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'
cd D:\github\HP39GLL\out\emu03
# 只看画面（未格式化闪存 → 停在 Press [F2] to format）
& $py .\emu03.py --tag emu03-verify --seconds 120 --schedule "20,45,75,100"
# 按 F2 格式化并进入 UI
& $py .\emu03.py --tag emu03-ui --seconds 200 --schedule "40,80,f2@85,120,160,195"
```

## 8. 与既有验证通道的关系

| 通道 | 断言对象 | 用途 |
| :--- | :--- | :--- |
| S1 冒烟（阶段 4 自带） | 串口到 `Booting...` | 引导不回归 |
| EMU-01 | 串口全链路标记（guest 状态） | 5 个 OP 正常路径无回归 |
| EMU-02 | 同一 run 的标记 + 机器可读 `result.json` + build 模式 | 统一门禁入口 |
| **EMU-03** | **LCD 帧 + 按键/点击输入** | 视觉类 OP（OP-004 面板、OP-009 帧缓冲、OP-008 UI）与交互路径 |

后续接入建议（V3/V4 完成后）：EMU-02 增 `-Frames "20,45,75"` 直通 EMU-03，`result.json` 里带 `frames[]` 与 baseline diff 结果；这样视觉类 OP 就能与串口门禁同批复跑。

## 9. 回滚

仓库无改动（本文件与 `out/emu03/` 均不在固件源码树内）。要"回滚"只需删除 `D:\github\HP39GLL\out\emu03\`（含 `runs/`、`ref/`、`emu03.py`）。审计记录（本 Markdown 与 `audit/TASKS.md` 中的条目）保留。

## 10. 待验证清单

- V1：QMP 鼠标点击是否影响本 build 的 UI（用 `click:X:Y@<秒>` 前后帧对比 + 串口变化判定）。
- V2：PC 键 → HP 键盘映射（数字/ENTER/方向/SHIFT/ALPHA）逐项验证，必要时补 `QCODES`。
- V3：帧 baseline diff 门禁。
- V4：格式化后镜像持久化（`--persist`/`--image`），避免每次 +30–40 s。
- V5：与 EMU-02 合并入口（`-Frames`）。
