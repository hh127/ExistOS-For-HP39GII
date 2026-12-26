# OP-028：SB 打包产物门禁（构建期失败可观测）

> 分支 `opt/op-028-sb-gate`（基于 `cfa21a3`）；固件/工具 commit **`e352266`**（4 文件 **+98/−2**）；本文件记录离线批第 2 项。

## 1. 问题定义

### 1.1 打包失败被静默吞掉

`OSLoader/CMakeLists.txt:121-147` 在构建期调用 `elftosb` 把 `rom.bin` 打包为 `OSLoader.sb`（`Script/build_fw.bd`）。但：

- `tools/sbtools/elftosb.c:456` 直接忽略 `sb_write_file()` 的返回值，`:460` 无条件 `return 0`；
- `sb_write_file()`（`tools/sbtools/sb.c:284`）在 `fopen` 失败时返回 `SB_OPEN_ERROR`、`fwrite` 短写时返回 `SB_WRITE_ERROR`，但 `:500-509` 丢弃了 `fclose()` 的返回值（缓冲写盘的最终失败不可见）；
- 因此**磁盘满 / 权限 / 短写**等打包失败时，`elftosb` 仍以 0 退出，构建「成功」并留下缺失或截断的 `OSLoader.sb`。

### 1.2 无产物结构校验

打包后没有任何步骤校验 `OSLoader.sb` 是否是合法的 STMP SB 镜像。任何导致产物截断/错位的路径（工具失败、并发写、磁盘异常）都只能在下一次真机引导失败时暴露。

SB 头布局（`tools/sbtools/sb.h:42-63`，packed、小端）：`0-19` SHA-1、`20-23` 签名 `"STMP"`、`24` major、`25` minor、`26` flags（u16）、`28` `image_size`（u32，单位 16 B block）、`32` `first_boot_tag_off`、`36` `first_boot_sec_id`、`40` `nr_keys`（u16）、`42` `key_dict_off`、`44` `header_size`、`46` `nr_sections`、`48` `sec_hdr_size`。

## 2. 修改

| # | 文件 | 改动 |
|---|---|---|
| 1 | `tools/sbtools/elftosb.c` | 保存 `enum sb_error_t sb_rc = sb_write_file(...)`；`sb_rc != SB_SUCCESS` 时打印 `Error: failed to write SB image '%s' (err %d)` 并 `return 1`（原无条件 `return 0`） |
| 2 | `tools/sbtools/sb.c` | `sb_write_file()` 检查 `fclose()`：非 0 视为写失败，复用 `SB_WRITE_ERROR` 返回 |
| 3 | `OSLoader/CMakeLists.txt` | 在 `endif()`（原 :147）后、`edb_flash_loader` 前新增 `add_custom_target(verify_osloader_sb ALL ...)`：每次构建调用 `cmake -DSB_FILE=<build>/OSLoader.sb -P Script/verify_sb.cmake`，`DEPENDS OSLoader.sb`；脚本失败即构建失败 |
| 4 | `Script/verify_sb.cmake`（新增） | 产物校验：文件存在、大小 ≥96 B、偏移 20 签名 `53544d50`（`STMP`）、`major==1`、`image_size*16 == 文件大小`、`nr_sections>=1`、`header_size>=1`、`(header_size + nr_sections*sec_hdr_size)*16 <= 文件大小`；任一失败 `message(FATAL_ERROR ...)`，成功打印 `verify_sb: OK ...` |

生成器表达式/平台无关：校验脚本由 `cmake -P` 执行，Windows（预编译 `tools/sbtools_win/elftosb.exe`）与 Unix 构建同样生效。

## 3. 证据

### 3.1 脚本级：合法镜像与故障注入（`cmake -P`，与构建调用方式相同）

| 样例 | 构造 | rc | 输出 |
|---|---|---|---|
| `good.sb` | 当前构建产物原样（97,408 B） | **0** | `verify_sb: OK ... (97408 B, 6088 blocks, v1.1, 1 sections, first tag block 9)` |
| `trunc.sb` | 截断到 1,000 B | **1** | `verify_sb: size 1000 B != image_size 6088 blocks (97408 B)` |
| `badmagic.sb` | 偏移 20 四字节改 `XXXX` | **1** | `verify_sb: bad signature '58585858' (expect 53544d50 = STMP)` |
| `extra.sb` | 尾部追加 16 B | **1** | `verify_sb: size 97424 B != image_size 6088 blocks (97408 B)` |
| `badsize.sb` | `image_size` +1 block | **1** | `verify_sb: size 97408 B != image_size 16783304 blocks (...)` |
| `badver.sb` | `major=2` | **1** | `verify_sb: unsupported major version 2` |
| `missing.sb` | 文件不存在 | **1** | `verify_sb: missing image: ...` |

首版脚本按大端/`u16` 读 major 曾误报（`major 257`），据此改为按 `sb.h` 的 packed 小端逐字节解码（`_le_u16`/`_le_u32`：按字节序拼 `0xhi...`）后全部样例符合预期——即校验确实在解析真实字节，而非字符串匹配。

### 3.2 构建链：门禁确实参与构建且失败会传播

- clean build 日志 `out/phase0/op028-build.log:120`：`-- verify_sb: OK .../build/OSLoader/OSLoader.sb (97408 B, 6088 blocks, v1.1, 1 sections, first tag block 9)`，构建 `BUILD_EXIT=0`；`verify_osloader_sb` 为无输出 custom target，每次构建都执行。
- 失败传播：临时在 `Script/verify_sb.cmake` 末尾追加 `message(FATAL_ERROR "verify_sb selftest: build must fail here")` → `ninja -C build verify_osloader_sb` **rc=1**、`CMake Error ... build must fail here`、`ninja: build stopped: subcommand failed.`；还原脚本后同一命令 **rc=0**。临时注入已还原，工作树无残留。

### 3.3 产物尺寸/哈希

`OSLoader.sb` 头部的随机填充与时间戳由 `elftosb` 生成，**同一份 `rom.bin` 每次打包 sb 的 sha256 都会变**（本轮两次构建分别 `FAF4F973…` / `0746F784…`，大小恒 97,408 B）。因此门禁校验的是**结构一致性**（签名/版本/image_size 与文件大小/section 边界），不比对哈希；产物哈希随每次运行记录。

## 4. 门禁（全部 PASS）

- clean build（`rm -rf build` → `out/phase0/configure-ninja.ps1 op028-configure.log` → `build-ninja.ps1 op028-build.log`）：**0 error / 9 warning（=基线）**；`out/phase0/op028-build.log`。
- 产物门禁：`verify_sb: OK`（构建内，见 §3.2）；脚本级 7 例见 §3.1。
- EMU-02 `op028-final1` **PASS**：102 行串口；`Booting...` 2 / `System Booting...` 1 / `SYSTEM STATUS` 1 / `Virtual Memory Enable.` 1；panic·timeout·psense·noSystem·interrupted 全 0；`sys_sha256=381A9FD2…`；目录 `out/emu02/runs/op028-final1`。
- EMU-03 `op028-golden1` **PASS**：250 s、166 行；`--schedule "f2@142,200,230" --golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600`；t=200/230 **ratio 0.0000（0/116,289）**；目录 `out/emu03/runs/op028-golden1`。

## 5. 尺寸

| 产物 | OP-025 | OP-028 | 变化 |
|---|---|---|---|
| `System/ExistOS.sys` | 5,277,704 | **5,277,704** | 0（仅构建脚本/工具，固件源码未改） |
| `sys.elf` text/data/bss/dec | 5,268,237 / 4,964 / 29,024 / 5,302,225 | 同左 | 0 |
| `OSLoader/rom.bin` | 97,184 | **97,184** | 0 |
| `OSLoader/OSLoader.sb` | 97,408 | **97,408** | 0 |

`rom.bin` sha256 `538D79E4…`；`OSLoader.sb` 结构同上（sha 随随机填充变化）。loader 余量 D-28 数字不变。

## 6. 风险与残余

- **Windows 构建使用预编译 `tools/sbtools_win/elftosb.exe`**（`OSLoader/CMakeLists.txt:121-135` 分支），本轮的 `tools/sbtools/*.c` 修复只在 Unix/CI 构建（或将来重建 Windows 工具）时生效；实际防线是跨平台的 `verify_sb.cmake` 门禁（Windows 也执行）。
- 本机无 host C 编译器（无 msys2/VS），`tools/sbtools` 两处 C 改动**未在本地编译验证**，仅静态核对（`sb.h:225-236` 枚举 `SB_SUCCESS=0`、`elftosb.c` 已包含 `sb.h`）；需在 Unix/CI 上编译一次后合入上游。
- 门禁只校验头结构一致性，不校验 SHA-1/CBC-MAC：构建路径 `elftosb -z`（未加密、随机填充）本身不产生可静态验证的证书链；该限制记录在案。
- `verify_sb.cmake` 中的偏移/常量来自当前 `sb.h:42-63`；若 SB 格式升级，`major` 检查会显式失败提示更新脚本，不会静默放行。
- `elftosb` 现在写失败返回 1：依赖旧行为（失败仍 0）的脚本会变为失败，属预期收紧。

## 7. 真机待验

无新增真机项（纯构建期/工具链改动，固件与 loader 二进制未变）。D-28（loader 加载区余量）保持原状态。

## 8. 回滚

`git revert e352266`（同时回滚 CMake 接线、校验脚本与两处 sbtools 修复）。

## 9. 实施记录

| 项 | 内容 |
|---|---|
| 分支 | `opt/op-028-sb-gate`（基于 `cfa21a3`） |
| 固件/工具 commit | **`e352266`**（4 文件 **+98/−2**：`OSLoader/CMakeLists.txt`、`Script/verify_sb.cmake`、`tools/sbtools/elftosb.c`、`tools/sbtools/sb.c`） |
| 文档 commit | 本文件 + `TASKS.md`/`08-pr-review.md`/`09-device-pending.md`，hash 见 `git log -1` |
| 门禁证据 | clean build 0 error/9 warning（`out/phase0/op028-build.log`，含 `verify_sb: OK`）；脚本级 7 例（`out/op028/tmp/`）；失败传播 selftest（已还原）；EMU-02 `op028-final1` PASS；EMU-03 `op028-golden1` PASS（0.0000） |
| 合并 | `build-125-opt` `--ff-only` 合并（78 commits ahead of `af62335`） |
