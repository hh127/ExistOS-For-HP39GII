# OP-035 设计：文件系统写放大收敛与写错误分层

- 分支：`opt/op-035-fs-write`（base `27ecbe8`，工作树 `D:/github/HP39GLL/wt/op035`）
- 范围：System/OSLoader 共 5 个文件；不改变 Flash 写顺序、不改变 FatFs 磁盘格式、不引入新依赖
- 状态：实现完成；模拟器与构建门禁见 §3.2/§3.3；真机与掉电实测未执行（见 §6）

## 1 问题定义

写路径：应用（KhiCAS/SDK 胶水层）-> `Bfile_WriteFile_OS` -> FatFs `f_write`/`f_sync` -> `disk_write` -> `ll_flash_page_write` SWI -> FTL/dhara -> NAND。

1. **冗余同步点**。`System/applications/user/khicas/khicas_stub.cpp`（base 版）中每个 `Bfile_WriteFile_OS` 在 `f_write` 之后无条件调用 `f_sync`（audit 证据 `khicas_stub.cpp:702-708`）。`f_sync` 一次并不便宜：
   - `System/filesystem/fatfs/ff.c:4130-4200`：`f_sync` 在 `FA_DIRTY` 时回写脏数据扇区（`ff.c:4145`），随后更新目录项并 `sync_fs`（`ff.c:4192`），最后清 `FA_MODIFIED`（`ff.c:4193`）。
   - `ff.c:4211-4219`：`f_close` 内部**总是**先调用 `f_sync`。因此 base 版里 `Bfile_CreateFile` 的 `f_sync`+`f_close`（旧 `:659-660`）和 `Bfile_CloseFile_OS` 的 `f_sync`+`f_close`（旧 `:695-696`）中的显式 `f_sync` 是纯冗余（`FA_MODIFIED` 已被清）；但每次真实写入后紧跟的 `f_sync` 会立即触发一次完整提交。
   - 真实工作量（当前源码）：唯一的多写保存是脚本保存 `System/applications/user/khicas/main.cc:149-163`（先写正文，再写 2 字节），即每次保存 2 次写入 -> base 版 2 次 `f_sync` 提交；单写保存（`console.cc:136-137`、`kdisplay.cc:17176`/`:17179`、`kprog.cc:6659-6660`、`textGUI.cc:2103-2106`、`k_cppsdk.cc:161-177`）本来就只有 1 次提交，无可收敛。
2. **写错误被吞**。base 版 `System/filesystem/fatfs/diskio.c`：
   - `disk_read`/`disk_write` 把 LLAPI 的任何非 0 返回折叠成 `RES_PARERR`（"参数错误"这一错误类别是错的，应为 `RES_ERROR`），且不打印；
   - `CTRL_SYNC` 调 `ll_flash_sync()` 后**无条件**返回 `RES_OK`（audit 证据 `diskio.c:101-110`，sync 路径 `ff.c:1099-1100`）；
   - OSLoader 侧 `LL_SWI_FLASH_SYNC` 分支调用 `FTL_Sync()` 但既不写 `*currentCall.pRet` 也不打印（`OSLoader/LowLevelAPI/llapi.c` base 版该 case）；`ll_flash_sync` 在 `System/utils/sys_llapi.h:61`、`sys_llapi.c:63` 声明为 `void`，错误在 ABI 上就不可返回；
   - `LL_SWI_FLASH_PAGE_TRIM` 同样丢弃 `FTL_TrimSector` 返回值。
   结果：FTL 写/同步/trim 失败时上层 FatFs 至多看到"参数错误"，串口无任何定位信息，属于可诊断性缺陷（audit `02-summary.md:159` 的"错误可诊断"项）。
3. **TRIM/擦除策略**：本点只做错误透传，不改变 trim 触发时机与擦除策略（`dhara_map_trim` 路径保持原样），见 §5 未落地项。

## 2 修改清单（file:line 均为当前工作树行号）

| 文件 | 行 | 修改 | 语义取舍 |
| :--- | :--- | :--- | :--- |
| `System/utils/sys_llapi.h` | 59, 61 | `ll_flash_page_trim`、`ll_flash_sync` 声明 `void` -> `int` | 让 SWI 返回值可承载 FTL 错误；与 `ll_flash_page_read/write` 既有 int 约定一致 |
| `System/utils/sys_llapi.c` | 62, 63 | 同上（`DECDEF_LLSWI(int, ...)`） | 同上；ABI 仅语义变化（`*pRet` 原来为未定义值，现为确定值） |
| `OSLoader/LowLevelAPI/llapi.c` | 643-651 | `LL_SWI_FLASH_PAGE_TRIM`：取 `FTL_TrimSector` 返回值写 `*currentCall.pRet`，失败打印 `INFO("LL_SWI_FLASH_PAGE_TRIM FAIL:%d")`；越界分支 `*pRet=(uint32_t)-1` | 不改 trim 时机/参数；仅把结果透给 guest。`*pRet` 即 SWI 保存的 r0（`OSLoader/vectors.c:208`），写它等价于函数返回值 |
| `OSLoader/LowLevelAPI/llapi.c` | 665-671 | `LL_SWI_FLASH_SYNC`：`int ret = FTL_Sync(); *currentCall.pRet = ret; if (ret) INFO("LL_SWI_FLASH_SYNC FAIL:%d")` | 不改同步时机；错误从"丢弃"变为"返回+串口可诊断" |
| `System/filesystem/fatfs/diskio.c` | 57-60, 82-84 | `disk_read`/`disk_write` 失败返回 `RES_ERROR`（原 `RES_PARERR`）并打印 `err/result,sector,count` | FatFs 侧错误类别纠正：`RES_ERROR` 映射 `FR_DISK_ERR`，应用可据此判定介质错误而非参数错误；不改读写顺序 |
| `System/filesystem/fatfs/diskio.c` | 103-109 | `CTRL_SYNC`：`result = ll_flash_sync()`，非 0 打印 `disk_sync err:%d` 并返回 `RES_ERROR` | `f_sync`/`sync_fs` 现在能收到 `FR_DISK_ERR`；失败不再静默 |
| `System/filesystem/fatfs/diskio.c` | 115-121 | `CTRL_TRIM`：逐扇区检查 `ll_flash_page_trim` 返回，非 0 打印 `disk_trim err:%d,sector:%d` 并返回 `RES_ERROR` | trim 失败首次可见；trim 触发策略未改 |
| `System/applications/user/khicas/khicas_stub.cpp` | 587-611 | 新增 `#if FS_TYPE == FS_FATFS` 同步策略块：`BF_SYNC_MAX_BYTES 4096u`、`BF_SYNC_MAX_AGE_MS 500u`、`bf_sync_fp/bf_sync_pending/bf_sync_t0`、`bf_sync_flush()`（失败打印 `f_sync flush err:%d`） | 只合并**同一句柄、同一逻辑写序列**内的同步点；策略边界见 §5 |
| `khicas_stub.cpp` | 689-694 | `Bfile_CreateFile`：删除 `f_close` 前的冗余 `f_sync`（ff.c:4219 已内含）；`f_expand` 失败时先 `f_close` 再释放（原路径泄漏打开句柄）；打印 `Create close:...:err` | 语义等价：`f_close` 必然 flush；错误可见 |
| `khicas_stub.cpp` | 730-740 | `Bfile_CloseFile_OS`：若该句柄有 pending 则先 `bf_sync_flush()` 并清状态，再 `f_close`，失败打印 `f_close:...:err` | **提交点**：close 保证全部落盘；错误可见 |
| `khicas_stub.cpp` | 763-782 | `Bfile_WriteFile_OS`：删除每写必调 `f_sync`；改为 (a) 写前若同句柄 pending 且年龄 >=500 ms 先 flush；(b) 写成功后若句柄切换先 flush 旧句柄；(c) `pending += bw`，>=4096 B 立即 flush；(d) 写失败打印 `WR FAIL:%d` 并 flush 返回 | `f_write` 仍在 `f_sync` 之前，写顺序不变；仅减少提交次数。窗口上界：单句柄 ≤4096 B / ≤500 ms |
| `khicas_stub.cpp` | 807-809 | `Bfile_DeleteEntry`：`f_unlink` 前 `bf_sync_flush()` 并清 `bf_sync_fp` | 命名空间变更不得与未决 flush 竞争（避免写已删除文件） |

改动统计（`git diff --numstat`）：5 个文件，+103/-18（llapi.c +15/-3，khicas_stub.cpp +67/-7，diskio.c +17/-4，sys_llapi.c +2/-2，sys_llapi.h +2/-2）。

## 3 证据

### 3.1 宿主 A/B 写放大测量（stub FTL/磁盘计数，不等同真机）

方法：用仓库未改动的 `ff.c`/`ffunicode.c` + 自写 stub OS 层 + 512 x 2048 B RAM 磁盘（每个 `disk_write` 调用计为 1 次 2048 B 页写，对应固件一次 FTL 页写），两个变体：
- `base`：复刻改动前胶水（每写 `f_sync`，close = `f_sync`+`f_close`）；
- `new`：复刻本设计策略（4096 B / 500 ms / 句柄切换 / close）。
未建模 dhara journal 的额外页写，因此表中数字是**下界**；真机写放大倍数待验证。

| 用例 | 变体 | 写调用 | 写扇区(2048 B) | 写字节 | sync 次数 | 读调用 | 耗时 ms |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| W1 单次写 3 KB | base | 5 | 5 | 10240 | 1 | 2 | 0 |
| W1 单次写 3 KB | new | 5 | 5 | 10240 | 1 | 3 | 0 |
| W2 3 KB + 2 B（脚本保存） | base | 7 | 7 | 14336 | 2 | 3 | 0 |
| W2 3 KB + 2 B（脚本保存） | new | 5 | 5 | 10240 | 1 | 3 | 0 |
| W2b 5 KB + 2 B | base | 8 | 8 | 16384 | 2 | 3 | 0 |
| W2b 5 KB + 2 B | new | 8 | 8 | 16384 | 2 | 3 | 0 |
| W2c 12 KB + 2 B | base | 12 | 12 | 24576 | 2 | 5 | 0 |
| W2c 12 KB + 2 B | new | 12 | 12 | 24576 | 2 | 5 | 0 |
| W3 64 x 64 B 突发 | base | 131 | 131 | 268288 | 64 | 5 | 0 |
| W3 64 x 64 B 突发 | new | 5 | 5 | 10240 | 1 | 3 | 0 |
| W3b 256 x 64 B 突发 | base | 521 | 521 | 1067008 | 256 | 17 | 0 |
| W3b 256 x 64 B 突发 | new | 17 | 17 | 34816 | 4 | 9 | 0 |
| W4 两次写间隔 600 ms | base | 7 | 7 | 14336 | 2 | 3 | 1203 |
| W4 两次写间隔 600 ms | new | 7 | 7 | 14336 | 2 | 3 | 1219 |
| W5 交替写两个句柄 | base | 8 | 8 | 16384 | 2 | 4 | 0 |
| W5 交替写两个句柄 | new | 8 | 8 | 16384 | 2 | 5 | 0 |

结论：
- 真实固件路径对应的行是 **W2（脚本保存）**：写扇区 7 -> 5（-28.6%），sync 提交 2 -> 1（-50%），即每次脚本保存少写 2 个 2048 B 页（数据页 + 目录页）和一次 journal 提交。
- 单写保存（W1）完全不变，证明策略对现有大多数保存路径零影响。
- 突发小写（W3/W3b）写扇区 -96%，说明策略在理论上界行为正确（此为压力行为，不是现有固件路径）。
- 策略边界被遵守：W4（间隔 600 ms > 500 ms）与 W5（句柄切换）不合并，new 与 base 写次数相同。

### 3.2 EMU-02 冒烟日志

命令见 §4（`--skip-build`，注入本工作树 `build/System/ExistOS.sys`，4,658,432 B，sha256 `75be6161342a840e74e63279eed4ff54cf8c426435fa396ba5de717aa2e24053`；`git_dirty=true` 属提交前状态）。两次门禁均 PASS：

| 门禁 | tag | 时长 | serial 行数 | Booting | System Booting | SYSTEM STATUS | VM Enable | Panic | MTD Timeout | psense | No System | Boot Interrupted | verdict |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| OP-035 终验 | op035-final1 | 90 s | 117 | 2 | 1 | 1 | 1 | 0 | 0 | 0 | 0 | 0 | PASS |
| OP-035 压力 | op035-stress1 | 180 s | 127 | 2 | 1 | 1 | 1 | 0 | 0 | 0 | 0 | 0 | PASS |

- 基线 `op035-base1`（base 27ecbe8）`serial_lines=116`；终验 `117`，差异 +1 行，无任何异常 marker，日志见 `out/emu02/runs/op035-final1/serial.log`、`.../op035-stress1/serial.log`。
- 若 FTL/diskio 改动，规格要求额外 180 s 压力门禁：已执行（`op035-stress1`，127 行，PASS）。
- 门限环境检查 `emugii_gate.py --check-env` 退出码 0。

### 3.3 构建门禁

- 干净构建（`rm -rf build`；Release；`SOURCE_DATE_EPOCH=1700000000`；arm-none-eabi-gcc 10.3.1）：退出码 **0**，**0 error**，**9 warning**——全部为基线 `Libs/src/khicas` 的 `-Wregister`（`threaded.h`、`gen.h`、`gausspol.h`），本改动 5 个文件 **0 warning**。
- 产物：

| 产物 | 字节 | sha256 |
| :--- | ---: | :--- |
| `System/ExistOS.sys`（build/System/ExistOS.sys） | 4,658,432 | `75be6161342a840e74e63279eed4ff54cf8c426435fa396ba5de717aa2e24053` |
| `OSLoader/rom.bin`（build/OSLoader/rom.bin） | 96,912 | `d7f63236119d347c05cb262ab6af833c33c58decd87758041c313e3670552a19` |

- 基线对照：改动前同工作树构建 `rom.bin` 96,820 B（sha256 `a955871a2ec565b26d0b43d815c850b87558707daea2501e5cade77830b91288`）-> 96,912 B（**+92 B**，因 `OSLoader/LowLevelAPI/llapi.c` 也改动，属预期）；基线 EMU-02 门禁注入的 `ExistOS.sys` 为 4,657,824 B（sha256 `5226f1d2d7640bb7bc2e5af20d4b1447fa23b3d6ee45845707d228f992cb3dc5`）-> 4,658,432 B（**+608 B**），与 System 侧新增代码/错误字符串规模相称。

### 3.4 源码证据锚点

- `ff.c:4142` `FA_MODIFIED` 判定；`ff.c:4145` 脏数据页写；`ff.c:4192` `sync_fs`；`ff.c:4219` `f_close` 内部 `f_sync`。
- `ff.c:1085-1100` `sync_fs` 以 `disk_ioctl(..., CTRL_SYNC, ...)` 收尾（本设计的错误透传终点）。
- `OSLoader/vectors.c:208` `currentCall.pRet = &pRegFram[0 + 2]`；`OSLoader/LowLevelAPI/llapi.h:29` `uint32_t *pRet`。
- `OSLoader/HAL/FTL_up.c:407-422` `FTL_Sync` 返回 `dhara_map_sync` 结果（`FTL_WARN` 打印）；`FTL_up.c:380-405` `FTL_TrimSector`。
- `System/filesystem/fatfs/diskio.c` 见 §2 行号。

## 4 复现命令

宿主 A/B（`out/op035/host`，zig 作宿主编译器）：
```bash
cd /d/github/HP39GLL/out/op035/host
export TMP=TEMP=TMPDIR='D:/github/HP39GLL/out/op035/host/tmp'
export ZIG_GLOBAL_CACHE_DIR='D:/github/HP39GLL/out/op035/host/cache'
export ZIG_LOCAL_CACHE_DIR='D:/github/HP39GLL/out/op035/host/cache2'
/d/github/HP39GLL/out/hostcc/pyzig/ziglang/zig.exe cc -std=c99 -O1 \
  -I D:/github/HP39GLL/wt/op035/System/filesystem/fatfs \
  -I D:/github/HP39GLL/out/op035/host/stub \
  ff.c ffunicode.c os_stubs.c host_disk.c workload.c -o harness.exe
./harness.exe   # 输出 ab_result.csv（§3.1 表）
```
注意：宿主编译必须用仓库原版 `ffconf.h`（`ff.c` 引用本地 `ffconf.h`），stub 只提供 OS/disk 层。

固件构建（SDE 工具链，干净构建）：
```bash
export PATH=/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:$PATH
export SOURCE_DATE_EPOCH=1700000000
cd /d/github/HP39GLL/wt/op035
rm -rf build
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```
（构建期需 `/d/github/HP39GLL/wt/fonts` 指向仓库 `fonts/`：`Script/sys_ld.script:67` 的 `INCLUDE "../../fonts/fonts_hzk16s.ld"` 按链接 CWD 解析，详见 `audit/00-baseline.md:67-71` 的同类处置。）

EMU-02 冒烟：
```bash
export EXISTOS_VERIFY_OUT=/d/github/HP39GLL/out/emu02/runs
python verification/emugii_gate.py --repo /d/github/HP39GLL/wt/op035 --skip-build --tag op035-final1 --seconds 90
python verification/emugii_gate.py --repo /d/github/HP39GLL/wt/op035 --skip-build --tag op035-stress1 --seconds 180
```

## 5 风险与副作用

### 5.1 掉电窗口策略（需要用户确认）

- 策略边界：仅合并**同一 `Bfile_WriteFile_OS` 逻辑写序列、同一打开句柄**内的同步；上限为同一句柄累计 **4096 B** 或距上次 flush **500 ms**；句柄切换、`Bfile_CloseFile_OS`、`Bfile_DeleteEntry`、`f_write` 失败一律强制 flush。
- 提交点：`Bfile_CloseFile_OS`（以及任何上述强制 flush 点）是外部可见的落盘提交点。
- 掉电影响：改动前每次 `Bfile_WriteFile_OS` 返回时数据已 sync；改动后最后一次写入到 close 之间若掉电，可能丢失最近 ≤4096 B（≤500 ms）的数据。应用层保存流程均以 close 结束，因此**正常保存返回后**数据完整性不变；异常掉电丢失窗口从"0"变为"一个逻辑写序列的尾部块"。
- 该窗口在 EMU-02 与宿主 harness 上均无法验证（无掉电注入模型），需真机掉电测试或用户策略确认；在未确认前不应把本改动视为对掉电安全性的等价改进。若用户要求"每次 write 返回即落盘"，应回滚 `khicas_stub.cpp` 的 coalescing 部分（§7 命令可只回滚该文件）。

### 5.2 其他副作用

- 错误类别变化：`disk_write` 失败由 `RES_PARERR`（FatFs `FR_INVALID_PARAMETER`）变为 `RES_ERROR`（`FR_DISK_ERR`）。现有调用方只判断 `FR_OK`，无行为差异；上层错误码更准确。
- 静态状态 `bf_sync_fp/bf_sync_pending/bf_sync_t0` 为文件内 static（4+4+4=12 B .bss），依赖现有"KhiCAS FS 胶水单任务访问"前提（沿用原代码的非重入假设，未新增并发风险）；`Bfile_DeleteEntry` 已先 flush 再失效句柄。
- 新增串口打印只在错误路径，正常路径无新增输出（`INFO("Sync.")` 原本每次 sync 打印，改动后次数减少，日志更短）。
- `f_expand` 失败路径补齐 `f_close` 属于句柄泄漏修复，与写放大无关但同文件同语义面。

### 5.3 未落地项

- **TRIM/擦除策略**：未改变（分析结论：`diskio.c` 的 CTRL_TRIM 按扇区循环调用 `ll_flash_page_trim` -> `dhara_map_trim`；FatFs 的 trim 触发时机由 `FF_USE_TRIM=1` 与删除路径决定，改动会牵连磨损均衡与掉电语义，收益需真机擦除计数才能量化，本点只做错误透传）。
- **dhara journal 写放大**：宿主 harness 未建模，每次 `dhara_map_sync` 可能额外产生若干页写；真实每保存页写数需真机/EMU 计数（当前 EMU 无 FTL 页计数探针）。
- **每次 write 即落盘与合并落盘的折中**：本设计选择 500 ms/4096 B 上界，属可调参数（`BF_SYNC_MAX_BYTES`/`BF_SYNC_MAX_AGE_MS`），最终取值需用户按掉电容忍度确认。

## 6 真机无新增

本点未执行任何真机操作：未刷机、未擦除 NAND、未写 OTP、未修改引导区；仅做本地构建与 EMU-02 模拟器冒烟。真机掉电/寿命验证未执行。

## 7 回滚

```bash
# 整体回滚代码改动（在分支上）
git revert <code-commit-sha>        # 或：git reset --hard 27ecbe8 && git checkout --

# 仅回滚同步收敛（保留错误分层）
git checkout 27ecbe8 -- System/applications/user/khicas/khicas_stub.cpp
```
回滚后重新执行 §4 的干净构建与 EMU-02 冒烟。

## 8 实施记录

- 2026-12-12：完成写路径 recon（应用/FatFs/diskio/LLAPI/FTL/dhara 全链路，`file:line` 见 §1/§3.4）；完成 5 文件改动；宿主 A/B harness 建成并测得 §3.1 表。
- 干净构建：退出码 0，0 error，9 warning（均为基线 `Libs/src/khicas` `-Wregister`）；`ExistOS.sys` 4,658,432 B sha256 `75be6161...`、`rom.bin` 96,912 B sha256 `d7f63236...`（详见 §3.3）。
- EMU-02：`op035-final1`（90 s）PASS（serial 117 行，异常 marker 全 0）；`op035-stress1`（180 s）PASS（serial 127 行）。
- 代码提交：`2e90a82` "fs: surface write errors and coalesce redundant sync points (OP-035)"（5 文件，+103/-18）。
- 文档提交：本文件随 docs 提交（见最终报告）。
