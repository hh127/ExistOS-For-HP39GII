# OP-036：KhiCAS 内存收敛（1bpp 路径不再常驻 32,512 B 8bpp 虚屏；栈语义澄清）

- 分支：`opt/op-036-khicas`（从 `27ecbe8` = OP-015 合并点切出）
- 固件 commit：`d161d62` "khicas: reclaim the 8bpp virtual screen in the 1bpp path (OP-036)"（2 文件 **+65/−20**）
- 文档 commit：本文件（hash 见 `git log -1 -- audit/03-design-OP-036.md`）
- 风险级别：低-中（1bpp 绘制输出逐字节不变；8bpp 图形路径由「启动即分配」改为「首次使用惰性分配」）
- 基线：`build-125-opt` @ `27ecbe8`；本项为单点单提交，固件改动只涉及 `System/applications/user/khicas/kcasporing_gl.c` 与 `System/third_party/freertos/include/SysConf.h`，未触碰 `Libs/`、未改 UI 行为。
- 证据目录（仓外、不提交）：`D:/github/HP39GLL/out/op036/`（侦察表 `evidence-OP-036.md`、构建日志、EMU 结果、临时探针脚本、截图）。

## 1. 问题定义

### 1.1 1bpp 构建里仍无条件提交 32,512 B 的 8bpp 虚屏

`System/applications/user/khicas/kcasporing_gl.c` 是 KhiCAS 的显示胶水层。本构建里
`int khicas_1bpp = 1;` 是唯一且无写入者的定义（`kcasporing_gl.c:59`），8bpp 读/写分支
因此不参与正常路径；但 `vGL_Initialize()` 仍无条件分配整屏 8bpp 缓冲
（改前旧行号：`kcasporing_gl.c:527-528`）：

```
  if (!virtual_screen)
    virtual_screen = pvPortMalloc(VIR_LCD_PIX_H * VIR_LCD_PIX_W);   /* 127*256 = 32,512 B */
```

`VIR_LCD_PIX_W=256` / `VIR_LCD_PIX_H=127`（`kcasporing_gl.h:4-5`）=> 每次进入 KhiCAS
从 guest 堆提交 **32,512 B**，进程退出时不释放（KhiCAS 单实例、复用该指针），
对 276 页逻辑 RAM 的 guest 是长期占用。目标：**直接回收该 32,512 B 堆**（`audit/02-summary.md:160`）。

### 1.2 修正审计里的「闲置」表述：它改前不是完全闲置

`audit/02-summary.md:160` 与 `audit/03-design-OP-032.md` §1.3 记为「32.5 KB 闲置虚屏」。
核对 HEAD `27ecbe8` 源码：1bpp flush 对「脏行连续段 >= 4 行」的段，先把该段逐行展开
（1bpp→8bpp）写入 `virtual_screen + r*W`，再用**一次** `ll_disp_put_area` 提交整段
（旧 :147-151）。也就是说改前它是 1bpp flush 的**行带暂存区**，并非完全闲置。
本项因此不能简单「删除分配」：必须换一个小暂存区，否则退化为逐行 SWI，回退 OP-032 的
KhiCAS 行合并收益（OP-032 §1.3 记录改前 127 SWI/帧）。

### 1.3 栈 96 KB 语义不清

`SysConf.h:37`（改前）`#define KhiCAS_STACK_SIZE (24 * 1024) //(Store in HEAP by malloc();)`
的注释容易被读成「字节」，而 `main.c:197` 的
`xTaskCreate(khicasTask, "KhiCAS", KhiCAS_STACK_SIZE, …)` 的 `usStackDepth` 单位是
`StackType_t` **字**（ARM926 上 4 B）=> 实际提交 **24*1024*4 = 98,304 B**（≈96 KiB）堆。
同时 `FreeRTOSConfig.h:74` `configCHECK_FOR_STACK_OVERFLOW 0`、`:116`
`INCLUDE_uxTaskGetStackHighWaterMark 0`，默认构建**没有**可信高水位来源。

### 1.4 一个必须考虑的反例：8bpp 路径不是纯死代码

预编译库 `Libs/libkcasgui.libcpp` 的 `xcas::Graph2d::ui()`（`kdisplay.o`，段
`.text._ZN4xcas7Graph2d2uiEv`）在进入图形 UI 前**临时把 `khicas_1bpp` 置 0**、调用
`xcas::Graph2d::in_ui()`、再恢复原值（反汇编：`R_ARM_ABS32 khicas_1bpp` 的
`ldr/str [r4,#0]` 保存-置 0-恢复；`kadd.o` 仅只读）。该窗口内的 `Bdisp_*` 调用全部经
`kcasporing_gl.c` 的 `vGL_*` 落盘（`khicas_stub.cpp:477-520`），`os_fill_rect` 也走
`Bdisp_AreaFillVRAM`（`Libs/libcas.libcpp` `k_cppsdk.o`）。**若只做「1bpp 时不分配」，
一旦用户进入 KhiCAS 的 Graph2d 界面就会 NULL 解引用。** 因此方案必须是
「默认不分配 + 该瞬态路径首次使用时惰性分配」，这也与任务书允许的
"virtual_screen lazy-allocated or skipped when khicas_1bpp" 一致。

### 1.5 1bpp 读路径现状（任务要求核实项）

1bpp 读路径**本来就**读 `screen_1bpp`：`vGL_GetPoint:256-259` 返回
`(screen_1bpp[pos] & shift) ? 0xff : 0`（`pos=(x+W*y)>>3`, `shift=1<<(x&7)`）；
flush 的读侧 `vGL_expand_row:106` 读 `screen_1bpp + (W/8)*r`；`vGL_reverseArea:440-445`
异或 `screen_1bpp[pos]`。全文件 `virtual_screen` 的 1bpp 可达点只有 flush 暂存一处
（§2.2 表），因此本项**不需要也不应该改读路径**，只需把写/分配侧改为不常驻，并保留
读路径证据（详表见仓外 `out/op036/evidence-OP-036.md` 表 A/B/C）。

## 2. 修改（2 文件 +65/−20）

### 2.1 修改清单（最终行号）

| 文件:行 | 改前 | 改后 |
|---|---|---|
| `kcasporing_gl.c:27-33` | （无） | 新增 `VGL_BAND_ROWS (4)` + `static char vgl_band[4 * VIR_LCD_PIX_W];`（1,024 B .bss），注释说明 1bpp flush 只需 4 行暂存 |
| `kcasporing_gl.c:122-134` | （无） | 新增 `static char *vGL_vscreen(void)`：首次调用 `pvPortMalloc(127*256)`，失败打印原错误串 `"Failed to alloca virtual screen memory!\n"` 并返回 NULL |
| `kcasporing_gl.c:169-180` | `if ((e-s+1) >= 4 && virtual_screen) { 展开整段到 virtual_screen; 一次 put_area(整段) }` | 同一「>=4 行连续段」判定保留，但按 4 行分带：`for (band_start=s; band_start<=e; band_start=band_end+1) { band_end=min(band_start+3,e); 展开 band 到 vgl_band; ll_disp_put_area(vgl_band, 0, band_start, W-1, band_end); }` |
| `kcasporing_gl.c:181-187` | `char tab[W]; 逐行 put_area`（<4 行段） | 不变（栈上 256 B，仍逐行） |
| `kcasporing_gl.c:212-213` | `ll_disp_put_area(virtual_screen, …)`（8bpp flush） | `if (virtual_screen) ll_disp_put_area(virtual_screen, …)`（NULL 安全） |
| `kcasporing_gl.c:231-233` | `virtual_screen[x + y*W] = c;`（8bpp set_pixel） | `char *vs = vGL_vscreen(); if (vs) vs[x + y*W] = c;` |
| `kcasporing_gl.c:262-263` | `return virtual_screen[x + y*W];`（8bpp GetPoint） | `char *vs = vGL_vscreen(); return vs ? vs[x + y*W] : 0;` |
| `kcasporing_gl.c:451-455` | 8bpp `reverseArea` 直接解引用 | `char *vs = vGL_vscreen(); if (vs) { 异或循环 }` |
| `kcasporing_gl.c:566-575` | 无条件分配 8bpp 虚屏 + 只在 `!khicas_1bpp` 时清零 | `if (!khicas_1bpp) { if (!vGL_vscreen()) { vPortFree(screen_1bpp); return -1; } memset(virtual_screen, …); }`——分配/清零/OOM 回滚整体移入 `!khicas_1bpp`，回滚文案与结构不变 |
| `SysConf.h:37-42` | `#define KhiCAS_STACK_SIZE (24*1024) //(Store in HEAP by malloc();)` | 5 行注释明确「单位是 `StackType_t` 字（4 B），24K 字 = 98,304 B 堆；在高水位可信前保持 24K 字不缩」，宏值不变（附 `/* StackType_t words, not bytes */`） |

未改：`kcasporing_gl.h`、`khicas_stub.cpp`、`test.cpp`、FreeRTOS 内核、`Libs/`、
任何链接脚本/构建脚本。

### 2.2 语义：谁在什么时候分配/读哪个 buffer

| 路径 | 触发条件 | 缓冲 | 说明 |
|---|---|---|---|
| 1bpp 写（文本/控制台） | `khicas_1bpp==1`（常态） | `screen_1bpp`（硬编码 guest RAM 0x02000000，`kcasporing_gl.c:35`） | 位图 + `vGL_mark_row`，无堆参与 |
| 1bpp 读 | 同上 | `screen_1bpp` | `vGL_GetPoint:256-259`，行展开 `vGL_expand_row:106` |
| 1bpp flush | 脏行段 `>=4` | **`vgl_band`（1,024 B .bss）** | 每 4 行一个 SWI；段 `<4` 仍用栈 `tab[256]` 逐行 |
| 8bpp 瞬态窗口（Graph2d::ui） | `khicas_1bpp==0`（仅库内临时置 0） | `virtual_screen`（**首次使用时** `vGL_vscreen()` 分配 32,512 B） | 进入该窗口才付 32,512 B；退出后指针保留（再次进入复用，不重复分配） |
| 8bpp 启动初始化 | `khicas_1bpp==0` 的构建（本构建永不） | `virtual_screen` | `vGL_Initialize` 内 `if (!khicas_1bpp)` 保留原语义 |

### 2.3 为什么 band 取 4 行（收益/开销取舍）

净堆回收 = 32,512 − band 字节（band 进 .bss，抬高 `__HEAP_START`）。整帧 127 行全脏时
的 SWI 次数 = `ceil(127/band_rows)`；旧代码整帧 1 次（32,512 B 缓冲）。

| band 行数 | .bss 增量 | 净堆回收 | 整帧全脏 SWI | 备注 |
|---|---:|---:|---:|---|
| 2 | 512 B | 32,000 B | 64 | 回收最多，SWI 偏多 |
| **4（采用）** | **1,024 B** | **31,488 B** | **32** | 与旧「>=4 行才合并」阈值对齐：4~8 行段 1~2 个 SWI |
| 8 | 2,048 B | 30,464 B | 16 | |
| 16 | 4,096 B | 28,416 B | 8 | |
| 127（旧行为） | 32,512 B（堆） | 0 | 1 | 即改前 |

采用 4 行：以 1,024 B .bss 换回 31,488 B（96.9%）guest 堆，同时保留 OP-032 的行合并
语义（长段不再是逐行 SWI）；整帧全脏从 1 次变 32 次 SWI，但每次载荷仅 1,024 B、总拷贝
字节不变，相对 300 ms 的 `vGL_flushTask` 轮询（`kcasporing_gl.c:441-464`）开销可忽略 [估]。
若后续显示统计证明 SWI 开销敏感，可只调 `VGL_BAND_ROWS`（8/16 行）而不改结构。

### 2.4 栈：只澄清语义，不缩值

`KhiCAS_STACK_SIZE` 保持 `24*1024` 字（98,304 B）。理由：临时探针测得 KhiCAS 1.6 横幅/
控制台空闲路径峰值仅 763 字（3,052 B，占 3.1%），但**只覆盖文本空闲路径**，未覆盖
CAS 运算/绘图/大对象栈消耗；在 `configCHECK_FOR_STACK_OVERFLOW==0` 的现状下没有全路径
可信高水位，按任务约束不缩值，仅把「字 vs 字节」写清（§3.5 数据）。

## 3. 证据（本会话实测）

### 3.1 clean build A/B

同一容器、同一工具链（`arm-none-eabi-gcc 10.3`，Ninja 生成器，`SOURCE_DATE_EPOCH=1700000000`，
`ninja -t clean` 后全量重建；环境偏差见 §4.1）：

| 指标 | 基线 `27ecbe8` | 本项 `d161d62` | 差 |
|---|---:|---:|---:|
| `build/System/ExistOS.sys` | 4,657,824 B | 4,657,912 B | +88 B |
| sys sha256 | `3b4e4bad…5213edd` | `3c328c08…e50c596` | 变化 |
| `build/OSLoader/rom.bin` | 96,820 B | 96,820 B | 0 |
| rom sha256 | `07f694b1…058240` | `07f694b1…058240` | **字节一致** |
| `sys.elf` text / data / bss / dec | 4,653,283 / 4,532 / 27,856 / 4,685,671 | 4,653,371 / 4,532 / 28,880 / 4,686,783 | +88 / 0 / **+1,024** / +1,112 |
| `rom.elf` text / data / bss / dec | 94,704 / 2,116 / 387,300 / 484,120 | 同左 | 0 |
| 编译 warning / error | 9 / 0 | 9 / 0 | 无新增 |

sys 只增 88 B text（惰性分配 helper + 4 行带循环），.bss 恰好 +1,024 B（band），
rom 字节不变（loader 未受影响）。构建日志：`out/op036/build-base.log`、`build-final2.log`、
`build-restore-final.log`。

### 3.2 内存布局（`nm` / `__HEAP_START`）

| 符号（本项） | 地址 | 说明 |
|---|---|---|
| `screen_1bpp` | `0x020045d8` | .data（硬编码指针本身） |
| `virtual_screen` | `0x0200aaa4` | .bss，4 B（指针） |
| `vgl_band` | `0x0200aaa8` | local .bss，`0x400` = 1,024 B（新 band） |
| `_ebss` | `0x0200b0e0` | .bss 结束 |
| `__HEAP_START` | **`0x0200c0e0`** | 基线为 `0x0200bce0`，+0x400 = +1,024 B |

=> **净 guest 堆容量回收 = 32,512 − 1,024 = 31,488 B**（以链接图为准）。

### 3.3 EMU-02 门禁（qemu 10.1.5；`verification/emugii_gate.py --skip-build`）

| tag | 代码状态 | 结果 |
|---|---|---|
| `op036-base1` | 基线 `27ecbe8` | PASS：serial_lines=115，Booting=2，SystemBooting=1，STATUS=1，VMEnable=1，panic/timeout/psense/noSystem/interrupted=0 |
| `op036-final1` | v1（只做 band，未惰性分配） | PASS：serial_lines=195，STATUS=2 |
| `op036-final2` | 最终 v2（工作树未提交，dirty=True） | PASS：serial_lines=463，STATUS=6，image sha `36faac9b…`，注入 sys sha `3c328c08…` |
| **`op036-final3`** | **`d161d62` 干净树（dirty=False）** | **PASS：serial_lines=464，Booting=2，SystemBooting=1，STATUS=6，VMEnable=1，panic/timeout/psense/noSystem/interrupted=0，image sha `36faac9b…`，sys sha `3c328c08…`，90 s** |

final3 结果 `out/emu02/runs/op036-final3/result.json`（`git_dirty=false`、`rom_present=true`）。
EMU-03 golden 由 Lead 在合并后统一重采，本项不单独更新 golden（`audit/09-device-pending.md` E-03）。

### 3.4 功能证据：KhiCAS 启动与 1bpp 渲染逐字节不变

EMU 里用「F2 格式化 → Enter 启动 KhiCAS」路径（配方见 §4.3）在最终构建上跑通：
串口出现 `KhiCAS STACK ADDR:02030b30`、`StrToName:session.xw->/xcas/session.xw`、
`f_open:[/xcas/session]…` 等（tag `op036-final-khicas2`，serial 570 行），画面为 KhiCAS 1.6
横幅。关键对照：

| 画面 | 构建 | PNG sha256 |
|---|---|---|
| 桌面（格式化后） | v1 `c7b20edb` | `e87a4575…`（`out/op036/shots/emu03-desktop-formatted.png`） |
| KhiCAS 1.6 横幅 | v1 `c7b20edb` | `38bb176c…` |
| KhiCAS 1.6 横幅 | **最终 v2 `3c328c08`** | **`38bb176c…`（逐字节一致）** |
| KhiCAS 1.6 横幅 | 探针构建 `bad609df` | `38bb176c…`（逐字节一致） |

即 1bpp 渲染链在三次不同构建下输出**完全相同**的帧，说明 band 化 flush 未改变画面；
同时 KhiCAS 能正常启动、打开 `/xcas/session`。

### 3.5 TEMP 探针 A/B（探针代码不提交；脚本在 `out/op036/`）

为回答「省了多少堆」「惰性分配是否真工作」「栈高水位」，用**临时**构建注入探针
（`INCLUDE_uxTaskGetStackHighWaterMark=1`；`vGL_Initialize` 进出打印
`mallinfo().uordblks/arena`、`_sbrk(0)`、`virtual_screen`；一次 8bpp 瞬态模拟；
控制台任务周期打印 HWM），跑 EMU 后全部回退。

**(a) KhiCAS 启动时 `vGL_Initialize` 内的堆增量**

| 指标 | 改前 `27ecbe8`+探针 | 改后 `d161d62`+探针 |
|---|---:|---:|
| `uordblks` 进入 → 退出 | 118,592 → 158,640 | 118,792 → 126,320 |
| **函数内堆分配** | **+40,048 B** | **+7,528 B** |
| `_sbrk(0)` 进入 → 退出 | 33,759,232 → 33,792,000（**+32,768 B**） | 33,759,232 → 33,759,232（**0**） |
| `virtual_screen` 退出值 | 33,753,904（非 NULL） | 0（NULL） |

=> 分配差 32,520 B（newlib 记账 vs 名义 32,512 B）；sbrk 断点不再移动。

**(b) 8bpp 瞬态窗口惰性分配（改后）**

`OP036_8BPP before vs=0 uordblks=131,392` → 置 `khicas_1bpp=0`、
`vGL_SetPoint(1,1,0x55)` → `vGL_GetPoint(1,1)=85`（0x55，读回经 `virtual_screen`）、
`vs=33,755,144` 非 NULL、`uordblks=163,912`（+32,520）；再 `vGL_setArea` 清零后读回 0；
恢复 `khicas_1bpp=1` 全屏刷新正常，**无 panic**。

**(c) 栈高水位（同样本）**：`uxTaskGetStackHighWaterMark(xTaskGetHandle("KhiCAS"))`
= **23,813 字空闲** / 24,576 字 => 峰值 **763 字 = 3,052 B（3.1%）**，多次采样稳定。
仅覆盖横幅/空闲文本路径，故不缩值（§2.4）；建议后续在真实 CAS 运算后复测再评估缩栈。

### 3.6 为什么没有做 host 桩 A/B（替代证据链）

任务书允许「host A/B 可选」，并指明模板 `out/op019/host`、`out/op015/host` 在本机
**不存在**（Lead 已确认）。自建桩（`pvPortMalloc` 计数 + `ll_disp_put_area` 桩 +
`GetPixel` 断言）能证明的只是「源码行级调用关系」，本项已用更强的三层证据替代：
1. 源码可达性表（`out/op036/evidence-OP-036.md` 表 A/B/C，每处 `file:line` + 1bpp 可达性）；
2. ARM 实构建符号/尺寸（§3.1/3.2：.bss 恰 +1,024 B、`__HEAP_START` +0x400、rom 字节不变）；
3. EMU 真实 FreeRTOS 堆 + 真实显示 SWI 探针（§3.5：真实 `mallinfo/_sbrk` 与真实
   `ll_disp_put_area`）。
桩无法覆盖真实 heap/SWI，因此不再重复造桩；本项按「host A/B 未做，以源码+ARM 构建+EMU
探针替代」记录。

### 3.7 8bpp 路径不是死代码的二进制证据

`Libs/libkcasgui.libcpp`（未改动，只反汇编读取）：
- `kdisplay.o` 的 `xcas::Graph2d::ui()`：`ldr r4,[pc,#40]`（字面量含 `R_ARM_ABS32 khicas_1bpp`）
  → `ldr r5,[r4,#0]`（保存）→ `str r0,[r4,#0]`（r0=0，置 0）→ `bl xcas::Graph2d::in_ui()`
  → `str r5,[r4,#0]`（恢复）；
- `kadd.o` 只有两处只读引用。
=> 该瞬态窗口真实存在，惰性分配是正确性要求，不是保险。

## 4. 复现命令

### 4.1 构建（含环境偏差：本容器无 `make`，用 Ninja + 链接脚本搜索路径）

```bash
export PATH=/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:/d/tools/existos-dev/pyninja/bin:$PATH
cd /d/github/HP39GLL/wt/op036
# 配置（仅本容器需要 -L 修正 INCLUDE ../../fonts/fonts_hzk16s.ld 的相对路径；
#   Script/sys_ld.script:67 的 INCLUDE 相对链接 CWD 解析，Ninja 从 build/ 链接）
cmake -G Ninja -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=D:/github/HP39GLL/wt/op036/toolchain.cmake \
  -DCMAKE_EXE_LINKER_FLAGS=-LD:/github/HP39GLL/wt/op036/build/System
cd build && ninja -t clean && SOURCE_DATE_EPOCH=1700000000 ninja
sha256sum System/ExistOS.sys OSLoader/rom.bin   # 期望 3c328c08…e50c596 / 07f694b1…058240
```

偏差说明：`audit/00-baseline.md:69-73` ENV-04 记录本机无 `make`，标准 Unix Makefiles
路径不可用；该 `-DCMAKE_EXE_LINKER_FLAGS` 只加链接器搜索路径，**不改仓库任何文件**，
生成物与 Makefiles 路径一致（两次 clean build 得到同一 sys sha）。

### 4.2 EMU-02 全链路冒烟

```bash
cd /d/github/HP39GLL/wt/op036
EXISTOS_VERIFY_OUT=/d/github/HP39GLL/out/emu02/runs \
  C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe \
  verification/emugii_gate.py --skip-build --tag op036-final3 --seconds 90
# 期望 verdict=PASS, git_dirty=false, STATUS>=1, panic/timeout/psense/noSystem/interrupted=0
```

### 4.3 EMU-03 KhiCAS 截图（仓外工具 `out/op036/emu03p.py`，一次性格式化后可复用）

```bash
# ① 首次：格式化（--persist 把写入落盘，得到可复用镜像；约 5 分钟）
python out/op036/emu03p.py --repo /d/github/HP39GLL/wt/op036 --tag op036-fmt1 \
  --out-root out/op036/emu03 --persist \
  --sys build/System/ExistOS.sys --rom build/OSLoader/rom.bin \
  --schedule "40,80,f2@85,shot@190,ret@265,shot@275" --seconds 310
# ② 之后：直接从格式化镜像启动，Enter 进 KhiCAS 并截图（约 2 分钟）
python out/op036/emu03p.py --repo /d/github/HP39GLL/wt/op036 --tag op036-khicas \
  --out-root out/op036/emu03 --base-image out/op036/emu03/op036-fmt1/flash-injected.bin \
  --sys build/System/ExistOS.sys --rom build/OSLoader/rom.bin \
  --schedule "60,ret@75,shot@95,shot@115" --seconds 130
```

### 4.4 临时探针 A/B（只在 `out/op036/`，**不提交**；复现顺序固定）

```bash
cd /d/github/HP39GLL/wt/op036
git checkout 27ecbe8 -- System/applications/user/khicas/kcasporing_gl.c \
    System/third_party/freertos/include/FreeRTOSConfig.h System/third_party/freertos/include/SysConf.h
PY=C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe
$PY out/op036/edit_op036.py      # 改后源码（脚本幂等性：必须先 checkout 基线）
$PY out/op036/probe_instr.py apply   # HWM=1 + 堆/栈打印（不提交）
$PY out/op036/probe8bpp.py           # 可选：8bpp 瞬态模拟（不提交）
cd build && ninja   # 增量即可
# 用 §4.3 ② 的 emu03p 跑，串口 grep OP036_
# 复现完：git checkout -- <2 文件> && $PY out/op036/edit_op036.py && cd build && ninja -t clean && SOURCE_DATE_EPOCH=1700000000 ninja
```

## 5. 风险与副作用

1. **8bpp 瞬态路径改为惰性分配**：用户进入 KhiCAS Graph2d 界面时才付 32,512 B；若此时
   guest 堆不足，`vGL_vscreen()` 返回 NULL，8bpp 绘制被静默跳过（打印原错误串）。
   改前则是 KhiCAS 启动阶段就分配、失败则整个 KhiCAS 启动失败。行为差异：低内存下
   图形界面可能空白/不刷新，而不是 KhiCAS 起不来。**判定为可接受**（1bpp 主路径不受影响），
   但属于真机低内存场景的观察点（§6）。
2. **SWI 次数上升**：整帧全脏时 1 次 → 32 次（每次 1,024 B）；文本典型 1 行段 1 → 1
   （4 行带内）或 1~4 次（更长段）。总拷贝字节不变，300 ms 刷新周期下开销可忽略[估]；
   若显示统计显示 SWI 敏感，调 `VGL_BAND_ROWS` 即可（§2.3）。
3. **堆碎片**：32,512 B 改为运行中分配，可能因碎片失败；改前是启动早期分配。本项
   NULL 安全，不崩溃；极低内存下见风险 1。
4. **`#if SCALE_ENABLE` 死块**（`kcasporing_gl.c:577-587`）仍假设 `virtual_screen` 已分配；
   当前 `SCALE_ENABLE=0`，若未来开启且 `khicas_1bpp==1` 会 NULL 解引用 —— **改前即存在的
   条件**，本项不处理，仅记录。
5. **`screen_1bpp` 野指针回滚**（C11/OP-020）：`kcasporing_gl.c:559-563` 的
   `pvPortMalloc` 回退永不执行（指针硬编码 0x02000000），`vPortFree(screen_1bpp)` 会释放
   非堆指针；两条在 `khicas_1bpp==1` 下均为死路。本项保持原样，归 OP-020 处理。
6. **栈仍是 98,304 B**：KhiCAS 仍是单任务最大堆客户；本项只澄清语义，未缩值（§2.4）。

## 6. 真机待验（不新增条目，`audit/09-device-pending.md` 仍 32 条）

本项**不新增**真机条目（`| D-` 行数保持 32）。与本项相关的已有条目：D-17（KhiCAS 反复
进出内存压力）、D-18（二次进入）、D-21（SHIFT+ON 退出兜底）、D-23（1bpp 脏位图临界区）、
D-27（KhiCAS 桩缺陷闭环）、D-32（GC 后 KhiCAS 运算抽检）。建议在 D-17/D-27 抽检时顺带
确认：低内存下进入 KhiCAS Graph2d 界面不崩（惰性分配失败路径）、1bpp 文本渲染与改前一致。

## 7. 回滚

```bash
cd /d/github/HP39GLL/wt/op036
git revert --no-edit d161d62        # 单点代码提交，独立可回滚
cd build && ninja -t clean && SOURCE_DATE_EPOCH=1700000000 ninja
sha256sum System/ExistOS.sys OSLoader/rom.bin   # 应回到 3b4e4bad…5213edd / 07f694b1…058240
```

回滚影响：`vGL_Initialize` 恢复无条件分配 32,512 B；flush 回到整段 staging（1 SWI/整段）；
`SysConf.h` 恢复旧注释。不涉及数据/配置迁移，无残留状态。

## 8. 实施记录（2026-12-12）

1. 侦察：全仓仅 `kcasporing_gl.c` 使用 `virtual_screen/screen_1bpp/khicas_1bpp`；建立
   `out/op036/evidence-OP-036.md` 表 A–F（每处 `file:line` + 1bpp 可达性）。
2. 基线门禁：`27ecbe8` clean build（sys 4,657,824 B / rom 96,820 B / warning 9）+
   EMU-02 `op036-base1` PASS。
3. 方案 v1（commit `e81023b`）：band + 条件分配。反汇编 `Libs/libkcasgui.libcpp` 后发现
   `Graph2d::ui()` 会瞬态置 `khicas_1bpp=0`，v1 会在该窗口 NULL 解引用 => 作废。
4. 方案 v2（最终 `d161d62`）：在 v1 基础上增加 `vGL_vscreen()` 惰性分配、所有 8bpp
   读写/flush/reverse 路径 NULL 安全；`SysConf.h` 注释澄清。clean build：sys 4,657,912 B
   （+88 text、+1,024 bss）、rom 字节不变、warning 9/error 0。
5. 门禁/证据：EMU-02 `op036-final1/2/3`（final3 = 干净 `d161d62`，dirty=False，PASS）；
   EMU-03 KhiCAS 启动截图（横幅帧跨 3 个构建 sha 相同）；临时探针 A/B（堆 −32,520 B
   分配差、sbrk 不动、8bpp 惰性分配可用、HWM 763 字）。
6. 探针/脚本全部只存于仓外 `out/op036/`（`edit_op036.py`、`probe_instr.py`、
   `probe8bpp.py`、`emu03p.py`、`make_emu03p.py`），**未进入提交**；提交树
   `git status --porcelain` 为空。
7. 未改 `audit/TASKS.md` / `audit/08-pr-review.md` / `audit/09-device-pending.md`
   （由 Lead 汇总）；未 push、未合入 `build-125-opt`。
8. 复测差异记录：`op036-final2` 为工作树未提交状态（dirty=True），仅作为中间证据；
   正式记录以 `op036-final3`（干净树）为准。
