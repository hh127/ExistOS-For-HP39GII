# OP-016：SimpShell 退格无符号下溢与编辑键映射

- 分支：`opt/op-016-shell-keys`（worktree `D:/github/HP39GLL/wt/op016`，从 `34b2fb1` 切出）
- 固件 commit：`d35423f` "graphics: bound SimpShell backspace cursor and fix console key map (OP-016)"（2 文件 **+15/−9**）
- 文档 commit：本文件（hash 见 `git log -1 -- audit/03-design-OP-016.md`）
- 风险级别：极低（uint32 边界判断修正 + 控制台按键表映射修正；热路径只增加两次比较，RAM/栈/堆零变化）
- 基线：`34b2fb1`；本项为单点单提交，只改 `System/graphics/UICore.h`、`System/graphics/UICore.cpp`，未触碰 `Libs/`、构建脚本、链接脚本及其它 UI 行为
- 证据目录（仓外、不提交）：`D:/github/HP39GLL/out/op016/`（host 逻辑 A/B `host_ab_op016.py`/`host_ab_op016.json`、`ExistOS-base.sys`/`ExistOS-fix.sys`、`disasm-puts-base.txt`/`-fix.txt`、`sys_symtab-base.txt`/`-fix.txt`、`build-base.log`/`build-refix.log`、`ab4fix/`、`ab4base/`）；EMU 产物：`D:/github/HP39GLL/wt/out/emu02/runs/op-016-emu02/`、`D:/github/HP39GLL/wt/out/emu03/runs/op-016-emu03/`、`.../emu03/runs/op-016-ab4-fix|base/`

## 1. 动机（问题定义）

### 1.1 控制台编辑器：`cx/cy` 是 `uint32_t`，退格却按有符号写

`SimpShell`（`System/graphics/UICore.h:701-709`）是 F2 控制台的全屏行编辑器：42 列 ×
12 行字符缓冲 + 一个软光标，全部是 `uint32_t` 偏移量。

```cpp
// System/graphics/UICore.h:688-695（尺寸）
#define FONTS 8
#define DISPY 13
#define DISPH 96
#define CONSH (DISPH / 8)          /* = 12 行 */
#define DISPX 2
#define DISPW 252
#define CONSW (DISPW / 6)          /* = 42 列 */
// System/graphics/UICore.h:703-705
char col[CONSW];
} lin[CONSH];
uint32_t cx, cy;
```

改前 `puts()` 的退格分支（`UICore.h:831-841`，本项改前行号）是：

```cpp
} else if (s[0] == '\b') {
    cx--;
    if (cx < 0) {          /* cx 是 uint32_t，永远为假 */
        cx = CONSW - 1;
        cy--;
        if (cy < 0) { cy = 0; cx = 0; }
    }
    lin[cy].col[cx] = 0;
```

`cx--` 在列 0 处回绕成 **0xFFFFFFFF**，`if (cx < 0)` 是死代码（编译器直接删除，见 §3.2），
随后的 `lin[cy].col[0xFFFFFFFF] = 0` 就是越界写；同时 `cx` 这个坏值被写回成员，
后续 `blink()` 用 `DISPX + 6 * cx`（`UICore.h:868-878`）算光标像素位置，也变成垃圾值。

### 1.2 源码层面的「≈4 GB 偏移」在 ARM32 上回绕成 −1：两种真实后果

`lin[cy].col[0xFFFFFFFF]` 的源码下标是 0xFFFFFFFF（4,294,967,295 B），但目标机是 32 位
ARM926EJ-S，基址 + 下标按模 2^32 计算：有效地址 = `&lin[cy].col[0] − 1`，**并非真的跳到
4 GiB 之外**。`audit/02-summary.md:135` 的「≈4 GB 偏移越界写」需要按此修正理解；分两种情况：

- `cy == 0`：写到 `&lin` 之前 1 字节 —— 即 `SimpShell` 堆对象（或 `.bss` 对象）的头部/前一块
  堆块的尾部，**真正的 1 字节堆外写**（最常见入口：控制台刚清屏或在首行退格）。
- `cy > 0`：别名到 `lin[cy-1].col[41]`（上一行最后一列），属界内但**错格擦除**；
  且 `cx` 保持 0xFFFFFFFF，光标像素 x = `2 + 6*0xFFFFFFFF` = 0xFFFFFFFC 被裁剪，
  用户看到「退格把上一行最后一个字符擦掉了、光标消失」。

这是「写一个字节 + 光标状态损坏」的静默正确性缺陷，不是崩溃型 bug，因此长期没人发现。

### 1.3 按键表：MATH 键冒充退格，BACKSPACE 键发 DEL 被当字形画出

F2 控制台的按键分发表在 `UICore.cpp:996-1031`，`K(KEY, NORM, SHIFT, ALPHA, ALPHAS)` 宏
（`:976-993`）把对应状态的字符串直接 `console->puts()`。改前两行是：

```cpp
K(KEY_MATH,      '\b', "$", "B", "b")                     // UICore.cpp:1007（改前行号）
K(KEY_BACKSPACE, '\x7F', '\x7F', '\x7F', '\x7F')  // UICore.cpp:1010（改前行号）
```

两个错误相反相成：

1. **MATH 是菜单键**（`include/KeyCodes.h:31`，面板上标 "Math"），在控制台里却输出 `\b`，
   按一次 MATH 就删掉前一个字符；在列 0 处即触发 §1.1 的下溢。
2. **BACKSPACE**（`include/KeyCodes.h:29`，矩阵键值 27）发的是 DEL 0x7F，而 `puts()` 只在
   `s[0] == '\b'` 分支做删除，0x7F 落进 `put()` 的普通字符路径（`UICore.h:809` 起）被当成
   字形绘制并 `cx++` —— 字体表把 0x7F 当作最后一个可见字形，于是退格键不是删除，而是**插入**。

结果是「退格键不删字符、MATH 键乱删、列 0 退格写坏内存」三件套。

### 1.4 与审计表行号的追溯

`audit/02-summary.md:135` 引用的 `UICore.h:915,1041-1051`、`UICore.cpp:903,906` 是 OP-040
删除控制台旧死代码之前的行号；当前树（`34b2fb1`）对应位置为 `UICore.h:831-843`、
`UICore.cpp:1007-1014`。本文件所有行号均为当前树行号。

## 2. 修复（2 文件 +15/−9）

### 2.1 修改清单（最终行号）

| 文件:行 | 改前 | 改后 |
|---|---|---|
| `System/graphics/UICore.h:831-843` | `cx--; if (cx < 0) { cx = CONSW-1; cy--; if (cy<0){cy=0;cx=0;} } lin[cy].col[cx] = 0;` | 显式两级判空：`if (cx > 0) { cx--; } else if (cy > 0) { cy--; cx = CONSW - 1; }`，再 `lin[cy].col[cx] = 0;`；附 6 行注释说明 uint32 下溢与保留原「回卷到上一行行尾」语义 |
| `System/graphics/UICore.cpp:1007-1009` | `K(KEY_MATH, "\b", "$", "B", "b")` | `K(KEY_MATH, "", "$", "B", "b")`（NORM 列改空串，shift/alpha 列不动） |
| `System/graphics/UICore.cpp:1012-1014` | `K(KEY_BACKSPACE, "\x7F", "\x7F", "\x7F", "\x7F")` | `K(KEY_BACKSPACE, "\b", "\b", "\b", "\b")` |

未改：其余 33 条 `K(...)` 映射、shift/alpha 状态机与回显、`put()`/`puts()` 的其它分支、
`refresh()`/`blink()`/`scroll()`、控制台以外任何页面。

### 2.2 修复后的语义

| 输入（控制台） | 改前行为 | 改后行为 |
|---|---|---|
| 列 > 0 退格 | 删前一字符，光标左移 | 相同（不动） |
| 列 0、行 > 0 退格 | `cx` 下溢 0xFFFFFFFF，写上一行 col41；光标消失 | 回卷到上一行行尾：`cy--; cx = 41`，并清该格 |
| (0,0) 退格 | 写 `&lin-1` 1 字节堆外 | 原地不动，仍在界内清 col0 |
| MATH（NORM） | 等同退格 | 空串：无输出、无副作用 |
| MATH（SHIFT/ALPHA） | `$` / `B` / `b` | 相同（不动） |
| BACKSPACE（四态） | 插入 0x7F 字形并右移 | 删除前一格 |

为什么不在 `puts()` 里补 0x7F 分支：`console->puts()` 的全部调用者只有按键表 K 宏
（`UICore.cpp:996-1031`）和 banner（`:1086-1090`），改后没有任何调用者会发 DEL；给 `put()`
增加新行为不属于最小修复，留作 §5 残余。

## 3. 证据

### 3.1 构建 A/B（同一工具链、同一 `SOURCE_DATE_EPOCH`、确定性重建）

在 `wt/op016` 上用 `arm-none-eabi-gcc 10.3` / Release / `SOURCE_DATE_EPOCH=1700000000` 构建。
「改前」= `git stash` 掉本项 2 个文件后的增量重建（`build-base.log`），「改后」= 应用补丁后全量重建
（`build-final.log`）；随后又 stash→pop 重建一次，`ExistOS.sys` 的 sha256 与改后完全一致，
说明改动可确定性复现，不是构建噪声。

| 项 | 改前 | 改后 | Δ |
|---|---:|---:|---:|
| `build/System/ExistOS.sys` 字节 | 4,658,528 | 4,658,568 | **+40** |
| `ExistOS.sys` sha256 | `5916717f…05490861` | `d45e33d4…e3233f` | 变 |
| `.text` | 4,653,987 | 4,654,027 | +40 |
| `.data` | 4,532 | 4,532 | 0 |
| `.bss` | 28,896 | 28,896 | 0 |
| `build/OSLoader/rom.bin` 字节 | 97,008 | 97,008 | 0 |
| `rom.bin` sha256 | `d04bd3fd…b511a72f` | 同左 | 不变 |
| 编译 warning / error | 9 / 0 | 9 / 0 | 0 / 0 |

9 条 warning 全部是既有的 `Libs/src/khicas/{threaded.h,gen.h,gausspol.h}` `-Wregister`，与本项无关。
`rom.bin` 逐字节相同说明改后 sys 头部/签名/injector 兼容性未变。

### 3.2 反汇编：编译器删掉了死分支；修正后写入受界

`SimpShell::puts` 符号地址 `0x00101f1c`（`sys_symtab-*.txt`），函数体改前 0x140 B、改后 0x164 B。
改前反汇编（窗口内 `r4 = this`，`r7 = 42`，`[r4,#504] = cx`，`[r4,#508] = cy`）：

```
101f8c: mla   r2, r7, r2, r4    ; r2 = this + cy*42 = &lin[cy]
101f90: sub   r3, r3, #1        ; cx - 1，列 0 时 = 0xFFFFFFFF
101f94: str   r3, [r4, #504]    ; 把坏 cx 写回成员
101f98: strb  r6, [r2, r3]      ; 写 &lin[cy] + 0xFFFFFFFF（模 2^32 = &lin[cy] - 1）
```

`if (cx < 0)` 完全不存在 —— 编译器知道它永假。改后同一分支：

```
101f90: cmp   r3, #0            ; if (cx > 0)
101f94: subne r3, r3, #1
101f98: strne r3, [r4, #504]
101fa0: cmp   r2, #0            ; else if (cy > 0)
101fa4: subne r2, r2, #1
101fa8: strne r8, [r4, #504]    ; r8 = CONSW-1 = 41
101fb8: mla   r3, r7, r3, r4    ; &lin[cy]
101fbc: strb  r6, [r3, r2]      ; 界内写
```

`cx` 只可能落在 `[0, 41]`、`cy` 只可能落在 `[0, 11]`，存储地址恒在 504 B 的 `lin` 内。

### 3.3 host 纯逻辑 A/B（逻辑级验证，不是目标码执行）

本环境没有宿主 C++ 编译器，无法把 `SimpShell` 原样编到 PC 上；任务书允许「提取纯逻辑 host A/B
并标注为逻辑级验证」。脚本 `out/op016/host_ab_op016.py` 把改前/改后两个分支按源码逐行重写成
Python（`cx/cy` 用 `& 0xFFFFFFFF` 强制 uint32 语义），在 504 B `lin` 缓冲两侧各加 64 B guard，
统计「写到哪里」；其算术已与 §3.2 的 ARM32 反汇编对齐（偏移按模 2^32 回绕）。结果
（`host_ab_op016.json`）：

| 指标（20,000 条随机 8 步操作序列，字母表 `a/b/c/\n/\b`） | 改前 | 改后 |
|---|---:|---:|
| 越界写（guard 命中）次数 | 10,701 | **0** |
| 越界偏移分布 | −1:8,709；−2:1,606；−3:327；−4:54；−5:5 | — |
| 写出当前行（错格）次数 | 12,820 | **0** |
| 结束时 `cx≥42` 或 `cy≥12` 的坏光标序列 | 1,449 | **0** |
| 与改后行为不同的序列 | 7,059（35.3%） | — |

定向场景：

| 场景 | 改前 | 改后 |
|---|---|---|
| (0,0) 退格 | `cx=0xFFFFFFFF`，光标像素 x=4,294,967,292，写 `&lin-1` 1 字节 | `cx=0`，界内清 col0 |
| `abc`+换行后在列 0 退格 | 写 `&lin[cy]-1`（= 上一行 col41），`cx=0xFFFFFFFF` | 回卷 `cy-1, cx=41` |
| 空提示符先按 MATH 再按 `1` | 2 次 `&lin-1` 越界写，`1` 不可见 | `1` 写入 (0,0)，`cx=1` |
| `abc` 后按 BACKSPACE | 行内容 `61 62 63 7f`，`cx=4`（插字形） | `61 62 00`，`cx=2`（删除） |

### 3.4 EMU 按键注入 A/B（fix 构建 vs base 构建，同一注入序列）

注入方式：`verification/emu03_visual.py` 的 `click:X:Y@sec`（前面板坐标）。QMP qcode 键盘事件
在无头模式下只到达前端输入层（`qemu.stderr.log` 有 `FP-IN`），无法可靠驱动固件 UI，故用鼠标点击
前面板按键；点击经 `stmp3770_pinctrl.c` 矩阵模型产生与真键一致的矩阵码（日志 `FP-BTN ... key=N`）。
两次运行同秒、同序列、不同 QMP 端口：fix `--qmp-port 43441`（默认 sys，sha `d45e33d4…`），
base `--qmp-port 43442 --sys out/op016/ExistOS-base.sys`（sha `5916717f…`）。
序列（230 s）：`shot@90,shot@120,shot@150,click:156:458@155,shot@162,click:156:458@168,shot@176,`
`click:188:696@184,shot@192,click:188:1036@199,shot@207,shot@214,shot@220`
（`(156,458)`=F2 开控制台；`(188,696)`=MATH；`(188,1036)`=数字 1）。

| 观察点 | 改前（base） | 改后（fix） |
|---|---|---|
| t176 控制台横幅帧 | sha256 `8e3996f9…390510` | **完全相同** |
| t192（按 MATH 后 8 s） | sha256 `1f75e934…dd0ef7`（无可见变化，`cx` 已下溢，光标被裁剪到屏外） | **同帧相同**（MATH 无副作用） |
| t207（再按 `1`） | 字形落在 line6 col41（`&lin[7]-1`，**上一行最后一格**）；line7 col0 空白 | `1` 落在提示符 line7 col0，光标在 col1 |
| t214 | line6c41=40，line7c0=32（光标回到行首） | line7c0=40，line7c1=32（`1`+光标） |

像素计数（每格 12×16 @2x 暗像素数，见 `out/op016/ab4_cells.py`）直接证明：base 构建的 `1` 被写到
`lin[7]` 之前 1 字节（§3.2 的模 2^32 回绕在真实固件上复现），fix 构建写到提示符首个字符格。
截图：`out/op016/ab4base/ab4base-t*.png`、`out/op016/ab4fix/ab4fix-t*.png`；帧数据也说明两构建
在按 MATH 前逐像素一致（同一游戏序列），差异只由本项引入。

## 4. 门禁

| 门禁 | 命令 | 结果 |
|---|---|---|
| 构建 | `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release` + `cmake --build build` | **0 error / 9 warning**（= 基线） |
| 编码 | `python Script/check_encoding.py` | `encoding gate: OK (352 firmware files, UTF-8 + CRLF, …)` |
| 空白/临时残留 | `git diff --check`；`git show --stat d35423f` | 干净；仅 2 文件 +15/−9，无计数器/调试打印 |
| EMU-02 冒烟 | `python verification/emugii_gate.py --repo D:/github/HP39GLL/wt/op016 --skip-build --tag op-016-emu02 --seconds 90` | **PASS**（`out/emu02/runs/op-016-emu02/result.json`）：Booting=2、System Booting=1、SYSTEM STATUS=1、Virtual Memory Enable=1，panic/timeout/psense/noSystem/interrupted 全 0，serial_lines=114 |
| EMU-03 视觉 golden | `python verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op016 --qmp-port 43441 --tag op-016-emu03 --seconds 250 --schedule "f2@142,200,230" --key-hold-ms 600 --golden-set desktop2 --diff-crop "22,190,553,409"` | **PASS**（`out/emu03/runs/op-016-emu03/result.json`）：t=200 ratio=0.0000（0/116,289 px）、t=230 ratio=0.0000，distinct_frames=2，serial_lines=170，五种失败标记全 0 |
| 功能 A/B | 上表 `op-016-ab4-fix` / `op-016-ab4-base`（非门禁，补充证据） | 两跑均 PASS，markers 全 0；差异见 §3.4 |

注入的 sys 均为门禁构建产物 `build/System/ExistOS.sys`（sha `d45e33d4…`），与 §3.1 一致。

## 5. 残余与回滚

### 5.1 控制台刷新仍是整屏重绘（未扩大范围）

`puts()` 每字符调用 `refresh(0, cy, CONSW, cy)`（`UICore.h:849`），但四参重载
（`UICore.h:743-753`）忽略实参、重绘全部 12 行再 `blink()`，因此控制台每次按键全屏重绘 + 光标
闪烁。这是既有 UI 性能/闪烁问题（真机待办 D-24 的另一半），本项按单点原则不处理。

### 5.2 DEL 0x7F 仍会被当字形画出

`put()` 的普通字符分支不特判 0x7F；当前无调用者发 DEL（§2.2），但若将来新增输入路径发送 0x7F，
仍会画字形而非删除。修复方式应是在 `put()` 显式忽略 0x7F，属独立小项。

### 5.3 真机待验证

`audit/09-device-pending.md` 的 D-24（真机 Shell 退格闪烁）需要真机目视；本项证据为 EMU 面板
点击注入（§3.4）+ host 逻辑 A/B（§3.3），属模拟器/逻辑级，不是真机实测。

### 5.4 MATH 键的 SHIFT/ALPHA 列未动

MATH 在 SHIFT/ALPHA 状态仍输出 `$`/`B`/`b`（与原表一致）。若有人依赖这些字符，行为不变；
若判定控制台内 MATH 应完全无输出，可后续把三列也改空串，但本项按最小改动保留。

### 5.5 回滚

```bash
# 方式一：反向提交（保留历史）
git revert --no-edit d35423f
# 方式二：还原文件（不留 revert 提交）
git checkout 34b2fb1 -- System/graphics/UICore.h System/graphics/UICore.cpp
```

回滚后重新构建，`ExistOS.sys` 应回到 4,658,528 B / sha256 `5916717f…05490861`（§3.1 改前列）；
`rom.bin` 不受影响，无需回滚 loader。
