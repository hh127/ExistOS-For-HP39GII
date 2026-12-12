# OP-017 实施记录：ON 组合键（ON+Fx）同批按下失效的根因与最小修复

> 仓库 `ExistOS-For-HP39GII`｜分支 `opt/op-017-key-on`｜base `76bb3be`｜worktree `D:/github/HP39GLL/wt/op017`｜2026-12-12
> 性质：阶段 4 增量实现 + A/B 实测记录（对应 `audit/02-summary.md` 键盘条目中被判为「[待验证]」的 ON 组合键项）
> 边界：仅改 `OSLoader/drivers/input/stmp_gpio.c`；未改 System/guest 侧、未改模拟器、未改 Libs/。

## 0. 结论摘要

- **根因已确证**：`portKeyScan()` 先扫 5x10 矩阵、后采 ON 键，`ChangedKey` 只有 1 个槽位（`OSLoader/drivers/input/stmp_gpio.c:9-12`、`:215-245`）；同一次扫描内 ON 与矩阵键都变化时，矩阵键先占槽、其按下事件先被上报。`key_task_capt()` 的组合态只在「先看到 ON 按下」之后才建立（`OSLoader/drivers/input/keyboard_up.c:37-97`），因此同批按下时矩阵键事件先到、组合态永不建立 ⇒ ON+F5/F6/F3/F2 等**同批按下必失效**，先后按（ON 先）正常工作。
- **最小修复**：只把 ON 采样与「ON 变化占槽」代码块移到矩阵循环之前（13 行新增、8 行删除，纯顺序调整）；无新增事件队列、无 SWI 改动、无 RAM 增量、无代码体积增量（`text/data/bss` 与 base 完全一致）。
- **A/B 实测**：EmuGII 同镜像（预格式化 NAND）+ 同一注入脚本，ON+F5 同批按住 3.0 s 墙钟：基线画面比例 0.012852/0.012774/0.012858（仅 F5 生效、停在 File Manager），修复后 0.174811/0.174811/0.174811（Device Maintenance Menu 正常进入）；先后按（ON→F5，间隔 1.2 s）两侧都成功（0.1751/0.1746），证明修复不破坏既有路径。
- **门禁**：EMU-02 `op017-emu02` PASS（serial_lines=97、失败标记全 0）；EMU-03 `op017-emu03` PASS（golden `desktop2` t=200/230 比例均为 **0.0000**）。

## 1. 问题定义

HP 39gII 的 ON 键是**组合键前缀**：`capt_ON_Key()`（`OSLoader/start.c:880-930`）在 ON 已按下（capt 状态机 `state==1`）后再看到组合键按下时执行 F3 关机、F6 复位、F5 进入 Device Maintenance Menu、F2 截屏、PLUS/SUBTRACTION 调对比度。

现场症状（基线实测）：ON+F5 **同批按下**不进入维护菜单，只有 F5 的普通功能生效（File Manager 软键）；改成先按 ON、1.2 s 后再按 F5 则正常进入维护菜单。说明缺陷只影响「同批按下」的时间窗，即两次采样的相对顺序问题，而非按键映射或极性错误。

## 2. 源码证据（base `76bb3be`）

| 位置 | 事实 |
| :--- | :--- |
| `OSLoader/drivers/input/stmp_gpio.c:9` | `uint8_t key_matrix_last[5][11]`；ON 键占 `key_matrix[0][10]`（行 10、列 0） |
| `OSLoader/drivers/input/stmp_gpio.c:196-208` | `portGetChangedKey()`：`ChangedKey==255` 表示无事件；否则**只同步被上报的那一格** `key_matrix_last[ChangedKey%8][ChangedKey>>3]`，再把 `ChangedKey` 清 255 |
| `OSLoader/drivers/input/stmp_gpio.c:215-238`（base） | `portKeyScan()`：先 `for(y=0..9)` 逐行扫矩阵，矩阵格变化且 `ChangedKey==255` 时占槽 `ChangedKey=(y<<3)+x`；**循环结束后**才采 ON：`key_matrix[0][10] = (BF_RD(PINCTRL_DIN0,DIN)>>14)&1`（`:230`），变化且槽空时占槽 `(10<<3)+0` |
| `OSLoader/drivers/input/keyboard_up.c:104-182` | `key_task()` 每 `vTaskDelay(20)`（20 ms）执行 `portKeyScan()` → `portGetChangedKey()`；每扫描最多取 1 个事件，`key_notify=(press<<16)|k` 入 `keyQueue`(32) |
| `OSLoader/drivers/input/keyboard_up.c:37-97` | `key_task_capt()`：`state==0` 只有看到 `ck==KEY_ON && cp` 才进 `state=1`；`state==1` 时 `ck!=KEY_ON && cp` 才进 `state=2` 并 `capt_ON_Key(ck,1)`（组合生效）；`state==2` 收到释放才 `capt_ON_Key(ck,0)` |
| `OSLoader/drivers/input/keyboard_up.c:10`、`OSLoader/vectors.c:115-117` | `g_latest_key_status` 为电平型快照，经 `LL_FAST_SWI_CHECK_KEY` 给 UI；UI 侧（`System/graphics/UICore.cpp:1341-1403`）自行边沿/长按，不参与 ON 组合判定 |
| `OSLoader/start.c:880-930` | `capt_ON_Key()` 组合动作消费点；`OSLoader/start.c:758-830` 为 Device Maintenance Menu 主循环（画面常驻，仅 F3 退出） |

**顺序推演（同批按下，矩阵键 = 组合键 K）**：

1. 扫描 N：矩阵循环先发现 K 变化 → 占槽 `ChangedKey=K`；随后 ON 分支发现 ON 变化，但槽已被占 → **ON 的变化本扫描被丢弃**；`portGetChangedKey()` 上报 K 的按下事件，并同步 `key_matrix_last[K]`。
2. 扫描 N+1：K 已同步不再变化；ON 变化重试并占槽上报 ON 按下。
3. `key_task_capt()` 先收到 K 按下（`state==0` 时作为普通键处理），后收到 ON 按下（`state=1`），再没有第二次 K 按下 ⇒ **组合态永不建立**，`capt_ON_Key()` 不被调用。

反过来（ON 先按、K 后按，间隔跨至少 1 次扫描）时顺序正确，故先后按可用。基线 TEMP 打点实测（1.0 s hold，只覆盖约 1 次 guest 扫描）复现了丢事件：`KN on=1 slot=3`（ON 变化撞槽）→ `KD on slot=3`（ON 变化被丢弃）→ 只有 `KE k=3`（F5）事件，无 ON 事件与 `KX combo`。注意：多任务 `printf` 逐字符交叉会使串口行序错位，行为判据以截图/事件计数为准。

**附带澄清（假阳性）**：`audit/02-summary.md` 曾记录「ON 键极性未取反」。`stmp_gpio.c:223` 直接取 DIN0 bit14 为按下值（高有效）；外部 EmuGII 模型 `src/hw/gpio/stmp3770_pinctrl.c:368-371` 正是「ON 按下且 DOE0 bit14=0 时 DIN0 bit14=1」，与固件一致 ⇒ 在参考模型下该条为假阳性。真机极性仍待 D-44 验证（见 §7）。

## 3. 修复内容（最小改动）

`OSLoader/drivers/input/stmp_gpio.c` `portKeyScan()`：把 ON 采样块整体前移到矩阵循环之前（新增 13 行、删除 8 行，函数语义其余不变）。

```c
void portKeyScan() 
{
    /* OP-017: sample the ON key before the key matrix. ... */
    key_matrix[0][10] = ((BF_RD(PINCTRL_DIN0, DIN) >> 14) & 1);

    if(key_matrix_last[0][10] != key_matrix[0][10])
    {
        if(ChangedKey == 255)
            ChangedKey = (10 << 3) + 0;
    }

    for (int y = 0; y < 10; y++) { ... 原矩阵扫描不动 ... }
}
```

**为什么这是根因而非事件化大改**：单槽 + 单键每扫描是既有的、被 loader/guest 两侧依赖的语义（UI 侧 `UICore.cpp:1341-1403` 以 20 ms 采样做边沿判断）。只要保证「ON 按下事件先于同批矩阵键事件被上报」，`capt_ON_Key()` 状态机不改一行即可正确进入组合态；引入事件队列会同时改 loader 上报协议、SWI 与 guest 侧消费者，回归面远大于本次缺陷。

**正确性边界**：

- 矩阵键变化被 ON 抢占槽位后**不丢失**：`key_matrix_last` 只在 `portGetChangedKey()` 上报时同步（`:203`），下一次扫描仍能检测到差异并上报，硬件侧仅延迟 1 次扫描（20 ms）。
- 单键/普通按键路径不变：单键变化时 ON 无变化，顺序调整不影响事件内容。
- 同时「ON 释放 + 组合键按下」的极端边缘：修复后 ON 释放事件先占槽，组合键按下退化为普通按下（基线在该边缘顺序本身不确定）。该窗口仅 1 次扫描，人手操作下不会出现，列为残余风险。
- `portKeyScan()` 只在 `key_task` 单任务内执行；`portIsKeyDown()` 的跨任务读取为字节读，与本次调整无关，未引入新的并发面。

## 4. 修改文件与规模

| 文件 | 改动 | +/− |
| :--- | :--- | :--- |
| `OSLoader/drivers/input/stmp_gpio.c` | `portKeyScan()` 内 ON 采样块前移 + 6 行英文注释 | +13 / −8 |

`git diff --stat` = 1 file changed, 13 insertions(+), 8 deletions(-)；`git diff --check` 通过；文件保持原 CRLF / ASCII（244 行全部 CRLF）。

## 5. A/B 实测

### 5.1 方法与仿真时间标定

- 模拟器：外部 EmuGII（`verification/emulator-lock.json` 锁定），QEMU 10.1.5，`-M stmp3770`；镜像用预格式化 NAND（`D:/github/HP39GLL/out/phase4/flash.formatted.bin`，sha256 前缀 `e29db11f50b076069df9`，避免首启格式化重启污染计数），注入本次 `build/System/ExistOS.sys` 到页 1984。
- 按键注入：QMP `input-send-event`，同批按下 = 先 ON 后 F5（相距毫秒），按住 3.0 s 再抬起；先后按 = ON 按下→1.2 s→F5。
- **仿真减速标定（关键）**：guest 键盘任务 20 ms 扫描在墙钟约 0.6 s 一次（约 30 倍减速，临时探针实测 200 s 墙钟 ≈330 次扫描）；因此墙钟 1.0 s 的「同批」只覆盖约 1 次扫描（不能作为判据），本记录统一用 **3.0 s 墙钟 hold**（覆盖 4-5 次 guest 扫描）。真机 20 ms 扫描下，人手同批按下通常跨 5 次以上扫描，条件更宽松。
- 判据：进入维护菜单后画面比例（对 `pre` 桌面帧）≈0.17，且截图为 Device Maintenance Menu；失败时为 ≈0.013（仅有 F5 的 File Manager 软键）。

### 5.2 结果表

| 场景 | 构建 | 关键截图时刻 | ratio（对 pre 帧） | 画面判读 |
| :--- | :--- | :--- | :--- | :--- |
| ON+F5 同批 3.0 s | base（pristine） | t=107/120/133 | 0.012852 / 0.012774 / 0.012858 | File Manager，**无**维护菜单 |
| ON+F5 同批 3.0 s | 修复（TEMP 打点版） | t=107/120/133 | 0.174904 / 0.174904 / 0.174904 | **Device Maintenance Menu** |
| ON+F5 同批 3.0 s | 修复（本次干净 canonical 构建） | t=107/120/133 | 0.174811 / 0.174811 / 0.174811 | **Device Maintenance Menu**（见 `evidence/fix_combo_f5/`） |
| ON→F5 先后按 1.2 s | base | t=150/163/180 | 0.175121 / 0.174395 / 0.174395 | 维护菜单（正常） |
| ON→F5 先后按 1.2 s | 修复（干净构建） | t=150/163/180 | 0.174606 / 0.174606 / 0.174606 | 维护菜单（正常，无回归） |

修复版同批 run 的 `Key Stats` 增量：同批段后 4/4/0（ON 按下、F5 按下、两者释放），先后按段后 8/8/0，与「每个变化 1 事件」的既有语义一致，未出现溢出（Ovf=0）。

证据副本（仓外，供复现）：`D:/github/HP39GLL/out/phase4/evidence/` 下 `baseline3_combo_f5_result.json` / `baseline3_combo_f5_serial.log` / `baseline3_simul1.png`（File Manager）/ `baseline3_seq1.png`（维护菜单）/ `fix_combo_f5/result.json` + `shot-simul1-107_0.png`（维护菜单）；基线/修复两侧原始 run 目录为 `out/phase4/runs/combo_f5/`（每次运行覆盖，正式证据已复制到 evidence/）。

## 6. 构建产物 A/B（canonical 干净构建）

命令（两侧一致）：`export SOURCE_DATE_EPOCH=1700000000; rm -rf build; cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXE_LINKER_FLAGS="-Wl,-L,D:/github/HP39GLL/wt/op017/build/System"; cmake --build build`（arm-none-eabi-gcc 10.3），0 error / 9 warning。

| 产物 | base | 修复 | Δ |
| :--- | :--- | :--- | :--- |
| `build/OSLoader/rom.bin` | 98,404 B｜sha256 `0a8f6847…c90823` | 98,404 B｜sha256 `0de82926…0731f9e` | 0 B（字节内容因函数重排变化，大小不变） |
| `build/System/ExistOS.sys` | 4,658,608 B｜sha256 `714c9406…31f7f5` | 4,658,608 B｜sha256 `714c9406…31f7f5` | 0 B（System 未改动，hash 完全一致） |
| `rom.elf` text/data/bss/dec | 96288 / 2116 / 385716 / 484120 | 96288 / 2116 / 385716 / 484120 | 0 / 0 / 0 / 0 |
| `sys.elf` text/data/bss/dec | 4654067 / 4532 / 28896 / 4687495 | 4654067 / 4532 / 28896 / 4687495 | 0 / 0 / 0 / 0 |
| System Symbol Hash | 10cc060f | 10cc060f | 0 |

> **路径长度伪差**：`audit/TASKS.md` 记录的 canonical 基线为 `rom.bin` 98,436 B / `sys` 4,658,640 B，均比本 worktree 各多 32 B。原因是固件内嵌 `__FILE__` 字符串（`OSLoader/Config/FreeRTOSConfig.h:113`、`System/utils/debug.h`），本 worktree 路径比主仓多 `/wt/op017`（rom.bin 内 3 条 `D:/github` 路径）。A/B 两侧同一 worktree 路径，增量结论不受影响。

## 7. 门禁记录

| 门禁 | tag | 结果 | 关键数字 |
| :--- | :--- | :--- | :--- |
| EMU-02（loader 启动链） | `op017-emu02` | **PASS** | serial_lines=97；`Booting...`=2、`System Booting...`=1、`SYSTEM STATUS`=1、`Virtual Memory Enable.`=1；Panic/Timeout/psense/No System/Boot Interrupted 全 0 |
| EMU-03（画面/golden） | `op017-emu03` | **PASS** | serial_lines=291、shots=2、golden `desktop2` ok=True、crop `22,190,553,409`：t=200 ratio **0.0000**（0/116289）、t=230 ratio **0.0000**（0/116289）；失败标记全 0 |

产物：`D:/github/HP39GLL/wt/out/emu02/runs/op017-emu02/result.json`、`D:/github/HP39GLL/wt/out/emu03/runs/op017-emu03/result.json`。两门禁均在本次干净 canonical 构建上执行（`--skip-build` 使用该 build 目录）。

## 8. 风险、残余与回滚

**风险等级**：低。改动为同一函数内的采样顺序调整，无新增内存/ROM/接口，无 ISR/DMA/Cache 涉及；System 产物 hash 与 base 完全一致（除 loader 外零改动）。

**残余项**：

1. 真机 ON 极性与去抖电气特性未验证（仿真模型为高有效，见 `stmp3770_pinctrl.c:368-371`）；本次修复不依赖极性，但「ON 是否被误判常按」仍需真机确认（D-44）。
2. 「ON 释放 + 组合键按下」同扫描边缘（≤20 ms）会退化为普通按下，人手不可触及；如需彻底消除需事件队列（超出本单点范围）。
3. 模拟器对 `portBoardReset()`（`OSLoader/drivers/stmp_board.c:259` 写 `CLKCTRL_RESET`）只做外设 cold-reset、不重启 CPU，故 ON+F6/F3 的复位/关机证据受模拟器保真度限制，本次未作为门禁判据。
4. 单槽 `ChangedKey` 设计仍在：连续快速按键（间隔 <1 次扫描）仍可能丢键，属既有行为，未扩大也未修复。

**回滚命令**：

```bash
# 固件单点回滚（恢复 base 版本该文件）
git checkout 76bb3be -- OSLoader/drivers/input/stmp_gpio.c
# 或整体回滚本次两个提交（先 docs 后 op017）
git revert <docs-sha> <op017-sha>
```

## 9. 真机验证建议（D-44 起）

| 编号 | 验证项 | 方法 | 预期 |
| :--- | :--- | :--- | :--- |
| D-44 | ON 键极性/电平 | 真机读 PINCTRL_DIN0 bit14（临时串口打印或调试器观察），未按=0、按下=1 | 与本次假设一致（否则极性处理需另行修复） |
| D-45 | ON+F5 同批 | 真机同时按住 ON+F5 约 0.2 s | 进入 Device Maintenance Menu |
| D-46 | ON+F6 / ON+F3 | 同批按住 | 复位 / 关机 |
| D-47 | ON+F2 截屏、ON+PLUS/MINUS 对比度 | 同批按住 | 截屏标志/对比度步进 |
| D-48 | 单键与先后按回归 | F5 单键、ON→F5 先后按 | 与 base 行为一致 |

## 10. 提交边界

- 固件提交：仅 `OSLoader/drivers/input/stmp_gpio.c`（无 TEMP 打印/探针残留）。
- 文档提交：仅新增本文件 `audit/03-design-OP017.md`。
- 未改：`System/`、guest 侧、`verification/`、模拟器、`Libs/`、`audit/TASKS.md` 等共享看板（按分工由 lead 汇总）。
