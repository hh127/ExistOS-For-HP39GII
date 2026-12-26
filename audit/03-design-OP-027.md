# OP-027 链接契约与引导镜像头校验加固（离线批）

- **分支**：`opt/op-027-link-contract`（从 `build-125-opt` @ `135eb21` 切出）
- **固件 commit**：`3f5b14b`（5 文件 **+36/−8**）
- **性质**：正确性 / 可维护性（阶段 5 离线批，无新增真机功能面）
- **基线**：`build-125-opt` @ `135eb21`（OP-038 合并后，81 commits ahead `af62335`）

## 1. 问题定义

### 1.1 引导镜像头校验的 `&&` 语义错误

改前 `OSLoader/start.c:302`：

```c
if (((*bootAddr != 0xEF5AE0EF) && (*(bootAddr + 1) != 0xFECDAFDE)) || (isInterrupted = portIsKeyDown(KEY_F3))) {
```

条件展开为 `(A_wrong && B_wrong) || F3`：只有当**两个** 32 位魔数同时错误时才拒绝镜像。NAND 上 sys 槽首部单字损坏（例如半页写坏）时 loader 仍放行，把损坏镜像映射进 VM 并跳转执行；后续表现取决于损坏点，属静默失败路径（R2 读错误兜底 P1-1 尚未闭环，见 `audit/08-pr-review.md`）。

### 1.2 链接脚本未收集通配段 → 数千 orphan 输出段

`Script/sys_ld.script` 与 `Script/ldr_ld.script` 改前只写精确段名 `*(.text)` / `*(.rodata)` / `*(.data)`。两个构建都用 `-ffunction-sections -fdata-sections`（System 侧同时使用），编译产物段名为 `.text.<symbol>` / `.rodata.<symbol>`，因此**全部**落成 orphan 输出段，由 ld 各自按 4/8 B 对齐放置：

- 改前实测 `sys.elf`：**21,358** 个 alloc 段，其中 `.text.*` orphan **10,886**、`.rodata.*` orphan **10,454**；`rom.elf`：**203** 段，其中 `.text.*` 145、`.data.*` 12、`.rodata.*` 34（数据见 §3.1）。
- 后果：段间对齐填充造成映像虚高（sys 实测 **106,694 B** 纯填充，见 §3.1）、段序不可控、`.ARM.exidx/.extab` 位置无保证；同时链接期没有任何布局契约，栈/堆/bss 相交只会在运行时静默破坏。

## 2. 修改（5 文件 +36/−8）

| 文件 | 修改 |
| :--- | :--- |
| `OSLoader/start.c:302-304` | 头校验 `&&` → `||`（任一字损坏即拒绝），并加两行注释说明语义 |
| `Script/ldr_ld.script` | `.text/.data/.rodata` 均改通配（`*(.text .text.*)` 等）；`.bss` 前显式放 `.ARM.extab` / `.ARM.exidx`（导出 `__exidx_start/__exidx_end`）；文件尾加 4 条 ASSERT：`_init == 0x00000000`、`__data_start__ <= __data_end__`、`__bss_end <= __HEAP_START`、`__HEAP_START <= 0x00080000`（512 KiB on-chip SRAM 上界） |
| `Script/sys_ld.script` | `.text`/`.rodata` 通配；`.heap` 块后加 6 条 ASSERT：`ADDR(.init.text) == 0x00100000`、`__init_data == LOADADDR(.data)`、`__exidx_start <= __exidx_end`、`_ebss <= SYSTEM_STACK`、`SYSTEM_STACK <= __HEAP_START`、`__HEAP_START <= 0x02036000`（vmRAM 200 KiB 上界） |
| `System/CMakeLists.txt:55` | `LINKER_FLAGS` 增加 `-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/sys.map` |
| `OSLoader/CMakeLists.txt:6` | `add_link_options` 增加 `-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/rom.map` |

取舍：loader 本来就带 `--gc-sections`；sys 的 `--gc-sections` 仍保持注释状态（属 OP-037 性能批），本 OP 不改变任何运行时语义，只把「已编译进映像的字节」按语义段归位并固化布局契约。

## 3. 证据

### 3.1 段布局前后对照

改前布局在 `135eb21` 的独立 worktree 上以同一工具链重建后测量（worktree 的 sys 5,277,664 / `rom.bin` 97,156 / sb 97,392 与主仓 OP-038 门禁二进制 5,277,704 / 97,184 / 97,408 相差 40/28/16 B，仅因构建路径字符串长度不同，不影响布局对照）。

| 指标 | 改前 | 改后 | 差值 |
| :--- | ---: | ---: | ---: |
| sys alloc 段数 | 21,358 | **18** | −21,340 |
| sys `.text.*` orphan 段 | 10,886 | 0 | −10,886 |
| sys `.rodata.*` orphan 段 | 10,454 | 0 | −10,454 |
| sys text 族合计 | 4,001,314 | 3,930,184 | −71,130 |
| sys rodata 族合计 | 1,223,176 | 1,187,476 | −35,700 |
| sys `.ARM.extab` | 28,666 | 28,666 | 0 |
| sys `.ARM.exidx` | 14,776 | 14,912 | +136 |
| sys alloc 总计 | 5,448,259 | 5,341,565 | **−106,694** |
| rom alloc 段数 | 203 | **12** | −191 |
| rom `.text.*` / `.data.*` / `.rodata.*` orphan | 145 / 12 / 34 | 0 / 0 / 0 | 全部消除 |
| rom text 族合计 | 86,508 | 85,848 | −660 |
| rom data 族合计 | 2,112 | 2,116 | +4 |
| rom rodata 族合计 | 8,424 | 8,436 | +12 |
| rom PROGBITS 总计 | 101,629 | 100,985 | −644 |

说明：`.ARM.exidx` +136 B 为显式收集后链接器对 unwind 条目按 4 B 对齐/合并的结果（extab 不变），不影响语义；sys 段数 18 含 PROGBITS/NOBITS/ARM_EXIDX 全部输出段。

### 3.2 RAM 布局不变量（关键低风险证据）

| 符号 | 改前 | 改后 |
| :--- | ---: | ---: |
| sys `__data_start` (`.data`) | 0x02004000 | 0x02004000 |
| sys `__data_end` | 0x020051bc | 0x020051bc |
| sys `_sbss` (`.bss`) | 0x020051c0 | 0x020051c0 |
| sys `_ebss` | 0x0200b320 | 0x0200b320 |
| sys `SYSTEM_STACK` = `__HEAP_START` | 0x0200c320 | 0x0200c320 |
| loader `_init` | 0x00000000 | 0x00000000 |
| loader `.bss` 区间 | 0x00017b84 + 0x5e794 | 0x000178d8 + 0x5ea40 |
| loader `__bss_end` = `__HEAP_START` | 0x00076318 | 0x00076318 |

即：段合并与通配只回收了 ROM 侧段间对齐填充；sys 与 loader 的 RAM 占用、堆起点与栈边界**逐字节不变**。新增的链接期 ASSERT 把这组关系从「手工核对」变成「构建失败门禁」。

### 3.3 头校验 A/B（半损坏镜像）

素材（仓外 `out/op027/`）：

- `ExistOS-corrupt.sys`：取本次 `build/System/ExistOS.sys`，断言两个魔数后仅把第二个魔数首字节异或 0xFF（`DE AF CD FE` → `21 AF CD FE`），得到 5,166,476 B 镜像。
- `flash-corrupt.bin`：在 NAND sys 槽偏移 `1984×2048+4` = 4,063,236 处翻同一字节。
- legacy loader：TEMP 把 `||` 临时改回 `&&` 重建，产物 `out/op027/rom-legacy.bin`（sha256 `5e06e845b2cf…`）；fixed loader：`out/op027/rom-fixed.bin`（sha256 `5cd544052dcf…`，与最终 `build/OSLoader/rom.bin` 字节一致）。

结果（`out/op027/run_ab.ps1`，直接驱动 qemu，各 90 s）：

| 组合 | 串口 | 结论 |
| :--- | :--- | :--- |
| legacy + 损坏镜像（`out/op027/ab-legacy`） | 116 行；`Booting...`×2、`System Booting...`×1、`SYSTEM STATUS`×1 | **接受**半损坏头并进入 System（bug 复现） |
| fixed + 损坏镜像（`out/op027/ab-fixed`） | 150 行；`Booting...`×1、`System Booting...`=0、`SYSTEM STATUS`=0 | **拒绝**启动 |

LCD 证据（`emu03.py --no-inject`，损坏镜像放在 `out/emu03/runs/flash-injected.bin`）：

- `op027-corrupt-fixed-ui2`（130 s，t=40/80/120）：t=120 显示灰底白字 `No System Installed` + 感叹号图标（`out/op027/crops2/op027-corrupt-fixed-ui2.png`）。
- `op027-corrupt-legacy-ui2`（170 s，t=60/120/160）：t=160 显示系统首启提示 `The flash is not initialized. / Press [F2] to format.` 及中文「文件系统未初始化 / 按下【F2】键进行格式化」（`out/op027/crops2/op027-corrupt-legacy-ui2.png`）→ 旧 loader 带着损坏魔数一路启动进了 System。

说明：`No System Installed` 由 loader 用 `DisplayPutStr` 直接画屏，不写串口，故 LCD 截图是该分支的唯一直接证据；串口侧以 `System Booting.../SYSTEM STATUS` 是否出现区分。

### 3.4 门禁

- **clean build**（`rm -rf build` → `out/phase0/configure-ninja.ps1 op027-configure-final.log` → `build-ninja.ps1 op027-build-final.log`）：**0 error / 9 warning（=基线）**，全部 10 条 ASSERT 一次通过；map 产物 `build/System/sys.map` 22,312,727 B、`build/OSLoader/rom.map` 203,081 B。
- **EMU-02 `op027-final2`：PASS**（101 行；`Booting...`2 / `System Booting...`1 / `SYSTEM STATUS`1 / `Virtual Memory Enable.`1；panic·timeout·psense·noSystem·interrupted 全 0）。
- **EMU-03 `op027-golden1`：PASS**（250 s、167 行；`--schedule "f2@142,200,230" --golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600`；t=200/230 均 **ratio 0.0000**（0/116,289））。
- 上述门禁所用二进制 `sys` sha256 `222F0662…` / `rom.bin` sha256 `5cd54405…` 与最终提交（修正补丁脚本误加的 UTF-8 BOM 后重构建）**完全一致**，故门禁对最终提交有效。

## 4. 尺寸

| 产物 | 基线（OP-038） | OP-027 | 差值 |
| :--- | ---: | ---: | ---: |
| `System/ExistOS.sys` | 5,277,704 | **5,166,476** | **−111,228** |
| `sys.elf` text / data / bss / dec | 5,268,237 / 4,964 / 29,024 / 5,302,225 | 5,161,507 / 4,964 / 29,024 / **5,195,495** | −106,730 / 0 / 0 / −106,730 |
| `OSLoader/rom.bin` | 97,184 | **96,472** | −712 |
| `OSLoader/OSLoader.sb` | 97,408 | **96,704** | −704 |
| `rom.elf` text / data / bss / dec | 95,031 / 2,112 / 386,936 / 484,079 | 94,356 / 2,116 / 387,648 / **484,120** | −675 / +4 / +712 / +41 |

sys 的 −111,228 B 中 106,694 B 为 §3.1 的段间对齐填充，其余来自文件偏移对齐；loader `.bss` +712 B 与 ROM 侧回收同时发生，但 `__HEAP_START` 不变（§3.2），故 RAM 占用零变化。

## 5. 风险与取舍

1. **段重排改变函数/字符串地址**：EMU-02 正常启动 + EMU-03 逐像素 golden（0/116,289 差异）证明无地址依赖回归；系统内 ROM 访问均走符号/VM 映射，未发现硬编码绝对地址（引导头魔数为固定约定，由 `sys_signer` 维护）。
2. **头校验收紧**：`tools/sys_signer` 总是同时写入两个魔数，合法镜像不会误拒；若未来有工具只写单字，需要显式适配（当前无此类路径）。
3. **loader 映像缩小**：`rom.bin` −712 B 使引导区余量更宽松，但新布局首次上真机仍登记 D-31 复核。
4. **map 产物体积**：`sys.map` 22.3 MB 仅在 `build/`（已 gitignore），CI 只上传 sys/sb/symtab，不影响仓库与发布物。
5. **未启用 sys `--gc-sections`**：避免与 OP-037 体积/启动收益叠加，保持本 OP 可单独 revert。

## 6. 真机待验

- **V-a**：新 loader 布局的 NAND 引导（段合并 + `rom.bin` 96,472 / `sb` 96,704 字节变化；D-31）。
- **V-b**：头校验拒绝路径真机复核（需故意烧写损坏 sys，风险高、非必需；EMU A/B 已闭环，登记备查）。
- **V-c**：系统映像新段布局在真机 VM 分页/字体/图形下的表现（EMU golden 已覆盖，真机抽检）。

## 7. 回滚

`git revert 3f5b14b`；或按文件回退：

```
git checkout 135eb21 -- OSLoader/CMakeLists.txt OSLoader/start.c Script/ldr_ld.script Script/sys_ld.script System/CMakeLists.txt
```

A/B 素材均在仓外 `out/op027/`，可随时复跑。

## 8. 实施记录

| 项目 | 内容 |
| :--- | :--- |
| 分支 | `opt/op-027-link-contract` |
| 固件 commit | `3f5b14b` "boot: enforce header magic contract and link layout assertions (OP-027)"（5 文件 **+36/−8**） |
| 文档 commit | 本文件 + `audit/TASKS.md` / `audit/08-pr-review.md` / `audit/09-device-pending.md`（hash 见 `git log -1`） |
| 门禁证据 | `out/emu02/runs/op027-final2`；`out/emu03/runs/op027-golden1`；A/B `out/op027/ab-legacy` / `ab-fixed`、`out/emu03/runs/op027-corrupt-{fixed,legacy}-ui2`；构建日志 `out/phase0/op027-build-final.log` |
| 合并 | 随本记录以 `--ff-only` 合入 `build-125-opt`（**83 commits ahead** `af62335`） |
