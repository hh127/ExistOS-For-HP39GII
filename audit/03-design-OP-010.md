# OP-010 设计：ZRAM OOM 回退与"不可压缩直存"（阶段 3）

> **状态**：阶段 3 设计完成，**待阶段门批准**后进入阶段 4 实施。
> **写权限**：本文件仅阅读源码得出，未改任何源码/构建/模拟器脚本；`git status` 除他人并行文档外无改动。
> **基线**：分支 `build-125-opt`，HEAD `f722f61`（已合并 OP-001…OP-009），本文所有行号**已核对 HEAD `f722f61`**。
> **优先级**：高（`audit/02-summary.md:290-300` 排第 10、正确性类；`audit/modules/osloader-core.md` C3 高）。
> **硬约束**：OSLoader SRAM 512 KiB，当前 `dec=484,190 B`、余 **40,098 B**（`audit/TASKS.md:16,182`）；vmROM 余 1,021,029 B；guest vmRAM 链接窗口 200 KiB（`Script/sys_ld.script:3`）。本设计新增静态 RAM **+28 B**（6 个计数 + 1 个样本数；若选 D2-B 位图则 +64 B），从上述 40,098 B 余量支付，**不回收任何既有缓冲**。

---

## 1. 问题定义

### 1.1 真实数据通路（VRAM 写回）

1. guest 写 VRAM → 页初始只读（`vmMgr.c:830-835` 用 `AP_READONLY` 映射）→ `FSR_DATA_WR_RDONLY`（`vmMgr.c:947`）把该缓存页置 `dirty=true`（`:956`）并升级为 RW（`:959-961`）。
2. 之后任意 VRAM 读缺页按 40 页双 LRU 淘汰（`vmMgr.c:759` `get_vram_page_and_move_to_tail()`）→ `save_cache_page()`（`:760`）：
   - 脏页 → `mmu_clean_invalidated_dcache`（`:362`）→ LZO 压缩（`:382`）→ **每次都用 `tlsf_realloc` 把该页压缩数据调整为精确长度**（`:396`）→ 拷入 92 KiB 池（`:399`）。
   - 池槽位由**物理页号**索引：`ind = (onSector*2048 + sectorOffset)/1024`（`:366`），VRAM 分区 `PartStartSector=0`（`:1051`），故 `ind` = guest 物理页号 0…N。
3. 读缺页：`zram_ind < ZRAM_COMPRESSED_SIZE/PAGE_SIZE`（=276，`:781`）→ 从槽位解压（`:797-806`）；`≥276` → FTL swap 分支（`:820-828`）。
4. **池内没有任何回收/换出机制**：一个 guest 物理页一旦被写过并淘汰，其压缩块就常驻池内，直到**同一个物理页**再次被写并重新 `realloc`。因此池占用单调增长，最大 = 已写过的不同 VRAM 页数 × 每页压缩成本。

### 1.2 三条真实失败路径（当前）

| 路径 | 代码 | 后果 |
| :--- | :--- | :--- |
| `tlsf_realloc` 返回 NULL | `vmMgr.c:396-403` | **指针先被覆盖** → 旧块泄漏（新页数据无处可放）；`printf("ZRAM OOM!")` + `return -2` |
| `-2` 上传 | `vmMgr.c:760-765` → `FSR_ZRAM_OOM`（`vmMgr.h:29`）→ `pagefault_fail`（`:212-216`）→ `taskAccessFaultAddr`（`:193-195`）→ `VM_Unconscious`（`start.c:334`） | 画 panic 面板、挂起 `pLLIRQTask`/`pLLAPITask`（`start.c:340-342`）、`g_vm_status=UNCONSCIOUS`（`:401`）→ **整个 guest 冻结**，只能 ON+F5/重启 |
| LZO 压缩/解压非 OK | `vmMgr.c:386-390`、`:802-806` | `printf` 后 `while(1)` **原地死循环**（比 panic 更不可观测） |

02-summary 的概括"OOM 返回 -2 直接杀 guest、realloc 失败丢指针"**成立**；此外本轮复核新增"压缩/解压错误 `while(1)`"（S4/S5）与"统计不可信"（S7）两条。

### 1.3 设计级容量假设为何会破

`SystemConfig.h:42,49-52`：`TOTAL_MEM_PAGE=292`，`NUM_CACHEPAGE_VROM=160`、`VM_RAM=40`，余下 `ZRAM_SIZE = 92 KiB = 94,208 B`；`ZRAM_COMPRESSED_SIZE = ZRAM_SIZE*3 = 276 KiB`，即**假设 276 个 guest 页、压缩比 3:1**（每页 341 B）。

三个量化事实（§2.2 有推导）：

- **3:1 假设本身未计入分配器开销**：276 页 × (341+8 B 块头) = 97,152 B > 池可用 90,984 B，**缺口 6,168 B（6.8%）**。要真正容纳 276 页需压缩比 ≥3.19:1，而非 3:1。
- **全不可压缩数据**（LZO 最坏 ≈1,155 B/页）：池只能容纳 **77 页**；改用原页直存（1,024 B/页）也只能 **88 页**，而 guest 可触及 276 页 → 设计级 OOM 必然。
- **混合稳态**：200 页、平均压缩 400 B 时已占 81,600 B（89%），此后每出现 1 个不可压缩页就多耗 ≈624 B，仅 **≈15 页**即耗尽 —— 这比 02-summary 的"≈80 页"更接近真实触发点（80 页是全空池且全不可压缩的上界）。

结论：**只做"不可压缩直存"不能消除设计级 OOM（只把 77 页提到 88 页）**；必须同时引入"池满 → 保留 swap 扇区溢出"这一容量兜底，并把残余失败改为可观测、可定位的错误码。

---

## 2. 关键事实与编译生效范围

### 2.1 生效配置（`OSLoader/Config/SystemConfig.h`）

`:29 USE_TINY_PAGE=1`、`:30 VMRAM_USE_FTL=1`、`:31 USE_HARDWARE_DFLPT=1`、`:33 SEPARATE_VMM_CACHE=VMRAM_USE_FTL=1`、`:39 MEM_COMPRESSION_ALGORITHM=MINILZO`。因此：

- `vmMgr.c:91-121` 走 `SEPARATE_VMM_CACHE` 分支（双 LRU + ZRAM 池）；`:115` 的单池实现、`:471-686` 的 `#else` 族**不参与编译**。
- `save_cache_page`/load 的 `#if MEM_COMPRESSION_ALGORITHM == QUICKLZ`（`:371-380`）与 `== 0`（`:409-425`）为**死码**（后者还引用未定义的 `tlsf_pool`/未初始化 `sz`，`osloader-core.md` M2 已记录）→ 本设计**只改 MINILZO 分支**，不碰死码。
- `ZRAMAddress_Tab[ZRAM_COMPRESSED_SIZE/1024]` = **276 项**（`:97`）。

### 2.2 资源事实（已核对 HEAD）

| 对象 | 字节 | 证据 |
| :--- | ---: | :--- |
| `CachePageTotal` 页池 | 204,800 | `vmMgr.c:92`；`SystemConfig.h:49-50` |
| `ZRAM[ZRAM_SIZE]` | **94,208** | `vmMgr.c:95`；`SystemConfig.h:51` |
| `ZRAMAddress_Tab[276]` | 1,104 | `vmMgr.c:97` |
| `compress_buffer[2*1024/4+12]` | 2,096 | `vmMgr.c:347`（**≥2 KB 扇区 RMW**，无越界） |
| `comp_wrkbuffer[2048/4]` | 2,048 | `vmMgr.c:350`；LZO `D_BITS=10`、`lzo_dict_t=uint16`（`minilzo.c:4615-4619,4624`）→ 实际需要 1,024×2 = 2,048 B，**恰好匹配**（`minilzo.h:76` 的 `LZO1X_1_MEM_COMPRESS` 是给调用者的上界提示，本实现只需要 2 KB） |
| TLSF 可用载荷 | **90,984** | 见下 |

TLSF 推导（`tlsf.c:129,139-140,211-237,457-501,704`）：`sizeof(tlsf_t)=4(sig)+4(used)+4(max)+4(area_head)+4(fl)+24*4(sl_bitmap)+24*32*4(matrix)=3,188 B`；`ROUNDUP8→3,192`；起始空闲块 `90,984 B`；`used_size` 初值 `94,208-90,984=3,224 B`；每次分配另加 `BHDR_OVERHEAD=8 B`。**每页成本 = ROUNDUP8(sz) + 8**。

| 数据形态 | 每页 sz | 每页成本 | 池可容纳 |
| :--- | ---: | ---: | ---: |
| LZO 最坏（不可压缩，`n+n/16+64+3`=1,155） | 1,155 | 1,168 | **77 页** |
| 原页直存 | 1,024 | 1,032 | **88 页** |
| 设计假设 3:1 | 341 | 352 | 258 页（<276，见 §1.3） |
| 200 页平均 400 B | 400 | 408 | 200 页需 81,600 B（余 9,384） |

> 注：`n+n/16+64+3` 为 LZO 文档给出的最坏上界 `[文档/估]`，实测 max sz 见 V2。

### 2.3 关键行号表（HEAD `f722f61`）

| 环节 | 位置 |
| :--- | :--- |
| 池/槽位/信息数组 | `vmMgr.c:91-110`；`ZRAM`:95；`ZRAMAddress_Tab`:97 |
| `mem_swap_enable` 默认 0 | `vmMgr.c:112` |
| `VMMGR_GetCacheAddress` | `vmMgr.c:143-149` |
| `zram_info` | `vmMgr.c:251-261`（`get_used_size` 有 `TLSF_STATISTIC=1`，`tlsf.c:65-66,583-591` → 数值可信） |
| VRAM LRU 淘汰 | `vmMgr.c:276-288,307-322`；页查找 `:335-344` |
| `save_cache_page` | `vmMgr.c:354-469`；判脏/分区 `:359-361`；`ind`/阈值 `:366-367`；压缩 `:382`；压缩率记录 `:391-394`；realloc/`-2` `:396-403`；`≥276` swap `:430-441`；`dirty=false` `:466` |
| 调用者（OOM 杀 guest） | `vmMgr.c:757-771` |
| load：槽位解压 | `vmMgr.c:780-806`（`src_len` 固定 `PAGE_SIZE`:798） |
| load：`≥276` swap 读 | `vmMgr.c:820-828` |
| 写保护升级 | `vmMgr.c:947-973`（`dirty=true`:956） |
| init | `vmMgr.c:1019-1079`（`init_memory_pool`:1024、`memset(Tab)`:1025、Trim 循环被注释`:1044-1046`、分区表`:1048-1051`） |
| OOM → panic | `vmMgr.c:212-216`；`vmMgr.h:29-30`（FSR 6/7）；`start.c:334-405` |
| 压缩率统计 | `start.c:89-91`（`mem_cr`/`g_mem_comp_rate`/`_ptr`）、`:125-130`（累加不清零）、`:137-149`（`vTask1` 30 次调用一次） |
| guest 可见内存指标 | `desktop`：`System/core/main.c:68-78`；`UICore.cpp:269-281`（GBK）；SWI：`llapi.c:627-638`、`vectors.c:145-175` |
| swap 扇区基址/边界 | `SystemConfig.h:140 FLASH_FTL_DATA_SECTOR=4096`；VRAM 分区 `PartStartSector=0`（`vmMgr.c:1051`）；`SIZE_SWAPAREA_MB`:124、`PAGES_SWAPFILE`:94 均**未被引用**；`vmMgr_mapSwap`（`vmMgr.h:46`）**无实现** |

### 2.4 §2 备注：行号漂移核对（02-summary / osloader-core 为 2026-11-27 基线，本文已逐条对照 HEAD `f722f61`）

| 基线引用（02-summary / osloader-core） | 当前 HEAD | 漂移 | 说明 |
| :--- | :--- | :--- | :--- |
| `SystemConfig.h:52`（3:1 硬编码） | `:52` | 0 | ✅ 无漂移 |
| `SystemConfig.h:42,49-51,140` | 同行 | 0 | ✅ |
| `vmMgr.c:92-99` 池/表 | `:92-99` | 0 | ✅ |
| `vmMgr.c:235-245` `zram_info` | `:251-261` | +16 | OP-006 插入 `pagefault_end/fail` |
| `vmMgr.c:338-453` `save_cache_page` | `:354-469` | +16 | 同上 |
| `vmMgr.c:365-392` 压缩/realloc | `:382-403` | +17 | 同上 |
| `vmMgr.c:380-387` realloc 丢指针 | `:396-403` | +16 | ✅ 缺陷仍在 |
| `vmMgr.c:742-753` OOM 杀 guest | `:760-771` | +18 | ✅ 缺陷仍在 |
| `vmMgr.c:779-788` 定长解压 | `:797-806` | +18 | ✅ 缺陷仍在 |
| `vmMgr.c:762-763` `zram_ind`/276 | `:780-781` | +18 | 同上 |
| `vmMgr.c:757-760,802-810` swap | `:759,820-828` | +18 | 同上 |
| `vmMgr.c:1001-1061` init | `:1019-1079` | +18 | 同上 |
| `vmMgr.c:1033` Trim 循环 | `:1044-1046` | +11 | 仍被注释 |
| `vmMgr.c:139-145` `VMMGR_GetCacheAddress` | `:143-149` | +4 | OP-006b 计数 |
| `vmMgr.c:132-133` 缺页计数 | `:132-136` | 0 | OP-006b 追加 3 个计数（**本设计沿用同风格**） |
| `start.c:79` `mem_cr` | `:89` | +10 | OP-004 |
| `start.c:109-114` `printTaskList` 统计段 | `:118-130` | +9 | OP-006b |
| `llapi.c:607-618` `MEM_PHY_INFO` | `:627-638` | +20 | OP-009 |

**核对 18 处、漂移 14 处（+4~+20），4 处未漂移**；全部由 OP-004/OP-006/OP-006b/OP-009 的插入引起（同一文件不同区段的插入量不同 → 偏移量不完全一致），**无逻辑重排**，02-summary 的缺陷判定全部仍然成立。唯一需要更新口径的是"≈80 页"→ **77 页（LZO 膨胀）/88 页（直存）**（§2.2 推导），见 §9-V2。

---

## 3. 缺陷清单（逐条 `文件:行号`）

### S1（高）`tlsf_realloc` 失败丢指针（必然泄漏 + 该页数据无归处）

```c
/* OSLoader/VmMgr/vmMgr.c:396-403 */
ZRAMAddress_Tab[ind] = (uint32_t)tlsf_realloc((void *)ZRAMAddress_Tab[ind], sz);
if(ZRAMAddress_Tab[ind]) { memcpy((void *)ZRAMAddress_Tab[ind], (void *)compress_buffer, sz ); }
else { printf("ZRAM OOM!\n"); return -2; }
```
`tlsf_realloc` 失败**不释放旧块**（`tlsf.c:870-879`：先 `malloc_ex` 失败即 `return NULL`，旧块保持有效），但此处先把返回值写回槽位 → 旧块地址永久丢失（池泄漏、无 free），且新页内容只在缓存页里、随后缓存槽被复用 → 若上层误以为写回成功就会**数据损坏**。当前上层靠 `-2` 杀 guest 掩盖了这一点。

### S2（高）没有"不可压缩页直存"分支

`vmMgr.c:382-403` 只有"压缩后按压缩长度分配"一条路。LZO 对随机数据输出 **大于**输入（≈1,155 B），却仍按 1,155 B 记账，等于对不可压缩页额外浪费 12%（1,168 vs 1,032 B/页）。直存所需信息（"这页是原样存的"）当前**无处记录**：`ZRAMAddress_Tab` 只存指针，读路径固定按 LZO 解压（`:797-799`）。

### S3（高）OOM 直接杀 guest，且错误码不可区分、无计数

`vmMgr.c:760-765` 把 `-2` 映射为 `FSR_ZRAM_OOM` → `pagefault_fail` → `VM_Unconscious`；`-3`（swap 未启用）同理。两者都只能看到一行 `VM_ERR` + panic 面板文案（`start.c:349,366`），没有"发生过几次/耗尽时池水位/是压缩失败还是 swap 失败"的信息。真正的失败页数、池水位在 panic 后不可再采样。

### S4（中）LZO 压缩错误 `while(1)`

`vmMgr.c:386-390`：`printf("COMPERR:%d")` 后 `while(1);`。压缩错误虽罕见，但一旦发生是**静默死循环**（无 panic 面板、无复位），违反 `osloader-core.md` C15/OP-024 的"错误必须可见"原则。且 `int ret` 在 `:382` **遮蔽**了函数级 `ret`（`:357`），未来扩展易踩坑。

### S5（中）解压侧的 `while(1)` + 定长 `src_len`

`vmMgr.c:797-806`：`lzo1x_decompress(ptr, PAGE_SIZE, ...)` 把**压缩长度写成 `PAGE_SIZE`**，并把 `LZO_E_INPUT_NOT_CONSUMED`/`LZO_E_INPUT_OVERRUN` 当成功（`:800`）。这使"槽位里其实是原页"或"块被写坏"都无法被发现；失败分支 `while(1)`（`:804-805`）。直存方案必须在**解压前**用显式类型位分流，否则原页会被当压缩流解析。

### S6（中）swap 读失败静默 + `≥276` 且未启用 swap 时只打印

- `:820-828`：`FTL_ReadSector` 返回值被丢弃（`:822`），读失败时把 `compress_buffer` 里的**旧内容**当页数据映射给 guest → 静默数据损坏。
- `:825-827`：`mem_swap_enable==0` 时只 `printf("FROM SWAP AREA!!")`，随后照常映射（`:830`）→ 同样静默给错页。
- 与 OP-012 的边界问题同源（见 §12）。

### S7（中）压缩率统计不可信，且无 ZRAM 专属计数

`start.c:89` `float mem_cr` 是全局；`:125-130` 每次 `printTaskList` 把 16 项**累加进同一变量且不清零**再除以 16 → 数值随时间漂移（`osloader-core.md` C20）。该值经 `vectors.c:145-148` 透传给 guest（`main.c:68`、`UICore.cpp:271`），因此 **A/B 若以 `Compression_rate` 为指标将不可信**。另外 `zram_info`（`vmMgr.c:251-261`）只报 free/total，没有 raw/swap/oom 计数 → 无法量化本设计的收益。

### S8（低）TLSF 初始化与对齐隐患（属本设计依赖面）

- `vmMgr.c:1024` `init_memory_pool(sizeof(ZRAM), ZRAM)` **返回值未检查**（`tlsf.c:463-471` 会在未对齐/过小时返回 -1）；
- `vmMgr.c:95` `uint8_t ZRAM[ZRAM_SIZE];` **没有 `__attribute__((aligned(4)))`**，而 `init_memory_pool` 要求字对齐（`tlsf.c:468`）。当前链接器实际按 4 对齐所以能跑，但属"靠运气正确"。本设计的槽位标志位依赖 TLSF 块指针 8 字节对齐（`tlsf.c:129 BLOCK_ALIGN=8`），必须把该前提显式化（M1/M5）。

---

## 4. 最小化方案

原则：**不动 VM 装填/映射主流程、不动 `≥276` 既有分支语义、不引入页头格式、不新增静态大缓冲**。只做五件事：(a) 写回事务化；(b) 不可压缩页直存；(c) 池满溢出到保留 swap 扇区；(d) 错误码/计数收口；(e) 阈值与统计可配置/可信。

### 4.1 页格式/长度头：编码方案比较与冲突分析（回答"直存 vs 直接回退 swap"）

| 方案 | 编码 | 静态 RAM | 每页额外开销 | 冲突/风险 |
| :--- | :--- | ---: | ---: | :--- |
| **A 指针低位标志**（推荐） | `0=空`、`1=在 swap`、`ptr\|2=原页直存`、其他=压缩块指针 | **0 B** | 0 | 依赖 TLSF 块指针 8 对齐（`tlsf.c:129`，已核实）；读取前必须 `v & ~7`；哨兵 `1` 与任何 8 对齐指针不冲突（指针低 3 位恒 0），`ptr\|2` 只置 bit1 |
| B 276-bit 位图 | `ZRAMPageFlags[276]` 每槽 2 bit | +36 B | 0 | 与槽位表**双状态需同步**（漏同步即错页） |
| C 每槽长度/类型头 | `[u16 type+len][data]` | 0 B | +8 B/页（1,024→1,032→1,040） | 全池最多损失 ≈2.2 KB；读路径要额外解头；LZO 已自终止，长度字段收益≈0 |
| D 不做直存，池满直接回退 swap | 复用 `≥276` 的 FTL 分支 | 0 B | 0 | 把"不可压缩"这一**常见**情况变成常态 flash 写（见 §7-R1），写放大/掉电窗口显著变差 |

**为什么不需要"页格式版本号"**：ZRAM 是 RAM，`vmMgr_init` 每次启动 `memset(ZRAMAddress_Tab,0,...)`（`vmMgr.c:1025`）且 `init_memory_pool` 重建池，**池内容不跨重启**；swap 区虽持久，但槽位表启动归零 → 只有本次启动内写过的槽才会被标成 `1`（swap），升级后的旧固件残留扇区**永远不会被当作有效页读取**。因此"A/B/C 任一方案都不需要版本字段"，也**不引入 flash 上的新格式**（swap 溢出写的仍是 1 KB 原页，与 `:432-435` 现有格式一致）。

**冲突分析（必须写进代码注释）**：① `ZRAMAddress_Tab` 是 `uint32_t`，ARM926 指针 32 位，位运算安全；② `tlsf_realloc` 返回的块指针必须 8 对齐，故 `% 8` 为 0，位 0-2 可用（`_Static_assert` 不可用时用启动期一次性校验，见 M1）；③ 原页直存必须**绕过解压**，否则 S5 的定长 `PAGE_SIZE` 会把 1 KB 原页当 LZO 流；④ 溢出到 swap 的页在 `slot==1` 时必须走 `≥276` 同一套 FTL 读路径，避免两套读逻辑。

### 4.2 M1 写回事务化 + 压缩错误可返回（`OSLoader/VmMgr/vmMgr.c`）

- `:382-390`：`int ret = lzo1x_1_compress(...)` → 改用独立变量名（去掉遮蔽）；非 OK 时 `return -5`（**删除 `while(1)`**）。
- `:396-403` 改为"先取旧值、成功才落槽":
```c
void *old = (void *)ZRAMAddress_Tab[ind];              /* 可能为 NULL 或旧压缩块 */
void *nblk = tlsf_realloc(old, sz);
if (nblk) { memcpy(nblk, compress_buffer, sz); ZRAMAddress_Tab[ind] = (uint32_t)nblk; }
else { /* 旧块仍有效、未泄漏；转 M2/M3 回退链，或 return -2 */ }
```
- `:1024-1025`：`if (init_memory_pool(sizeof(ZRAM), ZRAM) == (size_t)-1) { printf("TLSF INIT FAIL\n"); }` + 给 `ZRAM` 加 `__attribute__((aligned(8)))`；顺手校验首个分配指针 `% 8 == 0`（一次，boot 期）。
- **预计 +20/−9 行；RAM +0 B；ROM +≈120 B；掉电一致性：无影响（全在 SRAM）。**
- 不做：不改 TLSF 本体、不引入 free-list、不改 `-2` 对上层语义。

### 4.3 M2 不可压缩页"原页直存"（`vmMgr.c` save + load）

- 阈值：`#define ZRAM_RAW_THRESHOLD (PAGE_SIZE)`。压缩块成本 `ROUNDUP8(sz)+8`、直存 1,032 B ⇒ 仅当 `ROUNDUP8(sz) ≤ 1,024`（即 `sz ≤ 1,023`）压缩才更省，故阈值精确取 `PAGE_SIZE`；`sz >= ZRAM_RAW_THRESHOLD` → **存原页**（成本 1,032 B < 1,168 B，稳赚）。
- save（`:396-403`）：`nblk = tlsf_realloc(old, PAGE_SIZE)`；成功则 `memcpy(nblk, (void*)cache_page->PageOnPhyAddr, PAGE_SIZE)`，`ZRAMAddress_Tab[ind] = (uint32_t)nblk | ZRAM_SLOT_RAW`。
- load（`:780-806`）：先判类型
```c
uint32_t slot = ZRAMAddress_Tab[zram_ind];
if (slot == ZRAM_SLOT_SWAP)      { /* M3：FTL 读 */ }
else if (slot & ZRAM_SLOT_RAW)   { memcpy(dst, (void *)(slot & ~7u), PAGE_SIZE); }
else if (slot)                   { /* 原 LZO 解压，保留 OP-006/OP-010 对 NOT_CONSUMED 的容忍 */ }
```
- **预计 +36/−12 行；RAM +0 B（方案 A）；ROM +≈260 B；掉电一致性：无影响。**
- 不做：不引入长度头/版本号（§4.1）；不改空槽位行为（`slot==0` 仍不 memset，属既有 `osloader-core.md` §6-5 问题，见 V9，另立 OP）。

### 4.4 M3 池满 → 溢出到保留 swap 扇区（容量兜底，`vmMgr.c`）

- 触发：M1/M2 的分配失败，且 `ZRAM_SWAP_OVERFLOW` 打开。
- 写：**先写后释放**（掉电安全顺序）：复用 `:432-435` 的 RMW —— `FTL_ReadSector(onSector,1,compress_buffer)` → `memcpy(compress_buffer+sectorOffset, 页, PAGE_SIZE)` → `FTL_WriteSector(...)`；写成功后再 `tlsf_free(old)`、`ZRAMAddress_Tab[ind]=ZRAM_SLOT_SWAP`、`dirty=false`、`return 0`。写失败 `return -4`（旧块仍在，槽位不变，页仍 dirty）。
- 读：`slot==ZRAM_SLOT_SWAP` → 复用 `:820-828`；**这次检查 `FTL_ReadSector` 返回值**，失败 `return -6`（`FSR_SWAP_IO_ERR`），不再静默映射旧缓冲。
- 扇区来源：`onSector`/`sectorOffset` 已由 `:777-778` 算好，且 `ind = onSector*2 + sectorOffset/1024` 与 `:366` 完全一致 → **不需要新元数据**。
- **预计 +45/−6 行；RAM +0 B；ROM +≈380 B；掉电一致性：FTL 侧有 dhara 日志（`FTL_up.c:205-310`），但 2 KB RMW 窗口内掉电可能同时丢该扇区的两页 → 新风险，见 §7-R4。**
- 不做：不改 `≥276` 分支、不改 `mem_swap_enable` 语义（D4）、不做"压缩后写 swap"。

### 4.5 M4 错误码收口 + 计数（`vmMgr.c` / `start.c`）

`save_cache_page` 返回码（内部契约，非 guest ABI）：

| 码 | 含义 | 上层动作 |
| ---: | :--- | :--- |
| 0 | 已写回或无需写回 | 正常换页 |
| -2 | 池满且所有回退失败 | `FSR_ZRAM_OOM`（保留）→ `pagefault_fail("[ZRAM OOM]")` |
| -3 | `≥276` 且 swap 未启用 | `FSR_SWAP_NOTENABLE`（保留） |
| -4 | 溢出写 FTL 失败 | 新 `FSR_ZRAM_OVERFLOW_FAIL` → `pagefault_fail("[ZRAM OVERFLOW FAIL]")` |
| -5 | LZO 压缩错误 | 新 `FSR_LZO_FAIL` → `pagefault_fail("[LZO FAIL]")` |
| -6 | 溢出页读 FTL 失败 | 新 `FSR_SWAP_IO_ERR` → `pagefault_fail("[SWAP IO ERR]")` |

- 计数（紧随 `:132-136`，与 OP-006b 同风格）：`g_zram_raw_cnt`、`g_zram_swapout_cnt`、`g_zram_swpin_cnt`、`g_zram_oom_cnt`、`g_zram_realloc_fail_cnt`、`g_zram_peak_used` → **+24 B**。
- 观测：`start.c:118-120` 后追加 1 行 `ZRAM Stats: ...`（`printTaskList` 可能被饿死，见 `TASKS.md:202`）；**主力采样点放在 `vBatteryMon` 的 `PF Stats`（`start.c:932`）**，每 3 s 一行 → EMU-02 串口可直接取数。
- 硬 OOM 时打印一次 `ZRAM HARD OOM: used/free/raw/swap`（永久诊断，≈120 B ROM），并保留 panic（理由见 D3）。
- **预计 +26/−5 行；RAM +24 B；ROM +≈420 B；掉电一致性：无影响；不做：不新增 SWI、不改 guest ABI（D5）。**

### 4.6 M5 阈值/策略可配置（`OSLoader/Config/SystemConfig.h`）

```c
#define ZRAM_DIRECT_STORE       (1)          /* M2 开关 */
#define ZRAM_RAW_THRESHOLD      (PAGE_SIZE)  /* sz >= 此值即直存 */
#define ZRAM_SWAP_OVERFLOW      (1)          /* M3 开关 */
#define ZRAM_SWAP_SECTOR_BASE   (0)          /* 与 OP-012 共用 */
#if (ZRAM_SWAP_SECTOR_BASE + (VM_RAM_SIZE / PAGE_SIZE)) > FLASH_FTL_DATA_SECTOR
#error "swap overflow region overlaps FTL data area (see OP-012)"
#endif
```
当前 `VM_RAM_SIZE/PAGE_SIZE = 3,072 ≤ 4,096` ✅ 安全；该 `#error` 是 OP-012 的最小落地形式（若 OP-012 先合并则本段删除，避免重复）。**预计 +10/−1 行；RAM 0；ROM 0。**不做：不改 `ZRAM_SIZE`/`TOTAL_MEM_PAGE`/缓存页配比（D6）。

### 4.7 M6 压缩率统计修正（`start.c:125-130` + `vmMgr.c:391-394`，A/B 指标可信的前提）

```c
/* start.c：新增单调样本计数（饱和 16），按有效样本求均值，不再累加历史 */
static uint32_t cr_samples;                       /* 每次写回 +1，饱和到 16 */
...
uint32_t n = cr_samples < 16 ? cr_samples : 16, sum = 0;
for (uint32_t i = 0; i < n; i++) sum += g_mem_comp_rate[i];
mem_cr = n ? (float)sum / (100.0f * n) : 0.0f;
```
- `vmMgr.c:391-394` 记录样本处同步 `if (cr_samples < 16) cr_samples++;`（extern 到 start.c；环形结构与 `g_mem_comp_rate_ptr` 语义不变）。
- 保留全局 `mem_cr` 供 `vectors.c:145-148` 透传。
- **预计 +9/−4 行；RAM +4 B；ROM +≈70 B。**不做：不改 16 项环形结构、不改 SWI 契约。

### 4.8 不做的事（明确边界）

- 不改缺页装填/映射/权限（`vmMgr.c:701-751, 830-845, 947-973`）；
- 不改 `≥276` swap 分支的语义与偏移（OP-012 负责边界断言）；
- 不改 `mem_swap_enable` 的 guest 语义（D4）；
- 不新增 guest 可见 SWI/ABI（D5，新 SWI 归 OP-005/OP-039）；
- 不改 `ZRAM_SIZE`/`TOTAL_MEM_PAGE`/LRU 深度（D6）；
- 不修 `#else`/QUICKLZ/`==0` 死码分支；不修空槽位 stale-data（V9）；
- 不动 `System/`、`Script/`、`CMakeLists.txt`、模拟器。

---

## 5. 决策点（需用户批准）

- **D1 直存 vs 直接回退 swap**：A（推荐）**分层**——先直存（RAM-only、0 静态 RAM、省 136 B/页），池真满再溢出 swap；B 只做直存（不解决设计级 OOM，88 页 vs 276 页仍必然 panic）；C 只做 swap 回退（把常见情况变成常态 flash 写，§7-R1）。**推荐 A**；C 仅作为关闭 `ZRAM_SWAP_OVERFLOW` 时的降级配置。
- **D2 槽位编码**：A（推荐）指针低位标志（0 B，前提 `BLOCK_ALIGN=8` 已核实）；B 位图（+36 B，双状态同步风险）；C 长度/类型头（+8 B/页、收益≈0）。**推荐 A**，代码注释写清位定义与 `&~7` 掩码。
- **D3 硬 OOM 语义**：A（推荐）**panic-with-code + 计数**（保留 OP-006 的"每个出口给决策"不变量）；B 挂起故障任务、保 VM 存活——否决（故障任务永挂 + 可能持锁 → 级联死锁，且正是 OP-006 已判定的反模式）；C 经 `LL_IRQ_MMU`（`vmMgr.c:910`、guest 侧 `SysIRQ.c:58-60` → `VROMIRQLoad`）把错误抛给 guest——否决（该 IRQ 语义是"VROM 按需装载"，用于 VRAM OOM 会让 guest 去加载无关 VROM 页）。**推荐 A**：真正的"可恢复"由 M2/M3 的容量回退实现，残余失败必须可见。
- **D4 溢出是否受 `mem_swap_enable` 控制**：A（推荐）**独立内部开关 `ZRAM_SWAP_OVERFLOW`**，不改 guest 开关语义；B 复用 `mem_swap_enable`——否决，两点：guest 默认 `MemorySwapEnable=false`（`System/core/main.c:36`）→ 默认无回退；且一旦使能，`LL_FAST_SWI_MEM_SWAP_SIZE` 返回 `VM_RAM_SIZE`=3 MiB（`vectors.c:152-159`），guest 的 `TotalAllocatableSize` 会扩到 3 MiB+（`main.c:187-188`）→ **反向制造 3 MiB 换页压力**。需在文档/UI 说明"guest 显示的 Swap 开关≠loader 溢出回退"。
- **D5 计数与错误码是否进 release**：A（推荐）计数 **24 B + 样本数 4 B** + 3 个 FSR 码进 release（`printTaskList` 1 行 + `vBatteryMon` 1 行），成本可忽略且是 A/B 唯一量化通道；B 仅诊断宏（`#if ZRAM_DEBUG`）→ A/B 需另建构建。**推荐 A**。不新增 SWI（guest 通过既有 `PhyMem`/`Compression_rate` 观察压力）。
- **D6 池容量/缓存配比**：A（推荐）**不改容量**；B `NUM_CACHEPAGE_VRAM 40→36` 回收 4 KiB 给 ZRAM（命中率下降、影响 OP-033 指标）；C 等 OP-026 统一 guest 200 KiB 口径后重估（当前 guest 认为有 276 KiB，是 OOM 的主要放大器）。**推荐 A + C**，B 作为 §6 测量后的二阶段选项。
- **D7 压缩率统计修正（S7）归属**：A（推荐）**在本 OP 顺手修**（3 行，否则 §6 的 `Compression_rate` 指标不可信）；B 留给 OP-039（可观测性）。**推荐 A**，并注明它同时修掉 `osloader-core.md` C20。

---

## 6. 预期收益（估算 / 实测标注）

| 指标 | 改动前 | 改动后 | 标注 |
| :--- | :--- | :--- | :--- |
| 全不可压缩（注入 1,155 B/页）可容纳页数 | **77 页** → panic | **88 页**直存；之后溢出 swap（上限 276 页），不 panic | **估算**（TLSF 公式，§2.2；待 EMU-02 注入实测） |
| 200 页稳态（平均 400 B）后容忍的不可压缩页 | ≈**12 页** | ≈**15 页**（+25%）；再叠加 swap 溢出 → 理论上不设限 | 估算（9,384 B 余量 ÷ 每页增量 760→624 B） |
| 276 页全 3:1（设计假设）的池需求 | 97,152 B > 90,984 B（缺口 6,168） | 同左（3:1 不成立，需 ≥3.19:1 或溢出） | **估算/事实**（§1.3、§2.2） |
| 硬 OOM 后果 | panic 面板 + VM 冻结，无计数 | 仅当 `ZRAM_SWAP_OVERFLOW=0` 或 FTL 写失败；带 `-2/-4/-5/-6` 区分码 + `g_zram_oom_cnt` | 估算 |
| ZRAM 池余量 | 由 `zram_info` free/total 间接可见 | 新增 `ZRAM Stats` 行（used/free/raw/swap/oom/peak） | 实施后实测 |
| `Compression_rate` | 累加漂移（可能 >1.0 且持续增长） | 单窗口均值，不可压缩页会正确显示 >100% | 实施后实测 |
| swap 写次数 | 0（当前不可达） | = 溢出页数；每页 2 KB RMW（1 read + 1 program） | 实施后实测（`g_zram_swapout_cnt`） |
| RAM | — | **+28 B**（6 个 u32 计数 + 4 B 样本数；选 D2-B 位图则 +64 B）；其余 0 | 实施后 `size`/`dec` 实测 |
| ROM | — | **+0.6~1.0 KB** | 实施后实测 |

**口径**：本 OP 属"正确性 + 容量"，正常路径**无功能收益**；A/B 按"正确性修复"门禁执行（编译零新增 warning + 注入可复现 + 边界不崩），性能类指标只作记录（`PageFault Entries`、`PF Stats`、`ZRAM Stats`）。

---

## 7. 风险与副作用

- **R1（高）swap 溢出 = 把 RAM 压力换成 flash 写压力（写放大/延迟）**：每个溢出页 = 2 KB 读 + 2 KB 编程 + dhara 映射/日志写（`FTL_up.c:205-310,348-376`）→ MTD 层 ≥2× 写放大 `[估]`，并可能触发 GC 擦除（块级 128 KB）。若 guest 工作集 > 40 页缓存且池满，每次缺页都可能溢出 → "缺页风暴 + flash 风暴"，缺页延迟从 µs 级升到 ms 级。缓解：只在池真满时溢出（M2 先行）、`ZRAM_SWAP_OVERFLOW` 可关、与 OP-011/OP-035 复测写放大。
- **R2（中）LRU 抖动**：ZRAM 无换出，池占用单调；40 页 VRAM 缓存 + 200~276 页工作集本就 5~7 倍超订。溢出页被再次写入时又要 `realloc`/可能再溢出 → 同页反复压缩/落盘。缓解：直存减少单页体积、`peak_used` 观测、后续用 OP-033 的哈希 LRU 降低查找/淘汰开销。
- **R3（中）NAND 寿命**：溢出页数上界 = 276 页/次启动（最坏全不可压缩）≈ 0.5 MB/启动；按每日数十次启动、NAND 10 万次 P/E 量级估算可忽略 `[估]`，但若 guest 频繁改写大块数据（KhiCAS）会放大。需真机长跑（V5）。
- **R4（中高）掉电一致性**：swap 溢出的 2 KB RMW 窗口内掉电，可能同时丢失该扇区的两个 guest 页（写前 RMW 的旧内容也只在 RAM）。dhara 保证 FTL 元数据不坏，但**页内容**可能回退到更旧版本或丢页。现状（不可达分支）不存在该风险；本设计**新引入**。缓解：溢出仅作兜底（正常不触发）、文档明确"掉电可能丢失最近未回写的 VRAM 页"、与 OP-012/OP-035 联合评审。
- **R5（低）页格式/升级兼容**：§4.1 已论证**不需要版本号**（ZRAM 易失、槽位表启动清零、swap 旧扇区永不被读）。残留风险：若将来有人把 `slot` 语义扩展成持久化，必须补版本；代码注释固化该约束。
- **R6（低）热路径开销**：save 多 1~2 个分支 + 直存时 memcpy 1 KB（≈+0.5~1 µs `[估]`）；load 多 2 个分支、直存省掉解压（可能更快）、溢出页多一次 FTL 往返（ms 级）。`vmMgr_task` 带 `optimize("-Os")`（`:688`），预计 ROM/时间增量均可忽略，需 OP-033 的缺页计数 A/B 实测。
- **R7（中）与 OP-011 的 FTL 队列竞争**：`FTL_Operates_Queue` 由 guest FS 与 vmMgr 共用（`FTL_up.c:341,367`）；溢出写入会与 `f_sync`/MSC 抢队列，且 `portMAX_DELAY` 阻塞（OP-011 正在修）。B 阶段建议在 OP-011 之后合并或压测。
- **R8（低）语义误解**：guest 状态页的 Swap 开关（`UICore.cpp:281`）不反映 loader 溢出回退（D4-A）→ 需在 `audit/02-summary.md` 与用户手册注明，避免"以为没写 flash"。

---

## 8. A/B 验证方法

### C1 构建门禁

- clean build：**0 error / 9 warning（=基线 `-Wregister`）**；`rom.bin` 93,760 → 预计 ≈94.3~94.8 KB、`OSLoader.sb` 同步；`ExistOS.sys` 不变；`rom.elf` `size dec` 484,190 → ≈484,218（+28 B）；SRAM 余 40,098 → ≈40,070 B。记录 `git ls-files --eol`（防整文件 CRLF 翻转）。

### C2 正常路径回归 + 无注入 A/B（EMU-02）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File D:\github\HP39GLL\out\emu02\emu02.ps1 -Seconds 120 -Tag op010-verify
powershell ... -SkipBuild -Seconds 120 -Tag op010-base -BaselineRom <旧>\rom.bin -BaselineSys <旧>\ExistOS.sys
```
- 断言（沿用 `audit/05-emu02-harness.md:45-46`）：`Booting...`/`System Booting...`/`SYSTEM STATUS`/`Virtual Memory Enable.` ≥1；`System Panic`/`MTD Waiting Timeout`/`psense compare ERROR`/`No System Installed`/`Boot Interrupted` = 0；构建 errors=0、warnings≤9。
- 新读点：串口 `ZRAM Stats:` 行（`vBatteryMon` 每 3 s）与 guest 的 `ZRAM:x/92 KB`、`Compression_rate:y`（`main.c:75-76`，10 s 一次）。无注入时预期 `raw=0 swapout=0 oom=0`，`ZRAM` 用量与基线同量级（±1 KB）。
- 判定：**无注入的两版都必须 PASS**；串口行数差异只允许来自新增统计行。

### C3 TEMP 注入：构造不可压缩页压力（验证后必须还原）

两个 TEMP 旋钮（`TEMP` 前缀，验证后 `grep -r TEMP_OP010` 必须为 0）：

1. **膨胀注入**（模拟不可压缩页，且**不破坏数据**）：`OSLoader/VmMgr/vmMgr.c:382` 之后、`:391` 记录压缩率之前：
```c
#if TEMP_OP010_INFLATE
    sz = PAGE_SIZE + 64 + 3 + 64;   /* 1,155 = LZO 最坏上界 */
#endif
```
   安全性：槽位块仍按 1,155 分配/拷贝，原 LZO 流前缀有效；读路径 `src_len=PAGE_SIZE`（`:798`）+ 容忍 `NOT_CONSUMED`（`:800`）→ 解压停于 EOF 标记，**guest 数据不变**。改后（M2）该 sz ≥ 阈值 → 走直存，同样保数据。
2. **缩池注入**（保证 120 s 内确定性触发）：`vmMgr.c:1024` 改 `init_memory_pool(sizeof(ZRAM) / TEMP_OP010_POOL_DIV, ZRAM)`（DIV=8 → 池 11,776 B，可用载荷 **8,552 B**；`zram_info` 的 total 仍是 94,208，仅测试期失真）。

**预期前后数字**（`[估]`，以实测为准）：

| 场景 | 基线（HEAD） | 本设计 | 观测点 |
| :--- | :--- | :--- | :--- |
| DIV=8 + INFLATE | 第 **8** 次脏页写回触发 `ZRAM OOM!` → `[ZRAM OOM]` panic（8,552/1,168=7.3） | 前 **8** 页走直存（8,552/1,032=8.3），第 9 页起 `swapout` 递增，**无 panic**，guest 继续 | `ZRAM Stats`、`PageFault Entries`、串口 `ZRAM OOM!`/`[ZRAM OOM]` 计数 |
| DIV=1 + INFLATE | 第 **78** 页左右 panic（若 120 s 内未触及 78 个不同脏 VRAM 页则需 DIV 缩小） | 第 78~89 页直存；第 90 页起溢出 swap | 同上 + `g_page_vram_fault_cnt` |
| 无 TEMP | `raw=0/swapout=0/oom=0` | 同 | 两版应一致 |

步骤：① 基线 + TEMP → 记录触发页数/串口 panic 文本（**预期 EMU-02 FAIL，这是证据**）；② 本设计 + 同一 TEMP → 预期 PASS（无 panic）+ `ZRAM Stats` 显示 raw/swap 计数；③ 关闭 `ZRAM_SWAP_OVERFLOW` 重跑 → 预期在池满后 panic 且带 `-2` 计数（证明开关有效、错误码路径可达）；④ 还原 TEMP，重建核对 `rom.bin` 尺寸回到 C1 值。

### C4 边界与交叉审查

- 槽位位运算：`slot & ~7u` 后必须仍可被 `tlsf_free`/`tlsf_realloc` 接受（指针来自 TLSF 且 8 对齐）；溢出前 `tlsf_free(old)` 必须只调用一次（同页重复溢出）。
- 顺序正确性：save 失败**不得**继续 `:772-778` 的 unmap/改 `onSector`（当前 `:760-771` 已 break，本设计保持）。
- 并发：所有新状态（计数/槽位标志）仅在 `vmMgr_task` 单线程读写；`zram_info` 只在 SWI 上下文读 `get_used_size`，无锁但单核 32 位读原子（与 OP-006 相同前提）。
- 越界：`compress_buffer` 2,096 ≥ 2,048（RMW）≥ 1,155（LZO 上界）→ 无越界；`ZRAMAddress_Tab` 索引必须 `< ZRAM_COMPRESSED_SIZE/PAGE_SIZE`（`:367/:781` 已有）。
- 掉电：C3 无法覆盖（EMU 用 `snapshot=on`），只能真机（§9-V5）。

---

## 9. 待验证清单

- **V1**：TLSF 可用载荷 90,984 B 与每页 8 B 头为**静态推导**；需在 `vmMgr_init` 末尾临时打印 `init_memory_pool` 返回值/首次 `malloc` 结果实测（一次性 TEMP）。
- **V2**：LZO 最坏输出是否确为 1,155 B（本文用文档上界）——TEMP 统计 `max(sz)` 跑 EMU-02 120 s；据此校正 §2.2 的 77 页。
- **V3**：真实负载的压缩率分布（VRAM 页按 guest 任务类型：UI/文件系统/KhiCAS）→ 决定 D6（是否调整池/缓存配比）与 `ZRAM_SWAP_OVERFLOW` 的必要性。
- **V4**：guest 实际触及的 VRAM 页数（`ll_mem_phy_info` 报 276 KiB，链接窗口仅 200 KiB，`main.c:171-174,184-186`）——与 OP-026 的三口径问题耦合，决定 OOM 的真实阈值。
- **V5（真机）**：swap 溢出的掉电一致性、NAND 写放大/寿命、FTL 写延迟（EMU 的 ECC 恒不报错、`snapshot=on` 不落盘，见 `05-emu02-harness.md:72`）。
- **V6**：`mem_cr` 修正后与 guest 显示（`Compression_rate`）的一致性；`g_mem_comp_rate_ptr` 在启动初期的未初始化样本如何处理（M6 取"仅有效样本"）。
- **V7**：`ZRAM` 数组真实对齐与 `init_memory_pool` 返回值（S8）；补 `aligned(8)` 后 dec 是否 +0（对齐填充可能变）。
- **V8**：`FTL_GetSectorSize()` 与 `compress_buffer` 2,096 B 的匹配：若某些 NAND 配置页为 4 KB，则 RMW 越界（`SystemConfig.h:130-134` 注释称 2 K，无断言）→ 本设计不引入，但溢出路径依赖它，需在 M5 加 `#if` 断言或运行期检查。
- **V9**：空槽位（`slot==0`）不 memset 的既有 stale-data 路径（`:783,817-819` 注释掉），在"直存/溢出"加入后是否更易暴露（首访页读到上一位 guest 页内容）→ 建议另立 OP，不在本 OP 修。
- **V10**：`VM_RAM_SIZE/PAGE_SIZE = 3,072 ≤ FLASH_FTL_DATA_SECTOR = 4,096` 的余量（OP-012 边界）在客态内存扩展（OP-026 之后）是否仍成立。
- **V11**：`-4/-5/-6` 新 FSR 值是否会与 guest 侧任何 FSR 解析/日志冲突（`vmMgr.h` 内部枚举，guest 不解析；需 grep 全仓确认）。
- **V12**：EMU-02 120 s 内能否触及足够多的不同脏 VRAM 页以触发 DIV=1 的 OOM；否则 C3 固定使用 DIV=8/16（结论仍成立，只是绝对页数不同）。

---

## 10. 回滚方案

- **commit 粒度**：2 个 commit（见 §11），可单独 revert；`C1` 回滚后行为完全回到 HEAD（直存/溢出/事务化全部消失），`C2` 回滚后只剩计数与统计修正（无行为影响）。
- **文件级**：
```powershell
git revert <C2-sha>; git revert <C1-sha>
# 或
git checkout <C1-sha>^ -- OSLoader/VmMgr/vmMgr.c OSLoader/Config/SystemConfig.h OSLoader/start.c
```
- **无持久化风险**：ZRAM 为 RAM；swap 保留扇区内容在下次启动即失效（槽位表清零），不需要 flash 迁移/格式化；不涉及链接脚本、不涉及 guest ABI、不新增文件。
- **紧急关闭**：合并后若真机异常，把 `ZRAM_SWAP_OVERFLOW` 置 0 即回到"直存 + 硬 OOM panic"（仍优于 HEAD），无需改代码结构。

---

## 11. 提交边界

分支 `opt/op-010-zram-oom`（从 `build-125-opt` `f722f61` 切出），**2 commits，固件源码不含模拟器改动**（EMU-02 脚本在仓外，不提交）：

| Commit | 内容 | 文件 | 预计 +/− |
| :--- | :--- | :--- | :--- |
| C1 `vm: add direct-store and swap-overflow fallbacks to ZRAM writeback (OP-010)` | M1 事务化 + M2 直存 + M3 溢出 + `-4/-5/-6` 错误码 + M5 配置/`#error` | `OSLoader/VmMgr/vmMgr.c`、`OSLoader/Config/SystemConfig.h` | **+112 / −28**（vmMgr +102/−27、config +10/−1） |
| C2 `vm: make ZRAM OOM observable and fix compression-rate stats (OP-010)` | M4 计数/`ZRAM Stats` 输出 + M6 压缩率修正 | `OSLoader/VmMgr/vmMgr.c`、`OSLoader/start.c` | **+41 / −14**（M4 +26/−5、M6 +9/−4，另含 FSR 码/extern/头文件胶水 6 行） |
| 合计 | | 3 文件 | **+153 / −42**；ROM +0.7~1.1 KB `[估]`；RAM +28 B |

不涉及 `System/`（guest 无 ABI 变化）、`Script/`、`CMakeLists.txt`、`tools/`、模拟器；不新增/删除文件。GBK 文件仅 `System/graphics/UICore.cpp`（本 OP 不碰）；编辑 `vmMgr.c`/`start.c`/`SystemConfig.h` 后仍须按 AGENTS §2.3 抽查中文注释与 `git diff --stat`（三者当前为 CRLF/纯英文，须保编码）。

---

## 12. 与 OP-012 / OP-033 / OP-036 的关系

- **OP-012（swap 区/数据区边界，`02-summary.md:131`）**：本设计的 M3 让 swap 溢出**首次可达**（此前 `zram_ind<276` 恒走 ZRAM，`≥276` 因 guest 只触及 276 页而不可达）。因此 OP-012 的前提被强化：溢出扇区 = guest 物理页号（`onSector*2+offset/1024`，`:366`），基址 0，上界 `VM_RAM_SIZE/PAGE_SIZE=3,072 < FLASH_FTL_DATA_SECTOR=4,096`，当前安全但**无编译期约束**。本 OP 的 M5 `#error` 是最小落地形式；若 OP-012 先行，则删除该 `#error`，只保留其运行期检查。**建议顺序：OP-012 的断言 → OP-010**（或同批）。
- **OP-033（缺页与页表性能，`02-summary.md:157`）**：OP-033 会改 `vmMgr_task` 的 TLB flush 批量化、VRAM 页查找哈希化（`:335-344`）、整扇区读（`mtd_up.c:339-341`）、首次写双缺页。本 OP 只在 `save_cache_page`/load 增加分支与一次 FTL 往返，与 OP-033 **同文件、不同函数段**，但都改 `vmMgr_task` 框架 → 建议 **OP-010 先合，OP-033 在其上 rebase**；OP-033 的"首次写不再双缺页"会减少 dirty 页产生，间接降低本 OP 的溢出频率（正向叠加）。
- **OP-036（KhiCAS 内存收敛，`02-summary.md:160`）**：OP-036 回收 guest 侧 32,512 B 闲置虚屏与 96 KB 栈语义，减少 guest 实际触及/写 dirty 的 VRAM 页数 → 直接降低 ZRAM 稳态占用与溢出概率，是本 OP 的**正向上游**；但字节不进入 loader 的 92 KiB 池（跨地址空间），因此**不能替代 D6 的容量决策**。二者可并行实施，收益用同一组指标衡量（`ZRAM peak_used`、`swapout`、`Compression_rate`）。
- **附带**：与 **OP-026**（堆三口径 200/160/276 KiB）强耦合——guest 当前认为有 276 KiB（`llapi.c:633` 返回 `ZRAM_COMPRESSED_SIZE`，guest `main.c:171-174,184-186` 取 max），这是 §1.3 中 OOM 的主要放大器；OP-026 落地后本 OP 的容量表（§2.2）需按 200 页重算（200×352=70,400 B，3:1 才真正成立）。

---

## 13. 实施记录（阶段 4，2026-11-29）

**分支/提交**：`opt/op-010-zram-oom` 从 `build-125-opt` `801dd16` 切出；固件 commit **`8ded3af`**（`vm: make ZRAM writeback transactional with direct-store and swap overflow (OP-010)`，4 文件 **+182/−23**）；本记录随后单独 docs commit。合并方式 `git merge --ff-only` 回 `build-125-opt`。

**与 §11 的偏差（已接受）**：原计划 C1（机制）/C2（计数+统计）两个 commit；实际合为**单个固件 commit**。原因：M1–M6 在 `vmMgr.c` 内的 hunk 交错，拆分需多次重建索引并再次触发 CRLF 整文件 diff 风险（OP-039 已踩坑），而用户规则允许每 OP 1–2 commit；文档 commit 仍与固件严格分离。提交边界表按实测修正为 4 文件（含 `vmMgr.h`）。

**落地清单（`git diff --cached --numstat` 实测）**

| 文件 | +/− | 实现内容 |
| :--- | :--- | :--- |
| `OSLoader/Config/SystemConfig.h` | +18/−0 | M5 配置：`ZRAM_DIRECT_STORE=1`、`ZRAM_RAW_THRESHOLD=PAGE_SIZE`、`ZRAM_SWAP_OVERFLOW=1`、`ZRAM_SWAP_SECTOR_BASE=0`；`#error` 校验 `VM_RAM_SIZE/PAGE_SIZE <= FLASH_FTL_DATA_SECTOR`、阈值 >0 且 ≤ `VM_RAM_SIZE` |
| `OSLoader/VmMgr/vmMgr.h` | +3/−0 | FSR 8 `FSR_ZRAM_OVERFLOW_FAIL`、9 `FSR_LZO_FAIL`、10 `FSR_SWAP_IO_ERR` |
| `OSLoader/VmMgr/vmMgr.c` | +145/−17 | M1 事务化（`old=slot&MASK`、`nblk=tlsf_realloc(old,sz)` 成功后才落槽；LZO 失败 `return -5` 取代 `while(1)`）；M2 直存（`sz>=ZRAM_RAW_THRESHOLD` → `tlsf_malloc(PAGE_SIZE)`+memcpy+`slot\|ZRAM_SLOT_RAW`，失败转 M3 或 `-2`）；M3 `zram_swap_overflow()`（先 `FTL_ReadSector`/memcpy/`FTL_WriteSector` RMW，成功后才 `tlsf_free`，槽位 `ZRAM_SLOT_SWAP`，失败 `-4`）；load 侧三态分支（`ZRAM_SLOT_SWAP`→FTL 读回，失败 `-6`；`slot&ZRAM_SLOT_RAW`→memcpy；否则 LZO 解压）；新增 `g_zram_raw_cnt`/`g_zram_realloc_fail_cnt`/`g_zram_peak_used`/`g_mem_cr_samples`，沿用 OP-039 的 `g_zram_oom_cnt`/`g_swap_out_cnt`/`g_swap_in_cnt`；caller 新增 `-4/-5/-6` 分支映射到 FSR 8/9/10 |
| `OSLoader/start.c` | +16/−6 | M6 压缩率改为按 `g_mem_cr_samples` **有效样本**求均值（旧实现恒除 16）；`Mem Stats` 行尾追加 `Raw:%lu RFail:%lu Peak:%lu` |

**M4 输出口径偏差**：设计写"新增 `ZRAM Stats` 行"；实作并入既有 `Mem Stats` 行尾（同一 3 s 打印点，避免再加一行串口带宽），字段：`ZRAM:used/total Cr:%% ZOOM: ZOOMp: SwpOut: SwpIn: Raw: RFail: Peak:`。

**TEMP A/B/C（已全部还原：源码 `TEMP_OP010|TEMP OVF` 命中 0，`git diff` 4 文件为最终版）**
- 手段：TEMP 注入 `sz=PAGE_SIZE+64+3+64`（1,155 B，模拟 LZO 最坏不可压缩页）+ `init_memory_pool(sizeof(ZRAM)/DIV, ZRAM)` 缩池；DIV=24（DIV=8 时 130 s 仅 3 次脏页写回，不足以触发 OOM；另 80–100 s 的运行尚未到首次写回，不能当挂死）。
- **A 基线（两宏=0）** tag `op010-tempA2`（100 s）：`ZRAM OUT OF MEMORY`；`ZOOM:1 ZOOMp:1 RFail:1 SwpOut:0`；PF `P:1` → guest 冻结（缺陷复现）。
- **B 修复（两宏=1）** tag `op010-tempB3`（150 s，EMU-02 **PASS**，271 行）：`ZOOM:0 ZOOMp:0 RFail:33 SwpOut:32 SwpIn:6`、`Cr:112%`（inflate 生效）；`TEMP OVF enter/read=0/write=0` 打印覆盖 **32 次 FTL RMW 写 + 6 次读回**，全 `read=0/write=0`（无 FTL 错误），guest 正常 boot、panic 0 ⇒ M3 溢出路径可写可读不挂死。
- **C 关溢出（`ZRAM_SWAP_OVERFLOW=0`）** tag `op010-tempC`（150 s）：`ZOOM:1 ZOOMp:1 RFail:1 SwpOut:0`、无 panic 文本但 `P:1`/冻结 ⇒ 开关与错误码路径有效，硬 OOM 仍保留 panic 语义。

**门禁（clean，删 `build/` 后）**
- `out\emu02\emu02.ps1 -Tag op010-final -Seconds 120`：**0 error / 9 warning（=基线）**，构建 13 s；verdict **PASS**（201 行，`Booting...` 2 / `System Booting...` 1 / `SYSTEM STATUS` 1 / `Virtual Memory Enable.` 1；panic·timeout·psense·noSystem·interrupted 全 0）；`result.json` 在 `D:\github\HP39GLL\out\emu02\runs\op010-final\`。
- 正常路径串口：`Mem Stats: HeapMin:7276 ZRAM:4240/94208 Cr:5% ZOOM:0 ZOOMp:0 SwpOut:0 SwpIn:0 Raw:0 RFail:0 Peak:4240`；`Memory Compression Rate:0.31`（M6 生效；正常负载压缩到 31%，故 `Raw=0`）。
- 证据目录（仓外，不提交）：`out/emu02/runs/{op010-tempA2,op010-tempB3,op010-tempC,op010-final}`。

**尺寸（同路径 clean 对比；基线=HEAD `801dd16`）**

| 产物 | HEAD `801dd16` | OP-010 `8ded3af` | Δ |
| :--- | ---: | ---: | ---: |
| `rom.elf` text | 93,505 | 93,946 | +441 |
| `rom.elf` data | 2,108 | 2,108 | 0 |
| `rom.elf` bss | 388,576 | **388,136** | **−440** |
| `rom.elf` dec | 484,189 | **484,190** | **+1** |
| `rom.bin` | 95,648 | 96,088 | +440 |
| `OSLoader.sb` | 95,872 | 96,320 | +448 |
| `ExistOS.sys` | 5,276,116 | 5,276,116 | 0 |

- 新计数器符号（`nm`，最终镜像）：`g_zram_peak_used 0x00116752`、`g_swap_out_cnt 0x00116756`、`g_mem_cr_samples 0x00116788`、`g_zram_raw_cnt 0x00116792`、`g_zram_realloc_fail_cnt 0x00116796`、`g_swap_in_cnt 0x00116804`、`g_zram_oom_cnt 0x00120964`、`g_zram_oom_panic_cnt 0x00120960`。
- **RAM 口径说明**：新增 20 B 计数与代码 +441 B text，但 bss −440 B 抵消，`dec` 仅 **+1 B**；bss 下降来源未查明（疑为链接布局/对齐），登记 **V14**。RAM 预算（余 ≈40 KB）不受影响。

**§9 待验证清单更新**
- **V1**：仍待验证（未打印 `init_memory_pool` 返回值/首次 `malloc`）。
- **V2**：部分答（用注入 1,155 B 页直接模拟，未统计真实 LZO `max(sz)`）；仍待真机/长跑。
- **V3**：实测正常负载 `Cr:5%`、`ZRAM 4240/94208`（≈4.5%）；真实按任务分布仍待真机。
- **V5/V8**：仍待真机（EMU `snapshot=on` 不落盘、ECC 恒不报错；未加 `FTL_GetSectorSize` 运行期断言）。
- **V6**：M6 已生效（`Cr:5%`、`Memory Compression Rate:0.31`）；与 guest 侧显示值一致性仍待验证。
- **V9**：空槽位 stale-data 路径未改（维持另立 OP）。
- **V10**：`#error` 已落 `VM_RAM_SIZE/PAGE_SIZE=3,072 ≤ FLASH_FTL_DATA_SECTOR=4,096`；OP-026 客态扩展后需重算。
- **V11**：**已答**：`FSR_ZRAM_OVERFLOW_FAIL/FSR_LZO_FAIL/FSR_SWAP_IO_ERR` 全仓仅出现于 `vmMgr.h:31-33` 与 `vmMgr.c:887/893/899/920`，guest（`System/`）无任何 FSR 解析（唯一 `FSR` 命中为 FatFs 的 `LFSR` 无关词），无冲突。
- **V12**：**已答**：DIV=8 在 130 s 内仅 3 次写回，故 C3 改用 DIV=24 + 不可压缩注入；标签与绝对页数见上。
- **新增 V13**：正常路径 `Raw=0`（负载可压缩），直存分支仅在 TEMP B 中以注入页验证；真实"不可压缩页"来源（如 KhiCAS 位图/字体缓存）待真机统计。
- **新增 V14**：`bss −440` 抵消 `text +441` 的原因（链接布局/对齐）待 `--print-map` 复核，净 RAM 影响 ≈0。
- **新增 V15**：溢出路径的掉电一致性/写放大仅在 EMU 验证（32 写 + 6 读不挂死），真机 NAND 寿命影响待评估（与 §7 R1 一致）。

**回滚**：`git revert 8ded3af` 即可整体回退（单 commit）；M5 宏可先置 `ZRAM_DIRECT_STORE=0`/`ZRAM_SWAP_OVERFLOW=0` 软关闭（行为回到基线 + 计数保留）。无持久化状态：`ZRAMAddress_Tab` 每次启动 `memset`，swap 残留内容下次启动失效。

**后续**：OP-032 与本 OP 无文件交叉（显示 vs VM），可在 `8ded3af` 之上 rebase；OP-012（swap 区/数据区边界）已因 M3 首次可达而前置必要，`#error` 是最小落地形式，OP-012 实施时改为运行期检查。
---

## 14. 回退记录（2026-11-29，EMU-03 门禁发现 guest panic）

**结论：OP-010 固件在正常路径导致 guest `System Panic![MEMORY UNMAP]`，已整体回退（`9281348`，revert `8ded3af`）；本设计的 M1–M6 保留为待修复候选，重新实施前必须用 EMU-03 稳定态 golden 作门禁。**

**证据链（均为同一 EMU-03 schedule `200,225,f2@85`、`--golden-set desktop2`、crop `22,190,553,425`）**

| 构建 | tag | head | 串口 `Access Invalid` | `Create UI Display.` | golden t=200 |
| :--- | :--- | :--- | ---: | ---: | :--- |
| OP-010（正常宏） | `op032-smoke` / `op032-golden1` | `a770570` | **1**（`01006c06`） | **0** | ratio 0.8206 = `System Panic![MEMORY UNMAP]` 屏 |
| OP-010 + OP-032 WIP | `op032-golden1` | `a770570` | 1 | 0 | 同上 |
| OP-010 + guest 侧改动全部撤销 | `op032-bisect-noguest` | `a770570` | 1（`6c020054`） | 0 | — |
| **OP-010 固件 revert** | `op032-probe-noop010` | `9281348` | **0** | **1** | ratio 0.2138（“flash not initialized”，F2 时机问题；无 panic） |

**判定**：guest 二进制在 OP-010 前后**完全相同**（`ExistOS.sys` 5,276,116 B 不变），panic 仅由 loader 侧改动触发 ⇒ 回归位于 `vmMgr.c` 的写回/换入路径（M1 事务化 / M2 直存 / M3 溢出 / 加载三态分支）。回退后 235 s 长跑恢复 guest UI，证明 0.2138 是既有的 F2 时机现象（此前 `op009c-golden` 为 0.0000），不是 panic。

**与 OP-039 的界分**：`op039-final5`（head `2a2d6d6`，95 s）无 fault、有 `Create UI Display.`；首个 fault 出现在 OP-010 的 `op010-final`（120 s）。**待验证**：更长窗口复测 2a2d6d6 以排除“仅在 >100 s 才暴露”的可能。

**后续修复要求（OP-010b）**
1. 用 `git revert 9281348` 恢复本设计代码后，必须**先**在 `opt/op-010b-*` 上定位根因（优先审 `save_cache_page` 三态读/写与 `zram_swap_overflow` 的槽位释放顺序、`ZRAMAddress_Tab` 空槽/标记混用），再逐 M 二分（M1 → M2 → M3 → 加载分支）。
2. 门禁增补：除 EMU-02 外，**必须**跑 EMU-03 golden（`ratio ≤ 0.005` 且 `Access Invalid` 计数 0、`Create UI Display.` ≥1）；EMU-02 只断言串口标记，**不能**发现此类 guest panic（本轮教训）。
3. 回滚方案不变：`git revert <新 commit>`；宏开关仍可软关。

## 15. 实施记录：OP-010b 根因修复（2026-11-29）

> 本节记录 §14 回退后的定位与修复。分支 `opt/op-010b-zram-fix`（自 `fb1b753`），固件 `aa80359` + 本文档 commit。

### 15.1 根因（file:line）

OP-010 的槽位标志位假设 TLSF 返回块指针 **8 字节对齐**，据此用 `slot & ~7u` 取真实指针；但本仓库 TLSF 只保证 **word（4 B）对齐**：

- `OSLoader/VmMgr/tlsf/tlsf.c:129`：`#define BLOCK_ALIGN (sizeof(void*) * 2)`（8）
- `OSLoader/VmMgr/tlsf/tlsf.c:140`：`BHDR_OVERHEAD = sizeof(bhdr_t) - MIN_BLOCK_SIZE`
- `OSLoader/VmMgr/tlsf/tlsf.c:191-201`：`bhdr_t` 含 `prev_hdr`、`size` 与 `union { free_ptr; uint8_t buffer[1]; }`，`buffer` 相对块头偏移 8 → 返回给用户的指针 = 块头 + 8，**低 3 位由 `prev_hdr`/`size` 决定，不保证 bit2=0**
- `OSLoader/VmMgr/tlsf/tlsf.c:469`：`mem_pool must be aligned to a word`（只要求 pool 起点 word 对齐）
- 块大小按 `ROUNDUP_SIZE` 8 对齐 ⇒ 指针低 2 位恒 0，**bit2 可随 pool 起点/块头偏移为 1**
- `OSLoader/VmMgr/vmMgr.c:95`：`uint8_t ZRAM[ZRAM_SIZE];` 原无对齐属性，pool 起点为链接器给出的任意地址
- `OSLoader/VmMgr/vmMgr.c` 的 `#define ZRAM_SLOT_MASK (~7u)` 因此会篡改一半左右的真实块指针

后果：错误指针传给 `tlsf_realloc(old, sz)` → TLSF 块头被改写 → 堆/页内容损坏 → guest 取到坏页 → `Access Invalid Address:01006c06` → `System Panic![MEMORY UNMAP]`。这解释了 §14 的「guest 二进制不变、仅 loader 改动触发 panic」以及 EMU-02 串口断言无法发现（panic 发生在 guest UI 启动后）。

### 15.2 修复（最小改动）

1. `ZRAM_SLOT_MASK` 由 `~7u` 改为 `~3u`（只用低 2 位：`0`=空闲、`1`=swap 占位、`ptr|2`=原页直存，4 B 对齐下 bit0/bit1 仍恒 0，语义不变）；
2. `ZRAM` 数组显式 `__attribute__((aligned(4)))`，并加注释锁定「TLSF 仅 word 对齐」这一前提；
3. 槽位编码注释同步改写（低 2 位、4 B 对齐、误用 `~7u` 的后果）；
4. 其余 OP-010 逻辑（M1 事务化 / M2 直存 / M3 溢出 / M4 错误码与计数 / M6 压缩率）与 `SystemConfig.h`、`vmMgr.h`、`start.c` 改动**保持不变**。

固件 diff：4 文件 **+187/−24**（`SystemConfig.h` +18、`vmMgr.h` +3、`vmMgr.c` +150/−18、`start.c` +16/−6）。

### 15.3 A/B/C 证据（EMU-02 串口断言，仓外 `out/emu02/runs/op010b-*`）

| tag | 构建 | 窗口 | 行数 | panic | Access Invalid | CreateUI | 关键计数 |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | :--- |
| `op010b-fixed` | 修复后 | 130 s | 451 | 0 | 0 | 1 | ZRAM 3224→21624、Cr:21%、Peak:21624 |
| `op010b-tempA` | TEMP 掩码回 `~7u` | 130 s | 345 | 1 | **1**（`01006c06`） | 0 | ZRAM 卡 4256 → 复现缺陷 |
| `op010b-tempB` | 修复 + 强制不可压缩 + 池/24 | 150 s | 528 | 0 | 0 | 1 | `SwpOut:134 SwpIn:119 RFail:134 Cr:112%`（M3 溢出往返健康） |
| `op010b-tempC` | 修复 + 强制不可压缩（满池） | 140 s | 533 | 0 | 0 | 1 | `Raw:152 RFail:0`、ZRAM 87848/94208（M2 直存健康） |

TEMP B/C 的注入手段：在 MINILZO 成功后临时覆盖 `sz = PAGE_SIZE + 64 + 3 + 64`（1155 > `ZRAM_RAW_THRESHOLD`，走直存/溢出），并用 `init_memory_pool(sizeof(ZRAM) / 24, ZRAM)` 缩池制造池满；提交前已全部移除（`TEMP_OP010B` 全仓命中 0）。

### 15.4 门禁（clean build，删 `build/` 后；HEAD 修复前 `fb1b753`）

- clean build：**0 error / 9 warning（=基线）** 13 s；
- `rom.elf` text **94,082** / data 2,108 / bss 388,000 / **dec 484,190（基线 484,189，+1）**；
- `rom.bin` **96,224**（基线 95,648，+576）、`OSLoader.sb` **96,448**、`ExistOS.sys` **5,277,124（不变，loader-only 改动）**；
- EMU-02 `op010b-final`（120 s）：**PASS**，406 行，`Create UI Display.`=1、`Access Invalid`=0、panic/timeout/psense/noSystem/interrupted 全 0，`Mem Stats: HeapMin:9492 ZRAM:22056/94208 Cr:21% ZOOM:0 ZOOMp:0 SwpOut:0 SwpIn:0 Raw:0 RFail:0 Peak:22056`；
- EMU-03 `op010b-golden`（250 s，schedule `f2@142,200,230`，crop `22,190,553,409`，`--key-hold-ms 600`）：**PASS**，t=200/230 均 `ratio=0.0000`（changed 0/116,289），markers 全 0 错误。

### 15.5 偏差与发现

1. 设计 §11 原定 2 个 commit（C1 语义/C2 计数），实际以 **1 个固件 commit** 重放 OP-010 并含掩码修复（同文件 hunk 交错，拆分会引入索引重建风险）；
2. `rom.elf` text +577 与 bss −576 恰好抵消（dec +1），原因未查明，与 §13 记录的 −440 现象同类，登记 **V15**（待验证：链接器 section 布局/常量池搬移；RAM 总量不变）；
3. M2/M3 在自然负载下不触发（guest 页压缩到 ~21–31%），故用 TEMP 强制路径取证（B/C）；真实掉电下的 swap 溢出写放大仍待真机（V5 不变）。

### 15.6 V 条目更新

- V1（溢出路径正确性）→ **已答**（TEMP B：134 次写 + 119 次读回、panic 0）；
- V2（原页直存正确性）→ **已答**（TEMP C：Raw 152、RFail 0、CreateUI 1）；
- V11（新 FSR 8/9/10 无人解析）→ 维持已答（guest `System/` 无解析）；
- V5（真机掉电窗口）→ 仍待真机；新增 **V15**（text/bss 抵消待解释）。

### 15.7 回滚

`git revert aa80359`（固件）与本文档 commit 即可整体回退到 `fb1b753`；`ZRAM_DIRECT_STORE=0` / `ZRAM_SWAP_OVERFLOW=0` 可在不改代码的情况下软关直存与溢出。

### 15.8 教训

1. 低位标志指针编码必须按分配器的**真实**对齐保证取值（本仓库 TLSF 是 word，不是 8 B）；
2. EMU-02 只断言串口标记，**不能**发现 guest 级 panic/图形异常；OP-010 类 loader 改动必须同时跑 EMU-03 golden（`ratio≤0.005` + `Access Invalid`=0 + `Create UI Display.`≥1）；
3. 「EMU-02 PASS」不等于「guest UI 可用」，本轮由 golden 才暴露。

