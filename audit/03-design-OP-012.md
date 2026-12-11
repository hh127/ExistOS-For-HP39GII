# OP-012 swap/数据区边界约束（设计 + 实施记录）

> 分支 `opt/op-012-bounds`（自 `c066b59` = OP-043 文档提交切出）；改动 4 文件 **+47/−5**；固件提交见 §8。
> 日期 2026-12-11；工具链 arm-none-eabi-gcc 10.3；基线 build-125-opt @ `c066b59`（96 commits ahead `af62335`）。

## 1. 问题定义

### 1.1 一块 flash 扇区空间被三种用途共享，但只有一处弱断言

loader 把 flash 的 2 KB 扇区地址空间分成「保留区」与「FTL 数据区」两段：

- FTL 数据区（guest FS）从逻辑扇区 `FLASH_FTL_DATA_SECTOR = 4096` 起（`OSLoader/Config/SystemConfig.h:143`，注释「8MB Start」，即 4096 × 2048 B = 8 MiB 偏移）；
- 保留区是 `[0, 4096)`：swap 溢出面（`ZRAM_SWAP_SECTOR_BASE = 0`）与系统图/其他保留扇区都在这里。

实测 FTL 容量 **43,203 扇区**（`out/emu02/runs/op012-final1/serial.log:43` `FTL capacity 0/43203 (0 K/ 86406 K)`），故 guest FS 可用 **39,107 扇区**。

结论：任何「写扇区号」的代码若越过 `FLASH_FTL_DATA_SECTOR` 的下界或 `FTL_GetSectorCount()` 的上界，就会静默覆写另一用途的数据；本项把这层契约显式化。

### 1.2 swap 溢出区上界量纲混用（静态断言失效）

改前 `OSLoader/Config/SystemConfig.h:159-161`：

```c
#define ZRAM_SWAP_SECTOR_BASE   (0)
#if (ZRAM_SWAP_SECTOR_BASE + (VM_RAM_SIZE / PAGE_SIZE)) > FLASH_FTL_DATA_SECTOR
#error "swap overflow region overlaps FTL data area (see OP-012)"
#endif
```

左侧是 **guest 页数**（`PAGE_SIZE` 为 1024 或 4096），右侧是 **2 KB FTL 扇区数**，量纲不同。实际回写扇区按 `vmMgr.c:885` / `vmMgr.c:948` 计算：

```c
CachePageVRAMCur->onSector = mapinfo->PartStartSector
    + ((currentFault.FaultMemAddr - mapinfo->VMemStartAddr) & 0xFFFFFC00) / 2048;
```

即 **字节偏移 / 2048 = 扇区号**。因此上界必须用 `VM_RAM_SIZE / 2048` 比较：

| 配置 | `VM_RAM_SIZE` | `PAGE_SIZE` | 改前左侧（页数） | 真实扇区上界 | `FLASH_FTL_DATA_SECTOR` | 改前是否漏判 |
| :--- | ---: | ---: | ---: | ---: | ---: | :--- |
| 当前默认（`USE_TINY_PAGE=1`） | 3 MiB | 1024 | 3,072 | **1,536** | 4,096 | 恰好通过（但量纲是错的） |
| `USE_TINY_PAGE=0` | 3 MiB | 4096 | 768 | **1,536** | 4,096 | 通过 |
| 假设扩到 12 MiB（`USE_TINY_PAGE=0`） | 12 MiB | 4096 | 3,072 | **6,144** | 4,096 | **漏判 → swap 覆写 FS 数据区** |

⇒ 当前配置不可达（`1,536 ≤ 4,096`），但断言本身不具备「扩展 guest RAM 时报警」的能力，正是 OP-010 让 swap 溢出首次可达后必须前置修复的点（见 `audit/03-design-OP-010.md:248-253`、`audit/02-summary.md:131`）。

### 1.3 swap 回写/回读路径无运行期上界

- `zram_swap_overflow()`（`OSLoader/VmMgr/vmMgr.c:424` 起）直接用 `cache_page->onSector` 调 `FTL_ReadSector/FTL_WriteSector`（`:431`/`:436`）。若映射表/故障地址异常，`onSector` 落在数据区时会把压缩页写进 guest FS。
- 池满回读分支（`vmMgr.c:953` 起）同样直接读，无上界检查。

### 1.4 LLAPI flash 页 SWI 无上界，TRIM 可回绕

`OSLoader/LowLevelAPI/llapi.c`：

- `LL_SWI_FLASH_PAGE_READ` / `WRITE`（改前 `:575-635`）：只校验 buffer 的 VA（`vmMgr_checkAddressValid`），**`spage`/`pages` 完全不校验**，直接 `FTL_ReadSector(FLASH_FTL_DATA_SECTOR + spage, ...)`；
- `LL_SWI_FLASH_PAGE_TRIM`（改前 `:624-627`）：`FTL_TrimSector(FLASH_FTL_DATA_SECTOR + currentCall.para0)`，`para0 = 0xFFFFF000` 时 32 位加和回绕到扇区 0 → trim 掉 swap/系统图保留扇区；而 `FTL_TrimSector` 本身无上界（`OSLoader/HAL/FTL_up.c:313-405`，Read/Write 有 `sector > max_ftl_pages` 检查，Trim 没有）；
- `LL_SWI_FLASH_PAGE_NUM`（改前 `:647-651`）：`FTL_GetSectorCount() - FLASH_FTL_DATA_SECTOR` 为负时以 uint32 透给 guest。

### 1.5 MSC 容量回调的负差值

`OSLoader/msc_disk.c:219-224`（`MSC_CONF_SYS_DATA` 分支）改前 `*block_count = FTL_GetSectorCount() - FLASH_FTL_DATA_SECTOR;`：容量小于保留区时负差值转 `uint32_t`，主机看到约 4 G 扇区的巨量容量。

### 1.6 可达性

正常路径不触发：FatFS 的 `diskio.c:52/74/107`、`SystemFs.c`、MSC SYS_DATA 容量都来自同源 `ll_flash_get_pages()`。本项属**契约与防御加固**（低风险、零常规路径行为变化），收益是「guest RAM/FTL 布局扩展时不会静默覆写 FS 数据区」。

## 2. 修改

### 2.1 文件改动表

| 文件 | 位置 | 改动 |
| :--- | :--- | :--- |
| `OSLoader/Config/SystemConfig.h` | `:157-164` | 量纲改 `VM_RAM_SIZE / 2048`；补 3 行注释说明 onSector 的字节/扇区语义与 `USE_TINY_PAGE` 差异 |
| `OSLoader/VmMgr/vmMgr.c` | `:112-116` | OP-026 断言块后新增 2 条 `_Static_assert`：swap 区上界 ≤ `FLASH_FTL_DATA_SECTOR`；`ZRAM_COMPRESSED_SIZE/2048 ≤ VM_RAM_SIZE/2048` |
| 同上 | `zram_swap_overflow()` `:426-429` | `onSector >= FLASH_FTL_DATA_SECTOR` 时返回 -4（保持原「槽位与脏位不变」语义） |
| 同上 | 池满回读 `:955-960` | 越界 → `FSR_SWAP_IO_ERR` + `pagefault_fail("SWAP SECTOR OUT OF RANGE")` |
| `OSLoader/LowLevelAPI/llapi.c` | `:580-586`、`:612-618` | READ/WRITE 在 buffer 校验前判 `limit = FTL_GetSectorCount() - FLASH_FTL_DATA_SECTOR`，`limit<=0 || spage>=limit || pages>limit-spage` → `*pRet=-1; break;` |
| 同上 | `:639-645` | TRIM 仅当 `limit>0 && para0<limit` 才 `FTL_TrimSector`（越界静默丢弃） |
| 同上 | `:648-651` | PAGE_NUM 返回 `limit>0 ? limit : 0` |
| `OSLoader/msc_disk.c` | `:222-227` | `int sectors` 中间量，负值 clamp 为 0 再上报 |

合计 **4 文件 +47/−5**（不含文档）。

### 2.2 扇区空间布局（数值）

```text
FTL 逻辑扇区（每扇区 2048 B）
0                     1536        4096                              43203
|<---- swap 区 ------>|<-- 保留 -->|<-------- guest FS (FTL 数据区) ------>|
  最多 1,536 扇区      系统图等       39,107 扇区（76.4 MiB）
  由 VM_RAM_SIZE/2048    (未动)       spage 0..39106（LLAPI 口径）
  决定（3 MiB → 1536）
```

### 2.3 运行期校验语义（为什么这样处理）

- **READ/WRITE 返回 -1**：guest 侧 `DECDEF_LLSWI(int, ...)` 本就按返回值处理 I/O 错误，FatFS 收到 `FR_DISK_ERR`；不 panic、不静默改成截断，保持既有错误路径。
- **TRIM 越界 no-op**：接口是 `void`，原行为是「越界也去 trim」（危险）；改为不动作。
- **PAGE_NUM / MSC 容量 clamp 0**：把「负容量」变成「容量为 0」，主机侧最多看到无介质而不是 4 G 扇区。
- **swap 越界 fail-fast**：写路径返回 -4（OP-010 既有失败码，触发 guest 侧内存不足语义）；回读路径走 `pagefault_fail`，进程收到段错误。均优于静默破坏 FS。

### 2.4 断言清单

| 位置 | 类型 | 断言 |
| :--- | :--- | :--- |
| `SystemConfig.h:162` | `#error` | `(ZRAM_SWAP_SECTOR_BASE + VM_RAM_SIZE/2048) > FLASH_FTL_DATA_SECTOR` → 编译失败 |
| `vmMgr.c:113-114` | `_Static_assert` | `(ZRAM_SWAP_SECTOR_BASE + VM_RAM_SIZE/2048) <= FLASH_FTL_DATA_SECTOR` |
| `vmMgr.c:115-116` | `_Static_assert` | `ZRAM_COMPRESSED_SIZE/2048 <= VM_RAM_SIZE/2048` |

## 3. 证据

### 3.1 clean SDE 构建

- `SOURCE_DATE_EPOCH=1700000000`，`rm -rf build` 后 configure + build：**0 error / 9 warning（=基线，全部 khicas register）**；
- `verify_sb: OK ... (96832 B, 6052 blocks, v1.1, 1 sections, first tag block 9)`（OP-043 为 96,704 B/6044 blocks）；
- `System Symbol Hash: 40948ec3`（与 OP-041/OP-043 SDE 基线相同，System 侧无改动）。

### 3.2 System 镜像逐字节不变

A/B 两次构建的 `build/System/ExistOS.sys` 均为 **4,656,440 B、sha256 `BDE0DF23742D18EB865E9648CE5573626E490946B5CA47582818E08BFBABB2B7`**，`sys.elf` text 4,651,899 / data 4,532 / bss 27,856 / dec 4,684,287 全同（= OP-041/OP-043 SDE 基线）⇒ 本项全部落在 loader，guest System 零影响。

### 3.3 同路径 loader A/B（stash 法，排除构建路径字符串长度干扰）

| 产物/字段 | 改前 | 改后 | 差 |
| :--- | ---: | ---: | ---: |
| `rom.bin` | 96,472 | **96,600** | **+128** |
| `rom.bin` sha256 | `73ff50c9…` | `f1962a50…` | — |
| `rom.elf` text | 94,356 | **94,484** | **+128** |
| `rom.elf` data | 2,116 | 2,116 | 0 |
| `rom.elf` bss | 387,648 | **387,520** | **−128** |
| `rom.elf` dec | 484,120 | 484,120 | 0 |
| `OSLoader.sb` | 96,704（6044 blocks） | **96,832（6052 blocks）** | **+128（+8 blocks）** |
| `ExistOS.sys` | 4,656,440 `BDE0DF23…` | 4,656,440 `BDE0DF23…` | 0 |

bss 减少 128 B 不是 RAM 收益：loader 链接脚本把 `.bss` 终点固定在 `__HEAP_START`（`MemLayout.h` 的 `LDR_HEAP_END`，见 OP-026），text 增长的 128 B 由 bss 让出，`dec` 总量不变 ⇒ 堆/栈/模式栈布局与改前完全一致。

### 3.4 符号级 A/B（`arm-none-eabi-nm -S --size-sort`，1061 个符号）

| 符号 | 改前 | 改后 | 差 | 归属 |
| :--- | ---: | ---: | ---: | :--- |
| `LLAPI_Task_thumb_entry` | 0x62c | 0x674 | **+72** | READ/WRITE/TRIM/PAGE_NUM 四段校验 |
| `vmMgr_task` | 0x478 | 0x48c | **+20** | 回读越界分支 |
| `zram_swap_overflow` | 0x68 | 0x70 | **+8** | 写路径越界返回 |
| `tud_msc_capacity_cb` | 0x60 | 0x64 | **+4** | 容量 clamp |
| 合计 | | | **+104** | 其余 +24 B 为对齐 |

无符号增删、无其他函数尺寸变化 ⇒ 改动面与预期完全一致。

### 3.5 编码门禁

`python Script/check_encoding.py` → `encoding gate: OK (350 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)`。

### 3.6 运行门禁

- **EMU-02 `op012-final1` PASS**：102 行串口；`Booting...` 2 / `System Booting...` 1 / `SYSTEM STATUS` 1 / `Virtual Memory Enable.` 1；`System Panic`、`MTD Waiting Timeout`、`psense compare ERROR`、`No System Installed`、`Boot Interrupted` 全 0；注入 `sys_bytes = 4,656,440`、`sys_sha256 = BDE0DF23…`。目录 `out/emu02/runs/op012-final1`。
- **EMU-03 `op012-golden1` PASS**：250 s、165 行串口、2 截图；t=200 / t=230 与 golden `desktop2` 在 crop `22,190,553,409` 的 ratio 均 **0.0000（0/116,289）**；markers 无 panic/timeout/psense/noSystem/interrupt；目录 `out/emu03/runs/op012-golden1`。

## 4. 门禁命令（可复跑）

```bash
# 1) clean SDE 构建
cd ExistOS-For-HP39GII && rm -rf build
export SOURCE_DATE_EPOCH=1700000000
powershell.exe -NoProfile -ExecutionPolicy Bypass -File ../out/phase0/configure-ninja.ps1 op012-sde-config.log
powershell.exe -NoProfile -ExecutionPolicy Bypass -File ../out/phase0/build-ninja.ps1 op012-sde-build.log
# 2) EMU-02
powershell.exe -NoProfile -ExecutionPolicy Bypass -File ../out/emu02/emu02.ps1 -Tag op012-final1 -SkipBuild -Seconds 90
# 3) EMU-03（golden 对比）
"$PY" ../out/emu03/emu03.py --tag op012-golden1 --seconds 250 \
  --schedule "f2@142,200,230" --golden-set desktop2 \
  --diff-crop "22,190,553,409" --key-hold-ms 600
# 4) 编码门禁
python3 Script/check_encoding.py
```

## 5. 风险与取舍

1. **常规路径行为零变化**：`ExistOS.sys` 逐字节不变；loader 正常数值不变（`FLASH_PAGE_NUM` 仍 39,107、MSC SYS_DATA 容量仍 39,107、FatFS/MSC 的合法 I/O 全部落在界内）。EMU-02/EMU-03 双门禁佐证。
2. **READ/WRITE 新增 -1 返回**：越界请求原来会静默读写保留区，现在返回 I/O 错误；FatFS 报 `FR_DISK_ERR` 属预期行为。
3. **TRIM 越界改为 no-op**：无正常路径影响；若未来有代码依赖「trim 越界回绕」则是 bug 被显式化。
4. **swap 越界 fail-fast**：从「静默覆写 FS」变为 -4/段错误，语义更安全；OP-010 的故障注入测试路径不变（正常 swap 扇区 `onSector < 1536`）。
5. **静态断言是故意收紧的契约**：未来把 guest RAM 扩到 >8 MiB 会编译失败，必须同步扩 `FLASH_FTL_DATA_SECTOR`/保留区；这是有意的契约收紧，不是回归。
6. **未改 FTL_TrimSector 本体**：`FTL_up.c` 属 HAL，不扩大改动面；llapi 是唯一入口。
7. **构建路径长度的坑**：loader 的 text/bss 含 `__FILE__` 路径字符串，跨 worktree 比较会出现 +156 B 假差异；本记录一律用「同路径 stash A/B」举证（另一 worktree 的 96,444/958663E4 数据已废弃）。

## 6. 真机验证项

**无新增必须真机项**（`audit/09-device-pending.md` 保持 32）。理由：本项全部为防御性边界/静态断言，正常路径数值与字节级行为不变；可选观察项：若真机跑 swap 压力/长时内存压力，串口不应出现 `SWAP SECTOR OUT OF RANGE`（出现即说明映射异常，属真问题）。

## 7. 回滚

```bash
git revert 336357f
# 或只回源码
git checkout c066b59 -- OSLoader/Config/SystemConfig.h OSLoader/LowLevelAPI/llapi.c OSLoader/VmMgr/vmMgr.c OSLoader/msc_disk.c
```

无数据格式/配置变化，回滚无需迁移；回滚后 loader 产物恢复杂凑回 96,472 B。

## 8. 实施记录

- 补丁脚本：`out/op012/patch.py`（字节级，保留 BOM/CRLF，未改动文件编码）；
- 构建/对照脚本：`out/op012/build_sde.sh`（clean SDE）、`out/op012/ab_build.sh`（同路径 stash A/B）、`out/op012/gates.sh`；日志 `out/phase0/op012-*.log`；
- 证据留存：`out/op012/rom-base.{elf,bin}`、`rom-after.{elf,bin}`、`nm-base.txt`、`nm-after.txt`、`emu03.log`；
- 固件提交：**336357f**（4 文件 +47/−5）；文档提交：本文件 + `TASKS.md`/`08-pr-review.md`/`09-device-pending.md`。