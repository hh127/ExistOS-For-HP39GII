# OP-009e 阶段 3 设计：KhiCAS 退出键序不稳定（V2）

> 来源：OP-009 C4-b 验证（`audit/03-design-OP-009-C4C6.md` §14）与 OP-009d 复测（`audit/03-design-OP-009d.md` §7.4）。
> 仓库 `ExistOS-For-HP39GII`｜分支 `build-125-opt`｜HEAD `804027b`｜2026-11-30
> 阶段 3：只读源码，只写 `audit/`；本文件提交后**停等批准**再进阶段 4。

## 0. 问题（可复现事实）

EMU-03 中 KhiCAS 的**进入**稳定，**退出**不稳定：`SHIFT`（置 keyStatus bit0）+ `ON` 触发退出流程后，屏幕出现法文提示 `Taper HOME plusieurs fois pour quitter KhiCAS`，需要连按 `HOME`；实测：

| tag | 操作 | 结果 |
| :--- | :--- | :--- |
| `op009d-c4b-p1` | shift@200,esc@201,home×4@205–214 | 退出成功，t=228/242 回桌面（ratio 0.0015） |
| `op009d-c4b-mc2` | shift@200,esc@202,home×5@210–222 | 退出成功，t=235/250 回桌面（0.0015） |
| `op009-c4b-run2` | 同 schedule 第二次运行 | **只进入 1 次、退出失败**：t=230…299 画面恒定 0.1792，KhiCAS 屏显示 **`memory error`**，无 `UICore R` |
| `op009-c4b-homeonly` | 仅 HOME×4、不按 SHIFT+ON | 不退出，同样 `memory error` 画面 |
| `op009-c4b-cycle4` | 退出未完成即再次 ENTER | `UICore R`+`KhiCAS R` 并存、UICore CPU 81–84%、画面恒定 0.8538 |

人机界面后果：一旦卡在退出确认，`SystemUIResume()` 永不执行（`khicasTask` 的 `SystemUISuspend()` 撤销不了），用户只能断电。

## 1. 源码证据（当前 HEAD `804027b`）

| 位置 | 事实 |
| :--- | :--- |
| `OSLoader/drivers/input/keyboard_up.c:10` | `volatile uint32_t g_latest_key_status;` —— 键盘状态是**单一最新电平**，不是事件队列 |
| `OSLoader/drivers/input/keyboard_up.c:108` | `keyQueue = xQueueCreate(32, sizeof(int))`（扫描→capt 的内部队列） |
| `OSLoader/drivers/input/keyboard_up.c:112-160` | `key_task` 每 20 ms `portKeyScan()/portGetChangedKey()`，变化时 `key_notify=(press<<16)|k`；`255`=无变化 |
| `OSLoader/drivers/input/keyboard_up.c:32-91` | `key_task_capt` 消费 `keyQueue` 维护 `g_latest_key_status`（ON 键有单独捕获状态机 `capt_ON_Key`） |
| `OSLoader/vectors.c:115-117` | `LL_FAST_SWI_CHECK_KEY` 直接返回 `g_latest_key_status`（**电平采样，非队列**） |
| `System/utils/sys_llapi.c:30` | guest `ll_vm_check_key` 即该 SWI 封装 |
| `System/core/SysIRQ.c:52-56` | 键盘 IRQ 只把 `par1/par2` 写入 `g_key/g_ket_press`，无事件累积 |
| `System/applications/user/khicas/kcasporing_gl.c:504-517` | `vGL_chkEsc()` 每次只读一次 `ll_vm_check_key()`，且只认 `KEY_ON` |
| `System/applications/user/khicas/kcasporing_gl.c:519-549` | **`vGL_getkey()` 电平差分 + 忙等**：`last_key/last_press` 与当前比较，`do{…}while(相同)`；两次轮询之间的按下/释放会被**吞掉**，且旧事件会被新事件覆盖 |
| `System/applications/user/khicas/khicas_stub.cpp:245-261` | SHIFT 依赖 `keyStatus`/`rshift` 两个软件锁存位（bit0 表示 SHIFT 已按） |
| `System/applications/user/khicas/khicas_stub.cpp:349-380` | 退出路径：`if(keyStatus&1)` → 画 "Quitting.../Waiting session save..." → `XcasExitCb()`（Xcas 内部清理，可能弹 `Taper HOME…`）→ `khicasRunning=false` → `vTaskDelay(1000)` → `SystemUIResume()` → `vTaskDelete(NULL)`；**无超时、无失败分支** |
| `System/applications/user/khicas/khicas_stub.cpp:1012-1014` | `SetQuitHandler()` 由预编译 KhiCAS 注册退出回调（`XcasExitCb`）；回调内部行为不在本仓库源码中 |
| `System/core/main.c:173-183` | 真实 KhiCAS 会话：`khicasTask` → `SystemUISuspend()` → `testcpp()`（`khicasRunning=true` + `vGL_Initialize()` + `kcas_main()`）→ `SystemUIResume()` → `vTaskDelete(NULL)`；正常退出时 stub 已在 :371 `SystemUIResume()` 并自删，故 `testcpp` 返回路径只在异常场景走到 |
| `System/utils/test.cpp:286-343` | `testcpp()` 入口；`shell_fontw/…`、`vGL_Initialize()` 失败即返回（`khicasRunning=false`，UI 仍被 `SystemUISuspend()` 挂起 → 同样卡死） |
| `System/third_party/freertos/include/SysConf.h:45` | `KhiCAS_STACK_SIZE (24*1024)`；此前审计的 "96 KiB" 为旧数据，以本行为准（24 KiB，guest 堆分配） |

**关键结论**：guest 侧所有键消费方（UICore、KhiCAS、SimpShell、`basic_api`）共享一个**电平型** `ll_vm_check_key()`；`vGL_getkey()` 的忙等差分在“Xcas 计算中/会话保存中”这类长间隙里**必然丢事件**。退出确认期（`XcasExitCb` 内）恰好是长间隙，因此 HOME 事件丢失、退出无法完成 → 卡死。`memory error` 文本来自预编译 KhiCAS 库（本仓库无该字符串），是退出/会话保存失败的另一症状，需与键丢失分开定位。

## 2. 根因假设与判定

| # | 假设 | 置信度 | 判定方法 |
| :--- | :--- | :--- | :--- |
| H1 | **键事件在电平接口处丢失**：`vGL_getkey()` 忙等差分吞掉 HOME/SHIFT 的按下/释放对，导致退出确认计数不足 | 高 | 在 loader（`key_task`）与 guest（`vGL_getkey`/stub）各加计数器：原始键事件数、被 `vGL_getkey` 返回数、每次退出流程观察到的 HOME 次数 |
| H2 | **`XcasExitCb()` 无超时**：会话保存/确认循环超过用户耐心或内部等待，任务阻塞且 `SystemUIResume()` 永不执行 | 高（构成卡死放大） | 加 `QuitEnter/QuitDone` 时间戳；若 `QuitDone-QuitEnter > 5 s` 记录并打印 |
| H3 | **退出期间 vGL 任务仍在画屏**：`khicasRunning=false` 在 `XcasExitCb()` **之后**才置位，`:409/:455` 的 flush/console 任务在清理期间继续抢 LCD；`SystemUIResume()` 后可能与 UI 重绘竞争 | 中 | 在 `khicasRunning=false` 提前后跑 C4-b，观察画面残差/`memory error` 是否变化 |
| H4 | **`memory error` 为 KhiCAS 内部会话保存失败**（FS/内存），与键序独立 | 中 | 记录退出期间 FS 错误计数与 guest 堆余量（`HeapMin`）；对照无 HOME 干扰的退出 |

## 3. 方案（M1–M5）

| # | 方案 | 内容 | 成本 |
| :--- | :--- | :--- | :--- |
| M1 | **loader 键事件队列**（真正的修复） | `keyboard_up.c` 增加 `key_event_queue`（32 项 × 4 B=128 B）与 `g_key_event_overflow`；`key_task` 每次检测到变化时 push `(press<<16)|k`；新增快速 SWI `LL_FAST_SWI_POP_KEY`（取 **+106**，待确认无冲突）返回队首事件或 0；guest 新增 `ll_vm_pop_key_event()` 并把 `vGL_getkey()/vGL_chkEsc()/stub 的 SHIFT/ON 处理`改为“取事件”而非“读电平”。**保留旧电平 API** 给 UICore/SimpShell（零行为变化） | loader +~140 B RAM/+~120 B ROM；guest +~80 B |
| M2 | **退出路径防御性加固** | `khicas_stub.cpp` 退出前 `keyStatus=0; rshift=0;`；把 `khicasRunning=false` **提前**到 `XcasExitCb()` 之前（先停 vGL 任务再保存会话，避免抢屏）；`SystemUIResume()` 前增加“无论如何执行”的清理语句；`vGL_Initialize()` 失败分支恢复 UI（目前直接 return，UI 永久挂起） | 2 文件 +20/−6 |
| M3 | **退出看门狗（仅观测）** | 若存在 `SystemUITask` 句柄，可创建一次性 `quitWatchdog`（复用现有任务，不新增栈）：在 `XcasExitCb` 前后打点，超 10 s 打印 `QuitTimeout` 并计数；**不强制恢复**（避免在未保存时毁会话） | +~40 B ROM，0 RAM |
| M4 | **可观测性** | loader `Disp Stats` 行后追加 `Key Stats: Evt:%lu Drop:%lu Overflow:%lu`；guest 退出流程打印 `Quit: enter/done/home_seen/err` | +~60 B |
| M5 | **文档/EMU 流程** | EMU-03 的 C4-b 标准日程固化（SHIFT+ON→HOME×5，间隔 3 s）；失败样本保留 `serial.log` 与截图 | 无 |

**推荐**：D1=M1+M2+M4（M3 仅计数、M5 流程）；先落 M4/M1 计数器（C1），用 EMU 实测确认 H1 后再接 M1 的行为切换与 M2（C2），避免盲改。

## 4. 决策点

- **D1**：修复层次 = **M1（传输层事件化）+M2（退出路径加固）**；不在 KhiCAS 二进制内部改（不可维护）。
- **D2**：新 SWI 编号 = `LL_FAST_SWI_BASE + 106`（当前最高用到 +103，+104/105 已被 suspend 占用——本设计需在实施时复核 `llapi_code.h` 与 `vectors.c`，冲突则顺延）。
- **D3**：旧电平 API 语义**不变**（UICore/Shell 不迁移，降低回归面）；KhiCAS 单独迁移。
- **D4**：计数值进入 release 串口输出（与 OP-039 风格一致）；`OP039_ENABLE=0` 时共享宏关闭。
- **D5**：`XcasExitCb` 超时**只记录不强制恢复**（保持会话安全），由用户长按 ON 断电兜底；若后续证明回调可安全放弃再另行设计。
- **D6**：不新增 KhiCAS 任务栈（guest 堆余量小：`HeapMin≈7.5 KB`），M2 只用现有任务。

## 5. 预期收益

- 退出成功率：EMU 下 C4-b 从“2 次成功 / 5 次尝试”提升到**目标 ≥9/10**（每 run 至少 1 次完整 SHIFT+ON→HOME→回桌面）。
- 消除“卡在 `Taper HOME…`/`memory error` 只能断电”的用户可见故障。
- 新增 `Key Stats` 行，后续任何键序问题可量化。

## 6. 风险与副作用

- R1：新 SWI 与旧 guest 兼容（旧 guest 不调用，无影响）；但 `vGL_getkey` 改为事件语义后若事件队列溢出（32 深），KhiCAS 快速连击可能表现为“延迟”而非“丢失”，需在 M4 计数中观察。
- R2：`khicasRunning=false` 提前可能让 vGL 任务在会话保存完成前停止刷新（画面冻结属预期），但必须确认 `XcasExitCb` 不依赖 vGL 刷新（待验证 V3）。
- R3：`vGL_Initialize()` 失败分支恢复 UI 的调用顺序需与 `SystemUISuspend()` 对称（V4）。
- R4：loader RAM 增量 ~140 B，SRAM 余量（约 40 KB）足够；`rom.elf dec` 预计 +200~300 B。

## 7. 验证与门禁

1. clean build：0 error / ≤9 warning（基线 9 条 KhiCAS `-Wregister`）。
2. EMU-02 `-Seconds 120`：PASS（Booting/SysBooting/STATUS/VMEnable，panic/timeout/psense=0）。
3. EMU-03 C4-b 重复：同日程 `f2@142,enter@165/178,shift@200,esc@202,home@210/213/216/219/222,235,250` × 5 次，判定：≥9/10 次退出成功、恢复帧 ratio ≤0.005、无 `memory error`、`Key Stats` 中 `Drop/Overflow` 不增长。
4. EMU-03 稳定态 golden：`f2@142,200,230`，t=200/230 `ratio=0.0000`（确认迁移未影响桌面路径）。
5. TEMP：M4 计数器为常驻而非 TEMP；任何临时探针提交前清零。

## 8. 回滚

- C1（计数器）与 C2（事件化+退出加固）各自独立 commit，可单独 `git revert`；回滚 C2 后 KhiCAS 回到电平接口，行为与当前一致。

## 9. 提交边界

- C1：`OSLoader/drivers/input/keyboard_up.c`、`OSLoader/LowLevelAPI/llapi.c`、`llapi_code.h`、`OSLoader/vectors.c`（新增计数器/SWI 骨架，不切换行为）+ guest `vGL_getkey` 计数打印。
- C2：guest `vGL_getkey/vGL_chkEsc` 迁移 + `khicas_stub.cpp` 退出加固。
- C3：`audit/03-design-OP-009e.md` 实施记录 + `audit/TASKS.md`。

## 10. 待验证清单

| # | 项 | 说明 |
| :--- | :--- | :--- |
| V1 | H1 是否成立 | 需 C1 计数器实测：`vGL_getkey` 返回的 HOME 次数 vs loader 原始事件 |
| V2 | `memory error` 来源 | 预编译 KhiCAS 库内（本仓库无字符串）；需对照“无 HOME 干扰退出”与“会话保存失败”两类样本 |
| V3 | `khicasRunning=false` 提前是否影响会话保存 | 需 EMU 观察保存后重启会话可恢复 |
| V4 | `vGL_Initialize()` 失败分支恢复 UI | 构造 OOM 失败（TEMP 注入）验证 `SystemUIResume` 对称 |
| V5 | SWI +106 空闲 | 实施时复核 `llapi_code.h`/`vectors.c` 全表 |
| V6 | 真机键速/长按差异 | EMU 600 ms hold ≠ 真机，真机需人工回归 |

## 11. 实施记录（阶段 4，2026-11-30，用户批准后执行）

### 11.1 结论先行：H1 被实测否定，V2 不属于键传输缺陷

C1 计数器在 EMU-03 上的实测（全部为 600 ms hold，golden crop `22,190,553,409`）：

| tag | 时长 | 进入 | 退出 | loader `Key Stats` | 结论 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `op009e-c1-exit1` | 300 s | 1 | 1（`Quit: enter`→`done`，home=0） | Evt 6 / Capt 6 / Ovf 0 | 单次退出成功 |
| `op009e-c1-cycle2` | 300 s | 2 | 2（两次 `Quit: done`） | Evt 34 / Capt 34 / Ovf 0 | 两循环成功 |
| `op009e-c1-stress1` | 470 s | 2 | 2 | Evt 18 / Capt 18 / Ovf 0 | 两循环成功 |
| `op009e-c4b-final` | 430 s | 2 | 2 | Evt 18 / Capt 18 / Ovf 0 | 两循环成功；t=200/230 golden 0.0015 |
| `op009e-c4b-final2`（含复位） | 430 s | 1 | 1 | Evt 18 / Capt 18 / Ovf 0 | 第二个循环未按调度进入（V8） |

- loader 侧 `key_task`/`key_task_capt` 在所有样本中 **Evt==Capt、Ovf=0** ⇒ 扫描→capt 队列与 `g_latest_key_status` 链路**没有观测到事件丢失**。
- 干净退出**不需要 HOME**（`Quit: enter home=0` 多次出现）；`Quit: enter → done` 间隔 <1 s，未观测到 H2 的长时间阻塞。
- **因此不实施 M1**（不新增 `LL_FAST_SWI_POP_KEY`、不把 `vGL_getkey` 切换为事件语义）：修复前提不成立，改动只会扩大回归面。M3（退出看门狗）亦不做（无超时证据）。

### 11.2 `Taper HOME…` 与 `memory error` 的真实语义（源码定案）

`Libs/src/khicas/kdisplay.cc`（预编译 KhiCAS 的源码副本，本仓库只作证据，不修改）：

- `restore_session()` 失败分支打印 `Taper HOME plusieurs fois` / `pour quitter KhiCAS.` / `quittez Khicas (HOME HOME HOME)` —— 这是**入口欢迎横幅**的通用移植文案（NumWorks/Nspire 口径），**不是退出确认**；HP39GII 的真实退出键是 `SHIFT`+`ON`（`khicas_stub.cpp:349-380`）。`op009-c4b-homeonly` 样本已证“只按 HOME 不退出”，符合源码。
- `kcas_main()` 主循环：`if ((expr = xcas::Console_GetLine(contextptr)) == NULL){ confirm("memory error",""); break; }` —— `memory error` 来自 `CONSOLE_MEM_ERR`（`console_malloc` 失败，即**入口/会话内存不足**），不是会话保存失败。
- `confirm()` 只接受 `KEY_CTRL_F1`/`KEY_CTRL_F6`（`EXE→F1`，`AC/EXIT/MENU→F6`），HOME/SHIFT 被循环吞掉 ⇒ 一旦进入该对话框，按 HOME 永远不会关闭，形成“退出键序卡死”的错觉。
- `SetQuitHandler(quit_save_session)`，`quit_save_session() = xcas::save_session(contextptr)`；该回调在 stub 的 ON 分支内同步调用，实测 <1 s 返回。

### 11.3 采纳的最小实现（commit `8865f62`，6 文件 +77/−1）

- 观测（常驻，非 TEMP）：
  - `OSLoader/drivers/input/keyboard_up.c`：`g_key_evt_cnt`（`key_task` 检测到的原始变化）、`g_key_capt_cnt`（`key_task_capt` 消费数）、`g_key_q_ovf`（`xQueueSend` 失败）；`OSLoader/start.c` 在 `Disp Stats` 后打印 `Key Stats: Evt:%lu Capt:%lu Ovf:%lu`。
  - `System/applications/user/khicas/kcasporing_gl.c`：`g_kc_key_calls/g_kc_key_events/g_kc_home_seen/g_kc_on_seen/g_kc_shift_seen`；`vGL_consoleTask` 只在计数变化时打印 `KhiKey:`，并以 15 s 心跳证明任务存活（避免日志洪水）。
  - `System/applications/user/khicas/khicas_stub.cpp`：`Quit: enter home=… on=… shift=… evt=…` 与 `Quit: done home=… evt=…` 两条退出标记。
- 加固：新增 `vGL_keyStateReset()`（`kcasporing_gl.c` 实现、`kcasporing_gl.h` 声明），在 `System/utils/test.cpp` 的 `testcpp()` 调 `vGL_Initialize()` 前清 `keyStatus=0; rshift=0;` —— 防止上一会话异常退出遗留的 SHIFT 锁存改变下一会话第一次 SHIFT 的语义（跨任务 static 状态泄漏）。

### 11.4 门禁与尺寸

- clean build（删 `build/`）：**0 error / 9 warning（=基线）**，10 s。
- 尺寸：`rom.elf` text **94,167** / data 2,112 / bss **387,804** / **dec 484,083（−3 vs OP-009d）**；`rom.bin` **96,316**、`OSLoader.sb` 96,544、`ExistOS.sys` **5,277,756（+560 vs 5,277,196）**。
- EMU-02 `op009e-final2`：**PASS**（449 行；Booting 2 / SysBooting 1 / STATUS 6 / VMEnable 1；panic·timeout·psense·noSystem·interrupted 全 0）。
- EMU-03 `op009e-golden2`：**PASS**（t=200/230 `ratio=0.0000`，116,289 px 全覆盖）。
- EMU-03 C4-b：`op009e-c4b-final`（C1-only 镜像）2/2 退出成功、桌面恢复 0.0015、`Evt==Capt 18/18`、`Ovf 0`；`op009e-c4b-final2`（含复位镜像）1/1 退出成功（第二循环未按调度进入，见 V8）。
- 证据目录（仓外，不提交）：`out/emu02/runs/op009e-final2`、`out/emu03/runs/{op009e-golden2,op009e-c1-exit1,op009e-c1-cycle2,op009e-c1-repro1,op009e-c1-stress1,op009e-c4b-final,op009e-c4b-final2}`。

### 11.5 V 清单更新

- **V1 已答**：H1 不成立（loader Evt==Capt、Ovf 0；KhiCAS 侧 `Quit` 成对）。
- **V2 已答**：`memory error` = KhiCAS `console_malloc` 失败（入口内存不足），非会话保存。
- V3/V4/V5 **不适用**（未实施 M1、未提前置 `khicasRunning=false`、无新 SWI）。
- V6（真机）仍待：SHIFT+ON 在真机长按/键速下未回归。
- **新增 V7**：入口 OOM 对话框只能由 F1/Back 关闭；是否在 KhiCAS 入口前做 guest 堆余量预检（并给用户可读提示）尚未设计——阈值不确定，暂不做。
- **新增 V8**：同一 430 s 窗口内第二次进入/退出的复现不稳定（`op009e-c4b-final2` 只完成 1 次），C4-b “≥9/10” 需拆成多次短 run 或延长窗口后另行统计。
- **新增 V9**：EMU-03 的 `home` 无 QCODES 映射（`emu03.py:42-47`），以原始 qcode 注入，frontpanel 有 Home 键（`hp39gii_frontpanel.c:652`，`HP39GII_FP_KEY(2,0)`）但 KhiCAS 的 HOME 语义与 HP39GII 真实键位存在移植口径差；后续测试应以 `shift`+`esc` 为唯一退出键序。

### 11.6 回滚

`git revert 8865f62`：观测与入口复位都不切换行为，回滚零风险；回滚后 `Key Stats`/`KhiKey`/`Quit` 行消失，KhiCAS 键锁存恢复旧语义。

