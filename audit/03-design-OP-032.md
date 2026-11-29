# OP-032 阶段 3 设计：显示性能（脏矩形 + 批量窗口 + 状态栏整行 + 初始化忙等）

- 日期：2026-11-29
- 阶段：阶段 3（单点方案设计，**不改源码**；只读 + 只写本文件）
- 基线：仓库 `ExistOS-For-HP39GII`，分支 `build-125-opt`，HEAD **`f722f61`**（工作区干净；OP-001..OP-009 已合并）
- 来源：`audit/02-summary.md:152-156`（§3.3 OP-032 行）、`audit/02-summary.md:45-50`（§2-② 显示链路）
- 状态：**设计完成，待阶段门批准 M1–M6 / D1–D10**
- 编码约束：`System/graphics/UICore.cpp`、`System/graphics/SystemUI.c`、`UI_Chinese.h` 为 **GBK+CRLF**，只读分析；本文所有引用以 ASCII 行为准，中文注释乱码不作为结论依据。`UICore.h` 实测 **0 个非 ASCII 字节**（纯 ASCII/CRLF），可按 ASCII 编辑。
- 行号口径：**全部行号已在当前源码重新核对，标注“已核对 HEAD f722f61”**；与 `02-summary.md` 的 2026-11-27 基线行号漂移见 §2.3。

---

## 0. 结论摘要

当前显示链路是**“逐图元整宽 flush”**：`UI_Display` 的每个绘图原语（点/线/位图/ASCII 字符/GBK 字符）都直接调用一次 `drawf`，且 `drawf` 矩形恒为 **x=0..255 全宽**、`buf` 恒指向 `&disp_buf[y0*disp_w]`（`UICore.h:67,99,123,176,223`）。于是：

- 一个 16 px 字符 = 1 次慢速 SWI + 4,096 B（16 行 × 256 B，= 12.6% 帧）；
- 控制台“整屏重绘”一次 = 504 字符 + 156 个 box/线 flush ≈ **660 次 SWI / ≈1.06 MB**；而 `puts()` 每写一行就触发一次整屏重绘（`UICore.h:982-992` 的 `refresh(x0,y0,x1,y1)` 形参未参与循环 ⇒ 实际全量重绘）；
- 桌面空闲态每 **900 ms** 无条件重绘时钟区（`UICore.cpp:221-235` + `:1320-1333`）≈ **12 次 SWI / 39,424 B**，即 ≈43.8 KB/s 的“空闲显示流量”；
- KhiCAS 1bpp 路径每帧 **127 次 SWI**（每行 1 次），且 `vGL_flushTask` 每 300 ms 无条件全刷（`kcasporing_gl.c:57-78,341-364`）；
- 初始化路径有 **820 ms 无条件忙等**（`stmp_lcdif.c:558,568,572,578`）+ 语义反转的自旋等待器（`board_up.c:17-53`）；
- 状态指示器一次更新要 **2,067 次 1 B PIO 写**（`stmp_lcdif.c:367-443`）。

**推荐方案**：在 guest 侧 `UI_Display` 内加一个**脏行位图（16 B）+ 连续段合并**的聚合器，把“每图元一次 SWI”改为“每次 UI 循环一次 SWI”；显示层只做“每行省一条 0x2B 窗口命令”的微批量与指示器行批量化；KhiCAS 按脏行提交并复用已分配的 32,512 B 虚拟屏做整帧打包；初始化忙等改为**有界 + 可观测**（不擅自砍硬件最小延时）。

预期（**估算**，需阶段 4 实测）：控制台整屏 SWI **660→1~3**、字节 **1.06 MB→24.8 KB（↓42×）**；桌面空闲流量 **↓≈90%**；KhiCAS 每帧 SWI **127→1~3**、300 ms 全刷→仅脏行；RAM 增量 **≈+56 B**（无 32 KB 级新缓冲），ROM 增量 ≈+1.1 KB [估]。

---

## 1. 问题定义（三条绘制链路）

### 1.1 UI 主链路（桌面/控制台/文件管理器/设置页）

```
UI_Task (System/graphics/SystemUI.c:301)
  └─ UI_keyScanner 20 ms 轮询 (UICore.cpp:1278-1333)
       └─ keyMsg / pageUpdate / drawPage
            └─ UI_Display::draw_*  (UICore.h:65-264)
                 └─ this->drawf(&disp_buf[y0*disp_w], 0, y0, disp_w-1, y1)   ← 每个原语 1 次
                      └─ ll_disp_put_area → SWI LL_SWI_DISPLAY_FLUSH      (sys_llapi.c:42-44)
                           └─ llapi.c:456-491（OP-009 后 block=true 同步）
                                └─ DisplayFlushArea(...)  (display_up.c:121-152)
                                     └─ Display 任务 (display_up.c:412-643)
                                          └─ portDispFlushAreaBuf (stmp_lcdif.c:469-515)
                                               └─ 逐行 0x2B/0x2C + PIO 写 + 4×自旋等待
```

关键事实（已核对 HEAD f722f61）：

- `drawf` 的矩形参数**恒为全宽**：`UICore.h:67`（点=1 行）、`:99`（线=y0..y1）、`:123`（位图=y0..y0+h）、`:176`（ASCII=y0..y0+font_h-1）、`:223`（GBK=y0..y0+16）。缓冲指针恒为行首 `&disp_buf[y0*disp_w]`，因此**行带（全宽）就是该 API 天然的批量单位**，无需打包、无需改协议。
- `draw_box` 的填充/边框都退化为逐行 `draw_line`（`UICore.h:101-114`），即**每行 1 次 flush**：全屏填充 = 127 次 SWI。
- 控制台 `refresh()`（`UICore.h:961-972`）：12 行 × 42 列 = **504 次** `draw_char_ascii`（每次 8 行 × 256 B = 2,048 B），外加 12 个 box 的 13 次/行 flush（`UICore.h:964`）⇒ ≈660 次、≈1.06 MB。
- 控制台 `refresh(x0,y0,x1,y1)`（`UICore.h:982-992`）**形参只用于画一个背景 box，随后仍循环全部 CONSH/CONSW** ⇒ `puts()`（`:1063-1087`）每写一行都整屏重绘。这是“打字即视频卡顿”的直接根因。
- `drawPage(curPage)`（`UICore.cpp:302-349`）：先填充整块内容区（95 行 → 95 次 flush），再逐个字符/位图；桌面按 F1/F2 切页一次约 **200–300 次 SWI / ≈0.2–0.3 MB** [估]（见 §3）。
- 空闲：`UI_keyScanner` 的 `cnt % 45`（45×20 ms = **900 ms**）调用 `pageUpdate()`（`UICore.cpp:1320-1333`）；`pageUpdate` 在 `curPage<=2` 时**无条件**重绘时钟区（`UICore.cpp:232-235`）。

### 1.2 状态栏/指示器链路（旁路帧缓冲）

- 帧缓冲坐标系：FB 行 0 对应 LCD 行 8（`stmp_lcdif.c:18,473`，`SCREEN_START_Y=8`）。
- 字母/电池/收发指示器**不经过帧缓冲**：`refreshIndicator()` → `ll_disp_set_indicator`（`UICore.cpp:364-391`）→ `DisplaySetIndicate` 仅置位（`display_up.c:351-365`）→ `DisplayTask` 每 50 ms 轮询比较（`display_up.c:418-422`）→ `portDispSetIndicate`（`stmp_lcdif.c:367-443`）。
- `portDispSetIndicate` 对 **86×24 字节**逐字节 `LCDIF_DAT8`（`:397-442`）= **2,067 次 PIO 传输**（每次 `LCDIF_WriteDAT` 内含 4 次自旋等待，`stmp_lcdif.c:227-259`）；只在指示位变化时触发（SHIFT/ALPHA/电池），**不构成空闲流量**，但每次按键切换 SHIFT/ALPHA 都要付 ≈2,067 次传输。
- 真正每 900 ms 全宽重绘的“状态栏”是**帧缓冲顶部的标题+时钟带**（行 0..15）：`refreshTitle()`（`UICore.h:468-475`）+ `pageUpdate()` 时钟（`UICore.cpp:232-235`），位图日期行在 `y=0..11`、16 px 字符高 16。

### 1.3 KhiCAS 1bpp 链路

- `khicas_1bpp=1`（`kcasporing_gl.c:51`）时，每帧由 `vGL_FlushVScreen`（`:53-103`）逐行把 1bpp 位图展开到 **栈上 `char tab[256]`**，然后 `ll_disp_put_area(tab,0,r,255,r)`（`:77`）⇒ **127 次 SWI / 32,512 B**。
- `vGL_flushTask`（`:341-364`）：50 ms 节拍；`ImmediateRefrush` 为真立即刷；否则 `_delay>5`（**300 ms**）**无条件**整帧刷（`:351-356`），即使画面无变化。
- 写路径收敛良好：文本/点/填充最终都走 `vGL_set_pixel`（`:105-119`），例外是 `vGL_flipArea` 直接改 `screen_1bpp`（`:321-336`）与初始化 `memset`（`:417`）⇒ 脏行标记只需挂 3 处。
- **空闲内存事实**：`virtual_screen = pvPortMalloc(32,512)` 在 1bpp 模式下**仍被无条件分配**（`:419-420`），而 1bpp 路径只用 `screen_1bpp`（`:413-417`）⇒ 32,512 B 闲置。这与 OP-036 的结论一致，是本设计 M6 的**零新增 RAM 打包缓冲**来源（见 D10）。

### 1.4 初始化忙等

- `portDispDeviceInit()`（`stmp_lcdif.c:534-643`）：4 段无条件 `portDelayus` = **120 ms + 100 ms + 100 ms + 500 ms = 820 ms**（`:558,568,572,578`）；随后 `portDispClean()`（`:642`）以 32 B/次写 ≈1,104 次 PIO（`:342-363`）。
- `portDelayus` 是 **DIGCTL 微秒计数器自旋**（`OSLoader/drivers/stmp_board.c:51-58`），不可让出 CPU。
- `driverWaitTrueF/driverWaitFalseF`（`board_up.c:17-53`）：`timeout` 被当作“1 µs 迭代次数”递减，**超时返回 true**（语义反转），所有 `stmp_lcdif.c:198-199,216-217,235-236,251-252` 调用点均**忽略返回值** ⇒ 等待失败静默。
- 注：`00-baseline`/`02-summary` 指认的 `display_up.c:165-183,202-220` **不成立**（当前为 `DisplayPutChar`/`DisplayPutStr` 的实现主体），见 §2.3 漂移表。

---

## 2. 源码证据（已核对 HEAD f722f61）

### 2.1 `System/graphics/UICore.h`（纯 ASCII，逐行核对）

| 行 | 事实 |
| :--- | :--- |
| `:21-30` | `disp_buf` / `disp_emergency` / `disp_w,disp_h` / `drawf` / `buf_set` |
| `:33-42` | 构造函数 `pvPortMalloc(w*h)` + `memset(0xff)` + **整帧 flush**（`drawf(buf,0,0,255,126)`） |
| `:44-63` | `emergencyBuffer/releaseBuffer/restoreBuffer`（OP-009 M6 已加 `disp_emergency` 所有权） |
| `:65-68` | `draw_point`：`buf_set` 后 **1 行** flush |
| `:69-100` | `draw_line`：水平/垂直/斜线均填 `buf_set`，末尾 **1 次** flush（y0..y1 全宽） |
| `:101-114` | `draw_box`：填充 ⇒ 逐行 `draw_line`（**每行 1 次 SWI**）；边框 4 条 `draw_line` |
| `:116-124` | `draw_bmp`：1 次 flush，范围 y0..y0+h（**多刷 1 行**，全宽） |
| `:126-177` | `draw_char_ascii`：1 次 flush，y0..y0+font_h-1 全宽 |
| `:178-224` | `draw_char_GBK16`：1 次 flush，y0..y0+16 全宽 |
| `:225-265` | `draw_printf`：循环调 `draw_char_ascii` ⇒ N 字符 = N 次 SWI |
| `:409-559` | `UI_Window`：`refreshTitle`(`:468-475`)、`refreshFuncKeyBar`(`:477-495`)、`refreshWindow`(`:497-501` 全屏 `draw_box`=127 次 SWI) |
| `:940-1116` | `SimpShell`：`refresh`(`:961-972`, 504 字符)、`refresh(x0..y1)`(`:982-992`，**bounds 未生效**)、`puts`(`:1063-1087`)、`scroll`(`:1019-1041` 全量 refresh)、`blink`(`:1105-1115`) |

### 2.2 显示层（OP-009 后现状）

`OSLoader/drivers/display/display_up.c`（已核对）：

- `:41-47` 观测与门限：`g_disp_drop_cnt/g_disp_wait_to_cnt/g_disp_max_pending`；`disp_suspended`、`disp_in_flight`；`DISP_SEND_TIMEOUT_MS 100`、`DISP_WAIT_TIMEOUT_MS 1000`。
- `:49-73` `disp_notify/disp_prepare_wait/disp_wait_done/disp_send`（任务通知 + 100 ms 发送超时）。
- `:121-152` **`DisplayFlushArea(...)` 返回 `bool`，`pars[5]` 存等待者句柄；`block=true` 时 `disp_wait_done()` 同步等待**。
- `:412-643` `DisplayTask`：`:424` 50 ms 接收；`:440-454` `DISPOPA_FLUSH_AREA` → `portDispFlushAreaBuf` → `disp_notify`；`:455-569` 其余 op 仍是“队列内逐行”实现。
- `:646` `DisplayOpaQueue = xQueueCreate(4, …)`（显示队列深 4）。
- `:652-672` `DisplayBeginSuspend/DisplayEndSuspend`（barrier）。

`OSLoader/LowLevelAPI/llapi.c`（已核对）：

- `:279` `LLAPI_Queue = xQueueCreate(8, …)`（**慢速 SWI 队列深 8**）。
- `:296-303` 取出后 `vTaskSuspend(currentCall.task)` 再执行 case。
- `:456-491` `LL_SWI_DISPLAY_FLUSH`：校验 guest 指针/SP；`y1` 取自 **`((uint32_t*)currentCall.sp)[0]`**（第 5 参走栈）；`bufSize=(y1-y0+1)*(x1-x0+1)`，`≤0 || >33*1024` 丢弃；`:489` **`DisplayFlushArea(..., true)` 同步**。
- **协议事实：`LL_SWI_DISPLAY_FLUSH` 只接受“单矩形 + 单连续缓冲指针”**（无多区域、无 stride）⇒ 批量只能靠 guest 侧把矩形合并成贯通行带，或新增 SWI（不推荐，见 D5）。

`OSLoader/drivers/display/stmp_lcdif.c`（已核对）：

- `:81` `static uint8_t lineBuffer[SCREEN_WIDTH+4] __aligned(4)`（260 B，位于 OSLoader 段，**非 cache**：`mmu.c:486` 把 `0x0..` 段设为 cache=false/buffer=false）。
- `:117-129` 三个就绪判据 `checkSendFinish/checkReceiveFinish/checkDMAFin`。
- `:187-259` `LCDIF_WriteCMD`/`WriteDAT`：**每次传输前 2 次 + 后 2 次 `driverWaitTrueF(...,1000)`**；`chains_wr` 为静态单描述符（`:76,152-185`）。
- `:469-515` `portDispFlushAreaBuf`：`0x2A` 设一次 X 窗口；**每行** `0x2B`（Y 窗口）+ 可选 `0x2E` 回读（`xstart%3`）+ `memcpy` 到 `lineBuffer` + `0x2C` + `WriteDAT(width)`；末尾 `lineBuffer[259]` 哨兵自检。
- `:517-527` **`DisplayPrepareBatchIn`/`DisplayBatchIn` 已存在但全仓无调用者**（死 API）——可作为驱动侧微批量的现成入口。
- `:342-363` `portDispClean`：`86×137×3 = 35,346 B` 以 32 B/次写（≈1,104 次 PIO）。
- `:367-443` `portDispSetIndicate`：86×24 = **2,067 次 1 B PIO**。
- `:534-643` 设备初始化：`:558,568,572,578` 四段忙等；`:642` `portDispClean()`。

`OSLoader/start.c`（已核对）：`:934` 现有 `Disp Stats: Max:%lu Drops:%lu WaitTO:%lu`（3 s 周期，`vBatteryMon` 内）——**M5 计数器复用此行**；`:1039` Display 任务优先级 `MAX-1`；`:1048` LLAPI 任务 `MAX-5`；`:421-426` `PING` 可 `vTaskSuspend(pDispTask)`。

### 2.3 与 `02-summary.md` 的行号漂移（已核对 HEAD f722f61）

| summary 引用 | 当前实际 | 结论 |
| :--- | :--- | :--- |
| `UICore.h:61` | `:67` `draw_point` 的 drawf | 漂移 **+6** |
| `UICore.h:93` | `:99` `draw_line` 的 drawf | 漂移 **+6** |
| `UICore.h:117` | `:123` `draw_bmp` 的 drawf | 漂移 **+6** |
| `UICore.h:170` | `:176` `draw_char_ascii` 的 drawf | 漂移 **+6** |
| `UICore.h:213` | `:223` `draw_char_GBK16` 的 drawf | 漂移 **+10** |
| `display_up.c:325-359,432-482` | `:440-454`（FLUSH_AREA）、`:557-569`（FILL_BOX） | **OP-009 重写后整体失效** |
| `stmp_lcdif.c:490-527` | `:490-515`（flush body）+`:517-527`（batch 死 API） | 基本成立 |
| `stmp_lcdif.c:558-578` | `:558,568,572,578` | **成立** |
| `kcasporing_gl.c:57-78` | `:57-78` | **成立** |
| （summary/00-baseline 称）`display_up.c:165-183,202-220` 为初始化忙等 | 当前为 `DisplayPutChar`/`DisplayPutStr` 主体 | **不成立**；真正忙等见 §1.4 |
| `board_up.c:17-34` | `:17-34` | **成立** |

**核对统计：18 处行号/引用，漂移 9 处（其中 2 处为“初始化忙等”误指），精确成立 9 处。**

---

## 3. 量化现状（全部标 [实] 者为源码/常量可推导，[估] 为折算）

| 场景 | SWI 次数 | 提交字节 | 推导 |
| :--- | ---: | ---: | :--- |
| 整帧 | 1 | 32,512 | 256×127 [实] |
| 16 px ASCII 字符 | 1 | 4,096 | 16 行×256 [实] |
| ASCII 字符串 N 字符 | N | N×4,096 | `UICore.h:225-265` |
| 全屏填充 `draw_box(-1,fill)` | 127 | 32,512 | 逐行 `draw_line` [实] |
| `refreshWindow()` | ≈184 | ≈143 KB | 填充 128 + 标题 14 + 标题 8 字符 + 功能键 17 + 5 分隔线 + 标签 ≈12 字符 [估] |
| `drawPage(0)`（桌面） | ≈106 | ≈87 KB | 内容填充 95 + 位图 1 + 6 字符 + 选择框 4 [估] |
| 单次按键 → 桌面重绘 | ≈290 | ≈230 KB | 上述两项相加 [估] |
| 控制台整屏 `refresh()` | ≈660 | ≈1.06 MB | 504 字符×2,048 + 156 次 box/线 flush [实/估] |
| **控制台每 `puts()` 一行** | ≈660 | ≈1.06 MB | bounds 未生效 ⇒ 每次全量（`UICore.h:982-992`）[实] |
| **桌面空闲时钟（每 900 ms）** | **12** | **39,424** | box 4 次/6,656 B + 8 字符/32,768 B [实] |
| 控制台空闲 blink（每 900 ms） | 2 | 4,096 | `blink` 竖线 8 行 + 字符 8 行 [实] |
| KhiCAS 1bpp 每帧 | **127** | 32,512 | 每行 1 次 SWI [实] |
| KhiCAS 空闲（每 300 ms） | 127 | 32,512 | 无条件全刷 `:351-356` [实] |
| 指示器一次变化 | 1 个大 op | 2,067 次 PIO | `stmp_lcdif.c:397-442` [实] |
| 初始化忙等 | — | 820 ms | `:558+568+572+578` [实] |

**空闲显示流量来源已定位**：`pageUpdate()` 每 900 ms 的时钟重绘（`UICore.cpp:221-235` + `:1320-1333`），非电池/图标（指示器走旁路且仅在变化时写）。这就是“↓≈95%”的来源，但按行带聚合只能拿到 **↓≈89.6%**（39,424→4,096 B），见 §6 的口径修正。

---

## 4. 方案 M1–M6（最小化、可分别 revert）

> 通用约束：不改 `llapi_code.h` 的 SWI 编号/参数语义；不新增 32 KB 级缓冲；`UICore.cpp`/`SystemUI.c` 只做 **ASCII 字节级替换**（不新增中文注释，避免 GBK 乱码 diff）。

### M1 脏行聚合器（guest 侧 `UI_Display`）

- 改动：`System/graphics/UICore.h`
  - 新增私有成员：`uint32_t dirty_mask[4];`（127 行 ⇒ 16 B）、`bool batch_enabled;`（默认 true）。
  - 新增 `inline void mark_rows(uint32_t y0, uint32_t y1)`：`batch_enabled==false` 时退化为**原有立即 flush**（兜底）；否则置位 `dirty_mask`。
  - 新增 `void flush_dirty()`：扫描 `dirty_mask` 得到连续行段（相邻段间隔 ≤2 行则合并），**最多 4 段**；超限时退化为单段并集；每段调用一次 `drawf(&disp_buf[y0*disp_w], 0, y0, disp_w-1, y1)`；随后清零。
  - 把 `:67,99,123,176,223` 五处 `this->drawf(...)` 换成 `mark_rows(...)`；构造函数 `:41` 的整帧 flush **保持立即**（初始化时序需要）。
- 改动：`System/graphics/UICore.cpp`（GBK，ASCII 行）
  - `UI_keyScanner` 循环（`:1286-1333`）末尾加一次 `uidisp->flush_dirty();`（每次 20 ms 至多 1 次 flush）。
  - `UI_Suspend()`（`:356-358`）在 `releaseBuffer()` **之前**加 `uidisp->flush_dirty();`（否则挂起会丢弃未提交脏行）。
  - `UI_OOM()`（`:209-219`）末尾加一次 `flush_dirty()`（切换 emergency 缓冲前必须落地）。
  - `UI_Refrush()`（`:351-354`）末尾加 `flush_dirty()`。
- 预计：`UICore.h` **+30/−8**；`UICore.cpp` **+8/−2**。
- RAM：`UI_Display` 对象 +20 B（堆，非静态）；ROM：System +≈300 B [估]。
- 对 OP-009 同步语义：**改进**。原来“每图元一次同步 SWI（每次阻塞到 LCD 读完）”，改为“每 20 ms 一次同步 SWI”；单次阻塞时间由“≤4 KB”变为“≤32.5 KB”（估算 ≤1 ms 量级，待 V7 实测）。
- 不做：不改驱动、不改协议、不引双缓冲、不引入行缓冲。

### M2 批量提交（一次 SWI 覆盖最大行带）

- M1 的 `flush_dirty()` 即完成 M2 的 guest 侧语义；额外只做**两点收敛**：
  1. 段数上限 4（避免碎片化产生过多同步 SWI）；
  2. 宽度恒为全宽（`x0=0,x1=disp_w-1`），因此 **`bufSize = rows×256 ≤ 32,512 < 33,792`** 恒满足 `llapi.c:483` 上限，**无需改任何校验**。
- 驱动侧微批量（可选，独立可回滚）：`stmp_lcdif.c:495-510` 的逐行 `0x2B` 在“整段 y 连续”时可只设一次：
  ```c
  /* 在 :495 循环前 */ LCDIF_CMD8(0x2B); LCDIF_DAT32(BigEnd16(ystart)|(BigEnd16(yend)<<16));
  /* 删除循环内的 0x2B/0x2C 重复设置，保留 0x2C 每行 */
  ```
  实测可省 **每行 1 条命令（4 次自旋等待）**；全帧省 127 条。**风险**：面板是否支持“设置一次 Y 窗口后连续 0x2C 逐行递增”，需 V1 真机/EMU 验证；默认**关闭**（编译开关 `LCDIF_ROW_WINDOW_ONCE`）。
- 预计：`stmp_lcdif.c` **+10/−3**（可选）。
- RAM/ROM：0 / +≈120 B。
- 对 OP-009 影响：无（仍单次同步 flush）。
- 不做：不做“一次 DMA 写整条带”（原因见 §5 D9：guest 缓冲在 **cacheable** 的 VM 段、且 APBH 需**物理地址**，直接 DMA 不安全；`DisplayBatchIn` 死 API 仅可作 M3 的行批量化）。

### M3 状态栏/指示器整行化

- **M3a 时钟带**：`UICore.cpp:221-235`
  - 缓存上一次 `timeStr`（`static char lastTime[9]`），相同则**跳过时钟重绘**（900 ms 节拍下命中率 ≈10%，收益小但零风险）；
  - 时钟字符仍逐字符画，但由 M1 合并为 **1 次 SWI / 16 行 / 4,096 B**（原来 12 次 / 39,424 B）；
  - 时钟区静态边框 `draw_box(180,0,255,11,-1,0)`（`:233`）改为**仅切页时画一次**（新增 `static bool clockFrameDrawn`，在 `drawPage` 中复位）——避免每 900 ms 重画 6,656 B 边框。
- **M3b 指示器行批量化**：`stmp_lcdif.c:367-443`
  - 保留 `0x2A/0x2B` 一次性设置（`:389-393`），把内层 2,067 次 `LCDIF_DAT8` 改为**逐行 86 B 栈缓冲 + 1 次 `LCDIF_WriteDAT(rowbuf,86)`**：24 行 ×(0x2C+WriteDAT) = 48 次传输（**↓43×**）。
  - 栈用量 86 B（Display 任务栈 `configMINIMAL_STACK_SIZE`=400 words=1,600 B，安全）；**零新增静态 RAM**。
- 预计：`UICore.cpp` **+6/−2**；`stmp_lcdif.c` **+20/−6**；`display_up.h` 0。
- RAM/ROM：0 / +≈400 B。
- 对 OP-009：无。
- 不做：不把指示器改成帧缓冲绘制（会与 LCD 行 0..7 的段区语义混淆，见 V4）。

### M4 初始化忙等：有界 + 可观测（不擅自砍延时）

- `OSLoader/HAL/board_up.c:17-53`：修正 `driverWaitTrueF/FalseF` 语义
  - 超时 **返回 false**（当前返回 true，语义反转），调用点（`stmp_lcdif.c:198-199,216-217,235-236,251-252,270`）**逐个检查返回值并计数** `g_lcd_wait_to_cnt++`；
  - `timeout` 单位改为 **µs**（`portDelayus(1)` 迭代 ×1 µs 的隐含语义显式化），保持 1000 µs 默认值。
- `OSLoader/drivers/display/stmp_lcdif.c:558,568,572,578`：把四段裸 `portDelayus` 换成 `lcdif_delay_bounded(us, &g_lcd_phase_us[i])`：
  ```c
  static bool lcdif_delay_bounded(uint32_t us, uint32_t *measured);  /* 记录实测耗时 + 超时上限 */
  ```
  常量改为编译期可覆盖：`LCDIF_T_RESET_US/LCDIF_T_READ_US/LCDIF_T_SLEEPOUT_US`，**默认值保持现值**（无数据手册依据，禁止擅自缩短）。
- `OSLoader/start.c:934`：`Disp Stats` 行追加 `LCDWaitTO:%lu`。
- 预计：`board_up.c` **+18/−10**；`stmp_lcdif.c` **+22/−8**；`start.c` **+2/−2**。
- RAM/ROM：+16 B 计数 / +≈200 B。
- 对 OP-009：无。
- **不做**：不删除 820 ms（无数据手册，属 V1）；不改中断驱动（面板无 ready 信号）。

### M5 计数（与 OP-039 协同，不重复）

- Loader 侧（**唯一计数点**，避免 guest 侧重复）：`llapi.c:456-491` 的 `case LL_SWI_DISPLAY_FLUSH` 内加
  ```c
  g_flush_swi_cnt++;
  g_flush_bytes += (uint32_t)bufSize;
  if (bufSize > g_flush_rect_max) g_flush_rect_max = (uint32_t)bufSize;
  ```
  三个 `volatile uint32_t`（+12 B）定义在 `display_up.c`，`display_up.h` extern。
- 输出：复用 `start.c:934` 的 3 s 周期块，把行改为
  `Disp Stats: Max:%lu Drops:%lu WaitTO:%lu Flush:%lu FlushKB:%lu RectMax:%lu LCDWaitTO:%lu`
  ——**不新增打印点**（OP-039 的“统一周期采样”原则）。
- 预计：`display_up.c` **+6**；`display_up.h` **+4**；`llapi.c` **+8**；`start.c` **+2/−2**。
- RAM/ROM：+12~28 B / +≈150 B。
- 不做：不加每图元计数（会把开销加回热路径）；不复用 `printf` 于 flush 路径。

### M6 KhiCAS 按脏行提交（1bpp）

- `System/applications/user/khicas/kcasporing_gl.c`
  - 新增 `static uint32_t vs_dirty[4];`（127 行 ⇒ 16 B）+ `static inline void vGL_mark_row(int y)`。
  - 在 `vGL_set_pixel`（`:105-119`）置脏；在 `vGL_flipArea` 的两处直写（`:321-336`）补置脏；初始化 `memset`（`:417`）不置脏（首帧显式整脏）。
  - `vGL_FlushVScreen`（`:53-103`）1bpp 分支重写：
    - 计算连续脏行段（合并间隔 ≤2 行）；
    - 若**相邻脏行 ≥4 行**：把 1bpp 展开写入 `virtual_screen`（**已分配的 32,512 B**，`:419-420`），再 `ll_disp_put_area(&virtual_screen[y0*VIR_LCD_PIX_W], 0, y0, 255, y1)` ⇒ **1 次 SWI/段**（通常 1 段）；
    - 否则仍逐行用 256 B 栈 `tab`（保留原实现，避免过度改动）；
    - 清脏位。
  - `vGL_flushTask`（`:341-364`）：把 `_delay>5` 的无条件分支改为 **“300 ms 且脏行为非空才刷”**（`:351-356`）。
- 预计：`kcasporing_gl.c` **+60/−18**。
- RAM/ROM：**+16 B**（脏位图；打包复用已分配的 32,512 B，**零新增**）；ROM System +≈350 B [估]。
- 对 OP-009：KhiCAS 走 `ll_disp_put_area` 同步 flush，脏行段提交后每次仍同步；SWI 从 127 降到 1~3，**同步等待总时长下降**。
- 不与 OP-036 冲突的方案见 D10（若 OP-036 先合并，则改用 2,048 B 行带缓冲，SWI 127→≤16）。
- 不做：不改 `screen_1bpp` 布局、不改 KhiCAS 渲染算法、不引入双缓冲。

---

## 5. 决策点 D1–D10

| ID | 问题 | 推荐 | 备选与影响 |
| :--- | :--- | :--- | :--- |
| **D1** | 聚合器放哪层 | **A：guest `UI_Display`（UICore.h）** | B：显示层聚合（看不到图元语义，必须拷贝 ≤32 KB，RAM 不够）；C：帧级双缓冲（改动面最大，留 OP-009b/后续） |
| **D2** | 聚合粒度 | **A：全宽行带 + 位图（16 B）** | B：窄矩形（必须打包，需 +≤1 KB staging 与 stride 协议）；C：仅“单段并集”（实现最简但过刷大，见 §6） |
| **D3** | flush 触发点 | **A：`UI_keyScanner` 每轮末尾（20 ms）** | B：每次 `drawPage` 后（modal/msgbox 路径漏刷）；C：30–40 ms 定时节流（多一个定时器，收益不明确） |
| **D4** | 兜底开关 | **A：保留**：编译期 `UI_DIRTY_BATCH`（默认 1）+ 运行时 `setBatch(false)` 恢复逐图元立即 flush | B：不保留（调试/紧急刷新无退路，不可取） |
| **D5** | 多矩形 vs 单并集 | **A：连续段 ≤4，段间空行 ≤2 合并** | B：单并集（跨页大图会退化为整帧）；C：新增多矩形 SWI（改协议，否决） |
| **D6** | 状态栏 | **A：时钟字符串缓存 + 整行带 + 静态边框只画一次** | B：窄矩形打包（+≤1 KB，字节再降 4×，SWI 反升）；C：不动状态栏（丢掉空闲流量收益） |
| **D7** | 指示器批量化 | **A：逐行 86 B 栈缓冲（0 静态 RAM，↓43×）** | B：静态 2,067 B 一次写（需 RAM，且要 cache 一致性论证）；C：不动（每次 SHIFT/ALPHA 付 2,067 次 PIO） |
| **D8** | 初始化忙等 | **A：有界 + 计数 + 编译期常量（延时值不变）** | B：直接按经验砍延时（无数据手册，风险高，否决）；C：改中断/状态轮询（面板无 ready 信号） |
| **D9** | 是否引入行缓冲 | **A：不引入**（行带已命中 32,512 B 全帧上限） | B：+256 B 行缓冲（窄矩形仍不够，无用）；C：+4 KB band staging 给驱动一次 DMA（guest 缓冲 cacheable + 物理不连续，**不安全**，否决） |
| **D10** | KhiCAS 打包缓冲 | **A：复用已分配的 `virtual_screen`（32,512 B，1 SWI）**；若 OP-036 先合并则 **B：+2,048 B 行带缓冲（≤16 SWI）** | 选 A 会“占用”OP-036 想回收的内存（但该内存在 1bpp 下已分配、闲置，属**用起来**而非新增）；选 B 与 OP-036 完全兼容，代价是 SWI 多几倍 |

---

## 6. 预期收益（**全部为估算**，阶段 4 实测为准）

| 指标 | 现状 | 改后（估） | 上限/口径 |
| :--- | ---: | ---: | :--- |
| 控制台整屏 `refresh()` SWI | ≈660 | **1–3** | 段数上限 4；↓≈2.4 数量级 |
| 控制台整屏字节 | ≈1.06 MB | **≈24.8 KB** | 97 行×256；**↓≈42×** |
| 控制台每次 `puts()` 一行 | ≈660 SWI / 1.06 MB | **≈2–3 SWI / ≈2.3 KB** | 若同批修 `refresh` bounds（M2 附加项，见 V3） |
| 桌面空闲（900 ms）SWI | 12 | **1** | ↓12× |
| 桌面空闲字节（900 ms） | 39,424 | **4,096** | **↓89.6%**（不是 95%，见下） |
| 桌面空闲流量 | ≈43.8 KB/s | **≈4.6 KB/s** | 60 s 累计 2.63 MB→0.27 MB |
| 单次按键→桌面重绘 SWI | ≈290 | **1–2** | ↓≈2 数量级 |
| 单次按键→桌面重绘字节 | ≈230 KB | **32.5 KB** | ↓≈7×（过刷所致，非漏刷） |
| KhiCAS 每帧 SWI | 127 | **1–3** | 段数上限 |
| KhiCAS 空闲（300 ms）SWI | 127 | **0** | 脏行为空即跳过 |
| 指示器一次变化传输数 | 2,067 | **48** | ↓43× |
| 初始化忙等 | 820 ms（不可观测） | 820 ms + 分段实测 | 时间不变，**可测**；潜在 -600 ms 属 V1 |

口径修正（与 `02-summary.md` 的差异）：summary 写“空闲显示流量 ↓≈95%”，按**全宽行带**方案实际是 **↓89.6%**；要达 95% 必须做**窄矩形打包**（D6-B，+≤1 KB staging、协议需支持 stride 或 guest 侧打包），收益/复杂度比差，**本设计不采纳**，建议把 summary 的 95% 修正为 90%（并标注估算）。

**可测指标（M5 提供）**：`Flush`（SWI 次数）、`FlushKB`（提交字节）、`RectMax`（单次最大矩形）、`flush_bytes/32512`（满帧等价数）、空闲 60 s 的 `ΔFlushKB`。

---

## 7. 风险与副作用

1. **漏刷新（视觉回归）**：聚合后任何“绘制后未走到 `flush_dirty()`”的路径都会留下脏像素。必查路径：`pageUpdate` 的时钟（900 ms 分支）、`msgbox->show()`（模态循环内自绘）、`SimpShell::blink`、`UI_OOM`、`SystemUIRefresh`（`UIForceRefresh` 在 900 ms 分支才被消费，`UICore.cpp:1325-1332`）。对策：M1 在 `UI_keyScanner` 循环末尾**无条件** flush；`UI_Suspend/UI_OOM/UI_Refrush` 显式 flush。
2. **OP-009 同步语义改变**：OP-009 把 guest flush 变同步（`llapi.c:489`），本方案把“N 次短同步等待”变成“1 次长同步等待”。单次最坏 = 整帧 32,512 B 的逐行 PIO（估算 0.5–3 ms，**待 V7 实测**）；期间 LLAPI 任务不处理其它慢速 SWI（队列深 8 可吸收）。
3. **挂起/恢复 × 批量的 barrier 交互**：`SystemUISuspend()`（`SystemUI.c:316-321`）先 `vTaskSuspend(pUITask)` 再 barrier 再 `UI_Suspend()` 释放缓冲；若 UI 任务挂起时仍有脏行，M1 的 `UI_Suspend` 前置 flush 是**唯一**保证。恢复时 `restoreBuffer()` 只 malloc 不清零（`UICore.h:58-63`），随后 `UIForceRefresh` 触发全窗重绘 ⇒ 全行脏，必须保证 `flush_dirty` 在重绘后执行一次（V5）。
4. **撕裂**：行带仍逐行写 LCD，带内撕裂与现状相同（无 VSYNC 同步）；批量化不放大撕裂，但“一次刷 97 行”比“逐行刷”使撕裂窗口更明显（结构上同一帧内容，无新增）。
5. **紧急刷新路径**：OOM 屏用 `emergencyBuffer()` 指向静态 RAM（`UICore.h:44-47`），其地址可能通不过 `llapi.c:464` 的 `vmMgr_checkAddressValid` ⇒ 现状可能本来就刷不出去（预存在，V9）；批量化后“一次 flush 整块”失败会更彻底，需在 §4 M1 里保留“失败可回退逐图元”的开关（D4-A）。
6. **时序依赖模拟器偏差**：EMU-03 只按秒级截图，无法验证 20 ms 级 flush 时序；`us/32` 截断 + 10 ms 注入定时器偏差（`02-summary.md:60-64`）会影响 900 ms 周期实测值。
7. **过刷**：行带并集会刷入未变化行（最多整帧）。对 LCD 只是多余写，不影响正确性；但“字节 ↓”指标会被高估，需按 §6 口径如实报告。
8. **GBK 文件**：`UICore.cpp`（GBK+CRLF）只能 ASCII 字节级编辑；任何 `edit` 后必须 `git diff --stat` 确认非整文件行级 diff（AGENTS §2-3）。

---

## 8. A/B 验证方法（阶段 4 门禁，必须可执行）

### 8.1 EMU-02 全链路冒烟

```powershell
# 改前基线（在基线 commit 上构建）→ 改后
powershell -NoProfile -ExecutionPolicy Bypass -File D:\github\HP39GLL\out\emu02\emu02.ps1 -Tag op032-base -Seconds 90
powershell -NoProfile -ExecutionPolicy Bypass -File D:\github\HP39GLL\out\emu02\emu02.ps1 -Tag op032-verify -Seconds 90
```

通过标准：`verdict=PASS`、`Booting≥1`、`System Booting≥1`、`SYSTEM STATUS≥1`、`Virtual Memory Enable≥1`、panic/timeout/psense 全 0、`errors=0 && warnings≤9`；串口出现 `Disp Stats: … Flush:… FlushKB:…`（M5）。

### 8.2 EMU-03 稳定态视觉 golden（唯一强门禁）

```powershell
$py = 'C:\Users\ASUS\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'
cd D:\github\HP39GLL\out\emu03
& $py .\emu03.py --tag op032-c3 --seconds 235 --schedule "200,225,f2@85" `
    --golden-set desktop2 --diff-crop "22,190,553,425"
```

通过标准：`verdict=PASS`；t=200 与 `golden/desktop2/shot-200.png` 的 **ratio ≤ 0.005**（历史实测 0.0000）；t=225 无 golden 时记 `missing` 且不影响 verdict。

### 8.3 文件管理器路径（F2→F5，键序已实测可用）

```powershell
# 采集 golden（仅 --update-golden 才落盘）
& $py .\emu03.py --tag op032-fm-g --seconds 300 --schedule "200,f2@85,f5@225,250,280" `
    --golden-set filemgr --update-golden --diff-crop "22,190,553,425"
# 回归比对
& $py .\emu03.py --tag op032-fm --seconds 300 --schedule "200,f2@85,f5@225,250,280" `
    --golden-set filemgr --diff-crop "22,190,553,425"
```

依据：`audit/06-emu03-graphics-keys.md:87-95`（`f2`/`f5` 实测生效）。通过标准：t=250/280 ratio ≤0.005、串口 panic=0。

### 8.4 KhiCAS 进入/退出（挂起/恢复 + 1bpp 路径）

- **入口键序（源码已确认，非待验证）**：桌面 `curPage==0` 按 **ENTER** ⇒ `StartKhiCAS()`（`UICore.cpp:750-756` → `System/core/main.c:131-133`）；`khicasTask` 先 `SystemUISuspend()`（`main.c:119-129`）⇒ 直接覆盖 OP-009 barrier 路径。
- **退出键**：KhiCAS 内 **ON** 键（`kcasporing_gl.c` 的 `KEY_ON` 分支，`khicas_stub.cpp:349-373`）⇒ `SystemUIResume()`。**ON 的 QEMU qcode 待验证**：`emu03.py:42-47` 的 `QCODES` 只有 `f1..f6/enter/ret/esc/space/up/down/left/right/backspace/tab`，无 `on`；候选 `esc`（HP39gII 上 ON≈Esc 的映射需实测，**V2**）。
- 建议 schedule（**键序部分待验证**）：

```powershell
# 进入 KhiCAS，采 2 帧；再按 esc 尝试退出并采 1 帧
& $py .\emu03.py --tag op032-khicas --seconds 340 `
    --schedule "200,f2@85,ret@235,265,300,esc@310,330" `
    --golden-set desktop2 --diff-crop "22,190,553,425"
```

- 判定：若 `ret@235` 生效，265/300 帧应为 KhiCAS 画面（与 desktop2 必然 mismatch，属预期）；若 310 帧回到桌面且与 `desktop2/shot-200` ratio ≤0.005，则挂起/恢复闭环成立。**若 `esc` 不触发退出，本项降级为“仅验证进入路径”，并在 §9 登记 V2。**

### 8.5 前后对照表头（实测填写）

| 指标 | 基线 (op032-base) | 改后 (op032-verify) | 变化 |
| :--- | ---: | ---: | ---: |
| `Flush`（display SWI 次数） | | | |
| `FlushKB`（累计提交字节） | | | |
| `RectMax`（单次最大矩形 B） | | | |
| `flush_bytes / 32512`（满帧等价） | | | |
| 空闲 60 s `ΔFlushKB` | | | |
| `Disp Stats Max/Drops/WaitTO` | | | |
| `rom.bin` / `ExistOS.sys` 字节 | | | |
| EMU-03 `desktop2` ratio | | | |
| EMU-02 verdict/串口行数 | | | |

---

## 9. 待验证清单

- **V1**：`stmp_lcdif.c:558,568,572,578` 四段延时的硬件最小值（仓库无面板数据手册）——决定 M4 是否有真实时间收益；同时验证 M2 的 `LCDIF_ROW_WINDOW_ONCE`（Y 窗口设一次后连续 0x2C）是否被面板接受。
- **V2**：KhiCAS 退出键的 QEMU qcode（`esc`？）与 `ret` 在桌面 page0 是否稳定触发 `StartKhiCAS`（EMU 内 KhiCAS 可能因 `testcpp` 失败提前返回，需看帧而非只看串口）。
- **V3**：`SimpShell::refresh(x0,y0,x1,y1)` 的 bounds 未生效（`UICore.h:982-992`）是否为**有意**行为；若修正 bounds，需确认 `lin[][]` 无陈旧行（否则视觉回退）。
- **V4**：`portDispSetIndicate` 写 LCD 行 0..23（`stmp_lcdif.c:370-373`）与帧缓冲行 0..15（`SCREEN_START_Y=8`）**重叠**：按键切 SHIFT/ALPHA 后标题栏顶部是否被擦白／是否依赖后续重绘遮盖。
- **V5**：`restoreBuffer()` 不清零（`UICore.h:58-63`）+ `UIForceRefresh` 延迟 ≤900 ms（`UICore.cpp:1320-1332`）下，恢复后首帧是否可能刷出未初始化内容。
- **V6**：M1 段数上限 4 是否足够（桌面切页 + msgbox 同时出现时会否退化并集）。
- **V7**：单次整帧同步 flush 的最坏耗时（OP-009 `block=true` 阻塞 LLAPI 任务），以及 20 ms flush 节拍下 UI 帧率是否下降。
- **V8**：KhiCAS `_delay>5`（300 ms）改为“脏行非空才刷”后，光标/菜单动画是否出现“看似卡住”的观感（原逻辑可能在无脏位时也刷以驱散残影）。
- **V9**：`UI_OOM` 的 `emergencyBuffer()` 地址能否通过 `llapi.c:464` 的 `vmMgr_checkAddressValid(..., PERM_R)`（预存在缺陷，OP-032 不修但需记录）。
- **V10**：`DisplayPrepareBatchIn` 的坐标单位（像素 vs 面板 3 px/byte，`stmp_lcdif.c:517-527` 内 `/3`）——M3b 若复用必须确认单位，否则不接入该 API。

---

## 10. 回滚

- **未合并**：`git checkout build-125-opt`（丢弃 `opt/op-032-display-dirtyrect` 分支）。
- **已合并**：按 commit 逆序 `git revert`（先 M6/M5，再 M3/M4，最后 M1/M2），详见 §11。
- **按 M 粒度**：
  - M1 回滚 = 恢复 5 处 `this->drawf(...)` 直调 + 删 `dirty_mask/flush_dirty`（`UICore.h` 纯 ASCII，安全）；
  - M1 的兜底开关 `setBatch(false)` 可**不开分支即回滚行为**（阶段 4 可先用它做 A/B 的“旧行为”侧）；
  - M3b/M4 独立于 M1，可单独 revert；
  - M6 独立在 KhiCAS 文件内，可单独 revert。
- **GBK 文件回滚注意**：`git revert` 对 `UICore.cpp`/`SystemUI.c` 是字节级整文件替换，**不会**引入编码破坏；但**禁止**用 `git checkout -- <GBK 文件>` 与工作区其它改动混用，避免丢失 OP-009 的 `disp_emergency` 等已合修改。回滚后必须重跑 §8.1/§8.2。
- 回滚后重跑 EMU-02 + EMU-03（golden 应回到 `ratio=0.0000`）。

---

## 11. 提交边界（阶段 4）

分支：`opt/op-032-display-dirtyrect`（父 `f722f61`）

| commit | 内容 | 文件（+/− 行，估） |
| :--- | :--- | :--- |
| **032a** guest 聚合器 | M1 + M2 语义 + D4 开关 | `System/graphics/UICore.h` (+30/−8)、`System/graphics/UICore.cpp` (+8/−2，**GBK 字节级**) |
| **032b** 驱动批量与状态栏 | M2 可选微批量 + M3b 指示器 + M4 忙等 + M5 计数 | `OSLoader/drivers/display/stmp_lcdif.c` (+52/−17)、`OSLoader/HAL/board_up.c` (+18/−10)、`OSLoader/drivers/display/display_up.c` (+6/−2)、`OSLoader/HAL/display_up.h` (+4)、`OSLoader/LowLevelAPI/llapi.c` (+8/−1)、`OSLoader/start.c` (+2/−2) |
| **032c** 状态栏时钟 + KhiCAS 脏行 | M3a + M6 | `System/graphics/UICore.cpp` (+6/−2)、`System/applications/user/khicas/kcasporing_gl.c` (+60/−18) |

合计（估）：**约 +194/−53 行**，10 个文件；`rom.bin` +≈400 B、`ExistOS.sys` +≈1,100 B、RAM **+≈56 B**。
提交纪律：032a 必须先做且可独立编译（否则 032b 的计数在 A/B 中无“改后”意义）；032b/032c 可并行，但 032c 依赖 032a 的 `flush_dirty` 语义。

---

## 12. 与相邻 OP 的关系

- **OP-009（显示生命周期，已合并）**：本方案**完全依赖**它的同步 flush（`llapi.c:489`）与通知机制（`display_up.c:49-73`）——批量后“一次 flush 返回即读完”是正确性前提；同时 M1 的 `UI_Suspend` 前置 flush 补齐了 OP-009 barrier 的 guest 侧待刷数据。**不改 OP-009 的任何契约**。
- **OP-039（可观测性）**：M5 **只复用** `start.c:934` 的 3 s 周期行，不新增打印点、不新增计数器通道；`Flush/FlushKB/RectMax/LCDWaitTO` 与 `PF Stats/Queue Stats` 同格式，避免两套采样；`Flush` 计数与 OP-005a 的 `g_llapi_queue_max/drop` 并列，不扩展 `LLAPI_CallInfo_t`。
- **OP-036（KhiCAS 内存收敛）**：D10 有直接冲突面——M6 若选 A（复用 `virtual_screen`），则 OP-036 的“回收 32,512 B”目标需扣除该用途（但**该内存本已分配**，M6 属“用起来”而非新增）；若 OP-036 先合并并移除分配，M6 必须切到 B（+2,048 B 行带缓冲，SWI 127→≤16）。建议：**OP-036 先做，M6 按 B 实现**，两 OP 互不阻塞。
- **OP-040（死代码清理）**：`DisplayPrepareBatchIn/DisplayBatchIn`（`stmp_lcdif.c:517-527`）当前无调用者，OP-040 若删它们，M3b 的“行批量化”必须改为自建 helper（不依赖死 API）。

## 13. 一句话结论

**OP-032 的正确切法不是“加脏矩形算法”，而是“把 5 处已被全宽契约覆盖的 `drawf` 调用改成 16 B 行位图 + 每 20 ms 一次行带提交”**：零新增缓冲、不动 SWI 协议、与 OP-009 的同步 flush 天然兼容，即可把控制台整屏从 **660 次 SWI/1.06 MB 降到 1–3 次/24.8 KB（↓42×）**、空闲显示流量降 **≈90%**、KhiCAS 每帧 127 次 SWI 降到 1–3 次，而 RAM 只增加 ≈56 B。

---

## 14. 实施记录（2026-11-29，已合并）

### 14.1 分支与提交
分支 `opt/op-032-display-dirtyrect-v2`（父 `c3a4e57` = OP-010 回退后 HEAD；旧分支 `opt/op-032-display-dirtyrect` 基于 `a770570`，含被 OP-010 污染的基线，已删除）。3 个 commit，未 squash：

| commit | 内容 | 文件（+/-） |
| :--- | :--- | :--- |
| `d915de5` | guest 侧聚合器（M1/M2 + M3a + M6） | `UICore.h`(+97/−5)、`UICore.cpp`(+19/−2，GBK 字节级)、`kcasporing_gl.c`(+71/−20) = **+187/−27** |
| `e1de985` | loader 侧批量/计数/忙等（M3b/M4/M5） | `board_up.c`(+9/−4)、`board_up.h`(+1)、`display_up.h`(+3)、`llapi.c`(+7)、`display_up.c`(+4)、`stmp_lcdif.c`(+19/−15)、`start.c`(+6/−1) = **+49/−20** |
| 本文档 | §14 实施记录 + `TASKS.md` 同步 | 纯 `audit/` |

### 14.2 落地清单（对照 M1–M6）
- **M1/M2**：`UI_Display` 内 `uint32_t dirty_mask[4]`（16 B，127 行）+ `dirty_any` + `batch_enabled`；`mark_rows(y0,y1)`；5 个绘制原语由直调 `drawf` 改为 `mark_rows`；`flush_dirty()` 扫描连续段（间隙 ≤2 合并，段数 ≤4 逐段全宽 flush，超限退化单并集）；flush 点 = `UI_keyScanner` 每轮末、`UI_Suspend`（`releaseBuffer` 前）、`UI_OOM` 首尾、`UI_Refrush` 末尾、`releaseBuffer` 内、**`checkFS` 的提示与格式化两处阻塞轮询**。
- **M3a**：`pageUpdate` 时钟块加 `lastTime[9]` 字符串缓存 + `clockFrameDrawn` 只画一次静态边框；`drawPage` 开头复位 `clockFrameDrawn`。
- **M3b**：`portDispSetIndicate` 改为逐行 `uint8_t rowbuf[86]` + 每行 `LCDIF_CMD8(0x2C)`/`LCDIF_WriteDAT(rowbuf,86)`（原 2,067 次单字节 `LCDIF_DAT8`）。
- **M4**：`board_up.c` 的 `driverWaitTrueF/FalseF` 超时返回值由 `true` 改为 `false` 并累加 `g_lcd_wait_to_cnt`（全仓核对：仅 `stmp_lcdif.c:198-292` 调用且全部忽略返回值）。
- **M5**：`display_up.c/.h` 定义 `g_flush_swi_cnt`/`g_flush_bytes`/`g_flush_rect_max`，`llapi.c` 在 `bufSize` 校验后累加；`start.c` 的 3 s `Disp Stats` 行尾追加 `Flush/FlushKB/RectMax/LCDWaitTO`（不新增打印点）。
- **M6**：`kcasporing_gl.c` 增加 `vs_dirty[4]` 行位图与标记/展开；1bpp flush 改为脏段合并（间隙 ≤2），≥4 行经已分配的 `virtual_screen`（32,512 B）打包成一次 `ll_disp_put_area`，否则逐行 256 B；`vGL_set_pixel`/`vGL_reverseArea` 置脏、`vGL_flushTask` 的 300 ms 分支加脏判断、`vGL_Initialize` 全屏置脏。

### 14.3 与设计的偏差（3 处）
1. **`mark_rows` 行越界处理**：设计为把 `y1` 截断到 `disp_h-1`；实施改为 **`y0 >= disp_h` 直接返回、`y1` 截断到 `disp_h-1`**。原因：基线 `refreshFuncKeyBar` 的 `draw_box(..., FUNCKEY_BAR_Y + FUNCKEY_FONTSIZE)` 传入 `y1=127`，其 fill/border 会以 `&disp_buf[127*256]`（越过 256×127 缓冲）flush，而驱动允许逻辑 127 行（物理 8+127=135 ≤ `SCREEN_END_Y=136`）→ **golden `desktop2` 底边 2 px 行是基线越界读到的堆残留像素**。修复后不再 flush 面板外行。
   - **对应门禁参数变更**：`--diff-crop` 由 `22,190,553,425` 收窄为 `22,190,553,409`。原 crop 下唯一差异即该 2 px 行（956 px = 2×512−68），收窄后 `desktop2` t=200/230 均 `ratio=0.0000`；逻辑 127 行的视觉覆盖不变。
2. **`checkFS` 阻塞轮询补 flush**：批量化后提示文字只写缓冲，而 `checkFS` 的 `while (keys != KEY_F2)` 是自持轮询、不经过 `UI_keyScanner`，首版 EMU-03 表现为内容区全白（`ratio=0.1491`）。在提示绘制后与格式化提示后各加 `flush_dirty()`，提示恢复可见。
3. **M5 不新增采样通道**：设计提到可在 sys.elf 侧加打印；实施统一并入 OP-039 已建的 3 s `Disp Stats` 行尾，避免两套采样。

### 14.4 诊断过程（供后续参考）
- 首轮 `op032-golden1` 的 `System Panic![MEMORY UNMAP]` 根因不在本 OP：以 `git revert 8ded3af`（OP-010）隔离出 `op010-regression-probe` 后 fault=0、`Create UI Display.`=1 → 判定为 OP-010 loader 改动所致，已单独回退（见 `03-design-OP-010.md` §14）。
- 隔离后本 OP 自身暴露 2 个问题：① 内容区全白 = `checkFS` 无 flush（偏差 2）；② 底边 2 px = 越界行（偏差 1）。两者修复后 golden PASS。
- 编译坑：Static 成员定义若落在 `UICore.cpp` 的 `extern "C" {` 区内会报 `conflicting declaration ... with 'C' linkage`；定义须放在 `#include "timestamp.h"` 之后、`extern "C"` 之前。
- 调试期 TEMP 打印/静态计数已全部移除，全仓 `TEMP_OP032`/`dbg_mark_cnt`/`dbg_flush_cnt` 命中 0。

### 14.5 门禁（2026-11-29，HEAD `e1de985`，删 `build/` 后 clean build）
- 构建：**0 error / 9 warning（=基线）12 s**。
- 尺寸：`rom.elf` text **93,641**(+136) / data 2,108 / bss **388,440**(−136) / **dec 484,189（=基线，RAM 零增长）**；`rom.bin` **95,784**(+136)、`OSLoader.sb` 96,016、`ExistOS.sys` **5,277,124**(+1,008)。
- EMU-02 `op032-final`：**PASS**（109 行；Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1；panic·timeout·psense·noSystem·interrupted 全 0；`git_dirty=true` 因工作区含改动，符合提交前状态）。
- EMU-03 `op032-golden4`（250 s，`f2@142,200,230`，`--key-hold-ms 600`，crop `22,190,553,409`）：**PASS**，t=200 / t=230 均 `ratio=0.0000`（0/116,289）。
- KhiCAS `op032-khicas`（265 s，`f2@142,200,215,enter@225,235,255`）：KhiCAS 任务运行（串口 `KhiCAS R 2 23813`、CPU 27%→39%）、`Drops` **0**、`Flush:44 FlushKB:284`、`shot-255` 显示 Xcas Shell 文本、panic 0；600 ms hold 下 ENTER 进入稳定（V2 已答）。
- TEMP/调试残留：**0**。

### 14.6 证据目录（仓外，不提交）
`D:\github\HP39GLL\out\emu02\runs\{op032-final, op032-diag2, op032-diag4..8, op032-diagbox, op032-bisect-noguest}`；
`D:\github\HP39GLL\out\emu03\runs\{op032-golden1..4, op032-khicas, op032-fullflush2, op032-diagbox}`。

### 14.7 V 清单更新
- **V1**（初始化忙等的硬件最小值）：仍待（本 OP 只计数不改延时；`LCDWaitTO:23862` 为 boot 期累计）。
- **V2**（KhiCAS 进入/退出键序）：**已答**（600 ms hold：F2@142 格式化稳定、ENTER 进入 KhiCAS 稳定；退出仍为 SHIFT+ON→保护提示→HOME×N）。
- **V3/V5/V6/V7/V8/V9/V10**：待；其中 V9（`emergencyBuffer` 地址校验）未改，仅补首尾 flush。
- **V11（新）**：flush 段上限 4 在复杂页面（文件管理器 F5、msgbox 同屏）是否退化单并集、带宽上升——待文件管理器路径复跑。
- **V12（新）**：`driverWait*` 超时返回语义反转后是否有外部调用者依赖 `true`——已核对仅 `stmp_lcdif.c` 调用且忽略返回值，待真机确认超时计数。
- **V13（新）**：KhiCAS ≥4 行经 `virtual_screen` 打包的 SWI 计数需按任务/时段拆分才能实测——待 OP-036 后复测。

### 14.8 回滚
- 已合并回滚：`git revert e1de985`（loader）与 `git revert d915de5`（guest），回滚基线 `c3a4e57`。
- 快捷回滚：guest 侧 `setBatch(false)` 即恢复逐原语 flush（D4 兜底保留）；M6 位于 KhiCAS 文件内可单独 revert；M3b/M4 与 M1 独立。

### 14.9 一句话结论
OP-032 以 **0 新增 RAM**（16 B 位图 + 复用 `virtual_screen`）实现脏行聚合与每 20 ms 一次全宽行带批量：`rom.bin` +136 B、`sys` +1,008 B、`dec` 与基线完全相同；EMU-02/EMU-03 双门禁 PASS（golden 0.0000），KhiCAS 脏行路径实测显示且 `Drops`=0；门禁同时暴露并修正了 `checkFS` 阻塞轮询缺 flush 与面板外行越界 flush 两个问题。
