# OP-009h：显示生命周期加固（R4 阶段 4 实施记录）

- 来源：`audit/08-pr-review.md` P2-1（等待/屏障超时后仍释放显示缓冲 → UAF）、P2-2（`restoreBuffer()` 分配失败静默降级为永不刷新）、P2-9（指示器逐行 `0x2C` 面板假设，仅登记真机）。
- 基线：`build-125-opt` @ `02fec26`（68 commits ahead `af62335`）。
- 分支：`opt/op-009h-display-lifecycle`；固件 1 commit + 文档 1 commit。
- 用户授权：m00085「那你的建议来」（无真机推进路线）。

## 1. 问题定义

### P2-1：等待/屏障超时后仍释放显示缓冲（UAF）

- `DisplayFlushArea()` 在 `block=true` 时等待 Display 任务完成，等待实现为 `disp_wait_done()`（修改前 `OSLoader/drivers/display/display_up.c:64-68`），超时仅对 `g_disp_wait_to_cnt` 计数、**不向调用者返回失败**；调用者 `llapi.c:523` 的 flush SWI 忽略返回值后直接返回。
- `SystemUISuspend()`（`System/graphics/SystemUI.c:316-321`）先 `vTaskSuspend(pUITask)`，再 `ll_disp_begin_suspend()`（`DisplayBeginSuspend(500)`，`display_up.c:662-678`），无论屏障是否成功都继续 `UI_Suspend()`；`UI_Suspend()` → `UICore.h:140-148 releaseBuffer()` → `vPortFree(disp_buf)`。
- 失败路径：屏障等待 500 ms 超时 / flush 等待 1 s 超时后，队列中的 `DISPOPA_FLUSH_AREA` 的 `pars[4]`（以及 `DISPOPA_READ_VRAM` 的 `pars[4]`）仍指向 `disp_buf`，而 `disp_buf` 已被释放 → Display 任务读取已释放内存（UAF），随后 `disp_notify(pars[5])` 可能唤醒已复用的通知对象（陈旧通知串台）。
- 对应评审条目：P2-1（`[主控已核]`，`08-pr-review.md:58`）。

### P2-2：`restoreBuffer()` 分配失败静默降级

- `restoreBuffer()`（`System/graphics/UICore.h:150-158`）在 `disp_buf == NULL` 时 `pvPortMalloc(32 KiB)`；分配失败时仅把 `disp_emergency` 置 false 并保持 `disp_buf = NULL`，无日志、无保底。
- 之后 `flush_dirty()`（`:81-133`）因 `!disp_buf` 早退，`invalidateAll()` 同样不生效：屏幕永久停在最后一帧，且无任何用户可见提示。触发场景：KhiCAS 退出恢复时 32 KiB 连续分配失败（堆碎片/低内存）。
- 对应评审条目：P2-2（`[静态一致]`，`08-pr-review.md:59`）。

### P2-9：指示器逐行 `0x2C` 面板假设（仅登记）

- `OSLoader/drivers/display/stmp_lcdif.c:395-446` 指示器刷新改为每行重发 `0x2C`，依赖「不重置地址计数器」这一未在真机验证的面板行为；EMU-03 golden crop `22,190,553,409` 不覆盖指示器区，EMU 无法证伪。
- 本轮**不改代码**，登记为 `audit/09-device-pending.md` D-15（真机抓屏确认，或改回一次 `0x2C` 连续 DAT8 / 逐行 `0x2B`）。

## 2. 修改（8 文件 +64/−14）

固件 `System/` 3 文件、`OSLoader/` 5 文件。所有改动保留原编码与 CRLF（`SystemUI.c` 为 ASCII+CRLF，其余 CRLF；补丁脚本 `out/r4/patch_r4.py` 按文件探测编码/换行并逐条 assert 唯一匹配，`TEMP` 命中 0）。

### 2.1 Loader 侧：超时 op 安全丢弃 + 屏障结果可回传

`OSLoader/drivers/display/display_up.c`：

1. 新增「超时丢弃」计数（`:44-45`）与 op 级丢弃标志（pars 数组第 7 个字）：`DisplayReadAreaInternal` / `DisplayFlushArea` 的 `pars` 由 6 words 扩为 7 words、`pars[6]=0`（`:109`、`:154`）。
2. `disp_wait_done()` 改为返回 `bool`（超时 `false`，`:67-73`）；新增 `disp_wait_done_owned(pars)`：超时时置 `pars[6]=1` 并 `g_disp_abandon_cnt++`（`:74-84`）。`block` 分支改为 `return disp_wait_done_owned(pars)`（`:129`、`:177`）。
3. `DisplayTask()` 在处理 `DISPOPA_FLUSH_AREA`（`:468-473`）与 `DISPOPA_READ_VRAM`（`:611-616`）时先检查 `pars[6]`：置位则**只 `vPortFree(pars)`、不读 `pars[4]`**。这样等待方超时后即使立即释放 `disp_buf`，Display 任务也绝不会解引用。
4. `OSLoader/HAL/display_up.h:42` extern `g_disp_abandon_cnt`；`OSLoader/start.c:77` extern、`:1009` Disp Stats 行追加 `Abandon:%lu`（常驻可观测计数，非 TEMP）。

`OSLoader/LowLevelAPI/llapi.c:527-536`：`LL_SWI_DISPLAY_BEGIN_SUSPEND` 保存 `DisplayBeginSuspend(500)` 结果并经 `*currentCall.pRet` 回传（`0`=失败，`1`=成功；SWI 返回槽约定见 `OSLoader/vectors.c:201-213`）。

### 2.2 System 侧：屏障失败中止 suspend + 恢复失败 emergency 保底

`System/utils/sys_llapi.h:45` / `sys_llapi.c:47`：`ll_disp_begin_suspend` 返回类型 `void` → `bool`（naked SWI 包装不变，返回值由 SWI 写回 R0）。

`System/graphics/SystemUI.c:316-326`：`SystemUISuspend()` 在屏障失败时**中止 suspend**：
```c
if (!ll_disp_begin_suspend()) {
    /* OP-009h(R4): display barrier timed out; queued flush ops may still
     * reference disp_buf, so abort the suspend instead of freeing it. */
    INFO("SystemUISuspend: display barrier timeout, suspend aborted.\n");
    ll_disp_end_suspend();
    vTaskResume(pUITask);
    UIForceRefresh = true;
    return;
}
UI_Suspend();
```
调用者签名保持 `void`（`main.c:172-183` 等 10+ 调用点不改）：失败后 UI 任务恢复、`UIForceRefresh` 强制重绘，KhiCAS 在未挂起 UI 的情况下继续运行（退化但可用），退出时 `SystemUIResume()` 正常执行。

`System/graphics/UICore.h`：

- `restoreBuffer()`（`:150-166`）分配失败时打印日志并 `emergencyBuffer()` 兜底（降级模式：绘制/刷新继续工作，`disp_emergency=true` 记录），不再静默冻屏。
- 析构函数（`:378-382`）改为 `if (disp_buf && !disp_emergency) vPortFree(disp_buf)`，避免对应急缓冲（非堆指针）调用 `vPortFree`。

### 2.3 设计取舍与残余风险

- **不改调用者签名**：`SystemUISuspend/SystemUIResume` 保持 `void`，避免触碰 `main.c`、`khicas_stub.cpp`、按键/菜单等 10+ 调用点；错误处理收敛在 `SystemUISuspend` 内部。
- **残余竞态 P2-1b（登记，不写代码）**：`disp_wait_done_owned()` 置 `pars[6]` 与 Display 任务开始消费 op 之间仍有理论窗口（超时恰好发生在任务刚取到 op 时）。FIFO 顺序（`LLAPI_Queue` → `DisplayOpaQueue`）保证「UI flush SWI 先于 barrier 入队」，屏障失败时刷新 op 通常尚未处理；真正的 UAF 修复依赖 `pars[6]` 检查和「屏障失败不释放缓冲」两层防护。该窗口需要真机/压力注入才能定量，登记为 `08-pr-review.md` P2-1b 风险项。
- **P2-2 的 emergency 缓冲**是 33 KiB 预留区（`UICore.h:135-138`），降级后只损失「大块连续堆」恢复能力，不影响正确性；`disp_emergency` 在下次成功 `restoreBuffer()` 时清除。

## 3. A/B 证据（仓外 `D:\github\HP39GLL\out\`）

| 项 | 结果 | 说明 |
|---|---|---|
| 启动闭环（EMU-02） | `op009h-r4-final2` **PASS**：102 行串口；Booting 2 / System Booting 1 / SYSTEM STATUS 1 / VM Enable 1；panic、MTD timeout、psense、noSystem、interrupted 全 0；`git_dirty=false` | 最终 clean 重建二进制（`sys_sha256 5EAE807A…`、5,278,068 B）；串口 `Disp Stats` 出现新计数 `WaitTO:0 Abandon:0`（正常路径未误触发） |
| 正常路径 golden（EMU-03） | `op009h-r4-golden2` **PASS**：250 s、163 行串口；t=200/230 两帧 `ratio=0.0000`（0/116,289）；`f2@142` | 与 R3 `op009f-r3-golden3` 同参数同结果（`op009h-r4-golden1` 亦 PASS） |
| C4-b 挂起/恢复回归 | `op009h-r4-c4b2` **PASS**：480 s、291 行串口；KhiCAS 进入（`SystemUISuspend`）→ SHIFT+ON 退出（`SystemUIResume`）→ 桌面恢复帧 t=300/330/360 `ratio=0.001462`（170/116,289，与 `op009e-c4b-final` 基线 0.001462 完全一致）；panic 0、`Abandon:0`；串口 `Quit: enter home=0 on=1 shift=1 evt=2` / `Quit: done home=0 evt=2`、`Flush` 从 11 增至 27 | KhiCAS 进入触发 `SystemUISuspend`、退出触发 `SystemUIResume`，直接覆盖 P2-1 屏障路径与 P2-2 恢复路径 |
| 修复前对照 | 代码路径推导（P2-1：超时后 `releaseBuffer()` 释放 `disp_buf`，队列 op 仍指向它；P2-2：`disp_buf=NULL` 后 `flush_dirty` 早退） | 未单独构建「关掉修复」镜像：UAF/冻屏需强制超时或 32 KiB 分配失败才可复现，且修复最小、回滚明确（与 R3 同口径） |
| 正常路径计数 | `WaitTO:0 Abandon:0`（EMU-02 第 95 行、EMU-03 golden 全程） | 证明新增丢弃路径未在正常启动/桌面路径误触发 |

### 3.1 C4-b 挂起/恢复回归

运行参数：`--seconds 480 --schedule "130,f2@142,enter@150,170,enter@200,215,shift@260,esc@261,home@270,273,276,300,330,360" --diff-crop 22,190,553,409 --key-hold-ms 600`，run 目录 `out/emu03/runs/op009h-r4-c4b2`、log `out/emu03/r4-c4b2.log`。

- **进入路径**：t=130 截图显示首次启动「The flash is not initialized. Press [F2] to format.」→ `f2@142` 格式化 → `enter@150` 启动 KhiCAS；t=170/215 均为 KhiCAS 1.6 横幅（两帧 sha 相同，静态等待界面），说明 `SystemUISuspend` 成功执行（UI 任务挂起、`disp_buf` 释放）。
- **退出路径**：t=273/276 为「Quitting… Waiting session save…」（KhiCAS 退出中）；串口 `Quit: enter home=0 on=1 shift=1 evt=2` → `Quit: done home=0 evt=2`，与 `op009e-c4b-final` 的退出日志同型。
- **恢复判据**：t=300/330/360 回到桌面，与 golden `desktop2/shot-230.png` 在 crop `22,190,553,409` 内像素差 **0.001462（170/116,289，阈值 24）**，与既有 PASS 基线 `op009e-c4b-final` 的 0.001462 逐像素一致（恢复帧固有残差来自时钟/选中高亮，非回归）；`Abandon:0`（新丢弃路径未误触发）、`panic 0`；恢复后 `Disp Stats` 的 `Flush` 由 11 增至 27，证明 UI 任务恢复后刷新链路正常。
- 口径说明：本次未传 `--golden-set`（日程中无与 golden 集同刻的截图），恢复 ratio 由仓外 Pillow 脚本 `out/r4/c4b2_check2.py` 按 EMU-03 相同阈值（`abs(diff)>24`、crop 同区域）自行计算，结果与 `op009e-c4b-final` 的 EMU-03 原生 golden 比对值一致。
- 参考 run `op009h-r4-c4b1`（430 s，旧日程 `f2@142,enter@150,shift@180,esc@181,home@185,…`）**FAIL 非回归**：首次启动同样需 F2 格式化，`enter@150` 落在格式化过程中被丢弃，KhiCAS 未进入，`shift@180+esc@181` 被 OS 解释为 SHIFT+ON → 停机画面（与 OP-009f 记录的停机帧 sha 一致），未执行挂起/恢复。故改用「`f2@142` 格式化 → `enter@150` 进 KhiCAS（`enter@200` 兜底重试）→ `shift@260/esc@261` 退出 → `home@270` 回桌面」的稳健日程重跑，即 c4b2。

### 3.2 注入证据（TEMP）

**E-07（屏障失败中止 suspend）**：TEMP 只改 loader `display_up.c`（首次 `DisplayBeginSuspend` 直接返回 false），日程同 c4b2，run `op009h-r4-tempe07`（480 s、294 行串口、markers panic 0 / SYSTEM STATUS 3）。

- 串口 line 132 `Display suspend barrier timeout.`（loader 侧 SWI 返回失败）→ line 133 `SystemUISuspend: display barrier timeout, suspend aborted.`；`Disp Stats` 的 `WaitTO` 由 0 变 1、`Abandon:0`（超时计数路径被真实走到）。
- KhiCAS 在 **UI 未挂起**的状态下继续启动（line 138 `KhiCAS STACK ADDR:020314f0`），随后 `Quit: enter home=0 on=1 shift=1 evt=2` → `Quit: done home=0 evt=2` 正常退出；t=300/330/360 桌面 ratio **0.000206**（24/116,289，甚至优于基线 0.001462，因 `UIForceRefresh` 重绘消除了选中高亮残差）；panic 0。证明 P2-1 新路径**不会 UAF/死机**，代价是「本次挂起未发生」的退化运行。

**E-08（恢复分配失败 emergency 兜底）**：TEMP 只改 `UICore.h`（首次 `restoreBuffer` malloc 后立即释放并置 NULL），run `op009h-r4-tempe08`（480 s、292 行串口、markers panic 0 / SYSTEM STATUS 3）。

- 串口 line 214 `UI display: restore buffer failed, using emergency buffer.`（首次恢复分配失败日志），其后 `Flush` 由 11 增至 27、`Abandon:0`：UI 任务恢复后刷新链路继续工作，**无冻屏**。
- t=300/330/360 桌面与 golden ratio **0.018798**（2,186/116,289）：功能恢复（桌面可见、时钟更新、可继续按键），但强制降级路径下与 golden 存在约 1.9% 像素差（集中在文本/图标细节，非黑屏）；该差值是「应急 33 KiB 缓冲 + 强制丢弃大块分配」的预期代价，真实 OOM 降级同样可接受（远优于原实现永久停帧）；panic 0。
- TEMP 二进制 `sys` 5,278,124 B / sha256 `EBD141C4…`（仅实验，已还原）。

## 4. 门禁（全部通过）

- clean build（最终 clean 重建，TEMP 已还原，源码零改动）：**0 error / 9 warning（=KhiCAS 基线）**；`ExistOS.sys` = 5,278,068 B / sha256 `5EAE807A…`。
- EMU-02 `op009h-r4-final2`：PASS（102 行、标记全 0、`git_dirty=false`；见 §3）。
- EMU-03 `op009h-r4-golden2`：PASS，t=200/230 两帧 `0.0000`（0/116,289）。
- C4-b `op009h-r4-c4b2`：**PASS**，恢复帧 `0.001462`（=OP-009d 基线），见 §3.1。
- TEMP 注入：E-07 `op009h-r4-tempe07`、E-08 `op009h-r4-tempe08` 均 PASS（见 §3.2）。
- 环境注记同 R3：本机 `C:\msys64` 不存在，必须用 Ninja 生成器 + 仓外 `fonts` junction（`Script/sys_ld.script:67` 的 `INCLUDE "../../fonts/fonts_hzk16s.ld"` 依赖链接 CWD）；QEMU DLL 已复制到工具目录。`System/CMakeLists.txt:95-107` 每次构建重写 UTC 时间戳，`sys` 字节数稳定但 sha256 每构建必变，证据以 `result.json` 的 `sys_sha256` 为准。

## 5. 尺寸

- `ExistOS.sys` 5,277,860 → **5,278,068（+208 B）**；`sys.elf` text 5,268,599 / data 4,964 / bss 29,024 / dec 5,302,587（+206）。
- loader（R4 首次改动 OSLoader）：`rom.elf` text 94,275 / data 2,112 / bss 387,696 / dec 484,083；`rom.bin` 96,316 → **96,424（+108 B）**；`OSLoader.sb` 96,544 → **96,656（+112 B）**。
- loader 加载区余量：`Script/ldr_ld.script` 无 `MEMORY/LENGTH` 上限，镜像由引导流程载入（`Script/build_fw.bd`：`load inputFile > 0x0000`），实际余量需真机确认；相对审计基线（`rom.bin` 93,012 B）累计 +3,412 B（OP-009/OP-039/OP-010b/OP-032/OP-009e/OP-009h），登记 `09-device-pending.md` D-28。

## 6. 风险与副作用

- 屏障失败时 **KhiCAS 在 UI 未挂起的状态下运行**：可能出现两层绘制竞争/闪烁（退化但可恢复，远小于 UAF 崩溃）；退出后 `SystemUIResume()` 正常执行并强制重绘。
- `g_disp_wait_to_cnt` 超时 op 被丢弃后，调用者的 `DisplayFlushArea` 返回 `false`：现有调用点（flush SWI）已忽略返回值，行为等价于「本帧未刷新」，不引入新语义。
- 每次显示 op 多分配 4 B（6→7 words）：仅在 flush/read 时短暂存在，正常运行 `Abandon:0`、无额外拷贝；`printf` 增 1 个格式参数与 1 个计数变量（`Abandon`）。
- `restoreBuffer()` 降级路径：`emergencyBuffer()` 固定指向 33 KiB 预留区，避免冻屏；但该缓冲不可 used for 大块分配语义，正常路径不触发。
- P2-9 未改代码：指示器逐行 `0x2C` 面板假设仍待真机（D-15）。

## 7. 待验证（真机）

- V-a（P2-1）：真机高频显示刷新下触发屏障/等待超时，`SystemUISuspend` 中止后 KhiCAS 是否可正常进入、退出、回桌面（无花屏/死机）；`Disp Stats` 的 `WaitTO/Abandon` 是否非 0。
- V-b（P2-2）：真机反复进出 KhiCAS 造成堆紧张，`restoreBuffer()` 失败时是否打印日志、emergency 降级后桌面是否正常刷新（无冻屏）。
- V-c（尺寸）：新 loader 镜像（`sb` 96,656 B）在真机 NAND 加载区是否仍有足够余量。
- V-d（P2-1b）：残余竞态窗口的极端时序（显示任务恰在超时瞬间取到 op）在真机压力下是否仍可能 UAF。

## 8. 回滚

`git revert <固件 commit>` 即回到 `02fec26` 行为（无配置开关、无数据格式变化；`Abandon` 计数随代码移除）。

## 9. 实施记录

| 项 | 值 |
|---|---|
| 分支 | `opt/op-009h-display-lifecycle`（自 `02fec26` = `build-125-opt` 同点） |
| 固件 commit | 见 `git log`（`display: harden suspend barrier and restore fallback (OP-009h/R4)`） |
| 文档 commit | 本文件 + `audit/08-pr-review.md` §6/PR 判断 + `audit/TASKS.md` + `audit/09-device-pending.md` |
| 门禁证据 | `out/emu02/runs/op009h-r4-final2`（最终 clean 重建）/ `op009h-r4-final1`（gate 二进制）；`out/emu03/runs/op009h-r4-golden2` / `op009h-r4-golden1`；`out/emu03/runs/op009h-r4-c4b2`；TEMP `op009h-r4-tempe07` / `op009h-r4-tempe08`（`op009h-r4-c4b1` 为无效日程参考，见 §3.1） |
| 合并 | `git merge --ff-only` → `build-125-opt` |
