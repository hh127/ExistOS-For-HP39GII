# System 图形层与 UI 交互主循环（批次 4 审计报告）

- **基线 / 范围**：仓库 `D:\github\HP39GLL\ExistOS-For-HP39GII`，分支 `upstream/build-125`，HEAD=`af6233575451e3a6420320223734e35674069d54`（纯净上游）。本批 `audit/coverage.md` 批次 4：**T1 12 文件 / 7,607 行（100% 逐行）＋ T2 0 文件**；行数口径 = LF 计数（末行无换行则为 LF+1），与看板 7,607 一致（3,130 + 4,477）。
- **审计性质**：**只读静态审计**。未构建、未运行模拟器、未反汇编、未读取 git 历史 / 其他分支 / `out/` / 既有模块报告（零复用）。检索黑名单 `Libs/`、`System/KLib/`、`build/`、`out/`、`.git/` 全程排除。
- **数据来源**：两份独立只读草稿（A=`_draft-sys-ui-core.md`，B=`_draft-gui-lite-lang.md`）＋ 合并者逐行复核源码。标记：`✔`=合并者本次直接核对源码行；`○`=采信草稿行号（可复核，合并者未重读该行）；**待验证**=需构建/实测/跨模块/寄存器手册才能定性。
- **基线引用**：`audit/00-baseline.md`（`sys.elf` text 5,265,479 / data 4,948 / bss 28,960；`vmRAM 200K@0x02004000`、`.sys_stack` 0x1000；工具链 gcc 10.3.1；T1 139 文件全 CRLF、2 个非 UTF-8）。
- **源码事实补充**：本批两条 GBK 文件为 `System/graphics/UICore.cpp`（210 个非 ASCII 字节，`:2` 声明 `coding: GBK`）与 `System/graphics/UI_Chinese.h`（276 个非 ASCII 字节，`:1` 声明 GBK）；`CrashLog.c/.h`、`SystemConfig.*` 为 UTF-8 中文注释，`vgafont.c`、`GuiLite.h` 等为纯 ASCII。

---

## 0. 结论摘要（先读这里）

1. **真实 GUI 栈是自造 `UICore`，不是 GuiLite**：`System/graphics/GuiLite.h`（4,313 行 / 120,705 B，**实测**）只被自身引用（全仓 `GuiLite|GUI_LITE` 检索除本文件与 `audit/` 外无命中），`System/CMakeLists.txt:29-31,50` 仅以 `aux_source_directory` 收集 `.c/.cpp`、`:50` 生成 `sys.elf` → **头文件不是编译单元，编译产物/RAM 均为 0 B**；且其颜色模型仅 16/32bpp（`GuiLite.h:110,726`），与 8bpp 链路（`UICore.h:21`）不兼容。✔
2. **渲染链路是一条“每图元整宽 SWI + 裸指针异步队列”**：`drawf` 5 参回调（`UICore.h:23`）在一次图元末尾以 `x0=0,x1=disp_w-1` 整行调用（`UICore.h:61,93,117,170,213`）→ 慢速 SWI `0xEE15`（`llapi_code.h:36`；`sys_llapi.c:12-18,42-44`）→ `LLAPI_Queue`(8)（`llapi.c:279`）→ `LLAPI_Task` 挂起调用者再分发（`llapi.c:289-295,634`）→ `DisplayFlushArea` 入 `DisplayOpaQueue`(4)、**只存裸指针且 `block=false`**（`display_up.c:69-93,558`）→ `DisplayTask` 逐行写 LCD（`display_up.c:346-359`）。**无脏矩形、无行缓冲、无双缓冲。**✔
3. **渲染放大可复算（估算）**：整帧 256×127×1 B = **32,512 B**；16px 字符一次 flush = 16 行 × 256 B = **4,096 B = 12.6% 整帧**（8px=2,048 B、12px=3,072 B）；控制台整屏 ≈ **614 次 SWI / 1.064 MB ≈ 32.7× 整帧**（12 框×9 行 + 504 字 + 光标）；page3 状态页每 900 ms 重绘 ≈ **0.64 MB ≈ 19.7× 帧**（≈0.71 MB/s 等效带宽）。数据量均按代码路径推算，需 profiler/EMU-PROFILE 实测。
4. **最高风险集中在帧缓冲生命周期**：`UI_Suspend` 直接 `vPortFree(disp_buf)`（`UICore.cpp:343-345`、`UICore.h:46-51`），而显示队列/LLAPI 队列中最多 12 个 flush 请求仍持有该缓冲的**裸指针**（`display_up.c:81`、`llapi.c:479`）→ use-after-free、撕裂、以及 4 个以上请求的队列满阻塞（`display_up.c:87` portMAX_DELAY）。此外 flush 的 `fin` 标志是**栈上变量地址**（`display_up.c:75,82`），出队后写入已失效栈帧。✔
5. **正确性高严重度 5 条（✔）**：① 窗口标题 `pvPortMalloc(strlen(title))`+`strcpy` 恒定少 1 B（`UICore.h:426-427`）；② `char buffer[256]` + 无界 `vsprintf`（`UICore.h:219-222`），`%s` 实参来自 2,048 B 的 `pathNow`（`UICore.cpp:318,554`）；③ GBK 字模下标无下界/合法性校验，负下标经 uint32 加法回绕到字体之前，上界用 `>` 使 `font_data==end` 仍读 32 B 越界（`UICore.h:175-181,233`）；④ **新发现：SimpShell 光标 `uint32_t cx` 在 `\b` 分支 `cx--` 下溢为 `0xFFFFFFFF`，`if(cx<0)` 恒假 → `lin[cy].col[0xFFFFFFFF]=0` 越界写**，且按键表把 MATH 映射为 `"\b"`、Backspace 映射为 `"\x7F"`（`UICore.h:915,1041-1051`；`UICore.cpp:903,906`）；⑤ 文件管理器堆/字符串全程无界（`UICore.cpp:525,546-576,1027,1056-1060`）。
6. **性能结构性问题不止 SWI 次数**：Guest 的帧缓冲位于 VRAM 段，由 VmMgr 按 1 KB 页换入换出（`OSLoader/Config/SystemConfig.h:29,88-92`；`vmMgr` 属批次 1），而 VRAM 页缓存仅 **40 页 = 40 KB**（`SystemConfig.h:50`）——仅帧缓冲就占 **32 页**，加静态 `.data/.bss/.sys_stack` ≈34 页（baseline 33,908 B）→ 工作集超容；每次全屏首次写按“读缺页+写保护升级”双 fault 估算 ≈64 次缺页（`vmMgr` 属批次 1，**待实测**）。同时 GBK 字库 255.6 KiB = 256 页 > VROM 160 页缓存（`SystemConfig.h:49`）→ 中文重绘存在 VROM 缺页风险（**待实测** `g_page_vrom_fault_cnt`）。
7. **资源口径（实测+推算）**：帧缓冲 32,512 B（堆，`UICore.h:21,34`；`SystemUI.h:4-5`）；UI 任务栈 800 words = 3,200 B、优先级 `configMAX_CO_ROUTINE_PRIORITIES-3 = -1` 经内核钳位到 **4（最高）**（`SystemUI.c:299`；`System/…/FreeRTOSConfig.h:52,87`；`tasks.c:926-935`）；`crash_log_t` 500 B×10 = **5,000 B .bss**（`CrashLog.h:20-34`、`CrashLog.c:22`，推算）；ASCII 字模实测 **4,596 B**（`vgafont.c:1,100,296,587`）；HZK16 实测 **261,696 B = 8,178 字形×32 B**（`Script/sys_ld.script:66-68`；`fonts/fonts_hzk16s.ld` 261,696 条 `BYTE`/3,140,352 B 文本）。
8. **语言/字体链依赖三个隐式前提**：25 个全局 `const char*` 及 `SET_LANG` 宏 25 项重绑（`UI_Language.h:5-39`；`UICore.cpp:138-179`）；中文独有宏被无条件引用（`UI_Chinese.h:24-26,29` → `UICore.cpp:247,947-948,956`）；GBK 分支 `buffer[i] < 0x80`（`UICore.h:226`）**依赖 ARM EABI `char` 默认无符号**才成立（草稿 B 的“依赖有符号”结论相反，已更正）。构建无 `-finput-charset/-fexec-charset`（`System/CMakeLists.txt:67-74`）。
9. **CrashLog 并非“完全未接通”**：System 侧 `System/utils/debug.h:7-21` 定义 5 个宏 → `crash_handler`，且 `System/core/main.c:202,206,221` 三个 RTOS hook 实际使用；未接的是 OSLoader 侧 `PANIC`（`OSLoader/debug.h:11` printf+while(1)）与 CrashLog 的读取 API（`crash_log_get/get_count/clear_all` 全仓无调用者）。`crash_handler` 自身仍取当前 SP 而非故障 SP、忽略写返回值、秒级文件名覆盖（`CrashLog.c:64-81,127,143-149,176-195,317-325`）。✔
10. **基线 S2 的 “Failed to create crash directory: 13” 可解释**：`SystemFSInit` 的 FATFS 挂载整段被注释（`System/drivers/SystemFs.c:104-140`），真正 mount 在 UI 任务的 `checkFS`（`UICore.cpp:942`）；若 mount 失败 UI 任务停在等待 F2 格式化（`UICore.cpp:950-953`），低优先级 `main_thread` 继续执行 `crash_log_init()`（`main.c:139-144`）→ `f_mkdir` 在无文件系统时返回 13（FR_NO_FILESYSTEM）。**待构建日志复核**。
11. **优化主线**（阶段 2 统一排序）：OP-UI-01（帧缓冲/异步 flush 解耦）＋ OP-UI-02/03（脏矩形与真范围刷新）＋ OP-UI-04（空闲不重绘）为最高收益；OP-RES-02 编码治理必须 `-finput-charset` 与 `-fexec-charset` **成对**设置，否则中文屏显必乱码。

---

## 1. 模块职责与关键文件 / 核心函数

### 1.1 T1 文件与职责

| 文件 | 行 | 职责 / 定位 | 关键证据 |
| :--- | ---: | :--- | :--- |
| `System/graphics/UICore.h` | 1,096 | 唯一渲染原语层 + 窗口/消息框/控制台实现（头文件内联）；含 2 段 `#if 0`（369 行）与 1 段大注释（66 行） | `:19-246` `:386-530` `:532-597` `:911-1086`；死区 `:247-384,599-664,666-896` |
| `System/graphics/UICore.cpp` | 1,244 | 页面/业务/主循环：首页、控制台、文件管理、设置页（3 子页）、`keyMsg` 路由、`UI_Task`、`UI_keyScanner`；GBK 编码 | `:2`(GBK) `:289-336` `:380-933` `:1096-1240` |
| `System/graphics/SystemUI.c` | 325 | 只保留 4 个 API：建 UI 任务/强制刷新/挂起/恢复；`:80-292` 是 LVGL `keypad_read` 整段注释 | `:296-300` `:307-312` `:314-325` `:80-292` |
| `System/graphics/SystemUI.h` | 30 | `LCD_PIX_W/H=256/127`、7 个 `INDICATE_*` 位、4 个 C API；`:2` 残留 `//#include "lvgl.h"` | `:2-13,21-25` |
| `System/graphics/GuiLite.h` | 4,313 | 未参与构建的“影子 GUI 框架”（16/32bpp，含 Linux/Win32/MCU 三套实现与控件树） | `:1-2,110,250,320,726,1254,3402-3752,3887-4247` |
| `System/graphics/UI_Language.h` | 39 | 25 个文件作用域全局 `const char*` 文案指针，初始全部 `_EN`；无条件包含中英两套 | `:2-3,5-39` |
| `System/graphics/UI_Chinese.h` | 48 | 30 条 CN 文案；GBK；独有 `UI_FS_init1..3`、`UI_LANGUAGE_CHINESE_CN` | `:1,5-48`（`:24-26,29`） |
| `System/graphics/UI_English.h` | 40 | 27 条 EN 文案；UTF-8；缺 `UI_FS_init*` 与 `UI_LANGUAGE_CHINESE_*` | `:1,5-40`（`:25`） |
| `System/graphics/UI_Config.h` | 35 | 语言枚举/按键三态/默认导航键/返回码/窗口颜色/功能键栏几何 | `:5-34`；用 `LCD_PIX_*`（`:29-31`）但不 include 定义方 |
| `System/graphics/UI_build_stamp.h` | 2 | `BUILD_STAMP "Dev build v1.1.8"` 人工硬编码，无生成逻辑 | `:2` |
| `System/crush/CrashLog.c` | 372 | 10 条内存环形日志 + `/crash/crash_<秒>.log` 落盘 + 256 B 栈区 hex dump | `:22,34-61,84-135,138-250,317-372` |
| `System/crush/CrashLog.h` | 63 | `crash_type_t`、`crash_log_t`（500 B）、`crash_handler` 原型 | `:11-17,20-34,56` |

### 1.2 核心函数

| 单元 | 作用 | 行号 |
| :--- | :--- | :--- |
| `UI_Display` | 8bpp 画布：`pvPortMalloc(w*h)`、memset 0xFF、首次整帧 flush；`buf_set` 内建裁剪 | `UICore.h:19-40`（`:34,38-39`；裁剪 `:24-29`） |
| 绘制原语 | `draw_point/line/box/bmp/char_ascii/char_GBK16/draw_printf`；每个原语末尾整行 `drawf` | `UICore.h:59-242`；尾调用 `:61,93,117,170,213` |
| `UI_Window` | 全屏窗口：外框/标题条/F1-F6 功能键条；构造即 `refreshWindow()` | `:386-530`（构造 `:415-440`；`:426-427`；`:468-472`；`:482-520`） |
| `UI_Msgbox` | 模态框 + 忙等确认（无 vTaskDelay 的 `ll_vm_check_key` 轮询） | `:532-597`（`:555-562,576-590,592-596`） |
| `SimpShell` | 12 行×42 列字符控制台：`refresh/scroll/put/puts/blink` | `:911-1087`（`:932-943,953-963,990-1012,1019-1058,1076-1086`） |
| `UI_Task` | UI 初始化：config→建显示/窗口→checkFS→语言/电源/充电/swap→F 键条→首页→主循环 | `UICore.cpp:1096-1181`（`:1099-1139`） |
| `UI_keyScanner` | **实际主循环**：20 ms 采样→边沿/长按判定→`keyMsg`；每 45 次 tick 周期重绘 | `UICore.cpp:1183-1240`（`:1193-1225,1227-1237`） |
| `keyMsg` | 页面路由/键处理（F1-F6、翻页、文件管理、设置页、控制台字符表） | `UICore.cpp:380-933` |
| 显示/键盘 | System 侧 `UI_Task` 创建（800 words）与挂起/恢复；OSLoader 侧 `key_task` 20 ms 扫描 | `SystemUI.c:296-325`；`keyboard_up.c:98-171`；`vectors.c:113-115` |
| CrashLog | init/save/create_file/get/get_count/clear_all/crash_handler | `CrashLog.c:34-372` |

---

## 2. 数据流与控制流

### 2.1 启动 → UI 任务 → 主循环（✔）
```
loader: System main()(main.c:159) → vTaskStartScheduler(main.c:193)
 └ main_thread(main.c:135-152): SystemUIInit() → xTaskCreate(UI_Task,"UICore",800,…,CO_ROUTINE-3)
   ├ SystemUIInit  : SystemUI.c:296-300；优先级 -1 → 内核钳位 4（tasks.c:926-935）
   └ UI_Task       : UICore.cpp:1096-1181
       config_init(:1099) → new UI_Display(256,127,ll_disp_put_area)(:1101；UICore.h:32-40)
       → new UI_Window(NULL,NULL,"Exist OS",0,0,256,127)(:1102；构造即 refreshWindow)
       → checkFS(:1105；f_mount "/" 失败则画提示并等 F2 格式化，:936-963)
       → config_load(:1108) → UI_SetLang(config_get_language())(:1111；165-179)
       → 应用电源/充电/内存交换(:1113-1133) → setFuncKeys+enableFuncKey(:1135-1136)
       → drawPage(0)(:1138) → UI_keyScanner ∞(:1139,1183-1240)
```
主循环每 20 ms（`pdMS_TO_TICKS(20)`，System tick=100 Hz → 2 ticks，`FreeRTOSConfig.h:51`）读 `ll_vm_check_key()`（快号 `0xEF1F`，`llapi_code.h:41`；`vectors.c:113-115` 直接返回 `g_latest_key_status`，**零上下文切换**）；首次按下→`KEY_TRIG`，`delay>5` 且 `delay%5==0`→每 100 ms `KEY_LONG_PRESS`，松开首采→`KEY_RELEASE`（`UICore.cpp:1197-1223`）。每 45 次（≈900 ms）`pageUpdate()`；`UIForceRefresh` 时整窗重绘 + `config_save()`（`:1227-1237`）。

### 2.2 绘制 → flush → LCD（✔ 链路 / 估算 数据量）
```
draw_page 代码 → UI_Display::draw_*（写 disp_buf，1 B/px）
 → 图元末尾 drawf(&disp_buf[y0*disp_w], 0, y0, disp_w-1, y1)   UICore.h:61,93,117,170,213
 → ll_disp_put_area SWI 0xEE15（naked: swi; bx lr）             sys_llapi.c:12-18,42-44；llapi_code.h:36
 → vectors.c:195-210：入 LLAPI_Queue(8)（currentCall.sp=R13）后落入 default → vTaskSwitchContext
 → LLAPI_Task: vTaskSuspend(调用者) → case LL_SWI_DISPLAY_FLUSH   llapi.c:279,292-295,447-481
     · vmMgr_checkAddressValid(para0,PERM_R) 且 校验 currentCall.sp      llapi.c:455
     · x0..x1=r0..r3；y1=((uint32_t*)currentCall.sp)[0]                 llapi.c:461-464
     · 面积 (y1-y0+1)*(x1-x0+1) ∈ (0,33 KiB]                            llapi.c:473-476
     · DisplayFlushArea(x0,y0,x1,y1,buf,false)：24 B pars + 裸 buf 指针 + &fin(栈地址)  display_up.c:69-93
 → vTaskResume(调用者)                                               llapi.c:634
 ⇢ Display Svc 任务（loader 优先级 9，start.c:1012）DisplayTask：
     xQueueReceive(队列深 4) → portDispFlushAreaBuf → *fin=true → free(pars)   display_up.c:330-359,558
 → stmp_lcdif.c:469-515：逐行重设窗口（x/3、y+8）+ memcpy 到 lineBuffer[260] + LCDIF_WriteDAT
     LCDIF_WriteCMD/WriteDAT 每次重新装 DMA 描述符并双 spin 等待        stmp_lcdif.c:187-259,310-326
```
- 数据量（**估算**，按代码路径）：整帧 32,512 B；单字符 8/12/16 px = 2,048/3,072/4,096 B（=8/12/16 行×256 B）；`draw_box` 填充 = 逐行 `draw_line` = 逐行一次 SWI（`UICore.h:95-108`）；`draw_bmp` 一次 flush 覆盖 h+1 行（`:117`）。
- 控制台整屏（`UICore.h:932-943`）：12 个框 × 9 行 = 108 行 flush + 504 字符 + 光标 2 行 ≈ **614 SWI / 1,063,936 B（1.014 MiB，32.7× 整帧）**；控制台每敲一键 `puts`→`refresh(0,cy,…)` 仍重画全部 504 字符（`:953-963,1057`）≈ **1.06 MB/键**。
- 文件管理页（`UICore.cpp:317-321`）：分隔线 1 + 标题 16px ≈30 字 + 5 条 12px ≈25 字 → ≈ **0.5 MB/次**（每个方向/翻页键重绘）。page3 子页 0（`:236-242`）≈ 6 行×≈24 字×4,096 B + 时间/标题框 ≈ **0.64 MB/次（19.7× 帧）**，900 ms 周期 → ≈0.71 MB/s（估算）。

### 2.3 事件 / 键盘（✔）
OSLoader `key_task` 每 20 ms `portKeyScan/portGetChangedKey` → `keyQueue`(32) → `key_task_capt` 状态机维护 `g_latest_key_status`（`keyboard_up.c:10,32-91,98-171`，优先级 8/9）。System 侧只看到**最新电平**（`key|press<<16`），自行做边沿/长按/去抖（`UICore.cpp:1183-1240`）。Shift/Alpha 修饰为 UI 层状态（`UICore.cpp:63,477-490`），周期表 `:872-926`；长按仅在 page3 调时（`:385-415`）与 `[SHIFT]+[ON]` 关机（`:417-436`）生效。**丢键/迟滞**：20 ms 采样 + 电平语义，press/release 落在同一采样间隔只保留最后态；`key_task_capt` 在 ON 组合状态（state 2）不更新 `g_latest_key_status`（`keyboard_up.c:66-74`）→ 组合键期间 UI 看到的是旧值。

### 2.4 语言 / 字体加载（✔）
启动：`config_load()` 读 `/existos_config.json`（`SystemConfig.h:11`；`SystemConfig.c:70-132`，语言非法回退默认 EN `SystemConfig.h:14`）→ `UI_SetLang()`：`config_set_language()` 先**写 flash**（`UICore.cpp:165-179`；`SystemConfig.c:181-186,135-169`）→ `SET_LANG(EN/CN)` 重绑 25 个指针（`UICore.cpp:138-179`）。绘制：`draw_printf` 逐字节分支，`<0x80` 走 `draw_char_ascii`（`VGA_Ascii_5x8/6x12/8x16`，`vgafont.c:100,296,587`），否则按 GBK 双字节走 `draw_char_GBK16`（`UICore.h:215-242,120-214`），字模来自链接进 `.rodata` 的 HZK16（`Script/sys_ld.script:62-69`）。运行时切换在 page3 子页 1 的 `[1]/[2]`（`UICore.cpp:784,828`）→ `refreshWindow()+pageUpdate()`。

### 2.5 帧缓冲生命周期 / 挂起恢复（✔ + 竞态待验证）
`StartKhiCAS`（`main.c:131-133`，24 KiB 栈 `SysConf.h:45`）→ `khicasTask`：`SystemUISuspend()` → `testcpp()` → `SystemUIResume()`（`main.c:119-129`）。
- `SystemUISuspend`：先 `vTaskSuspend(pUITask)` 再 `UI_Suspend()`→`releaseBuffer()`→`vPortFree(disp_buf)`（`SystemUI.c:314-318`；`UICore.cpp:343-345`；`UICore.h:46-51`）。
- `SystemUIResume`：`UI_Resume()`→`restoreBuffer()`（重新 malloc **未 memset**）→`vTaskResume`→`ll_disp_set_indicator(0)`→`SystemUIRefresh()`（延迟 100 ms 置 `UIForceRefresh`）（`SystemUI.c:320-325`；`UICore.h:53-57`）。
- 风险：挂起前最多 4（显示队列）+8（LLAPI 队列）个 flush 请求仍持有旧缓冲裸指针；恢复期 UI 任务可能被 LLAPI_Task 提前 `vTaskResume`（`llapi.c:634`），在缓冲未恢复时绘制 → 见 C1。

### 2.6 CrashLog 链（✔）
`main_thread` 调 `crash_log_init()`（`main.c:144`）→ `f_mkdir("/crash")`（`CrashLog.c:44-49`）。RTOS hook：`vApplicationStackOverflowHook/vAssertCalled/vApplicationMallocFailedHook` → `STACK_OVERFLOW/ASSERT_FAIL/OUT_OF_MEMORY` → `crash_handler`（`main.c:201-222`；`debug.h:7-21`）→ `crash_log_save` → 环形缓冲 + `crash_log_create_file` → `f_open/f_write/f_close`（`CrashLog.c:317-352,84-135,138-250`）。`UI_OOM` 亦在 malloc 失败钩子中先画应急屏（`main.c:217-221`；`UICore.cpp:196-206`）。

---

## 3. 资源占用（实测 / 推算）

| 项 | 大小 / 计算 | 证据 |
| :--- | :--- | :--- |
| UI 帧缓冲（堆） | 256×127×1 = **32,512 B**（**推算/实测字面量**：`pvPortMalloc(display_width*display_height)`） | `UICore.h:21,34`；`SystemUI.h:4-5`；`UICore.cpp:1101` |
| 应急帧缓冲 | `RAM_BASE+BASIC_RAM_SIZE-33*1024` = `0x0201FC00`，33,792 B 窗口内放 32,512 B（余 1,280 B）；位于 basic heap 区间内 | `UICore.h:42-44`；`SysConf.h:16-18`；`newlib_stub.c:34-75` |
| UI 任务栈 | 800 words × 4 B = **3,200 B**（newlib heap 分配） | `SystemUI.c:299`；`tasks.c:751`；`memMang.c:58-85` |
| UI 任务优先级 | `(2-3)`→UBaseType_t 0xFFFFFFFF→钳位 `MAX_PRIORITIES-1` = **4（最高）** | `SystemUI.c:299`；`System/third_party/freertos/include/FreeRTOSConfig.h:52,87`；`tasks.c:926-935` |
| 其它 System 侧任务 | PrintTask 优先级 4、System(main_thread) 优先级 2、KhiCAS 优先级 2 且栈 **24,576 B** | `main.c:190-191,132`；`SysConf.h:45` |
| 控制台缓冲 | 12×42=504 B + `cx/cy/blink/uidisp` ≈ **520 B**（`new`，堆） | `UICore.h:911-918` |
| 窗口对象 | 标题 `strlen(title)` B（"Exist OS"→8 B，**少 1**）+ funcKey 6×7=42 B + 成员 | `UICore.h:403,426` |
| CrashLog 静态 | `sizeof(crash_log_t)`=500 B ×10 = **5,000 B .bss**（字段求和推算；基线 bss 28,960 B 的 ≈17%） | `CrashLog.h:20-34`；`CrashLog.c:22` |
| ASCII 字模 | orp 1,140 + 5x8 768 + 6x12 1,152 + 8x16 1,536 = **4,596 B .rodata（实测：4,596 个 `0xNN`）** | `vgafont.c:1,100,296,587`（整文件 876 行/29,002 B） |
| HZK16 字库 | 87×94=8,178 字形 ×32 B = **261,696 B（实测）**，文本 `.ld` 3,140,352 B；未链接副本 `fonts_hzk16h.ld` 同尺寸（仅 `fonts/dump.sh:1` 引用） | `Script/sys_ld.script:66-68`；`fonts/fonts_hzk16s.ld` |
| Logo 位图 | 50×25 = **1,250 B**（`const unsigned char logo[1250]`） | `System/graphics/ExistOSlogo.h:1`；`UICore.cpp:27,270,420` |
| 语言表 | 25 个全局指针 ×4 = 100 B `.data` + EN/CN 字面量 ≈0.4 KB/语言（估算） | `UI_Language.h:5-39`；`UI_Chinese.h`/`UI_English.h` |
| 堆分配频度 | 每次 flush OS 侧 `pvPortMalloc(24 B)` 且数百次/屏；`checkFS` 的 FATFS 对象不释放；文件管理页 255·N B 无上限 | `display_up.c:71`；`UICore.cpp:939,546-576,1056-1060` |
| 页/缓存约束（跨模块） | VRAM 页缓存 **40 页×1 KB**；帧缓冲占 32 页；VROM 缓存 160 页；HZK 占 256 页；ZRAM 92 KiB 池 | `OSLoader/Config/SystemConfig.h:42-52,29,88-92` |

---

## 4. 优点

1. **抽象面极小**：整条显示栈只依赖一个 5 参回调 `drawf`（`UICore.h:23,32`），换屏/换驱动成本低；裁剪集中在 `buf_set`（`:24-29`），野坐标不会写坏缓冲。✔
2. **原语齐全、页面函数化**：点/线/框/位图/ASCII/GBK16/vsprintf 齐备，`drawPage` 一屏一函数（`UICore.cpp:289-336`），可读性尚可。✔
3. **按键语义与页面解耦**：边沿/长按/修饰键集中在扫描器与 `keyMsg` 入口，页面只处理 `KEY_TRIG/KEY_LONG_PRESS`（`UICore.cpp:380-441,1183-1240`）。✔
4. **SWI 边界有多层防御**：flush 前校验缓冲地址与 SP（`llapi.c:455`）、面积 1..33 KiB（`:473-476`）、驱动侧复检坐标顺序与屏范围（`stmp_lcdif.c:476-488`）→ 坐标越界最终被驱动挡住。✔
5. **控制台以字符矩阵解耦“终端语义”与“像素”**：滚动/光标闪烁/字符表实现干净（`UICore.h:911-1086`），console 状态机独立于绘制。✔
6. **语言资源成对且持久化**：EN/CN 宏一一对应，`SET_LANG` 集中 25 项重绑（`UICore.cpp:138-179`），JSON 持久化并在加载时校验（`SystemConfig.c:102-105,181-186`），开机生效（`UICore.cpp:1111`）。✔
7. **字体方案紧凑**：ASCII 仅 4,596 B，中文用 GBK 双字节 + HZK16 直绘，无需 UTF-8 转码表与动态字形缓存（`UICore.h:172-242`；`vgafont.c`）。✔
8. **显示与 UI 逻辑异步解耦**（双刃）：UI 提交后不等待 LCD（`llapi.c:479` block=false；`display_up.c:330-359`），逻辑侧不会被 LCD 吞吐同步卡死（后果见 C1）。✔
9. **产品面完整**：首页应用入口、文件管理、控制台、3 子页状态/设置、关机确认、双语言、崩溃环形日志齐备，功能密度高（`UICore.cpp:289-336,380-933`）。✔

---

## 5. 缺点与风险（C 正确性 / P 性能 / W 功耗 / M 可维护性）

> 严重度：**高**=可崩溃/数据损坏/结构性瓶颈；**中**=特定负载下失效或显著劣化；**低**=健壮性/可维护性。证据标记 `✔`/`○`/待验证。

### 5.1 正确性（C）

- **C1（高｜✔）帧缓冲生命周期与异步 flush 冲突（UAF/撕裂/野指针）**：`UI_Suspend` 直接释放 32,512 B（`UICore.cpp:343-345`；`UICore.h:46-51`），而 `DisplayFlushArea` 只把裸指针塞进深 4 的队列并立即返回（`display_up.c:69-93,558`；`llapi.c:479`），`LLAPI_Queue` 深 8（`llapi.c:279`）；`DisplayTask` 稍后才 `portDispFlushAreaBuf(buf)`（`display_up.c:346-359`）；挂起后 `drawf(&disp_buf[...])` 仍会构造低地址指针（`UICore.h:61`），且 `vmMgr_checkAddressValid` 对 <512 KiB 无条件放行（批次 1 §5-C4）→ 野数据可送屏。附加：`fin` 是调用者栈上 `volatile bool` 的地址（`display_up.c:75,82`），出队写 `*fin=true`（`:355-356`）已属失效栈帧写。**是否命中取决于显示任务吞吐，待实测**。
- **C2（高｜✔）窗口标题堆溢出**：`pvPortMalloc(strlen(title))` 后 `strcpy` 恒定少 1 B（`UICore.h:426-427`）；分配失败则 `strcpy(NULL)`。每次建窗必写坏 1 B 堆元数据（`UICore.cpp:1102` 走此路径）。✚ `UI_Msgbox` 用 `calloc(strlen+1)` 正确（`:555,557`），对比可见是笔误。
- **C3（高｜✔）无界格式化写栈**：`char buffer[256]` + `vsprintf`（`UICore.h:219-222`）；典型调用 `"%d item(s) [%s] (%d/%d)"` 的 `%s` 来自 2,048 B `pathNow`（`UICore.cpp:318,554`）；`strcat(pathNow, 文件名)` 与 `getWholePath` 均无长度上限/只 memset 前 512 B（：525,1067-1079）→ 长路径/深目录直接踩 UI 任务 3,200 B 栈。✔
- **C4（中高｜✔）GBK 字模双边界缺失**：`lv=(c&0xFF)-0xA1; hv=(c>>8)-0xA1; offset=(94*hv+lv)*32` 无下界与字符合法性校验（`UICore.h:175-178`）；负 offset 经 uint32 加法回绕到 `fonts_hzk_start` **之前**的 `.rodata`，仍可能通过上界比较；上界用 `>` 使 `font_data==fonts_hzk_end` 时仍读 32 B 越界（`:179-185`）；`draw_printf` 对末尾 0x80+ 单字节读 `buffer[i+1]`（`:233`，越界为 NUL 则下溢）。后果为野读+字形错误+潜在 VROM 缺页，非内存破坏。
- **C5（高｜✔，新发现）SimpShell `\b` 无符号下溢越界写 + 编辑键映射错**：`cx,cy` 为 `uint32_t`（`UICore.h:915`），`\b` 分支 `cx--`（`:1042`）后 `if (cx < 0)`（`:1043`）**恒假** → `lin[cy].col[0xFFFFFFFF] = 0`（`:1051`）越界写约 4 GB 偏移；触发路径为控制台字符表把 `KEY_MATH` 映射成 `"\b"`（`UICore.cpp:903`），光标在第 0 列按 MATH 即命中。同时 `KEY_BACKSPACE` 映射 `"\x7F"`（`:906`）→ `puts` 不识别 DEL，被当可打印字形插入（`draw_char_ascii` 允许到 127，`UICore.h:126`），**退格实际不删除**。
- **C6（高｜✔）文件管理页堆与字符串无界**：`calloc/malloc` 全部不判返回值（`UICore.cpp:546-576,708-714,1056-1060`）；目录项 `calloc(255)` 后 `strcat(names[i], fno.fname)` 无长度限制（`UICore.cpp:1027,525`）；`pathNow` 2,048 B 被 `strcat` 无界累加（`:525`）；条目数 `N` 无上限（255·N B 堆）；`getWholePath` 只清 512 B（`:1068`）→ 长路径残留脏后缀。OOM 后 `strcat(names[i],…)` 空指针崩溃。✔
- **C7（中｜✔）Msgbox 分配/长度/居中**：构造按长度 `calloc` 后 `strcpy`（`UICore.h:555-558`），但 `setText` 直接 `strcpy` 到原缓冲、无长度校验（`:592-596`；当前 `UICore.cpp:522` 替换文本恰好更短属侥幸）；`calloc` 未判 NULL（`:555,557`）→ OOM 时 `strcpy(NULL)`；中文居中按 `strlen*8` 计算（`:560,594`），GBK 汉字应按 16px → 整体偏左。
- **C8（中｜✔）`UI_Window::funcKey_enable` 未初始化**：成员声明 `bool funcKey_enable;`（`UICore.h:402`），构造函数 415-440 未赋值，而构造末尾 `refreshWindow()`（`:439`）→ `refreshFuncKeyBar()`（`:471`）读取它（`:449`）→ 未初始化堆内容决定是否画功能键条；正确值由 `enableFuncKey(true)` 稍后设置（`UICore.cpp:1136`）。✔
- **C9（中｜✔）格式串漏洞**：`draw_printf(…, this->title)` 把标题当格式串（`UICore.h:444`），同文件 `:572-573` 用 `"%s"`，写法不一致；标题含 `%` 即读栈外参数。✔
- **C10（中｜✔）UI_OOM 应急缓冲与堆重叠/释放路径混用**：`emergencyBuffer()` 把 `disp_buf` 指向固定 `0x0201FC00`（`UICore.h:42-44`；`SysConf.h:16-18`），该区间落在基本堆内（`newlib_stub.c:34-75`，堆自 `__HEAP_START` 起）；此后 `releaseBuffer()/析构` 会 `vPortFree` 非堆指针（`:46-51,243-245`）；且 `UI_OOM` 由 malloc 失败钩子直接调用（`main.c:217-221`；`memMang.c:68-81`）→ 在已耗尽堆上再画 32.5 KB、再进 `OUT_OF_MEMORY→crash_handler→f_open`（`debug.h:17-18`；`CrashLog.c:86-87`），存在递归/二次失败风险。✔
- **C11（中｜✔）CrashLog 实现缺陷**：栈回溯取“当前 SP”而非入参故障 SP（`CrashLog.c:64-81,127`）；`f_write/lfs_file_write` 返回值全部忽略、无 `f_sync`（`:176,180,191,226,230,241`）；文件名秒级 `FA_CREATE_ALWAYS` 冲突即覆盖（`:143-149,200`）；PSR 恒 0（`:324-325`）；满环 9×500 B 搬移（`:91-97`）；异常上下文内 `printf/f_open` 不安全。✔
- **C12（中｜✔/待验证）CrashLog 初始化时序依赖 UI 挂载 FS**：`SystemFSInit` 的 FATFS mount 整段注释（`System/drivers/SystemFs.c:104-140`），真正 mount 在 UI 任务 `checkFS`（`UICore.cpp:942`）；`main_thread` 先建 UI 任务再 `crash_log_init()`（`main.c:139-144`），若 mount 失败 UI 停在等 F2（`UICore.cpp:950-953`）→ `f_mkdir` 返回 13；与基线 S2 “Failed to create crash directory: 13” 吻合。**待构建日志复核**。
- **C13（中｜✔）pageUpdate 除零与未初始化值**：`480*18/cur_cpu_div/cur_cpu_frac`（`UICore.cpp:236`）在 `ll_get_clkctrl_div` 返回 0 时除零；`exf_getfree` 返回值被忽略、`total/free` 未初始化即打印（`:251-254`；`:120-136` 失败时不写 out 参数）。✔
- **C14（低｜✔）绘制几何不一致**：`draw_bmp` 多刷 1 行 `y0+h`（`UICore.h:117`）；窗口背景用 `width-2/height-1`（`:469`）使最右列 255 不被背景覆盖；`draw_line` 对角循环不含终点、`dx<0` 静默不画（`:77-91`）；屏高 127 与名义 128 不符（`SystemUI.h:5`；`buf_set` 拒绝 y≥127，`UICore.h:24-29`）。✔
- **C15（低｜✔）生命周期细节**：主窗口标题在 `config_load()`（`UICore.cpp:1108`）之前构造并拷贝（`:1102`；`UICore.h:426-427`）→ 切换语言后标题缓冲不更新（当前 EN/CN 标题同为 "Exist OS"，潜伏）；`restoreBuffer` 重新 malloc 未 memset（`UICore.h:53-57`）；`UI_Display` 从不析构/释放（`:243-245`）；`new` 失败默认抛 `bad_alloc`（未启用 `-fno-exceptions`，`System/CMakeLists.txt:67-74`）→ `std::terminate→abort`（`newlib_stub.c:172-177`），无判空路径。✔

### 5.2 性能（P）

- **P1（高｜✔/估算）整宽 flush 放大**：所有原语以 `x0=0,x1=255` 触发整行 flush（`UICore.h:61,93,117,170,213`）→ 8/12/16 px 字符分别刷 2,048/3,072/4,096 B（占整帧 6.3%/9.4%/12.6%）；`draw_point` 刷整行（`:59-62`，死 API 无调用点）、`draw_box` 填充逐行一次 SWI（`:95-108`）。
- **P2（高｜✔/估算）无脏矩形，整页/整控制台重绘**：控制台整屏 614 SWI / 1.064 MB（32.7× 帧）；每键 ≈1.06 MB（`UICore.h:953-963,1057`）；文件管理页每键 ≈0.5 MB（`UICore.cpp:317-321`）；`refresh(x0..x1)` 名为范围刷新实则重画全部 504 字符（`UICore.h:953-963`）。
- **P3（中｜✔/估算）900 ms 周期无条件下重绘**：`pageUpdate()` 每 45 tick 执行（`UICore.cpp:1227-1228`）；page3 子页 0 ≈0.64 MB/次（≈0.71 MB/s 等效、≈20 帧/s 带宽），page0/1/2 时间区 ≈36 KB/次；与 20 ms 轮询叠加使空闲期显示子系统持续活跃。
- **P4（高｜✔/估算，待实测）VRAM 页缓存容量与帧缓冲工作集**：VRAM 缓存 40 页×1 KB=40 KB（`OSLoader/Config/SystemConfig.h:50,29,88-92`），帧缓冲 32,512 B=32 页，加静态 33,908 B≈34 页 → 工作集 ≈66 页 > 40；按批次 1“首次写=读缺页+写保护升级”双 fault 估算，全屏绘制潜在 ≈64 次页故障 + LZO 解压/任务切换；是否为主要成本需 `g_page_vram_fault_cnt` 实测（**跨模块，批次 1/3 复核**）。
- **P5（中｜✔）每图元一次慢速 SWI 的固定开销**：每次 flush = 入队(8)→上下文切换（`vectors.c:195-210`）→`vTaskSuspend`→24 B 堆分配→`xQueueSend`→`vTaskResume`（`llapi.c:279,292-295,634`；`display_up.c:71,87`）；队列深 4/8 使 UI 被显示吞吐反向阻塞（`display_up.c:87` portMAX_DELAY）。
- **P6（中｜✔）OS 侧逐行 DMA/spin 开销**：`0x2A` 窗口每区域一次（`stmp_lcdif.c:490-491`），循环内每行重发 `0x2B` 窗口 + `0x2C` 写命令（`xstart%3` 非 0 时再加 `0x2E` 回读）+ 1 次行数据写（`:495-510`），而 `LCDIF_WriteCMD/WriteDAT` 每次都重装 DMA 描述符并双 `driverWaitTrueF` 自旋（`:187-259,310-326`）→ 16 px 字符（xstart=0）≈16 行 ×4 次 DMA/行 ≈**64 次 DMA 事务/字符**（非 3 对齐区域最高 ≈96 次）；整屏 127 行。✔（量为估算）
- **P7（中｜✔/估算）指示符整块逐像素重写**：`portDispSetIndicate` 对 86×24=2,064 像素逐点 `LCDIF_DAT8`（`stmp_lcdif.c:367-443`），每次 = 一次 DMA + 双 spin；仅在指示位变化时触发（`display_up.c:330-335`），Shift/Alpha 每次切换即 ≈2,064 次 DMA 事务。
- **P8（中｜✔/估算，待实测）GBK 字库 VROM 缺页**：HZK 261,696 B=256 页（1 KB/页；32 字形/页）> VROM 缓存 160 页（`SystemConfig.h:49,88-92`）；`.rodata` 在分页 vmROM（`sys_ld.script:62-69`；批次 1 §2.6）→ 中文重绘跨页时触发 NAND 读缺页；单次代价待 `g_page_vrom_fault_cnt` 与 vrom 缓存参数实测。
- **P9（中｜✔）轮询/忙等**：主循环 20 ms 轮询（`UICore.cpp:1225,1193`）＝空闲 50 次唤醒/s；`UI_Msgbox::show` 无延时忙等 `ll_vm_check_key`（`UICore.h:576-590`），直至任意键按下，期间 CPU 满载（依赖装载器独立调度，键盘仍可更新，无死锁）。

### 5.3 功耗（W）

- **W1（中｜估算）显示带宽占空比**：page3 常驻 ≈0.71 MB/s（≈20 帧/s 等效）+ 每图元 SWI/上下文切换 + LCDIF DMA + spin（P1-P7）→ LCD 总线与 CPU 长时间活跃；控制台输入瞬时更高（P2）。
- **W2（中｜✔）空闲轮询与忙等**：20 ms UI 轮询 + 900 ms 全量重绘（`UICore.cpp:1225,1227-1228`）+ msgbox 满速轮询（`UICore.h:581-585`）→ CPU 难保持低频；仅 `vApplicationIdleHook→ll_system_idle`（`main.c:109-111`）有机会降耗。
- **W3（中｜✔）UI 层耦合电源/充电策略 + 频繁写 Flash**：省电档/充电使能在 `keyMsg` 内直接调 `ll_cpu_slowdown_enable/ll_charge_enable`（`UICore.cpp:771-780,815-825,1114-1128`）；且 `config_set_language → config_save`（`SystemConfig.c:181-186`）使**每次开机 `UI_SetLang`（`UICore.cpp:1111`）与每次恢复后的强制刷新（`:1236`）都重写配置文件**（`SystemConfig.c:135-169`，`FA_CREATE_ALWAYS`）→ 无谓 flash 擦写。

### 5.4 可维护性（M）

- **M1（中｜✔）GuiLite.h 死代码 4,313 行/120,705 B**：全仓无 include、非编译单元（`System/CMakeLists.txt:29-31,50`）→ 产物 0 B；且仅支持 16/32bpp（`GuiLite.h:110,726`）与本项目 8bpp（`UICore.h:21`）不兼容，极易被误启用/误改。
- **M2（中｜✔）非现役代码体量大**：`UICore.h` `#if 0` 369 行（`:247-384,666-896`）+ 注释块 66 行（`:599-664`）；`UICore.cpp` 注释旧实现 66 行（`:840-865,1141-1180`）；`SystemUI.c:80-292`（213 行 LVGL 键驱注释）；`System/disable/` 下另有未编译的 LVGL 版 `SystemUI.c`(15,284 B)/`SystemFs.c`(5,066 B)。批次内非现役代码 ≈5,000+ 行。
- **M3（中｜✔）GBK 编码链与工具链隐含依赖**：`UICore.cpp`(GBK, 210 个非 ASCII 字节)/`UI_Chinese.h`(GBK, 276 个非 ASCII 字节) 无 `-finput-charset`/`-fexec-charset`（`System/CMakeLists.txt:67-74`；`toolchain.cmake` 仅指定编译器），依赖 GCC 编码字节透传；**注意：若只加 `-finput-charset=GBK` 而不加 `-fexec-charset=GBK`，字面量会被转成 UTF-8 字节 → 屏显必乱**；另 `buffer[i] < 0x80`（`UICore.h:226`）依赖 ARM EABI `char` **默认无符号**（`-fsigned-char` 即破坏 GBK 分支）。
- **M4（中｜✔）头文件不自洽/重复定义风险**：`UICore.h` 用 `pvPortMalloc/RAM_BASE/BASIC_RAM_SIZE` 却不 include FreeRTOS/SysConf（依赖 `UICore.cpp:4,16,18` 顺序）；`UI_Config.h:29-31` 用 `LCD_PIX_*` 但未 include `SystemUI.h`；`UI_Language.h:5-39` 在头中定义 **25 个非静态全局指针** → 第二个 TU 包含即重复定义链接错误。
- **M5（中｜✔）语义重复/魔法数**：`INDICATE_*` 两份（`SystemUI.h:7-13` = `SysConf.h:4-11`）；`CONSH/CONSW` 两套且值不同（`UICore.h:898-910` 12/42 vs `UICore.cpp:964-965` 11/31，后者定义后即 `#undef` 未用）；页面坐标/颜色硬编码（`UICore.cpp:198-205,220-226,236-282`；`UI_Config.h:20-32`）；功能键栏居中靠 `%*s` 拼接（`UICore.h:460-462`）；`UI_Config.h:12-18` 的死宏仅被 `#if 0` 段引用（`UICore.h:305,310,314,319,720,727,730,737`）。
- **M6（中｜✔）构建未落实 AGENTS 1.1 红线**：`-fno-exceptions/-fno-rtti` 仅以注释出现/缺失（`System/CMakeLists.txt:67-74`），C++ 异常实际开启；无 `-Wall/-Wextra`；`configCHECK_FOR_STACK_OVERFLOW=0`、`INCLUDE_uxTaskGetStackHighWaterMark=0`（`System/…/FreeRTOSConfig.h:68,110`）→ 栈溢出无观测（UI 栈仅 3.2 KB 且跑 FatFs/printf/vsprintf）。
- **M7（中｜✔）版本/数据/风格混用**：`UI_build_stamp.h:2` 硬编码 "Dev build v1.1.8"，与 `Script/build_fw.bd` 的 `productVersion="1.0.0"` 及 `timestamp.h` 生成（`System/CMakeLists.txt:94-107`）三者脱钩，UI 同时显示 BUILD_STAMP 与 `_TIMEZ_`（`UICore.cpp:275-276`）；`#include "../applications/user/khicas/khicas_ico.c"`（`:42`）把 .c 当数据头用；CrashLog/SystemConfig 为 UTF-8 中文注释而 UI 两文件为 GBK；全仓 CRLF。
- **M8（低｜✔）未用符号/接口**：`draw_point` 全仓无调用点（`UICore.h:59`）；`crash_log_get/get_count/clear_all` 无调用者（`CrashLog.c:253-314`）；`keyupConsole` 空实现且无调用（`UICore.cpp:985-996`）；`SystemUI.c:7` include `debug.h` 但未使用；`SystemUI.c:70 extern bool OS_UISuspend` 全仓无定义/引用。
- **M9（低｜✔）跨任务非 volatile 标志/初始化顺序**：`UIForceRefresh` 为普通 `bool`（`UICore.cpp:55`，读 `:1230`；写 `SystemUI.c:310`），跨任务无 volatile/内存序；`config_init()` 内部已 `config_load()`（`SystemConfig.c:50-56`），`UI_Task` 又调一次（`UICore.cpp:1099,1108`）→ 重复读/解析；`disable/` 目录与现役同名文件并存易误读。

---

## 6. 疑点与待验证项

1. **像素/字节/GRAM 三口径**：UI 与 SWI 按 1 B/px；驱动窗口用 `x/3`（`stmp_lcdif.c:22,491`）却按 `xend-xstart+1` 字节逐行写（`:504-509`）；`portDispSetIndicate` 又用未除 3 的 0..86 列（`:371,389-393`）；`portDispClean` 按 3 B/px 写（`:360`）。需批次 2 确认 GRAM 格式与坐标单位，否则本表带宽/坐标语义需换算。
2. **flush 第 5 参 `y1` 的栈取值契约**：`y1=((uint32_t*)currentCall.sp)[0]`（`llapi.c:464`）＋ naked `swi;bx lr`（`sys_llapi.c:12-18`）＋ `SAVE_CONTEXT` 的 R13 帧映射（批次 1 ○）→ 需批次 1/3 交叉确认。
3. **loader 任务解引用 guest 裸指针的映射上下文**：显示队列/LLAPI 队列延迟读取 `disp_buf` 时，VRAM 页可能已被换出（40 页缓存 vs 32 页帧缓冲，P4）；loader 上下文访问该 VA 是否走 DAB→PageFaultQueue→vmMgr 恢复路径——**若不支持则刷新本身即可崩溃**。批次 2/3 必查。
4. **mem swap 下的裸指针**：`enableMemSwap(true)`（`UICore.cpp:1131-1133`；`main.c:38-47`）把堆上界移到 `RAM_BASE+OnChipMemorySize`（`newlib_stub.c:42-49`），flush 队列跨任务延迟使用；`vmMgr_checkAddressValid`（`llapi.c:455`）是否保证有效性待验证。
5. **UI 栈 3,200 B 水位**：无 high-watermark/溢出检测（`FreeRTOSConfig.h:68,110`）；`printf/vsprintf/FatFs/f_mkfs` 均在同栈，需实测。
6. **VRAM/VROM 缺页量级**：P4/P8 为估算；需 `g_page_vram_fault_cnt/g_page_vrom_fault_cnt`（批次 1）＋ `PAGE_SIZE/NUM_CACHEPAGE` 实测对照。
7. **UI_OOM 33 KB 区域归属**：`SysConf.h:21-42` 仅有内存图注释，`0x0201FC00` 实际落在 basic heap/外堆/`.sys_stack` 哪一段需 map 确认；若被活动分配占用则 OOM 路径破坏堆元数据。
8. **GBK 透传行为**：无 `-finput-charset` 时 gcc 10.3 对 GBK 字节的处理需一次干净构建日志确认（基线 0 warning 说明当前字节被原样透传，但属默认行为）；`char` 默认无符号需构建命令确认。
9. **`UI_Msgbox::show` 语义**：返回 true 仅当 `keyVal==KEY_ENTER`（`UICore.h:586-589`），不看 press 边沿 → 按键已按住时进入会立即确认，是否本意待确认。
10. **`checkFS` 退出条件**：`keys = ll_vm_check_key() & 0xFFFF` 只比较键值不看 press（`UICore.cpp:940,950-952`）→ 残留 F2 电平即可退出等待。
11. **CrashLog 读取 API 定位**：`crash_log_get/get_count/clear_all` 无调用者（`M8`），是预留未接还是曾由 UI 展示后删除，待确认。
12. **中文提示无条件显示**：`UI_FS_init1..3` 仅中文侧定义却被直接引用（`UICore.cpp:947-948,956`）→ EN 模式也会出现中文 FS 提示，产品语义待确认。
13. **GuiLite 来源/是否曾启用**：受零复用约束不查 git 历史，仅登记现状（4,313 行、零 include、16/32bpp）。
14. **EMU-03 缺口**：无 LCD 截图/按键注入，短时撕裂、功能键栏随机显示、控制台退格视觉差异均需模拟器/真机验证（基线 §10 ENV-02/06）。

---

## 7. 初步优化候选（仅候选，不含方案；阶段 2 统一编号与排序）

| ID | 候选 | 依据（问题） | 预期收益（估算/实测） | 优先级 |
| :--- | :--- | :--- | :--- | :--- |
| OP-UI-01 | 帧缓冲与异步 flush 解耦：Suspend 前 drain 队列/双缓冲/提交时拷贝；`fin` 改为堆或事件 | C1 | 消除 UAF/撕裂/失效栈写；恢复可靠性 | 高 |
| OP-UI-02 | 引入行/矩形脏标记 + 主循环末合并 flush；`drawf` 增加列区间语义 | C1/P1/P5 | SWI 次数 ↓1-2 个数量级，数据量 ↓8-32× | 高 |
| OP-UI-03 | 修正 `SimpShell::refresh(x0..x1)` 真正只画指定行列；逐字符只刷 6-8 列 | P2 | 每键 1.06 MB → 数 KB | 高 |
| OP-UI-04 | 空闲不重绘：秒变化/脏才刷新，移除 900 ms 无条件 `pageUpdate` 全量 | P3/W1/W2 | 空闲显示流量 ↓≈95%（page3） | 高 |
| OP-UI-05 | 键改为事件化（OS 侧队列 + 阻塞等待 SWI），替代 20 ms 轮询；msgbox 用延时等待 | P9/W2 | 丢键率/延迟/空闲唤醒↓ | 中高 |
| OP-UI-06 | 堆安全批修：title+1、`vsnprintf`、GBK 双边界、目录/路径上限、msgbox 判空与长度 | C2/C3/C4/C6/C7 | 崩溃面显著收窄 | 高 |
| OP-UI-07 | 修控制台 `\b` 无符号下溢与按键映射（Backspace/MATH），加行列断言 | C5 | 消除约 4 GB 偏移越界写；退格可用 | 高 |
| OP-UI-08 | 初始化 `funcKey_enable=false`；`draw_printf(...,"%s",title)` | C8/C9 | 消除未初始化读与格式串漏洞 | 中 |
| OP-UI-09 | 显示 SWI 批量化/背压：一帧一次提交（或 OS 侧双缓冲），队列深度与满队列可观测 | P5/P6/P9 | 上下文切换与 24 B 堆操作趋零 | 中高 |
| OP-UI-10 | 指示符更新改为区间/位图缓存，避免 2,064 像素逐点 DMA | P7 | 指示符刷新 DMA 事务 ↓2-3 个数量级 | 中 |
| OP-UI-11 | 电源策略移出 UI 层，统一调度入口；语言/刷新时不无条件写 flash | W3 | 功耗策略可评估；减少无谓擦写 | 中 |
| OP-UI-12 | CrashLog 接通与硬化：用故障 SP、`f_sync`、检查返回值、唯一文件名、FS 就绪后再初始化 | C11/C12 | 崩溃可取证且不二次破坏 | 中 |
| OP-UI-13 | 死代码清理：GuiLite.h、`#if 0` 段、SystemUI LVGL 块、`disable/` 重复文件 | M1/M2 | 维护面 ↓，消除影子框架误用 | 中 |
| OP-RES-01 | 语言表统一：中文独有宏并入映射表/成对补齐，消除对中文头的隐式依赖 | §0-8 语言不对称/M4 | 语言切换/新增语言不再断链 | 中 |
| OP-RES-02 | 编码治理：`-finput-charset=GBK` 与 `-fexec-charset=GBK` **成对**设置（或构建期转码），加源码编码校验 | M3 | 消除工具链默认行为依赖；避免屏显乱码 | 中高 |
| OP-RES-03 | `UI_build_stamp.h` 由 `build_fw.bd productVersion` 生成（复用 timestamp.h 模式） | M7 | 版本可复现 | 低 |
| OP-RES-04 | HZK VROM 缺页优化：常用字子集/页内聚簇/预取，或评估 L2 常驻 | P8 | 中文重绘缺页次数↓（需实测） | 中（需实测） |
| OP-RES-05 | 字体/字符串布局核算：ASCII 4,596 B + HZK 261,696 B + logo 1,250 B + 文案页内布局 | §3 | 为 ROM/分页优化提供基线 | 低 |
| OP-RES-06 | 头文件自洽化（补 include/前向声明）与全局指针去重（改 `static`/函数表） | M4/M5 | 消除包含顺序与重复定义风险 | 低 |

---

## 8. 覆盖与证据

### 8.1 T1 精读清单（12/12，7,607 行）

| 文件 | 行 | 方式 | 文件 | 行 | 方式 |
| :--- | ---: | :--- | :--- | ---: | :--- |
| `GuiLite.h` | 4,313 | 草稿 B 逐行 + 合并者抽核结构 | `UICore.h` | 1,096 | 草稿 A/B 逐行 + 合并者全文复核 |
| `UICore.cpp` | 1,244 | 草稿 A/B 逐行（GBK 解码） | `SystemUI.c` | 325 | 草稿 A 逐行 + 合并者全文 |
| `SystemUI.h` | 30 | 逐行 | `CrashLog.c` | 372 | 草稿 A 逐行 + 合并者全文 |
| `CrashLog.h` | 63 | 逐行 | `UI_Chinese.h` | 48 | 草稿 B 逐行（GBK 解码） |
| `UI_English.h` | 40 | 逐行 | `UI_Language.h` | 39 | 逐行 |
| `UI_Config.h` | 35 | 逐行 | `UI_build_stamp.h` | 2 | 逐行 |

行数口径说明：`UICore.cpp`(1,244)、`SystemUI.c`(325)、`CrashLog.c`(372)、`CrashLog.h`(63)、`UI_Language.h`(39)、`UI_build_stamp.h`(2) 末行无换行 → 逻辑行=LF+1；`GuiLite.h`(4,313) 以换行结尾。**T2 0 文件**（本批无 T2 任务）。

### 8.2 合并者抽检记录（直接核对，`✔`）
- `UICore.h`：`:21`(disp_buf)、`:34`(malloc w*h)、`:59-62`(draw_point 整行 flush)、`:77-94`(draw_line 端点/负 dx)、`:117`(bmp 多 1 行)、`:175-181`(GBK 下标/单边界)、`:219-222`(buffer[256]+vsprintf)、`:226-233`(0x80 分支/尾字节)、`:402,415-440,426-427,439,444,449`(未初始化 funcKey、title malloc、格式串)、`:469`(width-2)、`:482-520`、`:555-562,576-590,592-596`、`:898-910`、`:911-918,932-963,1041-1058`。
- `UICore.cpp`：`:2`(GBK)、`:42`(include .c)、`:138-179`(SET_LANG 25 项/写配置)、`:236`(除零式)、`:247`(中文独有宏)、`:289-336`(drawPage)、`:343-345`(Suspend 释放)、`:380-441`(keyMsg 前段)、`:499-507`(console 重建)、`:525,546-576`(无界分配/strcat)、`:784,828`(语言切换)、`:840-865`(注释块)、`:903,906`(MATH/Backspace 映射)、`:936-963`(checkFS)、`:964-999`(重复宏)、`:1027,1056-1079`(strcat/memset 512)、`:1096-1139`(UI_Task)、`:1183-1240`(主循环)、`:1227-1237`(900 ms/强制刷新)。
- `SystemUI.c`：`:80-292`(LVGL 注释块)、`:296-300`(800 words/-1 优先级)、`:307-312,314-325`(刷新/挂起恢复)。
- `GuiLite.h`：`:1-2,110,250,320,726,1254,3388,3402,3752,3887,4241,4313`；全仓检索 `GuiLite` 仅本文件（除 `audit/`）。
- 交叉只读佐证：`display_up.c`(:69-93,264-278,306-363,557-560)、`llapi.c`(:279,289-295,447-481,607-617,634)、`vectors.c`(:113-115,195-211)、`stmp_lcdif.c`(:15-25,81,187-259,310-326,367-443,469-515)、`keyboard_up.c`(:10,32-91,98-171)、`sys_llapi.c`(:1-93)、`llapi_code.h`(:36,41)、`Script/sys_ld.script`(:1-5,62-69,104-108)、`fonts/fonts_hzk16s.ld`(计数)、`vgafont.c`(:1,100,296,587；字节计数 4,596)、`System/CMakeLists.txt`(:29-40,50,55,67-74,79-92,94-119)、`System/core/main.c`(:33-47,109-152,159-222)、`System/core/SystemConfig.c`(:50-56,70-132,135-186)、`System/drivers/SystemFs.c`(:100-179)、`System/third_party/freertos/include/SysConf.h`(:12-18,44-45)、`System/third_party/freertos/include/FreeRTOSConfig.h`(:44,51-53,63,68,80,87,91)、`System/kernel/.../tasks.c`(:726-731,926-935)、`memMang.c`(:58-85)、`newlib_stub.c`(:34-75,185-205)、`OSLoader/Config/SystemConfig.h`(:27-32,42-52,88-92,101-104)、`kcasporing_gl.c/.h`(§9 用点)、`ExistOSlogo.h`(:1)。

### 8.3 草稿修正（合并结论）

1. **`GuiLite.h` 行数**：草稿 A 写 4,276 行 → **实测 4,313 行 / 120,705 B（LF 计数，文件以换行结尾）**；批次 T1 总数 7,607 采用的正是 4,313（草稿 B 与看板一致）。
2. **CrashLog “未接通”更正**：System 侧已接通（`debug.h:7-21` 宏 + `main.c:202,206,221` 三个 hook 调用 `crash_handler`）；仅 OSLoader 侧 `PANIC`（`OSLoader/debug.h:11`）未接、读取 API 无调用者。另：任务书建议抽检的 `System/utils/debug.h:11` 是 `ASSERT_FAIL` 宏，`PANIC` 宏在 `:7-8`。
3. **优先级结论**：草稿 A “钳到 4（最高）”正确，但引用应指向 **System 侧** `System/third_party/freertos/include/FreeRTOSConfig.h:52,87`（`MAX_PRIORITIES=5`、`CO_ROUTINE=2`），而非 `OSLoader/Config/FreeRTOSConfig.h`；钳位实现 `tasks.c:926-935` 已核对，无 `configASSERT`。
4. **`char` 符号性**：草稿 B 称 GBK 分支“依赖 char 有符号、默认有符号” → **相反**：ARM EABI 默认 `char` 无符号，当前构建因此可用；`-fsigned-char` 才会破坏 GBK 分支（`UICore.h:226`）。x86 侧编译（如模拟器测试）需显式 `-funsigned-char`。
5. **`SET_LANG` 项数**：草稿 B “24 项” → `UICore.cpp:139-163` 实为 **25 项**；`UI_Language.h:5-39` 亦 25 个全局指针。
6. **控制台框数**：草稿 A “12 个填充框（96 次）” → `draw_box(...,DISPY+8*i, ..., DISPY+8*(i+1), -1, 255)` 含端点，每框 **9 行** → 12×9=108 次行 flush（`UICore.h:934-938`）；整屏共 ≈614 SWI（原 600 为约数）。
7. **page3 数据量**：草稿 A “≈700 KB/次” → 按 6 行×≈24 字×4,096 B + 时间/框 ≈**0.64 MB/次**（若文案更长可到 0.7 MB，量级一致，统一标估算）。
8. **GBK 缺页表述**：草稿 B “每条中文文案的每个字形都可能触发缺页” → 精确为 **32 字形/1 KB 页**（HZK 8,178 字形/261,696 B），仅跨页时缺页；HZK 共 256 页 > VROM 缓存 160 页。
9. **草稿 B “GuiLite 4,313 行/120,705 B” 与 “零 include/零编译”**：✔ 复核成立。
10. **新发现（草稿均未列）**：① SimpShell `\b` 无符号下溢越界写 + 退格/MATH 映射错（C5）；② CrashLog 初始化时序与基线 “13” 错误可解释（C12）；③ 主窗口标题在语言加载前快照（C15）；④ 指示符 2,064 像素逐点写（P7）；⑤ VRAM 40 页缓存 vs 帧缓冲 32 页（P4）；⑥ 每次开机/恢复写 flash 配置（W3）；⑦ 构建未落实 `-fno-exceptions/-fno-rtti`（M6）；⑧ `draw_point` 确实无调用点（M8，全仓检索 System/OSLoader 非黑名单）。

---

## 9. 与基线及批次 2/3/5 的衔接

- **基线（`00-baseline.md`）**：本批资源数值与基线兼容——帧缓冲 32,512 B 在基线 vmRAM 剩余 ≈166,892 B 堆空间内（§5.1，单块最大动态分配）；CrashLog 5,000 B 约占 `sys.elf bss 28,960 B` 的 17%（推算）；基线 S2 的 “Failed to create crash directory: 13” 已由 C12 解释（**待构建日志复核**）；EMU-PROFILE 的 `SVC-HIST/lcdif/dma` 可用作 P5/P6 的实测入口（§7.1）。
- **批次 1（osloader-core.md）**：SWI 快/慢分段与第 5 参 `[sp]` 契约（`llapi.c:205,464`；`vectors.c:195-210`）为本批 flush 链路前提；`vmMgr_checkAddressValid` 对 <512 KiB 无条件放行（§5-C4）使 C1 的“NULL 帧缓冲裸 flush”可穿透；VROM/VRAM 双 LRU 与“首次写=双缺页”（§5-P4）是 P4/P8 估算依据；`g_page_vrom_fault_cnt/g_page_vram_fault_cnt` 与 `zram_info` 是 A/B 观测点。
- **批次 2（osloader-drivers.md，若已生成）**：需其确认 ①显示 SWI 契约的 5 参/栈约定与本文一致；②`portDispFlushAreaBuf` 的 x/3、y+8、逐行 DMA 与 spin 代价（§6-1/§6-3）；③`DisplayOpaQueue` 深 4 + LLAPI 深 8 的背压行为与 `fin` 栈指针；④LCDIF 窗口/字库 VROM 缺页的实测计数。**待其产出后合并核对**。
- **批次 3（system-kernel.md，若已生成）**：需其复核 ①System 侧 FreeRTOS 配置（tick 100 Hz、MAX_PRIORITIES 5、`configCHECK_FOR_STACK_OVERFLOW=0`）与 UI 栈 3,200 B 水位；②newlib heap 经 `_sbrk` 上界 `RAM_BASE+OnChipMemorySize`（`newlib_stub.c:34-75`）与链接脚本 `vmRAM 200K`（`sys_ld.script:3`）不一致 → 堆越过 200 K 依赖 VM 缺页，容量/超订需批次 3 复核；③双 FreeRTOS 实例（loader 调度器 + guest 调度器）下 UI 任务与 LLAPI_Task 的挂起/恢复交叉（C1）。
- **批次 5（kcasporing_gl.c 绘制胶水）验证点**：
  1. `khicas_1bpp=1` 默认（`kcasporing_gl.c:51`）、`SCALE_ENABLE=0`（`:37`）→ `vGL_FlushVScreen` 走 **逐行 127 次 `ll_disp_put_area`**，且每行用**栈上 `char tab[256]`** 作数据源（`:55-78`）→ 异步队列在函数返回后读栈（同 C1 类 UAF/撕裂），必须核对。
  2. 1bpp 屏缓冲 `pvPortMalloc(127*256/8=4,064 B)`（`:414`）、`virtual_screen=pvPortMalloc(32,512 B)`（`:420`）与 UI 帧缓冲生命周期互斥（UI 已 Suspend/释放，`main.c:119-129`）；`:27` 的初始值 `0x02000000` 是否在 `vGL_Initialize` 前被使用待查。
  3. 整屏单次 flush 路径 `:99`（scale，未启用）/`:101`（`virtual_screen` rows 1..126 = 32,256 B）在 33 KiB 面积上限内（`llapi.c:473-476`），但 `y1=VIR_LCD_PIX_H-1=126`；确认行 0 不刷的语义。
  4. `orp_Ascii_6x12`(1,140 B) 在 `:168` 使用、`VGA_Ascii_7x14` 定义于 `:764`；字体表与 UI 侧 `vgafont.c` 共享（同 `.rodata`/VROM 页），需核对缺页影响（P8）。
  5. `khicas_stub.cpp:113 ll_disp_set_indicator` 与 UI 的 `refreshIndicator`（`UICore.cpp:351-378`）共享同一指示符状态位，恢复后 `SystemUIResume→ll_disp_set_indicator(0,-1)`（`SystemUI.c:323`）会清空。
  6. KhiCAS 任务优先级 2、栈 24 KiB（`main.c:132`；`SysConf.h:45`）→ 其绘制期间的慢速 SWI 与 UI 恢复时序（C1/§2.5）需联合验证。

---

**状态**：批次 4 T1 覆盖 **12/12 文件、7,607/7,607 行（100%）**，T2 0/0；合并抽检关键行号 >40 处；两处结构性结论（GuiLite 死代码、帧缓冲 32,512 B/渲染放大）已按源码复核。阶段 1 累计：待批次 2/3/5/6 结束后统一进入阶段 2。
