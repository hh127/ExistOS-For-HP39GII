# OP-009j（R5b）设计与实施记录：驱动自旋限界、路径截断拒绝、OOM 安全点与 KhiCAS 退出兜底

> 批次：**R5b**（`08-pr-review.md` §6「R5 观测/语义清理」后半）。父提交 `f5420b4`（R5a 合并）。
> 固件 commit `b334e0f`；文档 commit 见 `git log -1`（message `docs: OP-009j (R5b) implementation record + device-pending`）。环境：arm-none-eabi-gcc 10.3、Ninja 构建（ENV-04：本机 `C:/msys64` 缺失，Unix Makefiles 不可用）。

---

## 1. 问题定义

| ID | 问题 | 证据（改前，文件:行号） | 后果 |
|---|---|---|---|
| **P2-6** | OP-002 残余：驱动内无界自旋使 2 s 重试上限失效 | `OSLoader/HAL/mtd_up.c:148-192`（超时判定在 `portMTD*()` 返回之后）；`OSLoader/drivers/stmp_gpmi.c` 28 处 `while(SEMA/ECC_FIN/AHB_BYTES/APB_BYTES/probe[16])` | 通道卡住时驱动永不返回，MTD 任务 2 s 超时与重试路径永不执行；重试回跳时通道未复位 |
| **P2-11** | `ui_path_append()` 静默截断，超长路径可能截成另一条真实路径后被删除 | `System/graphics/UICore.cpp:78-88`（改前）、KEY_F5 删除路径 `:553`/`:562`、`getWholePath` `:1174-1180` | `UI_PATH_MAX=2048` 每级 ≤255 B，约 8 层可达；F5 用截断路径 `FS_DeleteFolderOrFile`，可能误删同名对象 |
| **P2-12** | `UI_OOM` 在任意任务上下文 flush 共享显示状态 | `UICore.cpp:210-222`（改前）；`System/core/main.c:271-276` malloc 失败钩子 | 钩子可能在 `uidisp` 未创建或 UI 绘制中被调用，新增并发面（OP-032 引入首次 flush） |
| **P2-13** | SHIFT+ON 退出依赖 `XcasExitCb` 非空且不阻塞，失败无兜底 | `System/applications/user/khicas/khicas_stub.cpp:352-386`（改前 if 无 else）；`main.c:173-183` | `XcasExitCb==NULL` 时 `SystemUIResume()` 执行不到，UI 永挂 |
| **P3-2** | `Key Stats Ovf` 永不递增（键队列满时键任务阻塞） | `OSLoader/drivers/input/keyboard_up.c:118-135`（改前 `xQueueSend(...,portMAX_DELAY)`） | 满队列时键任务永久阻塞，Ovf 计数失真，丢键不可观测 |
| **P3-9** | `draw_bmp` / GBK 字多置脏 1 行 | `System/graphics/UICore.h:228-236`、`:335`（改前 `mark_rows(y0,y0+h)` / `y0+16`） | 画 h 行却置脏 h+1 行，纯带宽浪费 |

---

## 2. 修改（7 文件 **+110/−64**）

| 文件 | 改动 | 关键位置（改后） |
|---|---|---|
| `OSLoader/drivers/stmp_gpmi.c` | 新增 `GPMI_SPIN_TIMEOUT_US 500000u`、`g_gpmi_spin_timeout_cnt`、`GPMI_SPIN_BOUNDED(cond)` 宏（`HW_DIGCTL_MICROSECONDS_RD()` 计时，超时计数并 break）；新增 `GPMI_AbortStuckDMA()`（复位 APBH 通道）；**28 处**硬件自旋全部改写为有界宏 | `:114-120`（宏/计数）、`:135-140`（Abort）、各 `GPMI_*` 函数内 28 处 |
| `OSLoader/HAL/mtd_up.c` | 声明 `GPMI_AbortStuckDMA()`；重试与最终失败两处 `portEnableIRQ(HW_IRQ_GPMI,false)` 之前复位通道 | `:15-16`、`:168`、`:180` |
| `OSLoader/start.c` | `extern volatile uint32_t g_gpmi_spin_timeout_cnt`；`Queue Stats` 行新增 `GPMIWaitTO:%lu` | `:54`、`:75`、`:1007` |
| `OSLoader/drivers/input/keyboard_up.c` | 键队列发送改非阻塞（超时 0），满队列不再卡死键任务，`Ovf` 计数恢复真实 | `:169-175` |
| `System/graphics/UICore.h` | `draw_bmp` 置脏 `y0+h-1`；GBK 字形置脏 `y0+15` | `:235`、`:335` |
| `System/graphics/UICore.cpp`（GBK） | `ui_path_append` 返回 `bool`（截断时写满并 NUL 后返回 false）；`getWholePath` 返回 `bool` 并聚合；KEY_F5 删除前先取完整路径，失败打印 `FS: path too long, delete rejected.` 且**拒删**；另一处调用改 `(void)`；`UI_OOM` 只置 `ui_oom_pending`，绘制体移入 `ui_show_oom_screen()`（含 `uidisp==NULL` 早退）；`UI_keyScanner` 循环首部在安全点消费标志 | `:80-95`、`:114`、`:576-589`、`:819`、`:216-230`、`:1205-1218`、`:1338-1341` |
| `System/applications/user/khicas/khicas_stub.cpp` | 给 SHIFT+ON 退出 if 增加 `else` 兜底：`XcasExitCb==NULL` 时打印 `Quit: XcasExitCb is NULL, resume UI without save.`、清 `khicasRunning`/`keyStatus`、`SystemUIResume()`、`vTaskDelete(NULL)`（不保存 session） | `:378-400` |

**取舍**：不改 `SystemUISuspend` 等调用者签名（避免触碰 10+ 调用点）；`ui_path_append` 截断时仍写满缓冲，使调用方打印/调试能看到尽力路径，但语义上视为失败；`UI_OOM` 的救援屏延迟到 UI 任务执行（若 UI 任务被挂起则推迟，钩子本身不再触碰显示状态）；P2-6 超时后**继续执行**并交由 ECC/校验与 MTD 超时路径收口（原实现为死锁，权衡取可观测失败）。

---

## 3. 证据

### 3.1 正常路径（clean build 二进制 `sys 5,278,396 B / sha256 C65F90FF…A866`）

- **EMU-02** `op009j-r5b-final2`（`-SkipBuild -Seconds 90`）：**PASS**，103 行串口；`Booting 2 / System Booting 1 / SYSTEM STATUS 1 / VM Enable 1`；`System Panic / MTD Waiting Timeout / psense / No System / Boot Interrupted` 全 0；证据 `out/emu02/runs/op009j-r5b-final2/result.json`。
- **EMU-03 golden** `op009j-r5b-golden2`：**PASS**，250 s、160 行；参数 `--golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600 --schedule f2@142,200,230`；t=200/230 两帧 **ratio 0.0000（0/116,289）**；证据 `out/emu03/runs/op009j-r5b-golden2/result.json`。
- 串口 `Disp Stats` 行 `WaitTO:0 Abandon:0`、`Queue Stats` 行 `GPMIWaitTO:0`：新自旋上限与 OOM/路径改动在正常路径**未误触发**。

### 3.2 KhiCAS C4-b（挂起/恢复回归）

- **`op009j-r5b-c4b4`（clean 二进制，`sys_sha256 c65f90ff…`，620 s、1540 行串口、11 截图）：PASS**。日程 `130,200,f2@142,enter@195,230,enter@270,320,380,440,shift@490,esc@491,520,home@525,530,540,580,600`（`--diff-crop 22,190,553,409 --key-hold-ms 600`）：t=130 首次启动提示 flash 未初始化 → `f2@142` 格式化 → `enter@195` 进 KhiCAS（串口 229 行 `KhiCAS STACK ADDR:020314f0`，t=230/320/380/440 为 KhiCAS 画面）→ `shift@490`+`esc@491` 退出（串口 930 行 `Quit: enter home=0 on=1 shift=1 evt=2`、944–952 行 session 状态转储、957–960 行 `/xcas/session.xw` 保存、963 行 `Quit: done home=0 evt=2`）→ `home@525` 回桌面；t=540/580/600 与 golden `desktop2/shot-230.png` 在 crop 内 **ratio 0.001462（170/116,289，阈值 24）= OP-009d 基线**，`System Panic` 0、退出后 UI 响应。
- 观测：KhiCAS 退出后 `Disp Stats` 首次出现 `WaitTO:2 Abandon:2`，随后稳定在 `WaitTO:3 Abandon:3`（串口 973/1015 行），发生在 `Quit: done` 之后——为退出一瞬仍处显示挂起的 flush 在等待 1 s 后按 **R4（OP-009h）**设计被丢弃并计数（R4 丢弃路径的真实触发，非异常；丢弃后桌面整屏重绘恢复 0.001462），`GPMIWaitTO:0` 全程为 0。
- **无效参考**：`op009j-r5b-c4b1`（增量二进制，KhiCAS 未启动 → SHIFT+ON 关机帧）、`op009j-r5b-c4b3`（clean 二进制但日程过紧：KhiCAS 控制台 t≈420 才出现，`shift@350` 落在启动横幅被忽略，t=420/460/500 仍在 KhiCAS 内 ratio 0.1112）。c4b4 以更宽松日程在**同一 clean 二进制**上取得有效证据。
- 证据路径：`out/emu03/runs/op009j-r5b-c4b4/result.json`、serial.log、shot-*.png（恢复帧比率由仓外 `out/r5b/inspect_c4b4.py` 以 Pillow 同阈值/同 crop 自算）。

### 3.3 故障路径未做 TEMP 注入的理由（登记而非跳过）

- P2-6 需硬件级 NAND 忙/坏块（EMU 无法注入 GPMI 卡死）→ 真机 **D-14**。
- P2-11 需 8 层超长路径；EMU 文件系统可构造，但判据是「打印并拒删」的行为，静态可核；真机深层目录用例 **D-19**。
- P2-12 需 malloc 失败压力（可用 TEMP 强制首次失败，但与 R4 E-08 同型，本轮未做）→ 真机内存压测 **D-20**。
- P2-13 需 `XcasExitCb==NULL` 的异常路径（KhiCAS 正常注册回调）→ 真机 KhiCAS 异常退出 **D-21**。

---

## 4. 门禁

| 门禁 | 参数 | 结果 |
|---|---|---|
| clean build | `rm -rf build` → `configure-ninja.ps1` → `build-ninja.ps1` | **0 error / 9 warning（=基线，全为 `Libs/src/khicas` 的 ISO C++17 `register`）**；日志 `out/phase0/r5b-build-final.log` |
| EMU-02 | `-Tag op009j-r5b-final2 -SkipBuild -Seconds 90` | PASS（见 §3.1） |
| EMU-03 golden | `--tag op009j-r5b-golden2 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600` | PASS（两帧 0.0000） |
| KhiCAS C4-b | `--tag op009j-r5b-c4b4 --seconds 620 --schedule "130,200,f2@142,enter@195,230,enter@270,320,380,440,shift@490,esc@491,520,home@525,530,540,580,600" --diff-crop "22,190,553,409" --key-hold-ms 600` | **PASS**（进/出 KhiCAS，恢复帧 0.001462 = OP-009d 基线；见 §3.2） |

**最终二进制**（clean build）：`ExistOS.sys` **5,278,396 B**、sha256 `C65F90FF60BD09F596433D06837F217E2F3D8848B78006AD0692A46352A1A866`；`System/CMakeLists.txt:95-107` 每次构建写入 UTC timestamp，故 **sha256 每构建必变、字节数稳定**，证据以 run 目录 `result.json` 的 `sys_sha256` 为准。

---

## 5. 尺寸（R5a → R5b）

| 产物 | R5a（`753d268`） | R5b | 增量 |
|---|---|---|---|
| `ExistOS.sys` | 5,278,164 | **5,278,396** | **+232 B** |
| `sys.elf` text / data / bss / dec | 5,268,695 / 4,964 / 29,024 / 5,302,683 | **5,268,929** / 4,964 / 29,024 / **5,302,917** | text **+234**、dec **+234**（RAM 不增） |
| `rom.bin` | 96,640 | **97,184** | **+544** |
| `OSLoader.sb` | 96,864 | **97,408** | **+544** |
| `rom.elf` text / data / bss / dec | 94,488 / 2,112 / 387,480 / 484,080 | **95,031** / 2,112 / 386,936 / **484,079** | text **+543**、dec **−1** |

loader 较 2026-11-28 门禁（`rom.bin` 93,760 / `sb` 93,984）累计 **+3,424 B**（R4 +108/+112、R5a +216/+208、R5b +544/+544），加载区余量真机验证见 **D-28**。

---

## 6. 风险与副作用

1. **500 ms 自旋上限**：正常 GPMI 命令为 µs 级，误触发概率低；若真机出现 `GPMIWaitTO>0` 需评估上限（D-14）。超时后继续执行依赖 ECC/校验与 MTD 超时路径收口，极端情形仍可能读脏数据——相对于原「永久死锁」，取「可观测失败」。
2. **`GPMI_AbortStuckDMA()`**：仅在 MTD 超时分支（重试前/最终失败前）调用，复位通道可能丢弃残留 DMA 状态，属失败路径清理，正常路径不触发。
3. **`ui_path_append` 语义**：截断时缓冲内容为「写满的截断串」但返回 false；调用方必须检查。当前只有 KEY_F5 检查并拒删，另一处（`:819`）显式 `(void)` 忽略（原语义）。
4. **`UI_OOM` 延迟渲染**：UI 任务长时间被挂起（KhiCAS 中）时 OOM 屏延迟显示；malloc 钩子本身不再触碰显示状态，避免并发 UB。
5. **KhiCAS 退出兜底**：`XcasExitCb==NULL` 时不保存 session 直接恢复 UI（可接受，修前为 UI 永挂）。
6. **P3-9 脏行减少 1 行**：`invalidateAll` / 整屏刷新路径仍覆盖，正确性不受影响。

---

## 7. 真机待验

| 编号 | 项 | 验证方法 |
|---|---|---|
| V-a | P2-6 驱动自旋上限：NAND 忙/坏块注入下 `GPMIWaitTO`、`MTD Waiting Timeout` 与失败上报 | 真机 NAND 故障注入（D-14） |
| V-b | P2-11 深层目录（≥8 层）删除：应打印拒绝且不误删 | 真机文件管理器（D-19） |
| V-c | P2-12 内存压测下 OOM 救援屏可见、无并发花屏 | 真机内存压测（D-20） |
| V-d | P2-13 KhiCAS 异常退出（`XcasExitCb==NULL`）后 UI 恢复 | 真机 KhiCAS 交互（D-21） |
| V-e | P3-2 满队列丢键观感与 `Ovf` 计数真实性 | 真机连按/长按（D-29） |

---

## 8. 回滚

- 整体：`git revert b334e0f`（7 文件一次回退），重建后 `sys` 应回到 5,278,164 B、clean build 0 error / 9 warning。
- 按文件：`git checkout f5420b4 -- OSLoader/drivers/stmp_gpmi.c OSLoader/HAL/mtd_up.c OSLoader/start.c OSLoader/drivers/input/keyboard_up.c System/graphics/UICore.h System/graphics/UICore.cpp System/applications/user/khicas/khicas_stub.cpp`。
- 注意 `UICore.cpp` 为 GBK+CRLF，回滚后仍须 `git diff --stat` 确认无整文件行级改动。

---

## 9. 实施记录

| 项 | 值 |
|---|---|
| 分支 | `opt/op-009j-r5b-robustness` |
| 父提交 | `f5420b4`（R5a 已合并） |
| 固件 commit | `b334e0f`（7 文件 **+110/−64**，message 见 git log） |
| 文档 commit | 本文件 + `TASKS.md` + `08-pr-review.md` + `09-device-pending.md`（message `docs: OP-009j (R5b) implementation record + device-pending`，hash 见 `git log -1`） |
| 门禁证据 | `out/emu02/runs/op009j-r5b-final2`、`out/emu03/runs/op009j-r5b-golden2`、`out/emu03/runs/op009j-r5b-c4b4`（c4b1/c4b3 为无效日程参考，见 §3.2） |
| 合并 | `git merge --ff-only build-125-opt`（合入后 74 commits ahead of `af62335`） |
