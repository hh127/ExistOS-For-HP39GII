# OP-031 宿主工具加固：sys_signer / sbtools 对不可信输入的处理

> 优化点：OP-031（宿主工具加固）
> 分支：`opt/op-031-hosttools`（父 `330022a`，即 OP-044 文档提交）
> 状态：2026-12-11 已实施；宿主工具提交 `d6ac783`，本文档随 docs 提交入库；合并后 `build-125-opt` **103 commits ahead** `af62335`
> 影响面：**仅宿主工具链**（`tools/sys_signer/`、`tools/sbtools/`），不进入固件镜像；固件产物 `ExistOS.sys` / `rom.bin` 逐字节不变

## 1. 问题定义

### 1.1 对象与威胁模型

- `tools/sys_signer/main.c`：固件构建期由 `System/CMakeLists.txt:127-130` 调用，把 `sys_symtab.txt` 的符号哈希写入 `ExistOS.sys` 头部；同一程序也被用来处理外部镜像。
- `tools/sbtools/`：`elftosb`（把 `rom.bin` 打包成 `OSLoader.sb`，`OSLoader/CMakeLists.txt` 的 Windows 分支调用）、`sbtoelf`（解析 SB 镜像）、`sbloader`（烧录）、`rsrctool`、`elftosb1`；输入可能是下载的固件镜像、CI 产物或用户自签镜像，**不应信任其长度与字段**。
- 这些工具的输入若被截断、篡改或构造，当前实现会越界读、32 位回绕、栈溢出或读取未初始化内存；在 Windows 上表现为 `0xC0000005`（访问违例）或 `0xC0000409`（栈缓冲越界）。

### 1.2 改前缺陷清单（file:line 为改前行号）

| 类别 | 位置 | 缺陷 |
|---|---|---|
| 头长度 | `tools/sbtools/sb.c:770-775`（`sb_read_memory` 入口） | 未检查 `filesize >= sizeof(struct sb_header_t)`（96 B）就直接按结构体取字段 |
| 32 位回绕 | `tools/sbtools/sb.c:781`、`sb.c:787` | `image_size * BLOCK_SIZE` 用 `uint32_t` 计算，`image_size=0xFFFFFFFF` 回绕；`filesize` 截断逻辑同样受影响 |
| 签名长度 | `tools/sbtools/sb.c:1160` | 最终签名固定读 32 B，但 `image_size` 可小到 0/1 块（16 B） |
| section 表 | `tools/sbtools/sb.c:869` 起 | `header_size*16 + nr_sections*16` 未与文件大小比较；`nr_sections=0xFFFF` 时读越界（0xC0000409） |
| section 范围 | `tools/sbtools/sb.c:895-897` | `offset*16`/`size*16` 存入 `int`，回绕/越界后才用于 `buf[pos]` 读 |
| raw 指令 | `tools/sbtools/sb.c:1046` | 指令 `offset` 未与文件大小比较 |
| TAG 范围 | `tools/sbtools/sb.c:1081-1083` | `tag->len*16` 未校验 |
| 未初始化栈 | `tools/sbtools/sb.c:290`、`sb.c:869` | 强制模式（`-f` / `SB_REAL_KEY`）下 `struct crypto_key_t real_key` 未初始化即打印 16 B key |
| SB1 头 | `tools/sbtools/sb1.c:376` | 未检查 `filesize >= sizeof(struct sb1_header_t)` |
| SB1 userdata | `tools/sbtools/sb1.c:418` | `userdata_offset > image_size` 时 `image_size - userdata_offset` 下溢 |
| SB1 命令 | `tools/sbtools/sb1.c:504`、`sb1.c:545` | 命令头/`SB1_INST_LOAD` 数据长度未与 `image_size` 比较，可越界读 |
| ELF shstrtab | `tools/sbtools/elf.c:665-680` | `e_shstrndx >= e_shnum` 时 `shdr[e_shstrndx]` 越界读 |
| ELF 名称 | `tools/sbtools/elf.c:682-684` | `strtab` 为 NULL 时仍计算 `&strtab[sh_name]`（UB） |
| ELF 符号 | `tools/sbtools/elf.c:704-712`、`elf.c:735-741` | 符号表 `sh_link`、`st_name`、`st_shndx` 未校验 |
| 路径 | `tools/sys_signer/main.c:79-80` | `strcpy` 到 512 B 固定缓冲，argv 超长即栈溢出 |
| 字符串溢出 | `tools/sys_signer/main.c:36`、`main.c:58` | `sscanf` 的 `%s` 无宽度限制（读入 `char s[1024]` 可溢出） |
| 未 NUL 结尾 | `tools/sys_signer/main.c:114-115` | `buf_syself` 按文件长度分配后直接当 C 字符串 `sscanf`，缺 NUL 结尾 |
| I/O | `tools/sys_signer/main.c:88-155` | `fseek`/`ftell`/`fread`/`fwrite`/`fclose` 返回值未检查；`sz_syself<=0` 未拒绝 |

### 1.3 改前实测触发证据

- SB 差分语料 27 例（`out/op031/corpus`，3 合法 + 24 畸形）中，**改前二进制 5 例 Windows 异常**：`mal_image_size_0` 0xC0000005、`mal_image_size_1` 0xC0000005、`mal_sec_size_ffffffff` 0xC0000409、`mal_nr_sections_ffff` 0xC0000409、`mal_sec_table_short` 0xC0000409。
- sysigner 语料 10 例（2 合法 + 8 畸形）中，**改前 2 例 0xC0000005**：`mal_1mb_A.txt`（1 MiB 单符号名）、`mal_name_5000.txt`（5000 字符符号名）。

### 1.4 边界与不变式

1. 只改宿主工具源码，**不改 SB/ELF 文件格式**，不改合法镜像的字节语义；合法输入必须仍产生与改前逐字节相同的输出/sys 镜像。
2. 不改构建脚本与工具链；固件构建仍使用 `tools/sbtools_win/` 下的预编译 exe（本次改动在 CI 源码编译门与将来重建时生效）。
3. 畸形输入的处理目标：**返回受控错误（rc=1）而非崩溃**；个别畸形输入从宽容接受改为拒绝需在 §5 记录。

## 2. 修改表（4 文件，+140/−32）

| 文件 | 增/删 | 摘要 |
|---|---|---|
| `tools/sbtools/sb.c` | +42/−11 | 头长度、image_size 64 位、section 表/范围、raw 指令、TAG 范围、最终签名、`real_key` memset、fatal 路径顺序 |
| `tools/sbtools/sb1.c` | +10/−0 | SB1 头、userdata、命令 offset/data 边界 |
| `tools/sbtools/elf.c` | +28/−6 | shstrtab/symtab 索引与名称越界、NULL 安全 |
| `tools/sys_signer/main.c` | +60/−15 | 路径长度、`%1023s`、I/O 检查、NUL 结尾、空文件拒绝 |

### 2.1 `tools/sbtools/sb.c`（当前行号）

- `:777` `filesize < sizeof(struct sb_header_t)` → File too small for SB header；`:796` `image_bytes < 32`、`:1185` 最终签名前再次检查 `filesize < 32`（File too small for signature）。
- `:787-791` `image_bytes = (uint64_t)image_size * BLOCK_SIZE` 再与 `filesize` 比较，`filesize` 截断用 64 位值；`:800-803` 打印改用 `%llu`。
- `:989-994` section 表整体 `header_size*16 + nr_sections*16 > filesize` → Bad section table size；**该检查在发布 `sb_file->nr_sections` 之前**，注释说明 `sb_free()` 在 fatal 路径会遍历该计数。
- `:997-1012` 逐 section 头 `ofs64` 越界 → Bad section table offset；`pos64/size64` 经 `uint64_t` 计算，`>INT_MAX` 或 `pos+size>filesize` → Bad section range。
- `:1073-1075` raw 指令 `offset+BLOCK_SIZE > filesize` → Bad instruction offset；`:1109-1115` TAG `len*16` 范围校验 → Bad section range。
- `:295`、`:881` 两处 `memset(&real_key, 0, sizeof(real_key))`：强制模式打印的 16 B key 不再含栈残留。

### 2.2 `tools/sbtools/sb1.c`

- `:380` SB1 头长度；`:424` `userdata_offset > image_size` → Bad userdata offset；`:511-513` 每轮命令 `(cmd+1) > img_end` → Bad command offset；`:552-554` `SB1_INST_LOAD` 的 `(cmd+1)+inst.size > img_end` → Bad command data size。

### 2.3 `tools/sbtools/elf.c`

- `:668-669` `e_shnum>0 && e_shstrndx>=e_shnum` 报 section string table index out of range；`:679-686` strtab 惰性加载并记录 `strtab_size`；`:691-693` 仅 `sh_name < strtab_size` 时取名称，否则 NULL。
- `:718-723` `SHT_SYMTAB` 的 `sh_link >= e_shnum` 报错并跳转到错误出口；符号 `st_name >= symstrtab_size` 跳过；`st_shndx >= e_shnum`（非 `SHN_ABS`）或无 strtab 时跳过；section 名越界置 NULL（`:746-762`）。

### 2.4 `tools/sys_signer/main.c`

- `:78-82` `strlen(argv) >= sizeof(path_*)` → Path too long；改用 `snprintf`。
- `:36`、`:58` `%s` → `%1023s`（`s` 为 1024 B）。
- `:96-155` `fseek`/`ftell` 失败检查（Failed to seek/size/rewind syself）、`sz_syself<=0` 拒绝、`malloc(sz_syself + 1)` 并 `buf_syself[sz_syself] = 0`、`fread` 计数校验、`fwrite`/`fclose` 校验、写回前 rewind 校验。

### 2.5 语义取舍

| 输入 | 改前 | 改后 | 说明 |
|---|---|---|---|
| 越界 section 的畸形 SB（4 例） | rc=0（接受） | rc=1（拒绝） | 见 §5 兼容性 |
| `image_size` 过小 / 头被截断 | 崩溃或 UB | rc=1 | 受控错误 |
| 强制模式 key 打印 | 打印栈残留 | 打印全 0 | 不再泄露未初始化内存 |
| 空 symtab | rc=0（hash 不变） | exit(-1) | 有意拒绝无意义输入（§5） |
| 合法 SB / 合法 symtab | 正常 | 同字节输出 | A/B 验证见 §3 |

## 3. 证据

### 3.1 编译

- sbtoelf（`zig cc -O1 -std=c99 -Wall`，zig 0.17.1 代理本机缺失的 gcc）：**0 error / 0 warning**（日志 `out/op031/logs/build-sbtoelf-warn.log`）。
- sysigner（`zig cc -O1 -std=c11 -Wall`）：**0 error / 3 warning**，均为既有未使用变量 `sys_symtab`/`sys_symstr`/`syssym_num`（`main.c:23-25`，非本次引入；日志 `out/op031/logs/build-sysigner-warn.log`）。
- CI（`.github/workflows/build.yml:37-66`）仍用 ubuntu gcc 10 编译 sbtools 与 sys_signer，未改构建脚本；本机无 gcc，故以 zig/clang 作为 C99 语法与告警代理。

### 3.2 A/B 差分装置（`out/op031/`，不入库）

- `gen_sb.py`：合成 SB v1.1 语料 27 例（3 合法 + 24 畸形，覆盖头长度、image_size、section 表/范围、raw/TAG、签名）；`gen_symtab.py`：10 例（2 合法 + 8 畸形，含 1 MiB、5000 字符名、空文件）；seed `0x31`，重生成逐字节一致。
- `run_ab.py`：旧/新二进制差分，分类 PASS/AGREE/FIXED_CRASH/NEW_REJECTS/BOTH_ACCEPT/REGRESSION；崩溃 = rc 不属于 {0,1,2}，Windows 异常显示为 0xCxxxxxxx；合法输入额外校验 stdout 与产物 sha256。

### 3.3 SB 差分结果（`out/op031/results/sb/summary.md`）

- 27 例：**PASS**，3 合法全过、0 fail、0 regression、5 warning；**改前 5 例异常 → 改后 0 例异常**。
- 5 例 FIXED_CRASH：

| 用例 | 改前 | 改后 |
|---|---|---|
| `mal_image_size_0` | 0xC0000005 | rc=1 |
| `mal_image_size_1` | 0xC0000005 | rc=1 |
| `mal_nr_sections_ffff` | 0xC0000409 | rc=1 |
| `mal_sec_size_ffffffff` | 0xC0000409 | rc=1 |
| `mal_sec_table_short` | 0xC0000409 | rc=1 |

- 4 例 NEW_REJECTS（改前宽容接受、改后拒绝）：`mal_sec_offset_ffffffff`、`mal_sec_offset_beyond_eof`、`mal_sec_offset_size_overflow`、`mal_sec_size_beyond_eof`；1 例 BOTH_ACCEPT：`mal_sec_offset_into_header`（见 §5）。
- 合法 3 例：`valid_1sec_2blk`、`valid_1sec_64blk`、`valid_2sec` 均 rc=0，且路径归一化后 stdout 与改前逐字节一致。
- **fatal 路径顺序修复的独立证据**：`mal_sec_table_short` 在首版补丁上仍为 0xC0000005（`sb_free()` 按已发布 `nr_sections` 遍历尚为 NULL 的 `sections`）；把表检查移到发布计数之前后为 rc=1，复跑 3 次稳定。

### 3.4 sysigner 差分结果（`out/op031/results/sysigner/summary.md`）

- 10 例：**PASS**，2 合法全过、6 warning；**改前 2 例异常 → 改后 0 例异常**。
- FIXED_CRASH：`mal_1mb_A.txt`（0xC0000005 → rc=0）、`mal_name_5000.txt`（0xC0000005 → rc=0，哈希 `4a651c88`）；`mal_empty.txt` 改为 `exit(-1)`（rc=4294967295）。
- 合法 2 例：真实 `sys_symtab.txt` → `System Symbol Hash:40948ec3`；合成 20 行 → `5ada1234`；两者输出的 `.sys` sha256 与改前相同。

### 3.5 SB1 单元用例（`out/op031/sb1_unit_test.c`，直接调 `sb1_read_memory`）

| 用例 | 改前 | 改后 |
|---|---|---|
| tiny4（4 B） | Bad header size (-5) | File too small for SB1 header (-5) |
| hdr_valid_nokey | No valid key found (-7) | 同左（不变） |
| hdr_bad_userdata（ud > image） | 继续解析后 No valid key found (-7) | Bad userdata offset (-5) |
| hdr_huge_image | File too small (should be at least 2147483647 bytes) | 同左（不变） |
| forced_bad_userdata | Image size is not a multiple of sector size (-5) | Bad userdata offset (-5) |

### 3.6 固件与编码门禁

- 固定 `SOURCE_DATE_EPOCH=1700000000` 的 clean 构建（`out/op031/sde_build.sh`，日志 `out/op031/logs/sde-{config,build}.log`）：**0 error / 9 warning（= 基线）**。
- `build/System/ExistOS.sys` 4,656,440 B sha256 `bde0df23742d18eb865e9648ce5573626e490946b5ca47582818e08bfbabb2b7` = 改前基线；`build/OSLoader/rom.bin` 96,600 B sha256 `f1962a50…` = 基线 ⇒ 本次改动**不进入固件镜像**。
- `build/OSLoader/OSLoader.sb` 96,832 B，但每次构建 sha 不同（本次 `f1ede9ae…`，前一版 `7bbe260e…`）：构建调用的是**预编译 `tools/sbtools_win/elftosb.exe`**（早于 OP-038 的 `SOURCE_DATE_EPOCH` 支持），SB 头随机填充导致；属预存非确定性，与本次改动无关（§5 列为后续项）。
- 编码门禁：`python Script/check_encoding.py` → `encoding gate: OK (351 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)`；4 个改动文件全部 CRLF。

## 4. 复跑命令

```sh
# 1) 工具构建（本机无 gcc，用 zig 代理；CI 侧用 gcc）
cd out/op031/newtree/sbtools && zig cc -O1 -std=c99 -Wall -I. -I$OUT -o $OUT/build/sbtoelf_new.exe \
  sbtoelf.c crc.c xorcrypt.c dbparser.c elf.c misc.c sb.c sb1.c $OUT/crypto_stub.c -lm
# 旧树：git archive HEAD^ tools/sbtools | tar -x -C out/op031/oldtree 后同样编译（dbparser.c 的 eof 需改 ctx_eof）

# 2) A/B 差分
python out/op031/run_ab.py --mode sb --old out/op031/build/sbtoelf_old.exe \
  --new out/op031/build/sbtoelf_new.exe --corpus out/op031/corpus --out out/op031/results/sb
python out/op031/run_ab.py --mode sysigner --old out/op031/build/sysigner_old.exe \
  --new out/op031/build/sysigner_new.exe --corpus out/op031/corpus/symtab \
  --sys build/System/ExistOS.sys --out out/op031/results/sysigner

# 3) 固件无变化验证
bash out/op031/sde_build.sh        # 期望 sys sha256 = bde0df23…，rom.bin = f1962a50…
python Script/check_encoding.py
```

## 5. 风险与限制

1. **兼容性**：4 例越界 section 的畸形 SB 由接受改为拒绝（rc=1）。这类镜像的 section 数据本就越出文件、无法正常使用；若有历史脚本依赖其 rc=0，会观察到行为变化，已在 `summary.md` 的 NEW_REJECTS 中列出。
2. `mal_sec_offset_into_header` 仍被两者接受：section 数据区与 SB 头重叠，读取仍在文件内，**无内存安全风险**；未收紧以避免改变布局奇怪但安全的镜像语义。
3. 空 symtab：`sz_syself<=0` 现在 `exit(-1)`，改前会静默成功（hash 不变）。判定为无意义输入，属有意收紧。
4. 语料是结构化合成 + 定向变异，**不是覆盖率引导的模糊测试**（本机无 libFuzzer/AFL 工具链）；解析路径的边界覆盖以用例表为准。
5. CI 编译门使用 ubuntu gcc；本机仅以 zig/clang 代理，未在 gcc 10 上实测；改动均为标准 C99（`uint64_t`、`%llu`、`snprintf`、`%1023s`），差异风险低。
6. 固件构建仍用**预编译** `tools/sbtools_win/elftosb.exe`，本次源码加固不影响固件构建期实际执行的二进制；`OSLoader.sb` 非确定性源于该 exe 缺少 OP-038 的 SDE 支持，建议后续重建 exe 或改为源码构建（不在本 OP 范围）。
7. `elf.c` 对符号表越界的策略是**跳过符号**而非整体失败：合法镜像无变化，畸形镜像可能少导出符号但不崩溃；属折衷。

## 6. 真机影响

- 无新增真机项：`audit/09-device-pending.md` 的必须真机项保持 **32**。OP-031 只改宿主工具源码，固件镜像 `ExistOS.sys`/`rom.bin` 逐字节不变，设备侧行为不变。

## 7. 回滚方案

- 回滚单个提交：`git revert d6ac783`。
- 回滚后需用 gcc（CI）重新编译工具才能恢复旧工具二进制；本仓库不跟踪编译产物，固件镜像不受影响。

## 8. 实施记录

- 2026-12-11 立项：离线批仅剩 OP-031；本机无宿主 C 编译器，安装 pip 版 zig 0.17.1 作为编译与差分实验代理（`out/hostcc/`，不入库）。
- 阅读 `tools/sbtools/{sb,elf,sb1,misc}.c`、`tools/sys_signer/main.c` 与构建入口，确认工具链位置（固件构建用预编译 exe）与镜像基线。
- 打补丁 4 文件（首版 +137/−32）；`SOURCE_DATE_EPOCH` clean 构建验证 sys/rom 逐字节不变、0 error/9 warning。
- 由子代理生成 SB/symtab 合成语料与 `run_ab.py` 差分装置；首轮报告：SB 改前 5 异常/改后 2 异常，sysigner 改前 2/改后 0。
- 定位残存 2 例 SB 崩溃：fatal 路径 `sb_free()` 在 `nr_sections` 已发布、`sections` 仍为 NULL 时遍历 → 改为先校验后发布（`sb.c:989-994`）；复跑 SB 27 例 → 改后 0 异常。
- 复核 CRLF/编码门禁、编译告警（sbtoelf 0 warning、sysigner 仅 3 处既有 unused）、SB1 单元用例；提交 `d6ac783`（4 文件 +140/−32）。
- 写本设计文档并更新 `audit/TASKS.md`、`audit/08-pr-review.md`、`audit/09-device-pending.md`（目标 103 ahead）。
