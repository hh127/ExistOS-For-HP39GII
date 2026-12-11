# OP-037：System 镜像启用 `--gc-sections`（设计 + 实施记录）

- 分支：`opt/op-037-gc-sections`（从 `1422d75` = OP-027 合并点切出）
- 固件 commit：`9b55ed5` "build: enable --gc-sections for the system image (OP-037)"（2 文件 **+6/−6**）
- 文档 commit：本文件 + `TASKS.md` / `08-pr-review.md` / `09-device-pending.md`（hash 见 `git log -1`）
- 风险级别：中（ROM 段地址重排；RAM 布局与堆起点不变；新增 D-32 真机抽检）
- 基线：`build-125-opt` @ `1422d75`，83 commits ahead `af62335`

## 1. 问题定义

### 1.1 sys 未启用 `--gc-sections`，镜像保留大量不可达代码

`System/CMakeLists.txt:56` 的 `--gc-sections` 一直处于注释状态；`System/CMakeLists.txt:70` 的编译选项整行被注释（`#-ffunction-sections -fno-strict-aliasing -fomit-frame-pointer`），因此 sys 此前以 `-Os -marm` 的**整函数/整文件**粒度编译。OP-027 已把 `Script/sys_ld.script` 改成通配收集（`*(.text .text.*)`、`*(.rodata .rodata.*)`、`*(.data .data.*)`）并显式放置 `.ARM.extab/.ARM.exidx`，为 GC 做好了输入段准备，但链接器没有 `--gc-sections`，不可达输入段仍全部保留。

改前 `sys` = 5,166,476 B（OP-027 基线）。体积主体除字体载荷（261,696 B）外，是预编译 `Libs/*.libcpp`（giac / libstdc++ / newlib）中大量未被主板固件引用的泛型实例（iosteam/num_get、giac 的完整算法集合等）。这一项属于 OP-037「ROM 体积」目标中唯一还有可观收益的子项。

### 1.2 自定义段名与链接脚本不匹配（GC 后会被误删）

`System/core/init.c:26` 用 `__attribute__((section(".sysinfo")))` 放置 `system_build_time[]`，而 `Script/sys_ld.script` 写的是 `*(.sysinfo.data)` —— 段名不匹配，改前靠 orphan 段放置才留在镜像里。开启 GC 后，`.sysinfo` 不落入任何 KEEP/收集规则，会被链接器丢弃（build stamp 丢失，`UICore.cpp` 显示的构建时间变为空）。同理 `.init` / `.init.data` 需要 KEEP 才能保证入口与初始化载荷不被删。

## 2. 修改（2 文件 +6/−6）

| 文件:行 | 改前 | 改后 |
|---|---|---|
| `System/CMakeLists.txt:55` | `set(LINKER_FLAGS "SHELL:-T${LINKER_SCRIPT} -Wl,-Map=... -Wl,--wrap=malloc -Wl,--wrap=free")` | 末尾追加 ` -Wl,--gc-sections` |
| `System/CMakeLists.txt:70` | `#-ffunction-sections -fno-strict-aliasing -fomit-frame-pointer` | `-ffunction-sections -fdata-sections`（只启用这两个；**不**加 `-fomit-frame-pointer`，保持与基线 codegen 差异最小） |
| `Script/sys_ld.script:15` | `*(.init)` | `KEEP(*(.init))` |
| `Script/sys_ld.script:19-23` | `*(.sysinfo.data)` | `KEEP(*(.sysinfo .sysinfo.data))`（同时匹配 `init.c` 实际使用的 `.sysinfo`） |
| `Script/sys_ld.script:32-35` | `*(.init.data)` | `KEEP(*(.init.data))` |

loader（`OSLoader`）未改：其 `--gc-sections` 早已在 `OSLoader/CMakeLists.txt` 中启用（OP-028/OP-027 已确认），故 `rom.bin` / `OSLoader.sb` 字节不变。sys 侧的 `--parallel` 由 OP-038 在 CI 完成（`cmake --build build --parallel`），本地 `build-ninja.ps1` 固定 `-j 8`，无需重复改动。

### 2.1 范围取舍：原 4 子项为何只做 gc-sections

1. **sys `--gc-sections`**：本记录主体，收益 −510,492 B（见 §4）。
2. **字库二进制化（未做）**：`fonts/fonts_hzk16s.ld` 是 3,140,352 B 的文本链接脚本（261,696 行 `BYTE(0x..)`），与同目录 `fonts/fonts_hzk16s`（261,696 B 二进制）内容完全相同。改为 objcopy 生成二进制对象只能省掉 ld 解析约 262k 行脚本的时间，**镜像字节零变化**，却要新增自定义构建命令与段名，回归面（字体地址/顺序）需重跑全套门禁，收益极小 → 留待后续可选优化，不阻塞本项。
3. **libc 口径（未改）**：基线已是 newlib `-lc`；OP-025 已删除未被引用的 `-lrdimon`（重链逐字节证明零贡献），无剩余口径问题。
4. **`--parallel`（已由 OP-038 完成）**：CI 的 sys 构建使用 `cmake --build build --parallel`。

## 3. 证据

### 3.1 GC 丢弃统计（`build/System/sys.map` 的 `Discarded input sections`）

解析脚本 `out/op037/gc_stats.py`。合计 **11,727 段 / 704,835 B**。

| 来源 | 丢弃字节 |
|---|---:|
| `Libs/*.libcpp`（预编译 giac/libstdc++ 等） | 350,711 |
| libstdc++（参与 sys 构建的归档） | 334,056 |
| `System` 源码对象 | 15,001 |
| newlib libc | 4,703 |
| libm | 308 |
| libgcc | 56 |

| 类别 | 丢弃字节 |
|---|---:|
| `.text` | 639,310 |
| `.ARM.*`（extab/exidx） | 35,654 |
| `.rodata` | 28,291 |
| `.bss` | 1,170 |
| `.data` | 410 |

最大单项：giac `cprint(gen const&, gen const&, ...)` 10,564（`maple.o`）、giac `msieve` 9,824（`ifactor.o`）、giac `plotproba` 4,776（`misc.o`）、libstdc++ `num_get` 多实例 3,436–3,636。

注意：丢弃总量 704,835 B **大于**净减 510,492 B。差额来自段合并与对齐回收（被丢弃段之间的填充、`.ARM.exidx/.extab` 重排后的对齐）以及新增 21 B `.sysinfo`；**体积结论以产物为准**（§4）。

### 3.2 静态安全性审计（GC 只删「符号不可达」的段）

- 全仓 `__attribute__((section(...)))` 仅两处：`System/core/init.c:26`（`.sysinfo`）、`System/core/init.c:28`（`.init`）。loader 内的同名 `.init` 属于 loader 自身构建，未改。两处均已被 KEEP。
- 汇编 `.section` 仅出现在 `System/KLib/mpy/shared/runtime/gchelper_m0.s` / `gchelper_m3.s`；`KLib` 子目录除 `tjpgdec` 外全部被注释（`System/CMakeLists.txt:44-48`），不参与 sys 构建。
- 链接脚本收集的输入段全部为通配（`.text`/`.rodata`/`.data` 族）或已显式 KEEP（`.init`、`.sysinfo`、`.init.data`、`.fini_array`、`.ctors`）；GC 前唯一「脚本写了但可被丢弃」的自定义段是 `.sysinfo`，本次已修。
- 可达性由 `ENTRY(_init)` 与 KEEP 的初始化表传递确定；`__wrap_malloc/__wrap_free` 由 `--wrap` 引用、字体符号由 `fonts_hzk_start/end` 引用，均在 §3.4 中确认保留。
- 无异常/RTTI（OP-025 强制 `-fno-exceptions -fno-rtti`），unwinder 不参与运行，故 `.ARM.exidx/.extab` 大幅缩减（−27,053 B）不影响功能；若未来重新启用异常需重估此前提。

### 3.3 段布局与 RAM 对照（`readelf -SW` / `nm`）

| 输出段 | 改前（OP-027） | 改后（OP-037） | 差值 |
|---|---|---|---:|
| `.init.text` | 0x00100000 / 0xf8 | 0x00100000 / 0x100 | +8 |
| `.sysinfo.data` | 无显式收集（orphan） | 0x00100100 / 0x15（21 B） | +21 |
| `.fini_array` / `.ctors` | 见脚本 | 0x00100120/0xc4、0x001001e4/0xe4 | — |
| `.text` | 0x001002a0 / 0x3bf848（3,930,184） | 0x001002c0 / 0x34e828（3,467,304） | −462,880 |
| `.rodata` | 0x004bfae8 / 0x121e94（1,187,476） | 0x0044eae8 / 0x11cfec（1,167,340） | −20,136 |
| `.ARM.extab` | 28,666 | 0x0056bad4 / 0x2b55（11,093） | −17,573 |
| `.ARM.exidx` | 14,912 | 0x0056e62c / 0x1538（5,432） | −9,480 |
| `.data` | 0x02004000 / 4,540 | 0x02004000 / 0x100c（4,108） | −432 |
| `.bss` | 0x020051c0 / 24,928 | 0x02005010 / 0x5cc8（23,752） | −1,176 |
| `.sys_stack` | 0x0200b320 / 0x1000 | 0x0200acd8 / 0x1000 | 起点 −1,608 |
| `.heap` | `__HEAP_START` 0x0200c320 | `__HEAP_START` 0x0200bce0 | 起点 −1,600 |

**RAM 不变量**：`__data_start` 保持 0x02004000；`__data_end` 0x020051bc→0x0200500c、`_ebss` 0x0200b320→0x0200acd8、`SYSTEM_STACK` 0x0200c320→0x0200bcd8、`__HEAP_START` 0x0200c320→0x0200bce0。堆上限仍 0x02036000，堆余量 **171,232 → 172,832 B（+1,600）**；即本次只「回收」不再使用的 RAM，不改变任何起始地址的语义。

### 3.4 符号保留与镜像头

`nm build/System/sys.elf`：`_init` 0x00100000、`system_build_time` 0x00100100（KEEP 生效）、`__wrap_malloc` 0x00105d78、`__wrap_free` 0x00105da8、`fonts_hzk_start` 0x0052bc94、`fonts_hzk_end` 0x0056bad4（区间 261,696 B）、`__exidx_start` 0x0056e62c、`__exidx_end` 0x0056fb64、`__data_start` 0x02004000、`__data_end` 0x0200500c、`_ebss` 0x0200acd8、`SYSTEM_STACK` 0x0200bcd8、`__HEAP_START` 0x0200bce0。

镜像头 `od -An -tx1 -N 8 build/System/ExistOS.sys` = `ef e0 5a ef de af cd fe`（sysigner 双魔数完整）；`System Symbol Hash:92ba075f`（OP-027 为 908a1bf7，符号表随 GC 变化属预期，sysigner 每次打包重算）。

### 3.5 字库载荷逐字节一致

脚本 `out/op037/check_fonts.py`：在 `build/System/ExistOS.sys` 中按 LMA 映射（file offset = vaddr − 0x100000 = 0x42BC94）取 `fonts_hzk_start..fonts_hzk_end` 区间，与 `fonts/fonts_hzk16s` 比较 —— **逐字节相同**，261,696 B，sha256 `9989af5f8ab5426278b20ded8deb4d33dbfce0a3d5c3af16d46616db1aa2cf97`。GC 未影响字体载荷；EMU-03 逐像素 0.0000（§3.6）进一步佐证屏显字形未变。

### 3.6 门禁（全部 PASS，二进制 = 提交 `9b55ed5`）

- clean build（`cmake -E remove_directory build` 后 configure + build）：**0 error / 9 warning（=基线）**；日志 `out/phase0/op037-configure2.log`、`out/phase0/op037-build-final.log`；构建内 OP-028 门禁仍生效：`verify_sb: OK ... (96704 B, 6044 blocks, v1.1, 1 sections, first tag block 9)`。
- 二进制：`sys` **4,655,984 B** sha256 `690928FC3C312C162871D43E1EF10DBFBE2AB4B7145233148E734E0802999665`；`rom.bin` 96,472 B sha256 `5cd544052dcf7633f4b3300d87dd2dd94ad57466ce658dffb1a13cf815ca7f51`（=OP-027）；`sb` 96,704 B（每次打包不同）。
- **EMU-02 `op037-final1` PASS**：411 行串口；Booting 2 / SysBooting 1 / STATUS 5 / VM Enable 1；panic·timeout·psense·noSystem·interrupted 全 0；目录 `out/emu02/runs/op037-final1`。
- **EMU-03 `op037-golden1` PASS**：250 s、1281 行；`--schedule "f2@142,200,230" --golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600`；t=200/230 ratio **0.0000（0/116,289）**；目录 `out/emu03/runs/op037-golden1`。
- **C4-b `op037-c4b1` PASS**（判定脚本 `out/op037/check_c4b.py`）：620 s、3423 行、11 截图；日程 `130,200,f2@142,enter@195,230,enter@270,320,380,440,shift@490,esc@491,520,home@525,530,540,580,600`；串口第 1082 行 `KhiCAS STACK ADDR:02030f78`，2851 行 `Quit: enter home=0 on=1 shift=1 evt=3`，2884 行 `Quit: done home=0 evt=3`；恢复帧 t=520/530/540/580/600 与 `out/emu03/golden/desktop2/shot-230.png` 在 crop 22,190,553,409 内比 **ratio 0.001462（170/116,289）= OP-009d 基线**；panic 0；目录 `out/emu03/runs/op037-c4b1`。

## 4. 尺寸

| 产物 | OP-027 基线 | OP-037 | 差值 |
|---|---:|---:|---:|
| `System/ExistOS.sys` | 5,166,476 | **4,655,984** | **−510,492（−9.88%）** |
| sys.elf text | 5,161,507 | 4,651,446 | −510,061 |
| sys.elf data | 4,964 | 4,532 | −432 |
| sys.elf bss | 29,024 | 27,856 | −1,168 |
| sys.elf dec | 5,195,495 | 4,683,834 | −511,661 |
| `rom.bin` | 96,472 | 96,472 | 0 |
| `OSLoader.sb` | 96,704 | 96,704 | 0 |
| rom.elf text/data/bss/dec | 94,356 / 2,116 / 387,648 / 484,120 | 不变 | 0 |

`sys` 减少 510,492 B ≈ **249 页**（2048 B/页）NAND 占用；堆余量 +1,600 B。

## 5. 风险与取舍

1. **GC 依赖静态可达性**：若存在仅通过硬编码地址 / 自修改表 / 非符号方式访问的代码，会被误删。审计面见 §3.2：仅 2 处自定义段（已 KEEP）、无 asm 段参与构建、收集规则全部为通配或 KEEP。残余风险集中在「预编译库内通过整数常量构造的函数指针表」，构建与现有门禁无法覆盖 → 登记 **D-32** 真机抽检 CAS/较少使用功能。
2. **段地址重排**：EMU-02、EMU-03（0.0000）、C4-b（0.001462 = 基线）覆盖启动、UI 绘制、KhiCAS 进入/退出/恢复全流程。VM 分页以映像基址与符号驱动，除 sysigner 首部魔数外无绝对地址依赖；魔数已核验（§3.4）。
3. **`.sysinfo` 修复**：显式收集于 0x00100100（21 B），`system_build_time` 保留；loader 不读取该段，语义只影响 UI 显示的构建时间字符串。
4. **KEEP 与体积**：三处 KEEP 只保证不被误删，不阻碍其余 GC（合计保留 < 1 KB）。
5. **`.ARM.exidx/.extab` −27,053 B**：前提是「无异常/RTTI」（OP-025 已强制）；若后续重新启用异常，需重新评估 unwind 表完整性。
6. **未做子项**（字库二进制化 / libc 口径 / `--parallel`）的理由见 §2.1。

## 6. 真机待验

- **V-a（D-32）**：gc 后 KhiCAS 实际 CAS 运算与较少使用功能抽检（EMU 只覆盖进入/退出/恢复，未覆盖全部 CAS 运算路径）。
- **V-b**：新 sys 布局在真机 NAND 引导 + VM 分页下的表现，随 **D-31**（OP-027 loader 布局）一并抽检即可。
- 不新增 loader 相关真机项：`rom.bin` / `OSLoader.sb` 字节未变。

## 7. 回滚

```bash
git revert 9b55ed5
```

或 `git checkout 1422d75 -- System/CMakeLists.txt Script/sys_ld.script`。回滚后必须 clean build（关闭 GC 后段布局回到 OP-027 形态）。

## 8. 实施记录

| 项目 | 内容 |
|---|---|
| 分支 | `opt/op-037-gc-sections`（从 `1422d75` 切出） |
| 固件 commit | `9b55ed5`（2 文件 +6/−6） |
| 文档 commit | 本文件 + `TASKS.md` / `08-pr-review.md` / `09-device-pending.md` |
| 构建 | clean build 0 error / 9 warning = 基线 |
| 门禁 | EMU-02 `op037-final1` PASS；EMU-03 `op037-golden1` 0.0000；C4-b `op037-c4b1` 0.001462 = 基线 |
| 证据脚本 | `out/op037/patch_op037.py`、`keep_sysinfo.py`、`gc_stats.py`、`check_c4b.py`、`check_fonts.py` |
| 合并 | ff 到 `build-125-opt`（85 commits ahead `af62335`） |
| 真机 | 新增 D-32（V-a）；D-31 一并抽检 |
