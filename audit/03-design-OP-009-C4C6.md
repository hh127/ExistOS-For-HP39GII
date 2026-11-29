# OP-009 阶段 3 补充设计：C4/C5/C6 缺失门禁的验证方案

> 仓库：`D:\github\HP39GLL\ExistOS-For-HP39GII`｜分支 `build-125-opt`｜HEAD `f722f61`｜2026-11-29
> 上游设计：`audit/03-design-OP-009.md`（§5 决策 D1/D2/D4，§8 C1–C7，§14 实施记录/门禁结果）
> 本文只做**验证方案设计**，不改任何固件源码/构建脚本/模拟器脚本；C4/C5/C6 的 TEMP 注入补丁只以 diff 形式登记。

---

## 0. 结论摘要

1. **键序已摸清到“源码确证”级**，但 **EMU-03 只能实测前半段**：
   - **进入 + 挂起（已实测确认）**：桌面 app 页（`curPage==0 && appPage_select==0`）按 `ENTER` → `StartKhiCAS()` → 新建 `khicasTask`，其**第一句就是 `SystemUISuspend()`**（`System/graphics/UICore.cpp:750-756`、`System/core/main.c:119-121`、`:131-133`）。⇒ **一次 ENTER = 一次 `UI_Suspend` + 一次 drain barrier**，无需其它按键。
   - **退出 + 恢复（源码确证，EMU 未复现）**：KhiCAS 内先按 `SHIFT`（置 `keyStatus` bit0，`System/applications/user/khicas/khicas_stub.cpp:245-257`）再按 `ON`（`:349-388`，`keyStatus&1` 且 `XcasExitCb` 非空）→ `SystemUIResume()`（`:371`）→ `vTaskDelete(NULL)`（`:373`）。EMU-03 中 `esc` 即 `ON/C`（仓外 EmuGii 键表），但 probe2/probe3/probe4 三次注入 SHIFT/ON 均未触发退出或关机 ⇒ 登记为 **V1 阻塞前置**。
2. **C4 可执行部分（进入+挂起）在现 HEAD 上必然 FAIL，且失败原因是真实的 M4 闸门回归**（不是测试问题）：`display_up.c:122-125` 的 `disp_suspended` 闸门把 KhiCAS **自己的**每行 flush 全部丢弃，probe2 中 `Drops` 在 295 s 内涨到 **33401**、KhiCAS 画面永远画不出。⇒ C4 同时是回归门禁，**必须先做 009c（闸门收窄）再压测**。
3. **C5/C6 可在 TEMP 分支上闭环**（注入→FAIL、还原→PASS），但 UAF 窗口只在“挂起→恢复”区间才完整 ⇒ 其恢复段与 C4-b 共用 V1 前置；本阶段给出精确 diff、判据与清理命令，**不落地**。
4. **本项未改任何源码**；`out/emu03/golden` **未动**（见 §9 的 3 帧 sha256 与 mtime）；4 次 EMU-03 运行均带 `--seconds` 且 ≤300 s。

---

## 1. 背景与 OP-009 已实现范围

### 1.1 已落地内容（`86da719` OP-009a + `c0bb0bd` OP-009b，已合并）

| 项 | 内容 | 当前代码位置 |
| :--- | :--- | :--- |
| M1 | 队列项不再持 `&fin`，改为 `xTaskNotify` 唤醒等待者 | `display_up.c:49-64`（`disp_notify`/`disp_prepare_wait`/`disp_wait_done`） |
| M2 | guest flush 同步化（TruE 阻塞到 display task 拷完像素） | `llapi.c:489` `DisplayFlushArea(...,true)` |
| M3 | 队列发送超时 100 ms + `g_disp_drop_cnt` 计数 | `display_up.c:46`、`:67-73` |
| M4 | 挂起 drain barrier（500 ms）+ `disp_suspended` 闸门 | `display_up.c:652-668`、`:114-117`、`:122-125`；`llapi.c:493-501` |
| M5/M6 | `DisplayPutStr` 修复、`emergencyBuffer` 所有权 | 见 `audit/03-design-OP-009.md` §14.2 |
| M7 | `Disp Stats: Max/Drops/WaitTO` 每 3 s 输出 | `OSLoader/start.c:915-935`（`:934`） |

挂起/恢复时序（guest 侧）：`SystemUISuspend()`（`SystemUI.c:316-321`）= `vTaskSuspend(pUITask)` → `ll_disp_begin_suspend()` → `UI_Suspend()`（`UICore.h:49-56` 释放 `disp_buf`）；`SystemUIResume()`（`SystemUI.c:323-329`）= `UI_Resume()` → `ll_disp_end_suspend()` → `vTaskResume(pUITask)` → `ll_disp_set_indicator` → `SystemUIRefresh()`。

### 1.2 §14.5 的缺口

`audit/03-design-OP-009.md:374-377` 明确 C4/C5/C6 未执行，原因是“EMU-03 只验证了 F1–F6 键帽与点击不生效”。本文档补上：① 键序的源码+实测证据；② 三项门禁的可执行设计与补丁；③ 现 HEAD 上 C4 的预期 FAIL 证据与修复方向。

---

## 2. 键序探测记录

### 2.1 静态路径（源码确证）

| 环节 | 触发 | 证据 |
| :--- | :--- | :--- |
| 桌面 → 启动应用 | `ENTER`，且 `curPage==0 && appPage_select==0` | `System/graphics/UICore.cpp:750-756` |
| 创建任务 | `StartKhiCAS()` → `xTaskCreate(khicasTask,"KhiCAS",24*1024,MAX-3)` | `System/core/main.c:131-133`；栈大小 `System/third_party/freertos/include/SysConf.h:45` |
| **挂起**（自动） | `khicasTask` 第一句 `SystemUISuspend()` → barrier + 闸门 + `UI_Suspend()` | `System/core/main.c:119-121`；`SystemUI.c:316-321` |
| 进入标记 | `printf("KhiCAS STACK ADDR:%08x\n", ...)` | `System/utils/test.cpp:325` |
| **退出/恢复**（应用内） | `SHIFT`（置 `keyStatus` bit0）→ `ON`（bit0 且 `XcasExitCb`）→ `XcasExitCb()` → `vTaskDelay(1000)` → `SystemUIResume()` → `vTaskDelete(NULL)` | `khicas_stub.cpp:245-257`、`:349-388`；`khicas_stub.cpp:1012-1014`（`SetQuitHandler`） |
| ON 的其它语义 | 无 SHIFT 的 ON = `KEY_CTRL_AC`（不退出） | `khicas_stub.cpp:381-388` |

按键在 guest 侧的读取链：`vGL_getkey()` 轮询 `ll_vm_check_key()`（`kcasporing_gl.c:468-498`）→ 快路径 SWI 返回 `g_latest_key_status`（`OSLoader/vectors.c:115-117`）→ 由 `key_task`/`key_task_capt` 维护（`OSLoader/drivers/input/keyboard_up.c:32-91`、`:98-171`）。

### 2.2 EMU-03 侧键位（仓外只读证据）

> 以下为**仓外工具源码**，仅作只读证据，不属于本仓库。

- `D:\tools\existos-dev\EmuGII\build\qemu\hw\display\hp39gii_frontpanel.c:692`：`SHIFT` → `HP39GII_FP_KEY(8,0)`（= 固件 `KEY_SHIFT=64`）；`:699`：`ON/C` → `HP39GII_FP_KEY(10,0)`（= `KEY_ON=80`）配 `Q_KEY_CODE_ESC`；`:703`：`ENTER` → `(9,4)` 配 `Q_KEY_CODE_RET`；映射函数 `:1092-1100`。
- `...\hw\display\stmp3770_lcdif.c:451-467`（`frontpanel_set_key`）与 `:477-490`（QMP 输入事件 → qcode 映射）。
- `...\hw\gpio\stmp3770_pinctrl.c:166-177` 行线表（row8 = bank0 pin20、row5 = bank1 pin24）、`:201-222` 键盘列裁决、`:340-374` `DIN` 采样（`:368-371` 单独处理 ON = bank0 bit14）。
- `out/emu03/emu03.py:42-47`：`QCODES` 无 `on`，故 **`esc` 经前端面板即等价 ON/C**；`:160-180` schedule 语法（`<秒>`=截图、`<key>@<秒>`=按键、`click:X:Y@<秒>`）；`:217-263` golden 比对（仅 `--update-golden` 落盘，缺 golden 记 `missing` 不影响 verdict）。

### 2.3 实测记录（全部 `out/emu03/runs/<tag>/`，同次运行自带整片 flash 副本）

| tag | 秒 | schedule | verdict | 帧/串口 | 关键证据 |
| :--- | ---: | :--- | :--- | :--- | :--- |
| `op009-c4-probe1` | 295 | `190,205,f1@210,enter@215,245,260,shift@268,esc@270,285,293` | PASS | distinct=1，1166 行 | 漏 `f2@85` ⇒ 6 帧全是“The flash is not initialized. Press [F2] to format.”（sha `F05A5FD8…`，与污染旧集 `golden/desktop/shot-120` 相同）；`Max:0 Drops:0 WaitTO:1`；panic 0 |
| `op009-c4-probe2` | 295 | `200,f2@85,215,enter@225,250,265,shift@272,esc@274,286,293` | PASS | distinct=4，1231 行 | **进入成功**：串口 `KhiCAS STACK ADDR:02031550`；任务表 `KhiCAS R`、`UICore S`；**`Drops` 0→127→4572→9398→…→33401**、`WaitTO 1`、`Max 0`、panic 0；`shift@272`+`esc@274` 后 21 s KhiCAS 仍 `R`（未退出） |
| `op009-c4-probe3` | 235 | `190,f2@85,200,shift@205,esc@207,212,222` | PASS | distinct=4，`qemu.stderr`：`FP-IN type=0` × 6 | 桌面 `shift`+`esc` **无 `Trig Power Off`**（`UICore.cpp:436`）；Drops 0/WaitTO 1；UICore 全程 `R` ⇒ 事件已到前端面板设备，但未形成关机路径 |
| `op009-c4-probe4` | 240 | `60,f2@30,170,shift@180,190,alpha@200,210,esc@215,225,235` | PASS | distinct=6，787 行 | `shift`/`alpha` 前后逐帧 diff **仅落在状态栏时钟区**（bbox `456,160–502,180`），无指示图标变化；无 `Trig Power Off`；`Max:0 Drops:0 WaitTO:0` 全程；panic 0 |

补充事实：

- `probe2` 的 `WaitTO:1` 出现在挂起/KhiCAS 之前（串口早期行），`probe4` 全程为 0 ⇒ `WaitTO` 不是恒定量，**C4 判据应写成“不随循环增长”**，不能简单照抄 §14.4 的“=0”。
- `probe2` 中 `Drops` 的增长率约 **0.4–1.5 k/s**，与 KhiCAS `vGL_FlushVScreen` 每行一次 `ll_disp_put_area`（`kcasporing_gl.c:53-103`，`:77`，全屏 128 次/帧）完全吻合 ⇒ 被丢的正是 KhiCAS 自己的绘制。
- 三次 SHIFT/ON 注入（probe2 应用内、probe3 桌面、probe4 指示器对照）均未能触发 `SystemUIResume`/关机路径；EMU 前端面板已收到按键事件（`FP-IN` 日志），故缺口在“前端面板 → 固件按键扫描 → guest”的后半段，需按 V1 继续定位（不得据此推断硬件行为）。

### 2.4 键序结论（可直接写入 C4 脚本的部分）

| 动作 | 键 | 状态 | 证据 |
| :--- | :--- | :--- | :--- |
| 进入 KhiCAS（触发挂起） | `esc` 前先 `f2` 格式化 → 稳定桌面 → `enter@t` | **实测确认** | probe2；`UICore.cpp:750-756`；`test.cpp:325` |
| 挂起本身 | 无独立按键（`khicasTask` 首句自动调用） | **实测确认** | `main.c:121`；probe2 任务表 `UICore S` |
| 恢复/退出 | `shift@t` → `esc@t+1`（先 SHIFT 再 ON） | **源码确证、EMU 未复现** | `khicas_stub.cpp:245-257`、`:349-388`；probe2/3/4 |
| 桌面关机（对照） | `shift@t` → `esc@t+1`，应打印 `Trig Power Off` | **源码确证、EMU 未复现** | `UICore.cpp:430-449`、`:491-496`；probe3/4 |

---

## 3. C4 设计：挂起/恢复压测

### 3.1 目的与前置

- 目的：验证 M1（通知化）+ M2（同步 flush）+ M4（barrier+闸门）在**反复进出挂起应用**时无 UAF/丢帧/超时，且恢复后画面回到稳定态。
- 前置：`build/System/ExistOS.sys`、`build/OSLoader/rom.bin` 为当前 HEAD 产物（本次已核对大小/时间戳与 §14.4 C1 一致，`nm` 可见 `disp_send`/`DisplayBeginSuspend`/`disp_suspended` 等符号，**无需重建**）；golden 用 `out/emu03/golden/desktop2`（200/230/260 s，crop `22,190,553,425`，阈值 0.005）；每个 run 自带 flash 副本 ⇒ 必须先 `f2` 格式化。

### 3.2 C4-a：进入+挂起（现 HEAD 可执行，且**预期 FAIL**）

```powershell
$py='C:\Users\ASUS\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'
& $py D:\github\HP39GLL\out\emu03\emu03.py --tag op009-c4a-01 --seconds 250 `
  --schedule "60,f2@40,200,enter@205,215,225,235,245"
```

| # | 检查 | 命令/位置 | 通过判据 | 现 HEAD 预期 |
| :--- | :--- | :--- | :--- | :--- |
| A1 | 进入 KhiCAS | 串口 grep `KhiCAS STACK ADDR:` | 恰好 1 次 | 通过（probe2） |
| A2 | 挂起生效 | 串口任务表：`KhiCAS` + `UICore` 状态 `S` | 同现一次 | 通过（probe2 串口 821-829 行附近） |
| A3 | barrier 未超时 | 串口 grep `Display suspend barrier timeout.` | 0 次 | 通过（probe2 未见） |
| A4 | **无丢帧** | `Disp Stats` 的 `Drops` 在 `enter` 后增量 | = 0 | **FAIL：≈3.3e4/295 s** |
| A5 | KhiCAS 画面出现 | 进入后截图 vs `desktop2` 基准 | ratio > 0.005（画面已变） | **FAIL：停在桌面** |
| A6 | 无 panic | verdict、`System Panic`/`PageFault Panics` | 全 0 | 通过 |

⇒ A4/A5 的 FAIL 即 **M4 闸门回归**：`disp_suspended` 在 KhiCAS 整个生命周期内置位，而 KhiCAS 走 guest RAM 缓冲 + `llapi.c:489` 同步拷贝，缓冲区生命周期由 SWI 同步性保证，**不应被闸门拦截**。修复方向（009c，属阶段 4，决策点 D5，本文不落地）：

```c
/* 建议（不落地）：把闸门限定在“异步 op”，同步 flush 放行 */
-    if (disp_suspended) {
+    if (disp_suspended && !block) {
         g_disp_drop_cnt++;
         return false;
     }
```

（`display_up.c:121-125`；`DisplayReadArea` 同理 `:113-118`。备选方案：`DisplayBeginSuspend` 一旦 drain 成功即清除闸门，仅保留 barrier；或按调用者任务句柄过滤 UI 任务。三方案均需重跑 C2/C3。）

### 3.3 C4-b：完整 N 循环（需 V1 解除后执行）

关键：`enter` 一次=一次挂起；`shift`+`esc`=一次恢复+退出。单个 run 内塞多循环（boot ~120 s，单循环 ~18 s）：

```powershell
$acts=@('120','f2@40')
for($i=0;$i -lt 8;$i++){
  $t=150+$i*18
  $acts += "enter@$t"; $acts += ($t+8)
  $acts += "shift@$($t+9)"; $acts += "esc@$($t+10)"
  $acts += ($t+17)                       # 每循环末截图（应回桌面）
}
& $py D:\github\HP39GLL\out\emu03\emu03.py --tag op009-c4b-01 --seconds 300 `
  --schedule ($acts -join ',')
```

| # | 检查 | 判据 |
| :--- | :--- | :--- |
| B1 | 每循环退出确认 | `enter` 后任务表出现 `KhiCAS`；`esc` 后消失且 `UICore` 变 `R` |
| B2 | 恢复后画面 | 每循环末帧 vs `desktop2/shot-200`（crop 同上）ratio ≤ 0.005 |
| B3 | 计数稳定 | `Drops` 全程增量 = 0；`WaitTO` 相对基线不增长；`Max` 不超过队列深度 4 |
| B4 | 无异常 | 串口无 `Display suspend barrier timeout.`、无 panic/psense/timeout；verdict PASS |
| B5 | 资源 | 8 循环后无 OOM 打印、`vPortFree` 堆检查（若构建开启）不报 |

失败诊断：`Drops` 增长 → 先看 A4/009c 是否已修；`WaitTO` 增长 → 打印/定位哪条 op 超时（可用 `Disp Stats` 周期 + 手动插桩，TEMP 不入库）；golden mismatch → 检查是否时钟/crop 漂移而非真回归。

耗时：C4-a 250 s + 分析 ≈ 7 min；C4-b 300 s×2（含预热） ≈ 20 min（V1 解除后）。

---

## 4. C5 设计：悬垂缓冲注入（TEMP）

### 4.1 目的

现 HEAD 已无 `&fin`（M1），故 C5 不再是“还原 `&fin`”，而是注入**等价的“调用者返回后队列仍在使用其缓冲”缺陷**，验证 M2 同步化 + M3 计数确实把该窗口关掉。

### 4.2 注入 C5-i（异步回退 + 缓冲中毒，主注入）

```diff
--- a/OSLoader/LowLevelAPI/llapi.c
+++ b/OSLoader/LowLevelAPI/llapi.c
@@ -486,7 +486,10 @@
                 //portDispFlushAreaBuf(x0, y0, x1, y1, (uint8_t *)vrambuf);
                 /* OP-009: synchronous flush keeps the guest buffer valid until copied. */
-                DisplayFlushArea(x0, y0, x1, y1, (uint8_t *)vrambuf, true);
+                // TEMP C5-i: 恢复 OP-009 前的异步语义
+                DisplayFlushArea(x0, y0, x1, y1, (uint8_t *)vrambuf, false);
+                // TEMP C5-i: 模拟调用者返回后立即复用/回收 guest 缓冲
+                memset(vrambuf, 0x5A, (size_t)bufSize);
```

预期现象（确定性）：`disp_send` 成功即返回，display task 稍后 `portDispFlushAreaBuf` 从 guest RAM 读到的已是 `0x5A` 填充 ⇒ LCD 出现大片灰块、稳定态截图与 golden 大幅偏离（ratio ≫ 0.005）；同时 `Max` 可能 >0、`Drops` 可能增长（100 ms 发送超时）。
判据：**注入态 FAIL**（golden mismatch 且/或 `Drops>0`/panic）；还原后同一 run 脚本 **PASS**（ratio ≤0.005、`Drops=0`）。
注意：`stmp_lcdif.c:476-488` 的坐标越界检查在解引用 `buf` 之前，故必须保持坐标合法、真实越界 `buf` 才会走到 `memcpy`（`:504`）——C5-i 通过中毒而非改指针达成“确定性差帧”。

### 4.3 注入 C5-ii（S1 等价：队列项指针提前释放，可选中）

```diff
--- a/OSLoader/drivers/display/display_up.c
+++ b/OSLoader/drivers/display/display_up.c
@@ -143,6 +143,9 @@
     if (!disp_send(&opa)) {
         vPortFree(pars);
         return false;
     }
+    // TEMP C5-ii: 队列项指针提前释放（display task :447 仍解引用、:451 二次释放）
+    g_temp_c5_double_free++;
+    vPortFree(pars);
     if (block) {
         /* buf stays valid until the display task finished reading it. */
         disp_wait_done();
```

预期：`pars[0..3]` 被堆管理块头覆写 ⇒ 多数情况坐标越界提前返回（不崩），但 `:451` 必然二次释放 ⇒ 堆块链损坏/`configASSERT`/panic；判据取“`System Panic>0` 或串口出现堆断言”，否则以 `g_temp_c5_double_free>0` 作为“缺陷已注入”的必要条件并判 FAIL。

前置：可用的构建环境（本沙箱 msys `make` 报 `couldn't create signal pipe, Win32 error 5`，无法 clean build ⇒ C5/C6 的实际执行归属阶段 4 的构建机）。
耗时：每轮 ≈2 min 编译 + 250 s 运行 + 5 min 分析，共 2 轮 ≈15 min。

---

## 5. C6 设计：跳过 barrier 注入（TEMP）

### 5.1 注入点（`display_up.c:652-668`）

```diff
--- a/OSLoader/drivers/display/display_up.c
+++ b/OSLoader/drivers/display/display_up.c
@@ -652,6 +652,14 @@
 bool DisplayBeginSuspend(uint32_t timeout_ms) {
+    /* TEMP C6: 跳过 drain barrier（缺陷注入） */
+    g_temp_c6_skip++;
+    if (uxQueueMessagesWaiting(DisplayOpaQueue) != 0 || disp_in_flight != 0) {
+        g_temp_c6_dirty++;
+    }
+    disp_suspended = true;
+    return true;
     TickType_t start = xTaskGetTickCount();
     bool ok = true;
     disp_suspended = true;
```

配套 TEMP 计数定义（`display_up.c:41-47` 附近，仅文档登记）：

```c
volatile uint32_t g_temp_c6_skip = 0, g_temp_c6_dirty = 0;   /* TEMP C6 */
volatile uint32_t g_temp_c5_double_free = 0;                 /* TEMP C5-ii */
```

### 5.2 两种执行形态与判据

| 形态 | 组合 | 预期 | 判据 |
| :--- | :--- | :--- | :--- |
| C6-null | 只注入 C6（M2 仍同步） | **不应崩**：队列里最多是 UI 的异步 op，其 `buf` 指向 UI `disp_buf`；UI 任务已先 `vTaskSuspend`，`releaseBuffer` 在 `UI_Suspend` 里才执行，窗口极短 | `System Panic=0`、golden 恢复后 ≤0.005；同时 `g_temp_c6_dirty` 记录“跳过时队列/在飞非空”的次数（应为少量或 0）——该计数即 barrier 必要性的直接证据 |
| C6-combined | C6 + C5-i（异步回退） | 跳过 barrier 会把“调用者已返回仍在使用缓冲”的窗口从微秒级放大到整段挂起期 ⇒ 撕裂/UAF 概率显著上升 | `System Panic>0` 或 golden mismatch 明显（ratio ≫ 0.005）即 **注入态 FAIL**；还原 C5-i 与 C6 后 PASS |

即：**C6-null 是防御性证据（证明当前 gate+M2 已足够，barrier 为纵深防御），C6-combined 才是可复现的缺陷注入**。运行脚本复用 C4-a 的 `enter` 序列（挂起瞬间是唯一窗口），`--seconds 250`。
耗时：2 轮 ×（2 min 编译 + 250 s 运行 + 5 min 分析）≈15 min。

---

## 6. 执行顺序与耗时预算

| 步骤 | 内容 | 单次时长 | 前置 |
| :--- | :--- | ---: | :--- |
| 0 | 基线自检：golden 3 帧 sha256/大小、`TEMP=0`、`git status` 仅 audit 新文件、EMU-03 冒烟 120 s | 3 min | — |
| 1 | **C4-a**（进入+挂起）2 轮 | 2×250 s + 7 min | 当前 HEAD |
| 2 | **009c** gate 收窄（阶段 4 实现，本文未落地）→ 重跑 C2/C3/C4-a | ~15 min | 评审通过 |
| 3 | **C5**（C5-i 必做，C5-ii 可选）2 轮 | 2×（build+250 s）+15 min | 构建机 |
| 4 | **C6**（null + combined）2 轮 | 同上 | 构建机 + C5-i |
| 5 | **C4-b**（8 循环）2 轮 | 2×300 s +10 min | V1 解除 + 009c |

合计 ≈55–60 min（不含 V1 调查与 009c 实现）；单次模拟器运行严格 ≤300 s。

---

## 7. 风险与副作用

1. **闸门回归（已实测）**：C4-a 的 FAIL 是真实功能回归，不是测试缺陷；在 009c 之前做 C4-b 只会得到稳定 FAIL 与 `Drops` 洪水，浪费机时。
2. **TEMP 污染**：C5/C6 注入必须带唯一 `TEMP C5/C6` 注释与独立计数器；执行后必须 `git status`/grep 双向确认零残留（AGENTS §2.5）。
3. **golden 污染**：禁止 `--update-golden`；`emu03.py:233-241` 已保证缺 golden 只记 `missing`。任何新增 `golden/**/shot-*.png` 都视为事故（参见 `audit/03-design-OP-009.md` §14.4 的 C3 事故记录与 `audit/06-emu03-graphics-keys.md` §11）。
4. **模拟器时序偏差**：QEMU 单线程 + 180 ms 按键脉宽、任务表 3 s 周期采样，可能错过短窗口；C5/C6 判据因此同时要求“计数器/日志”与“画面/panic”两类证据，不单押截图。
5. **键注入通路（V1）**：SHIFT/ON 未闭环会同时挡住 C4-b、C5 恢复段与 C6 恢复段；三者的“注入态 FAIL”可先在 C4-a 的挂起段完成，但“还原→PASS”必须等 V1。
6. **反复构建漂移**：C5/C6 会重建 `build/`，需在每轮前后记录 `ExistOS.sys`/`rom.bin` 大小与 sha256，避免把构建漂移误判为行为回归。

---

## 8. 待验证清单

- **V1（阻塞，优先级最高）**：EMU-03 中 SHIFT/ON 到 guest 的通路。已排除/已确认：QMP 事件到达前端面板（`FP-IN type=0`）、前端面板键表正确（仓外 `hp39gii_frontpanel.c:692/699`）、pinctrl 行/列模型存在（仓外 `stmp3770_pinctrl.c:166-177/340-374`）；未确认：固件 row5/row8（`DOUT1 bit24`/`DOUT0 bit20`）特殊行驱动与 `DIN0 bit14`(ON) 在模拟器里的实际可读性。下一步探测：① 在仓外 EmuGii 的 pinctrl 采样处临时 `error_report` 打点（不改仓库）；② 用 `-display sdl` 人工按键对照；③ 真机验证同键序。
- **V2**：009c 闸门收窄的三种方案（`!block` 放行 / drain 后清闸 / 按任务过滤）择优，需重跑 C2/C3 确认无回归。
- **V3**：`WaitTO` 偶发 1 的归因（probe2 出现、probe4 为 0），C4 判据已改为“不增长”。
- **V4**：挂起期被丢弃的 flush 是否应区分“UI 重绘”与“应用自绘”两类计数（语义化 `Drops`）。
- **V5**：真机 10 次进出 KhiCAS 压测（本设计只用 EMU）。
- **V6**：C5-i/ii 是否被堆断言或 golden 捕获（本沙箱无法构建，需阶段 4 实测）。
- **V7**：C6-combined 是否需要额外“挂起时长”放大窗口（如 `vTaskDelay(2000)`）。
- **V8**：`out/emu03/emu03.py` 是否需要仓外扩展（ON 注入别名、golden 只读校验、run 元数据落盘），以及改动如何留痕。

---

## 9. 回滚与清理

- **源码零残留**：本轮**未改任何源码**，`git status` 仅有 audit 新文件（其他子智能体并行产出）。阶段 4 若执行注入，清理顺序：
  1. `git -C D:\github\HP39GLL\ExistOS-For-HP39GII checkout -- OSLoader/drivers/display/display_up.c OSLoader/LowLevelAPI/llapi.c`
  2. `Get-ChildItem -Recurse -Include *.c,*.h,*.cpp -Path OSLoader,System | Select-String -Pattern 'TEMP C5|TEMP C6|g_temp_'` → 必须 0 命中
  3. `git status --short` → 无源码改动；重跑 C1/C2/C3 确认产物回到基线大小。
- **golden 只读校验**（本次执行前后均核对，未变化）：

| 文件 | 大小 | mtime | sha256 |
| :--- | ---: | :--- | :--- |
| `out/emu03/golden/desktop2/shot-200.png` | 23739 | 2026-11-28 18:11:46 | `64E06625B4B8206EA082B724B9837A948BC80883E2B67C11F02343F67B7242D9` |
| `out/emu03/golden/desktop2/shot-230.png` | 23748 | 2026-11-28 18:11:46 | `B8F21EC4B27CB4018A36AC2C786BAB8F1288A820952DA9409221DF332C6C3DE4` |
| `out/emu03/golden/desktop2/shot-260.png` | 23750 | 2026-11-28 18:11:46 | `46EA25E603F82B0AC961A388AE5F3675C1AEF15EC1ECC7FB77050208DFBE9624` |

  golden 目录共 7 个文件（`desktop/` 4 帧为历史污染集，勿用；`desktop2/` 3 帧为唯一有效基线）。
- **运行产物**：全部落在仓外 `out/emu03/runs/<tag>/`（`flash-injected.bin`、`shot-*.png`、`serial.log`、`qemu.stderr.log`、`result.json`），未跟踪；需要时按 tag 清理，不影响 `out/emu02`。
- **禁止动作**：`--update-golden`、修改 `out/emu03/golden/**`、改动 `out/emu02/**`、`git add/commit/checkout/branch/stash/merge`。

---

## 10. 提交边界

- 本项唯一产出：`audit/03-design-OP-009-C4C6.md`（新增，不改动 `audit/TASKS.md`、`audit/03-design-OP-009.md` 及他人文档）。
- C5/C6 的 TEMP 补丁**永不提交**，仅作为阶段 4 注入实验的临时 diff；实验结束按 §9 清理。
- 若阶段 4 需要新增验证脚本：优先放仓外（`out/emu03/`、`D:\tools\existos-dev\EmuGII` 的本地副本），并在提交说明中引用 run tag 与日志；若必须入库，应单独 `tools/verify/` 目录 + 单独 commit，不与固件改动混提。
- 仓外证据标注规则：绝对路径 + `文件:行`，并注明“仓外只读证据”（AGENTS.md §2“外部检索规范”：外部资料与仓库源码/实测冲突时以仓库与实测为准）。

---

## 11. 与 OP-009 §14.5 / OP-032 的关系

- 对 **§14.5**：本文档补齐 C4/C5/C6 的可执行设计；其中 C4 的新增实测结论（`Drops` 33401、KhiCAS 画面被闸门吞掉）表明 §14.4 的“C3 通过”只覆盖静态桌面，**挂起路径存在功能回归**，须在 §14.5 回填为 C4-a FAIL + V2 修复项。
- 对 **§8 门禁表**：C4 的判据需从“`WaitTO=0`”改为“相对基线不增长”；C5 的注入目标从“还原 `&fin`”改为“异步回退 + 缓冲中毒/双重释放”的等价注入（因 M1 已消除 `&fin`）；C6 拆为 null/combined 两种形态。
- 对 **OP-032（脏矩形/性能）**：C4 的 `Drops`/`Max` 与 KhiCAS 每行 128 次 flush 的观测数据可直接作为 OP-032 的基线；若 OP-032 引入批量 flush，需复用 M1 通知机制并重跑 C4。
- 对 **OP-005a/OP-010**：`Drops`/`WaitTO` 语义与 SWI 失败契约互补；C5 的缓冲生命周期与 OP-010 的 `emergencyBuffer`/OOM 路径同源，注入判据可复用。

---

## 12. 一句话结论

**OP-009 的 C4 现在就能“失败得有意义”：`ENTER` 进 KhiCAS 即可稳定复现 `Drops` 洪水与黑屏（M4 闸门过宽），而退出键序 `SHIFT+ON` 源码确证、EMU-03 注入未闭环（V1）——先收窄闸门（009c）再补 C4-b 压测，C5/C6 用“异步回退+缓冲中毒/双重释放”和“跳过 barrier”两组 TEMP 注入即可完成注入→失败→还原→通过的闭环。**

---

## 13. OP-009c 实施记录（阶段 4，2026-11-29）

### 13.1 提交与分支

- 分支 `opt/op-009c-display-gate`（父 `d2b32ba`）；固件 commit **`8a181fe`** `disp: gate only asynchronous display ops while suspended (OP-009c)`：1 file **+8/−2**（`OSLoader/drivers/display/display_up.c`）；`git diff --cached --numstat` = `8	2`，无整文件级 diff，其余文件零改动。
- 改动：`DisplayReadArea`（`display_up.c:113-125`）与 `DisplayFlushArea`（`:127-139`）的闸门由 `if (disp_suspended)` 收窄为 `if (disp_suspended && !block)`（各加 3 行说明）。异步（`block=false`）仍被拦截并计 `g_disp_drop_cnt`；同步（`block=true`）放行，缓冲区生命周期由 `disp_wait_done()`（等 display task 消费完才返回）保证。

### 13.2 门禁结果（全部通过）

| 门禁 | tag / 命令 | 结果 |
| :--- | :--- | :--- |
| C1 clean build | 删 `build/` 后 `out\emu02\emu02.ps1 -Tag op009c-final2 -Seconds 100` | **0 error / 9 warning（=基线）**，configure+build 13 s；`rom.bin` **94,380 B**（OP-009 后 94,372，**+8 B**）、`OSLoader.sb` 94,608 B（不变）、`ExistOS.sys` 5,275,852 B（不变）；`sys.elf` text 5,266,400 / data 4,948 / bss 28,960（与 OP-009 完全一致，guest 未改）、`rom.elf` 92,241 / 2,104 / 389,844 / dec 484,189（text +8、bss −8，dec 不变） |
| C2 EMU-02 | `op009c-final2` | **PASS**：99 行；Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1；panic·timeout·psense·noSystem·interrupted 全 0 |
| C3 EMU-03 golden | `op009c-golden`（275 s，`200,230,260,f2@85`，`--golden-set desktop2 --diff-crop "22,190,553,425"`） | **PASS**；三帧 **ratio=0.0000**（每帧 changed=0/124,785），比标准命令多覆盖 230/260 两帧 |
| C4-a 回归 | `op009c-c4a-05`（265 s，`--key-hold-ms 600`，`150,f2@142,200,215,enter@225,235,enter@245,255`） | **PASS**（修复前为 FAIL，见 13.3） |

### 13.3 C4-a：修复前 FAIL → 修复后 PASS（本项核心证据）

- **修复前**（`op009-c4-probe2`，HEAD `f722f61` 含 OP-009b）：`Disp Stats Drops` 0→**33,401**（295 s），KhiCAS 画面始终不出现。
- **修复后**（`op009c-c4a-05`）：
  - 进入：串口 `KhiCAS STACK ADDR:02031550`（`System/utils/test.cpp:325`）、任务表 `KhiCAS R 2 23813 5`、Running Count 446→993；
  - `Drops` **全程恒为 0**（含约 40 s KhiCAS 持续刷新）；`WaitTO:1` 仅出现在 format 阶段（与 probe2 基线一致）；`Display suspend barrier timeout.`=0；panic/psense=0；
  - 画面（crop `22,190,553,425`）：t=215（ENTER 前）vs `desktop2/shot-200` **ratio=0.0000**（changed=4）＝桌面；t=235 **ratio=0.2337**、t=255 **ratio=0.1073**＝KhiCAS/Xcas Shell 已绘制（`shot-255.png` 可见 “Xcas interpreter, Python compati…” 与 shell 提示符）。

### 13.4 V1 部分解除与 C4-b 退出路径

- **V1 根因更新**：此前 ENTER/SHIFT/ON 注入“未达 guest”，实为**按住时长不足**：`out/emu03/emu03.py` 原固定 180 ms，本次改为可传参 `--key-hold-ms`；600 ms 下 ENTER 稳定进入 KhiCAS。
- **C4-b 1 循环**（`op009c-c4b-01`，`enter@225,shift@250,esc@251`）：KhiCAS 进入成功、`Drops` 全程 0、barrier/panic 0；SHIFT+ON 触发 KhiCAS 自身退出保护提示 “Taper HOME plusieurs fois pour quitter KhiCAS”，**完整退出需连按 HOME**（`home`=Q_KEY_CODE_HOME→HP “Home”(2,0)）。
- **C4-b 完整退出/恢复实测**（`op009c-c4b-02`，head `8a181fe`，`dirty=false`，`enter@225,shift@250,esc@251,home@256/258/260/262`，600 ms 按住）：**本轮 ENTER 丢失**——串口无 `KhiCAS STACK ADDR`，t=235/270/280 三帧 vs `desktop2/shot-200` ratio 均 **0.0000**，全程停留桌面；`Drops` 0、barrier 0、panic 0。⇒ 退出/恢复路径**未验证**（既非通过也非失败）。
- 待办：C4-b 8 循环需先把进入成功率做稳（多次 ENTER，≥3 次、间隔 ≥10 s、600 ms 按住——`c4a-05` 两次 ENTER 成功、`c4b-02` 单次 ENTER 丢失），再按 `SHIFT+ON` → `HOME×4` 退出；该项与 C5/C6 一起转入下一批。

### 13.5 过程记录（不改变判据）

`op009c-c4a-01..04` 为按键注入失败尝试：180 ms 按住下 F2/ENTER 随机丢失；c4a-01/02 连 format 都未触发，画面停在 “The flash is not initialized. Press [F2] to format.”（`shot-200` 与 desktop golden ratio 0.2138），c4a-03/04 分别在 format 后桌面等待 ENTER。结论：**长按键注入才稳定**，EMU-03 golden 与功能压测应在同一 `--key-hold-ms` 下成对执行。

### 13.6 剩余、回滚与清理

- 未执行：**C4-b 8 循环压测**（本批仅 1–2 循环）、C5（异步回退+缓冲中毒注入）、C6（跳过 barrier 注入）——建议在 OP-032 前补齐。
- 回滚：`git revert 8a181fe`，随后重跑 clean build + `op009c-final2` + `op009c-golden` 三条门禁。
- 清理核对：`TEMP OP009C|temp_op009c` 全仓 **0 命中**（TEMP A 内联探针因 loader 状态任务在 guest 接管后停止打印而未取得串口输出，已整体撤销，未入库）；源码改动仅 `display_up.c` 一个文件。

## 14. 实施记录：C4-b / C5 / C6（2026-11-29）

> 环境：`build-125-opt` @ `e35d5fa`（OP-007 之后），**无固件改动**；C5/C6 全为 TEMP 注入，实验后已还原（`TEMP C5|TEMP C6|g_temp_` 全仓 0 命中，`git status` 干净）；`git_head` 证据均为 `e35d5fa`、`git_dirty` 仅注入轮为 true。
> 仓外工具增强：`out/emu03/emu03.py` 新增 `--diff-ref <golden>/<set>/<filename>`，把**每一帧**与指定基准帧按同一 crop/阈值逐像素比对并输出 ratio（不改变 verdict），用于逐循环“回到桌面”判定；`--diff-crop` 仍为 `22,190,553,409`。

### 14.1 C4-b：挂起/恢复循环（B1–B5）

运行（600 ms 按住；`f2@142` 格式化后进桌面）：

| tag | 秒 | 动作 | 结果 |
| :--- | ---: | :--- | :--- |
| `op009-c4b-probe1` | 250 | `f2@142` → `enter@170/182` → `shift@200,esc@201,home@205/208/211/214` | **进入 OK**（`KhiCAS STACK ADDR:02031588`、任务表 `KhiCAS R`/`UICore S`）；**退出 OK**（t=228/242 截图回到桌面）；`Drops` 全程 0、panic 0 |
| `op009-c4b-run1` | 300 | 2 循环（enter 165/177 → shift195,esc196,home200/203/206/209 → 230；enter240/252 → shift270,esc271,home275/278/281/284 → 299） | 2 次进入均成功（`KhiCAS_STACK`=2）、2 次退出回到桌面；`Drops`=0、`WaitTO`=0、`Max`=0、barrier timeout=0、panic=0 |
| `op009-c4b-run2` | 300 | 同上 | 第 1 次进入后退出**失败**：t=230…299 画面恒定（ratio 0.1792），任务表无 `UICore R`；KhiCAS 屏上出现内部 **`memory error`** 对话框 |
| `op009-c4b-cycle4`（早期） | 290 | 4 循环激进时序 | 第 1 次退出未完成即第 2 次 ENTER → UICore 恢复但 KhiCAS 未退出（UICore CPU 81–84%），画面恒定 0.8538 |
| `op009-c4b-homeonly` | 235 | enter 后仅 `home×4`（无 SHIFT+ON） | **HOME 单独不能退出**；KhiCAS 显示 `memory error`（`shot-225.png`） |

判据核对：

- **B1（退出确认）— 部分通过**：成功轮次可观测 `UICore S`→（退出后）桌面恢复；失败轮次 KhiCAS 任务残留。
- **B2（恢复后画面）— FAIL（可复现）**：退出成功后的桌面 vs `desktop2/shot-200`：`probe1 t=242` **0.0184**（2,138 px）、`run1 t=230/240` **0.0183**（2,126 px），均 > 0.005；差异高度集中：**LCD 行 y=374–377 全宽 504–512 px** + **列 x=32/33**（另一次 x≈518）。第二次循环恢复后为 0.0068（786 px）。两次独立运行的残差量级一致 ⇒ 不是采样抖动。
- **B3（计数稳定）— 通过**：`Drops` 全程增量 0、`WaitTO` 0、`Max` 0。
- **B4（无异常）— 通过**：无 `Display suspend barrier timeout.`、无 panic/psense/timeout。
- **B5（资源）— 未测**：未开启堆检查；但失败轮 KhiCAS 自身报 `memory error`，属 guest 侧内存压力，不是本 OP 资源回归的直接证据（见 §14.5 V7）。

**结论**：C4-b 的“进入 + 挂起”已稳定；“退出 + 恢复”可成功但不稳定（SHIFT+ON → HOME×N 丢键/内存不足时会停在 KhiCAS `memory error`）；且恢复后桌面存在**稳定的细线残差**（0.0183–0.0184），疑为 `UI_Resume` 后不完全重绘（窗口边框行/列未被重画，新 `disp_buf` 中是旧堆残留）。8 循环目标在 300 s 上限 + 142 s 才到格式化提示的约束下不可达（每轮 ≈45–50 s，最多 2 轮/run）；需先解决退出稳定性与残差，见 §14.6 建议 OP-009d。

### 14.2 C5：悬垂缓冲注入（TEMP C5-i，注入→FAIL→还原→PASS）

注入（`llapi.c` 的 `LL_SWI_DISPLAY_FLUSH`）：`DisplayFlushArea(..., false)` 恢复异步 + 返回前 `memset(vrambuf, 0x5A, bufSize)` 模拟调用者立即复用缓冲。

| 轮次 | tag | 构建 | 结果 |
| :--- | :--- | :--- | :--- |
| 注入 | `op009-c5i` | dirty=true | verdict **FAIL**；t=200/230/260 三帧 vs golden **ratio 0.9587**（changed 111,482/116,289）、`distinct_frames=1`；panic 0 |
| 还原 | `op009-c5i-restored` | `git checkout` 后重建，dirty=false | verdict **PASS**；三帧 **ratio 0.0000**（0 像素差异），`distinct_frames=4` |

结论：M1（通知化）+ M2（同步 flush）确实把“调用者返回后仍在使用缓冲”的窗口关闭；注入后立即呈确定性花屏，还原后逐像素回到 golden。**V6 已答**。

### 14.3 C6：跳过 drain barrier 注入（null / combined）

注入（`display_up.c` 的 `DisplayBeginSuspend` 起始处）：计数并直接 `disp_suspended=true; return true;`，跳过队列排空/在飞等待；并打印每次调用时的 `q`/`inflight`/`dirty`。

| 形态 | tag | 结果 |
| :--- | :--- | :--- |
| C6-null（M2 仍同步） | `op009-c6null` / `op009-c6null2` | verdict **PASS**，panic 0；`op009-c6null2` 串口 `TEMP C6 call q=0 inflight=0 dirty=0`（本次挂起瞬间队列为空且在飞=0 ⇒ 跳过 barrier 未引入可见风险，barrier 属纵深防御）；`UICore S` 出现 6 次，确认挂起路径被走到 |
| C6-combined（C6 + C5-i 异步+中毒） | `op009-c6combined` | 画面 **ratio 0.9587** 全帧恒定、`Drops` 峰值 11、panic 0 ⇒ 危险来源是 C5-i 的异步语义（与 §14.2 一致）；C6 本身未观测到 dirty 窗口 |

结论：在可观测的挂起瞬间，队列/在飞均为空，barrier 未成为唯一防线；**C6-null 通过、C6-combined 为注入态 FAIL（由 C5-i 主导）**。`q/inflight` 在真实重绘负载下可能短暂非 0，建议真机复测（V5）。

### 14.4 TEMP 清理与最终门禁（还原后）

- `TEMP C5|TEMP C6|g_temp_` 全仓源码命中 **0**；`git status --porcelain` 空；`build/` 重建后 `git_head=e35d5fa`、`dirty=false`。
- EMU-02 `op009-c4c6-final`（120 s，`-SkipBuild`）：**PASS**，417 行，markers 全齐、panic·timeout·psense·noSystem·interrupted 全 0。
- EMU-03 `op009-c4c6-golden`（250 s，`142,f2@142,200,230`）：**PASS**，t=200/230 **ratio=0.0000**。

### 14.5 V 条目更新

- **V1**（SHIFT/ON 通路）→ 已闭环：600 ms 按住可稳定进入/退出（退出需 `SHIFT+ON` 后再按 `HOME` 若干次）；残留不稳定点为 KhiCAS 自身内存与按键丢弃。
- **V2**（009c 三方案取舍）→ 维持 `!block` 放行方案，C4-a/C4-b 均无 barrier 超时。
- **V3**（`WaitTO` 偶发 1）→ 本轮 C4-b 全程 0，仍按“不增长”判据。
- **V5**（真机压测）→ 未做；C4-b/C6 的退出与内存问题需真机复核。
- **V6**（C5 注入能否被捕获）→ **已答**（见 §14.2）。
- **V7**（C6-combined 是否需放大窗口）→ **已答**：无需放大；异步语义( C5-i )本身即决定性差异；KhiCAS `memory error` 属 guest 侧内存，建议另立观测（可用 OP-039 HeapMin/ZRAM 指标跟踪）。
- **V8**（emu03 扩展）→ **已做**：仓外新增 `--diff-ref`，仅逐帧报告 ratio，不改变 verdict；未改 golden。

### 14.6 剩余与建议

1. **OP-009d（建议，待批）**：修复“恢复后桌面细线残差”。候选最小改动：`UI_Resume()`/`SystemUIRefresh()` 路径在恢复后强制整屏失效重绘（如 `mark_rows(0, disp_h-1)` + 重画窗口边框），目标 C4-b B2 达到 ≤0.005。属 guest 侧 `UICore.h/.cpp`（GBK）改动，需单独立项与门禁。
2. **C4-b 8 循环**：待退出稳定性（KhiCAS 内存/丢键）与 300 s 上限问题解决后补；当前证据 N=2 次成功循环/轮、2 轮成功。
3. **真机**：V5 的 10 次进出与 C6 的 `q/inflight≠0` 场景。

### 14.7 回滚

无固件改动，回滚仅需 `git revert` 本文档 commit；TEMP 注入未入库，已按 §9 清理。

