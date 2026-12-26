# OP-015 设计：显示层边界与面板等待语义加固

> 状态：已实施并合并（2026-12-12）
> 分支：`opt/op-015-display`；固件提交 `a9323c1`（本记录随后 docs 提交）
> 起点：`baaf62f`（OP-019 合并后）
> 关联：`audit/modules/osloader-drivers.md` C22/C23/C25/C26、`03-design-OP-009h.md`（显示屏障/超时丢弃）、`03-design-OP-032.md`（`driverWait*F` 返回语义）

## 1. 问题定义

显示层同时接收**客态 SWI**（BASIC/系统 API 经 `LL_SWI_DISPLAY_FLUSH` → `DisplayFlushArea`，见 `OSLoader/LowLevelAPI/llapi.c:485-527`）与**内部 UI**（`DisplayPutChar/PutStr/HLine/VLine/Box/FillBox`）的矩形与字符串请求。审计确认两类缺陷：

1. **矩形/字符串参数未在显示层校验**，32 位无符号运算可下溢或回绕，导致堆尺寸计算错误、`pvPortMalloc` 失败后仍 `memset`/`memcpy`、以及把越界矩形的数据写进面板行缓冲（`display_up.c:112-133,280-295,373-381`，审计 C22/C23）。
2. **面板等待超时被吞掉**：`driverWaitTrueF` 只计数不返回有效语义的历史问题已由 OP-032 修正（true=条件满足 / false=超时），但 `stmp_lcdif.c` 的 12 处调用点全部忽略返回值，传输在超时后继续，失败无从观察（审计 C26）；`DisplayBoxBlock/FillBoxBlock` 也忽略 `disp_wait_done()` 的超时（C25）。

目标：在**不改 llapi 客态契约**的前提下，把显示层做成自防御边界——非法矩形/字符串直接丢弃并计入既有 `g_disp_drop_cnt`；合法请求的字体索引、缓冲区尺寸、等待超时全部有明确语义；面板等待超时通过既有 `g_lcd_wait_to_cnt`（Disp Stats 的 `LCDWaitTO`）可观察，传输语义与旧行为一致（不新增中止路径）。

## 2. 修改清单

### 2.1 `OSLoader/drivers/display/display_up.c`（+139/−44）

| 位置（改后行号） | 修改 | 语义 |
|---|---|---|
| :86-88 | 新增 `DISP_PANEL_MAX_X 255u`、`DISP_PANEL_MAX_Y 128u`、`DISP_MAX_PUT_STR_CHARS 32u` | 面板逻辑坐标上界（物理行 8..136，逻辑 y 0..128）与字符串上限单一来源 |
| :90-93 | `disp_rect_in_panel(x0,y0,x1,y1)` | `x0<=x1 && y0<=y1 && x1<=255 && y1<=128`，所有入口统一校验 |
| :95-102 | `disp_glyph_index(c,&idx)` | 仅 `0x20..0x7E` 映射到 `Ascii1608`（96 字形）；控制字符不再参与 `c-0x20` 下溢计算 |
| :123-125 | `DisplayReadAreaInternal` 入口先做矩形校验 | 越界请求在 32 位乘积运算前返回 false；保留原有 4096 上限检查（:126） |
| :167-170 | `DisplayFlushArea` 入口做矩形校验 | 非法矩形 `g_disp_drop_cnt++` 并返回 false（丢弃，不做静默裁剪） |
| :228-256 | `DisplayPutStr` 重写入口 | 判 `s==NULL`、`x/y` 面板内、`fontSize!=0`；`max_chars=(256-x)/8` 且封顶 32；`len` 截断后 `malloc(len+1)`+`memcpy`+`str[len]=0`，双分配判空 |
| :331-333 / :375-377 | `DisplayBoxBlock`/`DisplayFillBoxBlock` 检查 `disp_wait_done()` | 超时打印 `Display: box wait timeout`（不改变同步语义，超时已计数 `g_disp_wait_to_cnt`） |
| :445-456 | `innerDispHLine` 用矩形 helper + `malloc` 判空 | 越界/反向线段丢弃；分配失败不 memset |
| :459-470 | `innerDispVLine` 用矩形 helper + `malloc` 判空 | 补上原缺失的 `y1<y0` 早退（原 `len=y1-y0+1` 下溢为巨大值） |
| :549-582 | `DISPOPA_PUT_CHAR` 处理重写 | `parNum!=6` 先释放 `pars`；`fontSize` 限 1..16；矩形与字形校验；字模按 **stride 16** 取 `&Ascii1608[16u*n]`；`malloc(8*fontSize)` 判空；所有路径释放 `pars` |
| :585-648 | `DISPOPA_PUT_STR` 处理重写 | `pars`/`s` 判空；`fontSize` 限 1..16；`x/y` 与 `y+fontSize-1` 面板校验；`max_chars` 封顶 32；非法字形替换为空格（index 0）；按行步长 `fontWidth*str_len*row + n*fontWidth + col` 填充；flush 矩形为 `x..x+8*str_len-1, y..y+fontSize-1` |
| :765-769 | `switch` default 分支释放 `curOpa.pars` | 未知 op 不再泄漏队列参数块 |

### 2.2 `OSLoader/drivers/display/stmp_lcdif.c`（+28/−19）

| 位置 | 修改 | 语义 |
|---|---|---|
| :187-195 | 新增 `LCDIF_WaitTrue(bool (*f)(), TickType_t timeout)` | 调 `driverWaitTrueF` 并 `(void)` 掉返回值：超时经既有 `g_lcd_wait_to_cnt` 暴露，**不在传输中 abort**（旧代码同样继续写；模拟器虚拟 LCDIF 每次访问都报超时，基线 `LCDWaitTO>5000`，此处 abort 会中断全部面板输出） |
| :208-209、:226-227（WriteCMD）；:245-246、:261-262（WriteDAT）；:280-281、:301-302（ReadDAT） | 12 处等待改为 `LCDIF_WaitTrue(...)` 普通调用 | 删除原 `(void)driverWaitTrueF` 的静默忽略与注释死代码，超时计数依旧由 OP-032 的 `driverWaitTrueF` 完成 |
| :469-471 | `portDispReadBackVRAM` 增加面板上界 | `xend > SCREEN_WIDTH-1 || yend > SCREEN_END_Y` 直接返回，避免 `lineBuffer` 读/拷越界 |
| :499-501 | `portDispFlushAreaBuf` 守卫收紧 | 原 4 条件（`x_start>SCREEN_WIDTH+1` 等）过宽，改为同一 `xend > SCREEN_WIDTH-1 || yend > SCREEN_END_Y`，与显示层逻辑边界一致（x≤255、y≤128） |

### 2.3 `OSLoader/HAL/board_up.c`（+6/−10）

| 位置 | 修改 | 语义 |
|---|---|---|
| :22-35 | `driverWaitTrueF` 改为**时间预算**语义 | `start=portBoardGetTime_us()`；每轮先查条件，超时判据 `timeout!=portMAX_DELAY && (now-start)>=timeout`，超时 `g_lcd_wait_to_cnt++` 返回 false，否则 `portDelayus(1)`；true/false 语义与 `portMAX_DELAY` 无限等待保持不变 |
| :40-53 | `driverWaitFalseF` 同上 | 原 `timeout--` 循环计数口径（≈µs 但依赖循环开销）改为真实时间口径，超时预算与调用点传入的 1000/10000 一致 |

### 2.4 明确不做

- 不改 `llapi.c` 的 SWI 参数解析与客态契约：坐标校验在显示层统一完成，客态传入非法矩形只会得到丢弃（`DisplayFlushArea` 返回 false 已被 llapi 忽略为既有行为）。
- 不新增面板输出中止路径、不重写 LCDIF 时序/通道逻辑。
- 不裁剪合法请求：合法但超宽的字符串按面板/32 字符截断（见 §5）。

## 3. 证据

### 3.1 宿主 A/B（`out/op015/host`，真实 `display_up.c` + RTOS/port stub，x86 32 位）

- 方法：`prep.py` 用 `git show HEAD:...display_up.c` 取旧版、工作区取新版；`zig cc -O1 -target x86-windows-gnu` 编译真实源码 + stub（队列/通知/malloc 可失败注入、`portDisp*` 记录矩形与越界判定），17 个用例逐进程跑 `DisplayTask`。
- **新版 17/17 PASS**：`putstr_null` 返回 false；`putstr_long` 截断 32 字符、flush 矩形 `0,0-255,15`；`putstr_x250` 不入队；`putstr_malloc_fail` 返回 false 无泄漏；`hline_oob`/`vline_rev`/`putchar_ctrl` 丢弃；`putchar_malloc_fail` 丢弃；`putstr_ctrl` 空格替代、flush `0,0-15,15`；`flush_oob` 返回 false；`readarea_wrap`（`x_end=0xFFFFFFFF`）返回 false；`boxblock_timeout` flush 4 且 `g_disp_wait_to_cnt>=1`；`fillbox_tall`（`y1=1000`）仅 129 行 flush、越界 0。
- **旧版对照**：3 例访问违例崩溃（`putstr_null`、`vline_rev`、`putchar_malloc_fail`，rc=`0xC0000005`）；7 例行为违规（`putstr_long` flush 到 x=2399、`putstr_x250` 分配 2 释放 0、`hline_oob`/`putchar_ctrl` 越界 flush、`flush_oob`/`readarea_wrap` 返回 true、`fillbox_tall` 872 次越界 flush）；其余 7 例旧版同样 PASS（合法路径行为未变）。

### 3.2 clean SDE 构建 A/B（`SOURCE_DATE_EPOCH=1700000000`）

| 产物 | 改前（OP-019 `baaf62f`） | 改后 | 结论 |
|---|---|---|---|
| `build/System/ExistOS.sys` | 4,657,856 B / `303c67bc…` | 4,657,856 B / `303c67bc992d0ae603a1318492277c544de2aa4f4e3bbaa5458e515df2520574` | **逐字节不变**（只改 OSLoader，符合预期） |
| `build/OSLoader/rom.bin` | 96,600 B / `f1962a50…` | **96,852 B** / `a44b9109aa925a1487851f28b2d66f694d53c1440f213ae080e7d97969e3bb75` | +252 B |
| `build/OSLoader/rom.elf` | 94,484 / 2,116 / 387,520 / 484,120 | **94,736 / 2,116 / 387,268 / 484,120** | text +252，data/bss 不变 |
| `build/OSLoader/OSLoader.sb` | 96,832 B | 97,088 B | 由 rom.bin 打包派生，不逐字节比较（构建时信息） |
| 编译告警 | 9 warning / 0 error | 9 warning / 0 error | 无新增 |

`git diff --stat`：3 files changed，**+173/−73**（`display_up.c` +139/−44、`stmp_lcdif.c` +28/−19、`board_up.c` +6/−10）。

### 3.3 EMU 门禁

- **EMU-02 `op015-final2` PASS**（`verification/emugii_gate.py --skip-build --tag op015-final2 --seconds 90`）：serial_lines=**484**、Booting 2 / SystemBooting 1 / STATUS 6 / VMEnable 1，panic/timeout/psense/noSystem/interrupted 全 0；注入 `sys` sha `303c67bc…`、image sha `73df9fcd…`（与 OP-019 基线一致）。
- **EMU-03 `op015-golden3` PASS**（`verification/emu03_visual.py --tag op015-golden3 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600`）：serial_lines=**1297**、shots=2、actions=1、distinct_frames=1，desktop2 两帧 t=200/t=230 match ratio 均为 **0.0000（changed=0/116,289）**，markers 全 0。
- 首次 EMU-02 曾以「超时即中止传输」版本运行并 FAIL：serial_lines=3292、4 个启动 marker 全 0、尾部大量 `LCDIF wait timeout`。对照基线（OP-019 `op019-final1` 484 行 PASS、Disp Stats `LCDWaitTO:14/2400/5332`）确认模拟器虚拟面板访问本就频繁超时，中止路径会切断全部面板输出 ⇒ 改为 count-and-continue，重跑 PASS（§2.2）。

### 3.4 工程门禁

- `Script/check_encoding.py`：`encoding gate: OK (351 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)`。
- `git diff --check`：OK。
- 宿主 A/B 日志与脚本：仓库外 `out/op015/`（`host/logs/`、`logs/sde-build.log`、`logs/emu0*.log`）。

## 4. 复现命令

```bash
# 宿主 A/B（旧版/新版各 17 用例）
bash out/op015/host/build.sh

# clean SDE 构建
bash out/op015/sde_build.sh

# EMU 双门禁（构建产物就位后）
python verification/emugii_gate.py --skip-build --tag op015-final2 --seconds 90
python verification/emu03_visual.py --tag op015-golden3 --seconds 250 \
  --schedule "f2@142,200,230" --golden-set desktop2 \
  --diff-crop "22,190,553,409" --key-hold-ms 600
```

## 5. 风险与副作用

1. **丢弃而非裁剪**：非法矩形现在被丢弃（`g_disp_drop_cnt++`），调用方若曾依赖底层越界但不崩溃，会失去像素。仓库内合法调用路径（`start.c:858` 的 `DisplayReadArea(0,y,255,y+2,…)`、UI 的 PutStr/Box、KhiCAS flush）均在面板内，EMU-03 两帧 0.0000 证明正常路径无像素变化。
2. **字符串截断**：`DisplayPutStr` 截断到面板剩余宽度与 32 字符；UI 文本均短于该上限。超长字符串此前会越界堆写，现为确定性截断。
3. **控制字符行为**：`PUT_CHAR` 丢弃、`PUT_STR` 以空格（`Ascii1608[0]`）替代。此前二者都会越界读字模表，新行为是确定性降级。
4. **`fontSize` 上限 16**：大于 16 的请求被丢弃（此前可越界分配/读字模）。现有调用点只用 8/12/16。
5. **面板等待超时不再中止**：与旧行为一致（旧代码忽略返回值继续写），仅把超时显式暴露到 `LCDWaitTO`；真正卡死的 DMA 仍会像以前一样继续写（不新增阻塞，也不新增中止）。
6. **等待改为时间预算**：`driverWait*F` 在 `portMAX_DELAY` 下仍无限等待；`portBoardGetTime_us()` 的 uint32 回绕经无符号减法正确处理。`portDelayus(1)` 实际粒度大于 1 µs，超时预算偏保守（最多多等若干 µs），不影响正确性。
7. **尺寸与性能**：`rom.bin` +252 B（代码检查）；新增分支在显示任务/驱动路径，单次操作新增数十条指令，未做性能宣称；无新增静态 RAM（缓冲区仍为栈上局部/堆分配并释放）。
8. **可维护性**：面板边界集中为 `DISP_PANEL_MAX_X/Y` 与 `disp_rect_in_panel`；`innerDispPoint` 仍是注释死代码（未在本 OP 删除，避免扩大 diff）。

## 6. 真机验证

本 OP 只改变越界/失败路径与超时观测，正常启动、桌面渲染、客态 VRAM 刷新路径的坐标均合法，EMU-02/EMU-03 双门禁 PASS。**无新增真机必测项**（`09-device-pending.md` 必须真机计数保持 32）；真机复测时建议顺带观察 `Disp Stats` 的 `LCDWaitTO` 与 `Drops` 是否仍为 0（合法路径应无丢弃）。

## 7. 回滚

```bash
git revert a9323c1   # 固件改动（3 文件 +173/−73）
```

本 OP 无构建系统/脚本改动，回滚后 `rom.bin` 应恢复为 `f1962a50…/96,600 B`。

## 8. 实施记录

- 分支 `opt/op-015-display` 自 `baaf62f` 切出；固件提交 `a9323c1`（`display: harden display layer bounds and panel-wait semantics (OP-015)`）；docs 提交之后落在 `build-125-opt`，目标 109 commits ahead `af62335`。
- 实施顺序：补丁脚本（`out/op015/patch_op015.py` + snippet 结构化 splice，保留 CRLF）→ 宿主 A/B 17 用例（旧崩溃/违规复现）→ clean SDE 构建 → EMU-02 首跑 FAIL 分析（abort → count-and-continue）→ clean 重建 → EMU-02/EMU-03 双 PASS → docs。
- 关键教训：`emu03_visual.py` 不支持 `--skip-build`；250 s 门禁必须后台运行（前台 `run_code` 120 s 上限）；`ops_read_files` 带小 `limit` 后写回会截断文件，改文件须整读或用 `edit`/整写。
