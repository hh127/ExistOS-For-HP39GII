# EMU-03：EmuGII 图形帧截图 + 按键/点击注入链路

- 日期：2026-11-28（V1/V3 于同日两次修订，见 §4.3/§4.4）
- 分支：`build-125-opt`（HEAD `59062e1` 之后用于 OP-008 验证；本文件不绑定单一 commit）
- 性质：**验证基础设施**（仓库外脚本 + 本 Markdown）；**不修改 EmuGII、不修改固件**，因此没有可回滚的仓库改动
- 前置：EMU-01（`audit/04-emu01-fullchain.md`）、EMU-02（`audit/05-emu02-harness.md`）
- 参考材料：未合并分支 `opt/from-build125` 的 `devkit/` 脚本副本，存于 `D:\github\HP39GLL\out\emu03\ref\`（只读参考，不并入本审计分支）

## 1. 目的

EMU-01/02 只断言**串口**标记，看不到 LCD 画面，也无法驱动 UI。这使下列验证无法闭环：

- OP-004（panic 面板文字/列宽）、OP-009（显示帧缓冲生命周期）、OP-008（UI 堆/字符串安全）等**视觉/交互类**改动；
- 任何需要“按键 → 界面变化”的交互路径（格式化、菜单、应用切换、文件管理器）。

EMU-03 通过 QMP 在 headless 下提供：帧截图（`screendump` → PPM → PNG）与输入注入（键盘 `qcode`；鼠标 `abs`+`btn`，实测不可用，见 §4.3）。

## 2. 通道事实（已实测）

| 项 | 事实 | 证据 |
| :--- | :--- | :--- |
| 模拟器 | `D:\tools\existos-dev\EmuGII\build\EmuGii\EmuGii.exe`（QEMU `stmp3770`） | 多次运行正常启动 |
| 启动方式 | `-M stmp3770 -bios <rom.bin> -drive file=<flash>,if=none,format=raw,snapshot=on -display none -monitor none -serial stdio -qmp tcp:127.0.0.1:<port>,server=on,wait=off` | 全部 run |
| PATH 要求 | 前置 `C:\msys64\mingw64\bin`，否则 `EmuGii.exe` 直接 `STATUS_DLL_NOT_FOUND` 退出 | 与 EMU-01 同理 |
| 截图 | `{"execute":"screendump","arguments":{"filename":"<path>.ppm"}}` → 576×1152 P6 PPM | `shot-*.ppm/.png` |
| 按键 | `{"execute":"input-send-event","arguments":{"events":[{"type":"key","data":{"down":true,"key":{"type":"qcode","data":"f2"}}}]}}` | **可靠**：F2 格式化、F5 进文件管理器均成功（§4.2/§4.4） |
| 点击 | `abs` 两轴（0..32767 映射 576×1152）+ `btn` left down/up，hold 400/800 ms | **实测不生效**：点 F2 键帽中心 (160,483) 不触发格式化，画面停在提示屏（§4.3） |
| 镜像注入 | 复制 `tests/ExistOS/flash.initial.bin`（134,217,728 B）→ 偏移 `1984×2048 = 4,063,232` 写 `build/System/ExistOS.sys`，末页补 `0xFF`，回读魔数 | run 内 `result.json` 的 `inject` 字段 |
| 面板尺寸 | 576×1152（含机身）；LCD 约 x 22..553 / y 100..425；状态栏时钟 y≈160..185 | `shot-*.png` |

## 3. 脚本

`D:\github\HP39GLL\out\emu03\emu03.py`（仓库外，Python 3 + Pillow；用 DSH 自带 python，`Pillow 12.3.0`。`C:\msys64\mingw64\bin\python.exe` 无 Pillow）。

脚本版本 **v2**（`result.json` 含 `emu03_version:2`）：v1 只截图/注入；v2 增加点击 hold 时长与像素级 golden 门禁。

```text
--tag <名字>            运行目录 out\emu03\runs\<tag>\
--seconds 200           总运行时长（到时 taskkill /T）
--schedule "200,f2@85"  bare 秒=截图；<key>@秒=按键；click:X:Y@秒=点击
--sys / --rom           覆盖镜像/loader（默认 build\System\ExistOS.sys、build\OSLoader\rom.bin）
--qmp-port 43435        QMP 端口（冲突时改）
--no-inject             复用已注入镜像
--display none|sdl      sdl 用于人眼观察
--click-hold-ms 400     点击 hold（实测 400/800 ms 都不生效）
--golden-dir <dir>      golden 根目录（默认 out\emu03\golden）
--golden-set <名字>     golden 集合名（如 desktop2）
--update-golden         把本次帧写为 golden
--max-diff-ratio 0.005  允许变化像素比例（默认 0.5%）
--diff-threshold 24     单像素通道差阈值
--diff-crop x0,y0,x1,y1 只比较矩形（剔除时钟）
```

产物：`serial.log`、`qemu.stderr.log`、`shot-<秒>.ppm/.png`、`flash-injected.bin`、`result.json`（含帧 `png_sha256`、动作、标记计数、`golden` 集合/diff、`verdict`）。

退出码：`0` = 有帧 + `Booting...` + 无 Panic **且 golden 无 mismatch**；`1` 断言失败；`2` 前置缺失。

## 4. 实测（2026-11-28）

### 4.1 只截图（未注入输入）

`--tag emu03-verify --seconds 120 --schedule "20,45,75,100"`：串口 398 行，4 帧/3 不同；75/100 s 为 **“The flash is not initialized. Press [F2] to format.”（中英双语）**——注入 fixture 的 FTL 未初始化，guest 等待 F2。

### 4.2 截图 + F2 注入（格式化 → 进入 UI）

`--tag emu03-f2c --seconds 200 --schedule "40,80,f2@85,120,160,195"`：85 s 注入 `f2` 后串口 668 行、`SYSTEM STATUS` 11；**5 帧全不同**，120 s 起进入 **KhiCAS 桌面**（`Exist OS` 状态栏、时钟、KhiCAS 图标、`APP|CONS|…|FILE|CONF`）。结论：**键盘注入链路成立**。

### 4.3 （第一次修订）V3 golden 与 V1 点击：一次假通过，结论回退

初版在 `--schedule "40,f2@85,120,160"` 下采 golden（120/160 s），随后点击 run 与键盘 run 在 120/160 s **ratio=0.0000 全部 match**，曾据此判定“点击生效、golden 门禁可用”。

**该结论错误**：格式化在 120 s 时尚未完成，两个 run 的画面都还停在**未格式化提示屏**，所以“零差异”只是提示屏与提示屏相同，不能证明点击有效、也不能把提示屏当 UI golden。复核证据：

| run | 输入 | 结果 |
| :--- | :--- | :--- |
| `emu03-g-old`（重采，键盘） | `--seconds 280 --schedule "200,230,260,f2@85"` | 200/230/260 s 采为 golden 集 `desktop2`；串口 152 行、STATUS 2；三帧均为**桌面** |
| `emu03-k-cmp`（键盘对照） | 同上，比对 `desktop2` | 200/230/260 全部 `match`，ratio **0.0011（136/124785，0.11%）** ⇒ **V3 门禁（稳定态）可用** |
| `emu03-c-cmp`（点击 400 ms） | 同上但 85 s 用 `click:160:483` | 200–260 s ratio 0.2138（对照桌面）> 阈值；`distinct_frames=1`，帧与提示屏逐字节相同 ⇒ **点击未触发格式化** |
| `emu03-click2`（点击 800 ms） | `--seconds 300 --schedule "200,230,260,280,click:160:483@85" --click-hold-ms 800` | 同上，200–280 s 仍为提示屏（ratio 0.2138）⇒ **加长 hold 仍不生效** |

结论（修订）：

- **V3 完成但必须“稳定态采集”**：golden 必须在格式化完成、桌面稳定后（本文件用 200/230/260 s，crop 裁掉时钟）采集；提示屏/过渡帧不得作为 UI golden（新增 V3b）。
- **V1 不成立**：鼠标点击注入（`abs`+`btn`，400/800 ms）**不产生按键效果**。此前“点击 ≡ 键盘 F2（0 像素差异）”是假通过。参考分支 `opt/from-build125` 的 click probe 曾在**带输入补丁的固件**上有效，故推测点击支持不在本上游 build 内（待验证 V1b）。
- **交互验证通道仍可用**，但**只依赖键盘**（§4.2 与 §4.4）。

### 4.4 文件管理器路径（键盘，顺带验证 OP-008 改动）

`--tag emu03-filemgr2 --seconds 300 --schedule "200,f2@85,f5@225,250,280"`：

- t=200 与 `desktop2` golden **ratio 0.0000 match**（再次确认稳定态门禁）；
- 225 s 注入 `f5` 后，250/280 s 画面为**文件管理器**：标题栏 `Exist OS`、`1 item(s) [./] (1/1)`、条目 `exitos_config.json`、软键 `APP | CONS | DEL | CONF`；
- 串口 152 行，`System Panic`/timeout/psense 全 0 ⇒ 打开/列出目录的代码路径（`dirItemNames` 分配、`refreshFileNames` 有界拷贝、`getWholePath` 有界拼接、`draw_printf` 截断）在本 build 上实际跑通，无回归。

证据：`out/emu03/runs/{emu03-g-old,emu03-k-cmp,emu03-c-cmp,emu03-click2,emu03-filemgr2}/`；golden `out/emu03/golden/desktop2/shot-{200,230,260}.png`。

## 5. 覆盖与不覆盖

**覆盖**：

- headless 任意时刻抓 LCD 帧（含机身皮肤）；
- **键盘**按键注入（已实测 `f2`、`f5`；脚本支持任意 QEMU qcode 名）；
- **稳定态**像素 golden 门禁（`--golden-set/--update-golden/--max-diff-ratio/--diff-crop`，mismatch → verdict FAIL）；
- 与串口证据同 run 对齐（帧 + 标记 + 动作时间线 + golden diff）。

**不覆盖 / 待验证**：

1. **鼠标点击不可用**（V1 回退）：本 build 不响应 QMP 点击；原因待查（V1b）。交互测试一律用键盘。
2. **按键映射只验证了 `f2`/`f5`**：数字、ENTER、方向、SHIFT/ALPHA 等未逐一验证（V2）。
3. **golden 采集时机**：必须等桌面稳定（本次 200 s+）；早采会假通过（V3b，已在本文件 §4.3 立规矩）。
4. **`snapshot=on` 使格式化不落盘**：每次 run 需重按 F2（V4：`--persist`/`--image`）。
5. 仅验证 HP 39gII 默认外观；依赖固定 EmuGii 路径（换机改 `EMU_EXE`）。

## 6. 已知问题与处理

| 问题 | 现象 | 处理 |
| :--- | :--- | :--- |
| schedule 解析顺序错误 | 非法 `--schedule` 先启模拟器再解析 → 残留 `EmuGii.exe` 持有 `serial.log`，下次报 `PermissionError` | 解析移到启动前；残留用 `Stop-Process -Name EmuGii,EmuGii-runtime -Force` |
| 端口占用 | 同 tag 连续运行/残留进程 | 换 `--qmp-port` 或清残留 |
| Python 无 Pillow | msys python 报 `ModuleNotFoundError: PIL` | 用 DSH 自带 python |
| `taskkill /T /F` 后仍有子进程 | 1–2 s 内可见 `EmuGii-runtime` | kill 后 `proc.wait(timeout=10)` |
| **golden 采得过早 → 假通过** | 提示屏被当作 UI golden，两 run 都“0 差异” | 只在稳定态采集（本次 200 s+）；比对前先看一帧确认是目标界面 |
| **点击注入无效果** | `click:X:Y` 后画面/串口无对应变化（400/800 ms hold 均如此） | 交互测试改用键盘；点击支持作为 V1b 待查 |

## 7. 复现

```powershell
$py = 'C:\Users\ASUS\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'
cd D:\github\HP39GLL\out\emu03
# 键盘：格式化 -> 桌面（稳定态截图）
& $py .\emu03.py --tag emu03-f2c --seconds 200 --schedule "40,80,f2@85,120,160,195"
# golden：稳定态（200/230/260 s）采集
& $py .\emu03.py --tag emu03-g-old --seconds 280 --schedule "200,230,260,f2@85" --golden-set desktop2 --update-golden --diff-crop "22,190,553,425"
# 回归比对（键盘）
& $py .\emu03.py --tag emu03-k-cmp --seconds 280 --schedule "200,230,260,f2@85" --golden-set desktop2 --diff-crop "22,190,553,425"
# 关键：先确认 200 s 帧是桌面，而不是未格式化提示屏
```

## 8. 与既有验证通道的关系

| 通道 | 断言对象 | 用途 |
| :--- | :--- | :--- |
| S1 冒烟 | 串口到 `Booting...` | 引导不回归 |
| EMU-01 | 串口全链路标记 | 5 个 OP 正常路径无回归 |
| EMU-02 | 标记 + `result.json` + build 模式 | 统一门禁入口 |
| **EMU-03** | **LCD 帧 + 稳定态 golden + 键盘输入** | 视觉类 OP（OP-008 已验证）与交互路径 |

后续：EMU-02 增 `-Frames` 直通 EMU-03（V5）；V4 实现后每次 run 可省 30–40 s 格式化等待。

## 9. 回滚

仓库无改动（本文件与 `out/emu03/` 均不在固件源码树内）。删 `D:\github\HP39GLL\out\emu03\` 即还原；审计记录（本 Markdown 与 `audit/TASKS.md`）保留。

## 10. 待验证清单

- ~~V1：QMP 鼠标点击是否影响本 build 的 UI~~ —— **2026-11-28 修订：不成立**（400/800 ms hold 均无效果，§4.3）；原“0 差异”系 golden 早采导致的假通过。
- V1b：点击无效的根因（是否本上游 build 未编入指针输入支持 / EmuGii 点击注入仅对 from-build125 固件补丁有效）。
- V2：PC 键 → HP 键盘映射（数字/ENTER/方向/SHIFT/ALPHA）逐项验证。
- ~~V3：帧 baseline diff 门禁~~ —— **已完成 2026-11-28（稳定态）**：键盘对照 match ratio 0.0011，mismatch → FAIL（§4.3）。
- V3b：golden 采集时机规则（稳定态；提示屏/过渡帧不入库）—— 已立规矩，后续可加脚本自检（要求 golden 帧与提示屏有显著差异）。
- V4：格式化后镜像持久化（`--persist`/`--image`），避免每次 +30–40 s。
- V5：与 EMU-02 合并入口（`-Frames`）。

---

## 11. 附：golden 集污染事件与落盘策略修正（2026-11-29）

- **现象**：OP-009 终验时 `op009-c3-final` 对 `golden/desktop2` 报 `mismatch ratio=0.2138`（t=225），而同一时刻人工查帧为正常 KhiCAS 桌面。
- **根因**：`emu03.py` 的 `compare_golden()` 在“目标 golden 不存在时”会自动把当前帧复制进 golden 集（原实现 `if update or not os.path.isfile(gp)`）。后续普通比对运行因此把**提示屏/过渡帧**写成了 `shot-225/245/250/280.png`，污染了稳定态 golden 集；首次 OP-008 假通过（提示屏对提示屏）也与此机制相关。
- **修复**：① `compare_golden()` 改为**仅 `--update-golden` 才落盘**，缺 golden 时记 `status="missing"` 且不影响 verdict；② 清理 `golden/desktop2`，仅保留显式采集的 `shot-200/230/260.png`（三者 crop 两两 ratio=0.0000）；③ 规则强化（V3b）：golden 必须由 `--update-golden` 在**稳定态**显式采集，禁止比对过程隐式生成。
- **复核**：清理后 `op009-c3-final`（235 s，`200,225,f2@85`）PASS —— t=200 `match ratio=0.0000`（changed 4/124785），t=225 `missing`；串口 686 行、STATUS 11、panic 0。
