# ExistOS 固件优化：阶段 5 收口总结（实施、门禁与遗留）

> 仓库 `ExistOS-For-HP39GII`｜分支 `build-125-opt`｜HEAD `b3031c8`｜2026-11-30
> 基线：`af62335`（`upstream/build-125` 与 `tag build-125` 仍指向它，**零改动**）
> 状态：**55 commits ahead**；阶段 5 批准范围（方案 A）已全部实施并合并；工作区干净、C 源码 TEMP 标记 0、未合并 `opt/op-*` 0。

## 1. 阶段 5 实施总表

| OP | 问题 | 固件 commit | 改动 | 门禁（clean build / EMU） | 主要证据 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| OP-001 | MSC 应用层边界（INQUIRY/LBA40/返回值） | `fca3aa2` | `msc_disk.c` 等 | 0 err/9 warn；EMU-02 PASS | `03-design-OP-001.md` |
| OP-002 | MTD 超时重试死循环 | `63caa01` | `mtd_up.c` | 0/9；EMU-02 PASS | `03-design-OP-002.md` |
| OP-003 | GPMI psense 完成判定错链 | `95f8133` | `stmp_gpmi.c` | 0/9；EMU-02 PASS | `03-design-OP-003.md` |
| OP-004 | `VM_Unconscious` 写字符串字面量 | `8220f95` | `vectors.c`/`start.c`/`vmMgr.c` | 0/9；EMU-02 PASS | `03-design-OP-004.md` |
| OP-005a | 慢速 SWI 队满静默丢 | `4d75862` | `llapi.c` 等 | 0/9；EMU-02 PASS；`Drops` 可读 | `03-design-OP-005a.md` |
| OP-006 | 缺页 8 个出入/出口 | `84c93da` | `vmMgr.c`/`vectors.c`/`llapi.c`/`start.c` | 0/9；EMU-02 PASS；TEMP 注入 A/B | `03-design-OP-006.md` |
| OP-006b | 缺页/队列计数采样通道 | `ff9408e` | `start.c` | 0/9；EMU-02 PASS | `03-design-OP-006.md` |
| OP-007 | binBuf 与 VM 页缓存解耦 + offset/短读写 | `c2b2af6`+`1054438` | 3 文件 +42/-22 | 0/9；EMU-02 PASS；EMU-03 0.0000；TEMP 别名 A/B | `03-design-OP-007.md` §13 |
| OP-008 | UI 堆/字符串安全批修 | `b82ba80`+`5eb5ecc` | `UICore.h/.cpp`（GBK） | 0/9；EMU-03 match 0.0011→后续 0.0000 | `03-design-OP-008.md` |
| OP-009 | 显示帧缓冲生命周期/异步 flush 解耦 | `86da719`+`c0bb0bd` | `display_up.c`/`llapi.c`/`SystemUI.c` 等 | 0/9；EMU-02 PASS；golden 0.0000 | `03-design-OP-009.md` |
| OP-009c | P0 回归：挂起期同步 flush 也被丢弃 | `8a181fe` | `display_up.c` +8/-2 | 0/9；C4-a `Drops` 33,401→**0** | `03-design-OP-009-C4C6.md` §13 |
| OP-009d | 恢复后背景堆残留 → 细线残差 | `235576b` | `UICore.h` +14、`UICore.cpp` +1 | 0/9；EMU-03 0.0000；C4-b 0.0183→**0.0015** | `03-design-OP-009d.md` §7 |
| OP-010b | ZRAM OOM 回退与不可压缩直存（含对齐根因修复） | `aa80359` | 4 文件 +187/-24 | 0/9；EMU-02+EMU-03 双 PASS；TEMP A/B/C | `03-design-OP-010.md` §15 |
| OP-032 | 显示性能：脏行聚合/批量窗口/状态栏整行/忙等可观测 | `d915de5`+`e1de985` | 10 文件 +236/-47 | 0/9；EMU-02 PASS；EMU-03 0.0000；KhiCAS `Drops` 0 | `03-design-OP-032.md` §14 |
| OP-039 | 可观测性收尾（栈水位/tick/堆/ZRAM 计数） | `99eff8e`+`69ad475`+`c468c62` | 6 文件 +223/-0 | 0/9；EMU-02 PASS；`OP039_ENABLE=0` 体积=基线 | `03-design-OP-039.md` §13 |

配套验证链（仓外）：`EMU-01`（镜像注入全链路，`04-emu01-fullchain.md`）、`EMU-02`（统一门禁 `out/emu02/emu02.ps1`）、`EMU-03`（QMP 截图+键盘注入+像素 golden，`out/emu03/emu03.py`）。

## 2. 阶段 5 的两次「门禁救回」

1. **OP-010 曾整体回退（`9281348`）**：EMU-02 无法发现 loader 侧 `ZRAM_SLOT_MASK (~7u)` 破坏 TLSF 指针（本仓库 TLSF 仅 word 对齐），guest 出现 `[MEMORY UNMAP]`。改为 `~3u` + `ZRAM[] aligned(4)`（OP-010b）后修复；教训：**guest 可见的行为回归必须加 EMU-03 golden，不能只信 EMU-02 标记**（已写入 `03-design-OP-010.md` §14）。
2. **OP-009b 曾引入 P0 回归**：挂起闸门把**同步** flush 也拒收，KhiCAS 进入后每行 flush 全丢（EMU 实测 `Drops`=33,401、画面停在桌面）。OP-009c 以 `disp_suspended && !block` 修复，C4-a 验证 `Drops` 全程 **0**。

## 3. 可观测性实测摘要（当前镜像，EMU）

- 栈水位：loader 15 任务首轮 min `Battery Mon 153/260`、`VM Svc 151/260`、`Display Svc 155/260`；guest `.sys_stack` `IRQ 72/1280`、`SVC 20/2816`。
- tick/队列：`TickGen` 持续增长、`TickSkip:0`；`IRQMax:32`（启动突发后不再增长）、`IRQResetDrop:0`。
- 内存/压缩：`ZRAM:22704/94208`（Cr≈14–21%）、`HeapMin` 稳定、`ZOOM/ZOOMp/SwpOut/SwpIn` 正常路径全 0。
- 显示（OP-032 后，桌面空闲 3 s 采样）：`Flush` 每次 +3–4、`FlushKB` 每次 +16 KB（≈4 KB/次），`RectMax:32512`；KhiCAS 1bpp 路径 `Drops`=0。
  - **实测空闲率**（`op009d-golden`，TickGen 1251→6279 窗口）：≈**1.3 次 flush/s、≈4.5–5.5 KB/s**。
- 缺页：`PF Stats E:889 P:0 D:0 VRAM:500 VROM:385`（正常负载无 D 类缺页）。

### 3.1 OP-032 批量绘制 A/B 实测（2026-11-30）

**方法**：同一镜像、同一 EMU-03 日程（`f2@142,200,230`，260 s），仅把 `UI_Display` 的 `batch_enabled` 临时置 `false`（等价 OP-032 之前「每个绘图原语一次全宽 flush」），TEMP 标记提交前归零；两组均 clean 状态可复现（EMU-03 golden t=200/230 均 `0.0000`，屏幕内容一致）。

| 指标（loader `Disp Stats`，boot→CreateUI→首屏绘制完成，TickGen≈1250） | 批量关闭（pre-032 等价） | 批量开启（OP-032） | 变化 |
| :--- | :--- | :--- | :--- |
| `Flush`（SWI 次数） | **554** | **11** | **−98.0%** |
| `FlushKB`（传输字节） | **969 KB** | **128 KB** | **−86.8%** |
| `RectMax` | 32,512 | 32,512 | 全屏单次上限一致 |
| `LCDWaitTO`（驱动忙等超时计数） | 55,270 | 26,061 | −52.8% |
| `Drops` / `Max` | 0 / 0 | 0 / 0 | 无回归 |

- 「首屏绘制 **554** 次 flush」与设计估算「控制台整屏 ≈660 SWI」同量级，交叉验证了解析模型。
- 空闲稳态（批量开启）：≈**1.3 flush/s、≈5 KB/s**；批量关闭下的空闲稳态无法在同日程内取样（loader 状态输出在 guest 接管后停止），登记为取证局限；但 boot/首屏这一最大流量场景已覆盖。
- 证据：`out/emu03/runs/{op032-meas-off,op032-meas-on}/`（含 `serial.log`、`result.json`、截图）；回收：`batch_enabled` 已还原为 `true`，`TEMP_OP032` 命中 0、`git status` 干净。

## 4. 遗留项（按优先级）

| 编号 | 项 | 状态/建议 |
| :--- | :--- | :--- |
| V1 | OP-009d 后仍余 170 px（LCD 左侧 x≈10/11 的 1–2 px 竖边，ratio 0.0015） | 已达标（≤0.005）；如需 0.0000，先填背景并整屏 flush 一次，或核对 `refreshWindow()` 边框覆盖范围 |
| V2 | C4-b 退出不稳定：SHIFT+ON 后需连按 HOME，偶发丢键/KhiCAS `memory error` | 既有 KhiCAS 键序问题，非 OP 引入；建议独立 OP-009e（状态机+键序），真机确认 |
| V3 | KhiCAS 96 KiB 栈语义与 32.5 KB 虚屏 | 设计结论：guest 堆内，OSLoader 0 B 可回收；未实施（OP-036） |
| V4 | 真机验证（USB MSC/显示/KhiCAS 退出/掉电） | 需硬件，EMU 不能覆盖 |
| V5 | 对外 PR 物料 | `out/pr/` 为旧版（23–30 commits）；当前 55 commits 需重建，**只生成不推送** |

## 5. 44 条 OP 候选取舍

- **已实施并合并**：OP-001、002、003、004、005a、006（含 006b）、007、008、009（含 009b/009c/009d）、010（经 010b 修复）、032、039。
- **验证/工具类已完成**：EMU-01/02/03/04、OP-009 C4-b/C5/C6 验证（无固件改动）。
- **未纳入阶段 5 批准范围（保持候选）**：OP-005b、011–031、033–038、040–044。其中 OP-036/040 的「可回收内存」结论已被 OP-007 设计吸收（guest 堆 0 B 对 loader）；OP-033/034/035/037/038 建议后续按 ROI 单独评审。
- **排除**：`opt/from-build125`（devkit/启动提速实验线）不合并；`main`、`perf/*` 分支未触碰。

## 6. 证据索引（仓外，不提交）

- EMU-02：`out/emu02/runs/{op009c-final2,op039-final3,op039-final5,op010-final,op010b-fixed,op010b-tempA,op010b-tempB,op010b-tempC,op010b-final,op032-final,op032-smoke,op007-final,op009d-final}`
- EMU-03：`out/emu03/runs/{op009c-golden,op009c-c4a-05,op009-c4b-probe1,op009-c4b-run1,op009-c4b-run2,op032-golden1,op032-golden2,op032-golden4,op032-khicas,op007-golden,op010b-golden,op009d-golden,op009d-c4b-p1,op009d-c4b-mc1,op009d-c4b-mc2}`
- golden 集：`out/emu03/golden/desktop2/`（shot-200/230/260；crop `22,190,553,409`）

## 7. 维护约定（阶段 5 期间踩坑固化）

1. **git 必须用原生 `C:\Program Files\Git\cmd\git.exe`**：PATH 前置 `C:\msys64\usr\bin` 的 shell 里 msys git 不认 `core.autocrlf=true`，会把全仓报成 modified。
2. **GBK 文件**（`UICore.cpp`、`SystemUI.c`、`UI_Chinese.h`）只能字节级编辑；`UICore.h`/`TASKS.md` 等为 UTF-8（LF blob / CRLF worktree）。
3. `git add` 后核对 `git diff --cached --numstat`；异常整文件 diff 用 `git hash-object -w --path=` + `git update-index --cacheinfo` 修复，`git ls-files --eol` 复查 `i/lf w/crlf`。
4. 提交身份：`-c user.name=hh127 -c user.email=68107647+hh127@users.noreply.github.com`。
5. EMU 门禁：loader boot 到 guest 需 ~90 s+，断 guest 标记用 `-Seconds 110~120`；EMU-03 stable-state 用 `f2@142` 后截图；TEMP 注入必须还原并确认命中 0。
