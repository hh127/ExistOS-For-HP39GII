# OP-009 阶段 3 设计：显示帧缓冲生命周期与异步 flush 解耦

- 日期：2026-11-29
- 阶段：阶段 5 第 2 点（用户选定；按“EMU-03 稳定态视觉门禁已就绪”推进）
- 基线：`build-125-opt` / `6bb44bf`（`af62335` + 23 commits；OP-009 涉及文件均未被前序 OP 改动，除 `start.c` 已加计数输出）
- 来源：`audit/02-summary.md:278-288`（OP-009，批次 4＋2）
- 状态：**设计完成，待阶段门批准 D1–D6**
- 约束：本阶段只读源码、只写 `audit/`；不改固件/模拟器

---

## 0. 结论摘要

OP-009 的真实缺陷比 02-summary 描述的“4 个请求持有裸指针”更宽：显示链路存在 **4 类缺陷族、9 个具体缺陷**——

1. **栈悬垂指针**（每次 `block=false` 的 flush 都把栈上 `&fin` 存进队列，显示任务事后写已返回的栈帧）；
2. **挂起 UAF**（`UI_Suspend()` 直接释放 `disp_buf`，队列中最多 4 个 flush 仍持有该缓冲指针，显示任务随后读取已释放堆块）；
3. **跨 SWI 撕裂/失效页**（guest 的 VRAM 指针以 `block=false` 交给显示任务，guest 可在 DMA 读取前重绘/释放/换页）；
4. **永久阻塞 + 静默**（所有 `xQueueSend` 用 `portMAX_DELAY`；显示任务被 `PING` 挂起或处理慢时，调用者（含 LLAPI 任务）无限阻塞；无任何计数）。

另有 2 个同文件/同对象缺陷可零风险同批修：`DisplayPutStr` 的 `malloc(strlen)` 少 1 B（每次调用越界写 1 B），`emergencyBuffer()` 把 `disp_buf` 指向静态 RAM 后 `releaseBuffer()` 会 `vPortFree` 非堆指针。

**推荐方案**：02-summary 的 (a) “挂起前排空两队列（同步 barrier）”，并叠加三项最小改动：
`fin` 改为**任务通知**（彻底消除栈悬垂）、guest flush 改为**同步**（消除跨 SWI 撕裂）、所有队列发送加**超时 + 计数**（消除永久阻塞并让故障可见）；驱动侧拷贝（方案 b）与双缓冲引用计数（方案 c）**不做**，留给 OP-032/009b。

预期 RAM 增量 ≈ +16 B（3 个 `volatile uint32_t` 计数 + 2 个标志），ROM 增量约 +600~900 B；**正常运行路径行为不变**，EMU-03 稳定态 golden 应保持 match。

---

## 1. 问题定义（现状与触发路径）

### 1.1 正常绘制路径

```
guest UI 任务 (UI_Task, System/graphics/SystemUI.c:299，栈 800 words)
  └─ UICore draw_* → UI_Display::drawf == ll_disp_put_area      (UICore.cpp:1196)
       └─ SWI LL_SWI_DISPLAY_FLUSH                             (llapi.c:456-490)
            └─ LLAPI 任务 (prio MAX-5, start.c:1048)
                 └─ DisplayFlushArea(..., block=false)          (llapi.c:488)
                      └─ xQueueSend(DisplayOpaQueue, portMAX_DELAY)   (display_up.c:87)
                           └─ Display 任务 (prio MAX-1, start.c:1039)
                                └─ portDispFlushAreaBuf(...)     (display_up.c:353 → stmp_lcdif.c:469)
                                     └─ 逐行 memcpy + LCDIF 同步寄存器写（CPU 忙等，无 DMA 回调）
```

- 队列深度：`DisplayOpaQueue = xQueueCreate(4, ...)`（display_up.c:558）——即“显示队列（4）”。
- 上游 `LLAPI_Queue` 深度 8（llapi.c:279）——即 02-summary 所说“最多 12 个 flush 请求”。
- 关键事实：`portDispFlushAreaBuf()` **是同步 CPU 循环**（stmp_lcdif.c:469-515：逐行 `memcpy` 到 `lineBuffer` 后 `LCDIF_WriteDAT`），没有 DMA 完成中断，所以“异步”只到队列为止；一旦 `Display` 任务取到该 op，`buf` 只在这次调用的执行期间被读。

### 1.2 挂起/恢复路径

```
guest 应用（如 KhiCAS / gb / emu48）: SystemUISuspend()
  ├─ vTaskSuspend(pUITask)          (SystemUI.c:315)
  └─ UI_Suspend() → uidisp->releaseBuffer() → vPortFree(disp_buf)   (UICore.cpp:356-358 / UICore.h:46-51)
SystemUIResume(): UI_Resume() → restoreBuffer() → pvPortMalloc(w*h) (UICore.cpp:360-362 / UICore.h:53-57)
```

挂起时**没有**任何“等待显示队列排空/在飞 flush 完成”的动作，也没有阻止挂起期间新 flush 进入的闸门。

---

## 2. 源码证据（当前 HEAD `6bb44bf`，逐条 `文件:行号`）

### 2.1 `OSLoader/drivers/display/display_up.c`

- `:558` `DisplayOpaQueue = xQueueCreate(4, sizeof(DisplayOpaQueue_t));` —— 队列深度 4。
- `:69-93` `DisplayFlushArea()`：
  - `:71` `uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));`
  - `:75` `volatile bool fin = false;` —— **栈上变量**；
  - `:82` `pars[5] = (uint32_t)&fin;` —— **栈地址入队**；
  - `:87` `xQueueSend(DisplayOpaQueue, &opa, portMAX_DELAY);`
  - `:88-92` `if (block) { while (fin == false) { vTaskDelay(2); } }` —— 仅 `block=true` 才等待；
  - **调用点 `llapi.c:488` 传 `block=false`** ⇒ 函数返回后队列里仍留 `&fin`。
- `:346-359` `DISPOPA_FLUSH_AREA` 处理：
  - `:351` `uint8_t *buf = (uint8_t *)curOpa.pars[4];`
  - `:353` `portDispFlushAreaBuf(x_start, y_start, x_end, y_end, buf);` —— 读 `buf`；
  - `:355-356` `bool *fin = (bool *)curOpa.pars[5]; *fin = true;` —— **写已返回函数的栈地址**（S1）；
  - `:358` `vPortFree(curOpa.pars);`
- `:47-67` `DisplayReadArea(..., uint8_t *buf, bool *fin)`：`:48` `*fin = false;`、`:62` `pars[5] = (uint32_t)fin;` —— 同为调用方指针入队。
  - 调用点 `OSLoader/start.c:787` `DisplayReadArea(0, y, 255, y + 2, vramBuf, &fin);` —— `fin` 为局部变量。
- `:112-119` `DisplayPutStr()`：
  - `:114` `uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));`
  - `:115` `char *str = pvPortMalloc(strlen(s));` —— **少 1 B**；
  - `:116` `strcpy(str, s);` —— 写入 `strlen(s)+1` 字节 ⇒ 每次调用堆越界写 1 B（S7）；且 `str` 分配在 `:117 if (!pars) return false;` 之前，`pars` 失败时 `str` 泄漏。
- `:325-361` `DisplayTask()`：`:337` `xQueueReceive(..., pdMS_TO_TICKS(50))`；`:342-359` flush 分支如上述。
- `:491-517` `DISPOPA_READ_VRAM` 分支：把 `portDispReadBackVRAM(...)` 结果写入 `buf` 后置 `*fin`（同 S6 指针模式）。

### 2.2 `OSLoader/LowLevelAPI/llapi.c`

- `:456-490` `case LL_SWI_DISPLAY_FLUSH:`：`:464-466` 校验 `para0`（guest VRAM 指针）为 `PERM_R`、`sp` 可读；`:473` `y1 = ((uint32_t *)currentCall.sp)[0]`；`:482-485` `bufSize = (y1-y0+1)*(x1-x0+1)`，`≤0 || >33*1024` 丢弃；`:488` `DisplayFlushArea(x0, y0, x1, y1, (uint8_t *)vrambuf, false);` —— **`block=false`（S4 的入口）**。
- LLAPI 任务在此 SWI 上仅调用（不等待），随后处理下一条 SWI；guest 已返回并可能立刻重绘/释放该 VRAM 页。

### 2.3 `System/graphics/`（guest 侧）

- `UICore.h:21` `uint8_t *disp_buf;`；`:34` `this->disp_buf = (uint8_t *)pvPortMalloc(display_width * display_height);`
- `UICore.h:42-44` `emergencyBuffer()`：`disp_buf = (uint8_t *)(RAM_BASE + BASIC_RAM_SIZE - 33 * 1024);` —— **非堆指针**；
- `UICore.h:46-51` `releaseBuffer()`：`if (disp_buf) { vPortFree(disp_buf); disp_buf = NULL; }` —— 对 `emergencyBuffer()` 设置的静态地址同样 `vPortFree`（S9）；
- `UICore.h:53-57` `restoreBuffer()`：`pvPortMalloc(disp_w * disp_h)`；
- `UICore.cpp:356-358` `UI_Suspend() { uidisp->releaseBuffer(); }`；`:360-362` `UI_Resume() { uidisp->restoreBuffer(); }`；
- `UICore.cpp:1196` `uidisp = new UI_Display(LCD_PIX_W, LCD_PIX_H, ll_disp_put_area);` —— `drawf` 即 guest SWI；
- `UICore.cpp:209-219` `UI_OOM()`：先 `uidisp->emergencyBuffer()` 再绘制 OOM 屏 ⇒ 若之后发生 suspend，`releaseBuffer()` 会释放静态地址（S9）。

### 2.4 `System/graphics/SystemUI.c` 与 `OSLoader/start.c`

- `SystemUI.c:299` `xTaskCreate(UI_Task, "UICore", 800, NULL, configMAX_CO_ROUTINE_PRIORITIES - 3, &pUITask);` —— `configMAX_CO_ROUTINE_PRIORITIES = 2`（`FreeRTOSConfig.h:97`）⇒ 实参 `-1`，`xTaskCreate` 内部钳到 `configMAX_PRIORITIES - 1 = 9`（`FreeRTOSConfig.h:52`），与显示任务同优先级。
- `SystemUI.c:314-318` `SystemUISuspend()`：`vTaskSuspend(pUITask)` → `UI_Suspend()`（释放缓冲，未排空队列）；
- `SystemUI.c:320-325` `SystemUIResume()`：`UI_Resume()` → `vTaskResume(pUITask)` → `SystemUIRefresh()`。
- 挂起期间仍可能进入的 flush 来源：guest 其他任务（非 UI 任务，未被挂起）仍可调 SWI；LLAPI 任务未挂起（`start.c:1048`），会照常把 op 入队。
- `start.c:1039` `xTaskCreate(vDispSvc, "Display Svc", ..., configMAX_PRIORITIES - 1, &pDispTask);`
- `start.c:421-426` `PING` 分支会 `vTaskSuspend(pDispTask)`（`:423`）——此时任何 `xQueueSend(portMAX_DELAY)` 的发送者将被永久阻塞（S2 的最坏触发点）。

### 2.5 已确认的“无异步 DMA”事实

- `OSLoader/drivers/display/stmp_lcdif.c:469-515` `portDispFlushAreaBuf()`：逐行 `LCDIF_CMD8/LCDIF_DAT32/memcpy/LCDIF_WriteDAT`，无队列、无中断、无回调；`:511-513` 仅用 `lineBuffer` 尾字节 `0x5A` 做哨兵自检。⇒ **只要在 `portDispFlushAreaBuf()` 返回前不释放/不复用 `buf`，就不会有 UAF**；问题全在“何时调用”与“指针生命周期”。

---

## 3. 缺陷清单

| ID | 缺陷 | 证据 | 后果 | 严重度 |
| :--- | :--- | :--- | :--- | :--- |
| **S1** | 栈悬垂指针：`&fin` 入队，`block=false` 返回，显示任务事后 `*fin=true` | `display_up.c:75,82,87-92`、`:355-356`；入口 `llapi.c:488` | 写已归还的栈帧（UB，可损坏调用者局部变量/返回地址；当前多因栈未复用而“侥幸”） | 高 |
| **S2** | 所有发送用 `portMAX_DELAY`，队列满时永久阻塞 | `display_up.c:44,66,87,109,130,147,162,180,199,217,236,254`；显示任务可被挂起 `start.c:423` | LLAPI/UI 任务挂死 → 全部慢速 SWI 停摆；无计数、无超时 | 高 |
| **S3** | `UI_Suspend` 释放 `disp_buf` 时队列最多 4 个 flush 持有该指针 | `UICore.cpp:356-358`、`UICore.h:46-51`、`display_up.c:346-358` | **读已释放堆块（UAF）**；撕裂；堆元数据损坏 | 高 |
| **S4** | guest VRAM 指针以 `block=false` 交给驱动，SWI 已返回 | `llapi.c:488`、`display_up.c:69-93` | guest 在驱动读前重绘/释放/换页 → 撕裂、读到复用页（VM 页可能被 zram/FTL 换出） | 高 |
| **S5** | 挂起期间无闸门：`SystemUISuspend` 只挂 UI 任务，其他 guest 任务仍可 flush | `SystemUI.c:314-318` | 释放后仍有新请求指向已释放缓冲 | 高 |
| **S6** | `DisplayReadArea` 同一“调用方指针入队”模式 | `display_up.c:47-48,62`、`start.c:787` | 维护菜单路径同样的悬垂写 | 中高 |
| **S7** | `DisplayPutStr`：`malloc(strlen)` + `strcpy`；`str` 分配在 `pars` 判空之前 | `display_up.c:114-118` | 每次调用堆越界写 1 B；`pars` 失败时 `str` 泄漏、`str` 失败时 `strcpy(NULL)` | 中高 |
| **S8** | 无任何队列深度/丢弃/等待超时计数 | `display_up.c` 全文 | 上述故障不可观测（与 OP-005a/OP-006b 的观测通道不一致） | 中 |
| **S9** | `emergencyBuffer()` 设置静态地址，`releaseBuffer()` 无条件 `vPortFree` | `UICore.h:42-51`、`UICore.cpp:209-219` | OOM 屏后再 suspend ⇒ 释放非堆指针 → 堆管理崩溃 | 中（仅 OOM 路径） |

---

## 4. 方案（最小化修改，M1–M7）

### M1 `fin`/`fin` 类指针全部改为“任务通知”（消除 S1/S6）

`display_up.c`：

```c
/* 统一用 TaskHandle_t 代替 bool*：0 表示非阻塞调用方 */
static inline void disp_notify(uint32_t waiter)
{
    if (waiter) {
        xTaskNotify((TaskHandle_t)waiter, 1, eSetBits);
    }
}
```

- `DisplayFlushArea(...)`：`TaskHandle_t waiter = block ? xTaskGetCurrentTaskHandle() : NULL;`
  - 发送前 `ulTaskNotifyTake(pdTRUE, 0);` 清陈旧通知；
  - `pars[5] = (uint32_t)waiter;`
  - `block` 时 `ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));`
- `DisplayTask` 的 `DISPOPA_FLUSH_AREA`：`:355-356` 替换为 `disp_notify(curOpa.pars[5]);`，仍 `vPortFree(curOpa.pars);`
- `DisplayReadArea`：把 `bool *fin` 形参改为 `bool block`，内部同 M1（`*fin` 完全移除）；`start.c:787` 调用点改为阻塞等待。
- 头文件 `HAL/display_up.h:35` 与所有调用点同步。

> 选择通知而非堆上 `bool` 的理由：通知归任务所有、无分配失败路径、无二次释放问题；等待超时后不产生悬垂写。

### M2 guest flush 同步化（消除 S4）

`llapi.c:488`：`DisplayFlushArea(x0, y0, x1, y1, (uint8_t *)vrambuf, true);`

- 语义：SWI 返回时该矩形已被 `portDispFlushAreaBuf()` 读完，guest 立即重绘/释放该页也安全；
- 代价：LLAPI 任务阻塞一次 flush（33 KiB 上限，逐行 CPU 写 LCDIF；估算 < 10 ms），期间其他慢速 SWI 排队（LLAPI 队列 8），不丢；
- 保留 `:464-485` 的地址/尺寸校验不变。

### M3 队列发送超时 + 丢弃计数（消除 S2/S8 的一半）

`display_up.c` 每处 `xQueueSend(..., portMAX_DELAY)` 改：

```c
if (xQueueSend(DisplayOpaQueue, &opa, pdMS_TO_TICKS(100)) != pdTRUE) {
    g_disp_drop_cnt++;
    vPortFree(pars);            /* 各函数按自身所有权释放 */
    return false;               /* 原 void 函数返回值类型不变，内部失败静默 + 计数 */
}
```

- 新增 `volatile uint32_t g_disp_drop_cnt;`
- `DisplayFlushArea`/`DisplayReadArea` 的阻塞等待也加超时（200 ms）并计 `g_disp_wait_to_cnt`。

### M4 挂起 barrier + 闸门（消除 S3/S5）

`display_up.c` 新增：

```c
static volatile bool disp_suspended = false;
static volatile uint32_t disp_in_flight = 0;   /* 显示任务已取出、未完成 */
extern volatile uint32_t g_disp_wait_to_cnt;

bool DisplayBeginSuspend(uint32_t timeout_ms);  /* bool: 是否在超时内排空 */
void DisplayEndSuspend(void);
```

- `DisplayTask` 在 `xQueueReceive` 成功后 `disp_in_flight = 1;`，op 处理完 `disp_in_flight = 0;`
- `DisplayBeginSuspend()`：
  1. `disp_suspended = true;`（新请求在 `DisplayFlushArea/DisplayReadArea/其它 op` 入口直接丢弃并计数）；
  2. 循环直到 `uxQueueMessagesWaiting(DisplayOpaQueue) == 0 && disp_in_flight == 0`，每轮 `vTaskDelay(2)`，超过 `timeout_ms`（建议 **500 ms**）则 `g_disp_wait_to_cnt++` 并返回 `false`（仍继续释放，但记录）；
- `DisplayEndSuspend()`：`disp_suspended = false;`
- 调用点（`System/graphics/SystemUI.c`，**GBK 文件**）：
  - `SystemUISuspend()`：`vTaskSuspend(pUITask);` → `DisplayBeginSuspend(500);` → `UI_Suspend();`
  - `SystemUIResume()`：`UI_Resume();` → `DisplayEndSuspend();` → `vTaskResume(pUITask);`
- 说明：`SystemUISuspend` 由 guest 任务调用，`DisplayBeginSuspend` 属于 OSLoader 侧导出函数；guest 通过新增 **慢速 SWI**（建议 `LL_SWI_DISP_BEGIN_SUSPEND`/`LL_SWI_DISP_END_SUSPEND`，或复用一个现有“系统服务”SWI 的子命令）调用，避免直接链接 OSLoader 符号。**决策点 D4**。若不想扩 SWI，可在 `ll_disp_set_indicator` 同族新增两条（编号从 `llapi_code.h` 尾部追加，需同步 guest 头）。

### M5 `DisplayPutStr` 修正（S7）

`display_up.c:114-119`：

```c
char *str = (char *)pvPortMalloc(strlen(s) + 1);
uint32_t *pars = (uint32_t *)pvPortMalloc(6 * sizeof(uint32_t));
if (!str || !pars) { vPortFree(str); vPortFree(pars); return false; }
strcpy(str, s);
```

### M6 `emergencyBuffer` 所有权标志（S9）

`UICore.h`：新增 `bool disp_emergency = false;`；`emergencyBuffer()` 置 `true`；`releaseBuffer()` 只在 `disp_emergency == false` 时 `vPortFree`，置位时仅 `disp_buf = NULL`；`restoreBuffer()` 复原时清 `disp_emergency`。

### M7 计数输出（S8 的一半）

- `display_up.c` 定义 `volatile uint32_t g_disp_drop_cnt/g_disp_wait_to_cnt/g_disp_max_pending;`（`g_disp_max_pending` 在 `DisplayTask` 每次 receive 后与 `uxQueueMessagesWaiting` 取 max）。
- `start.c:915-935`（`vBatteryMon` 的 `if (t % 3 == 0)` 块，OP-006b 已在此打印 `PF Stats`/`Queue Stats`）末尾追加：
  `printf("Disp Stats: Max:%lu Drops:%lu WaitTO:%lu\n", g_disp_max_pending, g_disp_drop_cnt, g_disp_wait_to_cnt);`
- `start.c:66-73` 的 extern 块追加三条。

---

## 5. 决策点（请批准/否决）

| ID | 问题 | 推荐 | 备选与影响 |
| :--- | :--- | :--- | :--- |
| **D1** | 同步化范围 | **A：guest flush 全同步（`block=true`）** | B：保留 async + 驱动侧拷贝（+≤33 KB 缓冲或分块，RAM 不够）；C：双缓冲引用计数（改动面最大，留给 009b） |
| **D2** | 挂起 barrier 超时 | **A：500 ms 超时 + 计数 + 继续释放** | B：无限等待（显示任务被挂起时永久挂死）；C：超时后 panic（对用户过重） |
| **D3** | 驱动侧拷贝 | **A：本次不做**（同步化已消除窗口） | B：做（RAM/吞吐代价高，与 OP-032 冲突） |
| **D4** | guest 如何调用 barrier | **A：新增两条慢速 SWI（`DISP_BEGIN_SUSPEND`/`DISP_END_SUSPEND`）** | B：guest 直接 extern OSLoader 符号（破坏地址空间隔离，不可取）；C：不新增 SWI，用“挂起时显示任务自动检测”（无法知道 guest 何时释放缓冲，放弃） |
| **D5** | `DisplayReadArea` 是否同批 | **A：同批**（同一指针机制，改动小） | B：推迟（维护菜单路径保留悬垂写） |
| **D6** | `DisplayPutStr`/`emergencyBuffer` 是否同批 | **A：同批**（各 3–5 行，零风险） | B：拆到后续 UI 批次 |

---

## 6. 预期收益（估算）

| 指标 | 现状 | 改后 |
| :--- | :--- | :--- |
| 栈悬垂写 | 每次 `block=false` flush 一次（所有 guest 绘制都走这条） | **0**（通知机制无指针入队） |
| suspend UAF 窗口 | 队列 ≤4 + 在飞 1，无阻止 | **0**（barrier + 闸门 + 同步化） |
| 跨 SWI 撕裂 | 存在（guest 可在读前重绘） | **0**（SWI 返回即读完） |
| 队列满永久阻塞 | 可达（显示任务被挂起时） | 最坏 100 ms 后丢弃并计数 |
| 堆越界写 | `DisplayPutStr` 每次 1 B | 0 |
| 可观测性 | 无 | `Disp Stats: Max/Drops/WaitTO` 每 3 s 采样 |
| RAM | — | 约 **+16 B**（计数/标志） |
| ROM | — | 约 **+600~900 B**（估算，待 clean build 实测） |

---

## 7. 风险与副作用

1. **吞吐**：guest flush 同步化后，LLAPI 任务在单次 flush 期间不处理其它 SWI（估算 <10 ms/次，全屏刷新 33 KiB）；重绘密集时 UI 帧率可能略降（需 EMU 计时对照，登记 V3）。
2. **挂起延迟**：`SystemUISuspend` 最多增加 500 ms（正常应 <数十 ms）；超时路径需保证仍能恢复（barrier 失败只计数，不 panic）。
3. **SWI 契约新增**：新增 2 条慢速 SWI 需要在 `llapi_code.h`、`sys_llapi.c`/`sys_llapi.h` 同步编号；若上游后续合并冲突，需按编号尾部追加（D4 决策点）。
4. **GBK 文件**：`SystemUI.c` 为 GBK 编码，只能做字节级 ASCII 替换（同 OP-008 的 `UICore.cpp` 约束）。
5. **显示任务被挂起场景**：`PING`（`start.c:421-426`）挂起 `pDispTask` 时，barrier 会超时并计数；恢复后队列中的 op 仍会被处理（指针在同步化后不再悬垂）。
6. **不改**：`portDispFlushAreaBuf` 的 LCDIF 实现、`emergencyBuffer` 的固定地址策略、队列深度 4（同步化后深度足够）。

---

## 8. A/B 验证方法（阶段 4 门禁）

| ID | 项 | 方法 | 通过标准 |
| :--- | :--- | :--- | :--- |
| C1 | 编译门禁 | 删 `build/` 后 clean build | 0 error / ≤9 warning（=基线） |
| C2 | 全链路冒烟 | EMU-02 `-Tag op009-final`（120 s） | Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1；panic·timeout·psense=0；串口出现 `Disp Stats: Max:… Drops:0 WaitTO:0` |
| C3 | 视觉回归 | EMU-03 稳定态 golden（`desktop2`，200/230/260 s，crop `22,190,553,425`，**键盘**） | 三轮全部 `match`（≤0.5%）；F2 格式化 → 桌面 → F5 文件管理器路径正常 |
| C4 | 挂起/恢复 | EMU-03 键盘序列进入会调用 `SystemUISuspend` 的应用（KhiCAS：桌面 `APP` 菜单/`F1`，键序阶段 4 定）再退出 | 前后帧与 golden match；`Disp Stats` 的 `WaitTO=0`；无 panic |
| C5 | TEMP 注入 A（S1 机制） | 临时把 `pars[5]` 写回 `&fin` 并 `block=false`，把栈哨兵化（在 `fin` 后填 `0x5A5A5A5A`） | 复现 `*fin` 写入已返回栈帧（哨兵被改）→ 恢复后 `TEMP=0` 且签名恢复 |
| C6 | TEMP 注入 B（S3/S5 机制） | 临时跳过 `DisplayBeginSuspend`（或把 barrier 超时设 0）并让 guest 反复重绘后 suspend | 复现 UAF/绘制异常（`disp_buf` 填 `0x5A` 哨兵后被读/改写）→ 恢复后 PASS |
| C7 | 静态检查 | `grep -n "&fin"`（应仅注释）、所有 `pvPortMalloc` 后紧跟判空、`git ls-files --eol` | 无栈地址入队；10+2 文件 `i/lf w/crlf`；`SystemUI.c` 仍为 GBK（`git diff` 无整文件行级差异） |

> EMU-03 的鼠标点击在本 build 不生效（`audit/06-emu03-graphics-keys.md` §4.3），所有交互步骤走键盘。

## 9. 待验证清单

- **V1**：真机挂起/恢复（`System/disable/` 的 wavPlayer、jpgViewer、mjpegPlayer、bin_loader 等当前未编入，但 `System/gb/main.c:130`、`System/core/main.c:121`、`emu48_porting.c:548`、`khicas_stub.cpp:371` 已编入）——压测 50 次进出。
- **V2**：同步 flush 对 UI 帧率/按键响应的影响（EMU 计时 + 真机手感），若明显劣化再评估方案 b。
- **V3**：`DisplayBeginSuspend` 超时阈值 500 ms 是否合适（真机最坏 flush 时间）。
- **V4**：`PING` 挂起显示任务期间的 barrier 行为（超时计数是否非 0）。
- **V5**：`emergencyBuffer` + OOM 路径（构造 ZRAM OOM，观察是否仍会 `vPortFree` 静态地址；与 OP-010 相关）。
- **V6**：`DisplayReadArea` 维护菜单路径（`start.c:787`）在改为阻塞后的行为。
- **V7**：新增 SWI 编号与 guest 头文件一致性（`llapi_code.h`/`sys_llapi.h`/`sys_llapi.c`）。

## 10. 回滚

- `git revert <009b>`（guest 侧 `SystemUI.c`/`UICore.h` + SWI 声明，GBK 文件）→ `git revert <009a>`（`display_up.c`/`llapi.c`/`start.c`/`display_up.h`）；
- 或按 M 粒度：M1（通知机制）可单独回滚为旧 `fin`；M2 改回 `false` 即恢复异步；M4 的 barrier 独立于 M1/M2。
- 回滚后重跑 C1/C2/C3（golden 应仍 match）。

## 11. 提交边界（阶段 4）

| commit | 文件 | 内容 |
| :--- | :--- | :--- |
| **009a**（OSLoader，UTF-8） | `OSLoader/drivers/display/display_up.c`、`OSLoader/HAL/display_up.h`、`OSLoader/LowLevelAPI/llapi.c`、`OSLoader/start.c` | M1 通知化、M2 同步、M3 超时+计数、M5 `DisplayPutStr`、M7 计数输出 |
| **009b**（System，`SystemUI.c` GBK 字节级 + `UICore.h` UTF-8） | `System/graphics/SystemUI.c`、`System/graphics/UICore.h`、`System/utils/sys_llapi.c`/`.h`、`OSLoader/LowLevelAPI/llapi_code.h` | M4 barrier 调用与两条新 SWI、M6 `emergencyBuffer` 所有权 |

> 若上游不愿扩 SWI（D4 选 B/C），009b 可退化为“仅 `UICore.h` 所有权 + 不排空”，但 S3/S5 无法闭环——故 D4 建议 A。

## 12. 与相邻 OP 的关系

- **OP-032（脏矩形/性能）**：本方案选 (a) 同步化，不做驱动侧拷贝；OP-032 若引入脏矩形/批量 flush，应复用 M1 的通知机制与 M3 的计数。
- **OP-005a（SWI 队列可见化）**：M3 的 `Drop`/`WaitTO` 计数与其“失败写 `-1`”契约互补；本方案不扩展 `LLAPI_CallInfo_t`。
- **OP-010（ZRAM OOM）**：S9 的 `emergencyBuffer` 释放问题与 OOM 路径同源；若 OP-010 先做，需先修 M6 才能安全走 OOM 屏。
- **OP-006b（计数采样通道）**：M7 复用 `vBatteryMon` 的 3 s 周期块，输出格式与 `PF Stats`/`Queue Stats` 一致。

---

## 13. 一句话结论

**OP-009 的根因不是“缺少双缓冲”，而是“指针生命周期与队列生命周期不一致”**：把队列项从“持有裸指针 + 栈上完成标志”改为“任务通知 + 同步/超时”，再在挂起点加一道 drain barrier，就能以 **~+16 B RAM、10 余处小改**消除 4 类 UAF/UB，且不需要驱动侧拷贝或双缓冲。

---

## 14. 实施记录（阶段 4，2026-11-29）

### 14.1 提交与编码

- 分支：`opt/op-009-display-lifecycle`（父 `2de6c4f`）。
- `86da719` `disp: remove dangling stack waiter and bound display waits (OP-009a)`：5 files **+189/−58** —— `OSLoader/drivers/display/display_up.c`(162/50)、`OSLoader/HAL/display_up.h`(7/2)、`OSLoader/LowLevelAPI/llapi.c`(12/1)、`OSLoader/start.c`(5/5)、`llapi_code.h`(3/0)。
- `c0bb0bd` `ui: gate display buffer release behind a suspend barrier (OP-009b)`：4 files **+15/−1** —— `System/graphics/SystemUI.c`(4/0，**GBK 字节级替换**)、`System/graphics/UICore.h`(7/1)、`System/utils/sys_llapi.c`(2/0)、`System/utils/sys_llapi.h`(2/0)。
- 全部改动文件 `git ls-files --eol` = `i/lf w/crlf`；`git add` 后 `--cached --numstat` 与工作区一致，无整文件行级 diff。

### 14.2 实施细节（M1–M7 → 代码）

| 方案 | 落地 |
| :--- | :--- |
| M1 通知化（S1/S6） | `display_up.c` 新增 `disp_notify/disp_prepare_wait/disp_wait_done/disp_send` 四个 helper；`DisplayFlushArea`/`DisplayReadArea`/`DisplayBoxBlock`/`DisplayFillBoxBlock` 全部返回 `bool`，用 `ulTaskNotifyTake` 等待；队列项 `pars[5]` 存等待者句柄（不再有栈上 `bool fin`）；`DisplayTask` 处理完 op 后 `disp_notify(pars[5])`（FLUSH/BOX/FILL/READ_VRAM 四类） |
| M2 同步 flush（S4） | `llapi.c` 的 `LL_SWI_DISPLAY_FLUSH` 改为 `DisplayFlushArea(..., true)`，SWI 返回前帧缓冲已完成读取 |
| M3 超时 + 丢弃计数（S2/S8） | `DISP_SEND_TIMEOUT_MS 100` 取代 `portMAX_DELAY`；11 处 `xQueueSend` 统一走 `disp_send`，失败 `vPortFree(pars)` + `g_disp_drop_cnt++`；`ulTaskNotifyTake` 超时 `g_disp_wait_to_cnt++`；`disp_in_flight` 与 `g_disp_max_pending` 在 `DisplayTask` 内采样 |
| M4 挂起 barrier（S3/S5） | `DisplayBeginSuspend(timeout_ms)`：置 `disp_suspended` 闸门 → 等队列空且 `disp_in_flight==0` → 超时计数并返回 `false`；`DisplayEndSuspend()` 清闸门。guest 侧 `SystemUI.c`：`vTaskSuspend(pUITask)` 之后 `ll_disp_begin_suspend()`，`UI_Resume()` 之后 `ll_disp_end_suspend()`（barrier 500 ms） |
| M5 `DisplayPutStr`（S7） | `pvPortMalloc(strlen(s)+1)`、`!pars || !s` 判空 |
| M6 `emergencyBuffer` 所有权（S9） | `UICore.h` 新增成员 `bool disp_emergency`（ctor 置 `false`）；`emergencyBuffer()` 置 `true`；`releaseBuffer()` 仅非 emergency 才 `vPortFree`；`restoreBuffer()` 清 `false` |
| M7 计数输出（S8） | `start.c` 的 `vBatteryMon` 3 s 周期块（`PF Stats`/`Queue Stats` 之后）新增 `printf("Disp Stats: Max:%lu Drops:%lu WaitTO:%lu\n", ...)` |

协议扩展：`llapi_code.h`（**仓库根**）新增 `LL_SWI_DISPLAY_BEGIN_SUSPEND (LL_SWI_BASE + 104)`、`LL_SWI_DISPLAY_END_SUSPEND (LL_SWI_BASE + 105)`；guest 包装 `ll_disp_begin_suspend/ll_disp_end_suspend`（NAKED + `swi`）。

### 14.3 SWI 路由静态验证

`OSLoader/vectors.c:85-215` 的 `arm_do_swi()` 先按 `switch (SWINum >> 8)` 分流：`0xEF` 走内联快路径（`:91-195`），`0xAC`/`0`/`0xEE` 走慢路径入 `LLAPI_Queue`（`:197-213`）。两条新 SWI 为 `0xEE00+104/105 = 0xEE68/0xEE69` ⇒ 高位 `0xEE`，正确进入 `llapi.c` 的 slow-SWI switch，由新增 `case LL_SWI_DISPLAY_BEGIN_SUSPEND/END_SUSPEND` 处理。

### 14.4 门禁结果

**C1 构建**（删 `build/` 后 clean build）：**0 error / 9 warning（=基线）**，21 s；`rom.bin` **94,372 B**（OP-008 后 93,760，**+612 B**）、`OSLoader.sb` **94,608 B**（+624 B）、`System/ExistOS.sys` **5,275,852 B**（OP-008 后 5,275,772，**+80 B**）；`sys.elf` text 5,266,400 / data 4,948 / bss 28,960 / dec 5,300,308；`rom.elf` text 92,233 / data 2,104 / bss 389,852 / dec 484,189（相对 OP-008 的 91,622/2,104/390,464/484,190：text +611、bss −612，属链接布局位移）。sys SHA 随 build stamp 变化（`6D024FE4…`）。

**C2 EMU-02**（fixture 注入 + 本次 loader/sys，全链路）：

| tag | 结果 | 串口行 | 标记 | 错误 |
| :--- | :--- | ---: | :--- | :--- |
| `op009-verify` | PASS | 398 | Booting 2 / SysBooting 1 / STATUS 6 / VMEnable 1 | panic·timeout·psense 全 0 |
| `op009-wait1s` | PASS | 222 | Booting 2 / SysBooting 1 / STATUS 2 / VMEnable 1 | 全 0 |
| `op009-final`（clean 产物） | PASS | 178 | Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1 | 全 0 |

**等待超时标定**：`DISP_WAIT_TIMEOUT_MS=200` 时 `Disp Stats WaitTO` 在 120 s 内累积到 **7**（EMU 下个别 flush 完成时间 >200 ms）；改为 **1000 ms** 后 75 s 运行 `WaitTO=0`，故最终取 **1000 ms**（仅等待通知，不改变队列发送 100 ms 超时）。`Drops` 在正常路径恒为 0。

**C3 EMU-03 视觉门禁**（稳定态 golden `desktop2`，crop `22,190,553,425`，阈值 0.005）：

| run | 结果 | 说明 |
| :--- | :--- | :--- |
| `op009-c3`（280 s，`200,230,260,f2@85`） | **PASS** | 200/225/260 全部 `ratio=0.0000`（changed 4/124785）；串口 953 行、STATUS 15、panic 0 |
| `op009-c3-final`（235 s，`200,225,f2@85`） | **PASS** | t=200 `match ratio=0.0000`（changed 4/124785）；t=225 `missing`（无 golden，跳过）；串口 686 行、STATUS 11、panic 0 |

**C3 过程事故（已修，记为 V3b 强化）**：golden 集 `desktop2` 曾被 `emu03.py` 的“缺失 golden 自动落盘”机制污染——后续普通比对运行把提示屏/过渡帧写成了 `shot-225/245/250/280.png`，导致一次 `mismatch ratio=0.2138` 假失败。修复两处：① `compare_golden()` 改为**仅在 `--update-golden` 时落盘**，无 golden 时记 `missing` 且不影响 verdict；② 清理 `desktop2`，仅保留经 `--update-golden` 在稳定态显式采集的 `200/230/260` 三帧。规则：golden 集只能由稳定态显式采集，不得由普通比对隐式生成。

### 14.5 未执行项（登记 V 项）

- **C4-a（KhiCAS 进入/挂起）已补测并通过**（2026-11-29，`op009c-c4a-05`：`Drops` 全程 0、KhiCAS 画面出现、屏障/panic 0）；原因是 C4 首次执行时发现 **OP-009b 闸门过宽→KhiCAS 全屏 flush 被丢弃**的真实回归（`Drops` 0→33,401），已用 **OP-009c** `8a181fe` 收窄为“只拦异步 op”修复。详见 `audit/03-design-OP-009-C4C6.md` §13。
- **C4-b**（完整退出/恢复 N 循环）、**C5**（异步回退 + 缓冲中毒注入）、**C6**（跳过 barrier 注入）仍未执行：V1 已部分解除（EMU-03 需 `--key-hold-ms 600` 才能稳定注入 ENTER/SHIFT/ON；KhiCAS 退出键序为 `SHIFT+ON` 触发保护提示后连按 `HOME`，单次 ENTER 仍偶发丢失），风险目前由 M1/M4 代码审查 + C4-a 覆盖。
- **计数器运行证据**：`Disp Stats` 已取得（Max/Drops/WaitTO 均可读）；C4-a 中 `Drops`=0、`WaitTO` 仅 format 阶段 1 次；barrier 超时与异步注入验证随 C5/C6 补。

### 14.6 回滚

- 未合并时：`git checkout build-125-opt`（丢弃 `opt/op-009-display-lifecycle`）。
- 已合并时：`git revert c0bb0bd && git revert 86da719`（先回滚 guest 侧依赖，再回滚驱动/协议），随后重跑 clean build + EMU-02 + EMU-03 三条门禁。
