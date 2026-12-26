# OP-033 缺页与页表性能（TLB flush 合并：设计 + 实施记录）

- **分支**：`opt/op-033-pagecache`（父 `27ecbe8`）
- **固件提交**：本提交（`git log -1 --format=%H`；父 `27ecbe8`；标题 `vm: coalesce redundant TLB flushes on page-table updates and boot page reset (OP-033)`）
- **改动量**：3 文件 **+43 / −16 行**（`mmu.c` +30/−6、`mmu.h` +3/−0、`vmMgr.c` +10/−10）
- **结论**：落地可验证的低风险子集 (a)「去冗余 TLB flush」；「整扇区读」「页缓存哈希 / 首次写双缺页」给出设计评估，本轮不落地（理由见 §5）。

---

## 1. 问题定义

对应审计条目 `audit/02-summary.md:157`（OP-033）。审计判定「boot 期 9,216 次 flush」；本节给出源码证据与实测复核。

### 1.1 每次 PTE 更新都全 TLB flush

- `OSLoader/VmMgr/mmu.c`：`mmu_invalidate_tlb()`（改前 `:116-123`）为单条 `MCR p15,0,r0,c8,c7,0`（改前 `:121`），ARM926EJ-S 上为**全局 TLB 失效**。
- `mmu_unmap_page()`（改前 `mmu.c:311-360`）末尾 `:359` 无条件调用它；`mmu_map_page()`（改前 `:362-430`）末尾 `:429` 同样。
- 因此一次 PTE 更新 = 一次全 TLB flush；缺页路径一次要 unmap + map + 显式收尾 = **2~3 次**：
  - VROM 缺页：旧页 unmap（改前 `vmMgr.c:881`）+ map（`:890`）+ 末尾（`:901`）；
  - VRAM 缺页：旧页 unmap（`:944`）+ map（`:1027`）+ 末尾（`:1038`）；
  - 写缺页：unmap（`:1155`）+ map（`:1156`）+ 末尾（`:1162`）。

### 1.2 boot 期 9,216 次逐页 flush

`vmMgr_ReleaseAllPage()` 的 `SEPARATE_VMM_CACHE` 分支（改前 `vmMgr.c:742-795`，本配置 `USE_HARDWARE_DFLPT=1` 时实际编译该分支）：

- VROM 循环（`:782-785`）：`VM_ROM_SIZE=6MB / PAGE_SIZE=1024` ⇒ **6,144** 次 `mmu_unmap_page(i)`（每次 1 次 flush）；
- VRAM 循环（`:786-790`）：3MB/1KB ⇒ **3,072** 次 `mmu_unmap_page(i)`；
- 循环后 `:792` 再显式 flush 一次；合计 **6,144 + 3,072 + 1 = 9,217** 次，与审计口径 9,216 一致（另加 `mmu_init` 内部 1 次）。
- 同一循环内每次 unmap 后还紧跟按 VA 的 cache clean/invalidate（VROM 32 条、VRAM 64 条 32B 行操作），顺序讨论见 §2.2。

### 1.3 影响面

- boot 阶段：`vmMgr_init()` 只在 `OSLoader/boot/services/vm_service.c:10` 调用一次（开机一次），上述 flush 全部集中在启动路径；
- 运行期：每次缺页分派（`vmMgr_task()`，改前 `vmMgr.c:838-1214`）都走 §1.1 的 2~3 次 flush。

---

## 2. 修改

### 2.1 修改清单（行号为改后工作树）

| 文件 | 位置 | 修改 | 语义 |
| :--- | :--- | :--- | :--- |
| `OSLoader/VmMgr/mmu.c` | `:311-371` | `mmu_unmap_page` 拆成 `static int mmu_unmap_page_inner()`（只改 PTE，成功 `return 1`、seg0 错误 `return 0`）+ 新 `mmu_unmap_page_noflush()` + 原 `mmu_unmap_page()` 改为 `if (inner()) mmu_invalidate_tlb();` | 保留原默认语义无损；新增可延迟 flush 的入口 |
| `OSLoader/VmMgr/mmu.c` | `:373-455` | `mmu_map_page` 同构改造：`mmu_map_page_inner()` / `mmu_map_page_noflush()` / 原 `mmu_map_page()` | 同上 |
| `OSLoader/VmMgr/mmu.h` | `:39`、`:41` | 新增 `mmu_unmap_page_noflush` / `mmu_map_page_noflush` 原型 | 纯增量 API，不改原有声明 |
| `OSLoader/VmMgr/vmMgr.c` | `:783`、`:787`（SEPARATE 分支）、`:822`、`:826`（`#else` 死分支同文本） | `mmu_unmap_page(i)` → `mmu_unmap_page_noflush(i)`；循环后原有 `:801` 的一次 `mmu_invalidate_tlb()` 收尾 | 6,144 + 3,072 次 flush 合并成 1 次 |
| `OSLoader/VmMgr/vmMgr.c` | `:881`/`:890`（VROM 缺页）、`:944`/`:1027`（VRAM 缺页）、`:1155`/`:1156`（写缺页） | unmap/map 改 noflush；各路径保留原有末尾一次 `mmu_invalidate_tlb()` | 每次缺页的 flush 从 2~3 次降为 1 次 |

未改动（未编译死分支或与本次无关，保持最小 diff）：`vmMgr.c:1055`/`:1118`（非 `SEPARATE_VMM_CACHE` 缺页路径）、`:1182`/`:1183`（已注释的写缺页 unmap/map）、`:1252`（`#else` init 映射循环）。

### 2.2 语义取舍

1. **缺页路径**：合并的是「两次 PTE 写之间 / PTE 写与 `vTaskResume` 之间」的 flush。该区间只有寄存器与局部变量运算，不访问被改映射，且恢复任务前必有一次 `mmu_invalidate_tlb()`（缺页任务串行处理），语义等价。
2. **`ReleaseAllPage` 顺序**：原顺序 unmap → 立即 flush → 按 VA 清 cache；新顺序 unmap（不 flush）→ 循环内按 VA 维护 cache（此时 TLB 仍持有旧物理页翻译，VA→PA 一致）→ 循环后一次 flush + `mmu_invalidate_dcache_all()`。对 ARM926EJ-S，按 VA 的 cache 维护依赖有效翻译，原顺序属架构上 unpredictable 的用法；新顺序把 flush 推后，反而更严格。
3. **默认路径不变**：未改调用点的 `mmu_unmap_page()`/`mmu_map_page()` 仍维持「更新后立即 flush」，新 API 只用在明确需要合并的位置，便于逐点审查与回滚。

---

## 3. 证据（全部为本会话实测）

### 3.1 测量方法

- **TEMP 测量版**（不入库，补丁存档 `D:/github/HP39GLL/out/op033/temp-instrument.patch`）：
  - `mmu.c` 增加 `uint32_t g_tlb_flush_cnt`，在 `mmu_invalidate_tlb()` 的 `MCR` 后自增；
  - `vmMgr.c` 用 `portBoardGetTime_us()`（`OSLoader/drivers/stmp_board.c:24`，`HW_DIGCTL` 自由运行 µs 计数，无符号取差）把 `vmMgr_ReleaseAllPage()` 分 5 段计时（drain/VROM/VRAM/tail），并在 `vmMgr_init()` 打印 `mmu_init`、`ReleaseAllPage` 的 flush 数与耗时；
  - `start.c` 的 `PF Stats` 行追加 `TLB:%lu`。
- **A/B 构建**：A = TEMP 基线（原 flush 策略）、B = TEMP + 本次改动。归档于 `out/op033/artifacts/temp-base` 与 `out/op033/artifacts/temp-a`。
- **运行环境**：QEMU stmp3770（`D:/tools/existos-dev/EmuGII/build/qemu/build/qemu-system-arm.exe`，QEMU 10.1.5），复用 `verification/emugii_gate.py` 的 fixture/inject/kill；自建 `out/op033/boot_time.py` 逐行读串口并记录宿主 `time.monotonic()`，遇 `SYSTEM STATUS` 即停；A/B 交替各 3 次取中位数。
- 串口打印的是 guest `portBoardGetTime_us()`（QEMU 未开 `-icount`，与宿主时间近似 1:1），下表按 µs 计。

### 3.2 boot 期 TLB flush 计数与 ReleaseAllPage 分段耗时（TEMP A/B）

| 指标（µs） | A：改前（3 次） | A 中位数 | B：改后（3 次） | B 中位数 | 变化 |
| :--- | :--- | ---: | :--- | ---: | :--- |
| ReleaseAllPage 总耗时 | 72,267 / 81,322 / 76,306 | **76,306** | 13,912 / 22,507 / 13,713 | **13,912** | **−62,394 µs（−81.8%，约 5.5×）** |
| VROM 循环（6,144 页） | 43,575 / 52,423 / 49,968 | 49,968 | 7,974 / 13,130 / 7,575 | 7,974 | −41,994 µs（−84.0%） |
| VRAM 循环（3,072 页） | 27,663 / 27,731 / 25,025 | 27,663 | 4,849 / 8,135 / 4,666 | 4,849 | −22,814 µs（−82.5%） |
| drain（`mmu_drain_buffer`） | 947 / 1,086 / 1,221 | 1,086 | 1,003 / 1,106 / 1,324 | 1,106 | ~0（噪声内） |
| tail（flush + icache + dcache_all） | 82 / 82 / 92 | 82 | 86 / 136 / 148 | 136 | +54 µs（噪声内） |

**boot 期 TLB flush 总次数（实测）**：

| | A：改前 | B：改后 | 变化 |
| :--- | ---: | ---: | :--- |
| `vmMgr_ReleaseAllPage()` 内 flush | 9,217（VROM 6,144 + VRAM 3,072 + 尾部 1） | **1**（仅尾部） | −9,216 |
| `vmMgr_init()` 全程累计（含 `mmu_init`） | 9,218 | **2** | **−9,216（−99.98%）** |
| 串口 `PF Stats` 的 `TLB:` 字段 | `TLB:9218` | `TLB:2` | 同上 |

串口原文（A/B 代表 run）：

```
A: TEMP RA us: total=72267 drain=947 vrom=43575 vram=27663 tail=82
A: TEMP RA flush: total=9217 drain=0 vrom=6144 vram=3072 tail=1
A: TEMP init: us=14730530 flush=9218 mmu_init_flush=1 release_flush=9217
A: PF Stats: E:0 P:0 D:0 VRAM:0 VROM:0 TLB:9218

B: TEMP RA us: total=13912 drain=1003 vrom=7974 vram=4849 tail=86
B: TEMP RA flush: total=1 drain=0 vrom=0 vram=0 tail=1
B: TEMP init: us=14714420 flush=2 mmu_init_flush=1 release_flush=1
B: PF Stats: E:0 P:0 D:0 VRAM:0 VROM:0 TLB:2
```

说明：`TEMP init us≈14.7 s` 不是有效指标——`vmMgr_init()` 主体耗时在进度条 `DisplayFillBox()` 的 LCD 等待（改前 `vmMgr.c:1230-1240`），`ReleaseAllPage` 只占其中 72 ms / 14 ms，故上表用 `TEMP RA us` 的 µs 级分段值做对照。

### 3.3 干净构建与体积（同一口径：`SOURCE_DATE_EPOCH=1700000000`，`rm -rf build` 后 SDE Release 构建）

| 指标 | 改前（`27ecbe8`） | 改后（本次工作树） | 变化 |
| :--- | :--- | :--- | :--- |
| `build/OSLoader/rom.bin` | 96,820 B，sha256 `9a60a3799fc5b38bcbd61a7c7eb316461133938538fccf5254323924a1e142c2` | 96,916 B，sha256 `aaeb708e122e55368e9fbce8f859b9bb9356c5ca1658458573fb22bb76ed6e2e` | +96 B |
| `build/OSLoader/rom.elf` | 227,172 B / sha256 `99202ea7669716111f06c84f36f084f0e435e6a3ad9c107533ed6d5b6672c044` | 227,432 B / sha256 `075da419f7bcf815e7034d07cc5ec91e86af24cbeec52adff3f4bcf30adea8c7` | +260 B |
| `rom.elf` 段：text / data / bss / dec | 94,704 / 2,116 / 387,300 / 484,120 | 94,800 / 2,116 / 387,204 / 484,120 | +96 / 0 / −96 / 0 |
| `build/System/ExistOS.sys` | 4,657,824 B，sha256 `43d96befb2dfc01c6f8184154cd3ec1f66c7535f5897e18c0f0268cd81cb3bf1` | **同一 sha256（逐字节相同）** | 0 |
| `sys.elf` 段：text / data / bss / dec | 4,653,283 / 4,532 / 27,856 / 4,685,671 | 同左 | 0 |
| 构建 error / warning | 0 / 9 | 0 / 9 | 无新增 |

`text` 与 `bss` 一增一减、`dec` 不变，来自函数拆分后的对齐/填充与短跳转；`rom.bin` +96 B 为该对齐差异，非新增数据。`ExistOS.sys` 逐字节不变，确认只动了 `OSLoader/` 单侧、未越界。

### 3.4 EMU-02 门禁（`--skip-build`，注入同一 `ExistOS.sys`）

| tag | 时长 | 结果 | serial_lines | Booting... | System Booting... | SYSTEM STATUS | Virtual Memory Enable. | panic / MTD timeout / psense / NoSystem / Interrupted |
| :--- | :--- | :--- | ---: | ---: | ---: | ---: | ---: | :--- |
| `op033-base1`（改前基线） | 90 s | PASS | 115 | 2 | 1 | 1 | 1 | 0 / 0 / 0 / 0 / 0 |
| `op033-final1`（改后） | 90 s | PASS | 117 | 2 | 1 | 1 | 1 | 0 / 0 / 0 / 0 / 0 |
| `op033-stress1`（改后） | 180 s | PASS | 126 | 2 | 1 | 1 | 1 | 0 / 0 / 0 / 0 / 0 |

两次修改后门禁结果一致（90 s 与 180 s 均 PASS）；`serial_lines` 115→117 的差来自 90 s 窗口内统计块的打印次数（boot 完成时刻与 `--seconds` kill 时刻的相对位置），marker 集合与全部异常计数不变，无新增串口消息类型。

注：首轮门禁因 `EXISTOS_VERIFY_OUT` 以 `/d/...` 形式导出，被 Windows Python 解析为当前盘绝对路径，运行目录落在 `D:/d/github/HP39GLL/out/emu02/runs/op033-*`（不在授权 `out/op033/` 下）；本会话已用原生 `D:/github/...` 路径重跑至 `out/emu02/runs`，日志 `out/op033/gate-final-rerun.log`，结果与上表一致。

### 3.5 boot 墙钟时间 A/B（干净基线 rom vs 终版 rom，各 3 次交替）

| 区间（中位数，s） | A：改前 | B：改后 | 差 |
| :--- | ---: | ---: | ---: |
| `Virtual Memory Enable.`→`System Booting...` | 23.9913 | 23.5821 | −0.41 |
| `System Booting...`→`SYSTEM STATUS` | 2.3027 | 2.3005 | ~0 |
| QEMU 启动→`SYSTEM STATUS` | 48.4372 | 47.7212 | −0.72（落在运行间散布 0.9~1.6 s 内） |

结论：墙钟差异不可分辨。预期物理节省仅 **62.4 ms**（≈0.13% of ~48 s），低于 EMU 串口逐行开销（每行约 0.3~0.4 s）与宿主调度噪声的分辨率；**boot 收益以 §3.2 的 µs 级分段实测为主证据**，墙钟时间只作「无回归」旁证。另：`Virtual Memory Enable.` 会先于首个 `Booting...` 打印（串口行序如此），`Booting...`→`Virtual Memory Enable.` 区间为负值，不作指标。

原始数据：`out/op033/boot/temp-base/results.json`、`out/op033/boot/a1/results.json`、`out/op033/boot/final-ab/results.json`。

---

## 4. 复现命令（bash；路径按本 worktree）

### 4.1 干净构建

```bash
export PATH="/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:$PATH"
export SOURCE_DATE_EPOCH=1700000000
rm -rf build
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  "-DCMAKE_EXE_LINKER_FLAGS=-Wl,-L,D:/github/HP39GLL/wt/op033/build/System"
cmake --build build
sha256sum build/OSLoader/rom.bin build/System/ExistOS.sys
```

`-L` 变通：Ninja 在 `build/` 根链接，`Script/sys_ld.script:67` 的 `INCLUDE "../../fonts/fonts_hzk16s.ld"` 需由 `-L build/System` 命中仓库根的 `fonts/`（不改仓库文件；同 `audit/00-baseline.md` 口径）。

### 4.2 TEMP 测量版 A/B（仅复测 flush 计数时需要）

```bash
git apply /d/github/HP39GLL/out/op033/temp-instrument.patch   # 在基线或本次改动上打
# 分别构建 A=基线、B=本次改动 的 rom.bin
python /d/github/HP39GLL/out/op033/boot_time.py \
  --a /d/github/HP39GLL/out/op033/artifacts/temp-base/rom.bin \
  --b /d/github/HP39GLL/out/op033/artifacts/temp-a/rom.bin \
  --sys build/System/ExistOS.sys --tag a1 --repeats 3 --seconds 60 \
  --out /d/github/HP39GLL/out/op033/boot
```

### 4.3 EMU-02 门禁（最终重跑口径）

```bash
export EXISTOS_VERIFY_OUT="D:/github/HP39GLL/out/emu02/runs"   # 必须原生 Windows 路径，勿用 /d/...
python verification/emugii_gate.py --repo /d/github/HP39GLL/wt/op033 --skip-build --tag op033-final1 --seconds 90
python verification/emugii_gate.py --repo /d/github/HP39GLL/wt/op033 --skip-build --tag op033-stress1 --seconds 180
```

---

## 5. 风险与副作用 / 未落地项

### 5.1 本次落地的风险（低）

- **正确性**：延迟 flush 的窗口内不访问被改映射；每个延迟点都在恢复被中断任务/继续执行前显式 flush；缺页任务单实例串行，无其他 CPU；`ReleaseAllPage` 只发生在 boot、此时仅单任务上下文。
- **并发/ISR**：不新增临界区、不改变中断路径；涉及函数只在 loader 任务上下文调用（`vm_service.c:10`）。
- **ABI/内存**：无结构体布局变化、无新缓冲区，`bss` 甚至 −96 B；`mmu.h` 仅增两个原型。
- **兼容性**：原有 `mmu_unmap_page()`/`mmu_map_page()` 保留「立即 flush」默认语义，其他调用点行为不变。
- **真机**：TLB flush 指令序列为标准 CP15 操作；仅 loader ROM 变化，`ExistOS.sys` 逐字节不变；无新增 MMIO/DMA/中断/时序依赖。真机运行待验证（本环境无真机）。

### 5.2 未落地 (b)：VROM 整扇区读

- 现状：VROM 缺页 `MTD_ReadPhyPage(onSector, sectorOffset, PAGE_SIZE=1024, ...)`（改前 `vmMgr.c:888` 一带），`mtd_up.c:353-390` 对 `len/offset` 不齐的情形走 `needToMoveData` 路径（DMA 到 2 KB `MTD_PageBuffer` 再 `memcpy` 片段）；一次 1 KB 缺页 = 一次完整 2 KB NAND 页事务 + 搬运。
- 设想：按 2 KB 物理扇区做「整扇区读缓存」（+2 KB RAM），一次读入 2 KB，兄弟 1 KB 页后续命中缓存，省掉重复 NAND 事务与搬运。
- 本轮不落地原因：① 改动落在 VM 热路径与 VROM LRU/一致性核心（缓存页与 LRU 链、dirty/权限、与 `mapList` 分区语义耦合），风险中高，超出本轮「低风险可验证子集」；② **不可验证**：EMU 的 NAND 读是宿主内存模拟，读事务/搬运延迟与真机 STMP3770 NAND 时序无关，无法给出可采信的收益数字；且实测 boot 到 `SYSTEM STATUS` 前 `PF Stats` 的 `VRAM/VROM` 缺页计数均为 0，EMU-02 窗口内没有可测的 VROM 缺页流量。留作真机/更长工作负载下的独立 OP。

### 5.3 未落地 (c)：页缓存哈希 / 首次写双缺页

- 现状：VRAM 写缺页用 `search_vram_cache_page_by_vaddr()` 从 LRU tail 反向线性扫描（N=`NUM_CACHEPAGE_VRAM=40`）；VROM 命中/替换同样有 O(128) 链扫描。512 KB 片上 SRAM 下，哈希表本身（桶指针 + 40~128 项索引）与 LRU 链双份维护是主要成本；缺页在单任务上下文串行，线性扫描只在缺页时跑；实测 boot 期缺页计数为 0，收益场景主要在交互期，收益量级未知。
- 「首次写双缺页」：写缺页在 cache miss 时走 `pagefault_fail("VRAM Cache Miss.")`，要消除双缺页需改「写前预取 / dirty 预判 / FTL 写回」语义，涉及数据一致性（掉电、swap 压缩块），风险高；现有 `g_page_*_fault_cnt` 无法区分双缺页，未见可复现的真实双缺页计数证据，本轮仅记录设计方向，不落地。

---

## 6. 真机侧无新增风险

- 变更仅 `OSLoader/` 三个文件；`System/ExistOS.sys` 逐字节不变（sha256 `43d96bef…`），无需重签差异；
- 无新增硬件访问、无新增中断/DMA 路径、无栈上大对象、无动态内存；
- 真机行为等价性论证依赖 §2.2 的顺序分析 + EMU-02 90 s/180 s 双跑 PASS；真机刷机验证仍属待验证项（本环境无真机）。

---

## 7. 回滚

```bash
git revert <本提交 hash>        # 或：
git checkout 27ecbe8 -- OSLoader/VmMgr/mmu.c OSLoader/VmMgr/mmu.h OSLoader/VmMgr/vmMgr.c
# 重新构建；sys 仍应为 43d96bef…，rom.bin 回到 96,820 B / 9a60a379…
```

回滚后 EMU-02 应回到基线 `op033-base1` 的 PASS 形态（115 行、全 marker）。

---

## 8. 实施记录

| 时间（本会话） | 动作 | 产物/结果 |
| :--- | :--- | :--- |
| 01:30–01:36 | 干净基线构建 + 基线 EMU-02（`op033-base1`） | 0 error/9 warning；PASS；rom.bin 96,820 B `9a60a379…` |
| 01:36–01:39 | TEMP 测量版（4 文件 9 处）+ 构建 | `temp-instrument.patch`；`TEMP RA`/`TEMP init`/`TLB:` 串口行 |
| 01:39–01:42 | TEMP A/B 实测（各 3 次） | flush 9,218→2；`ReleaseAllPage` 76.306→13.912 ms |
| 01:45–01:46 | 移除全部 TEMP 插桩（逆改）+ 编码清理 | `grep` 无 `TEMP OP-033`/`g_tlb_flush_cnt`；`git diff` 仅 3 个源码文件 |
| 01:46 | 干净构建终版 | 0 error/9 warning；rom.bin 96,916 B `aaeb708e…`；sys sha 不变 |
| 01:48 / 01:51 | EMU-02 90 s + 180 s 门禁 | 均 PASS；panic/timeout/psense 全 0 |
| 01:51–01:56 | boot 墙钟 A/B（基线 vs 终版，各 3 次交替） | 差异在噪声内（见 §3.5） |
| 01:56–02:05 | 门禁以原生 `EXISTOS_VERIFY_OUT` 重跑归档 | 见 §3.4 |

**插桩零残留复核**：`grep -rn "TEMP OP-033\|g_tlb_flush_cnt" OSLoader/` 无命中；`git status` 仅 3 个源码文件（+本设计文档）；`git diff` 不含 `start.c`。
**编码注意**：`vmMgr.c` 首行原有 UTF-8 BOM，编辑工具处理过程中曾被剥离，已按字节恢复（`od -An -tx1` 首字节 `ef bb bf`），最终 diff 只含实质行；工作区 CRLF 由 git autocrlf 维护，未被改写。

---

## 9. 给三份汇总文档的更新要点

- `audit/02-summary.md:157`（OP-033）：状态「待确认」→「已验证（子集 a）」；证据补 `mmu.c:311-455`、`vmMgr.c:783/787/822/826/881/890/944/1027/1155/1156`；收益由 `[估]` 改为实测：**boot 期 TLB flush 9,218→2（−9,216，−99.98%）、`vmMgr_ReleaseAllPage()` 76.3→13.9 ms（−62.4 ms，−81.8%）、每个缺页 flush 2~3→1 次**；未落地项注明「整扇区读/页缓存哈希/首次写双缺页：EMU 不可量化或风险高，留待真机专项」。
- `audit/TASKS.md`（由 Lead/汇总维护者更新）：OP-033 标记完成子集 (a)、产物 sha（rom.bin `aaeb708e…`、sys `43d96bef…` 不变）、门禁 tag `op033-final1`/`op033-stress1` 均 PASS。
- `audit/00-baseline.md`：可补充「OP-033 后 rom.bin 96,916 B / sha `aaeb708e…`；sys 不变」对照行。
