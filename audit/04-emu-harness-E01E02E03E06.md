# EMU-03 验证链扩展：E-01 / E-02 / E-03 / E-06（离线）

- 日期：2026-12-12
- 分支/提交：`emu/harness-golden`（base `faa6ee0`）；验证链改动 `0e1ae91`
- 性质：**离线验证**（EMU-03 + opt-in 验证链扩展）。不改固件源码、不改 `Libs/`、无 TEMP 注入、无真机/OTP 操作；run/golden 产物全部在仓外 `out/`
- 前置：`06-emu03-graphics-keys.md`（EMU-03 V1/V2/V3）、`03-design-OP-009-C4C6.md`（C4-b/C4-c 循环语义）、`03-design-OP-017.md`（ON+F5 组合）
- 环境：`build/System/ExistOS.sys`（4,658,624 B，注入 sha256 前缀 `5c41baed…`）+ `build/OSLoader/rom.bin`（98,956 B）；CMake/Ninja Release、`SOURCE_DATE_EPOCH=1700000000`、`cmake --build` 0 error；EmuGII `D:\tools\existos-dev\EmuGII`；Python 3.12 + Pillow 12.3.0；主机 16 核/15 GB（并行 QEMU ≤7）

## 0. 结论速览

| 编号 | 结论 | 一句话证据 |
| :--- | :--- | :--- |
| E-01 | **PASS（可勾掉）** | 单次 ENTER 17/17 成功（hold 180/300/600/900 ms 均 100%），双注入 2/2 |
| E-02 | **PASS（可勾掉）** | 单 run 320 s 覆盖桌面/KhiCAS/文件管理器/Device Maintenance 四种界面（`e02-multiwindow-d` PASS） |
| E-03 | **PASS（已完成；golden 已入库）** | 新集 `e03-khicas-260` 4 帧，二次校验 2 run 各 4/4 match、ratio 全 0/116289；2026-12-26 仓内复验 `e03-shipped-r01` PASS |
| E-06 | **PASS（可勾掉）** | `--seconds 468` 单 run 8/8 suspend+resume，串口 STACK 8/8、`Ovf=0`、panic 0 |

## 1. 验证链改动（opt-in，默认行为不变）

`0e1ae91`（`verification/emu03_visual.py`，1 file changed, +58/-1）：

| 参数/语法 | 语义 | 默认 |
| :--- | :--- | :--- |
| `--expect-marker TEXT=N`（可重复） | 断言某串口标记出现次数；结果进 `result.json` 的 `expect`，缺一即 FAIL | 不启用（`expect: null`） |
| `combo:K1+K2@<sec>` + `--combo-gap-ms` | `K1` 按下 → 间隔 gap 后按 `K2`（hold 仍用 `--key-hold-ms`）→ 释放两者；用于 ON+F5 这类“前缀键需保持按住”的组合 | gap 1200 ms；无 `combo:` 动作时行为不变 |

默认行为不变证据：`e01-gate-modified`（285 s、标准 schedule `f2@142,200,230,260`、**不带任何新参数**，改后脚本）PASS——`desktop2` 3 帧 ratio 0.0000、refdiff 全 0、`changed 0/116289`、markers 与基线一致（Booting 2 / System Booting 1 / SYSTEM STATUS 1 / VM Enable 1 / Panic 0）；`result.json` 仅多出可选字段 `expect: null`，不参与判定。

## 2. E-01 按键注入稳定性（EMU-03 V2）

方法：统一 schedule `f2@142,175,enter@<t>,<shot>`；判据为截图 **KhiCAS 横幅**（`png_sha256` 前缀 `38bb176c…`、refdiff 0.246403），串口 `KhiCAS STACK ADDR` 只作副证据；对照 `--key-hold-ms` 180/300/600/900 与双注入。

| 组 | hold(ms) | N | 截图判据成功 | 串口 STACK 标记 |
| :--- | ---: | ---: | :--- | :--- |
| h600（batch A/B） | 600 | 10 | **10/10** | 9/10 |
| h180（batch C） | 180 | 3 | **3/3** | 3/3（expect） |
| h300（batch C） | 300 | 3 | **3/3** | 3/3（expect） |
| h900（batch D） | 900 | 1 | **1/1** | 1/1（expect） |
| 双注入 `enter@180,enter@193` | 600 | 2 | **2/2** | 2/2（expect） |
| **单次合计** | 180-900 | **17** | **17/17** | 16/17 |

- 按 rule of three，17/17 的 95% 置信下限约 0.82（失败率上限约 18%），不能宣称“绝对不丢键”；但**加长按住没有收益**：180 ms 与 900 ms 同样 100%，历史 `c4b-02` 的 600 ms 丢键更像宿主/模拟器调度抖动而非按住时长不足。
- 串口 `KhiCAS STACK ADDR` 本身不是 100%（9/10），与 OP-009 文档“有时无标记”一致 ⇒ **门禁以截图为准**；需要串口证据的用例加 `--expect-marker`，但不宜把该标记设为硬门禁。

结论：E-01 可勾掉。推荐参数：`--key-hold-ms 600`（留余量且与既有门禁一致）；对长 schedule 的关键单次按键用“双注入”（间隔 10-15 s 重发一次，2/2 通过），并以截图判据兜底。

## 3. E-02 长时序 / 多窗口截图（EMU-03 V4）

旗舰用例 `e02-multiwindow-d`（**PASS**）：

```text
python verification/emu03_visual.py --tag e02-multiwindow-d --seconds 320 --schedule \
  "f2@142,175,enter@182,205,shift@215,esc@217,home@222,224,226,228,240,f5@250,265,combo:esc+f5@280,300,315" \
  --golden-set desktop2 --diff-crop "22,190,553,409" --diff-ref shot-200.png \
  --key-hold-ms 600 --combo-gap-ms 1200 --expect-marker "KhiCAS STACK ADDR=1" --qmp-port 43470
```

结果：PASS；`serial_lines=709`；9 shots / 8 distinct；refdiff 时间线 `t175=0`（桌面）→ `t205=0.2464`（KhiCAS 横幅）→ `t224/226/228/240=0.0015`（恢复桌面）→ `t265=0.0736`（文件管理器）→ `t300/315=0.8697`（Device Maintenance Menu，两帧同图）；`expect` STACK got=1；markers Booting 2 / System Booting 1 / SYSTEM STATUS 8 / VM Enable 1 / Panic 0。

| run | seconds | shots/distinct | serial_lines | 覆盖界面 | verdict |
| :--- | ---: | :--- | ---: | :--- | :--- |
| `e02-multiwindow-a` | 320 | 6/5 | 502 | 桌面 → 文件管理器 → “Shutting down” → Delete Folder 确认框 | PASS |
| `e02-filemgr-devmenu` | 255 | 4/3 | 297 | 桌面 → 文件管理器（ON+F5 未成立，见下） | PASS |
| `e02-devmenu-probe2` | 230 | 3/2 | 464 | 桌面 → Device Maintenance Menu | PASS |
| `e02-multiwindow-c` | 320 | 9/8 | 731 | 桌面 → KhiCAS → 桌面 → 文件管理器 → 维护菜单 | FAIL*（仅 golden 配置冲突，证据完整） |
| `e02-multiwindow-d` | 320 | 9/8 | 709 | 同上四界面 | **PASS** |

\* `e02-multiwindow-c` 的 shot 时刻 t=200 撞上 `desktop2/shot-200.png`（桌面 golden），画面为 KhiCAS ⇒ golden mismatch；改为 shot@205 后同一 schedule 即 PASS（`e02-multiwindow-d`），属调度配置错误而非固件/工具缺陷。

界面 / 帧对照（crop `22,190,553,409`，参照桌面 `desktop2/shot-200.png`）：

| 画面 | ratio | 帧 sha256 前缀 |
| :--- | ---: | :--- |
| 桌面（冷启动后） | 0.000000 | 随时刻变化（时钟） |
| KhiCAS 横幅（1.6 GPL 提示） | 0.246403 | `38bb176c35…`（与 OP-036 候选帧逐字节相同） |
| KhiCAS RAD shell（恢复后再进） | 0.089295 | `c390cc8f30…` |
| 文件管理器（Exist OS 根目录） | 0.069723 / 0.073627 | 随时钟/焦点变化 |
| “Shutting down” 关机画面 | 0.175408 | — |
| “Delete Folder / Press ENTER to confirm.” | 0.212660 | — |
| Device Maintenance Menu | 0.869713 | `40f088fe…`（t300=t315） |
| 恢复后桌面 | 0.001462（170/116289） | 随时钟变化 |

关键坑（可直接补进 `06-emu03-graphics-keys.md`）：

- 普通 UI 中 `shift`+`esc`(ON) = OFF → 进入 “Shutting down”（`e02-a` t255 ratio 0.1754）；只有 KhiCAS 挂起态 `shift+esc` 才是恢复组合，普通 UI 不要用。
- **ON+F5 必须 ON 按住期间按 F5**：旧的“先 esc 600 ms 再 f5”停在文件管理器（`e02-b`）；`combo:esc+f5@280 --combo-gap-ms 1200` 一次成功（`e02-d` t300 ratio 0.8697）。
- 维护菜单 / 关机画面是终态，必须放在 schedule 末尾（维护菜单只有 F3 退出且会 reboot）。
- 长于 300 s 的时序在 `--seconds 320/468` 下稳定（本文件 E-02/E-06）。

结论：E-02 可勾掉；`e02-multiwindow-d` 可作常备多窗口用例。

## 4. E-03 golden 集扩容（EMU-03 V5）

- 新集名 **`e03-khicas-260`**（不覆盖 `desktop2`），生成命令（315 s，显式 `--update-golden`）：

```text
python verification/emu03_visual.py --tag e03-golden-gen --seconds 315 --schedule \
  "f2@142,200,230,260,enter@265,300" \
  --golden-dir D:/github/HP39GLL/out/emu03/golden --golden-set e03-khicas-260 --update-golden \
  --diff-crop "22,190,553,409" --key-hold-ms 600 --qmp-port 43474
```

- 落盘路径：`verification/golden/e03-khicas-260/`（**2026-12-26 入库**；原生成副本在 `out/emu03/golden/e03-khicas-260/`）

| t | 内容 | bytes | sha256 |
| ---: | :--- | ---: | :--- |
| 200 | 桌面（稳定态） | 23,198 | `9f556b2bcf99f6ac619bc44fc7b4da06b885b52c363274eec5d483f7d2b1ff0d` |
| 230 | 桌面（同上像素） | 23,198 | 同 shot-200 |
| 260 | 桌面（全帧差在 crop 外：时钟/状态栏；crop ratio 对 200 = 0） | 23,207 | `e4cbf0b7…` |
| 300 | KhiCAS 横幅 | 20,966 | `38bb176c35dc97c88ab767e616e617ed31d1ba2d26ad1050db28026e3260abd1` |

- KhiCAS 帧与 `out/op036/shots/emu03-khicas-banner.png` **逐字节相同**（`sha256sum` 两文件同 hash，即 OP-036 记录的 `38bb176c…`）。
- 复核（无 `--update-golden`）：`e03-verify-r01` / `e03-verify-r02` 各 4/4 `match`，**ratio 全 0（changed 0/116289）**，PASS（serial_lines 各 677）。
- V3b 语义不变：缺帧仍是 `missing` 且不隐式落盘，只有显式 `--update-golden` 才写。

结论：E-03 已完成；golden 集已于 2026-12-26 入库（`verification/golden/e03-khicas-260/`，manifest 登记 4 帧 hash）；仓内复验 `e03-shipped-r01` 4/4 match、ratio 0/116289、PASS（git_dirty=false）。

### 4.1 2026-12-26 入库与仓内复验

- 入库文件：`verification/golden/e03-khicas-260/shot-{200,230,260,300}.png`（PNG sha256 与 §4 表一致）；`verification/golden/manifest.json` 增加 `e03-khicas-260` 四个条目（共 7 帧）；`verification/README.md` 删除“仓外、不入库”描述并给出复现命令。
- 复验命令：`python verification/emu03_visual.py --tag e03-shipped-r01 --seconds 315 --schedule "f2@142,200,230,260,enter@265,300" --golden-set e03-khicas-260 --diff-crop "22,190,553,409" --key-hold-ms 600`
- 复验结果：**PASS**（`git_head=2ba2f8c`、`git_dirty=false`、serial_lines=685、shots=4、distinct_frames=3、actions `f2@142`/`enter@265`）；golden 4/4 `match`、`ratio=0.0000`（changed 0/116289）；markers `Booting...`=2、`System Booting...`=1、`SYSTEM STATUS`=9、`Virtual Memory Enable.`=1，五项负向标记全 0。证据：`out/emu03/runs/e03-shipped-r01/result.json`（原 `e03-verify-r01/r02` 两次独立 4/4 记录仍有效）。

## 5. E-06 C4-b 8 循环

- `--seconds 468`（突破原先 300 s 假设），循环周期 34 s：`enter@180+(i-1)*34` → +10 s 截图 → `shift`,`esc`,`home×4` 退出 → +30 s 截图；8 循环共 17 张截图。
- **PASS**：`serial_lines=970`（原始 1000 行），`KhiCAS STACK ADDR` **8/8**（全部 `02030b40`），markers `SYSTEM STATUS=10`、`Booting...=2`、panic 0；19 组 `Key Stats`，`Capt≈Evt`、`Ovf=0`。
- 帧证据：t190 首循环 KhiCAS 横幅（0.2464）；t224/258/…/428 为 KhiCAS RAD shell 同帧（0.089295，`c390cc8f30…`）；t210/244/…/448 为恢复后桌面（0.001462 = 170/116289）。即 8/8 enter 与 8/8 resume 都有独立帧证据。
- 限制：冷启动到桌面约 182 s + 8×34 s ≈ 454 s，单 run 需 ≈460-470 s；harness 若强制 300 s 上限则只能分片，而每片都要重新冷启动（≈182 s），**分片不可行 ⇒ 应提高单 run `--seconds` 上限**。
- 残余：该 run 未带 `--expect-marker`，STACK 8/8 为事后串口统计；正式门禁建议加 `--expect-marker "KhiCAS STACK ADDR=8"`。

结论：E-06 可勾掉（附注：单 run 上限需放宽到约 470 s，或用 468 s 专用用例）。

## 6. 对 `09-device-pending.md` §2 的建议

| 编号 | 建议 | 说明 |
| :--- | :--- | :--- |
| E-01 | ✅ 可勾掉 | 17/17 截图成功、180-900 ms 无差异；推荐 `--key-hold-ms 600` + 关键步双注入；串口标记不作硬门禁 |
| E-02 | ✅ 可勾掉 | `e02-multiwindow-d` PASS（320 s，四界面 8 distinct 帧）；`combo:` + `--combo-gap-ms` 解决 ON+F5 |
| E-03 | ✅ 已完成（golden 已入库） | 新集 `e03-khicas-260`（4 帧，含 KhiCAS 横幅 38bb176c…），`verification/golden/e03-khicas-260/`；2026-12-26 仓内 `e03-shipped-r01` 复验 PASS（ratio 0） |
| E-06 | ✅ 可勾掉 | 468 s 单 run 8/8，STACK 8/8、Ovf=0；需放宽 `--seconds` 上限 |
| E-04 / E-05 | 未涉及 | 需 TEMP 注入，属其它 worker scope |

## 7. 残余风险与噪音

- `serial.log` 偶有非 UTF-8 字节（本批 4 个 run 被 `ops grep/read` 判 invalid-encoding）；判读请用 `result.json` 的 `markers` / `expect` / `refdiff`。
- 维护菜单 ratio 0.8697 与 OP-017 记录的 ≈0.175 不同：OP-017 以“进入前桌面帧”且旧 build/crop 为参照；本文件以本 build `desktop2/shot-200.png` 为参照，并人工判读 `e02-devmenu-probe2/shot-205.png` 确为 Device Maintenance Menu。
- E-01 失败率 95% 上限约 18%（n=17），长时用例建议关键步骤双注入 + 截图判据。
- 产物路径：run 在 `D:\github\HP39GLL\wt\out\emu03\runs\<tag>\`（`result.json`/`serial.log`/`shot-*.png`）；批处理脚本 `D:\github\HP39GLL\out\emu03\wt-batch{A,B,C,D,E}.sh`；stdout `D:\github\HP39GLL\out\emu03\wt-worker\<tag>.out`；golden 在 `D:\github\HP39GLL\out\emu03\golden\`。
