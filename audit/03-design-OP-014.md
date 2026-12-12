# OP-014：三处慢速 SWI 的 guest 参数校验（SET_CONTEXT / DISPLAY_FLUSH / MEM_PHY_INFO）

- 分支：`opt/op-014-swi-validate`（从 `34b2fb1` 切出）
- 固件 commit：`cbd4c65` "op014: validate guest pointers and rectangles at three slow SWIs"（4 文件 **+96/−3**）
- 文档 commit：本文件（hash 见 `git log -1 -- audit/03-design-OP-014.md`）
- 风险级别：低-中（三处 gate 只在参数非法时 `break`；合法 guest 调用由 ARM 裸机 A/B 与 EMU-02/EMU-03 双门禁证明保持）
- 基线：`34b2fb1`（分支 `opt/op-014-swi-validate` 的父提交）；clean SDE 构建 0 error / 9 warning，System guest 镜像逐字节不变，未触碰 `Libs/`。
- 证据目录（仓外、不提交）：`D:/github/HP39GLL/out/op014/`（`harness/` 宿主 A/B、`build-baseline.log`、`build-clean-final.log`、`emu02.log`、`emu03.log`、`emu03-golden.log`）；EMU 运行产物在 `D:/github/HP39GLL/wt/out/emu02/runs/op-014-emu02` 与 `D:/github/HP39GLL/wt/out/emu03/runs/op-014-emu03-golden`。

> 行号口径：任务描述里给出的 `llapi.c:607-617`（MEM_PHY_INFO）、`:367-381`（SET_CONTEXT）、`:465-476`（DISPLAY_FLUSH）来自更早的快照；本文件全部行号以基线提交 `34b2fb1` 的工作树实测为准（改前：SET_CONTEXT `llapi.c:405-419`、DISPLAY_FLUSH `llapi.c:485-527`、MEM_PHY_INFO `llapi.c:707-718`）。

## 1. 动机（问题定义）

### 1.1 三处慢速 SWI：guest 参数直达 loader

guest 通过 `LL_SWI_*` 陷入 loader。`vectors.c:201-213` 把 guest 寄存器帧填成 `LLAPI_CallInfo_t`：`para0=pRegFram[2]`、`para1=pRegFram[3]`、`para2=pRegFram[4]`、`para3=pRegFram[5]`、`sp=pRegFram[15]`、`pRet=&pRegFram[2]`。这些值全部由 guest 控制；loader 侧的 `LLAPI_Task_thumb_entry()`（`llapi.c:321-333`）在 `switch` 里逐个处理。也就是说，**SWI 的参数是跨特权边界的数据**，每一项都必须在 loader 侧当作不可信输入校验。

本项处理三个把 guest 参数直接交给 loader 内部机制的慢速 SWI：

| SWI | 改前位置（`34b2fb1`） | 参数用途 | 缺什么 |
| --- | --- | --- | --- |
| `LL_SWI_SET_CONTEXT` | `llapi.c:405-419` | `para0` = 68 B 寄存器帧源地址 | 无任何校验 |
| `LL_SWI_DISPLAY_FLUSH` | `llapi.c:485-527` | `para0` = 像素缓冲，`para1..3` + `sp[0]` = 矩形 | 只校验缓冲首字节；矩形与缓冲长度未校验 |
| `LL_SWI_MEM_PHY_INFO` | `llapi.c:707-718` | `para0`/`para1` = 两个 out 指针 | 无任何校验 |

### 1.2 SET_CONTEXT：68 B 寄存器帧源地址无校验

改前代码（`llapi.c:405-419`）把 `currentCall.para0` 直接交给 `vm_load_context()`：

```
case LL_SWI_SET_CONTEXT: {
    uint32_t *from_addr = (uint32_t *)currentCall.para0;
    vm_load_context(from_addr, false);   /* llapi.c:425 */
    vm_enable_irq = currentCall.para1;
    break;
}
```

`vm_load_context()` 是 `llapi.c:51` 的 static 函数，`llapi.c:64` 直接做 `memcpy(pRegFram, from, 17 * 4)`：把 guest 地址上的 **68 B（17 个 32 位字）** 原样拷进 loader 侧的上下文帧。随后调度器从该帧恢复，PC/SP/CPSR 由这 17 个字决定。改前该地址没有任何校验，于是：

- `para0 = 0` 或任意 `< 0x80000` 的地址（loader RAM）→ 读 loader 代码/数据并当成寄存器帧；
- 未映射地址（如 `0x03000000`）→ loader 数据异常；
- 越界/未对齐地址 → 读越界；
- 更关键的是**语义**：guest 由此可以指定 loader 侧的 PC/SP，属于跨层控制流注入，而不只是内存安全问题。

对照：同一文件里的 `LL_SWI_RESTORE_CONTEXT`（改前 `llapi.c:384-403`）至少调用了 `vmMgr_checkAddressValid(para0, PERM_R)`，SET_CONTEXT 连这一步都没有。

### 1.3 DISPLAY_FLUSH：只验首字节，矩形与缓冲长度未校验

改前 `llapi.c:485-527` 的校验只有一句（`:493`）：

```
if ((!vmMgr_checkAddressValid(currentCall.para0, PERM_R)) ||
    (!vmMgr_checkAddressValid(currentCall.sp, PERM_R))) {
    break;
}
```

它只证明「缓冲首字节可读」，随后：

- `vrambuf = (uint8_t *)currentCall.para0`；
- `x0/y0/x1` 来自 `para1/para2/para3`、`y1` 来自 guest 栈上的第 5 个参数（`((uint32_t *)sp)[0]`）；
- `bufSize = (y1-y0+1) * (x1-x0+1)`，只做 `bufSize <= 0` 与 `<= 33*1024` 的粗判；
- 驱动 `DisplayFlushArea(x0, y0, x1, y1, vrambuf, true)`（`llapi.c:549`）按宽度×高度读缓冲。

缺口有两类：

1. **缓冲长度**：`para0` 指向的 guest 缓冲只要首字节可读就放行，但驱动会读 `w*h` 字节。若 guest 传一个刚好跨过可映射区末尾的缓冲（例如 `0x022F9000` + 整屏矩形），驱动会读到映射区之外；`vmMgr` 只对首字节做了映射/权限判断。
2. **矩形几何**：反序矩形（`x1<x0` 或 `y1<y0`）在改前的 `bufSize` 乘积里可能仍为正（两个负数相乘），绕过了 `bufSize <= 0` 的判断；而 `x1/y1` 超过面板边界时也只有驱动的 `disp_rect_in_panel()` 兜底，且非法矩形会先进 `g_flush_swi_cnt/g_flush_bytes/g_flush_rect_max`（OP-032 计数点，`llapi.c:540-545`）污染显示带宽统计。

此外改前 `bufSize` 是 32 位有符号乘法（两个 `int` 相乘），上界虽被 `33*1024` 截断，但表达式本身存在有符号溢出 UB 的可能；这一项在 2.3 一并消掉。

需要如实说明：改前矩形越界最终会被驱动拒绝（`display_up.c:165-166` `DisplayFlushArea()` 首行 `if (!disp_rect_in_panel(...)) return false;`，规则见 `display_up.c:90-91`，OP-015 引入），因此这项不是「改前无防护」，而是**防护位置太深、太晚**：非法矩形已经污染了 SWI 层计数与 `bufSize` 判定。本项把几何与长度校验前移到 SWI 边界（纵深防御），真正新增的是**缓冲长度覆盖**（首字节 + 末字节双向映射校验）。

### 1.4 MEM_PHY_INFO：两个 guest 指针的任意 32 位写

改前 `llapi.c:707-718`：

```
case LL_SWI_MEM_PHY_INFO: {
    zram_info((uint32_t *)currentCall.para0, (uint32_t *)currentCall.para1);
    /* ... */ *currentCall.pRet = ZRAM_COMPRESSED_SIZE;
}
```

`zram_info()` 会向两个指针各写一个 32 位字。改前 `para0/para1` 完全没有校验，guest 因此获得一条**任意 32 位写**通道：可以写 loader RAM（包括向量表、loader 栈、全局变量所在的 `< 0x80000` 窗口）、写未映射地址（触发 loader 数据异常）、或写只读 ROM（被 MMU 拒绝）。这是三者中危害面最大的一处。

### 1.5 共同根因：`vmMgr_checkAddressValid()` 放行 loader RAM 窗口

三处 gate 都需要回答「这个 guest 地址是否可读写」，仓内唯一现成的判定是 `vmMgr_checkAddressValid(uint32_t address, uint32_t perm)`（`OSLoader/VmMgr/vmMgr.c:695`）。但它有一个关键怪癖（`vmMgr.c:696-698`）：

```
if (address < MEMORY_SIZE) {
    return true;
}
```

`MEMORY_SIZE` = `LDR_RAM_SIZE`（`SystemConfig.h:11`）= **512 KiB = 0x80000**。也就是说，**任何 `address < 0x80000` 的地址，无论请求什么权限，该函数都无条件返回 true**——它把 loader 自己所在的物理 RAM 窗口当成「恒可访问」。如果三处 gate 只依赖 `vmMgr_checkAddressValid()`，那么 `para0 = 0`（NULL）或 `0x800`（loader 内地址）依旧会被放行，MEM_PHY_INFO 的任意写通道并没有关闭。

因此每个 gate 除 `vmMgr_checkAddressValid()`（回答「是否映射、权限是否满足」）外，还必须显式要求 **`addr >= MEMORY_SIZE`**（回答「不是 loader 自己的 RAM 窗口」）。这两个条件互补，缺一不可。

### 1.6 合法 guest 地址语义与既有调用者（必须保持）

guest 可见的映射区由 `SystemConfig.h` 定义：

- `VM_ROM_BASE = 0x00100000`、`VM_ROM_SIZE = 6 MiB`（`SystemConfig.h:99-102`），权限 `PERM_R`；
- `VM_RAM_BASE = 0x02000000`、`VM_RAM_SIZE = 3 MiB`（`SystemConfig.h:104-105`），权限 `PERM_R | PERM_W`；
- guest 任务栈实测落在 `0x0203xxxx`（`portISR.c:62-73`：`cur_task_sp = ((uint32_t*)pxCurrentTCB)[0] + 18*4` 后 `ll_set_context(..., true)`）。

所有合法 guest 地址都 `>= 0x80000`，因此「`addr >= MEMORY_SIZE` + 映射/权限校验」这条规则不会排除任何既有合法调用。合法调用者清单（全部保留）：

- `LL_SWI_SET_CONTEXT`：`portISR.c:73` `ll_set_context((uint32_t)cur_task_sp, true)` 是唯一真实调用点，`cur_task_sp` 为 guest 任务栈；
- `LL_SWI_DISPLAY_FLUSH`：`System/utils/sys_llapi.c:42-44` 声明 `ll_disp_put_area(vbuffer, x0, y0, x1, y1)`；调用点为 kcasporing_gl.c:178/185/210/213（最大 `255,<=126`）、emu48_display.c:280（`0,1,255,126`）、emu48_porting.c:242（`0,0,255,126`）、gb/sdl.c:167/173/180（`0,0,255,126`）、basic_api.c:32（`0,0,255,126`）、UICore.cpp:1255（`new UI_Display(256, 128, ll_disp_put_area)`，即整屏 `0,0,255,127`）；`disable/` 下的 SystemUI.c:90、jpgViewer.c:251、mjpegPlayer.c:334 同形；
- `LL_SWI_MEM_PHY_INFO`：`System/core/main.c:241`（guest 最早调用，早于 `:249` 打印 `System Booting...`）、`:254`、`:122`（状态页），`System/graphics/UICore.cpp:302`（内存页）；目标都是 guest 栈/guest 全局变量。

## 2. 修复（4 文件 +96/−3）

### 2.1 新增 `OSLoader/LowLevelAPI/llapi_validate.h`：header-only 纯谓词

新增 54 行头文件（无固件依赖，只 include `<stdint.h>`/`<stdbool.h>`），把「几何/对齐/下界/回绕」这些与 loader 状态无关的判定集中成可复用、可独立测试的谓词：

| 谓词 | 语义 |
| --- | --- |
| `llapi_ptr_aligned(addr)` | `addr` 4 字节对齐 |
| `llapi_range_no_wrap(addr, size)` | `[addr, addr+size-1]` 不越过 32 位地址空间回绕，`size != 0` |
| `llapi_guest_words_ok(addr, words, min_addr)` | `addr >= min_addr`、对齐、`words*4` 字节不回绕 |
| `llapi_guest_buf_ok(addr, size, min_addr)` | `addr >= min_addr`、`size` 字节不回绕 |
| `llapi_disp_rect_ok(x0,y0,x1,y1,max_x,max_y)` | 非空且落在面板内：`x0<=x1 && y0<=y1 && x1<=max_x && y1<=max_y`（与 `display_up.c:90-91` `disp_rect_in_panel()` 同规则） |

文件头注释写明了分工：**谓词拒绝几何/对齐/loader-RAM 窗口**，`vmMgr_checkAddressValid()` 回答**映射与权限**。同一个头文件被宿主 A/B harness 直接编译（见 3.2），保证「测试的代码」就是「上固件的代码」，而不是复制品。

### 2.2 SET_CONTEXT gate（`llapi.c:406-415`）

在声明 `from_addr` 之前插入：

```
/* OP-014: the guest supplies the 17-word register frame that the loader
   copies into the loader-side context; reject NULL, loader-RAM and
   unmapped/misaligned sources instead of loading them. */
if ((!llapi_guest_words_ok(currentCall.para0, 17u, MEMORY_SIZE)) ||
    (!vmMgr_checkAddressValid(currentCall.para0, PERM_R)) ||
    (!vmMgr_checkAddressValid(currentCall.para0 + 17u * 4u - 1u, PERM_R))) {
    LLAPI_INFO(...);
    break;
}
```

要点：17 个字（68 B）首尾都必须 `PERM_R`（整段可读），`para0` 必须 4 字节对齐、`>= MEMORY_SIZE`、`[para0, para0+67]` 不回绕。拒绝时静默 `break`——与 SET_CONTEXT 改前「无返回值」的约定一致（`LLAPI_CallInfo_t.pRet` 只对显式返回值的 SWI 有意义），不改变 guest 可观察的 ABI。

### 2.3 DISPLAY_FLUSH gate（`llapi.c:514-526`）

保留改前 `:503` 的首字节校验，在 `x0/y0/x1/y1` 取好之后插入两道 gate：

```
/* OP-014: reject rectangles outside the logical panel and guest buffers
   that do not cover the rectangle before the driver or the flush
   accounting sees them. */
if (!llapi_disp_rect_ok(x0, y0, x1, y1, DISP_PANEL_MAX_X, DISP_PANEL_MAX_Y)) {
    LLAPI_INFO(...);
    break;
}
uint32_t need = ((uint32_t)x1 - x0 + 1u) * ((uint32_t)y1 - y0 + 1u);
if ((!llapi_guest_buf_ok(currentCall.para0, need, MEMORY_SIZE)) ||
    (!vmMgr_checkAddressValid(currentCall.para0 + need - 1u, PERM_R))) {
    LLAPI_INFO(...);
    break;
}
```

要点：

- 先判几何（`llapi_disp_rect_ok`），再做乘法：`x1>=x0 && y1>=y0` 后 `need` 最大为 `256*129 = 33,024`（`DISP_PANEL_MAX_X=255`、`DISP_PANEL_MAX_Y=128`），无溢出；
- `need` 用 `uint32_t` 计算，消掉改前 `(y1-y0+1)*(x1-x0+1)` 的 32 位有符号乘法 UB 面；
- 首字节在 `:503` 已验 `PERM_R` 且 `para0 >= MEMORY_SIZE`，末字节 `para0+need-1` 再验一次，证明整段缓冲可读（`need != 0` 由 rect gate 保证）；
- 原有的 `bufSize > 33*1024` 上限（改后 `llapi.c:535-538`）保留，`bufSize` 改为 `(long)need`；合法矩形不会触到该上限；
- 风险最低化：拒绝发生在 `g_flush_swi_cnt/g_flush_bytes/g_flush_rect_max` 计数（`:540-545`）与 `DisplayFlushArea()`（`:549`）之前，非法帧不会再污染显示带宽统计。

### 2.4 MEM_PHY_INFO gate（`llapi.c:735-745`）

在 `zram_info()` 之前插入：

```
/* OP-014: both out-parameters are guest words written by the loader;
   reject NULL/loader-RAM/read-only/misaligned targets so this SWI
   cannot be used as an arbitrary write. */
if ((!llapi_guest_words_ok(currentCall.para0, 1u, MEMORY_SIZE)) ||
    (!llapi_guest_words_ok(currentCall.para1, 1u, MEMORY_SIZE)) ||
    (!vmMgr_checkAddressValid(currentCall.para0, PERM_W)) ||
    (!vmMgr_checkAddressValid(currentCall.para1, PERM_W))) {
    LLAPI_INFO(...);
    *currentCall.pRet = 0;
    break;
}
```

要点：两个指针都要求**可写**（`PERM_W`）的 guest 字；拒绝时向 `pRet` 返回 0 再 `break`，与「无压缩内存信息」的既有语义一致。`System/core/main.c:242-245` 的 `if (memsz > OnChipMemorySize)` 与 `clampOnChipMemorySize()` 对 0 是安全的：即使调用方拿到 0，boot 也继续（只是不改 `OnChipMemorySize`）。

### 2.5 面板边界宏单一来源（`OSLoader/HAL/display_up.h:15-18`）

`DISP_PANEL_MAX_X/Y` 改前是 `display_up.c:86-87` 的**文件局部宏**（`255u`/`128u`）。SWI gate 也要用同一组上界，若在 `llapi.c` 再写一遍字面量，两个阈值将来必然漂移。因此把两个宏移到驱动与 SWI 共用的 `HAL/display_up.h:15-18`，`display_up.c:86` 只留一行注释说明迁移；`display_up.c` 其余使用点（`:91-93`、`:231`、`:235`、`:599-608` 等）不变。这是「单一来源」而非行为改动：数值仍是 `255u`/`128u`，驱动侧判定结果不变（EMU-03 golden 两帧逐字节一致见 3.4）。

### 2.6 明确不做（最小改动边界）

- 不改 guest 侧（`System/`）任何代码：`build/System/ExistOS.sys` 与基线逐字节相同（3.1）；
- 不重建/不触碰 `Libs/` 预编译库；
- 不引入 C++ 异常/RTTI、不在任务栈放大对象：改动全是整数比较与 inline 谓词，无新全局数据；
- 不重构 `LLAPI_Task_thumb_entry()` 的 switch、不改 SWI 编号/ABI、不给 SWI 增加返回值语义（SET_CONTEXT/DISPLAY_FLUSH 保持 `void`）；
- 不处理 `LL_SWI_RESTORE_CONTEXT`（同类缺口，见 5.1，留作后续单点）。

## 3. 证据

### 3.1 clean SDE 构建 A/B（`SOURCE_DATE_EPOCH=1700000000`）

| 项 | 基线 `34b2fb1` | 本项 `cbd4c65` | 变化 |
| --- | --- | --- | --- |
| 构建结果 | 0 error / 9 warning | **0 error / 9 warning** | 无新增 warning |
| `build/System/ExistOS.sys` | 4,658,528 B | 4,658,528 B | 0（guest 未改） |
| sys sha256 | `df572a02...5483f7` | `df572a02...5483f7` | 逐字节相同 |
| `build/OSLoader/rom.bin` | 97,008 B | **97,264 B** | **+256 B** |
| rom sha256 | `cb1efaab...e1726` | `c0a7bea0...781d68` | 新 |
| `sys.elf` text/data/bss | 4,653,987 / 4,532 / 28,896 | 同左 | 0 |
| `rom.elf` text/data/bss | — | 95,148 / 2,116 / 386,856 | — |

rom.bin 的 +256 B 是 loader 新增 gate 代码与常量（含 `llapi_validate.h` inline 的实例化），没有新增 RAM 数据对象（`bss` 无变化，未见新增全局符号）。完整日志：`out/op014/build-baseline.log`、`build-clean-final.log`（全量 `--clean-first`）。

### 3.2 ARM 裸机 A/B harness（仓外 `out/op014/harness/`，`RESULT:PASS`）

容器内没有 x86 C 编译器（无 gcc/cc/clang/cl/tcc、无 C:/msys64），因此改用在真实 ARM 目标架构上跑裸机 A/B：`arm-none-eabi-gcc` 编译一个只依赖 `llapi_validate.h` + 门控表达式的小程序，`qemu-system-arm -M lm3s6965evb -kernel harness.elf -semihosting` 运行，结果经 semihosting 输出。

harness 结构（`ab_main.c`，约 217 行）：

- **A 臂**：复刻改前语义——不设 gate，直接接受；
- **B 臂**：把 `llapi.c` 里新增的 gate 表达式**逐字复制**（SET_CONTEXT / DISPLAY_FLUSH / MEM_PHY_INFO 三段），并 include 真实 `llapi_validate.h`；
- **model oracle**：复刻 `vmMgr_checkAddressValid()` 的映射语义（ROM `0x00100000-0x005FFFFF` R；RAM `0x02000000-0x022FFFFF` R|W；`address < MEMORY_SIZE(0x80000)` 恒 true 的怪癖），用于判定「该地址/矩形按 guest 语义是否合法」；
- `FIXED_SP = 0x0203F000`（guest 栈模拟），非法向量覆盖 null/loader RAM/未映射/未对齐/越界/回绕等。

运行结果（`out/op014/harness/run.log`）：

```
vectors=32 A_accept_illegal=19 B_accept_illegal=0
A_reject_legal=0 B_reject_legal=0
RESULT:PASS
```

A 臂放行的 19 条非法向量（= 改前真实会放行的输入），B 臂全部拒绝：

| SWI | 非法向量 | 为什么非法 |
| --- | --- | --- |
| SET_CONTEXT（7） | `null_00000000`、`loader_ram_00000800`、`below_mem_0007FFFC` | 落在 `< 0x80000` 的 loader RAM 窗口（vmMgr 怪癖放行） |
| | `misaligned_02030001` | 未 4 字节对齐 |
| | `crosses_ram_end_022FFFFC` | 68 B 跨过 RAM 末尾 |
| | `unmapped_03000000` | 未映射 |
| | `wrap_FFFFFFF0` | 地址回绕 |
| DISPLAY_FLUSH（6） | `null_buffer`、`loader_ram_buffer` | 缓冲指针非法 |
| | `x1_gt_panel_256`、`y1_gt_panel_129` | 超出 `255x128` 面板 |
| | `reversed_rect_10_10_5_5` | 反序矩形 |
| | `buffer_crosses_ram_022F9000 + rect(0,0,255,127)` | 首字节可读但整屏缓冲跨出映射区末尾 |
| MEM_PHY_INFO（6） | `p0_null`、`p1_null`、`p0_loader_ram` | out 指针非法 |
| | `p0_misaligned_0203F002` | 未对齐 |
| | `p0_unmapped`、`p0_rom_write_00100000` | 未映射 / ROM 不可写 |

A/B 两臂都**接受**的 12 条合法向量（证明 gate 不误杀），B 全部接受：SET_CONTEXT 4 条（`0x02030000`、`0x02031000`、`0x02000000`、`0x022FFF00`）、DISPLAY_FLUSH 5 条（`0x02040000` + `(0,0,255,126)`/`(0,0,255,127)`/`(10,10,20,20)`/`(0,1,255,126)`；`0x022F8000` + `(0,0,255,127)` 恰好压线末字节）、MEM_PHY_INFO 3 条（`0x0203F000/0x0203F004`、`0x02000000/0x02000004`、`0x022FFFFC` 双字）。

harness 的局限（如实记录）：它没有链接真实 `llapi.c`，`vm_load_context()`/驱动/队列都不在宿主运行，因此它验证的是**门控判定语义**（表达式 + 真实谓词 + oracle 模型），端到端可达性由 3.4 与 EMU 双门禁补足。

### 3.3 编码与 diff 门禁

- `python Script/check_encoding.py` → `OK`（352 个受检固件文件）；`git add` 后再跑 → `OK`（353 个，覆盖新增的 `llapi_validate.h`）；
- `git diff --check` / `git diff --cached --check` 干净（无空白错误）；
- `llapi.c` 文件首字节实测 `ef bb bf 0d 0a 23 69 6e 63`：UTF-8 BOM + CRLF 保留（本次编辑一度剥掉 BOM，已恢复并逐字节复核）；全部改动文件为 CRLF-only。

### 3.4 合法调用者可用性：静态清单 + EMU 串口证据

- 静态：1.6 已列出全部 guest 调用点；短形/整屏 flush 的 `x1<=255`、`y1<=126/127`，`ll_mem_phy_info` 的目标都在 guest RAM 内，均在 gate 允许域内；
- 动态（EMU-02）：串口出现 `Allocate MEM:10/276 KB` 与 `SYSTEM STATUS`，说明 guest 最早期的 `ll_mem_phy_info(&phy_free, &phy_total)`（`System/core/main.c:241`，早于 `:249` 的 `System Booting...`）在 gate 下仍被接受，并且 `OnChipMemorySize` 正常传播（276 KB）；若被拒绝，guest 会拿到 0 并沿用默认值，`Allocate MEM` 与后续 boot 行为会变；
- 动态（EMU-03 golden）：桌面两帧逐字节相同（ratio 0.0000，changed 0/116,289），说明 `LL_SWI_DISPLAY_FLUSH` 的矩形/长度 gate 未误杀任何 UI 绘制路径；`SET_CONTEXT` 是每次任务切换都走的路径，boot 能进入调度并跑完 250 s 脚本也没有触发拒绝；
- 注意：`LLAPI_INFO(...)` 在发布构建里是空宏（`debug.h:43`），拒绝行**不会**出现在串口；因此本项不以「串口有没有 reject」做判据，而以 boot 成功 + golden 逐字节一致做判据。

## 4. 门禁（可复跑）

### 4.1 构建

```bash
export PATH=/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:$PATH
export SOURCE_DATE_EPOCH=1700000000
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release '-DCMAKE_EXE_LINKER_FLAGS=-Wl,-L,D:/github/HP39GLL/wt/op014/build/System'
cmake --build build --clean-first
# 期望 0 error / 9 warning
```

### 4.2 EMU-02

```bash
python verification/emugii_gate.py --repo D:/github/HP39GLL/wt/op014 --skip-build --tag op-014-emu02 --seconds 90
```

结果：`tag=op-014-emu02 head=34b2fb1 dirty=True verdict=PASS`；`serial_lines=116`；markers：`Booting...=2`、`System Booting...=1`、`SYSTEM STATUS=1`、`Virtual Memory Enable.=1`、`System Panic=0`、`MTD Waiting Timeout=0`、`psense compare ERROR=0`、`No System Installed=0`、`Boot Interrupted=0`；`sys_sha256=df572a02...`、`image_sha256=2a742bb9...`、`offset=4063232/page=1984`。运行产物：`D:/github/HP39GLL/wt/out/emu02/runs/op-014-emu02/`。

### 4.3 EMU-03（任务指定命令）

```bash
python verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op014 --tag op-014-emu03 --seconds 250 --qmp-port 43443
```

结果：`tag=op-014-emu03 verdict=PASS`；`serial_lines=161`、`shots=4`（t=20/45/75/100，均 576x1152）、`distinct_frames=3`；markers 全 0（`Booting...=2`、`System Booting...=1`、`SYSTEM STATUS=2`、`Virtual Memory Enable.=1`、panic/timeout/psense/noSystem/interrupted=0）；该命令未带 `--golden-set`，故 `golden=null`、无两帧 ratio。

验收要求的「两帧 ratio ≤0.005」按仓内既有约定另跑 golden 版本（不改脚本、只加参数）：

```bash
python verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op014 --tag op-014-emu03-golden --seconds 250 \
  --schedule 'f2@142,200,230' --golden-set desktop2 --diff-crop '22,190,553,409' --key-hold-ms 600 --qmp-port 43443
```

结果：`tag=op-014-emu03-golden head=cbd4c65 dirty=False verdict=PASS`；`golden set=desktop2 ok=True frames=2 crop=[22,190,553,409] max_ratio=0.005`；

```
t=200 match ratio=0.0000 (changed=0/116289)
t=230 match ratio=0.0000 (changed=0/116289)
```

`dirty=False` 说明该验证是在**代码提交之后**跑的干净工作树上完成的，结果可对应到 commit `cbd4c65`。运行产物：`D:/github/HP39GLL/wt/out/emu03/runs/op-014-emu03-golden/`（`result.json`、`serial.log`、`shot-200.png`、`shot-230.png`）。

### 4.4 汇总

| 门禁 | 期望 | 实测 | 结论 |
| --- | --- | --- | --- |
| clean build | 0 error / 9 warning | 0 error / 9 warning | PASS |
| 编码 | `check_encoding.py` OK | OK（353 文件） | PASS |
| A/B harness | A 放行非法、B 全拒且不误杀合法 | A 19 / B 0 / 误杀 0 | PASS |
| EMU-02 | verdict=PASS，markers 0 | PASS，markers 0 | PASS |
| EMU-03（指定命令） | verdict=PASS | PASS，markers 0 | PASS |
| EMU-03 golden | 两帧 ratio ≤0.005 | 0.0000 / 0.0000 | PASS |

## 5. 残余风险

### 5.1 `LL_SWI_RESTORE_CONTEXT` 的同类缺口（本项未纳入）

`llapi.c:384-403` 的 RESTORE_CONTEXT 与 SET_CONTEXT 走同一个 `vm_load_context()`，但它的校验只有 `vmMgr_checkAddressValid(para0, PERM_R)`（`:393`）。由于 1.5 的 `< 0x80000` 怪癖，guest 仍可用 `para0 = 0` 或 loader RAM 地址让 loader 载入伪造的 68 B 上下文帧。本项按「最小改动、只做三处 SWI」的范围边界**没有修它**；修复方式与 2.2 完全同构（两条 `llapi_guest_words_ok`/`vmMgr` 首尾校验即可），建议作为后续单点（同一分区、同一验证链可直接复用）。这是本项**已知且未关闭**的最高风险残余。

### 5.2 `MEM_PHY_INFO` 在 VM 映射就绪前的调用

gate 的 `vmMgr_checkAddressValid(..., PERM_W)` 依赖 VM 管理器的映射表已建立。`System/core/main.c:241` 是 guest 最早的可见调用，若它早于 `vmMgr_init()` 完成，`zram_info()` 的写入目标会被判为未映射而返回 0，从而 `OnChipMemorySize` 退化为默认值。**实测未发生**：EMU-02 串口 `Allocate MEM:10/276 KB` 表明早期调用被接受且内存总量正常传播。残余风险在于「映射表就绪时序」不是 gate 能证明的静态性质，若将来 loader 启动顺序调整，需要用同样方式回归。

### 5.3 发布构建没有拒绝日志

`LLAPI_INFO(...)` 在发布构建为空宏（`debug.h:43`），三处拒绝在串口上不可见，也没有计数器。按规程临时计数器不得入提交，故本项**没有**新增拒绝计数。若后续需要现场诊断「guest 是否在传非法矩形」，可考虑把三处拒绝计数挂到既有 Disp/Queue Stats（`start.c:1009-1013`）里输出，但那属于行为增强，不在本项范围。

### 5.4 性能与体积

- 每次 SWI 增加约 6-12 次整数比较/分支；慢速 SWI 本身要走队列 + 任务挂起/恢复，纳秒级差异可忽略；
- rom.bin +256 B（+0.26%），无新增 RAM 数据对象（无论文栈放大、无全局变量）；
- 没有触碰 DMA/Cache/中断路径，`DisplayFlushArea()` 的调用点与参数类型未变（`x0/y0/x1/y1` 仍以 `uint16_t` 传入，与驱动形参一致）。

### 5.5 真机待验与回滚

- 真机待验：EMU 覆盖 desktop 场景与 250 s 交互，但真机上的 LCD 面板时序/psense 与本项无关（未触碰驱动），KhiCAS 整屏刷新、emu48/gb 的 127 行 band 刷新建议在真机跑一轮确认无视觉差异；
- 回滚：

```bash
git revert cbd4c65        # 或：git reset --hard 34b2fb1
```

本项无数据格式/迁移，回滚后按 4.1 重新构建即可恢复基线镜像（sys sha `df572a02...`、rom sha `cb1efaab...`）。

## 6. 实施记录（2026-12-12）

- 侦察：逐行读 `llapi.c` 三个 case 与 `vmMgr.c:695-704` 的放行怪癖，grep 全部 guest 调用点确认合法域；
- 实现：新增 `llapi_validate.h` + 三处 gate + 面板宏单一来源，共 4 文件 +96/−3，代码提交 `cbd4c65`；
- 验证：clean build（0 error/9 warning）→ ARM 裸机 A/B（32 向量，A 19 非法放行 / B 0）→ EMU-02（PASS）→ EMU-03 指定命令（PASS）→ EMU-03 golden 两帧（ratio 0.0000）→ 编码门禁（OK）；
- 文档：本文件单独提交，只新增 `audit/03-design-OP-014.md`，不改 `audit/TASKS.md`、`02-summary.md`、`08-pr-review.md`、`09-device-pending.md`。
