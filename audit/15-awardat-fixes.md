# awardat fork 修复合入记录（A1–A7 + OP-021 follow-up，2026-12-26）

来源筛选：`audit/14-awardat-fork-review.md`（fork `main@0e2512b`）。
起点：`build-125-opt` = `8c205335`。本次只改固件 4 个文件，未动 Libs / 验证链源码 / 文档之外的工具。

## 1. 已合入的提交（单点单提交，全部 ff 合并 build-125-opt）

| 编号 | 提交 | 分支 | 文件 | 差异 |
| :--- | :--- | :--- | :--- | :--- |
| A1 | `1b745f4f` | `opt/awardat-a1-config` | `System/core/SystemConfig.c` | +12/−5 |
| A2 | `d3ad91ec` | `opt/awardat-a2-swi` | `OSLoader/LowLevelAPI/llapi.c` | +24/−11 |
| A3 | `a9a19b23` | `opt/awardat-a3-cdc` | `OSLoader/start.c` | +38/−11 |
| A4 | `62f6a2b7` | `opt/awardat-a4-ping` | `OSLoader/start.c` | +25/−1 |
| B1 | `c3c4a552` | `opt/awardat-b1-busy` | `OSLoader/drivers/stmp_clkctrl.c` | +5/−3 |

合计 4 文件 **+104/−31**（`git diff --stat 8c205335..HEAD`）。B1 是按 fork 真机记录 `38e196c` 对我们 OP-021 的 follow-up（非 fork 补丁直抄）。

## 2. 逐点说明

### A1 配置持久化：`enable_mem_swap` 重启恢复
- **根因**：`find_json_value()` 的数值/布尔扫描只停在 `, } 空格`；`config_save()` 最后一个值写为 `%s\n}`，读回 `"true\n"` ≠ `"true"`。主机 A/B（`out/awardat-fixes/a1-parser-ab.mjs`，按同算法）改前 `before value="true\n" -> false`，改后 `after value="true" -> true`。
- **修改**：扫描结束符补 `\n/\r/\t` + 尾部空白兜底；`config_load()` 先判 `f_read` 返回再写 `buffer[bytes_read]`；`snprintf` 限制 `search_key`。
- 来源：awardat `d05cbe11`（JSON）、`6f794050`（`bytes_read` 顺序、snprintf）。

### A2 SWI 边界补全
- **根因**：`LL_SWI_GET_CONTEXT` 无校验；`RESTORE_CONTEXT` 只查首字；`vm_save_context()` 未防 `vm_saved_context[17*5]` 溢出；`FLASH_PAGE_READ` 写 guest 缓冲却用 `PERM_R`。
- **修改**：GET_CONTEXT 用 `llapi_guest_words_ok(17)` + 首/末字 `PERM_W`；RESTORE_CONTEXT 用 `llapi_guest_words_ok(17)` + 首/末字 `PERM_R`；vm_save_context 深度满 5 组后早退；VM Read buffer 权限改 `PERM_W`。与 OP-013/OP-014 的 helper 口径一致。
- 来源：awardat `6f794050`、`22af6dab`、`b86ac66` 的 llapi 片段。

### A3 CDC 刷写命令参数校验
- **根因**：`ERASEB`/`PROGP`/`MKNCB` 的 `sscanf` 返回值未检查，且保留默认 `erase_blk=30`、`prog_page=1111`，无块/页上界；畸形命令可能擦块 30 或向默认页写 16 页。
- **修改**：解析失败 `ERR:INV`；块/页上界 `ERR:BLK`/`ERR:PG`；PROGP 上界用减法（防 uint32 回绕）；删除默认值。`tud_cdc_rx_cb` 只读实际可用字节并忽略空/超长帧。`ERASEALL` 保持原样（EDB 依赖）。
- 来源：awardat `b86ac66`、`22af6dab` 的 CDC 片段。

### A4 CDC PING 断开恢复
- **根因**：`PING` 挂起 6 个 loader 任务并 `VMSuspend()`；`tud_cdc_line_state_cb` 的 `dtr=false` 无恢复路径，主机 PING 后不 `REBOOT` 就关端口 → System 停摆到断电。
- **修改**：仅在真正 PING 过的会话（`cdc_ping_saved`）且 `dtr=false` 时：恢复 6 个任务、必要时 `VMResume()`、恢复 PING 前 `g_slowdown_enable`；退出恢复路径后清标志。顺带把 `extern g_slowdown_enable` 的 `bool` 声明改为与定义一致的 `int`。
- 来源：awardat `5f1654c5`、`59e95002`（并按 §建议额外用 PING 标志约束恢复）。

### B1 OP-021 follow-up：CPU BUSY 超时不再丢弃 DIV 写入
- **根因**：fork 真机记录 `38e196c`：`CPU.BUSY_REF_CPU` 在 div=1（480 MHz）可能一直不降；我们 OP-021 的 `setCPUDivider()` 写前超时直接 `return`，会把 480→省电的合法降频静默丢弃（EMU 读一次寄存器就清 BUSY，门禁测不出）。
- **修改**：保留 1 ms 有界等待但改为 best-effort；超时仍执行 `BF_SETV(CLKCTRL_CPU, DIV_CPU, div)` 与收尾写。`setHCLKDivider()` / PLL LOCK 的有界等待不动。

## 3. 验证（截至本次文档）

- 每点 worktree build（Ninja，独立 `build/`）：均为 **0 error / 9 warning**（=基线，9 条全是 KhiCAS 第三方 `-Wregister`）；源文件保持 **UTF-8 + CRLF**（改后逐文件计数 `crlf>0, lf=0`）。
- 每点 EMU-02（90 s）：`awardat-a2-emu02`、`awardat-a3-emu02`、`awardat-a4-emu02`、`awardat-a5-emu02` 均 **PASS**（`git_dirty=false`，`git_head` 分别为 d3ad91ec / a9a19b23 / 62f6a2b7 / c3c4a552）；A1 的提交前首跑 `awardat-a1-emu02` 也 PASS（`git_dirty=true`，固件字节与 `1b745f4f` 相同），提交后已补跑 `awardat-a1-emu02-clean` **PASS**（head 1b745f4f，dirty=false）。异常 marker（panic / Access Invalid / timeout / psense / noSystem / interrupted）全 0。
- canonical build（主工作区 `build/`；`SOURCE_DATE_EPOCH=1700000000`；`cmake --build build --clean-first --parallel 8`）：两次独立 clean build 均 **0 error / 9 warning**，`sys` / `rom.bin` 哈希两次相同；`OSLoader.sb` 哈希两次不同（已知 `crypto_iv` UB，不承诺复现）。

| 产物 | 改前（canonical SDE） | 改后（canonical SDE） | 变化 |
| :--- | ---: | ---: | ---: |
| `build/System/ExistOS.sys` | 4,658,640 B / `085adc39…` | **4,658,752 B / `1f8c9ffa…`** | +112 B |
| `build/OSLoader/rom.bin` | 98,972 B / `79f3c2cd…` | **99,656 B / `2a7a6b79…`** | +684 B |
| `build/OSLoader/OSLoader.sb` | 99,200 B | **99,888 B**（hash 不可复现） | +688 B |
| `sys.elf` text/data/bss/dec | 4,654,099 / 4,532 / 28,896 / 4,687,527 | 4,654,211 / 4,532 / 28,896 / 4,687,639 | +112 |
| `rom.elf` text/data/bss/dec | 96,856 / 2,116 / 389,244 / 488,216 | 97,536 / 2,120 / 388,560 / 488,216 | text +680 / bss −684 |

改前 canonical 值取自 `audit/10-final-delivery.md`（同路径、同 SDE `1700000000`）；改后为本次两次 clean build。
- 编码门禁：`encoding gate: OK (353 firmware files, UTF-8 + consistent line endings, paired UTF-8 input / GBK output)`；`git diff --check 8c205335..HEAD` exit 0。
- **最终 canonical 门禁（2026-12-26，HEAD `5a50673b`，`git_dirty=false`）**：
  - `python verification/emugii_gate.py --skip-build --tag awardat-final-emu02 --seconds 90` → **PASS**（210 行；Booting 2 / SystemBooting 1 / STATUS 2 / VMEnable 1；panic / Access Invalid / timeout / psense / noSystem / interrupted 全 0；注入 sys sha `1f8c9ffa…`）。
  - `python verification/emu03_visual.py --tag awardat-final-emu03 --seconds 285 --schedule 'f2@142,200,230,260' --golden-set desktop2 --diff-crop '22,190,553,409' --key-hold-ms 600` → **PASS**（410 行；3 shots / distinct 3；golden 3 帧 ratio **0.0000**，changed 0/116,289；异常标记全 0）。
  - artifacts：`out/emu02/runs/awardat-final-emu02/`、`out/emu03/runs/awardat-final-emu03/`。
- **真机未做**：D-65–D-75；第二批见 §5。

## 4. 未做 / 后续
- A5–A7 已按第二批合入（见 §5）；所有 Libs 依赖项仍未动；见 `audit/14-awardat-fork-review.md` §2/§7。
- 待真机/非离线：`audit/09-device-pending.md` D-65–D-75（本轮新增）。
- 回滚：按时间倒序 `git revert 3b9fa39c e8bdaa84 2ebc8a0d d4775b3c 907544fe dc320ecf c3c4a552 62f6a2b7 a9a19b23 d3ad91ec 1b745f4f`（每个点也可单独 revert；docs 提交另算）。

## 5. 第二批：A5–A7（2026-12-26 同日）

| 编号 | 提交 | 文件 | 差异 |
| :--- | :--- | :--- | :--- |
| A5a | `dc320ecf` | `OSLoader/HAL/FTL_up.c` | +10 |
| A5b | `907544fe` | `OSLoader/HAL/FTL_up.c` | +23/−2 |
| A6 | `d4775b3c` | `System/applications/user/khicas/kcasporing_gl.c` | +4/−1 |
| A7a | `2ebc8a0d` | `System/applications/user/khicas/khicas_stub.cpp` | +1/−1 |
| A7b | `e8bdaa84` | `System/applications/user/khicas/khicas_stub.cpp` | +10/−6 |
| A7c | `3b9fa39c` | `System/applications/user/khicas/kcasporing_gl.c` | +1 |

### 5.1 A5a FTL 分配失败守卫
- fork `2266d67`：`dhara_nand_mark_bad` 两次 `pvPortMalloc` 判空并释放已成功者；`dhara_nand_copy` 分配失败返回、读错误路径释放 `CopyBuffer`。

### 5.2 A5b FTL 坏块状态缓存
- fork `083bd9d5`：每块 2 bit、256 B loader `.bss`（未知/好/坏），`dhara_nand_is_bad` 查 RAM，`dhara_nand_mark_bad` 同步置坏，避免重复读 NAND 元数据。
- **A/B（EMU 90 s，串口 `Flash IO_Reads` 第一/二次打印）**：无缓存基线 `awardat-final-emu02` 258→270；`awardat-a5a-emu02` 260→271；加缓存 `awardat-a5b-emu02` 260→270。**90 s 启动路径无可测差异**，不能据此宣称收益；收益/一致性待真机 D-71。

### 5.3 A6 KhiCAS `screen_1bpp` 堆分配
- fork `58c31f91`：`screen_1bpp` 由固定 guest 地址 `0x02000000`（不在 System 镜像段内、归属未定义）改为初始 0，由既有 `vGL_Initialize()` 的 `pvPortMalloc(H*W/8)` 分支分配（4,096 B 堆）。OP-020/036 已删除非法 free 路径。
- 验证：构建 0/9；EMU-02 `awardat-a6-emu02` PASS；`e03-khicas-260` golden `awardat-a6-e03` PASS（4 帧 0.0000）。代价：首次进入 KhiCAS 后 4 KB 堆常驻，低内存设备行为待真机（D-72）。

### 5.4 A7 KhiCAS 小修
- A7a `b5243928`：`Bfile_FindFirst` 的 `*.*`→`*`，让无扩展名目录/文件（samples/）进入 KhiCAS 文件浏览器。需 Libs/file.cc 的 FAT 属性判目录修复才能彻底解决 0 字节文件误判；**Libs 未动**（D-73）。
- A7b `520d6843`（按 OP-035 上下文手工折入）：`Bfile_CreateFile` 在 `size > 0` 时才 `f_expand`；空文件创建不再被 FatFs FR_DENIED 拒绝（D-74）。
- A7c `92276bfd`：`vGL_getkey` 轮询循环加 5 ms `vTaskDelay`（fork 报 KhiCAS 待机 80–90 → ~50 mA；本环境未测功耗；D-75）。

### 5.5 第二批验证 / 最终数值
- 每点 worktree build：0 error / 9 warning；EMU-02：`awardat-a5a-emu02`、`awardat-a5b-emu02`、`awardat-a6-emu02`、`awardat-a7a-emu02`、`awardat-a7b-emu02`、`awardat-a7c-emu02` 均 PASS（dirty=false，head 对应上表）。A6 的 `e03-khicas-260` gold `awardat-a6-e03` PASS（4/4 0.0000）。
- 全部源码：**7 文件 +153/−41**（`git diff --stat 8c205335..3b9fa39c -- OSLoader System`）。
- canonical 最终（`SOURCE_DATE_EPOCH=1700000000`）clean build ×2：0 error / 9 warning；`sys`/`rom.bin` 两次同哈希，SB 两次不同（已知）。

| 产物 | 基线（`085adc…`） | 第一批后 | 第二批最终 |
| :--- | ---: | ---: | ---: |
| `ExistOS.sys` | 4,658,640 | 4,658,752 | **4,658,776 B / `6c2a5f40…`** |
| `rom.bin` | 98,972 | 99,656 | **99,784 B / `5e93611e…`** |
| `OSLoader.sb` | 99,200 | 99,888 | **100,016 B** |

- 最终 `sys.elf`：text 4,654,243 / data 4,524 / bss 28,904 / dec 4,687,671；`rom.elf`：97,664 / 2,120 / 388,432 / 488,216。
- 最终 canonical 门禁（HEAD `3b9fa39c`，dirty=false）：`awardat-final2-emu02`（首跑 99 行仍 PASS）与复跑 `awardat-final2-emu02b`（210 行，STATUS 2）均 PASS；`awardat-final2-emu03` PASS（315 s、657 行、4 shots / 3 distinct；`e03-khicas-260` 4/4 0.0000）。
- 编码门禁 OK（353 files）；`git diff --check 8c205335..3b9fa39c` exit 0。
- **真机未做**：D-65–D-75；Libs 依赖项未做。
- **push / CI（2026-12-26）**：`origin/build-125-opt` 已推送至 `9e2ec101`；草稿 PR #1 的 Actions run [51908412092](https://github.com/hh127/ExistOS-For-HP39GII/actions/runs/51908412092) **success**（编码门禁、工具链断言、CMake build、可复现检查、manifest、artifact 上传全部成功）。
