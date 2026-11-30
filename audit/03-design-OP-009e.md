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
