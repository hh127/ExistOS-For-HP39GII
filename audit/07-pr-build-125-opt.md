# PR：`build-125-opt` — 审计驱动的固件修复 + 3 条验证链（阶段 5 完整版 v5）

> 状态：**评审就绪（可合并）** ｜ 生成时间：2026-12-01（Asia/Shanghai；v5，OP-009e 收口）  
> 基线：`af62335`（`upstream/build-125` = `tag build-125`，**零改动**） ｜ 代码头：`cff64fb`（分支 `build-125-opt`，**61 commits**；含本 PR 文档 commit 后共 62）  
> 仓库：`ExistOS-For-HP39GII` ｜ 平台：HP 39gII（STM32/STMP3770 + FreeRTOS + 自研 VM/UI）

## 1. 摘要

本 PR 把阶段 0–2 审计（44 条 OP、275 项风险）中优先级最高的缺陷族与阶段 5 的性能/可观测性改进做成**逐点独立、可单独回滚**的 commit，并配套 **EMU-01/02/03** 三条可复现验证链（全链路启动、统一回归门禁、图形/按键/像素 golden）：

| 类别 | 内容 |
| :--- | :--- |
| 正确性 | **OP-001** MSC 边界、**OP-002** MTD 重试死循环、**OP-003** GPMI psense 错链、**OP-004** panic 字面量、**OP-005a** 慢速 SWI 丢帧可见化、**OP-006/006b** 缺页出口收口+计数、**OP-007** binBuf 解耦+offset/短读写、**OP-008** UI 堆/字符串安全、**OP-009/009b/009c/009d** 显示帧缓冲生命周期（含挂起/恢复回归与残差修复）、**OP-010b** ZRAM OOM 回退与不可压缩直存、**OP-009e** KhiCAS 退出路径观测与入口键锁存复位 |
| 性能 | **OP-032** 脏行聚合+批量窗口+状态栏整行+忙等可观测 |
| 可观测性 | **OP-039** loader 任务栈水位 / `.sys_stack` 水位 / tick 丢弃 / 堆低水位 / ZRAM·swap 计数 / 统一统计行；**OP-009e** 键盘事件/捕获/溢出与 KhiCAS 退出标记 |
| 验证链 | **EMU-01**（fixture 注入全链路）、**EMU-02**（统一门禁：构建→注入→限时冒烟→标记断言→JSON）、**EMU-03**（QMP 截图+键盘注入+稳定态像素 golden） |

## 2. 变更规模

- **61 个 commit**（含本 PR 文档 commit 后 62）：**23 个有效固件 commit**（含 1 个 review cleanup）+ 1 对已抵消的 OP-010 试验/revert（净零）+ **36 个验证链/文档 commit**。
- **总 diff**：62 files **+9,973 / −241**；其中**代码 29 files +1,320 / −240**（`OSLoader/` 17 files、`System/` 11 files、根 `llapi_code.h`），另有 `AGENTS.md`（+130）与 `.gitignore`（+4/−1）为文档/仓库配置，`audit/` 为设计/实施记录。
- **二进制影响**（相对基线 `af62335` 的 clean 产物）：`ExistOS.sys` 5,274,932 → **5,277,756 B（+2,824）**；`rom.bin` 93,012 → **96,316（+3,304）**；`OSLoader.sb` 93,248 → **96,544（+3,296）**；`rom.elf` dec 484,189 → **484,083（−106，RAM 未增）**。
- 编码/换行：29 个代码文件全部 `i/lf w/crlf`；`UICore.cpp`、`SystemUI.c` 为 **GBK**，以字节级编辑，未改变编码。

## 3. 逐 OP 摘要（commit / 门禁 / 实测）

| OP | 固件 commit | 改动要点 | 门禁与实测 | 回滚 |
| :--- | :--- | :--- | :--- | :--- |
| OP-001 | `fca3aa2` | MSC INQUIRY/命令缓冲/LBA40/返回值边界 | 0 err/9 warn；EMU-02 PASS | `git revert fca3aa2` |
| OP-002 | `63caa01` | MTD 超时重试上限，超时视为失败并按 0x0E0E0E0E 完成 | 0/9；EMU-02 PASS | 同上 |
| OP-003 | `95f8133` | GPMI 写/擦 psense 完成判定链修正 | 0/9；EMU-02 PASS | 同上 |
| OP-004 | `8220f95` | panic 路径不再写字符串字面量 | 0/9；EMU-02 PASS | 同上 |
| OP-005a | `4d75862` | 慢速 SWI 队满计数+失败回写 guest | 0/9；EMU-02 PASS；`SWI Queue Drops` 可读 | 同上 |
| OP-006/006b | `84c93da`,`ff9408e`,`8884ab5` | 缺页 8 个出入/出口统一收口；IRQ 挂起可见；计数采样通道 | 0/9；EMU-02 PASS；TEMP 注入 A/B | 逐 commit revert |
| OP-007 | `c2b2af6`,`1054438` | binBuf 私有 32 KiB（与 VM 页缓存解耦）+ VROM 128 页 + offset/短读写/编译期断言 | 0/9；EMU-02 PASS；EMU-03 0.0000；TEMP 别名 A/B 复现旧缺陷 | 后→前 revert |
| OP-008 | `b82ba80`,`5eb5ecc` | UICore 标题/GBK 缓冲、文件管理器路径/名字边界与分配检查 | 0/9；EMU-03 0.0000 | 后→前 revert |
| OP-009/009b/009c/009d | `86da719`,`c0bb0bd`,`8a181fe`,`235576b` | 显示队列悬垂/永久阻塞/UAF/撕裂/挂起闸门/计数；**009c** 同步 flush 被误拒的 P0 回归；**009d** 恢复后缓冲未初始化残差 | 0/9；EMU-02 PASS；EMU-03 0.0000；C4-a `Drops` 33,401→**0**；C4-b 恢复帧 0.0183→**0.0015** | 后→前 revert |
| OP-010 | `8ded3af` → revert `9281348` | ZRAM 事务化/直存/溢出的首版（试验对，净零，**不要合入**） | 被 EMU-03 抓出 guest MEMORY UNMAP → 回退 | 已抵消 |
| OP-010b | `aa80359` | ZRAM 写回事务化、不可压缩页直存、池满 swap 溢出、错误码/计数（根因：槽位掩码 8B↔TLSF 4B 对齐） | 0/9；EMU-02+EMU-03 双 PASS；TEMP A/B/C 覆盖 OOM 复现/溢出/直存 | `git revert aa80359` |
| OP-032 | `d915de5`,`e1de985` | guest 侧脏行位图+全宽行带批量+时钟/指示器优化+KhiCAS 脏行；loader 侧指示器整行写+flush 计数+LCD 忙等计数 | 0/9；EMU-02 PASS；EMU-03 0.0000；KhiCAS `Drops`=0；**实测首屏 flush 554→11（−98.0%）、969→128 KB（−86.8%）** | 后→前 revert |
| OP-039 | `99eff8e`,`69ad475`,`c468c62` | loader 15 任务栈水位、`.sys_stack` 水位、tick skip/LLIRQ 深度、HeapMin、ZRAM/swap 计数、统一统计行（`OP039_ENABLE` 可关） | 0/9；EMU-02 PASS；`OP039_ENABLE=0` 体积=基线 | 后→前 revert |
| OP-009e | `8865f62` | loader 键事件/捕获/队长计数；KhiCAS 键/退出标记；进会话前清 SHIFT 锁存 | 0/9；EMU-02 PASS；EMU-03 0.0000；C4-b 2/2 退出、`Evt==Capt`、`Ovf`=0 | `git revert 8865f62` |

> 每个 OP 的完整缺陷证据、方案 M1–Mn、决策 D1–Dn、A/B 与遗留项见 `audit/03-design-OP-*.md` 的「实施记录」章节；汇总见 `audit/05-stage5-wrapup.md`。

## 4. 验证矩阵（最新门禁）

| 项 | 命令/tag | 结果 | 证据 |
| :--- | :--- | :--- | :--- |
| clean build | 删 `build/` 后 `cmake --build` | **0 error / 9 warning（=基线）**，10 s；`sys` 5,277,756 B | `out/emu02/runs/op009e-final2/build.log` |
| 统一回归门禁 | EMU-02 `-Tag op009e-final2 -Seconds 120` | **PASS**：Booting 2 / SysBooting 1 / STATUS 6 / VMEnable 1；panic·timeout·psense·noSystem·interrupted = 0；449 行 | `out/emu02/runs/op009e-final2/result.json` |
| 稳定态像素 golden | EMU-03 `-Tag op009e-golden2`（`f2@142,200,230`，crop `22,190,553,409`） | **PASS**：t=200/230 `ratio=0.0000` | `out/emu03/runs/op009e-golden2/` |
| KhiCAS 进出/恢复 | EMU-03 `op009e-c4b-final`（430 s，两循环） | **2/2 退出成功**；`Quit: enter/done` 成对；`Evt==Capt 18/18`、`Ovf:0`；恢复桌面 **0.0015** | `out/emu03/runs/op009e-c4b-final/` |
| 显示挂起/恢复 | EMU-03 C4-a `op009c-c4a-05` | KhiCAS 显示正常，`Drops` 全程 **0**（修复前 33,401） | `out/emu03/runs/op009c-c4a-05/` |
| 显示恢复残差 | EMU-03 C4-b `op009d-c4b-p1` / `-mc2` | 两次独立循环恢复帧 **0.0015**（≤0.005），原 0.0183–0.0184 | `out/emu03/runs/op009d-c4b-p1/`、`…-mc2/` |
| OP-032 A/B 实测 | EMU-03 `op032-meas-off` / `-on`（仅 `batch_enabled` 开关） | 首屏 `Flush` **554→11**（−98.0%）、`FlushKB` **969→128**（−86.8%）、`LCDWaitTO` 55,270→26,061 | `out/emu03/runs/op032-meas-off/`、`…-on/` |
| KhiCAS 帧绘制 | EMU-03 `op032-khicas` | `Drops`=0、`Flush:44 / FlushKB:284`、Xcas 文本正常 | `out/emu03/runs/op032-khicas/` |
| OP-010b OOM | EMU-02 `op010b-fixed` / `-tempA` / `-tempB` / `-tempC` | 修复后无 fault；关修复可复现 `Access Invalid 01006c06`；溢出 `SwpOut:134 SwpIn:119`；直存 `Raw:152` | `out/emu02/runs/op010b-*` |
| OP-009c 回归热修 | EMU-02 `op009c-final2` | PASS（0 err/9 warn，99 行） | `out/emu02/runs/op009c-final2/` |

## 5. 提交清单（按序，`git am` 可直接重放）

| # | commit | 类型 | 标题 |
| :--- | :--- | :--- | :--- |
| 1 | `fca3aa2` | 固件 | msc: harden MSC callbacks against untrusted USB host input (OP-001) |
| 2 | `63caa01` | 固件 | mtd: bound MTD operation retries on timeout (OP-002) |
| 3 | `95f8133` | 固件 | gpmi: fix psense error-descriptor comparison for write/erase (OP-003) |
| 4 | `8220f95` | 固件 | panic: stop writing into string literals in VM_Unconscious (OP-004) |
| 5 | `4d75862` | 固件 | llapi: make slow-SWI queue drops observable and report failure to guest (OP-005a) |
| 6 | `00ae3a3` | 文档/工具 | docs(audit): add phase 0-4 audit reports, OP designs and EMU-01 full-chain note |
| 7 | `ad75108` | 文档/工具 | chore: ignore local out/ build and validation artifacts |
| 8 | `3201337` | 文档/工具 | docs(audit): EMU-02 unified validation harness (build, inject, run, assert, JSON) |
| 9 | `4eccca0` | 文档/工具 | docs: OP-006 stage-3 design and stage-5 task board snapshot |
| 10 | `84c93da` | 固件 | vm: unify page-fault exit handling and make IRQ stalls observable (OP-006) |
| 11 | `77d66a3` | 文档/工具 | docs: OP-006 implementation record, EMU-02 known issue, task board update |
| 12 | `ff9408e` | 固件 | obs: sample page-fault and queue counters from the battery monitor (OP-006b) |
| 13 | `ef16a92` | 文档/工具 | docs: EMU-02 build-mode fix and OP-006b counter sampling channel |
| 14 | `e66ab9a` | 文档/工具 | docs: EMU-03 graphics/keys validation lane (QMP screendump + input injection) |
| 15 | `8884ab5` | 固件 | vm: drop unused g_pagefault_stuck_cnt counter (OP-006 review cleanup) |
| 16 | `03bde63` | 文档/工具 | docs: record OP-006 D4 final resolution (stuck counter dropped) |
| 17 | `fe31f60` | 文档/工具 | docs: PR package for build-125-opt (review-ready) |
| 18 | `59062e1` | 文档/工具 | docs: EMU-03 V1 click and V3 pixel-golden gate verified; refresh task board |
| 19 | `5d48736` | 文档/工具 | docs: OP-008 stage-3 design (8 defects, M1-M6, D1-D5) and task board update |
| 20 | `b82ba80` | 固件 | ui: bound title and GBK drawing buffers in UICore (OP-008a) |
| 21 | `5eb5ecc` | 固件 | ui: bound file-manager names/paths and check allocations (OP-008b) |
| 22 | `e43ac52` | 文档/工具 | docs: OP-008 implementation record, EMU-03 click/golden corrections, task board update |
| 23 | `f74483e` | 文档/工具 | docs: record OP-008 merge into build-125-opt |
| 24 | `6bb44bf` | 文档/工具 | docs: refresh PR package for 23 commits (adds OP-008) |
| 25 | `2de6c4f` | 文档/工具 | docs: OP-009 stage-3 design (display buffer lifecycle) and task board update |
| 26 | `86da719` | 固件 | disp: remove dangling stack waiter and bound display waits (OP-009a) |
| 27 | `c0bb0bd` | 固件 | ui: gate display buffer release behind a suspend barrier (OP-009b) |
| 28 | `1b85217` | 文档/工具 | docs: OP-009 implementation record, EMU-03 golden seeding fix, task board update |
| 29 | `9e6d14c` | 文档/工具 | docs: correct OP-009 build artifact sizes (rom +612, sb +624, sys +80) |
| 30 | `e3d6828` | 文档/工具 | docs: PR package refresh for 30 commits (adds OP-009) |
| 31 | `122c00c` | 文档/工具 | docs: record PR timing decision and refresh branch head (defer upstream merge) |
| 32 | `f722f61` | 文档/工具 | docs: record branch strategy (merge opt/* into build-125-opt, exclude from-build125) |
| 33 | `d2b32ba` | 文档/工具 | docs: stage-5 design batch (OP-010/039/032/007/009-C4C6) with OP-009c regression finding |
| 34 | `8a181fe` | 固件 | disp: gate only asynchronous display ops while suspended (OP-009c) |
| 35 | `dc26f76` | 文档/工具 | docs: OP-009c implementation record and C4-a regression evidence |
| 36 | `99eff8e` | 固件 | obs: add loader task and guest .sys_stack watermark meters (OP-039) |
| 37 | `69ad475` | 固件 | obs: count tick skips, LLIRQ queue depth and ZRAM/swap events (OP-039) |
| 38 | `c468c62` | 固件 | obs: extend loader status lines with the new counters (OP-039) |
| 39 | `2a2d6d6` | 文档/工具 | docs: OP-039 implementation record (gates, sizes, lazy-fill deviation) |
| 40 | `801dd16` | 文档/工具 | docs: record OP-039 merge, gates and size delta in TASKS |
| 41 | `8ded3af` | 固件 | vm: make ZRAM writeback transactional with direct-store and swap overflow (OP-010) |
| 42 | `a770570` | 文档/工具 | docs: record OP-010 implementation, gates and verification updates |
| 43 | `9281348` | 回退 | Revert "vm: make ZRAM writeback transactional with direct-store and swap overflow (OP-010)" |
| 44 | `c3a4e57` | 文档/工具 | docs: revert OP-010 after EMU-03 found a guest MEMORY UNMAP panic |
| 45 | `d915de5` | 固件 | disp: coalesce UI drawing into dirty full-width bands (OP-032 guest side) |
| 46 | `e1de985` | 固件 | disp: bulk indicator write, flush counters and LCD wait timeout accounting (OP-032 loader side) |
| 47 | `fb1b753` | 文档/工具 | docs: OP-032 implementation record (guest/loader split, golden crop fix) |
| 48 | `aa80359` | 固件 | vm: restore transactional ZRAM writeback with word-aligned slot mask (OP-010b) |
| 49 | `8e13bf0` | 文档/工具 | docs: OP-010b root cause (slot mask alignment) with A/B/C evidence |
| 50 | `c2b2af6` | 固件 | msc: honour offset and short transfers on EDB cluster3 (OP-007 part 1) |
| 51 | `1054438` | 固件 | vm: give binBuf a private 32 KiB area, VROM cache 160->128 pages (OP-007 part 2) |
| 52 | `e35d5fa` | 文档/工具 | docs: OP-007 implementation record (alias A/B, sizes, V updates) |
| 53 | `3d778d1` | 文档/工具 | docs: OP-009 C4-b/C5/C6 verification record (injections, C4-b residue finding) |
| 54 | `235576b` | 固件 | disp: repaint full screen after resume (OP-009d) |
| 55 | `b3031c8` | 文档/工具 | docs: OP-009d resume repaint record (C4-b residue 0.0183 -> 0.0015) |
| 56 | `f4669dd` | 文档/工具 | docs: stage-5 wrap-up (implementation table, gates, measurements, V1-V5) |
| 57 | `cd46510` | 文档/工具 | docs: measure OP-032 batch A/B (boot/first-frame flush 554 -> 11, bytes 969 -> 128 KB) |
| 58 | `804027b` | 文档/工具 | docs: PR package v4 for the 58-commit stage-5 line (14 fixes, 3 validation lanes, measured OP-032 A/B) |
| 59 | `1be8b13` | 文档/工具 | docs: OP-009e stage-3 design (KhiCAS exit key-sequence instability, level-vs-event root cause) |
| 60 | `8865f62` | 固件 | khicas: observe key/quit path and clear stale key latches on entry (OP-009e) |
| 61 | `cff64fb` | 文档/工具 | docs: OP-009e implementation record (H1 disproved, V2 reattributed, minimal hardening) |

## 6. 评审要点（重点看）

1. **显示链路语义变化**：OP-009 把 guest flush 从异步改为**同步**（SWI 返回即完成）；新增挂起/恢复 barrier（超时仅计数）；OP-009c 修正挂起期同步 flush 被误拒；OP-009d 恢复时整屏重绘。请重点看 `OSLoader/drivers/display/display_up.c`、`LowLevelAPI/llapi.c`、`System/graphics/UICore.{h,cpp}`。
2. **内存布局**：OP-007 把 `binBuf` 从 VM 页缓存别名（`nm` 验证旧实现与 `CachePageTotal` 同址）改为 32 KiB 私有区，并把 VROM 页缓存 160→128、`TOTAL_MEM_PAGE` 292→260；地址 `binBufStorage 0x17834/0x8000`、`CachePageTotal 0x4c000/0x2a000`、`ZRAM 0x34ddc/0x17000` 无重叠。
3. **ZRAM 槽位编码**：OP-010b 低 2 位标记（0 空 / 1 swap / `ptr|2` 直存），掩码 `~3u`，依赖 `ZRAM[] aligned(4)`；请复核 `vmMgr.c` 的 save/load/overflow 三条路径与 `ZRAMAddress_Tab` 生命周期。
4. **批量绘制**：OP-032 在 guest 侧按 16 B 行位图聚合、≤4 段、间隙≤2 合并，flush 上限 32,512 B < LLAPI 33 KiB；`setBatch(false)` 保留直通兜底；`mark_rows` 对 `y≥disp_h` 截断（修掉基线 127 行越界读）。
5. **可观测性默认开启**：OP-039/OP-009e 统计行每 3 s 输出，`OP039_ENABLE=0` 时体积与基线一致（rom.bin/sb 逐字节）。

## 7. 合并建议

- **不要 squash**，保留逐点 revert 粒度。
- 上游若只想要最小修复集，可只 cherry-pick 固件 commit：`fca3aa2 63caa01 95f8133 8220f95 4d75862 84c93da ff9408e 8884ab5 b82ba80 5eb5ecc 86da719 c0bb0bd 8a181fe 99eff8e 69ad475 c468c62 d915de5 e1de985 aa80359 c2b2af6 1054438 235576b 8865f62`（23 个；`8ded3af` 与 `9281348` 为已抵消的 OP-010 试验对，可不取）。
- 推荐合并顺序：若需重放，直接 `git am patches/*.patch`（patches 已按时间顺序生成）。

## 8. 材料清单（`out/pr/`）

- `patches/`：**62 个 `.patch`**（`git format-patch af62335..build-125-opt`，按序可 `git am`）。
- `build-125-opt.bundle`：`af62335..build-125-opt` 的离线 bundle（需本地已有 `af62335`）。
- `evidence/`：最新门禁 `result.json`（EMU-02/EMU-03，含 OP-009c/009d/009e、OP-010b、OP-032、OP-039、OP-007 与 A/B 实测）。
- `PR.md`：本文件副本。

## 9. 未覆盖与遗留

| 项 | 说明 | 建议 |
| :--- | :--- | :--- |
| 真机验证 | USB MSC 枚举、NAND 坏块/超时注入、psense 失败注入、KhiCAS 挂起/恢复、掉电、键速/长按 | 需真机，EMU 不能替代（V4/V5/V6） |
| KhiCAS 退出 | V2 已重定性：`Taper HOME` 是入口横幅（非退出确认）、`memory error` 是入口内存不足对话框；HP39GII 退出键为 SHIFT+ON，EMU 下 2/2 成功；真机键速待回归 | 真机 + OP-009e-B（入口堆余量预检，阈值待定） |
| OP-009d 残余 | 恢复后 LCD 左侧 1–2 px 竖边，ratio 0.0015（≤0.005 达标） | 可选打磨（V1） |
| EMU-03 键位口径 | `home` 无 QCODES 映射且与 HP39GII 键位语义不同；后续统一 `shift`+`esc` 退出 | 测试脚本说明已入 `03-design-OP-009e.md` §11 V9 |
| 未实施候选 | OP-005b、011–031、033–038、040–044 | 按 ROI 后续评审 |
| PR 推送 | 本包**只生成不推送**；`upstream/build-125` 保持 `af62335` | 由维护者决定合并方式 |

## 10. 复现命令

```powershell
# 构建（Windows + msys2 + arm-none-eabi + cmake）
cmake -S <repo> -B <repo>/build -G "Unix Makefiles" `
  -DCMAKE_MAKE_PROGRAM=C:/msys64/usr/bin/make.exe `
  -DCMAKE_TOOLCHAIN_FILE=<repo>/toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build <repo>/build --parallel 8

# 统一门禁（构建→注入→120 s 冒烟→断言）
powershell -ExecutionPolicy Bypass -File out/emu02/emu02.ps1 -Tag local-check -Seconds 120

# 稳定态像素 golden
python out/emu03/emu03.py --tag local-golden --seconds 250 `
  --schedule "f2@142,200,230" --key-hold-ms 600 `
  --golden-set desktop2 --diff-crop "22,190,553,409"
```
