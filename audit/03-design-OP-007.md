# OP-007 阶段 3 设计：binBuf 与 VM 页缓存解耦 + LBA 范围校验

> 阶段 3（单点方案设计，只读，不改源码）｜仓库 `ExistOS-For-HP39GII`｜分支 `build-125-opt`｜HEAD `f722f61`（开工时工作区干净）
> 行号口径：本文全部行号**已核对 HEAD f722f61**；与 `02-summary.md`（2026-11-27 基线）及 OP-001 设计文档的漂移见 §2。
> 检索范围：`OSLoader/`、`System/`、`Script/`、`audit/`；已排除 `Libs/`、`System/KLib/`、`build/`、`out/`、`.git/`。未构建、未跑模拟器。

## 0. 结论摘要（给主控）

1. 主线 = **M1 私有 32 KB 静态区**，回收来源 = **M1-A1：VROM 页缓存 160→128 页**（`SystemConfig.h:42,49` 两处宏，`vmMgr.c` 零改动）。净 RAM **−1,024 B**（估算 dec 484,189→483,165，余量 40,099→41,123）；ZRAM 92 页 / 94,208 B 不变。
2. **LBA 越界已在 OP-001（`fca3aa2`）关闭**：读 `msc_disk.c:325`、写 `msc_disk.c:423-424` 已有精确边界判定。OP-007 只剩 `offset` 语义、短读/短写、编译期断言三类加固，**不重复计 OP-001 的收益**。
3. **OP-036 的 32,512 B 虚屏不在 OSLoader SRAM**（guest 堆，`SysConf.h:16-18`/`kcasporing_gl.c:419-420`），可回收 **0 B**；OP-040 单独最多约 16,384 B，不足 32 KB。两者都不构成本 OP 前置。
4. 冲突真实存在：`binBuf` 与 32 个 VROM 缓存槽是**同一物理内存**；TinyUSB 任务与 VM 任务同优先级可互相抢占，三条互踩链见 §3.2。
5. 方案排序：**M1（主）> M3 租借（零新增 RAM，后置）> M2 bounce（不可行）> M4 heap malloc（不可行）**；M5 边界加固无论如何必做。

## 1. 问题定义与量化

### 1.1 现状链路（全部当前行号）

| 环节 | 证据 | 说明 |
| :--- | :--- | :--- |
| EDB 模式默认 | `start.c:58` | `g_MSC_Configuration = MSC_CONF_OSLOADER_EDB`；仅 F2 菜单 `start.c:204`/`:221` 切 `SYS_DATA` |
| 容量 | `msc_disk.c:216-219` | EDB：256 块 × 512 B = 128 KiB |
| 布局 | `msc_disk.c:48-59` | cluster3 = LBA 104..167 = DAT 32 KiB；cluster2 = LBA 40..103 = CMD |
| 文件大小 | `msc_disk.c:126-129`、`:157-161` | 目录项 `DAT_PORT`/`CMD_PORT` size = 0x8000 = 32,768 B |
| binBuf 定义 | `start.c:416` | `char *binBuf = NULL;`（:415 `transBinMode`、:417 `cdcBlockCnt`） |
| binBuf 赋值 | `start.c:440-444`、`:452-457` | 懒分配：`binBuf = (char *)VMMGR_GetCacheAddress()`，永不释放 |
| 池基址 | `vmMgr.c:143-149` → `vmMgr.c:92` | `VMMGR_GetCacheAddress()` 返回 `CachePageTotal[PAGE_SIZE*(160+40)]` = 200 KiB |

结论：`binBuf` 不是"一块 32 KB 独立缓冲"，而是 **200 KiB VM 页缓存池的基址**，DAT 文件的前 32 KiB 与 VROM 缓存页 0..31 物理同址（页 n 物理址 `&CachePageTotal[n*PAGE_SIZE]`，`vmMgr.c:109`、`:601`）。

### 1.2 34,304 B 折算与越界落点

```
DAT 起始 LBA        = 104                          （msc_disk.c:48-59）
扇区大小            = 512 B                        （msc_disk.c:216-219）
TinyUSB 单次上限    = 2,048 B                      （Config/tusb_config.h:113；msc_device.c:511-515）
lba=167 时的字节偏移 = 512 × (167 − 104) = 512 × 63 = 32,256
加单次 bufsize      = 2,048
                    = 34,304 B
越界量              = 34,304 − 32,768 = 1,536 B = 3 × 512 B
```

- 正常 32 KiB 传输不触发：主机按 2048 B 分片时 LBA=104,108,…,164，末片 30,720+2,048=32,768 恰好等于边界；现有 `(off + bufsize) > 32768` 判定不会误伤（`msc_disk.c:325`、`:423-424`）。
- 越界落点（本机 nm 实测）：`CachePageTotal` 0x36000..0x68000（204,800 B）。32,768 B 之后是 VROM 页槽 32（1,024 B）+ 页槽 33 前 512 B，**仍全部落在 CachePageTotal 内**；不触及 ZRAM（0x1edbc..0x35dbc，94,208 B）、tlsf 元数据（池在 ZRAM 内，`vmMgr.c:1024`）、`L2PTE_BLOCK`（0x69000，53,372 B）或堆。因此越界后果是**静默污染 VM 缓存页**（guest 代码/数据错值或 data abort），而非越过整个缓冲池。
- 但 `offset` 维度未设防：cluster3 读/写都只用 `512 * (lba - 104)`（`msc_disk.c:324`、`:422`），忽略回调参数 `offset`；主机以块内偏移方式访问时会读写错位。这是 OP-007 独立于越界问题的加固点。

### 1.3 生命周期与全部使用者（全仓 grep 结果）

- 定义与赋值：仅 `start.c:416` 定义、`start.c:440-444`（RESETDBUF）与 `start.c:452-457`（BUFCHK）两处赋值；`msc_disk.c:281` 只有 `extern char *binBuf;`。
- 使用者共 4 处：
  - `msc_disk.c:326`：READ10 cluster3 → `memcpy(buffer, &binBuf[off], bufsize)`；
  - `msc_disk.c:425`：WRITE10 cluster3 → `memcpy(&binBuf[off], buffer, bufsize)`；
  - `start.c:444`：`memset(binBuf, 0xFF, CDC_BINMODE_BUFSIZE)`；`start.c:457`：`blockChksum(binBuf, CDC_BINMODE_BUFSIZE)`；
  - `start.c:496`/`:498`：PROGP 的 16 次 `MTD_WritePhyPage*` 数据源（`&binBuf[i*2048]`）。
- `transBinMode`（`start.c:415`、`:582`）只被赋值、全仓无读取 → 死标志；**当前不存在"CDC BIN 模式共用 binBuf"的活代码通道**，CDC 文本路径与 binBuf 无交集。CDC 与 binBuf 的真实关系是"CDC 命令经 LBA40 写 `MscCmdBuf[32]`（`msc_disk.c:169`）触发命令"，与 DAT 数据分开。

### 1.4 已合并校验与剩余缺口

| 检查点 | 当前实现 | 行号 | 结论 |
| :--- | :--- | :--- | :--- |
| 读 cluster3 判空 | `if (binBuf == NULL) return -1;` | `msc_disk.c:323` | 已修复（OP-001） |
| 读 cluster3 上界 | `(off + bufsize) > CDC_BINMODE_BUFSIZE` → -1 | `msc_disk.c:325` | 已修复（OP-001） |
| 写 cluster3 判空 | `if (binBuf == NULL) return -1;` | `msc_disk.c:420-421` | 已修复（OP-001） |
| 写 cluster3 上界 | 精确上界，注释"原实现可越界写 1536 B" | `msc_disk.c:423-424` | 已修复（OP-001） |
| 写 LBA40 bufsize/offset | `bufsize == 0` / `offset != 0` → -1 | `msc_disk.c:403-406` | 已修复（OP-001） |
| 读 offset 语义 | 忽略 `offset`，直接 `memcpy(&binBuf[512*(lba-104)], ...)` | `msc_disk.c:324-326` | **缺口（本 OP）** |
| 写 offset 语义 | 忽略 `offset` | `msc_disk.c:422-425` | **缺口（本 OP）** |
| `bufsize` 上界防御 | 无（依赖 TinyUSB ≤2,048） | `msc_disk.c:319-330`、`:418-426` | **缺口（防御性）** |
| 32 KiB 关系断言 | 无编译期保证 `(167-104+1)*512 == CDC_BINMODE_BUFSIZE` | `SystemConfig.h:145-146` | **缺口（本 OP）** |

失败返回语义（只读核对）：READ10 返回负值 → `msc_device.c:663-670` CSW failed 并 STALL IN；WRITE10 返回负值 → `msc_device.c:517-525` 填 `data_residue`、CSW failed 并置 `ILLEGAL_REQUEST/0x20`；返回 `0..bufsize` 的短读/短写由 TinyUSB 自动续传（读 `:663-679`，写 `:529-541`）。因此加严只需 `return -1` 或短返回，**无需新增 `tud_msc_set_sense` 调用**（函数存在，`msc_device.h:59`）。

## 2. 行号核对与漂移（已核对 HEAD f722f61）

| # | 基线引用（`02-summary.md` / OP-001 设计文档） | 当前 HEAD | 状态 |
| :-- | :--- | :--- | :--- |
| 1 | `start.c:386-388` 的 `#define CDC_BINMODE_BUFSIZE` | 宏已移至 `SystemConfig.h:145-146`；`start.c:416-417` 是 binBuf/计数 | 漂移（宏搬家） |
| 2 | `start.c:412-425` binBuf 赋值 | `start.c:438-448`（RESETDBUF）、`:450-457`（BUFCHK） | 漂移 +26 行 |
| 3 | `vmMgr.c:92` CachePageTotal | `vmMgr.c:92`（已宏参数化，无字面量） | 无漂移 |
| 4 | `vmMgr.c:139-145` `VMMGR_GetCacheAddress` | `vmMgr.c:143-149` | 漂移 +4 行 |
| 5 | `msc_disk.c:312-317` cluster3 读 | `msc_disk.c:319-330` | 漂移 +7 行 |
| 6 | `msc_disk.c:392-397` cluster3 写 | `msc_disk.c:418-426` | 漂移 +26 行 |
| 7 | summary「LBA104-167 无长度校验，lba=167 写至 34,304」 | 已由 OP-001 `fca3aa2` 修复：`msc_disk.c:325`/`:423-424` | **结论性漂移（已修复）** |
| 8 | summary「读路径未判空」 | 已修复：`msc_disk.c:323`/`:420-421` | **已修复** |
| 9 | summary §3.6 行 259「优先从 OP-036 回收 32,512 B」 | OP-036 在 guest 堆（§3.5 论证），OSLoader SRAM 收益 0 B | **结论冲突（见 §9 V-冲突）** |
| 10 | OP-001 设计文档 `start.c:386` 宏位置 | 同上 `SystemConfig.h:146` | 漂移 |
| 11 | 任务书 dec 484,190 / 余 40,098 | 本机 `rom.elf` 484,189 / 40,099；`TASKS.md:172` 记录 484,190 / 40,098 | ±1 B（记账差，本文同时标注） |

核对统计：基线引用 11 组，漂移 7 组（含 2 组已被 OP-001 修复）、结论冲突 1 组、±1 B 1 组、无漂移 1 组；另逐条核对了 `start.c`/`msc_disk.c`/`vmMgr.c`/`SystemConfig.h` 共约 60 处行号并已在全文使用当前值。

## 3. 并发与内存事实

### 3.1 任务与上下文

| 任务 | 入口 | 优先级 | 证据 |
| :--- | :--- | :--- | :--- |
| TinyUSB | `vTaskTinyUSB(){ tusb_init(); for(;;) tud_task(); }` | `configMAX_PRIORITIES-4` = 6 | `boot/services/usb_service.c:4-9`；`start.c:1042` |
| VM Svc | `vVMMgrSvc` → `vmMgr_task` | 同 6 | `boot/services/vm_service.c:8-14`；`start.c:1044` |
| 抢占配置 | 抢占 + 时间片 | `configMAX_PRIORITIES=10` | `FreeRTOSConfig.h:42-43`、`:55` |

MSC 回调经 `tud_task()` 在 TinyUSB 任务上下文执行；`parseCDCCommand` 同样（`msc_disk.c:414` 处调用）。缺页异常在 ISR 里入队、由 VM 任务处理：`vectors.c:275-309`(DAB)/`:325-347`(PAB) → `xQueueSendFromISR(PageFaultQueue)`（`:302`/`:340`）→ `vmMgr_task`（`vmMgr.c:688-1017`）。两个同优先级任务之间**没有任何锁**共享同一块物理内存。

### 3.2 三条互踩链（真实窗口，非理论）

1. **在执行中覆盖**：guest 正在执行/读取已映射的 VROM 页（物理址 = 槽 0..31，`mmu_map_page` 于 `vmMgr.c:740-745`），主机同时 WRITE10 DAT → `msc_disk.c:425` 直接覆盖该页。窗口 = 整个 32 KiB 传输（16 次回调，USB FS 至少数十 ms）。
2. **缓存驱逐覆盖**：VM 缺页驱逐（`vmMgr.c:729-738`：`get_vrom_page_and_move_to_tail` 后 `MTD_ReadPhyPage` 写入 `PageOnPhyAddr`）覆盖槽 0..31；此刻 `start.c:457` BUFCHK 正在算校验，或 `start.c:494-500` PROGP 正在读 binBuf → 校验失败 / 写错固件页。
3. **DMA 期间覆盖**：PROGP 16 页循环中，`MTD_WritePhyPage*` 在缓冲 4 字节对齐且整页时**直接把调用者缓冲交给驱动**（`mtd_up.c:387-408` 置 `needToMoveData=false`；`mtd_up.c:118-120` `portMTDWritePage(page, curOpa.buf)`；`stmp_gpmi.c:1102` `dma_bar=(uint32_t)data`），APBH DMA 读物理内存；VM 在此期间驱逐覆盖 binBuf → 已提交 NAND 数据错。

### 3.3 无锁与暂停机制证据

- `msc_disk.c` 全文与 `start.c` 的 binBuf 路径无 mutex/临界区。
- `CachePageInfo_t.lock` 字段存在（`vmMgr.c:32`），但只在 `vmMgr.c:603`/`:620`/`:659` 初始化，全仓无读取 → 未启用。
- tlsf 池 `TLSF_USE_LOCKS=0`（`tlsf.c:61-62`），池从 ZRAM 起（`vmMgr.c:1024`）；与 binBuf 不相邻，但若做 ZRAM 租借必须外锁。
- 唯一暂停机制 `VMSuspend`（`start.c:302-317`）只在 PING（`start.c:434`）与维护菜单（`start.c:689`）调用；且缺页 ISR 不判 `g_vm_status`（`vectors.c:275-347`），VMSuspend 后若队列已有 fault，`vmMgr_task` 仍会 `vTaskResume`（`vmMgr.c:753`/`:843`/`:969`）→ M3 必须处理该竞态。

### 3.4 内存账本（量化）

| 项 | 值 | 来源 |
| :--- | :--- | :--- |
| SRAM 总量 | 524,288 B (512 KiB) | `SystemConfig.h:8` |
| `.bss` | 389,852 B | `rom.elf`（2026-11-29 11:38 构建） |
| dec（text+data+bss） | 484,189 B | 同上；`TASKS.md:172` 记 484,190 |
| dec 余量 | 40,099 B | 524,288 − 484,189；记录值 40,098 |
| VM 静态占比 | 359,884 B（92.3% of bss）= 204,800 + 94,208 + 53,372 + 5,120 + 1,280 + 1,104 | nm 实测 |
| 堆上界 HEAP_END | 0x7EDFC = 519,676 | `SystemConfig.h:16-24` 推算 |
| 启动时堆 | **35,484 B** = 519,676 − align4(484,189 = 0x7635D→0x76360) | `ldr_ld.script:39-54` `__HEAP_START` |
| 运行时自由堆（旧构建实测） | 12,528 B | `out/analysis/emu-runs/ab-batched/serial.log:133,259`（2026-10-23，rom.bin 91,777） |
| 任务创建消耗 | ≈22,956 B = 35,484 − 12,528 | 同上 [待验证，当前 HEAD 需复测] |
| **+32,768 静态后启动堆** | **2,716 B < 22,956 B → 任务创建期 OOM** | 推算 |

这就是"32 KB 独立缓冲当前放不下"的定量依据：**必须先回收，不能直接新增**。

### 3.5 回收来源量化（OP-036 / OP-040 / 页缓存 / ZRAM）

| 来源 | 位置与证据 | 字节 | 对本 OP（OSLoader SRAM）可用性 | 风险 |
| :--- | :--- | :--- | :--- | :--- |
| OP-036 KhiCAS 虚屏 | guest 堆：`SysConf.h:16-18`（RAM_BASE=0x02000000）、`kcasporing_gl.c:419-420`（`pvPortMalloc(256*127)`）、仅 KhiCAS 启动时经 `UICore.cpp:754-755`→`main.c:131-132`→`test.cpp:286-292` 分配；`kcasporing_gl.h:4-5` 256×127 | 32,512 | **0 B**（不同地址空间/生命周期） | 无（但 summary 建议不成立） |
| OP-040 `GuiLite.h` | 120,705 B 源文件，全仓无 `#include` → 不进镜像 | 0 | 0 B | 无 |
| OP-040 `L2PTE_BLOCK` 中 SYS_ROM 4 段 | `mmu.c:33`、`:518-530`；`MAP_PART_SYS` 的 mapList 注册被注释（`vmMgr.c:1063`）→ 该 4 段疑似永不映射 | 16,384（4×4 KiB）[待 OP-040 证实] | 可用上界，单独不足 32 KB | 中：需 OP-040 独立门禁与可达性证明 |
| VROM 页缓存 32 页 | `SystemConfig.h:49`、`vmMgr.c:92` | 32,768 | **可用**（外加 PageInfo 1,024） | VM 读缓存 −20% |
| ZRAM 32 页 | `SystemConfig.h:51`、`vmMgr.c:95` | 32,768 | 可用 | 高：ZRAM OOM 直接 `pagefault_fail`（`vmMgr.c:761-765`）；旧构建实测峰值 24–25/92 KiB，真实负载未测 |
| 其余大项 | ZRAM 94,208 / CachePageTotal 204,800 / 4×2 KiB 暂存 / `_mscd_buf`/`_cdcd_itf` / `compress_buffer` 2,096 | — | 均在使用中 | 0 |

## 4. 方案

### M1 私有 32 KB 静态区（主线）+ A1 回收

目标：`binBuf` 指向独立 `.bss` 数组，不再与任何缓存页别名；DAT 语义与主机行为完全不变。

**改动清单（当前行号）**

| 文件:行 | 改动 | +/− 行 |
| :--- | :--- | :--- |
| `SystemConfig.h:42` | `TOTAL_MEM_PAGE (292)` → `(260)` | 1 改 |
| `SystemConfig.h:49` | `NUM_CACHEPAGE_VROM (160)` → `(128)`；`:51` 公式自动保持 ZRAM = 260−128−40 = 92 页 | 1 改 |
| `start.c:416-417` | 增 `static uint8_t binBufStorage[CDC_BINMODE_BUFSIZE] __attribute__((aligned(4)));` 与 `char *binBuf = (char *)binBufStorage;` | +2 |
| `start.c:440-444`、`:452-457` | 删除懒分配分支（保留 memset/校验），共 2 处 `if (binBuf == NULL) binBuf = ...` | −6～−8 |
| `start.c:494` 前 | 增 `mmu_clean_dcache((uint32_t)binBuf, CDC_BINMODE_BUFSIZE);`（DMA 安全，见 §7 R3） | +1 |
| `vmMgr.c` | 0 行：`:92`/`:94`/`:98`/`:99` 已使用宏，grep 确认无字面量 160/40 | 0 |
| `msc_disk.c` | 0 行：`:323`/`:420` 的 NULL 检查保留（恒假，最小 diff） | 0 |

合计约 **+4/−9 行**；ROM 变化 < 100 B。

**RAM 与布局**：`CachePageTotal` 204,800→172,032（−32,768）；`CachePageInfoVROM` 5,120→4,096（−1,024）；`binBufStorage` +32,768 → **净 −1,024 B**（对齐/padding 可能带来 ±32 B，以构建实测为准）。`ZRAM` 94,208、`ZRAMAddress_Tab` 276 项 1,104 B、`CachePageInfoVRAM` 1,280 B 全部不变；guest 虚拟 `VM_RAM_SIZE`（`SystemConfig.h:102`，3 MiB 虚拟）与 200 KiB 窗口（`Script/sys_ld.script`）不受影响。

**迁移步骤**：①改两处宏 → ②`start.c` 定义静态数组并去掉懒分配 → ③编译期断言（M5-4）同提交生效 → ④`size`/`nm` 核对 `CachePageTotal`=0x2A000、`binBufStorage`=0x8000 且不重叠 → ⑤EMU-02 A/B（§8） → ⑥真机 USB 回归（§8.3）。

**RAM 增量**：−1,024 B。**MSC 语义**：不变。**失败路径**：`binBuf` 恒非 NULL；宏关系错误在编译期失败（M5-4）。

#### M1-A2 ZRAM 缩容（备选，不推荐）

只改 `TOTAL_MEM_PAGE 292→260`、保留 VROM 160 → 释放 32,768 B。RAM 净 0 B，但 ZRAM 由 92→60 页，OOM 悬崖（`vmMgr.c:761-765`，`FSR_ZRAM_OOM`）与真实负载未测叠加 → **仅作 M1-A1 失败时的退路**。

#### M1-A3 与 OP-040 组合（若 OP-040 先落地则更优）

VROM 160→144（−16,384 − PageInfo −512）+ L2PTE SYS 段 −16,384 = 净 **−512 B**，VROM 仅 −10%。依赖 OP-040 的可达性证明，**不作为本 OP 主线**。

### M2 小 bounce buffer（不采用）

- 读侧：2–4 KB 分段拷贝可行，但 `binBuf` 仍需 32 KB 载体，只减少单次覆盖窗口，不减需求。
- 写侧：不可行。DAT 的语义是"32 KiB 跨 16 次 WRITE10 暂存，直到 BUFCHK/PROGP 消费"（`start.c:452-500`），2–4 KB 无法在回调之间持久化 32 KiB；TinyUSB 自带的 `_mscd_buf`（nm 0x18d54/0x800 = 2,048 B；`msc_device.c:443`、`:515`）本身就是 bounce，再加 2 KB 不解决持久化。要成立必须把 DAT 改为流式，需改 PC 端 updater（超出边界）。
- 性能不构成理由：32 KiB memcpy @ ~100 MHz 约数十 µs–1 ms，USB FS 传 32 KiB ≥ ~27 ms（12 Mbps 理想值），拷贝不是瓶颈。
- RAM：≥+2,048 B；**MSC 语义**：若只用于读侧则不变；**失败路径**：不适用。留作"未来流式协议"输入。

### M3 页缓存租借 + 互斥（零新增 RAM，后置）

机制（会话式借用，不新增 32 KB）：
1. 首次 cluster3 访问 → 借用 32 个 VROM 槽：`VMSuspend()`（`start.c:302-317`）或 vmMgr 内部 `g_bin_loan` 标志；
2. 等 `PageFaultQueue` 排空且 `g_vm_in_pagefault==0`，并在 `vmMgr_task` 侧加 `g_bin_loan` 守卫，规避 `vmMgr.c:753`/`:843`/`:969` 的 `vTaskResume`；
3. 对槽 0..31 逐页 `mmu_unmap_page`（若 `mapToVirtAddr≠0`）并从 LRU 链摘除（`vmMgr.c:290-344`）；这些是只读 VROM 页，内容可丢弃、重缺页可重载；
4. 归还：重新挂回 LRU（invalid），vmMgr 自然重填。
- 关键缺陷：协议无"会话结束"信号（只有 RESETDBUF/BUFCHK/PROGP/MKNCB 等命令，`start.c:438-518`）。需"命令处理完即归还 + 空闲超时兜底"，但主机暂停后恢复传输会踩到已归还内存 → 只能选择"命令间不归还"（guest 在整段 USB 会话期间冻结，掉电/主机任性时长时间挂起）。
- RAM：+互斥量约 72–80 B（`Queue_t` 推算，`queue.c:98-135`；任务书猜的 24 B 不成立）+ ~16 B 标志；ROM +200–400 B。**MSC 语义**：需新协议或超时，会改变；**失败路径**：超时误判 → 数据损坏。
- 结论：不主线；仅当 SRAM 回收无法获批、且 PC 端协议愿意配合时启用。

### M4 heap malloc 32 KB（不采用）

- 启动堆 35,484 B、运行时余 12,528 B（旧构建实测）→ 任何时刻都无法获得连续 32,768 B；即使启动早期分配，剩余 2,716 B < 22,956 B 任务创建需求 → OOM。
- `.bss` 静默侵占：堆从 `__HEAP_START`（`ldr_ld.script:54`）向 `HEAP_END` 增长，无边界保护；新增 .bss 会直接压缩堆而不报警。
- RAM：+32,768（不可行）；**MSC 语义**：不变；**失败路径**：`pvPortMalloc` 返回 NULL → binBuf 保持 NULL → 回调 -1，DAT 功能失效。

### M5 LBA / 长度 / offset 加固（必做，独立于缓冲方案）

| # | 改动 | 当前行 | +/− |
| :-- | :--- | :--- | :--- |
| 1 | 读 cluster3 支持 `offset` 与短读：`start = 512*(lba-104)+offset; if (offset>=512 \|\| start>=CDC_BINMODE_BUFSIZE) return -1; n=min(bufsize, SIZE-start); memcpy(buffer, binBuf+start, n); return (int32_t)n;` | `msc_disk.c:324-326` | +4/−3 |
| 2 | 写 cluster3 支持 `offset` 与短写：同构，`n=min(bufsize, SIZE-start)`；TinyUSB 对短写会 `memmove` 余量并重入（`msc_device.c:529-541`） | `msc_disk.c:422-425` | +6/−3 |
| 3 | 两回调防御：`if (bufsize == 0 \|\| bufsize > 2048) return -1;` | `msc_disk.c:319`/`:418` 前 | +2 |
| 4 | 编译期断言：`CDC_BINMODE_BUFSIZE == (167-104+1)*512`、`CDC_BINMODE_BUFSIZE % PAGE_SIZE == 0` | `SystemConfig.h:146` 后 | +2 |
| 5 | 失败语义核对（只读）：-1 → READ CSW failed+STALL（`msc_device.c:663-670`）；WRITE -1 → `data_residue`+CSW failed+`ILLEGAL_REQUEST/0x20`（`:517-525`）；短读/短写自动续传（`:663-679`、`:529-541`）→ 无需新增 sense | — | 0 |

合计约 **+14/−6 行**。**RAM 增量**：0。**MSC 语义**：越界/块内错位请求由"静默成功或错位数据"变为"CSW failed 或短读/短写"，属有意加严；正常 2 KiB 对齐路径行为不变。**失败路径**：主机收到 CSW failed，PC updater 需重试/报错，不再污染缓存。

### 方案对比

| 方案 | RAM 增量 | VM 影响 | MSC 语义 | 主要风险 | 结论 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| M1 (+A1) | **−1,024 B** | VROM −20% | 不变 | 缺页略增 | **主线** |
| M1-A2 | 0 | 无 | 不变 | ZRAM OOM | 备选 |
| M2 | ≥+2,048 B | 无 | 读侧不变 | 写侧不成立 | 否 |
| M3 | ≈+96 B | 会话期冻结 | 需协议 | 挂起/超时损坏 | 后置 |
| M4 | +32,768（不可行） | 无 | 不变 | OOM | 否 |
| M5 | 0 | 无 | 加严 | 主机兼容 | **必做** |

## 5. 决策（D1..D6）

- **D1 缓冲策略**：采用 **M1 私有静态区 + M5 加固**；不做 bounce、不做 heap malloc。
- **D2 回收来源**：采用 **M1-A1：VROM 160→128、TOTAL_MEM_PAGE 292→260**，净 −1,024 B；**不拆出 OP-036 前置**（0 B 可用）、**不缩 ZRAM**（OOM 悬崖）、**不等 OP-040**（单独不足）；OP-040 落地后可升级为 A3。
- **D3 互斥**：本 OP **不引入 mutex**（解耦后 USB 路径与 VM 路径不再共享内存）；若启用 M3，用静态 `Queue_t` 互斥量（约 72–80 B，`configUSE_MUTEXES=1`，`FreeRTOSConfig.h:55`），不要用裸临界区（关中断会同时影响 USB/NAND，时长不可控）。
- **D4 LBA 上限常量**：在 `msc_disk.c` 增 `#define MSC_EDB_DAT_FIRST_LBA 104`、`MSC_EDB_DAT_SECTORS 64`，并由 M5-4 的 `_Static_assert` 与 `CDC_BINMODE_BUFSIZE` 互相锁定；**必须编译期断言**（工具链 GCC 10.3 支持 `_Static_assert`）。
- **D5 CDC BIN 模式**：不共用、不动；`transBinMode` 是死标志（`start.c:415`、`:582`，无读取），本 OP 仅加注释说明，删除留给清理类 OP（避免扩大 diff）。
- **D6 越界/错位返回**：统一 `return -1`（CSW failed + `ILLEGAL_REQUEST/0x20` 由 TinyUSB 自动设置），块内非对齐用短读/短写；**不静默返回 0**（会被主机当作"设备未就绪"重试），也不返回超长（TinyUSB 有 `total_bytes >= resplen` 断言，`msc_device.c:476`）。

## 6. 收益（估算；标注处为实测/推算）

- 正确性：消除 32 KiB DAT 与 32 个 VROM 缓存槽的别名关系 → §3.2 三条互踩链消失；`offset`/越界请求显式失败（1,536 B 越界属 OP-001 已关闭，**不重复计**）。
- 内存：净 **−1,024 B**；SRAM 余量 40,099→约 41,123（+2.6%）；启动堆 35,484→约 36,508。
- 性能：binBuf 访问由共享池变为私有 `.bss`，无额外拷贝、无锁 → USB 吞吐不变；VROM 缓存命中率可能下降、缺页略增 [待实测，旧构建量级参考 VROM PageFault 282→346 / VRAM 298→661，`serial.log:135-136,147`，仅参考]。
- 可维护性：解除"把 VM 页缓存基址当数据缓冲"的隐式契约；`VMMGR_GetCacheAddress()`（`vmMgr.c:143-149`）保留但不再是 binBuf 来源，可加注释。

## 7. 风险

- **R1 VM 性能回退**（VROM 32 页 = 20%）：低-中；EMU-02 120 s 采 PF Stats A/B，真实负载（KhiCAS/绘图）需真机抽样。
- **R2 体积假设偏差**：净 −1,024 B 受 `.bss` 对齐/padding 影响 ±32 B，以构建实测为准（§8.1）。
- **R3 DMA 缓存一致性（既有隐患）**：NAND 编程将 CPU 写过的缓冲直接交 APBH DMA（`mtd_up.c:405-408`、`:118-120`；`stmp_gpmi.c:1102`），调用点无 clean；本 OP 在 PROGP 前加 `mmu_clean_dcache`（`mmu.c:81`）闭合该路径，其余缓冲（BUFCHK/MKNCB 等）留 V4。
- **R4 掉电**：PROGP 16 页非原子，与现状相同；本 OP 不改变掉电语义。
- **R5 主机兼容**：加严后非对齐请求会 CSW failed；主流 updater 按 2 KiB 分片（`msc_device.c:512-515` 的 lba/offset 推导）预期无影响，需真机回归（V5）。
- **R6 与已合并 OP 的交互**：OP-006 改过 vmMgr 临界区、OP-009 改过 `start.c`/`llapi.c`；M1 只动 `start.c` binBuf 邻域与 `SystemConfig.h` 宏，冲突面小；M3 则需重审锁边界。
- **R7 回退成本**：纯 RAM 布局 + 两处宏改值，无 NAND/协议/数据格式变化。

## 8. A/B 验证

### 8.1 构建门禁（本地可做，无需 USB host）

- 基线（当前 `rom.elf`，2026-11-29 11:38）：text 92,233 / data 2,104 / bss 389,852 / **dec 484,189**；`rom.bin` 94,372 B、`OSLoader.sb` 94,608 B（`TASKS.md:180-182` 同）。
- 预期改动后：bss −1,024（±32）→ dec ≈483,165；`rom.bin` 变化 < 150 B；errors 0、warnings ≤9（EMU-02 基线）。
- 命令：`cmake --build build --target rom` → `arm-none-eabi-size build/OSLoader/rom.elf`；`nm` 校验 `CachePageTotal` 尺寸 0x2A000、`binBufStorage` 0x8000 且两者不重叠；`_Static_assert` 编译期生效。

### 8.2 EMU-02（`-Seconds 90`）基线断言

`out/emu02/emu02.ps1 -Tag op007-ab -Seconds 90`；PASS = `Booting...`≥2、`System Booting...`≥1、`SYSTEM STATUS`≥1、`Virtual Memory Enable.`≥1；禁止 `System Panic` / `MTD Waiting Timeout` / `psense compare ERROR` / `No System Installed` / `Boot Interrupted`；warnings ≤9（`05-emu02-harness.md` §3-§5）。120 s 追加采集 PF Stats / Queue Stats / ZRAM 使用率做 A/B。

### 8.3 LBA 边界验证（模拟器无 USB host）

- 事实：EmuGII 无 USB MSC 主机侧注入能力（`05-emu02-harness.md` §6 明确不覆盖 USB MSC 主机侧），**无法在模拟器构造 READ10/WRITE10**。
- 因此本 OP 可执行门禁 = ①编译期断言；②静态审查（上界、offset 推导）；③host 侧纯函数单测：把两个回调的算法抽成不依赖硬件的函数（`binBuf` 用数组桩）在 PC 上跑边界表（**仅验证算法，不改固件构建**，可选）；④真机待验证 V5。
- 真机清单：单块 `offset∈{0,512,1024}`、`bufsize∈{512,2048}`、`lba∈{103,104,167,168,255}`；跨块 `lba=160, offset=1536, bufsize=2048`；期望 CSW failed 或短读，且 DAT 内容不被破坏。

### 8.4 并发压测

模拟器不可行（无 USB host）。真机：主机脚本循环写 32 KiB DAT + guest 同时跑重绘图/KhiCAS，统计 BUFCHK 失败、panic、NAND 页校验；A/B 各 ≥30 分钟 → V6。

## 9. 待验证（V1..V12）

- V1 当前 HEAD 的运行时自由堆与任务创建消耗（旧构建 12,528 B，需 EMU 120 s 读数）。
- V2 VROM 128 页对真实负载缺页的影响（PF Stats A/B）。
- V3 `L2PTE_BLOCK` 中 SYS_ROM 4 段是否真的永不映射（OP-040 前置结论）。
- V4 其他 NAND 缓冲（`MTD_PageBuffer`/`GPMI_DataBuffer`/`data_page_buffer`）是否存在同类 stale-cache 风险。
- V5 真机非对齐/越界 WRITE10/READ10 的 CSW/短读行为与主机兼容性。
- V6 真机 USB 写 DAT 与 guest 换页并发压测。
- V7 `_Static_assert` 在仓库当前 C 标准 flag 下的可用性（GCC 10.3 支持，确认 `C_STANDARD`）。
- V8 binBuf 恒非 NULL 后 `msc_disk.c:323`/`:420` 判空可否删除（建议保留，最小 diff）。
- V9 `TOTAL_MEM_PAGE` 是否被 guest 可见接口引用（当前仅 `:51` ZRAM_SIZE 与 `llapi.c:633` 派生；确认 LL_SWI 报告口径不变）。
- V10 M3 的会话归还/超时协议可行性（仅启用时）。
- V11 `binBufStorage` 的 4 字节对齐是否满足 GPMI `dma_bar` 与 burst 对齐要求（`mtd_up.c:405-408` 仅查 4 字节）。
- V12 `rom.bin`/`OSLoader.sb` 实际变化量（构建实测）。
- **V-冲突**：`02-summary.md` §3.6 行 259 的"优先从 OP-036 回收 32,512 B"与 §3.5 结论冲突，建议主控在 summary 中改为"由 VROM 页缓存 160→128 换出，净 −1,024 B"。

## 10. 回滚

- 两个可独立 revert 的提交（边界见 §11）；`git revert <commit2> <commit1>` 即可，或 `git checkout build-125-opt -- OSLoader/Config/SystemConfig.h OSLoader/start.c OSLoader/msc_disk.c`。
- 无 NAND/数据格式/协议/SysConf 变更；回滚后 `binBuf` 回到 200 KiB 池基址，越界保护仍由 OP-001 的 `msc_disk.c:325`/`:423-424` 承担。
- 注意：M1 的宏改值必须与 `start.c` 静态数组在同一提交（否则 32 KB 数组与 200 KiB 池同时存在，SRAM 直接爆），故 §11 的提交边界按"加固 / 解耦"切，不按文件切。

## 11. 提交边界

- 分支：`opt/op-007-binbuf-decouple`（自 `build-125-opt` HEAD `f722f61`）。
- commit 1 `msc: EDB cluster3 边界/offset 加固`：`msc_disk.c`（+12/−6）、`SystemConfig.h`（+2 断言）——先独立成立、可单独验证，不改变 RAM 布局。
- commit 2 `vm: binBuf 私有 32KB，VROM 页缓存 160→128`：`SystemConfig.h`（`:42`/`:49` 改值）、`start.c`（+4/−9）——依赖 commit 1 的断言。
- 预计 3 文件、约 **+18/−15 行**；ROM < 150 B；RAM −1,024 B；不触碰模拟器脚本、不触碰 `audit/`（设计文档由主控汇总/按仓库惯例另行提交）。

## 12. 与其它 OP 的关系

- **OP-001（已合并 `fca3aa2`）**：已关闭 LBA 越界（`msc_disk.c:325`/`:423-424`）；OP-007 只补 offset/短读/断言，**不重复计收益**；两 OP 同改 `msc_disk.c` 同区域，需按当前 HEAD 重排补丁而非沿用旧上下文。
- **OP-036（guest 堆 32,512 B）**：独立地址空间，0 B 可回收；既非本 OP 前置，也不因本 OP 关闭；建议 summary 修正其"用于 OSLoader"的表述。
- **OP-040（死代码/死区）**：GuiLite 0 B；`L2PTE SYS` 16,384 B 是唯一有量候选且单独不足；若先落地，可把本 OP 升级为 A3（VROM 160→144 + L2PTE）。
- **OP-011（FTL_Sync 队列化）**：正交；M1 不改 FTL 路径；M3 会缩小 VM/FTL 并发窗口但不得与本 OP 合并提交。
- **OP-006（已合并，vmMgr 临界区）**：M1 不改 `vmMgr.c`；M3 需重审其锁边界后另行设计。

## 13. 实施记录（2026-11-29）

> 分支 `opt/op-007-binbuf-decouple`（自 `build-125-opt` @ `8e13bf0`）；2 个固件 commit + 本文档 commit；TEMP 已清零。

### 13.1 提交与 diff

| commit | 内容 | 文件 / 行数 |
| :--- | :--- | :--- |
| `c2b2af6` | `msc: honour offset and short transfers on EDB cluster3 (OP-007 part 1)` | `msc_disk.c` +25/−13、`SystemConfig.h` +9；合计 34/13 |
| `1054438` | `vm: give binBuf a private 32 KiB area, VROM cache 160->128 pages (OP-007 part 2)` | `start.c` +6/−7、`SystemConfig.h` +2/−2；合计 8/9 |
| 本文档 | `docs: OP-007 implementation record` | `audit/03-design-OP-007.md`、`audit/TASKS.md` |

设计预计 3 文件 +18/−15；实际 3 文件 **+42/−22**（增量主要来自 offset/短读写分支、注释与 `_Static_assert`）。

### 13.2 改动明细（当前行号）

- `SystemConfig.h`：新增 `MSC_EDB_DAT_FIRST_LBA 104` / `MSC_EDB_DAT_SECTORS 64` / `MSC_EDB_DAT_SECTOR_SIZE 512`，并加两条 `_Static_assert`（`CDC_BINMODE_BUFSIZE == 64*512`、`% PAGE_SIZE == 0`）；`TOTAL_MEM_PAGE 292→260`；`NUM_CACHEPAGE_VROM 160→128`（ZRAM 仍 = 260−128−40 = 92 页）。
- `msc_disk.c`：EDB 读/写入口新增 `bufsize==0 || bufsize>2048 → -1` 防御；cluster3 读写改为 `off = 512*(lba−104)+offset`，拒 `offset>=512`、拒 `off>=CDC_BINMODE_BUFSIZE`，允许短读/短写并 `return n`（TinyUSB 自动续传余量）；LBA 判定改用 `MSC_EDB_DAT_*` 宏。
- `start.c`：`binBuf` 由 `NULL` 改为指向 `static uint8_t binBufStorage[CDC_BINMODE_BUFSIZE] __attribute__((aligned(4)))`；删除 `RESETDBUF`/`BUFCHK` 两处 `VMMGR_GetCacheAddress()` 懒分配；PROGP 写 NAND 前新增 `mmu_clean_dcache((uint32_t)binBuf, CDC_BINMODE_BUFSIZE)`。

链接布局实测（`arm-none-eabi-nm`）：`binBufStorage` 0x17834/0x8000、`CachePageTotal` 0x4c000/0x2a000（172,032 B）、`ZRAM` 0x34ddc/0x17000（94,208 B）、`CachePageInfoVROM` 0x3398c/0x1000；`binBufStorage` 与 `CachePageTotal`/`ZRAM` 不重叠。

### 13.3 别名缺陷 A/B（TEMP 击打，已还原）

TEMP：在 `vBatteryMon` 每 3 s（t≥30）把 32 KiB DAT 缓冲整体写 0xA5，并打印 buffer 地址；`TEMP_OP007_ALIAS=1` 时把 `binBuf` 指回 `VMMGR_GetCacheAddress()` 模拟旧实现，`=0` 时用私有静态区。

| 变体 | tag | 窗口 | binBuf 地址 | 击打次数 | `Access Invalid` | panic | CreateUI | 串口行数 |
| :--- | :--- | ---: | :--- | ---: | ---: | ---: | ---: | ---: |
| A 旧别名 | `op007-tempA` | 130 s | `0x4c000`（CachePageTotal 基址） | 15 | **1**（`05050aaa`） | 0 | 1 | 387 |
| B 私有区 | `op007-tempB` | 130 s | `0x17834`（binBufStorage） | 14 | **0** | 0 | 1 | 457 |

结论：同一击打强度下，旧别名路径污染 guest 正在使用的 VROM 缓存页 → guest 访存异常；解耦后仅污染私有缓冲，guest 无异常。TEMP 已全部移除（`TEMP_OP007` 全仓命中 0）。

### 13.4 门禁与尺寸（clean build，删 `build/` 后；基线 HEAD `8e13bf0`）

- clean build：**0 error / 9 warning（=基线）** 13 s；
- `rom.elf` text 94,058 / data 2,112 / bss 387,916 / **dec 484,086**（基线 484,190，**−104 B**）；
- `rom.bin` **96,204**（基线 96,224，−20）、`OSLoader.sb` **96,432**（−16）、`ExistOS.sys` **5,277,124（不变，loader-only）**；
- EMU-02 `op007-final`（120 s）：**PASS**，407 行，markers 全齐、panic·timeout·psense·noSystem·interrupted 全 0；
- EMU-03 `op007-golden`（250 s，schedule `f2@142,200,230`，crop `22,190,553,409`）：**PASS**，t=200/230 `ratio=0.0000`（0/116,289），无 panic；
- PF Stats A/B（120 s）：基线 `VRAM:384 VROM:284` → `VRAM:306 VROM:286`（VROM 仅 +2，未见明显回归；重负载仍待真机 V2）。

### 13.5 与设计的偏差

1. **RAM 净收益 −104 B，非预估 −1,024 B**：三项尺寸变化本应为 −32,768（CachePageTotal）−1,024（PageInfoVROM）+32,768（binBufStorage）= −1,024，但实测 bss 只降 84 B，差 920 B 来自链接器 `.bss` 对齐/填充（`CachePageTotal` 仍 1,024 对齐、`binBufStorage` 4 对齐，段间出现新 padding）。登记 **V13**（待复核：用 `-Wl,--print-memory-usage` 或 map 文件定位 padding；不影响功能与 VM 布局）。
2. 设计 M5-1/M5-2 的「短读/短写」语义按设计实现；额外在读写入口加了 `bufsize` 上界防御（+2 行）。
3. 设计 R3 的 `mmu_clean_dcache` 已按 §M1 加在 PROGP 前；BUFCHK/MKNCB 等其它 NAND 缓冲未改（V4 不变）。

### 13.6 V 条目更新

- V2（VROM 128 对缺页影响）→ 启动/空闲 120 s 仅 +2 次（284→286），**未观察到回归**；重负载（KhiCAS/绘图）待真机；
- V7（`_Static_assert` 可用性）→ **已答**：GCC 10.3 在当前 flag 下编译通过；
- V11（4 B 对齐满足 GPMI DMA）→ 静态区 `aligned(4)`，EMU 下 PROGP 路径无异常（真机 V5 仍待）；
- V12（`rom.bin`/`sb` 变化量）→ 见 §13.4；
- V1/V8（运行时堆、判空可否删）→ 未测/按设计保留判空，最小 diff；
- 新增 **V13**（`.bss` 对齐 padding 920 B 待解释）。

### 13.7 回滚

`git revert 1054438 c2b2af6`（或反向顺序）即可整体回退；两块改动相互独立：part 1（offset/短读写/断言）可单独保留，part 2（RAM 布局）可单独回退。

