# 04 — emu-inject：E-04 / E-05 TEMP 注入 A/B 实测记录

- 日期：2026-12-12
- 基线：`faa6ee0`（纯净上游分支），worktree `D:/github/HP39GLL/wt/emu-inject`（分支 `emu/c5c6-inject`）
- 关联看板：`audit/09-device-pending.md` §2 `E-04`（C5 异步回退 + 缓冲中毒注入）、`E-05`（C6 跳过 barrier 注入）
- 设计依据：`audit/03-design-OP-009-C4C6.md` §4.2（C5-i）、§5.1/§5.2（C6-null vs C6-combined）；恢复日程与基线 ratio 取自 `audit/03-design-OP-009h.md` §3.1
- 结论口径：本记录只使用本 worktree 在 `faa6ee0` 上的本地构建 + EMU-03 实测数据；历史分支数据不作结论，仅用于日程/基线数值对照。

## 0. 结论摘要

| 臂 | 注入 | tag | verdict | 关键 ratio（diff-crop 区域） | panic | 结论 |
| :-- | :-- | :-- | :-- | :-- | :-- | :-- |
| E-04 注入 | C5-i 异步回退 + 缓冲中毒 | `e04-c5i-injected` | **FAIL** | 0.958663（111,482/116,289，t=200/230/260 三帧同图） | 0 | 防护路径按设计生效（花屏可复现） |
| E-04 对照 | base（无注入） | `e04-base-restored` | **PASS** | 0.0000（0/116,289，t=200/230/260） | 0 | 还原后恢复正确桌面 |
| E-05 注入 | C6 跳过 drain barrier（C6-null） | `e05-c6null-injected` | **PASS** | 恢复后 0.001462（170/116,289，=桌面既有基线） | 0 | 挂起瞬间队列空/在飞 0，无可见降级、无超时提示 |
| E-05 对照 | base（无注入） | `e05-base-restored` | **PASS** | 恢复后 0.001462（同上） | 0 | 与注入臂逐帧一致（除恢复时刻 ±3 s 抖动） |
| E-05b 补充 | C5-i + C6 叠加 | `e05b-c5c6-combined` | PASS（帧缺失假象，见 §4） | 全 8 帧 0.9587（111,482/116,289，distinct_frames=1） | 0 | 异步语义下屏幕全程 0x5A 中毒；挂起期间 async op 被 gating 丢弃 64→232 次 |

**09 §2 建议**：E-04 可勾掉（✅，注入 FAIL + 还原 PASS 双证据）；E-05 可勾掉（✅，防御性注入，附注：本臂未触发"barrier 超时"降级提示，超时提示路径由 `03-design-OP-009h.md` §3.2 的 E-07 强制失败注入覆盖）。详见 §6。

## 1. 环境、构建与复现命令

工具链（PATH 前缀，实测）：`arm-none-eabi-gcc 10.3.1 (2021.10)`、`cmake 3.31.6`、`ninja 1.13.2`；Python 用 `C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe`（git bash 内无 python3）。

```bash
cd /d/github/HP39GLL/wt/emu-inject
export PATH=/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:$PATH
export SOURCE_DATE_EPOCH=1700000000
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  '-DCMAKE_EXE_LINKER_FLAGS=-Wl,-L,D:/github/HP39GLL/wt/emu-inject/build/System'
cmake --build build -j
```

- 基线干净构建（`build/` 从零生成，`SOURCE_DATE_EPOCH` 固定）：**0 error / 9 warning**（全部为 `Libs/src/khicas` 的 `-Wregister`，与基线一致）。
- 产物（`faa6ee0` 干净树）：
  - `build/System/ExistOS.sys`：4,658,616 B，sha256 `ede6d9f4aa7d09e9fcaea9292929829c8080ac0c2e30cd3edb6e9e8d6b267eba`
  - `build/OSLoader/rom.bin`：98,952 B，sha256 `b79d23dfb8600f57ae82d0d8ec833ab7277d1c00d80d698562f7d7bdc693f7f0`
- 注入位置说明：C5-i 的 `llapi.c`、C6 的 `display_up.c` 都编译进 **OSLoader/rom.bin**，所以 TEMP 注入只改变 `rom.bin` sha，`ExistOS.sys` sha 恒为 `ede6d9f4…`（各臂 `result.json` 的 `inject.sys_sha256` 均相同）。`result.json` 不记录 rom sha，因此各注入臂的 rom 已另存副本并记录 sha（见 §5/§8）。

EMU-03（脚本 `verification/emu03_visual.py`，**本次未改动一行**）：

```bash
python verification/emu03_visual.py --tag <tag> --seconds <N> --schedule "<schedule>" \
  --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600 --qmp-port 43471 [--diff-ref shot-230.png]
```

- 模拟器以 `-bios build/OSLoader/rom.bin` 启动，并把 `build/System/ExistOS.sys` 注入 `flash-injected.bin` 的 NAND page 1984；注入态运行即"本 worktree 的注入构建 + 同一 sys"。
- QMP 端口统一 43471（lead 指定，避免与并行 worker 的 43470 冲突）。
- 产物默认在 `D:/github/HP39GLL/wt/out/emu03/runs/<tag>/`（`result.json`、`serial.log`、`shot-<t>.png`、`qemu.stderr.log`）；wrapper 日志在 `D:/github/HP39GLL/wt/out/emu04/`。

## 2. E-04：C5 异步回退 + 缓冲中毒注入

### 2.1 注入点与 diff（TEMP，未提交）

- 文件/行号（`faa6ee0`）：`OSLoader/LowLevelAPI/llapi.c:633-635`，`case LL_SWI_DISPLAY_FLUSH` 内（设计文档 §4.2 基于 e35d5fa 的旧行号 `@@ -486,7`，当前为 633）。
- 注入 diff（实际应用行数：`llapi.c +5/-2`）：

```c
                //portDispFlushAreaBuf(x0, y0, x1, y1, (uint8_t *)vrambuf);
                /* OP-009: synchronous flush keeps the guest buffer valid until copied. */
                // TEMP C5-i: restore the pre-OP-009 asynchronous semantics.
                DisplayFlushArea(x0, y0, x1, y1, (uint8_t *)vrambuf, false);
                // TEMP C5-i: simulate the caller reusing/recycling the guest buffer immediately.
                memset(vrambuf, 0x5A, (size_t)bufSize);
```

含义：把同步 flush（`block=true`，OP-009 语义）退回异步（`block=false`），并立刻用 `0x5A` 污染调用者缓冲，模拟"SWI 返回后 guest 立即复用/回收缓冲"的旧缺陷场景。`bufSize` 已于 `llapi.c:621-624` 校验 `0 < bufSize <= 33*1024`。

### 2.2 两臂命令

```bash
--tag e04-base-restored  --seconds 285 --schedule "f2@142,200,230,260" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600 --qmp-port 43471
--tag e04-c5i-injected   --seconds 285 --schedule "f2@142,200,230,260" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600 --qmp-port 43471
```

注入臂 rom sha256：`a726dfdbc1ba11feccc9a068670ed02401ccad6b6e9b713e333d75366f6ac5a2`（副本 `out/emu04/rom-c5i-injected.bin`）；对照臂 rom = 基线 `b79d23df…`。

### 2.3 实测结果

| 指标 | E-04 注入（e04-c5i-injected） | E-04 对照（e04-base-restored） |
| :-- | :-- | :-- |
| verdict | **FAIL**（RUN_EXIT=1） | **PASS** |
| t=200/230/260 golden ratio | **0.958663**（111,482/116,289），三帧逐像素相同（png sha `6d3b918b…`，distinct_frames=1） | **0.0000**（0/116,289），三帧 png sha `cf2f49e3…` / `0f3dab6c…` / `3b242ebe…`（distinct_frames=3） |
| System Panic | 0 | 0 |
| serial_lines | 247 | 118 |
| markers | Booting…=2、System Booting…=1、SYSTEM STATUS=3、System Panic=0、No System Installed=0 | Booting…=2、System Booting…=1、SYSTEM STATUS=1、System Panic=0、No System Installed=0 |
| Disp Stats（serial L233 / L118） | Max:0 **Drops:0** WaitTO:0 Abandon:0 Flush:8 FlushKB:116 RectMax:32512 LCDWaitTO:25774 | Max:0 **Drops:0** WaitTO:0 Abandon:0 Flush:7 FlushKB:112 RectMax:32512 LCDWaitTO:25642 |
| SWI Queue（serial L231 / L116） | Drops:0，IRQMax:32 IRQFul:304 | Drops:0，IRQMax:32 IRQFul:28 |
| 注入 sys_sha / rom_sha | `ede6d9f4…` / `a726dfdb…` | `ede6d9f4…` / `b79d23df…`（=基线） |

### 2.4 结论

- 注入态 **确定性命中**：t=200/230/260 三次截图逐像素相同（111,482/116,289 灰阶点被 0x5A 填充），而 `Drops:0 / WaitTO:0` ⇒ 花屏不是丢帧/队列超时，而是**缓冲中毒数据被异步路径读到**，与 §4.2 的缺陷模型一致。
- 还原后同脚本 **ratio 0.0000、panic 0、Drops 0** ⇒ OP-009 的同步 flush（guest 缓冲在复制完成前保持有效）是防护关键；E-04 判据（注入 FAIL、还原 PASS）满足。
- panic 0 说明该缺陷是"静默花屏"而非崩溃，符合设计预期（也正因如此需要 golden 对比而不是只看 panic）。

## 3. E-05：C6 跳过 drain barrier 注入（C6-null）

### 3.1 注入点与 diff（TEMP，未提交）

- 文件/行号（`faa6ee0`）：`OSLoader/drivers/display/display_up.c:782-800`，`bool DisplayBeginSuspend(uint32_t timeout_ms)`（设计文档 §5.1 的 `652-668` 为旧行号）。
- 注入 diff（实际应用行数：`display_up.c +11`）：文件作用域加入计数变量，函数体首部**直接宣布挂起成功并返回**，跳过 drain barrier（队列清空 + `disp_in_flight` 等待）：

```c
/* TEMP C6: barrier-skip injection counters (never committed). */
volatile uint32_t g_temp_c6_skip = 0, g_temp_c6_dirty = 0;

bool DisplayBeginSuspend(uint32_t timeout_ms) {
    /* TEMP C6: skip the drain barrier (defect injection). */
    g_temp_c6_skip++;
    if ((uxQueueMessagesWaiting(DisplayOpaQueue) != 0) || (disp_in_flight != 0)) {
        g_temp_c6_dirty++;
    }
    INFO("TEMP C6 call n=%u q=%u inflight=%u dirty=%u\n", (unsigned)g_temp_c6_skip,
         (unsigned)uxQueueMessagesWaiting(DisplayOpaQueue), (unsigned)disp_in_flight, (unsigned)g_temp_c6_dirty);
    disp_suspended = true;
    return true;
    /* 原实现从 TickType_t start = ... 起的 drain 循环不可达 */
```

`q/inflight/dirty` 计数用于判断"跳过 barrier 的那一刻是否真的存在待决异步 op"——这是 C6-null 是"防御性注入"还是"缺陷命中"的判据。

### 3.2 两臂命令（挂起/恢复调度，含 KhiCAS 进入与退出）

```bash
--tag e05-c6null-injected --seconds 380 \
  --schedule "130,f2@142,enter@150,170,enter@200,215,shift@260,esc@261,home@270,273,276,300,330,360" \
  --golden-set desktop2 --diff-ref shot-230.png --diff-crop "22,190,553,409" --key-hold-ms 600 --qmp-port 43471
--tag e05-base-restored  （同参数）
```

注入臂 rom sha256：`dac7f5c734d07f3793a7bedaa2fbc92918232722180435e97c8ac6baf145ea32`（副本 `out/emu04/rom-c6null-injected.bin`）；对照臂 rom = 基线 `b79d23df…`。

### 3.3 实测结果

| 指标 | E-05 注入（e05-c6null-injected） | E-05 对照（e05-base-restored） |
| :-- | :-- | :-- |
| verdict | **PASS** | **PASS** |
| System Panic | 0 | 0 |
| serial_lines | 364 | 755 |
| shots / distinct_frames | 8 / 7 | 8 / 7 |
| refdiff vs `desktop2/shot-230.png` | t=130 0.1206、t=170 0.2464、t=215 0.1147、t=273 0.1599、**t=276/300/330/360 = 0.001462**（170/116,289） | t=130 0.1206、t=170 0.2464、t=215 0.1147、**t=273/276/300/330/360 = 0.001462** |
| golden frames | 8 帧全部 missing（无同刻 golden 帧，按 harness 语义不判 FAIL） | 同上 |
| TEMP C6 串口行 | `L120: TEMP C6 call n=1 q=0 inflight=0 dirty=0` | 无（base 无该打印） |
| 退/挂起链 | `L124: KhiCAS STACK ADDR:02030a78`；任务表 `UICore S`（L177/L252）→ KhiCAS 退出后 `UICore B`（L349） | `L314: KhiCAS STACK ADDR:02030b40`；`UICore S`（L378/L453/L528）→ `UICore B`（L624） |
| barrier 超时提示 | **无** `Display suspend barrier timeout.`；无 `SystemUISuspend: display barrier timeout, suspend aborted.` | 无 |
| Disp Stats（末次） | Max:0 Drops:0 WaitTO:0 Flush:0→259、FlushKB 0→468、LCDWaitTO 38482（渲染持续） | Max:0 Drops:0 WaitTO:0 Flush:0→256、FlushKB 476、LCDWaitTO 38926 |
| 注入 sys_sha / rom_sha | `ede6d9f4…` / `dac7f5c7…` | `ede6d9f4…` / `b79d23df…`（=基线） |

补充：两臂在 t=130/170/215/330/360 的 png sha 完全相同（`26024aa1…` / `38bb176c…` / `600f6359…` / `59575071…`），仅恢复时刻附近的 t=273/276/300 三帧因 KhiCAS 退出时序 ±3 s 抖动而不同（注入臂 t=273 时 KhiCAS 仍在屏上 0.1599，276 s 才回到 0.001462；对照臂 273 s 已恢复）。⇒ 跳过 barrier 未改变正常 UI/挂起恢复的画面行为。

### 3.4 结论

- 挂起瞬间 **`q=0 inflight=0 dirty=0`**：本调度下进入 `DisplayBeginSuspend` 时 display 队列为空且无在飞 op，跳过 barrier **没有待决异步 op 可漏**，因此未出现可见降级、无 `Drops` 增长、panic 0，恢复 ratio 与对照臂相同（0.001462 = OP-009d 桌面基线残差）。
- 本注入按设计属于 **C6-null（防御性证据）**：它证明"当前用例的挂起时刻不存在需要 drain 的在飞窗口"，同时保留 `q/inflight/dirty` 计数作为 barrier 必要性的可观测证据；它**不会**产生"barrier 超时"提示，因为注入在该函数入口即 `return true`，超时分支不可达。真正的"失败降级提示"路径已由 `03-design-OP-009h.md` §3.2 的 E-07（强制首次 `DisplayBeginSuspend` 失败，串口出现 `SystemUISuspend: display barrier timeout, suspend aborted.`）覆盖。
- 因此 E-05 结论为 **PASS（防御性注入）**；若看板要求"必须观测到超时/降级提示"，需改注入点（强制返回 false）——那属于 E-07 范畴，不在 E-05 原设计。

## 4. E-05b 补充臂：C5 异步 + C6 跳过 barrier 叠加

目的：检验"异步窗口确实存在时，跳过 drain barrier 会带来什么"，即设计 §5.2 的 C6-combined 场景（E-05 的缺陷叠加变体）。

- 注入：同时施加 §2.1 的 C5-i 与 §3.1 的 C6；rom sha256 `5e4131ac42d6033586ac6591db586a2123fd1e7d8dcf8e9688493795b46e21a3`（副本 `out/emu04/rom-c5c6-injected.bin`）；
- 命令与 §3.2 注入臂完全相同，tag `e05b-c5c6-combined`。

| 指标 | 结果 |
| :-- | :-- |
| verdict | PASS（**假象**：8 帧时间点均无同刻 golden 帧，harness 不判 FAIL） |
| refdiff vs shot-230.png | t=130/170/215/273/276/300/330/360 **全部 0.9587（111,482/116,289）**，distinct_frames=1（屏幕从首帧起即 0x5A 全毒且不再变化） |
| serial_lines | 863；markers SYSTEM STATUS=11、System Panic=0 |
| TEMP C6 行 | `L360: TEMP C6 call n=1 q=0 inflight=0 dirty=0` ⇒ 该次挂起瞬间窗口仍为空 |
| 挂起后 Disp Stats | `L381: Drops:64` → `L518: Drops:232`（Flush 74→242、FlushKB 183→346、WaitTO:0），即异步语义下挂起期间 op 被 OP-009c gating **丢弃**而非用 barrier 保护 |
| barrier 超时提示 | 无；任务表 `UICore S`（L392/L467） |

解读：本臂的屏幕损坏由 C5-i 缓冲中毒主导（与 E-04 相同量级），C6 跳过 barrier 的额外可见代价表现为**挂起期间 232 次异步 op 被丢弃**（正确防护是 gating drop，但被丢的帧不会重发，恢复后界面可能不完整）。该臂的 `q=0` 又说明本调度下"挂起瞬间恰好无在飞 op"是可复现的时序特征，因此 C6-null 无降级是真实结果而非注入失效。**barrier 的必要性证据来自 E-07（失败路径可回退挂起）与本臂 gating drop，而非 C6-null 的可视差异。**

## 5. 还原、可复现性与零残留核对

1. 所有 TEMP 注入仅存在于工作树，交付前用 `git checkout -- OSLoader/LowLevelAPI/llapi.c OSLoader/drivers/display/display_up.c` 还原（**未提交任何注入代码**；`llapi.c` 为 UTF-8 BOM + CRLF，编辑器整文件重写会丢 BOM，故一律用 git checkout 还原）。
2. `rm -rf build` 后按 §1 命令 **全量干净重建**：
   - `CONFIG_EXIT=0 BUILD_EXIT=0`，**0 error / 9 warning**（=基线；warning 全在 `Libs/src/khicas` 的 `-Wregister`）；
   - `build/System/ExistOS.sys` = 4,658,616 B，sha256 `ede6d9f4aa7d09e9fcaea9292929829c8080ac0c2e30cd3edb6e9e8d6b267eba` ⇒ 与 `faa6ee0` 基线**逐字节一致**；
   - `build/OSLoader/rom.bin` = 98,952 B，sha256 `b79d23dfb8600f57ae82d0d8ec833ab7277d1c00d80d698562f7d7bdc693f7f0` ⇒ 与基线**逐字节一致**。
   - 结论：`SOURCE_DATE_EPOCH` 固定时 sys/rom 可复现；TEMP 注入已完全消除。
3. `git status --porcelain` 输出为空（干净）；`grep -rn -E 'TEMP C5|TEMP C6|g_temp_'` 在 `OSLoader/`、`System/` **0 命中**。
4. `verification/` **未改动一行**；全部使用脚本既有 opt-in 参数（`--qmp-port`、`--golden-set`、`--diff-ref`、`--diff-crop`、`--key-hold-ms`、`--seconds`、`--schedule`），默认行为不变。

## 6. 对 `09-device-pending.md` §2 的勾选建议

- **E-04：可勾掉（✅）**。证据闭合：注入态 FAIL（ratio 0.958663、三帧同图、panic 0、Drops 0）+ 还原态 PASS（ratio 0.0000）；且还原后 clean rebuild 与基线 sys/rom sha 一致。
- **E-05：可勾掉（✅，建议备注"防御性注入，无超时提示"）**。C6-null 按设计验证"跳过 barrier 的行为与降级边界"：挂起瞬间 `q=0/inflight=0` ⇒ 无待决 op、无降级、无 panic、恢复 ratio = 基线；barrier 超时提示路径归 E-07（已完成）。若 lead 要求 E-05 必须包含"超时/降级提示"的实测，则应把 E-05 标为**部分完成**并把提示证据指向 `03-design-OP-009h.md` §3.2 的 E-07；本记录不重复该注入。
- 本记录不修改 `09-device-pending.md`（共享看板由 lead 统一勾选）。

## 7. 残余风险与未完成项

1. 各臂均为 **单次运行**（285 s / 380 s），无重复统计；EMU-03 单进程长跑成本高，未做 N 次重复的置信区间。
2. `e05b-c5c6-combined` 的 verdict=PASS 是 harness 语义假象（8 帧时间点无同刻 golden 帧），真实判据应看 refdiff 全帧 0.9587；本记录已按 refdiff 解读，但该臂 `result.json` 字段不足以单独表达"失败"，引用时需注明。
3. 挂起/恢复存在 **±3 s 时序抖动**（KhiCAS 退出时刻），只影响恢复瞬间的 t=273/276/300 帧，不影响 t=330/360 与 ratio 结论。
4. 恢复 ratio `0.001462 = 170/116,289` 为桌面时钟/选中高亮的**固有残差**（与 `03-design-OP-009d` C4-b 基线一致），不是注入回归；golden 基线本身按 `max_diff_ratio=0.005` 容忍。
5. 注入臂与还原臂 serial 行数差异（E-05：364 vs 755；E-04：247 vs 118）来自 KhiCAS/任务表打印量与运行时序差异；画面证据（png sha）在对应时刻完全相同，行为等价，非缺陷。
6. 未做真机验证（任务边界为模拟器 + 现成 sys/rom 复现）；真机 E 编号仍待 `09-device-pending.md` 的 D 类项。
7. 交付树只含本记录（1 个 docs commit）；TEMP 注入、注入 rom 副本均只存在于仓外 `out/` 或运行期，不进入 git。

## 8. 证据路径

| 臂 | run 目录（`D:/github/HP39GLL/wt/out/emu03/runs/`） | 关键文件 |
| :-- | :-- | :-- |
| E-04 注入 | `e04-c5i-injected/` | `result.json`、`serial.log`（`serial_lines=247`）、`shot-200/230/260.png` |
| E-04 对照 | `e04-base-restored/` | `result.json`、`serial.log`（`serial_lines=118`）、`shot-200/230/260.png` |
| E-05 注入 | `e05-c6null-injected/` | `result.json`、`serial.log`（`serial_lines=364`，TEMP C6 行 L120）、8 张 shot |
| E-05 对照 | `e05-base-restored/` | `result.json`、`serial.log`（`serial_lines=755`）、8 张 shot |
| E-05b 补充 | `e05b-c5c6-combined/` | `result.json`、`serial.log`（`serial_lines=863`，TEMP C6 行 L360、Drops 64→232）、8 张 shot |

> 注：`result.json` 的 `run.serial_lines` 是 harness 快照计数，`serial.log` 文件实际总行数略多（末尾统计段未纳入快照；如 e05 注入 375 行 vs 364、对照 785 行 vs 755），行号引用以 `serial.log` 文件为准。

注入 rom 副本与日志（`D:/github/HP39GLL/wt/out/emu04/`）：
- `rom-c5i-injected.bin` sha256 `a726dfdbc1ba11feccc9a068670ed02401ccad6b6e9b713e333d75366f6ac5a2`
- `rom-c6null-injected.bin` sha256 `dac7f5c734d07f3793a7bedaa2fbc92918232722180435e97c8ac6baf145ea32`
- `rom-c5c6-injected.bin` sha256 `5e4131ac42d6033586ac6591db586a2123fd1e7d8dcf8e9688493795b46e21a3`
- wrapper 日志：`run-e04-c5i.log`、`run-e04-base-restored.log`、`run-e05-c6null.log`、`run-e05-base-restored.log`、`run-e05b-combined.log`
- 构建日志：`build-base.log`、`build-c5i.log`、`build-c6null.log`、`build-c5c6.log`、`build-restored2.log`、`build-final-clean.log`

（上文 `result.json` 各字段：`git_head=faa6ee0`；注入臂 `git_dirty=true` 因 TEMP 注入仅在工作树、sys sha 未变；对照臂 `git_dirty=false`。）
