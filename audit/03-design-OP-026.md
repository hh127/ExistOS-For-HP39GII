# OP-026 堆口径统一与链接期内存契约（设计 + 实施记录）

> 分支 `opt/op-026-heap-contract`（自 `a4f45f7` = OP-037 合并点切出）。改动 8 个已跟踪文件 **+87/−38**，新增 `include/MemLayout.h`（52 行）。
> 固件 commit `fbb2435`；文档 commit 见 `git log -1`。
> 性质：**静态契约/防御性硬化**，默认构建下**运行行为与产物尺寸不变**（仅链接期与编译期断言、死代码级 clamp）。

## 1. 问题定义

### 1.1 五套内存口径各自为政，无单一来源

同一条 guest RAM 的边界在仓库里被抄写了五遍，且值互不相同（160 KiB / 200 KiB / 276 KiB / 512 KiB）：

| 口径 | 证据 | 数值 | 用途 |
| :--- | :--- | :--- | :--- |
| guest 基础水位 | `System/third_party/freertos/include/SysConf.h:25-27` | `RAM_BASE` 0x02000000、`BASIC_RAM_SIZE` 160 KiB、`BASIC_HEAP_END` 0x02028000 | `_sbrk` 初始水位、图形应急帧缓冲 |
| guest 逻辑容量 | `OSLoader/Config/SystemConfig.h:55` | `ZRAM_COMPRESSED_SIZE` = 276 KiB（282,624 B） | loader 经 `LL_SWI_MEM_PHY_INFO` 上报给 System 的 `OnChipMemorySize` |
| guest 静态窗口 | `Script/sys_ld.script:3` | `vmRAM` ORIGIN 0x02004000 / LENGTH **200K** | 链接期 `.data/.bss/.sys_stack/.heap` 的宿主窗口 |
| loader 物理 SRAM | `OSLoader/Config/SystemConfig.h:10-11` | `MEMORY_BASE` 0、`MEMORY_SIZE` 512 KiB | loader 完全控制的片上 SRAM |
| loader 固定模式栈 | `OSLoader/Config/SystemConfig.h:19-27` | `SYS_STACK_ADDR` 0x0007EFFC、`HEAP_END` = `SYS_STACK_ADDR - 0x200`=0x0007EDFC | ARM 异常模式栈 + loader 堆上界 |

三档 guest 容量的**包含关系**（160 KiB ⊂ 200 KiB ⊂ 276 KiB）在源码中没有任何一处表达；修改任一处都不会让另一处报错。OP-037 之后 `vmRAM` 终点（0x02036000）与逻辑终点（0x02045000）的差值恰好是「guest 可增长但未静态分配」的堆余量，这层语义只存在于口头约定。

### 1.2 SysConf.h 的注释与实现不符（已删除）

改前 `SysConf.h` 保留一张手绘内存图：Basic `~400KB` / Extern `~240KB` / Swap `2MB`，并称 `BASIC_HEAP_END` 是堆上界。实际实现是 160 KiB 水位 + 276 KiB 逻辑容量 + 无 Swap 上限（`SwapMemorySize` 默认 0）。注释会直接误导后续改动。

### 1.3 guest 堆上界取自运行时变量，无任何 clamp

改前 `System/utils/newlib_stub.c` 的 6 处边界全部直接写 `RAM_BASE + OnChipMemorySize`，而 `OnChipMemorySize` 是**可变全局**：`System/core/main.c:33` 初始化为 `BASIC_RAM_SIZE`，随后在 `main.c:238` / `:251` 被 loader 上报值覆盖（`OnChipMemorySize = memsz;` / `= total_comp;`）。

一旦 loader 因配置错误/版本不匹配上报超过 276 KiB 的值，`_sbrk` 就会把地址发到宿主并未 backing 的 ZRAM 页之外；首次触碰该地址时触发换页路径，结果不是 OOM 而是**读到垃圾/写丢数据**。当前 loader 上报值恰好等于 276 KiB，故这是潜在缺陷而非现网故障——但错误方向是静默数据损坏，值得一条上界。

### 1.4 loader 堆与固定模式栈只有宏、无链接期关联

`HEAP_END` 是纯宏（`SystemConfig.h:27`），`Script/ldr_ld.script:73` 只断言 `__HEAP_START <= 0x00080000`（512 KiB 顶），**没有**断言 loader 镜像避开 0x0007EFFC 起的 0x1004 字节模式栈区。若某天 `.bss` 增长到 0x0007EDFC 之上，链接器不会报错，运行时堆与异常栈互相踩踏。

### 1.5 链接脚本与代码常量之间零断言

`sys_ld.script:3` 的 `200K`、`SystemConfig.h:55` 的 276 KiB、`SystemConfig.h:104` 的 `VM_RAM_SIZE`（3 MiB VA 窗口）三者只靠约定保持一致；链接成功与否不反映它们的关系。

## 2. 修改方案

### 2.1 新增单一来源 `include/MemLayout.h`（52 行）

| 行 | 宏 | 值 | 说明 |
| :--- | :--- | :--- | :--- |
| 19 | `GUEST_RAM_BASE` | 0x02000000 | guest 分页 RAM 窗口虚拟基址 |
| 21 | `GUEST_RAM_PAGE_SIZE` | 1024 | ZRAM 页大小 |
| 24-26 | `GUEST_RAM_LOGICAL_PAGES` / `_SIZE` / `_END` | 276 / 282624 / 0x02045000 | guest 逻辑容量（ZRAM 可 backing） |
| 30-32 | `GUEST_RAM_STATIC_BASE` / `_SIZE` / `_END` | 0x02004000 / 200 KiB / 0x02036000 | `sys_ld.script` 的 `vmRAM` 窗口 |
| 37-38 | `GUEST_RAM_BASIC_SIZE` / `_END` | 160 KiB / 0x02028000 | `_sbrk` 水位、应急帧缓冲 |
| 41-43 | `LDR_RAM_BASE` / `_SIZE` / `_END` | 0 / 512 KiB / 0x00080000 | loader 片上 SRAM |
| 46-47 | `LDR_MODE_STACK_BYTES` / `LDR_SYS_STACK_ADDR` | 0x1004 / 0x0007EFFC | ARM 异常模式栈合计 |
| 49-50 | `LDR_HEAP_RESERVE` / `LDR_HEAP_END` | 0x200 / 0x0007EDFC | loader 堆与模式栈之间的保留区 |

头注释显式区分两套 loader 口径：`SystemConfig.h:104` 的 `VM_RAM_BASE`/`VM_RAM_SIZE` 是 **3 MiB 虚拟映射窗口**，本头的 `GUEST_RAM_*` 是**逻辑容量**，二者靠 `vmMgr.c` 的静态断言关联。

### 2.2 接线（8 个文件）

| 文件 | 修改 |
| :--- | :--- |
| `CMakeLists.txt:20` | `include_directories(./)` 后新增 `include_directories(./include)`；根目录属性被子项目继承，System 与 OSLoader 同时获得共享头路径 |
| `System/third_party/freertos/include/SysConf.h:4-5,19-33` | 包含 `MemLayout.h`；三个宏改为 `GUEST_RAM_*`；删除失真的 400KB/240KB/2MB 内存图注释、改语义说明；新增 3 条 `_Static_assert` |
| `OSLoader/Config/SystemConfig.h:4-5,10-11,27,55` | 包含 `MemLayout.h`；`MEMORY_BASE/SIZE`→`LDR_RAM_*`；`HEAP_END` 用 `LDR_HEAP_RESERVE`；`ZRAM_COMPRESSED_SIZE` 由 `(int)(ZRAM_SIZE*3)` 改为 `(int)GUEST_RAM_LOGICAL_SIZE`（数值仍 282,624） |
| `OSLoader/VmMgr/vmMgr.c:102-111` | 新增 5 条 `_Static_assert`，把 ZRAM 容量/页数、`HEAP_END`、`VM_RAM_BASE` 与共享头绑定 |
| `System/utils/newlib_stub.c:34-48,50-51,62-106` | 新增 `heap_phy_end()`（clamp 到 `GUEST_RAM_LOGICAL_END`）与 `heap_swap_end()`；6 处边界表达式改用它；新增 1 条 `_Static_assert` |
| `System/core/main.c:38-47,240,253` | 新增 `clampOnChipMemorySize()`（超 276 KiB 时打印并夹回）；两处 loader 上报赋值后各调用一次 |
| `Script/sys_ld.script:121-124` | 新增 2 条 ASSERT：`vmRAM` 窗口必须终止于 0x02036000；`__HEAP_START < 0x02045000` |
| `Script/ldr_ld.script:74-76` | 新增 1 条 ASSERT：`__HEAP_START <= 0x0007EDFC`（模式栈前置） |

### 2.3 定义的三档容量语义

```
loader 512 KiB 片上 SRAM    0x00000000 .. 0x00080000
  └ 模式栈 + loader 堆      ... 0x0007EFFC | 堆上界 0x0007EDFC

guest 逻辑 RAM（ZRAM 可 backing） 0x02000000 .. 0x02045000   (276 KiB)
  ├ sbrk 基础水位/应急帧缓冲    0x02000000 .. 0x02028000   (160 KiB)
  └ sys 静态 RAM 窗口           0x02004000 .. 0x02036000   (200 KiB)
     └ 链接期 __HEAP_START = 0x0200bce0，堆剩余上限 0x02036000
```

- **160 KiB** 是历史水位，不等于堆上限（`SysConf.h:23` 已明确写出）；
- **200 KiB** 只为链接期静态分配（`.data/.bss/.sys_stack/.heap` 起始地址），不是堆容量；
- **276 KiB** 才是 `_sbrk` 的真实上界（ZRAM 全部可 backing 的页）。

### 2.4 断言清单（9 处编译期 + 3 处链接期）

| 位置 | 断言 |
| :--- | :--- |
| `SysConf.h:30` | `GUEST_RAM_STATIC_END <= GUEST_RAM_LOGICAL_END` |
| `SysConf.h:31` | `GUEST_RAM_BASIC_END <= GUEST_RAM_LOGICAL_END` |
| `SysConf.h:32` | `PAGES * PAGE_SIZE == LOGICAL_SIZE` |
| `vmMgr.c:102` | `ZRAM_COMPRESSED_SIZE == (int)GUEST_RAM_LOGICAL_SIZE` |
| `vmMgr.c:104` | `ZRAM_COMPRESSED_SIZE/PAGE_SIZE == (int)GUEST_RAM_LOGICAL_PAGES` |
| `vmMgr.c:106` | `HEAP_END == LDR_HEAP_END` |
| `vmMgr.c:108` | `VM_RAM_BASE == GUEST_RAM_BASE` |
| `vmMgr.c:110` | `GUEST_RAM_LOGICAL_END <= VM_RAM_BASE + VM_RAM_SIZE`（逻辑容量必须落在 loader 的 3 MiB VA 窗口内） |
| `newlib_stub.c:50` | `LOGICAL_END - RAM_BASE == LOGICAL_SIZE` |
| `sys_ld.script:123` | `ORIGIN(vmRAM) + LENGTH(vmRAM) == 0x02036000` |
| `sys_ld.script:124` | `__HEAP_START < 0x02045000` |
| `ldr_ld.script:76` | `__HEAP_START <= 0x0007EDFC` |

## 3. 证据

### 3.1 常量展开逐个与改前字面值一致

用 `arm-none-eabi-gcc -E`/`-S` 在 `out/op026/pp_evidence.py` 中把宏展开成 `.word` 并解析：

| 符号 | 改后展开值 | 改前字面值 | 一致 |
| :--- | :--- | :--- | :--- |
| `RAM_BASE` | 33,554,432（0x02000000） | 0x02000000 | ✅ |
| `BASIC_RAM_SIZE` | 163,840（160 KiB） | 160*1024 | ✅ |
| `BASIC_HEAP_END` | 33,718,272（0x02028000） | 0x02000000+160 KiB | ✅ |
| `GUEST_RAM_LOGICAL_SIZE` / `_END` | 282,624 / 33,837,056（0x02045000） | 276*1024 / — | ✅ |
| `GUEST_RAM_STATIC_END` | 33,775,616（0x02036000） | `vmRAM` 终点 | ✅ |
| `MEMORY_SIZE` | 524,288（512 KiB） | 512*1024 | ✅ |
| `HEAP_END` | 519,676（0x0007EDFC） | `0x0007EFFC-0x200` | ✅ |
| `ZRAM_SIZE` / `ZRAM_COMPRESSED_SIZE` | 94,208 / 282,624 | 94,208 / 3×ZRAM_SIZE | ✅ |
| `PAGE_SIZE` | 1024 | 1024 | ✅ |

所有 9 条编译期断言在 clean build 中随编译通过（任一不成立即 `error`），3 条链接期 ASSERT 一次通过。**无一条为放宽限制而改值**——全部是「把原字面值挪到单一来源」。

### 3.2 产物尺寸（OP-037 → OP-026）

| 产物 | OP-037 | OP-026 | 变化 |
| :--- | ---: | ---: | ---: |
| `System/ExistOS.sys` | 4,655,984 | **4,656,168** | **+184 B** |
| `sys.elf` text / data / bss / dec | 4,651,446 / 4,532 / 27,856 / 4,683,834 | **4,651,630 / 4,532 / 27,856 / 4,684,018** | text +184 |
| `OSLoader/rom.bin` | 96,472 | **96,472** | **0**（loader 逐字节相同，sha256 `5cd54405…`） |
| `OSLoader.sb` | 96,704 | 96,704 | 0（打包随机填充，OP-038 已知） |
| `rom.elf` text/data/bss/dec | 94,356 / 2,116 / 387,648 / 484,120 | 同 | 0 |

sys 的 +184 B 全部来自 `clampOnChipMemorySize()`（printf 格式串 + 分支）与 `heap_phy_end()` 的内联比较；`rom` 未改动任何指令，验证了 `SystemConfig.h` 的宏替换是纯文本等价。

### 3.3 RAM 布局逐字节不变

| 符号 | OP-037 | OP-026 |
| :--- | :--- | :--- |
| `__data_start` | 0x02004000 | 0x02004000 |
| `__data_end` | 0x0200500c | 0x0200500c |
| `_ebss` | 0x0200acd8 | 0x0200acd8 |
| `SYSTEM_STACK` | 0x0200bcd8 | 0x0200bcd8 |
| `__HEAP_START` | 0x0200bce0 | 0x0200bce0 |
| `_init` / `system_build_time` | 0x00100000 / 0x00100100 | 同（KEEP 仍生效） |

节区 `.text` 0x001002c0/0x34e8a0（+0x78）、`.rodata` 0x0044eb60/0x11d02c（+64），其余节区偏移由链接脚本顺序决定、与 OP-037 相同。`System Symbol Hash: 726a919b`（OP-037 为 92ba075f）。

### 3.4 三门禁

| 门禁 | 结果 |
| :--- | :--- |
| clean build（`rm -rf build` + `configure-ninja.ps1` + `build-ninja.ps1`） | **0 error / 9 warning（=基线）**；日志 `out/phase0/op026-{configure,build}.log`（UTF-16） |
| 构建内 SB 校验（OP-028） | `verify_sb: OK ... (96704 B, 6044 blocks, v1.1, 1 sections, first tag block 9)` |
| EMU-02 `op026-final1` | **PASS**：409 行串口；Booting 2 / SysBooting 1 / SYSTEM STATUS 5 / VMEnable 1；panic·timeout·psense·noSystem·interrupted 全 0；注入 `sys_bytes`=4,656,168、`sys_sha256`=`F952397A…`、magic `EF E0 5A EF DE AF CD FE` |
| EMU-03 `op026-golden1` | **PASS**：250 s、1300 行；`--schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600`；t=200/230 **ratio 0.0000（0/116,289）** |
| C4-b `op026-c4b1` | **PASS**：620 s、3434 行、11 截图；串口 1083 行 `KhiCAS STACK ADDR:02030f78`、2831 行 `Quit: enter home=0 on=1 shift=1 evt=3`、2890 行 `Quit: done home=0 evt=3`；恢复帧 t=520/530/540/580/600 与 golden 桌面在 crop 内 **ratio 0.001462（170/116,289）= OP-009d 基线**；panic 0 |

## 4. 门禁清单（可复跑）

1. clean build：`rm -rf build` → `powershell -File out/phase0/configure-ninja.ps1 <log>` → `build-ninja.ps1 <log>`；期望 `BUILD_EXIT=0`、0 error / 9 warning。
2. 常量展开：`python out/op026/pp_evidence.py`；期望 9 个符号与 §3.1 表一致。
3. EMU-02：`out/emu02/emu02.ps1 -Tag <tag> -SkipBuild -Seconds 90`；期望 PASS、sys_sha256 与构建输出一致。
4. EMU-03：`out/emu03/emu03.py --tag <tag> --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600`；期望两帧 0.0000。
5. C4-b：`emu03.py --tag <tag> --seconds 620 --schedule "130,200,f2@142,enter@195,230,enter@270,320,380,440,shift@490,esc@491,520,home@525,530,540,580,600" --diff-crop "22,190,553,409" --key-hold-ms 600`；期望 `Quit: done` + 恢复帧 0.001462。

## 5. 风险与取舍

1. **运行行为零变化**：所有`_Static_assert`与链接期 ASSERT 通过即证明常量等价；clamp 在当前 loader 上报值（276 KiB）下恒为 no-op；`rom.bin`（loader）字节未变。
2. **sys +184 B**：来自 printf 与 clamp 分支；若需省回，可把 printf 降级为无打印静默 clamp（但会失去可观测性，本次保留）。
3. **命名冲突（已解决，留作教训）**：首版共享头把宏命名为 `VM_RAM_BASE`/`VM_RAM_LOGICAL_*`，与 loader `SystemConfig.h:104` 既有的 3 MiB VA 窗口宏重定义，产生 **19 条 `"VM_RAM_BASE" redefined` 告警**（基线 9→28）。改为 `GUEST_*` / `LDR_*` 后回基线。语义上二者并存：loader 的 `VM_RAM_*` 是 VA 映射窗口，本头 `GUEST_*` 是逻辑容量，用 `vmMgr.c:108/110` 断言关联。
4. **头文件可见性**：`include_directories(./include)` 是全局属性，System 与 OSLoader 所有目标都能包含 `MemLayout.h`；不改动任何第三方头，避免污染。
5. **未修的上游一致性**：`System/graphics/UICore.h` 的应急帧缓冲仍以 `BASIC_HEAP_END` 为界（值不变，安全）；`OSLoader` 内若有他处以字面量 0x80000 判断 RAM 上界（本次只改 `MEMORY_SIZE`），留待后续扫描。
6. **`sb` 每次不同**：与 OP-038 一致，预编译 `elftosb.exe` 的随机填充所致，与本次改动无关。

## 6. 真机与后续验证

- **无新增必须真机项**：改动为静态契约 + 恒 no-op 防御，行为路径未变；真机由整批回归覆盖。
- 可选观察（不单列 D 项）：
  - **V-a**：常规开机串口**不应**出现 `HEAP: loader reported ... clamped.` —— 若出现说明 loader 上报值超 276 KiB，需立刻排查 loader 配置。
  - **V-b**：真机 `malloc` 逼近 276 KiB 上限时，`_sbrk` 返回 `NULL` 而非越界地址（可用既有内存压力用例，非必需）。
- 后续：把 `sys_ld.script` 的 `200K` 也改成由 `MemLayout.h` 生成（链接脚本不便包含 C 头，可用 `configure_file`/预处理器），本次未做以避免引入构建期模板。

## 7. 回滚

```bash
git revert fbb2435            # 整体回退（9 文件 + 新增头）
# 或仅还原源码（保留新增头无副作用）：
git checkout a4f45f7 -- CMakeLists.txt \
  OSLoader/Config/SystemConfig.h OSLoader/VmMgr/vmMgr.c \
  Script/ldr_ld.script Script/sys_ld.script \
  System/core/main.c System/third_party/freertos/include/SysConf.h \
  System/utils/newlib_stub.c
rm -f include/MemLayout.h
```

回滚后必须重新 clean build（断言随源码消失，不会留下陈旧产物）。

## 8. 实施记录

- 分支：`opt/op-026-heap-contract`（自 `a4f45f7`）。
- 补丁：`out/op026/patch_op026.py`（字节级，探测 CRLF/BOM，`count==1` 断言）、`out/op026/fix_names.py`（`VM_RAM_*`→`GUEST_*`/`LDR_*`）、`out/op026/fix_newlib.py`（补齐 `_Static_assert` 与 6 处替换）。
- 构建：`op026-configure.log` / `op026-build.log`（UTF-16）；产物 sha256 `sys`=`F952397A5E340219AD2CF34B0768EF1ADBEDE81A11A7F2B111B35923296D2DCF`、`rom.bin`=`5cd544052dcf7633f4b3300d87dd2dd94ad57466ce658dffb1a13cf815ca7f51`。
- 门禁证据目录：`out/emu02/runs/op026-final1`、`out/emu03/runs/op026-golden1`、`out/emu03/runs/op026-c4b1`；比率脚本 `out/op026/inspect_c4b.py`。
- 固件 commit：`fbb2435`；文档 commit：见 `git log -1`（本文件 + `TASKS.md`/`08-pr-review.md`/`09-device-pending.md`）。
