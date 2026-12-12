# PR 代码评审报告（build-125-opt 23 个固件 commit）

- 评审对象：`build-125-opt` HEAD **`8fac7d5`**（62 commits ahead `af62335`），其中 **23 个有效固件 commit**（PR 语义范围；`8ded3af`→`9281348` 的 OP-010 试验/回退净零，不计入）。
- 评审方式：4 个独立只读子智能体按模块分片审阅 + 主控逐条复核（全部只读源码，未构建、未跑模拟器/真机）。
- 评审基准：`audit/07-pr-build-125-opt.md` §6 的 5 条评审要点；行号均对 HEAD `8fac7d5` 核实。
- 结论速览：**不阻塞 PR 方向的架构问题 0 条**；发现 **P1 ×4、P2 ×13、P3 ×15**。
  - P1 全部为小改动可修（2 条是 OP-032 批处理引入的显示回归、1 条 OP-008b 的 UI 崩溃路径、1 条 OP-001 读错误上报在 TinyUSB 0.7.0 上未闭环）。
  - 建议：**先修 R1/R2/R3 三批 P1（预计 3 个 `opt/op-*`，每个 1 固件 commit），再推送 PR**；R4/R5 可与 PR review 并行。

> 核实标记：**[主控已核]** = 主控已读当前源码逐行确认；**[静态一致]** = 子智能体证据自洽、主控抽查未否定；**[待真机]** = 需硬件/模拟器动态验证才能定级。

---

## 1. 评审范围（按 commit 分组）

| 组 | commit（OP） | 评审人 |
|---|---|---|
| A | `fca3aa2`(001 MSC 边界)、`63caa01`(002 MTD 重试)、`95f8133`(003 GPMI psense)、`8220f95`(004 panic 字面量)、`4d75862`(005a 慢速 SWI)、`84c93da`(006 缺页出口)、`ff9408e`(006b 计数)、`8884ab5`(cleanup) | review-a |
| B | `aa80359`(010b ZRAM 事务化)、`c2b2af6`(007 msc offset)、`1054438`(007 binBuf 私有区) | review-b |
| C | `b82ba80`/`5eb5ecc`(008 UI 边界)、`86da719`/`c0bb0bd`(009 显示生命周期)、`8a181fe`(009c 挂起闸门)、`235576b`(009d 恢复重绘)、`8865f62`(009e 键/退出观测) | review-c |
| D | `d915de5`(032 guest 脏行)、`e1de985`(032 loader 计数/指示器)、`99eff8e`/`69ad475`/`c468c62`(039 可观测性) | review-d |

---

## 2. P1（建议合并 PR 前修复）

### P1-1 读方向错误上报在 TinyUSB 0.7.0 上不产生 CSW failed，BOT 会话会卡死 **[主控已核]**
- 引入：OP-001（`fca3aa2`）。位置：`OSLoader/msc_disk.c:291`（零长度读返回 -1）、`:351-352`（SYS_DATA 读失败返回 -1）、`:354-355`（RAW_FLASH 读失败）。
- 契约：`OSLoader/Component3rd/tinyusb/class/msc/msc_device.c:663-671` 读失败分支只设 CSW failed/sense 并 `usbd_edpt_stall`，**不把 `p_msc->stage` 置为 `MSC_STAGE_STATUS`**；而写失败分支 `:517-525` 明确置 STATUS。CSW 仅在 `:617-635` 的 `stage == MSC_STAGE_STATUS` 时发出。
- 后果：主机看到的是 IN 端点 STALL/设备失联，而不是一次 CSW failed；`msc_device.c:202-205` 的 `MSC_REQ_RESET` 是 TODO，CLEAR_FEATURE 也不重排 CBW ⇒ 读错误后需重新枚举。**写方向闭环、读方向未闭环**，与 OP-001 的目标不符。
- 触发：NAND/ECC 读失败（含 OP-002 超时转坏块）、SYS_DATA 零长度 READ10。
- 修法（推荐二选一）：
  1. **应用侧保守修**：`msc_disk.c` 读失败时 `memset(buffer,0xFF,bufsize)` 后返回请求长度（保持总线存活）+ 失败计数与串口日志；零长度读返回 0 而非 -1。
  2. **TinyUSB 本地补丁**：读失败分支置 `p_msc->stage = MSC_STAGE_STATUS;` 并去掉 STALL（或保留 STALL 但在 stage 迁移后由 `:620-626` 走 stalled 等待路径）。此方案需真机验证 BOT Reset Recovery 行为。
- 置信度：代码路径高；主机最终表现**待真机**。

### P1-2 `refreshDir()` 失败路径不复位 `*filesCount`，随后 `drawPage()` 解引用 NULL **[主控已核]**
- 引入：OP-008b（`8865f62`）。位置：`System/graphics/UICore.cpp:1122-1172`（失败分支 1135/1170），崩溃点 `:341-346`。
- 机制：`refreshDir()` 先 free 并置 NULL `dirItemNames/dirItemInfos`；若 `f_opendir`/`f_readdir` 失败则直接返回，**`*filesCount/*pageNow/*selectedItem` 保持旧值**。调用点紧随 `drawPage(curPage)`（`:547/:569/:652/:697/:712/:801`）；case 2 在 `:344-345` 用 `*filesCount>0` 索引 `dirItemInfos/dirItemNames` → NULL 解引用 → UI 任务 HardFault，`pUITask` 无人重建，UI 永挂。
- 触发：删除正在浏览的目录、刷新时 SD 卡拔出、FAT 错误等。
- 修法：失败分支统一 `*filesCount=0; *pageNow=1; *pageAll=0; *selectedItem=1;` 并 `drawPage`；另在 case 2 开头加 `if (dirItemNames==NULL || dirItemInfos==NULL) return;` 防御。

### P1-3 `UI_Msgbox::show()` 忙等期间无 flush，删除确认框不可见 **[主控已核]**
- 引入：OP-032（`d915de5`）。位置：`System/graphics/UICore.h:696-725`（`show()` 忙等 `ll_vm_check_key`，无 `vTaskDelay`/flush）；调用点 `UICore.cpp:546-549`；唯一周期 flush 在 `UICore.cpp:1351`（`UI_keyScanner` 循环末），`show()` 阻塞了整个 UI 循环；`msgbox->refresh()` 只在 `drawPage`/`pageUpdate` 内（`:309-310`、`:359-360`）。
- 后果：批处理后对话框只写进缓冲，用户按键前屏幕看不到框（破坏性删除操作只能盲按）。
- 修法：`show()` 轮询体内 `disp->flush_dirty(); vTaskDelay(pdMS_TO_TICKS(20));`；进入前先 `refresh(); flush_dirty();`。建议 EMU-03 增加“文件管理器按 F5 → 截屏含确认框”用例。

### P1-4 SHIFT+ON 停机画面在批处理下不显示即断电 **[主控已核]**
- 引入：OP-032。位置：`System/graphics/UICore.cpp:445-463`：`draw_box/draw_bmp/draw_printf("Shutting down")` 后 `vTaskDelay(500)` → `ll_power_off()`×3，**中间无 `flush_dirty()`**。
- 修法：绘制后立即 `uidisp->flush_dirty();` 再延时断电（或统一在 `ll_power_off` 前收尾）。

---

## 3. P2（不阻塞 PR，但建议同批或紧随修复）

| # | 标题 | 位置 | 结论 / 修法 | 核实 |
|---|---|---|---|---|
| P2-1 | 等待/屏障超时后仍 `releaseBuffer` → Display 任务读已释放缓冲（UAF 窗口）+ 陈旧通知串台 | `display_up.c:64-68`、`:141-160`；`llapi.c:523`、`:528-530`；`SystemUI.c:316-321`；`UICore.h:140-148` | `block=true` flush 等 1 s、`DisplayBeginSuspend` 等 500 ms，失败仅 INFO；`SystemUISuspend()` 仍 `UI_Suspend()`→`vPortFree(disp_buf)`，队列中 `DISPOPA_FLUSH_AREA` 的 `pars[4]` 仍指向该缓冲。修法：屏障失败→中止 suspend 并恢复 UI 任务；`DisplayFlushArea` 返回失败状态；等待超时的 op 在 Display 任务侧丢弃且不读缓冲 | **[主控已核]** |
| P2-2 | `restoreBuffer()` 分配失败静默降级为“永不刷新”，无 emergency 保底 | `UICore.h:150-158`、`:161-169`、`:81-133` | KhiCAS 退出恢复时 32 KiB 连续分配失败→`disp_buf=NULL`，`mark_rows/flush_dirty/invalidateAll` 全早退，屏幕永久停在最后帧且无日志。修法：失败回退 `emergencyBuffer()` + 降级标志 + 宏日志 | **[静态一致]** |
| P2-3 | OP-009d 恢复时先刷全 0xFF 产生 0.1–1 s 白屏/闪烁 | `UICore.h:161-169`；`SystemUI.c:309-313`、`:323-328`；`UICore.cpp:1339-1352` | `invalidateAll()` 置 128 行全脏→恢复后首轮 `flush_dirty()` 把 0xFF 缓冲推屏，真正重绘要等 `UIForceRefresh`（100 ms + 最坏 900 ms）。修法：恢复时先重绘后刷（把 `UIForceRefresh` 置位提前到 `vTaskResume` 前，或 `invalidateAll` 只清脏不置全脏 + 首轮强制重绘优先） | **[主控已核]** |
| P2-4 | OP-010 新增 FSR 8/9/10 未映射，panic 面板一律 `[???]` | `vmMgr.c:191-217`（switch 仅 1–7 + default）、`vmMgr.h:31-33`、`vmMgr.c:887-905` | D3/D5「每个出口有可见决策」未落地。修法：switch 增加 8/9/10 三行文案 | **[主控已核]** |
| P2-5 | `g_vm_in_pagefault` 是 bool，队满丢弃时提前清标志 | `vectors.c:300-306`、`:339-344` | 队列仍有待处理 fault 时即放行 LLIRQ → 与缺页处理并发。修法：改 `g_pagefault_pending` 计数（ISR++/完成--，LLIRQ 等 0） | **[主控已核]** |
| P2-6 | OP-002 残余：驱动内无界自旋使 2 s 重试上限失效 | `mtd_up.c:148-192`；`stmp_gpmi.c:977-982`、`:1021-1035` | 超时判定在 `portMTDxxx()` 返回后才执行；驱动内 `SEMA/ECC_FIN/probe[16]/AHB_BYTES` 自旋无界；重试回跳 `:981` 时若 SEMA 仍 1/ECC_FIN 仍 false 会永久自旋。修法：重试前 `GPMI_ResetDMAChannel()` 并检查通道状态，忙则直接失败上报 | **[主控已核]** |
| P2-7 | SYS_DATA 未校验 host LBA，`FLASH_FTL_DATA_SECTOR+lba` 可 32 位回绕读写 FTL 保留区 | `msc_disk.c:351`、`:458`；`FTL_up.c:330`、`:355` | `lba≥0xFFFFF000` 时回绕成小扇区，绕过 `sector+num>max_ftl_pages`（本身也可被回绕绕过）。EDB 路径已精确限界，SYS_DATA 没有。修法：进入 FTL 前 `lba < FTL_GetSectorCount()-FLASH_FTL_DATA_SECTOR`，FTL 边界改减法形式 | **[主控已核]** |
| P2-8 | KhiCAS 1bpp 脏位图跨任务无同步（置位 vs 取样+清零） | `kcasporing_gl.c:73-79`、`:105-146`、`:183` | Xcas 任务 `|=` 与 flush 任务读取后明文清 0 存在丢失窗口；展开 `screen_1bpp` 与绘图并发可单行撕裂。修法：置位与「取样+清位」放入 `vTaskEnterCritical`；展开用行快照或同样保护 | **[主控已核]** |
| P2-9 | 指示器逐行 `0x2C` 依赖未验证的面板假设，且 golden crop 不覆盖指示器区 | `stmp_lcdif.c:395-446`；`emu03` crop `22,190,553,409` | 旧实现一次 `0x2C` 后连续写，新实现每行重发 `0x2C`（依赖“不重置地址计数器”）；设计文档 V1 已把该假设列为未验证。修法：真机抓屏确认，或改回“一次 `0x2C` 连续 `DAT8`”/逐行重设 `0x2B` | **[待真机]** |
| P2-10 | KhiCAS `ktimer_start`/`intBit` 未随会话复位 | `kcasporing_gl.c:66-70`；`khicas_stub.cpp:1034`、`:1076`、`:1084-1087` | `vGL_keyStateReset()` 只清 `keyStatus/rshift`；`ktimer_start` 保持 true 而上一会话 `kcas_timer` 已自删 → 第二次进入 `SetTimer` 回调永久失效（闪烁/定时逻辑缺失）。修法：复位 `ktimer_start=false` 并清 `ktimer`；`intBit` 一并复位 | **[主控已核]** |
| P2-11 | `ui_path_append()` 静默截断，超长路径可能“截成”另一条真实路径后被删除 | `UICore.cpp:78-88`、`:553`、`:562`、`:1174-1180` | `UI_PATH_MAX=2048`，每级 ≤255 B，约 8 层可达；`KEY_F5` 直接用截断路径执行删除。修法：返回 `bool` 并向上传播失败，无效路径拒绝删除 | **[主控已核]** |
| P2-12 | `UI_OOM` 在任意任务上下文 flush 共享显示状态 | `UICore.cpp:210-222`；`main.c:271-276` | malloc 失败钩子可能在任意任务/`uidisp` 未创建/正在绘制时触发；新增的首次 `flush_dirty` 是 OP-032 新并发面。修法：只置标志+存救援文本，由 UI 任务安全点执行 | **[静态一致]** |
| P2-13 | SHIFT+ON 退出依赖 `XcasExitCb` 非空且不阻塞，失败无兜底 | `khicas_stub.cpp:352-386`；`main.c:173-183` | `XcasExitCb` 为 NULL 或阻塞时 `SystemUIResume()` 执行不到，UI 永挂；`main.c` 兜底只在 `testcpp()` 正常返回时生效。修法：`khicasTask` 保证恢复；NULL 时打印错误并直接恢复+删任务；延时等待改为可超时轮询 | **[静态一致]** |

---

## 4. P3（登记，随后续迭代处理）

| # | 标题 | 位置 | 要点 | 核实 |
|---|---|---|---|---|
| P3-1 | 慢速 SWI 队列高水位少 1 | `llapi.c:323-329` | `xQueueReceive` 之后采样，队列满 8 只报 7；建议接收前采样或 +1 | 已核 |
| P3-2 | `Key Stats Ovf` 永不递增 | `keyboard_up.c:118-135` | `xQueueSend(...,portMAX_DELAY)` 仅在句柄 NULL 失败；改 `0`/短超时才能检测溢出 | [静态一致] |
| P3-3 | OP-010 的 -6 分支无产生者、-5 在本仓 minilzo 下不可达、-2 在溢出开时不可达 | `vmMgr.c:447`、`:900-905`、`:923-926`；`minilzo.c` | load 侧 FTL 失败直接 `pagefault_fail` 而不返回 -6；`lzo1x_1_compress` 恒 LZO_E_OK。修法：load 侧改返回 -6 统一收口，或删分支并注记 | 已核 |
| P3-4 | `ZRAM_SWAP_SECTOR_BASE` 与真实写入起点不同源 | `SystemConfig.h:155-158`；`vmMgr.c:1206` | 宏仅用于 `#error`；实际 `mapList_AddPartitionMap(MAP_PART_FTL,...,PartStartSector=0,...)` 硬编码 0，改任一处断言都不触发 | 已核 |
| P3-5 | 电池页压缩率仍恒除 16，与任务页口径不一致 | `start.c:1011-1018` vs `:150-157` | 前 16 次写回内被未初始化样本拉低（瞬态、纯显示） | 已核 |
| P3-6 | `g_mem_cr_samples` extern 在 `#if OP039_ENABLE` 内、使用点无保护 | `start.c:87-101`、`:152` | `OP039_ENABLE=0` 时 start.c 编译失败（当前恒 1，不触发） | 已核 |
| P3-7 | `HeapMin` 初值 0xFFFFFFFF 可能打印假值 | `memMang.c:58-81` | 仅成功 malloc 后更新；长时间无分配会显示 ≈4 GB | [静态一致] |
| P3-8 | `IRQMax` 出队后采样，恒比真实峰值低 1 | `llapi.c:229-236` | 与 `g_llapi_queue_max` 口径一致，但字段名误导 | 已核 |
| P3-9 | `draw_bmp`/GBK 字多置脏 1 行 | `UICore.h:229`、`:329` | 画 h 行置脏 h+1 行，纯带宽浪费 | [静态一致] |
| P3-10 | `setBatch(false)` 兜底无调用者，兼容分支未被执行 | `UICore.h:39-78` | 语义正确，但 OP-032 兼容路径从未测试 | [静态一致] |
| P3-11 | Flush 计数为“尝试量”、`g_flush_bytes` 32 位可回绕 | `llapi.c:514-519`；`display_up.c:128-162` | 校验后即累加，随后仍可能被 suspended/队满丢弃；全宽 32,512 B/次 ⇒ ≈13 万次回绕 | [静态一致] |
| P3-12 | 设计文档 Display 任务栈常数错误（400 words vs 实际 260） | `FreeRTOSConfig.h:66`；`03-design-OP-032.md` | 86 B `rowbuf` 实际仍安全，但复核依据失真 | 已核 |
| P3-13 | `op039_stack_fill` 无条件恢复 IRQ 状态 | `main.c:69` | 忽略调用前中断状态；当前调用点 IRQ 本开，无影响 | [静态一致] |
| P3-14 | KEY_F5 分配失败分支清理不彻底/全局指针未置 NULL | `UICore.cpp:572-660` | OOM 后悬挂全局可能二次 free/UAF | [静态一致] |
| P3-15 | `Evt/Capt` 语义：计数在发送前，差值反映“等待中”而非丢失 | `keyboard_up.c`、`start.c:1009` | 与 P3-2 同源，排障时易误读 | [静态一致] |

---

## 5. 已核对无问题（明确结论，供 PR reviewer 参考）

1. **缓冲上限一致性**：全宽行带最大 `127×256 = 32,512 B < 33×1024 = 33,792 B`（`llapi.c:510`）；`drawf` 指针与 `bufSize` 口径一致；KhiCAS `virtual_screen` 同尺寸。
2. **脏行位图/段合并**：`dirty_mask[4]`=128 位 ≥127 行；`mark_rows` 早退与 `y1` 截断正确；间隙≤2 合并只多刷不漏；>4 段并集正确；旧 `disp_buf[127*256]` OOB 读已被消除。
3. **flush 调用点覆盖**：每轮（`:1351`）、`UI_Suspend`（`:370`）、`releaseBuffer`（`:142`）、OOM（`:211/:221`）、`UI_Refrush`（`:366`）、`checkFS` 阻塞轮询（`:1028/:1037`）；KhiCAS 退出经 `SystemUISuspend` 先挂起 UI 任务再 `UI_Suspend`，无并发。
4. **等待器语义翻转安全**：`driverWaitTrueF/FalseF` 全仓仅 `stmp_lcdif.c` 调用且全部忽略返回值；超时常量未改。
5. **ZRAM 槽位/TLSF 对齐**：`~3u` + `ZRAM[] aligned(4)` 在“TLSF 仅 word 对齐”前提下自洽；所有 tlsf 返回指针低 2 位恒 0；槽值只可能 0/1/`ptr`/`ptr|2`，load 三分支完整。
6. **事务化写回**：新值落盘成功后才释放旧块；`tlsf_realloc` 扩容失败不释放旧块；槽位只在成功后写；溢出路径 FTL 写成功后才 `tlsf_free`；2 KB RMW 单写者，掉电后槽表每次启动 memset ⇒ 半扇区残留永不被读。
7. **OP-007 布局**：`binBufStorage 0x1783c+0x8000`、`ZRAM 0x34ddc+0x17000`、`CachePageTotal 0x4c000+0x2a000`、`_mscd_buf 0x214f8+0x800` 两两不重叠；`ZRAM_SIZE=94208`、槽表 276 项与上界一致；USB DMA 只写 `_mscd_buf`，`binBuf` 为 NAND 写 DMA 源。
8. **MSC EDB cluster3**：`offset=xferred_len%512` 语义与 TinyUSB 一致；拒 `offset≥512`、`off≥32768`，短读/短写返回正确；`_Static_assert` 锁住 32 KiB 几何。
9. **OP-003**：写/擦失败分支链索引（`chains_write[10]`/`chains_erase[8]`）正确，原 `chains_read[8]` 比较永不成立的问题已修。
10. **OP-004**：`msg[24]` 边界与 `x=240-8(n+1)≥56` 正确，多 TU `VM_Unconscious` 签名一致。
11. **OP-005a**：`*pRet=(uint32_t)-1` 与慢 SWI 返回机制一致；SWI 内 `xQueueSendFromISR` 合法。
12. **OP-006**：生效配置下各出口（DFLPT/RAWFLASH/FTL/WR_RDONLY/未知）均正确 resume+end 或 `pagefault_fail`；`g_vm_in_pagefault` 已 volatile；DAB/PAB `SwitchContext` 已初始化。
13. **OP-008**：标题缓冲 `strlen+1`、GBK 双字节范围、`vsnprintf` 截断 + 半 GBK 丢弃、`FF_LFN_BUF=255`→`UI_DIR_NAME_MAX=256` 均正确。
14. **OP-009d**：`restoreBuffer` 的 `memset(0xff)` 与整屏 32 KiB < 33 KiB 一致；`invalidateAll` 覆盖 128 位完整。
15. **OP-039/.sys_stack**：`.sys_stack` 填充仅由 `vTask1`（自有堆栈）调用，填 `[SYSTEM_STACK-0x1000, SYSTEM_STACK)` 与 SVC/IRQ 栈划分一致，单核关中断期间无并发；`OP039_ENABLE=0` 体积已逐字节对照基线。
16. **OP-010b 布局/对齐**：见 5/6；A/B/C 注入证据（`Access Invalid` 复现/消失、`SwpOut/SwpIn/Raw/RFail`）已归档。

---

## 6. 建议修复批次（可开工）

| 批次 | 范围 | 内容 | 门禁 |
|---|---|---|---|
| **R1 显示批处理回归**（P1 全部） | OP-032 后续 | P1-3 Msgbox flush、P1-4 停机画面 flush；顺带 P2-3 白闪顺序（先重绘后刷） | clean build 0/9；EMU-02；EMU-03 golden（crop `22,190,553,409`）+ 新增“F5 确认框可见/停机画面可见”截图用例；TEMP 0 |
| **R2 读错误上报闭环**（P1-1 + P2-7） | OP-001 后续 | `msc_disk.c` 读失败保守修（填充+短读返回+计数）或 TinyUSB 2 行 stage 补丁（需真机）；SYS_DATA LBA 限界 + FTL 减法边界 | clean build；EMU-02；真机 USB 注入（V4/V5） |
| **R3 UI 崩溃路径**（P1-2） | OP-008b 后续 | `refreshDir()` 失败统一复位 + `drawPage` 防御式早退 | **✅ 已完成 2026-12-11**（`7892e7b`）：clean build 0/9；EMU-02 `op009f-r3-final6` PASS；EMU-03 `op009f-r3-golden3` 两帧 0.0000；强制 `f_opendir` 失败注入 `tempA`/`tempB` 两轮 PASS；真机 V-a/V-b/V-c 待验（`03-design-OP-009g.md` §7） |
| **R4 显示生命周期加固**（P2-1/2/9） | OP-009 后续 | 屏障失败中止 suspend；`restoreBuffer` 失败 emergency；等待超时 op 丢弃；指示器 `0x2C` 真机确认 | **✅ 已完成 2026-12-11**（`617d17a`，8 文件 **+64/−14**）：clean build 0/9；EMU-02 `op009h-r4-final2` PASS；EMU-03 `op009h-r4-golden2` 两帧 0.0000；C4-b `op009h-r4-c4b2` PASS（恢复 0.001462、`Abandon:0`）；TEMP E-07 屏障中止（恢复 0.000206）/ E-08 emergency（恢复 0.0188、无冻屏）均 PASS；P2-9 与真机 V-a/V-b/V-c/V-d、loader 余量 D-28 待验（`03-design-OP-009h.md` §7） |
| **R5 观测/语义清理**（其余 P2/P3） | 多 OP 后续 | FSR 8/9/10 文案、pagefault 计数、KhiCAS 临界区与 `ktimer_start` 复位、`ui_path_append` 返回 bool、ZRAM 宏同源、压缩率口径、OP039 guard、队列采样 +1、Key Ovf 非阻塞、文档常数 | **R5a 已完成 2026-12-11**（`753d268`，7 文件 **+80/−30**）：P2-4 FSR 文案、P2-5 `g_pagefault_pending` 计数、P2-7 SYS_DATA LBA 限界 + FTL 回绕安全判界、P2-8 脏位图临界区、P2-10 `ktimer_start`/`intBit` 复位、P3-1/P3-8 采样 +1；clean build 0/9；EMU-02 `op009i-r5a-final1` / EMU-03 `op009i-r5a-golden1` / C4-b `op009i-r5a-c4b1` 均 PASS。**R5b 已完成 2026-12-11**（`b334e0f`，7 文件 **+110/−64**）：P2-6 28 处 GPMI 自旋加 500 ms 上限 + 重试前通道复位（`GPMIWaitTO` 观测）、P2-11 `ui_path_append` 返回 bool + F5 拒删、P2-12 `UI_OOM` 只置标志 + UI 任务安全点渲染、P2-13 `XcasExitCb==NULL` 兜底恢复 UI、P3-2 键队列非阻塞、P3-9 脏行 −1；clean build 0/9；EMU-02 `op009j-r5b-final2` / EMU-03 `op009j-r5b-golden2` / C4-b `op009j-r5b-c4b4`（恢复 0.001462）均 PASS；残留真机 D-14/D-19/D-20/D-21/D-29 |

**PR 判断**：R1–R3 是 PR 前应修项（P1 全部 + 1 条 P2 顺带）；R2 的 TinyUSB 方案与 P2-9 需真机，可作为 PR 描述中的「已知限制」或随真机验证补齐。按当前 62 commits 的规模，**不建议在修 P1 前推送 PR**，避免评审轮次浪费在已知回归上。**R3 已于 2026-12-11 完成（`7892e7b`，见 `03-design-OP-009g.md`）。****R4 亦于 2026-12-11 完成（`617d17a`，见 `03-design-OP-009h.md`）；R1–R4 已全部完成；**R5a 已于 2026-12-11 完成（`753d268`，见 `03-design-OP-009i.md`）。****R5b 亦于 2026-12-11 完成（`b334e0f`，见 `03-design-OP-009j.md`）；R1–R5 修复批次全部完成，剩余为真机/EMU 补做项（`09-device-pending.md`）。**离线批首个 OP-025（构建期硬约束）亦于 2026-12-11 完成（`9aac045`，见 `03-design-OP-025.md` §8）：C++ 目标构建期强制 `-fno-exceptions/-fno-rtti`、去未引用 `-lrdimon`，`sys` −692 B。****OP-028（SB 打包产物门禁）亦于 2026-12-11 完成（`e352266`，见 `03-design-OP-028.md` §9）：`elftosb` 写失败传播退出码、`fclose` 失败判错、构建期 `verify_sb.cmake` 校验 SB 签名/版本/`image_size`/section 边界，Windows 与 Unix 构建同门禁。****OP-038（可复现构建与 CI 门禁）亦于 2026-12-11 完成（`70c5e67`/`9473519`，见 `03-design-OP-038.md` §9）：`SOURCE_DATE_EPOCH` 消除 sys 时间戳非确定性、sbtools 时间戳/随机填充可复现、CI 加 PR 触发+工具链断言+sys/rom 复现门禁。****OP-027（链接契约与引导镜像头校验）亦于 2026-12-11 完成（`3f5b14b`，见 `03-design-OP-027.md` §8）：头校验 `&&`→`||`（半损坏镜像 A/B：legacy 放行、fixed 拒绝并显示 `No System Installed`）、链接脚本通配 + 显式 unwind 表 + 10 条链接期 ASSERT，`sys` −111,228 B、`rom.bin` −712 B 且 RAM 布局逐字节不变。****OP-037（System `--gc-sections`）亦于 2026-12-11 完成（`9b55ed5`，见 `03-design-OP-037.md` §8）：sys 链接 GC + `-ffunction-sections -fdata-sections`、`.sysinfo`/`.init` KEEP 修正，`sys` −510,492 B（−9.88%）、RAM 起点不变且堆余量 +1,600 B，EMU-02/EMU-03/C4-b 三门禁 PASS。****OP-026（堆口径统一与链接期内存契约）亦于 2026-12-11 完成（`fbb2435`，见 `03-design-OP-026.md` §8）：`include/MemLayout.h` 作为 guest/loader RAM 边界单一来源、9 条编译期 + 3 条链接期断言、guest 堆上界 clamp（`_sbrk` 不再信任 loader 上报值），`sys` +184 B、loader 逐字节不变，EMU-02/EMU-03/C4-b 三门禁 PASS。****OP-042（契约边角统一）亦于 2026-12-11 完成（`aeca819`，见 `03-design-OP-042.md` §8）：`VROMLoader` 三缺陷修复（预加载失败传播/摘链/页对齐+返回值）、`LL_SWI_PWR_RESET/HIBERNATE` 显式忽略不再弹 SVC、`basic_api` VRAM 边界与裁剪统一（含 `fill_rect` unsigned 下溢越界写、`set_pixel` 128 行越界、`api_get_key` 忙等），`sys` +216 B、loader 逐字节不变，EMU-02/EMU-03/C4-b 三门禁 PASS。****OP-040（死代码与影子框架清理）亦于 2026-12-11 完成（`ad22dbe`，见 `03-design-OP-040.md` §8）：删除 `GuiLite.h`（4,313 行）、`UICore.h` 两处 `#if 0`（369 行）、`SystemUI.c` LVGL 注释（213 行）、死 `System/KLib/CMakeLists.txt`（142 行），共 **−5,037 行**；固定 `SOURCE_DATE_EPOCH` 构建改前/改后逐字节一致、默认 `sys` 0 B 变化，EMU-02/EMU-03/C4-b 三门禁 PASS。****OP-041（编码治理）已于 2026-12-11 完成并合并（`f27c55f`）：源码统一 UTF-8 + `sys.elf` 目标级成对 `-finput-charset=UTF-8 -fexec-charset=GBK` + 新增 `Script/check_encoding.py` 门禁与 CI；固定 SDE 构建镜像逐字节不变，EMU-02/EMU-03 双门禁 PASS（见 §21）。****OP-043（头文件自洽与键码单一来源）已于 2026-12-11 完成并合并（`4b35284`）：`include/KeyCodes.h` 统一 guest/HAL 三份键码枚举，`__KEYBOARD_H__` 与 `Libs/src/khicas/keyboard.h` 的守卫冲突改名 `__SYSTEM_KEYBOARD_H__`，`keyboard_gii39.h` 改为转发壳，`UICore.h`/`UI_Config.h` 补齐自包含 include；固定 SDE 构建 `sys` 逐字节不变，EMU-02/EMU-03 双门禁 PASS（见 §22）。****OP-012（swap/数据区边界约束）已于 2026-12-11 完成并合并（`336357f`）：swap 溢出区上界量纲统一为 2 KB 扇区口径 + 2 条静态断言、swap 写/回读越界 fail-fast、LLAPI flash 页 READ/WRITE/TRIM/PAGE_NUM 上界与回绕校验、MSC SYS_DATA 容量负值 clamp；`sys` 逐字节不变、loader `rom.bin` +128 B，EMU-02/EMU-03 双门禁 PASS（见 §23）。******OP-044（EMU 验证链固化）已于 2026-12-11 完成并合并（`256259a`/`f640c03`）：EMU-01/02/03 链固化进 `verification/`（`emugii_gate.py`/`emu03_visual.py`/`emulator-lock.json`/golden+manifest/本地修改 patch/README），路径可移植、fixture 硬锁、fail-closed 退出码；仓内脚本 EMU-02 PASS（image sha 与仓外一致）、EMU-03 两帧 0.0000、负向测试 exit 2（见 §24）。****OP-031（宿主工具加固）已于 2026-12-11 完成并合并（`d6ac783`）：`tools/sys_signer/main.c` 与 `tools/sbtools/{sb,elf,sb1}.c` 对不可信镜像做边界加固（头长度、32 位回绕、section 表与范围、SB1 命令、ELF 索引/名称、路径与 `%1023s`、I/O 检查、`real_key` 清零）；SB 合成语料 27 例改前 5 例崩溃→改后 0、sysigner 10 例改前 2→0，而固件 `sys`/`rom.bin` 逐字节不变（见 §25）。******OP-018（文件系统就绪契约统一）已于 2026-12-11 完成并合并（`1af24a8`）：`SystemFSInit` 幂等化 + `SystemFSFormat`（mkfs 后 remount）、`crash_log_init` 增加就绪门且失败不再置 initialized、`config_init` 不再提前 `config_load`、UI `checkFS` 统一格式化路径；`sys` +624 B、loader 不变，EMU-02 `op018-final1`/EMU-03 `op018-golden1` 双门禁 PASS（见 §26）。********OP-019（崩溃日志故障路径加固）已于 2026-12-11 完成并合并（`e6e4c71`）：故障上下文 SP 窗口校验与回绕防护、按故障 SP 采样栈、`f_write`/`f_sync`/`f_close` 返回值与短写检查、故障上下文只写 RAM 不触文件系统、`crash_handler` 重入守卫；`sys` +792 B、loader 逐字节不变，EMU-02 `op019-final1`/EMU-03 `op019-golden1` 双门禁 PASS、宿主 A/B 20/13 项（见 §27）。**

**OP-015（显示层边界与面板等待加固）已于 2026-12-12 完成并合并（`a9323c1`）：显示层矩形/字号/字模索引入口统一校验、`DisplayPutStr` 截断与双分配判空、`innerDispHLine/VLine` 补 `y1<y0` 下溢与分配失败保护、`LCDIF` 12 处等待改由 `LCDIF_WaitTrue` 计数并经 `LCDWaitTO` 暴露（不中止传输）、`driverWait*F` 改时间预算；`rom.bin` +252 B、`sys` 逐字节不变，EMU-02/EMU-03 双门禁 PASS、宿主 A/B 17/17（见 §28）。**

---

## 7. 未覆盖 / 局限

- 本报告全部为**静态源码审阅**：未构建、未跑 EMU-02/EMU-03、未做真机注入；P1-1 的主机侧表现、P2-9 的面板 `0x2C` 行为、OP-002 的 DMA 卡死形态需动态验证。
- 排除区未审：`Libs/`（KhiCAS 预编译）、`System/KLib/`、`build/`、`out/`、`.git/`；`Component3rd/tinyusb` 仅作为 OP-001 行为契约引用。
- 未逐行复核：`MEM_COMPRESSION_ALGORITHM==0` 死分支、`msc_disk.c` 既有旧 LBA 逻辑（0/4/6/8/40）、`SimpShell::blink` 是否受批处理影响、`fonts_hzk_start/end` 区间（在 `Libs/`）、`VGA_Ascii_5x8/6x12/8x16` 条目数。
- 子智能体为只读评审，未构建，故 findings 的「实际触发频率」均为静态推断；主控已对全部 P1、13 条 P2 中 12 条、约 8 条 P3 做了源码级复核（表中标注）。

---

## 8. 附：评审过程记录

- 派发 4 个只读子智能体（`review-a-loader-core` / `review-b-vm-mem` / `review-c-ui-disp` / `review-d-perf-obs`），统一约束：只读、禁 git 写/构建/模拟器、对 HEAD `8fac7d5` 核行号、P0–P3 分级、每条含 文件:行号/代码/原因/影响/建议/置信度。
- 子智能体返回：A 8 commits（P1×1、P2×3、P3×3）、B 3 commits（P2×1、P3×4）、C 7 commits（P1×1、P2×3、P3×5）、D 5 commits（P1×2、P2×3、P3×7）。
- 主控复核方式：对 P1 全部、P2 的 12 条、P3 的 8 条逐段读源码确认/否定；对未复核项标注 `[静态一致]`。

## 9. 评审后修正（2026-12-04，R1 实施后回填）

- **P1-3（确认框不可见）**：确认成立并已修复。A/B：`out/emu03/runs/op009f-dialog/shot-255.png` 可见 “Delete File / Press ENTER to confirm.”；关闭修复的 `op009f-dialog-nofix/shot-255.png` 与 `shot-225.png`（文件管理器）完全相同、无对话框（sha256 `af47adbb…`）。修法与证据见 `03-design-OP-009f.md`。
- **P1-4（停机画面）降级为防御性硬化**：A/B 两版截图 **逐字节相同**（`op009f-shutdown/shot-214.png` 与 `op009f-shutdown-nofix/shot-214.png`，sha256 `a8f64156…`）⇒ EMU 下该缺陷不可复现：`keyMsg` 返回后 `UI_keyScanner` 轮末的 `flush_dirty()` 仍在模拟掉电生效前执行。真实硬件掉电即时性不同，故保留显式 flush 作为时序确定性硬化，不列为 P1。
- **P2-3（OP-009d 白闪）**：修复改为「`UI_Resume` 置 `UIForceRefresh`，UI 主循环把强制重绘移到 `flush_dirty()` 之前」；白闪窗口 ≤20–40 ms，EMU 截图无法直接取证，以代码顺序与 C4-b 恢复帧 0.0015（=OP-009d 基线）无回归说明，真机待验。
## 10. 评审后修正（2026-12-11，R3 实施后回填）

- **P1-2（`refreshDir()` 失败后 UI 崩溃）**：确认成立并已修复（固件 commit `7892e7b`，1 文件 **+11/−0**）。`refreshDir()` 在释放并置 NULL `dirItemNames`/`dirItemInfos` 后，于 `f_opendir`/`f_readdir` 失败时直接返回，`*filesCount`/`*pageNow`/`*pageAll`/`*selectedItem` 保持旧值；调用点紧随的 `drawPage()` case 2 按 `*filesCount` 索引 NULL 数组 → UI 任务 HardFault。修法：释放数组后、`f_opendir` 前统一复位为空目录（`UICore.cpp:1141-1147`），并在 `drawPage()` case 2 开头防御早退（`:342-344`）。
- 证据：EMU-02 `op009f-r3-final6` PASS（110 行、panic 0）；EMU-03 `op009f-r3-golden3` 两帧 0.0000（同 R1 参数）；TEMP 注入强制 `f_opendir` 失败 `op009f-r3-tempA`/`tempB` 两轮 PASS（265 s、1043/999 行、`SYSTEM STATUS` 15 次、panic 0、UI 可继续响应按键）。详表见 `03-design-OP-009g.md`。
- 未单独构建「关掉修复」镜像做崩溃 A/B（脏树不宜回退构建）；对照为 P1-2 的源码路径推导 + 回滚路径明确。
- 环境注记：本机 `C:\msys64` 消失导致 `out/phase0/build.ps1` 的 make 生成器不可用，本轮改用 Ninja 生成器构建；QEMU 直跑缺 glib/pixman DLL，已从 `EmuGii/bin` 复制 15 个 DLL 到 qemu 构建目录（均属工具环境，不在仓库内）。

## 11. 评审后修正（2026-12-11，R4 实施后回填）

- **P2-1（屏障/等待超时后仍释放 `disp_buf` → UAF）**：确认成立并已修复（固件 `617d17a`）。`DisplayBeginSuspend()` 结果经 SWI R0 回传（`llapi.c`）→ `SystemUISuspend()` 在屏障失败时**中止 suspend**（恢复 UI 任务、不释放 `disp_buf`）；`disp_wait_done_owned()` 对超时 op 置 `pars[6]`，Display 任务在 `FLUSH_AREA`/`READ_VRAM` 入口丢弃该 op（不读 `pars[4]`）。证据：TEMP E-07 强制首次屏障失败 → 串口 `SystemUISuspend: display barrier timeout, suspend aborted.`、KhiCAS 未挂起仍可进/退、恢复 0.000206、panic 0。
- **P2-2（`restoreBuffer()` 失败静默冻屏）**：确认成立并已修复：分配失败打印日志并 `emergencyBuffer()` 兜底（`disp_emergency` 置位；析构不 `vPortFree` 应急指针）。证据：TEMP E-08 强制首次恢复分配失败 → 串口 `UI display: restore buffer failed, using emergency buffer.`、桌面恢复（ratio 0.0188、非黑屏、后续 `Flush` 正常）、panic 0；该强制降级路径的 1.9% 像素差为可接受降级，正常路径不受影响。
- **P2-1b（残余竞态）/ P2-9（指示器 `0x2C`）**：本轮不写代码；P2-9 登记 `09-device-pending.md` D-15，loader 余量登记 D-28，真机验证见 `03-design-OP-009h.md` §7 V-a/V-b/V-c/V-d。
- 环境：C4-b 首次日程（`op009h-r4-c4b1`）因首次启动需 F2 格式化、`enter@150` 落在格式化过程被丢弃而无效（**非回归**），改用「F2 格式化 → ENTER 进 KhiCAS（`enter@200` 兜底）→ SHIFT+ON 退出 → HOME 回桌面」稳健日程（`op009h-r4-c4b2`）重跑通过。

## 12. 评审后修正（2026-12-11，R5b 实施后回填）

- **P2-6（驱动内无界自旋使 2 s 重试上限失效）**：确认成立并已修复（固件 `b334e0f`）。`stmp_gpmi.c` 的 28 处硬件自旋改为 `GPMI_SPIN_BOUNDED()`（`HW_DIGCTL_MICROSECONDS_RD()` 计时，上限 `GPMI_SPIN_TIMEOUT_US 500000u`，超时计数 `g_gpmi_spin_timeout_cnt` 并退出）；`mtd_up.c` 在重试前与最终失败前调用新增 `GPMI_AbortStuckDMA()` 复位 APBH 通道；`start.c` 的 `Queue Stats` 增加 `GPMIWaitTO` 观测。证据：正常路径串口 `GPMIWaitTO:0`（EMU-02/EMU-03/C4-b）；故障路径需真机 NAND 忙/坏块（D-14，EMU 无法注入 GPMI 卡死）。权衡：超时后继续执行依赖 ECC 校验与 MTD 超时收口，取「可观测失败」而非原「永久死锁」。
- **P2-11（`ui_path_append()` 静默截断）**：已修。函数返回 `bool`（截断时写满并 NUL 后返回 false），`getWholePath()` 返回 `bool` 并聚合，KEY_F5 删除前校验，失败打印 `FS: path too long, delete rejected.` 且**拒删**；另一处调用显式 `(void)` 保持原语义。证据：静态路径核对（`UI_PATH_MAX=2048` 约 8 层可达）；EMU 未构造 8 层超长路径，真机用例 D-19。
- **P2-12（`UI_OOM` 任意上下文 flush）**：已修。`UI_OOM()` 只置 `ui_oom_pending` 标志，原绘制体移入 `ui_show_oom_screen()`（含 `uidisp==NULL` 早退），由 `UI_keyScanner` 循环首部在 UI 任务安全点消费。证据：clean 构建 + 三门禁无回归；malloc 失败压力需真机（D-20）。
- **P2-13（SHIFT+ON 退出无兜底）**：已修。退出 if 增加 `else`：`XcasExitCb==NULL` 时打印 `Quit: XcasExitCb is NULL, resume UI without save.`、清状态、`SystemUIResume()`、`vTaskDelete(NULL)`（不保存 session）。证据：正常路径 C4-b `op009j-r5b-c4b4` 退出成功（`Quit: done`、恢复 0.001462）；NULL 分支需真机异常退出（D-21）。
- **P3-2（Key Ovf 永不递增）**：`keyboard_up.c` 键队列发送改非阻塞（超时 0），满队列丢键且 `Ovf` 真实计数；真机连按/长按验证 D-29。**P3-9**：`draw_bmp`/GBK 字形置脏行数 −1（`UICore.h:235`/`:335`）。
- **C4-b 日程说明**：`op009j-r5b-c4b1`（增量二进制）KhiCAS 未启动、`c4b3`（clean 二进制但日程过紧）KhiCAS 控制台 t≈420 才出现而被忽略，均为无效日程；`c4b4`（620 s，`enter@195/270` 兜底、`shift@490`+`esc@491` 退出）在同一 clean 二进制上 PASS（串口 229 行 `KhiCAS STACK ADDR`、930/963 行 `Quit:`、恢复 0.001462）。退出瞬间 `WaitTO:3 Abandon:3` 为仍处挂起的 flush 按 R4 设计丢弃，桌面整屏重绘恢复。


## 13. 离线批（2026-12-11）：OP-025 构建期硬约束

- **动机**：AGENTS.md 的「禁止 C++ 异常/RTTI」此前只是注释（`System/CMakeLists.txt:73` 的 `#-fno-exceptions`），实际按默认开启异常/RTTI 编译；`System/applications/user/khicas/CMakeLists.txt` 的 `khicas_lib` 连注释都没有。链接行残留未被引用的 `-lrdimon`（`System/CMakeLists.txt:79`）。
- **修复**：sys.elf 与 `khicas_lib` 的编译选项加 `$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>`（生成器表达式只作用于 C++，避免对 28 个 C 文件传 C++ 专属选项产生告警）；链接行去掉 `-lrdimon`。
- **证据**：clean build **0 error / 9 warning（=基线）**；`sys` 5,278,396→**5,277,704（−692 B）**、.ARM.exidx/.extab −652 B（余量来自预编译 `Libs/*.libcpp`，无法重编）；用同一批对象分别含/去 `-lrdimon` 重链，两个 ELF **sha256 均为 `533f74a4…`**（librdimon.a 零贡献）；`nm -u` 无 semihosting 符号。
- **门禁**：EMU-02 `op025-final1` PASS；EMU-03 `op025-golden1`（t=200/230 0.0000）PASS；C4-b `op025-c4b2` PASS（800 s、进/出 KhiCAS、恢复帧 0.001462=OP-009d 基线）。首次 C4-b `op025-c4b1`（620 s 日程）因 KhiCAS 启动晚于退出按键而无效，已用重复 enter + 延后退出规避。


## 14. 离线批（2026-12-11）：OP-028 SB 打包产物门禁

- **动机**：`tools/sbtools/elftosb.c:456` 忽略 `sb_write_file()` 返回值、`:460` 无条件 `return 0`；`tools/sbtools/sb.c:500-509` 丢弃 `fclose()` 错误；构建期没有任何 SB 产物校验 → 磁盘满/短写/截断会留下「构建成功但不可引导」的镜像。
- **修复**（`e352266`，4 文件 +98/−2）：`elftosb` 传播 `sb_error_t`（失败打印 `Error: failed to write SB image ...` 并 `return 1`）；`sb_write_file()` 将 `fclose()` 失败视为 `SB_WRITE_ERROR`；`OSLoader/CMakeLists.txt` 新增 `verify_osloader_sb ALL`（每次构建 `cmake -P Script/verify_sb.cmake`）；`Script/verify_sb.cmake` 按 `sb.h:42-63` 小端解码并校验签名 `STMP`、major、`image_size*16 == 文件大小`、`nr_sections/header_size` 与 section 表边界。
- **证据**：clean build 0 error/9 warning，构建日志含 `verify_sb: OK ... (97408 B, 6088 blocks, v1.1, 1 sections)`；脚本级 7 例（合法 rc0；截断/坏签名/尾部追加/`image_size` 不符/`major=2`/缺失 全部 rc1 且错误信息定位到具体检查）；失败传播 selftest（临时 `FATAL_ERROR`）使 ninja rc=1，还原后 rc=0（无残留）；EMU-02 `op028-final1` PASS（102 行、标记全 0）、EMU-03 `op028-golden1` PASS（t=200/230 0.0000）。
- **尺寸**：固件与 loader 二进制未变（`sys` 5,277,704、`rom.bin` 97,184、`sb` 97,408），D-28 不变；`sb` 因随机填充每次打包哈希不同，门禁只校验结构。
- **残余**：Windows 构建消费预编译 `tools/sbtools_win/elftosb.exe`，两处 C 修复仅 Unix/CI 生效；本机无 host 编译器，未本地编译验证，需 Unix/CI 编译一次；门禁不校验 SHA-1/CBC-MAC（`elftosb -z` 路径）。

## 15. 离线批（2026-12-11）：OP-038 可复现构建与 CI 门禁

- **动机**：`System/CMakeLists.txt:94-107` 每次构建注入 UTC 时间戳 → `sys` 字节数稳定但 sha256 每次不同；`tools/sbtools/sb.c:148-163` 头部 timestamp 用本地时区 `mktime`、`tools/sbtools/misc.c:42-48` 随机填充用未播种 `rand()`；`build.yml` 无 `pull_request` 触发、无工具链断言、无产物复现门禁，`UI_build_stamp.h` 由 CI 用 `run_number` 覆盖。
- **修复**（`70c5e67` 4 文件 +26/−9；`9473519` 1 文件 +23/−2）：`SOURCE_DATE_EPOCH` 存在时 `_TIMEZ_` 写 `Reproducible build (SOURCE_DATE_EPOCH=…)`；sbtools 时间戳基准改固定 UTC `946684800` 并读 SDE，随机填充在 SDE 下置零；`.gitignore` 加 `build-repro/`；CI 增加 `pull_request` 触发、`10.3.1`/`arm-none-eabi` 工具链断言、`SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)`、`BUILD_STAMP` 改 commit 短 sha、`build-repro` 二次构建并对 `sys`/`rom.bin` 做 `sha256sum`+`cmp`（SB 仅记录 sha256）。
- **证据**：SDE 双构建 `sys` 5,277,760 / `rom.bin` 97,184 两次 sha256 完全一致（`F934CE00…` / `538D79E4…`）；默认构建 `sys` 5,277,704（尺寸=OP-028，零体积代价）；本地预编译 `elftosb` 不读 SDE，SB 哈希两次不同；sbtools 改动 `-fsyntax-only -std=c99 -Wall` 通过（无新增告警）；EMU-02 `op038-final1` PASS、EMU-03 `op038-golden1` PASS（t=200/230 0.0000）。
- **残余**：`sb.c:294 crypto_iv[16]` 未初始化即作 CBC-MAC IV（`crypto.cpp` 把 `iv` 当输入并 `Resynchronize`），SB 仍不可完全复现，本轮未修（真机兼容性待验，V-c）；CI 首跑待实际推送（V-a）；SDE 版 SB 真机烧录登记 D-30。
- **尺寸**：默认构建 `sys` 零变化、`rom.bin`/`sb` 不变；SDE 构建 `sys` +56 B（`_TIMEZ_` 字符串变长）。

## 16. 离线批（2026-12-11）：OP-027 链接契约与引导镜像头校验

- **动机**：`OSLoader/start.c:302` 头校验用 `&&`（仅两字同时损坏才拒绝），单字损坏镜像仍被引导；`Script/sys_ld.script` / `Script/ldr_ld.script` 只收集精确段名，`-ffunction-sections` 下 sys 的 21,358 个输出段（`.text.*` 10,886 + `.rodata.*` 10,454）与 rom 的 203 段（`.text.*` 145 / `.data.*` 12 / `.rodata.*` 34）全部落成 orphan，段间对齐造成 sys 106,694 B 纯填充，且无编译期布局契约。
- **修复**（`3f5b14b` 5 文件 +36/−8）：头校验 `&&`→`||`；两个链接脚本 `.text/.data/.rodata` 通配 + 显式 `.ARM.extab/.ARM.exidx` + 10 条 ASSERT（`_init==0`、sys 基址 `0x00100000`、`__init_data==LOADADDR(.data)`、bss/栈/堆边界、`__HEAP_START<=0x02036000` 等）；两个 CMakeLists 增加 `-Wl,-Map` 产物。
- **证据**：clean build 0 error/9 warning、10 条 ASSERT 一次通过；sys orphan 段 10,886+10,454→0、rom 145/12/34→0；sys alloc 5,448,259→5,341,565（−106,694）、`sys` 5,277,704→5,166,476（−111,228）、`rom.bin` 97,184→96,472、`sb` 97,408→96,704；RAM 布局逐字节不变（sys `__data_start` 0x02004000 / `_ebss` 0x0200b320 / `SYSTEM_STACK=__HEAP_START` 0x0200c320；loader `__HEAP_START` 0x00076318）；EMU-02 `op027-final2` PASS、EMU-03 `op027-golden1` 两帧 0.0000（0/116,289）。
- **A/B**：同一半损坏镜像（第二魔数 `DE AF CD FE`→`21 AF CD FE`）——legacy loader 串口 `Booting...`×2/`System Booting...`×1/`SYSTEM STATUS`×1 且 LCD 进入系统首启提示（bug 复现）；fixed loader `Booting...`×1、`System Booting...`=0、LCD `No System Installed`（拒绝）。
- **残余**：A/B 素材与损坏镜像均在仓外 `out/op027/`；新 loader 布局真机引导登记 D-31（V-a），头校验拒绝路径真机复核非必需（V-b），系统映像新布局真机抽检（V-c）。

## 17. 离线批（2026-12-11）：OP-037 System 镜像 `--gc-sections`

- **动机**：`System/CMakeLists.txt:56` 的 `--gc-sections` 一直注释、`:70` 的 `-ffunction-sections` 整行注释 → sys 以整函数/整文件粒度编译；OP-027 的通配段收集虽已消除 orphan，但不可达输入段仍全部保留（预编译 giac/libstdc++ 泛型实例）。同时 `Script/sys_ld.script` 的 `.sysinfo.data` 与 `System/core/init.c:26` 实际使用的 `.sysinfo` 段名不匹配，开启 GC 后 build stamp 会被丢弃。
- **修复**（`9b55ed5`，2 文件 +6/−6）：sys 链接加 `-Wl,--gc-sections`；编译加 `-ffunction-sections -fdata-sections`（不加 `-fomit-frame-pointer`）；`.init`/`.sysinfo .sysinfo.data`/`.init.data` 改 KEEP。
- **证据**：clean build 0 error/9 warning；`sys` 5,166,476→**4,655,984（−510,492 B，−9.88%）**，text/rodata/extab/exidx 分别 −462,880/−20,136/−17,573/−9,480；`rom.bin` 96,472 / `sb` 96,704 不变（loader 未改）；GC 丢弃 11,727 段/704,835 B（Libs archives 350,711 / libstdc++ 334,056 / System 15,001 / libc 4,703 …）；RAM 起点不变（`__data_start` 0x02004000、`__HEAP_START` 0x0200c320→0x0200bce0，堆余量 +1,600 B）；字体载荷与 `fonts/fonts_hzk16s` 逐字节一致（261,696 B，`9989af5f…`）；镜像头双魔数完整。
- **门禁**：EMU-02 `op037-final1` PASS（panic·timeout·psense 全 0）；EMU-03 `op037-golden1` 两帧 0.0000（0/116,289）；C4-b `op037-c4b1` PASS（620 s、`Quit: done`、恢复帧 0.001462=OP-009d 基线）。
- **残余**：GC 可达性对「预编译库内整数常量构造的函数指针表」无静态保证，登记 D-32 真机 CAS/少用功能抽检；字库二进制化/`--parallel`/libc 口径未做（理由见 `03-design-OP-037.md` §2.1）。

## 18. 离线批（2026-12-11）：OP-026 堆口径统一与链接期内存契约

- **动机**：guest RAM 边界在 5 处各写一遍（`SysConf.h:25-27` 160 KiB、`SystemConfig.h:55` 276 KiB、`Script/sys_ld.script:3` 200K、`SystemConfig.h:10-11` 512 KiB、`SystemConfig.h:27` 堆上界 0x0007EDFC），互不校验；`newlib_stub.c` 的 6 处 `_sbrk` 边界直接取可变全局 `OnChipMemorySize`（`main.c:238/251` 由 loader 上报覆盖）而无 clamp，loader 一旦上报超 276 KiB 就会把 `_sbrk` 发到未 backing 地址（静默数据损坏而非 OOM）；`SysConf.h` 的 400KB/240KB/2MB 内存图注释与实现不符。
- **修复**（`fbb2435`，8 文件 +87/−38 + 新增 `include/MemLayout.h` 52 行）：新增共享头，guest 侧 `GUEST_RAM_{BASE,PAGE_SIZE,LOGICAL_*,STATIC_*,BASIC_*}`、loader 侧 `LDR_RAM_*`/`LDR_MODE_STACK_BYTES`/`LDR_HEAP_END`；根 `CMakeLists.txt` 加 `include_directories(./include)` 供两个子项目共用；`SysConf.h`/`SystemConfig.h` 宏改为引用共享头并加 3 条静态断言；`vmMgr.c` 加 5 条（ZRAM 容量/页数、`HEAP_END`、`VM_RAM_BASE`、3 MiB VA 窗口包含关系）；`newlib_stub.c` 新增 `heap_phy_end()`/`heap_swap_end()` 并替换 6 处边界；`main.c` 两处上报后调用 `clampOnChipMemorySize()`；`sys_ld.script` 加 vmRAM 终点/逻辑终点 2 条 ASSERT，`ldr_ld.script` 加避开模式栈 1 条。
- **证据**：预处理器展开 9 个符号与改前字面值全等（`pp_evidence.py`：RAM_BASE 33554432、BASIC 163840、LOGICAL 282624、STATIC_END 33775616、MEMORY_SIZE 524288、HEAP_END 519676、ZRAM 94208、PAGE_SIZE 1024）；clean build 0 error/9 warning；`sys` 4,655,984→4,656,168（+184 B，全部来自 clamp printf 与内联比较）、`rom.bin` 96,472 与 `rom.elf` 全字段不变（宏替换纯文本等价）；RAM 符号逐字节不变（`__data_start` 0x02004000 / `__HEAP_START` 0x0200bce0）。
- **门禁**：EMU-02 `op026-final1` PASS（409 行、panic·timeout·psense 全 0）；EMU-03 `op026-golden1` 两帧 0.0000（0/116,289）；C4-b `op026-c4b1` PASS（620 s、`KhiCAS STACK ADDR:02030f78`、`Quit: done`、恢复帧 0.001462=OP-009d 基线）。
- **残余/教训**：首版共享头用 `VM_RAM_BASE`/`VM_RAM_LOGICAL_*` 与 loader `SystemConfig.h:104` 的 3 MiB VA 窗口宏重名，产生 19 条 `VM_RAM_BASE redefined` 告警（基线 9→28），改名 `GUEST_*`/`LDR_*` 后复原；运行行为零变化（clamp 当前为 no-op），真机无新增项（可选观察 `HEAP: ... clamped.` 是否出现、276 KiB 边界 malloc 返回 NULL）。

## 19. 离线批（2026-12-11）：OP-042 契约边角统一

- **动机**：`audit/modules/system-kernel.md` C13/C14（根因见 `03-design-OP-042.md` §1）。VROM 客态加载器虽是死代码但 `VROMIRQLoad` 从 MMU IRQ 可达（页未对齐、忽略 I/O 返回、无返回值）；`LL_SWI_PWR_RESET/HIBERNATE` 无 case 会落 default 弹回 SVC；`basic_api` 的 VRAM 接口由 guest SWI 直接调用，`fill_rect` 负尺寸可 unsigned 下溢越界写、`set_pixel` 多写第 128 行、`draw_line` 无迭代上界、`api_get_key` 忙等。
- **修复**（`aeca819`，5 文件 +187/−116）：删除无调用者的 `VROMMapCheck`；新增 `VROMEmulatorPreload` 并让 `VROMLoaderCreateFileMap` 做参数校验/失败传播；`VROMLoaderDeleteMap` 正确摘链；`VROMIRQLoad` 页对齐 + 返回 0/−1；`SysIRQ` 补 `LL_IRQ_SERIAL` case 与 `LL_IRQ_MMU` break；`llapi.c` 显式忽略 PWR RESET/HIBERNATE（`LLAPI_INFO` 为 release 空宏，静默）；`basic_api` 全入口 `svram` 守卫、坐标/尺寸统一裁剪 256×127、`api_abs_diff`（int64）、`fill_rect` int64 裁剪、`draw_line` 512 上限、`api_get_key` 改 `vTaskDelay(1)`。
- **证据**：TEMP 金丝雀自测（`op042-selftest1`）串口 `OP042 SELFTEST: PASS (fail=0x0)`：NULL-VRAM 全入口零写入、敌意坐标/INT_MAX 端点/负尺寸均无越界、32 B 尾部 canary 完整、合法图元写出预期像素；TEMP 代码已完全移除（最终 diff 无 `main.c`）。
- **门禁**：clean build 0 error/9 warning；`sys` 4,656,168→4,656,384（+216 B）、loader 三产物逐字节不变；EMU-02 `op042-final1` PASS；EMU-03 `op042-golden1` 两帧 0.0000（0/116,289）；C4-b `op042-c4b1` PASS（620 s、`KhiCAS STACK ADDR:02030eb0`、`Quit: done`、恢复帧 0.001462=OP-009d 基线）。
- **残余/教训**：`VROMLoader*` 映射路径仍无调用者（死代码），修复只为消除未来启用时的陷阱；PWR RESET/HIBERNATE 现为静默忽略（旧行为是弹回 SVC，看似成功但无效果）；`api_vram_put_char` 字体宽 5/8 口径等 C14 残留登记在 `03-design-OP-042.md` §5；真机无新增项。

## 20. 离线批（2026-12-11）：OP-040 死代码与影子框架清理

- **动机**：仓库积累了三类「不进镜像却要维护」的死物：`System/graphics/GuiLite.h`（4,313 行）全仓零 `#include`；`System/graphics/UICore.h` 内两处 `#if 0`（`UI_Surface` 138 行 + `UI_Widget` 体系 231 行）仍被预处理器解析、易误改；`System/graphics/SystemUI.c` 的 82–294 行整段注释保留已废弃 LVGL `keypad_read`；`System/KLib/CMakeLists.txt` 的 subdirectory 早已被 `System/CMakeLists.txt:45` 注释，属死配置。
- **修复**（`ad22dbe`，4 文件 **5,037 删除 / 0 插入**）：两文件整删（`GuiLite.h`、`System/KLib/CMakeLists.txt`），`UICore.h` 按行号降序删除两段 `#if 0`（1,243→874 行、嵌套 depth=0），`SystemUI.c` 删除注释块（336→123 行）。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` 的改前/改后构建 `build/System/ExistOS.sys` 均 **4,656,440 B、sha256 `BDE0DF23742D18EB865E9648CE5573626E490946B5CA47582818E08BFBABB2B7`**，sys.elf text/data/bss 与 `System Symbol Hash:40948ec3` 全同 ⇒ 被删内容不进入镜像；默认 clean build `sys` 4,656,384 B（=OP-042，0 B）、`System Symbol Hash` b8cea67b（同）、`rom.bin` 96,472 / `sb` 96,704 / `rom.elf` 全字段不变。
- **门禁**：clean build 0 error/9 warning；EMU-02 `op040-final1` PASS（102 行、panic·timeout·psense 全 0）；EMU-03 `op040-golden1` 两帧 0.0000（0/116,289）；C4-b `op040-c4b1` PASS（620 s、350 行、`KhiCAS STACK ADDR:02030eb0`、`Quit: done`、恢复帧 0.001462=OP-009d 基线）。
- **残余/教训**：`System/disable/`（未跟踪、被 ignore）与 `VmMgr/CMakeLists.txt:4`/`LowLevelAPI/CMakeLists.txt:3`/`System/CMakeLists.txt:33` 等含义模糊的目标未纳入（见 `03-design-OP-040.md` §1.5）；一次多行区间删除必须按行号降序并做 `#if/#endif` 平衡校验（首轮索引错误曾导致 UICore.cpp 编译失败，已回退重做）；真机无新增项。

## 21. 离线批（2026-12-11）：OP-041 编码治理

- **动机**：树内混有 2 个 GBK 文件（`UI_Chinese.h` 29 行中文字面量、`UICore.cpp` 11 行注释），编译器却从未被显式告知字符集；GBK 字面量能正确进镜像完全依赖 GCC 默认 `-finput-charset=UTF-8` 下对非法字节的透传，属未文档化行为。GBK 头经 `UI_Language.h:2` ← `UICore.h:4` 扩散到多个 TU，无法按单文件加 GBK 输入（混合编码 TU 会报 `failure to convert GBK to UTF-8`）。
- **修复**（`f27c55f`）：2 个 GBK 源文件转 UTF-8（保留 CRLF），`System/CMakeLists.txt` 在 `sys.elf` 目标级加成对 `-finput-charset=UTF-8 -fexec-charset=GBK`（执行字符集仍 GBK：字库按 GBK 索引，屏幕字节不变），新增 `Script/check_encoding.py`（UTF-8 + CRLF + 成对选项 + `UI_Chinese.h` 唯一包含者）并接入 CI。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` 改前/改后 `build/System/ExistOS.sys` 均 4,656,440 B、sha256 `BDE0DF23742D18EB865E9648CE5573626E490946B5CA47582818E08BFBABB2B7`，sys.elf 4,651,899/4,532/27,856/4,684,287 与 `System Symbol Hash:40948ec3` 全同；默认 clean build `sys` 4,656,384 B（=OP-040，0 B）、`rom.bin` 96,472 / `sb` 96,704 不变；门禁脚本首跑 5 FAIL、补齐后 OK（350 文件）。
- **门禁**：clean build 0 error/9 warning；EMU-02 `op041-final1` PASS（100 行、panic·timeout·psense 全 0）；EMU-03 `op041-golden1` PASS（250 s、187 行、t=200/230 0.0000）。
- **残余**：7 个固件文件带 UTF-8 BOM（GCC 接受，属既有状态，未纳入门禁，记为后续清理项）；OSLoader 目标保持默认 UTF-8 执行字符集（其 `°C` 字面量字节不变）；今后 `sys.elf` 新增非 ASCII 字面量必须可表示为 GBK（门禁无法判断语义）；真机无新增项。

## 22. 离线批（2026-12-11）：OP-043 头文件自洽

- **动机**：键码 `Keys_t` 在 `System/drivers/keyboard.h:30`、`System/drivers/keyboard_gii39.h:32`、`OSLoader/HAL/keyboard_up.h:42` 各有一份拷贝（前两份逐值相同、守卫不互斥）；`system-graphics.md:198` 记录 `UICore.h` 用 `pvPortMalloc`/`RAM_BASE`/`BASIC_RAM_SIZE`/`LCD_PIX_*`/`mem*` 却只 include 两个 UI 头，靠 `UICore.cpp` 的包含顺序兜住；`UI_Config.h:29-31` 展开 `LCD_PIX_W/H` 却不 include `SystemUI.h`。
- **修复**（`4b35284`）：新增 `include/KeyCodes.h` 作为四个键码枚举唯一来源（96 行），`keyboard.h` 删枚举改 include，`keyboard_gii39.h` 变 10 行兼容转发壳，`keyboard_up.h` 删第三份 `Keys_t`，`UICore.h` 补 `stdint/stddef/stdlib/string.h` + `FreeRTOS.h`/`SysConf.h`/`SystemUI.h`，`UI_Config.h` 补 `SystemUI.h`；合计 5 文件 **+26/−276** + 新增 96 行。
- **关键发现**：`__KEYBOARD_H__` 与 `Libs/src/khicas/keyboard.h:1` 同名 —— khicas TU 先经第三方头定义该守卫，导致 System 头整段被跳过、`KEY_ON`/`KEY_F1` 等不可见（既有隐患，本次改造把它变成硬编译错误后暴露），改名为 `__SYSTEM_KEYBOARD_H__` 修复；首轮构建另有两处自伤：`keyboard.h` 残留 31 行枚举未删、`UICore.h` 注释里 `mem*/str*` 提前闭合注释。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` clean 构建 `sys` 4,656,440 B、sha256 `BDE0DF23742D18EB865E9648CE5573626E490946B5CA47582818E08BFBABB2B7`（=OP-041 基线，逐字节一致），sys.elf 4,651,899/4,532/27,856/4,684,287、`System Symbol Hash` 40948ec3、`rom.bin` 96,472 / `sb` 96,704 不变；0 error / 9 warning（=基线）；编码门禁 OK。
- **门禁**：EMU-02 `op043-final1` PASS（102 行、Booting 2/SysBooting 1/STATUS 1/VMEnable 1、panic·timeout·psense 全 0）；EMU-03 `op043-golden1` PASS（250 s、166 行、2 截图、t=200/230 0.0000）。
- **残余**：`UI_Language.h:10-39` 头中定义 21 个非 static 全局（当前仅 UICore.cpp 一个 TU，搬 .cpp 会改 `.data` 布局，留待 C++ 化/i18n 专项）；`UI_Chinese.h:24-26` 的 `UI_FS_init1/2/3` 只有中文文案（功能缺口，补英文需同步 golden）；真机无新增项。

## 23. 离线批（2026-12-11）：OP-012 swap/数据区边界约束

- **动机**：`SystemConfig.h:159-161` 的 swap 上界断言用 `VM_RAM_SIZE / PAGE_SIZE`（guest 页数）对比 `FLASH_FTL_DATA_SECTOR`（2 KB 扇区数），量纲不一致；`vmMgr.c` 的 swap 写/回读、`llapi.c` 的 flash 页 READ/WRITE/TRIM/PAGE_NUM、`msc_disk.c` 的 SYS_DATA 容量都没有 2 KB 扇区上界（TRIM 的 `FLASH_FTL_DATA_SECTOR + para0` 还会 32 位回绕到扇区 0），guest RAM/FTL 布局扩展时会静默覆写 FS 数据区。
- **修复**（`336357f`，4 文件 +47/−5）：上界量纲统一为 `VM_RAM_SIZE / 2048` 并补 2 条 `_Static_assert`；`zram_swap_overflow()` 越界返回 -4、池满回读越界走 `FSR_SWAP_IO_ERR` + `SWAP SECTOR OUT OF RANGE`；LLAPI READ/WRITE 越界返回 -1、TRIM 越界 no-op、PAGE_NUM clamp 0；MSC SYS_DATA 容量负值 clamp 0。
- **证据**：clean build 0 error / 9 warning（=基线）、`verify_sb` 96,832 B/6052 blocks；同路径固定 `SOURCE_DATE_EPOCH=1700000000` stash A/B：`sys` 两侧均 4,656,440 B/sha `BDE0DF23…` 逐字节不变，`rom.bin` 96,472→96,600（+128 B）、`sb` 96,704→96,832、`rom.elf` text 94,356→94,484、data 2,116、dec 484,120 不变（bss 387,648→387,520，由 text 增长从固定 `__HEAP_START` 前让出）；`nm -S` 全 1061 符号仅 4 个函数 +72/+20/+8/+4。
- **门禁**：EMU-02 `op012-final1` PASS（102 行、Booting 2/SysBooting 1/STATUS 1/VMEnable 1、panic·timeout·psense 全 0、注入 `sys_sha256` `BDE0DF23…`）；EMU-03 `op012-golden1` PASS（250 s、165 行、2 截图、t=200/230 `0.0000`）；编码门禁 OK。
- **残余**：当前配置不可达（swap 上界 1,536 ≤ 4,096 扇区），属契约/防御加固；`FTL_TrimSector` 本体无上界未改（llapi 是唯一入口）；真机无新增项（可选观察：swap 压力下串口不应出现 `SWAP SECTOR OUT OF RANGE`）。

## 24. 离线批（2026-12-11）：OP-044 EMU 验证链固化

- **动机**：EMU-02/EMU-03 两条端到端验证链只存在于仓库外 `out/emu02/emu02.ps1`（294 行）与 `out/emu03/emu03.py`（519 行），换机器即丢失、无法复现；EmuGII 是外部 Git 仓（`c1d2400`）且有未提交本地修改（`stmp3770_lcdif.c` +4 行），版本未锁定；NAND 注入契约（page 2048 / payload 1984 / offset 4,063,232 / pad 0xFF / 双魔数）与 golden 基准都靠脚本常量与仓外截图约定，且脚本失败也以 0 退出、CI 无法判红。
- **修复**（`256259a` 9 文件 +1,155 行 + `f640c03` CI +2）：`verification/` 固化 `emugii_gate.py`（422 行，provenance/可选构建/注入/90 s 硬超时/marker 断言/`result.json`）与 `emu03_visual.py`（564 行，按键日程/截图/golden ratio）；`emulator-lock.json` 锁定 EmuGII `c1d2400`/QEMU `29e39cbd`/10.1.5、qemu 与 launcher 哈希、fixture 哈希 `f0d0917d…`、注入参数与期望 marker；`emugii-local-diff.patch` 登记外部仓本地修改（EMU-04）；golden 三帧 + `manifest.json` 入库；两脚本路径全部改 env/默认值可移植，退出码 0/1/2 fail-closed；CI 加 `py_compile` 语法门（ubuntu 无模拟器，不做 e2e）。
- **证据**：`--check-env` exit 0（fixture sha = lock、qemu 10.1.5）；EMU-02 `op044-final1` **PASS**（115 行、Booting 2/SysBooting 1/STATUS 1/VMEnable 1、异常全 0、注入 sys 4,656,440 / `bde0df23…`、image sha `d9ff47b1…` = 仓外 `op012-final1` 记录，证明固化版与仓外版等价）；EMU-03 `op044-golden1` **PASS**（250 s、167 行、2 帧 576×1152、golden `desktop2` crop `22,190,553,409`、t=200/230 ratio 0.0000（0/116,289））；负向测试：`--fixture build/System/ExistOS.sys` → exit 2（NAND fixture mismatch）、`--sys out/op027/ExistOS-corrupt.sys` → exit 2（`injected magic mismatch: EF E0 5A EF 21 AF CD FE`）；`py_compile` 全过；无固件字节变化。
- **门禁**：仓内 `verification/emugii_gate.py` EMU-02 PASS、`verification/emu03_visual.py` EMU-03 两帧 0.0000、`--check-env` OK、两项负向测试 exit 2；CI 仅语法门（`python3 -m py_compile`）。
- **残余**：模拟器本体仍在仓外（不 vendoring qemu），重建需按 README 应用 `emugii-local-diff.patch`；qemu/launcher 哈希默认只 WARN（`--strict-lock` 可升级），fixture 哈希硬失败；golden 对字体/UI 文案敏感，刷新需同步 `manifest.json`；e2e 依赖 Windows + `C:/msys64/mingw64/bin` + Pillow，CI 无法覆盖；真机无新增项。

## 25. 离线批（2026-12-11）：OP-031 宿主工具加固

- **动机**：`tools/sys_signer/main.c` 由固化构建调用，`tools/sbtools/` 的 `elftosb`/`sbtoelf` 处理下载或自签镜像；这些输入不应被信任，而改前实现直接按结构体取字段、用 32 位乘法算 `image_size * BLOCK_SIZE`、不校验 section 表/范围与 SB1 命令长度，畸形镜像可造成越界读、栈溢出或读取未初始化栈内存（Windows 上表现为 0xC0000005 / 0xC0000409）。
- **修复**（`d6ac783`，4 文件 **+140/−32**）：`sb.c` 加头长度校验、64 位 `image_bytes`、section 表/范围与 raw/TAG 边界（表检查移到发布 `nr_sections` 之前，修 fatal 路径 `sb_free()` 遍历 NULL 数组）、签名前长度检查、强制模式 `real_key` 清零；`sb1.c` 加 SB1 头/userdata/命令 off/size 边界；`elf.c` 校验 shstrtab/symtab 索引、惰性加载 strtab、名称与符号跳过；`sys_signer/main.c` 加路径长度、`%1023s`、fseek/ftell/fread/fwrite/fclose 检查、NUL 结尾、空文件拒绝。
- **证据**：SB 合成语料 27 例（3 合法 + 24 畸形）**改前 5 例 Windows 异常→改后 0**（`mal_image_size_0`/`mal_image_size_1` 0xC0000005，`mal_nr_sections_ffff`/`mal_sec_size_ffffffff`/`mal_sec_table_short` 0xC0000409），新增拒绝 4 例越界 section 镜像，合法 3 例输出逐字节一致；sysigner 10 例（2 合法 + 8 畸形）改前 2 例 0xC0000005→0，真实 `sys_symtab.txt` 哈希仍为 `40948ec3`；SB1 单元 5 用例全部受控错误；zig 代理编译 sbtoelf 0 warning、sysigner 仅 3 处既有 unused。
- **门禁**：固定 `SOURCE_DATE_EPOCH=1700000000` clean build 0 error / 9 warning（=基线）；`sys` 4,656,440 B/sha `BDE0DF23…`、`rom.bin` 96,600/sha `F1962A50…` 逐字节不变（改动不进固件镜像）；编码门禁 `encoding gate: OK (351 firmware files…)`；CI 仍用 gcc 10 编译两工具（本机以 zig 代理）。
- **残余**：语料为结构化合成 + 定向变异，非覆盖率引导模糊测试；`mal_sec_offset_into_header` 仍被接受（读取在文件内、无内存安全风险）；空 symtab 由静默成功改为 `exit(-1)`；固件构建仍用预编译 `tools/sbtools_win/elftosb.exe`（早于 OP-038 的 SDE 支持），`OSLoader.sb` 非确定性属预存问题，建议后续重建 exe 或改源码构建；真机无新增项。


## 26. EMU 可验证批（2026-12-11）：OP-018 文件系统就绪契约统一

- **动机**：启动路径上 `SystemFs.c`、`main.c`、UI `checkFS`、CrashLog 各自维护 FS 状态：改前 `GetFsObj()` 无 return（UB）、`SystemFSInit()` 真正 `f_mount` 被注释、`checkFS` 自建第二份 FATFS 且 mkfs 后不 remount、`crash_log_init` 在挂载失败时仍置 initialized（串口实测 `Failed to create crash directory: 13` + `Crash log system initialized`）、`config_init` 在挂载前 `config_load`。
- **修复**（`1af24a8`，6 文件 **+124/−28**）：SystemFs 引入 `fs_ready` 与 `SystemFSMount/IsReady/Format`，`SystemFSInit` 幂等、格式化 = mkfs + remount；`main_thread` 在 `SystemUIInit` 之前初始化 FS 并移除 crash init；`crash_log_init` 增加就绪门、失败 return 不置位；UI `checkFS` 改为 查询就绪 → F2 提示 → `SystemFSFormat` → 校验 → `crash_log_init`；`config_init` 只做默认值复位。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` clean build **0 error / 9 warning（=基线）**；`sys` **+624 B（4,657,064 / sha `9BC0C798…`）**、loader 零字节改动；EMU-02 改前基线 `op018-base`（483 行）复现假成功，改后 `op018-final1` **PASS**（484 行、无假成功行）；EMU-03 `op018-golden1` **PASS**（250 s、1294 行、串口 `f_mkfs(/) res:0` → `f_mount(/) res:0` → `Crash log system initialized`、两帧 0.0000）。
- **门禁**：编码门禁 `encoding gate: OK (351 firmware files…)`；`git diff --check` 通过；真机无新增项（保持 32）。
- **残余**：格式化失败分支（`Format failed, the flash is not writable.`）与 `Crash log system not ready` 文案在 EMU 流程中不可达（fixture 未格式化→F2 后格式化成功），仅静态保证；未格式化启动串口出现两次 `f_mount(/) res:13`（main_thread + checkFS 防御性重试，属预期噪音）。


## 27. EMU 可验证批（2026-12-11）：OP-019 崩溃日志故障路径加固

- **动机**：崩溃路径是唯一在系统已不可信时仍要执行的日志代码：改前 `CrashLog.c:75-91` 取当前 SP 后直接 `memcpy` 256 B，无 RAM 窗口校验（越界/回绕会在故障处理中二次 fault，丢失现场）；`:187`/`:191`/`:202` 的 `f_write` 与 `:206` 的 `f_close` 返回值全部丢弃且无 `f_sync`（卷满/卡拔出时静默截断仍报 saved）；`:141` 在故障上下文无条件进文件系统（`FF_FS_REENTRANT=1` 非递归互斥，可能死锁 3000 tick 或写坏卷）；`crash_handler` 无重入保护。
- **修复**（`e6e4c71`，2 文件 **+155/−31**）：新增 `crash_log_capture_stack()`（`sp==0`/低于 `RAM_BASE`/越过 `OnChipMemorySize` 窗口拒绝、长度 clamp、上限 256）并按故障 SP 采样；`crash_log_init` 仅在非故障上下文调用；故障上下文只写 RAM 环形缓冲 + 串口（`Crash log kept in RAM (fault context; filesystem not touched)`）；全部 `f_write`/`f_sync`/`f_close` 检查返回值与字节数，short write/sync 失败返回 false；littlefs 分支同构加固；`crash_handler` 重入守卫（已置位则停住 CPU）。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` clean build **0 error / 9 warning（=基线）**；`sys` **4,657,064→4,657,856（+792 B）**、`sys.elf` text 4,653,315 / data 4,532 / bss 27,856 / dec 4,685,703；loader 全产物逐字节不变（`rom.bin` 96,600 / `rom.elf` 94,484/2,116/387,520/484,120）；`OSLoader.sb` 96,832 B、`verify_sb: OK (6052 blocks)`（其 sha 随 elftosb 打包信息变化，属既有行为）。
- **宿主 A/B**（`out/op019/host/`：同一真实 `CrashLog.c` + FatFs stub，仅替换 3 行 ARM 内联汇编）：改前 13 项 PASS（记录缺陷：无 `f_sync`、短写/同步失败被接受、故障上下文进 FS）、改后 20 项 PASS（SP 边界 4 项拒绝、末端 clamp 8 B、正常保存 `f_sync`=1、短写/同步失败拒绝、故障上下文 FS 调用 1→0）；两树均 `RESULT PASS (failures=0)`。
- **门禁**：EMU-02 `op019-final1` **PASS**（484 行、Booting 2/SystemBooting 1/STATUS 6/VMEnable 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sha `303c67bc…`）；EMU-03 `op019-golden1` **PASS**（250 s、1310 行、2 帧、`t=200`/`t=230` ratio 0.0000）；编码门禁 `encoding gate: OK (351 firmware files…)`；`git diff --check` 通过；真机无新增项（保持 32）。
- **残余**：故障后日志只留 RAM（复位即失，需抓串口）——刻意的安全取舍；littlefs 分支未编译（仅语义 parity）；宿主 stub 的 FatFs 行为简化，不覆盖 NAND 时序/并发。

## 28. EMU 可验证批（2026-12-12）：OP-015 显示层边界与面板等待加固

- **动机**：显示层同时接收客态 SWI（`llapi.c:485-527`）与内部 UI 的矩形/字符串请求，但 `DisplayReadAreaInternal` 的 4096 上限在 32 位乘积回绕下可被绕过（`display_up.c:112-133`）；`innerDispHLine/VLine` 不判 `malloc` 且 `VLine` 缺 `y1<y0` 早退（`:280-295,373-381`）；`DISPOPA_PUT_CHAR/PUT_STR` 用 `c-0x20` 与 `fontSize*n` 索引字模，控制字符/大字号可越界读（C22/C23）；`DisplayBoxBlock/FillBoxBlock` 忽略 `disp_wait_done()` 超时（C25）；`stmp_lcdif.c` 12 处面板等待忽略返回值、`portDispFlushAreaBuf` 上界检查过宽（C26）。
- **修复**（`a9323c1`，3 文件 **+173/−73**）：面板边界宏 `DISP_PANEL_MAX_X/Y` + `disp_rect_in_panel()`/`disp_glyph_index()` 统一入口校验（读/刷/线/块/字符）；`DisplayPutStr` 判 NULL、截断 32 字符、`malloc(len+1)`+`memcpy`；`innerDisp*` 判空 + `VLine` 补反向早退；`PUT_CHAR` 字号限 1..16、stride 16；`PUT_STR` 截断、非法字形用空格、行步长修正；`default` 释放 `pars`；`LCDIF_WaitTrue()` 把 12 处等待改为 `(void)driverWaitTrueF`（超时经既有 `g_lcd_wait_to_cnt`/`LCDWaitTO` 暴露，不中止传输）；`portDispReadBackVRAM/FlushAreaBuf` 上界收紧为 `x<=255,y<=128`；`driverWaitTrueF/FalseF` 改时间预算语义（`portMAX_DELAY` 无限等待不变）。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` clean build **0 error / 9 warning（=基线）**；`sys` 4,657,856 B **逐字节不变**（sha `303c67bc…`）、`rom.bin` 96,600→**96,852 B**（sha `a44b9109…`）、`rom.elf` text 94,736 / data 2,116 / bss 387,268；宿主 A/B（真实 `display_up.c` + RTOS/port stub，32 位）改前 3 例崩溃 + 7 例违规 → 改后 **17/17 PASS**（含 `putstr_long` 截断、`vline_rev`/`putchar_ctrl` 丢弃、`fillbox_tall` 仅 129 行、`boxblock_timeout` 计数）。
- **门禁**：EMU-02 `op015-final2` **PASS**（90 s、484 行、Booting 2/SystemBooting 1/STATUS 6/VMEnable 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sha `303c67bc…`）；EMU-03 `op015-golden3` **PASS**（250 s、1297 行、2 shots、`t=200`/`t=230` ratio 0.0000）；编码门禁 `encoding gate: OK (351 firmware files…)`；`git diff --check` 通过。
- **残余**：非法矩形/控制字符改为丢弃（不裁剪），合法但超宽字符串按面板/32 字符截断——均为确定性降级；面板等待超时不中止传输（与旧行为一致，仅可观测）；宿主 stub 简化了 LCDIF 时序，不覆盖真实面板寄存器/DMA 竞争。

## 29. EMU 可验证批（2026-12-12）：OP-033 缺页/页表 TLB flush 合并

- **动机**：审计 `audit/02-summary.md:157` 判定 boot 期 9,216 次 TLB flush；源码复核显示 `OSLoader/VmMgr/mmu.c` 改前 `:359`/`:429` 的 `mmu_unmap_page`/`mmu_map_page` 每次 PTE 更新都无条件 `mmu_invalidate_tlb()`（单条 `MCR p15,0,r0,c8,c7,0` 全局失效），故 boot 期 `vmMgr_ReleaseAllPage()` 的 6,144（VROM）+3,072（VRAM）次逐页 unmap = 9,216 次 flush；运行期缺页每次 unmap+map+收尾 = 2~3 次 flush。
- **修复**（`241f1e9`，3 源码文件 **+43/−16** + 设计文档 249 行，共 4 文件 **+292/−16**）：`mmu.c` 把两函数拆为 `static int mmu_*_inner()`（只改 PTE，成功 1 / seg0 错误 0）+ 新增 `mmu_unmap_page_noflush()`/`mmu_map_page_noflush()`，原 `mmu_*_page()` 改为「inner 成功才 flush」，默认即时 flush 语义不变；`mmu.h` +2 原型；`vmMgr.c` 9 处（`ReleaseAllPage` 两循环、VROM/VRAM/写缺页 unmap+map）改 noflush，flush 收敛到各路径原有末尾 1 次（boot 循环后由原 `mmu_invalidate_tlb()` 收尾）。
- **证据**：TEMP 插桩 A/B（`out/op033/temp-instrument.patch`，各 3 次，不入提交）boot 期 TLB flush **9,218→2（−9,216，−99.98%）**、`vmMgr_ReleaseAllPage()` **76,306→13,912 µs 中位（−62,394 µs，−81.8%，5.5×）**、VROM 循环 49,968→7,974 µs、VRAM 循环 27,663→4,849 µs；boot 墙钟 A/B 中位 VME→SysBooting 23.99→23.58 s、QEMU→STATUS 48.44→47.72 s，组内散布 0.9~1.6 s，**判定不可分辨**（预期 62.4 ms≈0.13%）。固定 `SOURCE_DATE_EPOCH=1700000000` clean build **0 error / 9 warning（=基线）**：`sys` 4,657,856 B **逐字节不变**（sha `303c67bc…`）、`rom.bin` 96,852→**96,948 B**（sha `9d463b1a…`）、`rom.elf` text 94,832 / data 2,116 / bss 387,172 / dec 484,120（RAM 净 0，bss −96）。
- **门禁**：EMU-02 `lead-op033-emu02` **PASS**（90 s、117 行、Booting 2/SystemBooting 1/STATUS 1/VMEnable 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sha `303c67bc…`）；EMU-03 `lead-op033-emu03` **PASS**（250 s、663 行、shots 2、`t=200`/`t=230` ratio 0.0000）；`git diff --check` 通过（Lead 合并时修掉文档 EOF 多余空行）；编码门禁 `encoding gate: OK (351 firmware files…)`；真机计数仍 32（无新增项）。
- **残余**：未落地 (b) VROM 整扇区读（EMU 的 NAND 读为宿主内存模拟、boot 窗口缺页计数为 0，收益不可量化）、(c) 页缓存哈希/首次写双缺页（LRU 双维护 + FTL 写回掉电一致性风险高，仅记录方向）；延迟 flush 的正确性论证依赖「缺页任务串行 + 恢复任务前必 flush」，真机刷机验证仍属待验证；boot 期收益在宿主噪声内不可分辨。

## 30. 写路径批（2026-12-12）：OP-035 文件系统写放大收敛与写错误分层

- **动机**：`audit/02-summary.md:159` 的「错误可诊断」项 + KhiCAS 保存路径写放大。源码复核（base `27ecbe8`）：`khicas_stub.cpp:702-708` 每个 `Bfile_WriteFile_OS` 在 `f_write` 后无条件 `f_sync`（脚本保存 `main.cc:149-163` 每次 2 次写→2 次完整提交）；`diskio.c:101-110` 的 `CTRL_SYNC` 调 `ll_flash_sync()` 后**无条件** `RES_OK`；`disk_read/disk_write` 把 LLAPI 任何非 0 折叠成 `RES_PARERR`；loader `LL_SWI_FLASH_SYNC/TRIM` 丢弃 `FTL_Sync/FTL_TrimSector` 返回值，且两函数在 `sys_llapi.h:59,61` 声明为 `void`——FTL 失败在 ABI 上不可返回。
- **修复**（`9f73684`，5 源码文件 **+103/−18**；docs `3e766f7` = `audit/03-design-OP-035.md` 186 行）：①`sys_llapi.h:59,61`/`sys_llapi.c:62,63` 两 SWI 声明 `void→int`；②`llapi.c:643-651` trim 把 `FTL_TrimSector` 结果写入 `*currentCall.pRet`（即 SWI 保存的 r0，`OSLoader/vectors.c:208`）、越界分支置 `(uint32_t)-1` 并 `INFO(...FAIL:%d)`；③`llapi.c:665-671` `LL_SWI_FLASH_SYNC` 写回 `FTL_Sync()` 结果；④`diskio.c:57-60,82-84` 读写失败由 `RES_PARERR`（参数错误）纠正为 `RES_ERROR`（`FR_DISK_ERR`）并打印 `err/result,sector,count`；⑤`diskio.c:103-109` `CTRL_SYNC` 检查 `ll_flash_sync()` 非 0 → `RES_ERROR`；⑥`diskio.c:115-121` `CTRL_TRIM` 逐扇区检查返回值（FatFs 三处 `CTRL_TRIM` 调用均忽略返回值，故无行为变化，仅可观测）；⑦`khicas_stub.cpp:587-611` 新增 `BF_SYNC_MAX_BYTES=4096`/`BF_SYNC_MAX_AGE_MS=500` 与 `bf_sync_fp/pending/t0` + `bf_sync_flush()`；`763-782` 删除每写必 `f_sync`，改为句柄切换/超龄/pending≥4096/写失败时 flush；`730-740` `Bfile_CloseFile_OS` 作为提交点先 flush 再 `f_close` 并检查错误；`807-809` `Bfile_DeleteEntry` 先 flush 再 `f_unlink`；`689-694` `Bfile_CreateFile` 删冗余 `f_sync`、`f_expand` 失败补 `f_close`（句柄泄漏修复）。写顺序不变（`f_write` 仍在 `f_sync` 前）。
- **证据**：宿主 stub-FTL A/B（`out/op035/host/ab_result.csv`，仓库未改 `ff.c`/`ffunicode.c` + 自写 stub OS 层 + 512×2048 B RAM 盘，每 `disk_write`=1 次 2048 B 页写，未建模 dhara journal，故为下界）：脚本保存（3 KB+2 B）写调用/扇区 7→5（−28.6%）、sync 2→1（−50%）；64×64 B 突发 131→5（−96.2%）；256×64 B 521→17（−96.7%）；单写 3 KB、5 KB+2 B、12 KB+2 B、600 ms 间隔与双句柄交替 5 例不变（策略边界生效）。
- **门禁**：固定 `SOURCE_DATE_EPOCH=1700000000` clean build **0 error / 9 warning（=基线）**；canonical 重建 `sys` 4,657,856→**4,658,472 B**（+616，sha `083633a120d09eb598356cd4bec42dfc4399fb3647b934352287f8837c29497a`）、`rom.bin` 96,852→**97,040 B**（+188，sha `0d722293872e4a07d71c132e60cabb9674aef6327236e6c82ba6fbb4d467e7b7`）、`rom.elf` text 94,924 / data 2,116 / bss 387,080 / dec 484,120（总 dec 不变）；EMU-02 `lead-op035-emu02` **PASS**（90 s、465 行、Booting 2/SystemBooting 1/STATUS 6/VMEnable 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sha `083633a1…`、head `3e766f7` dirty=false），复跑 `lead-op035-emu02b` **PASS**（455 行）；EMU-03 `lead-op035-emu03` **PASS**（250 s、1,231 行、shots 2、`t=200`/`t=230` ratio 0.0000 = changed 0/116289）；`git diff --check` 通过、编码门禁 `encoding gate: OK (351 firmware files…)`；串口行数随 loader 监视任务节拍在历史门禁区间（117/484/663/1297 行）内波动，复跑可复现，无异常 marker，非本改动路径引入。
- **残余**：①掉电窗口——合并后「最后一次 write 到 close 之间掉电」可能丢 ≤4096 B/≤500 ms 的尾部块；正常保存以 close 结束，返回后完整性不变；该窗口 EMU/宿主 harness 均无法验证，需真机掉电测试或用户确认容忍度（`audit/09-device-pending.md` §3 登记为待决策）；②静态 `bf_sync_*` 依赖 KhiCAS FS 胶水层单任务假设（沿用原代码前提；多任务交错时只会更频繁 flush，不会漏 flush 已提交数据）；③CTRL_TRIM 触发策略未改、dhara journal 额外页写未建模（真实写放大需真机页写/擦除计数探针）；④参数 `BF_SYNC_MAX_BYTES`/`BF_SYNC_MAX_AGE_MS` 取值待用户确认；⑤worktree 构建产物（`sys` 4,658,432 B / `rom.bin` 96,912 B）与 canonical 差 40/128 B，源自嵌入源码绝对路径字符串与对齐差异，绝对尺寸/sha 以 canonical 为准；⑥真机刷机验证与掉电实测未执行（状态「待验证」）。


## 31. 内存批（2026-12-12）：OP-036 KhiCAS 1bpp 路径内存收敛

- **动机**：`audit/02-summary.md:42` 把「KhiCAS 虚拟屏闲置 32,512 B」列入内存量化、`:98` 记「KhiCAS 栈 96 KB」。源码复核（base `27ecbe8`）：`kcasporing_gl.c:559-563` 的 `vGL_Initialize()` **无条件** `pvPortMalloc(VIR_LCD_PIX_H * VIR_LCD_PIX_W)` = 32,512 B，即使 `khicas_1bpp==1`；但该缓冲在 1bpp 路径并非完全闲置——它是 `vGL_FlushVScreen()` 里 ≥4 行脏段的行带暂存（逐行 `vGL_expand_row` 展开后一次 `ll_disp_put_area`），**修正了原审计「闲置」表述**；`SysConf.h:37` 的 `KhiCAS_STACK_SIZE (24 * 1024)` 只写 `//(Store in HEAP by malloc();)`，未说明单位是 `StackType_t` 字 = **98,304 B**（24K 字 × 4 B），易被误读为 24 KiB。
- **修复**（`3bdd7d7`，2 源码文件 **+65/−20**；docs `240100b` = `audit/03-design-OP-036.md` 353 行，共 3 文件 **+418/−20**）：①`kcasporing_gl.c:26-33` 新增 `static char vgl_band[4 * VIR_LCD_PIX_W]` = **1,024 B .bss**（静态暂存，不依赖 `pvPortMalloc` 成败）；`vGL_FlushVScreen()` 的 1bpp ≥4 行段由「整段展开进 32,512 B 缓冲 + 1 次 SWI」改为「按 4 行带展开 + 逐带 `ll_disp_put_area`」（`kcasporing_gl.c:166-184`），<4 行段仍走原逐行 `tab[]`；②新增 `vGL_vscreen()`（`kcasporing_gl.c:119-133`）惰性分配整屏 8bpp 缓冲，`vGL_Initialize()` 只在 `khicas_1bpp==0` 时分配（`:563-577`），`vGL_set_pixel`/`vGL_GetPoint`/`vGL_reverseArea`/8bpp flush 全部改为 NULL 安全（`:227-232`、`:258-264`、`:448-462`、`:209-213`）；③`SysConf.h:37` 注释澄清「单位 = StackType_t 字 / 提交 98,304 B」，**值不变**（`configCHECK_FOR_STACK_OVERFLOW==0`，无全路径可信 HWM，按任务约束不缩值）。
- **证据**：关键反例——反汇编 `Libs/libkcasgui.libcpp` 显示 `xcas::Graph2d::ui()` 会临时置 `khicas_1bpp=0` 再走 `Bdisp_*`，故不能简单「1bpp 不分配」，改惰性分配（设计文档 §1.4/§3.7 二进制证据）；固定 `SOURCE_DATE_EPOCH=1700000000` canonical clean build **0 error / 9 warning（=基线）**：`sys` 4,658,472→**4,658,568 B**（+96，sha `0e2ed5873be82f659ecb0ac88324395c4efbae60d55f51d57d8352e219bf0871`）、`rom.bin` 97,040 B **逐字节不变**（sha `0d722293…`）、`sys.elf` text 4,654,027 / data 4,532 / bss **28,896**（+1,024）/ dec 4,687,455，`vgl_band`@`0x0200aaa8`、`__HEAP_START` `0x0200c0f0` ⇒ **净 guest 堆回收 = 32,512 − 1,024 = 31,488 B（96.9%）**；TEMP 探针（不提交，`out/op036/`）：`vGL_Initialize` 堆增量 **40,048→7,528 B**、`_sbrk(0)` **+32,768→0**、8bpp 瞬态 `SetPoint/GetPoint` 读回正常；KhiCAS 1.6 横幅帧 sha `38bb176c…` 在 v1/最终/探针 3 个构建 **逐字节相同**（worker 实测），串口 `KhiCAS STACK ADDR:02030b30`、`/xcas/session` 正常打开；栈 HWM 763 字 / 24,576 字 ⇒ 峰值 3,052 B（3.1%），仅覆盖横幅/空闲文本路径。
- **门禁**：EMU-02 `lead-op036-emu02` **PASS**（90 s、464 行、Booting 2/SystemBooting 1/STATUS 6/VMEnable 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sys sha `0e2ed587…`、image sha `bff2d6c80853251ebec354804bb3d5de1b42b3b385c3c1954001e15cbf1ee04d`、head `240100b` dirty=False）；EMU-03 `lead-op036-emu03` **PASS**（250 s、1,238 行、shots 2、golden `desktop2` ok、`t=200`/`t=230` ratio 0.0000 = changed 0/116289、markers 全 0、STATUS 20）；`git diff --check` 通过、编码门禁 OK；真机计数仍 32（未新增条目）。
- **残余**：①`vGL_vscreen()` 惰性分配非原子（沿用 KhiCAS 单任务假设；若两任务并发首次进入 8bpp 路径，理论上可重复分配，泄漏上限 32,512 B、不崩溃）；②低内存下 Graph2d 改为静默不刷新（改前是 KhiCAS 启动失败）——可接受降级，列为真机 D-17/D-27 抽检观察点；③整帧全脏 SWI 1→32 次（每次载荷 1,024 B，总拷贝字节不变；若显示统计敏感可把 `VGL_BAND_ROWS` 调 8/16，净回收变 30,464/28,416 B）；④`#if SCALE_ENABLE` 死块（`kcasporing_gl.c:577-587`）与 `screen_1bpp` 硬编码指针/`pvPortFree` 死路**保持原样**（改前既有，归 OP-020）；⑤栈仍 98,304 B，缩值待真实 CAS 运算后 HWM 复测；⑥host 桩 A/B 未做（模板目录不存在），以「源码可达性表 + ARM 符号/尺寸 + EMU 真实堆/SWI 探针」替代（设计文档 §3.6）；⑦KhiCAS 功能冒烟由 worker 用仓外 `out/op036/emu03p.py` + 格式化镜像完成，Lead 未复跑（依赖约 5 min 格式化行程），EMU-03 golden 扩容到 KhiCAS 帧（E-03）仍待单独评审后用 `--update-golden`；⑧真机刷机验证与低内存 Graph2d 行为仍待验证。

## 32. 发布批（2026-12-12）：OP-029 选项 B 发布 SHA-256 清单与 unsigned 声明

- **动机**：§29/OP-029 决策分析（`4a62c77`）实测证明 SB 容器仅由公开全零密钥（`elftosb -z`）保护、任何人持该工具可完整重打包且伪造镜像通过全部可用校验，「已签名/已加密」表述不成立；发布流程缺少「下载后可核对完整性 + 明确 unsigned」的机制。用户 2026-12-12 决策：Q1 不要求抗 T3、Q2 采用选项 B、Q3 不写 OTP。
- **修复**（`881af96`，5 文件 **+104/−0**，0 固件源码改动）：新增 `Script/gen_release_manifest.cmake`（`sha256sum -c` 兼容清单，含 development/UNSIGNED 警告、`elftosb -z` 零密钥说明、`commit:`/`built-at:`、SB 随机 DEK 备注、尾部字节数）；根 `CMakeLists.txt` 新增**非默认** target `release-manifest`；`README.md`/`README_en.md` 安装节前加「签名状态（2026-12-12）」提示块；`build.yml` 新增清单生成步骤，发布附件与分支 artifact 均包含 `build/release-manifest.sha256`。验证中发现并修复 CMake list 分隔符缺陷（头部注释含 `;` 被拆行导致 `sha256sum -c` 报格式警告）。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` clean build **0 error / 9 warning（=基线）**；`sys` 4,658,568 B sha `0e2ed587…`、`rom.bin` 97,040 B sha `0d722293…` 与 OP-036 canonical **逐字节一致**（本 OP 不动固件产物）；`OSLoader.sb` 97,264 B sha `03502509…`（随机 DEK）；manifest `sha256sum -c` **3/3 OK** 无警告；`git diff --check` 通过、编码门禁 OK（351 files）。
- **门禁**：EMU-02 `lead-op029b-emu02` **PASS**（90 s、473 行、Booting 2/SystemBooting 1/STATUS 6/VMEnable 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sys sha `0e2ed587…`、image sha `bff2d6c8…`、head `881af96` dirty=False）；真机计数仍 32（无新增项）。
- **残余**：清单不提供认证/机密性（Q1 已接受）；`OSLoader.sb` 每版随机 DEK/pad 哈希不同（已注明仅参考）；CI 步骤未在本地 runner 复跑（验证的是等价命令）；清单可信度依赖发布渠道（HTTPS/账号）安全。

## 33. 定时批（2026-12-12）：OP-023 定时器 IRQ 队列满时丢弃而非阻塞

- **动机**：`OSLoader/LowLevelAPI/llapi.c:159` 的 `tickTimer()` 在 `LLIRQ_Queue` 满后仍以 `portMAX_DELAY` 阻塞投递，定时器回调被队列消费者节拍绑架——消费者停转时 tick 注入冻结（基线实测冻结）。
- **修复**（`76e8d22`，2 源码文件 **+11/−2**；docs `7578d2d` = `audit/03-design-OP-023.md` 198 行）：①`llapi.c:144` 新增 `volatile uint32_t g_tick_skip_cnt`（`OP039_ENABLE` 下统计丢弃次数），`llapi.c:159-166` 将 `xQueueSend(LLIRQ_Queue, &curIRQ, portMAX_DELAY)` 改为 timeout 0，满队列即丢弃并计数；②`start.c:95` 增加 `extern`，`start.c:1010` 的 Queue Stats 追加 `IRQFul:%lu`，溢出在既有串口观测块可见。
- **证据**：TEMP 注入（不提交）消费者停转 + 队列填满：基线 `TickGen` 83→83 冻结；修复后 121→326（**+205**），`IRQFul` 同步 +205（**1:1** 对应丢弃数）——丢帧替代阻塞且计数可观测。
- **门禁**：worker EMU-02 `op-023-emu02` PASS（117 行）、EMU-03 `op-023-emu03` PASS（golden `desktop2` 两帧 ratio 0.000000、crop 22,190,553,409）；Lead 合并后 canonical 重建与批级双门禁见 §37。
- **残余**：串口 Rx/Tx 通知（`start.c:671` `tud_cdc_rx_cb` → `llapi.c:201`；`llapi.c:210`）仍为 `portMAX_DELAY`（改前既有，未纳入本 OP）；`LLIRQ_Queue` 深度 32 未调；`IRQFul` 仅在 `OP039_ENABLE` 下可见；真机 tick 节拍长期观测待验证。

## 34. KhiCAS 批（2026-12-12）：OP-020 KhiCAS 桩层野指针 free 与返回值反转修正

- **动机**：`khicas_stub.cpp` 三处手工缺陷——`file_exists` 成功路径未 `f_close`（`:584`）、`Bfile_ReadFile_OS` 的 `fr` 未初始化即参与判断（`:823`）、`memory_load` 以 `if(!fr)` 进入失败分支却释放并返回 NULL（`:1020`，成功读取反而返回 NULL）；`kcasporing_gl.c:570,580` 对固定 VRAM 指针 `screen_1bpp=(char*)0x02000000` 做 `vPortFree`（野指针 free）。
- **修复**（`01d8402`，2 文件 **+3/−4**；docs `4c06499` = `audit/03-design-OP-020.md` 174 行）：①`file_exists` 成功分支补 `f_close`；②`Bfile_ReadFile_OS` 改为 `FRESULT fr = FR_OK;` 初始化；③`memory_load` 判定改为 `if(fr != FR_OK)`（仅失败时释放并返回 NULL）；④删除两处对固定 VRAM 指针的 `vPortFree`。
- **证据**：worktree 构建 `sys`/`rom.bin` 与基线**逐字节不变**（0 产物增量，纯缺陷路径修正）；EMU-02 `op-020-emu02b` PASS（114 行）、EMU-03 `op-020-emu03` + golden 两帧 0.0000、另做 KhiCAS 300 s 功能冒烟 PASS（`/xcas/session` 保存与退出正常，退出画面 ratio 0.001462 = OP-009d 基线）。
- **门禁**：worker 双门禁 + 功能冒烟 PASS；Lead 合并后 canonical 与批级双门禁见 §37（本 OP 不改变产物字节）。
- **残余**：`lfs` 分支同构 `if(!fr)` 未改（不参与编译）；`fSize==0` 时 `FIL` 句柄泄漏未处理；`Bfile_*` 其余缺陷未穷举；无 OOM 注入验证（改动路径不新增分配，风险上限已评估）。

## 35. 安全批（2026-12-12）：OP-014 慢 SWI 参数校验（SET_CONTEXT / DISPLAY_FLUSH / MEM_PHY_INFO）

- **动机**：三个慢 SWI 直接信任 guest 指针/矩形——`SET_CONTEXT` 整帧 17 字从 guest 指针读取、`DISPLAY_FLUSH` 面板坐标可越界、`MEM_PHY_INFO` 出参可写 loader RAM；无对齐/范围/权限校验，恶意或被破坏的 guest 坐标即可写 loader 内存（`llapi.c:384-403,510-519,718` 区域）。
- **修复**（`cc91457`，4 文件 **+96/−3**；docs `3ff7b19` = `audit/03-design-OP-014.md` 370 行）：①新增 `OSLoader/LowLevelAPI/llapi_validate.h:1-54` 纯谓词集 `llapi_ptr_aligned`/`llapi_range_no_wrap`/`llapi_guest_words_ok`/`llapi_guest_buf_ok`/`llapi_disp_rect_ok`；②`llapi.c:415-423`（SET_CONTEXT）校验 17 字源帧对齐、guest 映射、非 loader RAM；`llapi.c:521-543`（DISPLAY_FLUSH）先校验矩形再校验 need 缓冲；`llapi.c:743-753`（MEM_PHY_INFO）两出参要求 `PERM_W`、失败时 `*currentCall.pRet=0`；③`OSLoader/HAL/display_up.h:15-19` 上移 `DISP_PANEL_MAX_X/Y` 供校验与驱动共用，`display_up.c:86` 改用同一常量。
- **证据**：仓外 ARM harness A/B（不提交）：基线放行 19 条非法向量（越界写/未对齐/loader 地址），修复后 **0**；12 条合法向量两臂均接受（无误杀）。
- **门禁**：worker EMU-02 `op-014-emu02` PASS（116 行；guest 早期 `ll_mem_phy_info` 仍被接受，`Allocate MEM:10/276 KB`）、EMU-03 `op-014-emu03` + golden PASS（两帧 0.0000）；Lead 合并后 canonical `rom.bin` +256 B、批级双门禁见 §37。
- **残余**：`LL_SWI_RESTORE_CONTEXT`（`llapi.c:384-403`）同构缺口未修（guest 栈帧反向写）；vmMgr 仅校验范围末字节权限，未逐页校验中段；谓词覆盖「形状」不覆盖语义自洽性。

## 36. 图形批（2026-12-12）：OP-016 SimpShell 退格下溢与控制台按键映射

- **动机**：`UICore.h:832-841` 的 `SimpShell::puts()` 处理 `'\b'` 用 `cx--; if(cx<0)cx--;`，而 `cx` 为无符号——`cx<0` 恒假，首列退格把 `cx` 回绕成 4 GiB 级偏移并写 `&lin[7]-1`（列 41 越界）；`UICore.cpp:1007-1012` 控制台键表把 `KEY_MATH` 映射为 `"\b"`、`KEY_BACKSPACE` 映射为 `"\x7F"`，语义错位（MATH 触发退格、Backspace 画字形）。
- **修复**（`714a7a1`，2 文件 **+15/−9**；docs `3c3ecda` = `audit/03-design-OP-016.md` 261 行）：①`UICore.h:832-848` 改为 `if(cx>0)cx--; else if(cy>0){cy--;cx=CONSW-1;}`（上移一行末列，物理删除语义）；②`UICore.cpp:1007-1014` 键表 `KEY_MATH`→`""`、`KEY_BACKSPACE`→`"\b"`。
- **证据**：反汇编证明改前无符号比较恒假、改后为真实边界比较；host 纯逻辑 A/B 20,000 条随机序列：越界写 **10,701→0**、错格写 **12,820→0**；EMU 面板注入 A/B：基线按 MATH 后字形落 line6 col41（即 `&lin[7]-1`），修复后落 line7 col0（换行退化正确）。
- **门禁**：worker EMU-02 `op-016-emu02` PASS、EMU-03 golden 0.0000；Lead 合并后 canonical `sys` +40 B、批级双门禁见 §37。
- **残余**：`puts()` 每次 refresh 重绘全 12 行的闪烁为改前既有（另案）；`put()` 普通分支仍把 `0x7F` 画为字形（未纳入）；D-24 真机目视待验证。

## 37. 离线批 2（2026-12-12）：OP-023/020/014/016 合并、canonical 与双门禁汇总

- **动机**：离线批 2 四项独立分支完成后按阶段 4–6 收口：rebase 到当前主干 → ff-only 合并 → canonical 重建 → EMU-02/EMU-03 双门禁 → 文档留痕（阶段门控要求逐项实测，不以 worker 证据替代批级门禁）。
- **合并**：依次 `git rebase --onto` + 主树 `git merge --ff-only`：`7578d2d`（OP-023）→ `4c06499`（OP-020：`01d8402`/`4c06499`）→ `3ff7b19`（OP-014：`cc91457`/`3ff7b19`）→ `3c3ecda`（OP-016：`714a7a1`/`3c3ecda`）；HEAD `3c3ecda`、**129 commits ahead** of `af62335`；批内 13 文件 **+1,128/−18**（9 代码文件 +125/−18、4 设计文档 +1,003）。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` canonical clean build **0 error / 9 warning（=基线）**：`sys` 4,658,608 B sha `511e631d040b73c15b506ec6bfa30f6ee2e022f7df8d52c458ac5a4a7f1f4957`（较 `34b2fb1` **+40 B**）、`rom.bin` 97,340 B sha `6fbb7586ef5ba4ec88dd00e25b5fd66a42d899799d2804b114b1973183ce0813`（**+300 B** = OP-023 +44 + OP-014 +256）；`sys.elf` text 4,654,067 / data 4,532 / bss 28,896 / dec 4,687,495；`rom.elf` text 95,224 / data 2,116 / bss 386,780 / dec 484,120；`git diff --check` 与编码门禁通过。
- **门禁**：EMU-02 `lead-batch1-emu02` **PASS**（90 s、serial 116 行、`Booting…` 2 / `System Booting…` 1 / `SYSTEM STATUS` 1 / `Virtual Memory Enable.` 1、panic/timeout/psense/noSystem/interrupted 全 0）；EMU-03 `lead-batch1-emu03` **PASS**（250 s、serial 165 行、shots 4、golden `desktop2` ok、max_ratio 0.005、distinct_frames 3、markers 全 0、STATUS 2）；产物 `out/emu02/runs/lead-batch1-emu02`、`out/emu03/runs/lead-batch1-emu03`。
- **残余**：真机计数仍 32（本批未新增）；OP-020 无 OOM 注入、OP-014 `RESTORE_CONTEXT` 缺口、OP-016 闪烁与 `0x7F` 字形、OP-023 串口通知阻塞与队列深度均留待后续批；worker 的 KhiCAS 功能冒烟未由 Lead 复跑（依赖约 5 min 格式化镜像行程，沿用 worker 证据）。

## 38. 安全批（2026-12-12）：OP-013 `checkAddressValid` 取消 loader-RAM 白名单

- **动机**：`vmMgr_checkAddressValid` 旧实现 `if (address < MEMORY_SIZE) return true;`（`OSLoader/VmMgr/vmMgr.c:696`）无条件放行整个 `[0,0x80000)` loader 私有 SRAM（页池/TLSF/TCB），guest 经 LLAPI 可越权读写宿主关键结构。
- **修复**（`e5ad9d2`，2 文件 **+21/−4**）：新增 header-only 谓词 `llapi_guest_addr_ok()`（`OSLoader/LowLevelAPI/llapi_validate.h:33-39`，判非零/不跨 32 位回绕/不落 loader RAM）；`vmMgr.c:696` 改为 `if (!llapi_guest_addr_ok(address, MEMORY_SIZE)) return false;`，原 mapList+perm 校验保留；调用方仅 `llapi.c` 12 处。
- **证据**：仓外 ARM 裸机 + qemu semihosting 75 向量 A/B（`out/op013/harness`）：非法放行 **29→0**，34 条合法向量双门臂全接受，`RESULT:PASS`；canonical clean build 0 error / 9 warning，`sys` 逐字节不变、`rom.bin` 97,308 B（worktree 口径）。
- **门禁**：EMU-02 `op013-emu02` **PASS**（116 行）、EMU-03 `op013-emu03-golden` **PASS**（desktop2 两帧 ratio 0.0000）；批级复验见 §42。
- **残余**：`LL_SWI_GET_CONTEXT`（`llapi.c:377-388`）仍无校验（写原语）、`RESTORE_CONTEXT` 只校验首地址、`FLASH_PAGE_*` 可 uint32 回绕；真机回归登记 09 D-33。

## 39. 定时批（2026-12-12）：OP-022 1 kHz tick reload 按 32.768 kHz XTAL 标定

- **动机**：`portTIMER_TICK_START` 旧 reload 以 `us/32` 计算（`OSLoader/drivers/timer/stmp_timer.c:65-73`），32 kHz XTAL 单点量化叠加 TIMROT 稳态 `FIXED_COUNT+1` 计数，使 1 kHz tick 实测偏快 +2.4%~5.7%（host 名义 +5.70%）。
- **修复**（`9026750`，1 文件 **+19/−1**）：reload 改为 `round(us×32768/1e6)−1`（1 kHz → FC=32）；XTAL 选择与 TIMROT 语义依据 `stmp_timer.c:43-44` 与 EmuGII `stmp3770_timer.c:848-857`。
- **证据**：host A/B 旧 976.58 µs/+2.40% → 新 **1007.0801 µs/992.9697 Hz（−0.7030%）**，为 32 kHz 量化极限（±0.703%）；EMU `EMU-PROFILE` 87 稳态窗中位数 976.5829→**1007.0840 µs/−0.7034%**（与 host 差 0.0004pp）；构建 `rom.bin` +40 B（uint64 libgcc）、`sys` 逐字节不变。
- **门禁**：EMU-02 `op022-emu02-final3` **PASS**、EMU-03 `op022-emu03-final` **PASS**（ratio 0.0000）；批级复验见 §42。
- **残余**：`+1` 稳态语义目前只有 EmuGII 定时器模型支持（真机需实测）；全局 tick 变慢约 3.12%；真机 09 D-34（秒表 10 min 对照，回滚 `counts-1u`→`counts`）。

## 40. 调试治理批（2026-12-12）：OP-024 ISR 阻塞式日志改无锁环 + 热路径限频

- **动机**：7 个 ISR 内共 18 处活跃 `printf/INFO`（`HAL/interrupt_up.c`、`stmp_lcdif.c`、`stmp_power.c` 6 处、`stmp_lradc.c`、`stmp_gpmi.c` ISR+DMA 8 处、键盘 `SysIRQ.c:53`），UART 阻塞直接拉长中断时延；电池报告 3 s、PrintTask 10 s 高频刷屏。
- **修复**（`cef6e4e`，10 文件 **+254/−24**）：`OSLoader/debug.h` +50 / `debug.c` +157 新增 SPSC 32 深事件环（`dbg_isr_log`/`dbg_isr_log_drain`，任务侧单消费者、溢出 `ISRLOG: N event(s) dropped` 可观测），17 处 ISR 打印改投递；键盘 IRQ 改 `g_key_irq_cnt++` 并由 PrintTask 打印；PrintTask 10 s→30 s、电池多行报告 3 s→15 s；PANIC/vectors 故障路径与关键标记保留。
- **证据**：构建 0 error / 9 warning；`rom.bin` 97,324→**98,068 B**（+744，text +744 / bss −744，合计不变）、`sys` **+16 B**；ISR 内活跃 printf 静态计数 **18→0**、`dbg_isr_log` 17 处（`out/op024/isr_printf_count.txt`）。
- **门禁**：EMU-02 `op024-emu02` **PASS**（serial 115→95 行、字节 3,376→2,445、markers 一致、新增 `Key IRQ:1`）；EMU-03 golden 有效跑 `op024-emu03-golden`（`f2@142,200,230,260`、600 ms）t=200/230/260 ratio **0.0000**，base A/B 同参数 0.0000 且行数 173→116、字节 5,524→3,060；批级复验见 §42。
- **残余**：32 深环在风暴+USB Log 挂起时可丢事件（有丢弃行）、延迟 ≤~200 ms、`stub.c` log_buf 任务间竞争为既有、`#ifdef PR_NAND_WR_TIMING_STATUS` 打开时 ISR 仍有阻塞打印、电池粒度下降、"削减空闲唤醒"未实施；真机 09 D-35–D-39。

## 41. 存储批（2026-12-12）：OP-011 FTL sync/clear-all 经 FTL 服务任务串行化

- **动机**：`FTL_Sync` 直接调 `dhara_map_sync`（`OSLoader/HAL/FTL_up.c:405-420`）、`FTL_ClearAllSector` 直接 `dhara_map_clear`，与 FTL 服务任务内的 trim/map 更新并发，journal/map 存在数据竞争（guest `f_sync` × MSC 写）。
- **修复**（`c575789`，2 文件 **+50/−22**）：两者均投递 `FTL_Operates_Queue`（`FTL_SYNC` 分支既存于 `FTL_up.c:320`；新增 `FTL_CLEAR_ALL` 分支调 `dhara_map_clear`），发送与 notify 双 5 s 超时；`ll_flash_sync`/`ll_flash_page_trim` 的 int 返回与 SWI 契约不变。
- **证据**：宿主真实 dhara map/journal + RAM NAND 并发 A/B（每轮 128 guest 写 + 128 MSC 写 + 128 sync ×5 轮）：base **5/5 CORRUPT**（VERIFY_MISMATCH 1,3,7,4,1）→ 修复后 **5/5 CLEAN**、NAND_PROG 384、ERASE 32、错误 0（`out/op011/host-ab.log`）；构建 `rom.bin` +300 B、`sys` 逐字节不变。
- **门禁**：EMU-02 `op011-emu02` **PASS**（115 行）、EMU-03 `op011-emu03-clean` **PASS**（golden ratio 0.0000）；批级复验见 §42。
- **残余**：5 s 超时为新增行为，真机未测；`FTL_ClearAllSector` 为 void，超时仅 warn；EMU 门禁不压测并发（主证据为宿主 A/B）；真机 09 D-40–D-43。

## 42. 离线批 3（2026-12-12）：OP-013/022/024/011 合并、canonical 与双门禁汇总

- **动机**：离线批 3 四项独立分支完成后按阶段 4–6 收口：rebase 到当前主干 → ff-only 合并 → canonical 重建 → EMU-02/EMU-03 双门禁 → 文档留痕。
- **合并**：`opt/op-013-addr-validate` → `opt/op-022-tick-calib` → `opt/op-011-ftl-sync` → `opt/op-024-debug-output`；OP-022 只取代码 `9026750`，设计文档由 worker 的 `03-design-OP-0022.md` 改名为 `audit/03-design-OP-022.md`（`6aaf543`）并丢弃其误改的 `TASKS.md`/`09-device-pending.md`；HEAD **`8f38e15`**、**138 commits ahead** of `af62335`；批内 19 文件 **+1,149/−51**（15 代码 +344/−51、4 设计文档 +805）。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` canonical clean build **0 error / 9 warning（=基线）**：`sys` **4,658,640 B** sha `085adc397ccd6c6da3489eee512242ea7f1de935a4e1b64431f80b876bd5e4f4`（较批 2 **+32 B**）、`rom.bin` **98,436 B** sha `848ed6e27f80de71b258403f9023d88b7acb05bc283b016c3f644264779ac5a0`（**+1,096 B** = OP-022 +40 + OP-011 +300 + OP-024 +744 + OP-013 文本 +12）；`sys.elf` text 4,654,099 / data 4,532 / bss 28,896 / dec 4,687,527；`rom.elf` text 96,320 / data 2,116 / bss 385,684 / dec 484,120；`git diff --check` 与编码门禁通过。
- **门禁**：EMU-02 `lead-batch3-emu02` **PASS**（90 s、serial 98 行、`Booting…` 2 / `System Booting…` 1 / `SYSTEM STATUS` 1 / `Virtual Memory Enable.` 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sys sha `085adc39…`、image sha `1ce4d7da…`）；EMU-03 `lead-batch3-emu03` **PASS**（285 s、serial 116 行、shots 3 / distinct 3、golden `desktop2` t=200/230/260 ratio **0.0000**（changed=0/116,289）、crop `22,190,553,409`）；产物 `out/emu02/runs/lead-batch3-emu02`、`out/emu03/runs/lead-batch3-emu03`。
- **残余**：真机计数 32→**43**（新增 D-33–D-43）；OP-013 `GET_CONTEXT` 缺口、OP-022 真机 `+1` 语义、OP-024 环深度/延迟/空闲唤醒、OP-011 超时与并发压测均留在各自设计文档 §残余；四项均为独立可回滚提交。
## 43. USB 批（2026-12-12）：OP-030 DCD 拔出检测 / EP0 有界等待 / CDC 768 B 分块与 1 B 越界

- **动机**：`OSLoader/drivers/stmp_usbdcd.c:412-420` 的拔出分支整段被注释（`TODO disconnection does not generate interrupt`），`INTR_PORT_CHANGE` 已使能但不处理 CSC，主机拔出后 DCD 永不产生 `DCD_EVENT_UNPLUGGED`；`:595-607` 的 EP0 SETUP 锁存忙等以 3 s 超时并 `printf`，控制器异常时 USB 服务停摆 3 s；`OSLoader/start.c:862-863` 单次写 `256*3` B 而 `CFG_TUD_CDC_TX_BUFSIZE=512`（`OSLoader/Config/tusb_config.h:96-113`），静默丢 256 B；`start.c:1099` 长度 `SYS_LOG_BUFSIZE - log_j + 1` 与 `OSLoader/stub.c:184` `log_i > SYS_LOG_BUFSIZE` 各越界 1 B。
- **修复**（`54598da`，3 文件 +36/−21）：① `stmp_usbdcd.c:77` 新增 `PORTSC1_CONNECT_STATUS_CHANGE = TU_BIT(1)`；`:413-421` 处理 `INTR_PORT_CHANGE`，读 `PORTSC1` RMW ack CSC，`CCS=0` 时 `dcd_event_bus_signal(..., DCD_EVENT_UNPLUGGED, true)`。② `:601-611` 改 `portBoardGetTime_us` 1000 µs 有界 break，去掉 3 s 阻塞与调试打印。③ `:512-523` 先写 `DEVICEADDR=(addr<<25)|BIT(24)` 再 prime EP0 IN status。④ `start.c:862-874` CDC 768 B 分块写并在每块后 flush，连续 100 次零进展丢帧、`vTaskDelay(2 ms)`。⑤ `start.c:1110` 长度 −1、`stub.c:184` 改 `>=`。
- **证据**：设计文档 `audit/03-design-OP-030.md`（159 行）；worktree 构建 `rom.bin` 98,404→98,468 B（**+64 B**）、`ExistOS.sys` 逐字节不变；`0 error / 9 warning`（=基线）。
- **门禁**：EMU-02 `op030-emu02` **PASS**（serial 97 行、失败标记全 0）；EMU-03 `op030-emu03` **PASS**（golden `desktop2` t=200/230/260 ratio **0.0000**）。
- **残余**：真机 6 项（D-44–D-49）：拔出重枚举/UNPLUGGED 上报、DeviceAddr 装载时机、EP0 1000 µs 超时恢复、768 B 大包不截断、日志环 1 B 边界、常规枚举回归。回滚：`git revert 4abc68d 54598da`。

## 44. 时钟批（2026-12-12）：OP-021 PLL/BUSY 有界等待与分频范围校验

- **动机**：`OSLoader/drivers/stmp_clkctrl.c:17-20` `PLLEnable()` 置 POWER 后仅 `portDelayus(20)` 立即返回，不检查 `PLLCTRL1.LOCK`；`setHCLKDivider`/`setCPUDivider` 对 BUSY 位为无界 `while` 轮询，时钟树异常时启动挂死。同时 `CLKCTRL_CPU.DIV_CPU` 为 10 bit、`CLKCTRL_HBUS.DIV` 为 5 bit、`FRAC.CPUFRAC` 仅接受 18..35，旧代码 `llapi.c:496-513` 允许 `CPU_DIV>1023` / `HCLK_DIV>35`，写入被硬件掩码截断（1024→0、33→1，反而**提速**）。
- **修复**（`150073c`，2 文件 +83/−12；验证链 `fb2d7cc`）：① 新增 `clkctrl_wait_hbus_idle` / `clkctrl_wait_cpu_idle`，超时 1000 µs；`PLLEnable` 有界等 LOCK 1 ms，超时返回 `false` 并保持原时钟源继续启动；② `setHCLKDivider` 限 1..31、写前/写后有界等 BUSY；`setCPUDivider` 限 1..1023 并有界等 `BUSY_REF_CPU`；`setCPUFracDivider` 限 18..35；③ `llapi.c` `LL_SWI_CLKCTL_SET_DIV` 拒绝 `CPU_DIV>1023`/`HCLK_DIV>31`；④ `verification/emugii_gate.py` 新增 **opt-in** `--profile`（EMU-PROFILE 时间线，默认关闭时门禁行为不变）。
- **证据**：`portCLKCtrlInit` 默认写值（5 / 4 / true / 2 / 22）逐条未改，canonical `sys` 逐字节相同；EMU-PROFILE A/B：VM→STATUS 19.218→19.323 s（**+0.55%**，在噪声内）；设计文档 `audit/03-design-OP-021.md`（182 行）。
- **门禁**：EMU-02 `op021-emu02` **PASS**；EMU-03 `op021-emu03` **PASS**（ratio 0.0000）。
- **残余**：真机 5 项（D-50–D-54）：默认频率基线/PLL LOCK、冷启动压力、非法分频注入、分频边界、默认功耗。回滚：`git revert a3664df 150073c fb2d7cc`。

## 45. 键盘批（2026-12-12）：OP-017 ON 键采样前移，恢复 ON+Fx 同批组合键

- **动机**：`OSLoader/drivers/input/stmp_gpio.c:221-230` 的 `portKeyScan()` 先扫 10×11 矩阵、后采 ON 键，且 `ChangedKey` 只有单槽；同批按下 ON+K 时矩阵键先占槽，`capt_ON_Key()` 尚未建立组合态，组合键永不生效（先后按 ON→K 正常）。
- **修复**（`672956c`，1 文件 +13/−8）：把 ON 采样/占槽块整体前移到矩阵循环之前（纯顺序调整 + 注释）；矩阵键变化被抢占时不丢失——`key_matrix_last` 仅在上报时同步，下一扫描重试（延迟 1 次约 20 ms）。单键路径与事件语义不变。
- **证据**：A/B（EmuGII，同批按住 3 s）：ON+F5 同批 ratio 0.012852/0.012774/0.012858（仅 File Manager，无菜单）→ 修复后 **0.174811×3**（Device Maintenance Menu，截图已核）；ON→F5 先后按 1.2 s 0.175121/0.174395 → 0.174606×3（无回归）；Key Stats 同批段 4/4/0、先后段 8/8/0，`Ovf=0`；`rom.bin` 98,404 B 两侧、`sys` 逐字节同一（仅函数重排）。设计文档 `audit/03-design-OP-017.md`（159 行）。附带澄清：02-summary 原「ON 未取反=缺陷」在 EmuGII 模型下是假阳性（模型高有效与固件取 `DIN0 bit14` 一致），真机极性仍待 D-55。
- **门禁**：EMU-02 `op017-emu02` **PASS**（97 行）；EMU-03 `op017-emu03` **PASS**（291 行、shots 2、t=200/230 ratio 0.0000）。
- **残余**：风险低（仅 loader 顺序调整，无 RAM/ROM 增量、无 ISR/DMA/Cache 面）；真机 5 项（D-55–D-59）：「ON 释放+组合键按下」同扫描（≤20 ms）边缘退化为普通按下；单槽 ChangedKey 既有丢键行为未扩大未修复。回滚：`git revert 11726ec 672956c`。

## 46. 调度批（2026-12-12）：OP-034 ll_enable_irq 临界区快路径与 tick 丢失补偿

- **动机**：`ll_enable_irq()` 走慢 SWI 队列 → `LLAPI Svc` 任务 suspend/resume 并强制一次调度，仅为改一个 loader 侧标志；`tickTimer` 在 guest 关键区（`!vm_enable_irq`）或 32 深 `LLIRQ_Queue` 满时直接丢弃 tick（`llapi.c:163-171`），guest 时间在每次关中断突发后落后真实时间。
- **修复**（`82a6f09`，5 文件 +114/−8）：① `OSLoader/Config/FreeRTOSConfig.h` 新增 `OP034_ENABLE`（默认 1，0=上游行为）；② `llapi.c` 新增 owed tick 计数（上限 **64** tick=640 ms 防追帧 livelock）与 `g_tick_replay_cnt`/`g_tick_lost_cnt`；`tickTimer` 在队满或 `!vm_enable_irq` 时 `llapi_tick_owe()`；`LLIRQ_task` 仅在队列空闲时重放 owed tick（真实 IRQ 优先）；新增 `LLAPI_SetVMIRQEnable()` 直接写 `vm_enable_irq`；`LLIRQ_ClearIRQs` 清空 pending；③ `OSLoader/vectors.c:197-207` SWI 入口拦截 `LL_SWI_ENABLE_IRQ` 快路径（在 SWI 异常内、host 中断屏蔽下写，对 `tickTimer`/`LLIRQ_task` 原子），慢路径保留为 fallback；④ `OSLoader/start.c` 打印 `Tick Stats: Pend/Rep/Lost`。
- **证据**：`ll_enable_irq` 慢路径分发 → **0**；tick 180 s 压测：基线 `TickGen 772 / IRQFul 40`（丢 40）→ 修复 `Rep 43 / Lost 0`；EMU-03 正式串口 `Tick Stats: Pend:0 Rep:24 Lost:0`；`rom.bin` 98,404→98,772（**+368 B**）、`bss` +3,728 B（4 KiB 页对齐填充，真实新增全局 12 B；SRAM 用 **488,216/524,288=93.1%**，余 36,072 B）、`sys` 逐字节不变；设计文档 `audit/03-design-OP-034.md`（238 行）。
- **门禁**：EMU-02 `op034-emu02` **PASS**（99 行）；EMU-03 `op034-emu03` **PASS**（ratio 0.0000）。
- **残余**：guest per-task nesting 未实施（现状 nesting 已随任务栈保存，再改回归面大）；真机 5 项（D-60–D-64）：临界区压测不积压、时间漂移、并发无丢中断、睡眠唤醒、30 min 长稳。回滚：`git revert e27a5bd 82a6f09`。
## 47. 离线批 4（2026-12-12）：OP-030/021/017/034 合并、canonical 与双门禁汇总

- **动机**：离线批 4 四项独立分支完成后按阶段 4–6 收口：修正设计文档文件名 → 在各自 worktree 内 rebase 到当前主干 → ff-only 合并 → canonical 重建 → EMU-02/EMU-03 双门禁 → 文档留痕。
- **合并**：顺序 `opt/op-030-usb-dcd` → `opt/op-021-clk-lock`（含 EMU-PROFILE 验证链 `fb2d7cc`）→ `opt/op-017-key-on` → `opt/op-034-crit-sched`；四个 worker 设计文档 `03-design-OP030/021/017/034.md` 统一改名为 `audit/03-design-OP-030/021/017/034.md`（各自 worktree 内 `git mv` + `--amend`）；后三项在各自 worktree 内 `git rebase --onto <当前主干> 76bb3be` 后由主树 ff-only 合并（分支被 worktree 占用，不能在主树直接 rebase）。HEAD **`e27a5bd`**、**148 commits ahead** of `af62335`；批内 14 文件 **+1,096/−53**（10 代码 +358/−53、4 设计文档 +738）。
- **证据**：固定 `SOURCE_DATE_EPOCH=1700000000` canonical clean build **0 error / 9 warning（=基线）**：`sys` **4,658,640 B** sha `085adc397ccd6c6da3489eee512242ea7f1de935a4e1b64431f80b876bd5e4f4`（四项均只改 loader，**与批 3 逐字节相同**）、`rom.bin` **98,972 B** sha `79f3c2cd5fff63d604311dab2878b93d01d492af733cac4a3f3fa7facbf2bdc4`（**+536 B** = OP-030 +64 + OP-017 0 + OP-034 +368 + OP-021 +104）；`sys.elf` text 4,654,099 / data 4,532 / bss 28,896 / dec 4,687,527；`rom.elf` text 96,856 / data 2,116 / bss 389,244 / dec 488,216；System Symbol Hash `9ac35d6f`；`git diff --check` 与编码门禁通过。
- **门禁**：EMU-02 `lead-batch4-emu02` **PASS**（90 s、serial 223 行、`Booting…` 2 / `System Booting…` 1 / `SYSTEM STATUS` 2 / `Virtual Memory Enable.` 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sys sha `085adc39…`、image sha `1ce4d7da…`）；EMU-03 `lead-batch4-emu03` **PASS**（285 s、serial 419 行、shots 3 / distinct 2、golden `desktop2` 3 帧 t=200/230/260 ratio **0.0000**（changed=0/116,289）、crop `22,190,553,409`、markers 全 0）；产物 `out/emu02/runs/lead-batch4-emu02`、`out/emu03/runs/lead-batch4-emu03`。
- **残余**：真机计数 43→**64**（新增 D-44–D-64：OP-030 6、OP-021 5、OP-017 5、OP-034 5）；`verification/emugii_gate.py` 的 `--profile` 为 opt-in 且默认关闭（门禁行为不变）；四项分别可独立回滚（`git revert` 对应 commit）。
## 48. EMU 验证批（2026-12-12）：E-01/E-02/E-03/E-04/E-05/E-06 闭环，EMU-03 验证链 opt-in 扩展

- **动机**：`09-device-pending.md` §2 的「EMU 可补做（无需真机）」6 项均为 EMU-03 的覆盖/证据缺口：V2 按键注入稳定性（E-01）、V4 长时序多窗口（E-02）、V5 golden 扩容含 KhiCAS 帧（E-03）、C5 异步回退+缓冲中毒注入（E-04）、C6 跳过 barrier 注入（E-05）、C4-b 8 循环（E-06）。均不需要真机，属离线验证链补全。
- **交付**（两条独立分支，均 base `faa6ee0`）：① `emu/harness-golden`：`verification/emu03_visual.py` 新增 **opt-in** `--expect-marker TEXT=N`（串口证据门禁，默认不启用）与 `combo:K1+K2@<sec>` + `--combo-gap-ms`（默认 1200 ms：按住 K1 → gap → 按 K2 → 逆序释放，用于 ON+F5 这类前缀键需保持按住的组合）；`verification/README.md` 补文档；新增 `audit/04-emu-harness-E01E02E03E06.md`（143 行）；commit `d629afc` + `7c1cbe3`。② `emu/c5c6-inject`：新增 `audit/04-emu-inject-E04E05.md`（222 行）；commit `344f8a4`；TEMP 注入**全部未提交**，交付前还原并 clean 重建，与 base 逐字节一致（worktree 路径口径 `sys` 4,658,616 B sha `ede6d9f4…`、`rom.bin` 98,952 B sha `b79d23df…`），源码 grep `TEMP C5|TEMP C6|g_temp_` 0 命中。
- **证据 / 结论**：**E-01 PASS**：单发 ENTER 截图判据 **17/17**（hold 180/300/600/900 ms 全 100%）、h600 N=10 → 10/10、双注入 2/2；KhiCAS 帧 sha `38bb176c…`、refdiff 0.246403；串口 `KhiCAS STACK ADDR` 仅 16/17 ⇒ 门禁以截图为准，推荐 `--key-hold-ms 600` + 关键步双注入；历史 c4b-02 的 600 ms 丢键未复现，加长按住无额外收益。**E-02 PASS**：旗舰用例 `e02-multiwindow-d` 320 s、**9 shots / 8 distinct**、serial 709 行 PASS；时间线 t175 桌面(0) → t205 KhiCAS(0.2464) → t224–240 恢复桌面(0.0015) → t265 文件管理器(0.0736) → t300/315 Device Maintenance Menu(0.8697)；`combo:` 动作打通 ON+F5。**E-03 PASS**：新 golden 集 `e03-khicas-260`（4 帧：桌面 200/230/260 + KhiCAS 300）生成 315 s，二次校验 `e03-verify-r01/r02` 各 **4/4 match、ratio 全 0**（changed 0/116,289）；KhiCAS 帧与 `out/op036/shots/emu03-khicas-banner.png` 逐字节相同；golden 在仓外不随仓库分发，是否入库需单独评审。**E-04 PASS**：C5-i 异步回退 + 缓冲 0x5A 中毒注入臂 `e04-c5i-injected` **FAIL**（golden ratio **0.958663** = 111,482/116,289、三帧同图、panic 0、Drops/WaitTO 0）vs 还原臂 PASS ratio 0.0000，防护路径按设计生效。**E-05 PASS（附注）**：C6-null 注入臂 PASS（panic 0、Disp Drops/WaitTO 0、恢复 ratio 0.001462 = 桌面既有基线，与还原臂逐帧同）；因注入在入口 `return true`，`Display suspend barrier timeout.` 分支不可达故无超时提示——该提示路径由 E-07 强制失败注入覆盖。补充 E-05b（C5+C6 叠加）refdiff 全 8 帧 0.9587、挂起期 async op 丢弃 64→232，其 `verdict=PASS` 属 harness 无同刻 golden 帧的假象，引用需注明。**E-06 PASS**：`--seconds 468` 单 run 8 循环、serial 970 行、`KhiCAS STACK ADDR` **8/8**（`02030b40`）、19 组 Key Stats `Capt≈Evt / Ovf=0`、`SYSTEM STATUS=10`、panic 0；8/8 enter 与 8/8 resume 均有帧证据（KhiCAS 0.2464/0.089295、恢复 0.001462）。
- **门禁**：验证链改动默认行为不变已实测：`e01-gate-modified`（285 s 标准 schedule、无新参数）PASS、`desktop2` 3 帧 ratio 0.0000、refdiff 0、markers 与基线一致；未启用时 `result.json` 的 `expect` 为 `null`。本批无固件源码改动 ⇒ canonical `sys`/`rom.bin` 与批 4 **逐字节相同**（`sys` sha `085adc39…`、`rom.bin` sha `79f3c2cd…`，无需重建）；`git diff --check` 与编码门禁通过。
- **残余**：E-01 样本 n=17，真实失败率 95% 置信上限约 18%，且串口标记本身非 100%（部分 serial.log 含非 UTF-8 字节，判读用 result.json）；E-02 的 `e02-multiwindow-c` 曾因 shot@200 撞 `desktop2` golden 的配置错误 FAIL（非缺陷，`-d` 为干净 PASS）；维护菜单 ratio 0.8697 与 OP-017 旧记录 0.175 的差异来自参照 build/crop 不同（已人工判读确认画面）；E-03 golden 集在仓外、入库需评审；E-06 需把 `--seconds` 放宽到约 470（单 run ~8 min）；E-04/E-05 各臂单次运行、无重复统计。真机计数不变（仍 64），本批全部为离线验证。