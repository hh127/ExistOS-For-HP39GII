# OP-040 死代码与影子框架清理（设计 + 实施记录）

- **分支**：`opt/op-040-deadcode`（父 `f4446f6`，OP-042 文档提交）
- **固件提交**：`ad22dbe` "cleanup: drop dead GuiLite header, disabled UI scaffolding and stale KLib cmake (OP-040)"
- **改动量**：4 文件 **5,037 删除 / 0 插入**（2 文件整删、2 文件删死区）

---

## 1. 问题定义

本 OP 只做「证明不进镜像的死物」删除，属可维护性收益，不改任何运行期行为。四项候选逐一给出引用面证据。

### 1.1 GuiLite.h 整文件

- `System/graphics/GuiLite.h`：4,313 行；git blob（LF）**116,392 B**，工作区 CRLF 检出后 **120,705 B**。
- 引用面：全仓（排除 `Libs/`、`build/`、`out/`、`.git/`）`#include` 命中 **0**；`System/CMakeLists.txt` 无该头；仅 `audit/*.md` 文本提及。
- 结论：从不参与编译与链接，纯维护负担（误以为在用、误改无效果）。

### 1.2 UICore.h 两处 `#if 0` 死区

- 改前 1,243 行；`#if 0` 区块两处：**384–521**（`class UI_Surface` 及方法，138 行）、**813–1043**（`class UI_Widget` 体系，231 行），合计 **369 行**。
- 虽被预处理器丢弃，仍被 `UICore.cpp` 文本包含解析，存在 `#if/#endif` 配对风险（历史上有过不配对导致整头文件截断的构建失败），且极易被误当作可用 API。
- 结论：删除，保留 `UICore.h` 其余有效声明（875 行）。

### 1.3 SystemUI.c 大段 LVGL 注释

- 改前 336 行；**82–294** 行是一整段 `/* ... */` 注释，保存已废弃的 LVGL `keypad_read` 实现（**213 行**）。
- 文件有效代码仅 `g_key`/`g_ket_press`（`:77-78`）、`UI_Task`、`SystemUIInit()`（`xTaskCreate(UI_Task, ...)`）。
- 结论：删除注释块，文件降到 123 行。

### 1.4 System/KLib/CMakeLists.txt 死配置

- 142 行；`System/CMakeLists.txt:45` 的 `add_subdirectory(KLib)` 已被注释，该文件永不参与 CMake 配置；`System/KLib/tjpgdec` 有自己的 CMakeLists 并由别处加入构建。
- 结论：整文件删除；构建图不变。

### 1.5 未纳入本轮（保留或另案）

- `System/disable/`：磁盘上存在但**未被 git 跟踪**（被 ignore），无法作为提交内容删除。
- `System/VmMgr/CMakeLists.txt:4`、`System/LowLevelAPI/CMakeLists.txt:3`、`System/CMakeLists.txt:33`：审计列为「死目标/注释目标」，但语义与启用路径需单独确认，本轮不动以免误伤。
- `System/KLib` 其余文件、`stream_buffer.c`：不属「零引用死物」，本轮不动。

---

## 2. 修改

### 2.1 删除表

| 文件 | 删除量 | 语义 | 引用面证据 |
| :--- | :--- | :--- | :--- |
| `System/graphics/GuiLite.h` | 4,313 行（整文件） | 未使用的 mini-GUI 头 | 全仓 `#include` 零命中；非构建输入 |
| `System/KLib/CMakeLists.txt` | 142 行（整文件） | 被注释掉的子目录配置 | `System/CMakeLists.txt:45` 已注释该 subdirectory |
| `System/graphics/UICore.h` | 369 行（两处 `#if 0`） | `UI_Surface` / `UI_Widget` 影子类 | 区块全在 `#if 0` 内；有效引用为 0 |
| `System/graphics/SystemUI.c` | 213 行（:82-294 注释块） | 废弃 LVGL keypad 实现注释 | 整段在 `/* ... */` 内 |

### 2.2 UICore.h 删除方式（降序删除）

```
L = HEAD~1 版本按行切分
L[:812]  + L[1043:]     # 先删原 813-1043（231 行）
new[:383] + new[521:]   # 再删原 384-521（138 行）
```

删除后校验：行数 1,243→874（`wc -l`，含末行无换行即 875 个元素）；`#if/#endif` 嵌套 depth=0；全文件无 `if 0`。

### 2.3 SystemUI.c

仅删除 82–294 行注释块，其余逐字节保持（CRLF 不变）。

---

## 3. 证据

### 3.1 字节级零影响：固定 SOURCE_DATE_EPOCH 的 A/B

同一 `SOURCE_DATE_EPOCH=1700000000`（OP-038 的可复现构建口径），分别在改前 `f4446f6` 与改后构建：

| 指标 | 改前（f4446f6） | 改后（ad22dbe 工作树） |
| :--- | :--- | :--- |
| `build/System/ExistOS.sys` | 4,656,440 B | 4,656,440 B |
| sys sha256 | `BDE0DF23742D18EB865E9648CE5573626E490946B5CA47582818E08BFBABB2B7` | **同一值** |
| sys.elf text / data / bss | 4,651,899 / 4,532 / 27,856 | 同 |
| `System Symbol Hash` | 40948ec3 | 40948ec3 |

=> 被删内容 **100% 不进入镜像**（连符号表也不变）。

### 3.2 默认 clean 构建与 OP-042 对照

默认（无 SDE）clean 构建（`rm -rf build` → configure → build）：

| 产物/指标 | OP-042（f4446f6） | OP-040（ad22dbe） |
| :--- | :--- | :--- |
| `sys` 字节 | 4,656,384 | **4,656,384（0 B）** |
| sys sha256 | （时间戳不同不可比） | `389FB81B42E0C512AC65B6A0794AF6D0C823BB593392C8B58025B754FF21E7A8` |
| sys.elf text / data / bss / dec | 4,651,846 / 4,532 / 27,856 / 4,684,234 | **同** |
| `System Symbol Hash` | b8cea67b | **b8cea67b** |
| `rom.bin` / `OSLoader.sb` | 96,472 / 96,704 | **同**（loader 未改） |
| rom.elf text/data/bss/dec | 94,356 / 2,116 / 387,648 / 484,120 | 同 |

结论：运行期字节零变化；仅 `timestamp.h` 的 UTC 串使 `sys` sha256 每次构建不同（OP-038 已知）。

### 3.3 构建告警

clean build：**0 error / 9 warning**，9 条全部为 `Libs/src/khicas` 的 `ISO C++17 does not allow 'register'`（=既有基线，无新增）。

### 3.4 门禁

| 门禁 | 结果 | 关键证据 |
| :--- | :--- | :--- |
| EMU-02 `op040-final1` | **PASS** | 102 行串口；Booting 2 / SysBooting 1 / SYSTEM STATUS 1 / VM Enable 1；panic·timeout·psense·noSystem·interrupted 全 0；注入 `sys` 4,656,384 B、magic `EF E0 5A EF DE AF CD FE` |
| EMU-03 `op040-golden1` | **PASS** | 250 s、166 行串口、2 截图；`--schedule "f2@142,200,230" --golden-set desktop2 --diff-crop 22,190,553,409`；t=200/230 ratio **0.0000（0/116,289）** |
| C4-b `op040-c4b1` | **PASS** | 620 s、350 行串口、11 截图、8 distinct frames；串口 174 行 `KhiCAS STACK ADDR:02030eb0`、283 行 `Quit: enter home=0 on=1 shift=1 evt=3`、317 行 `Quit: done home=0 evt=3`；恢复帧 t=520/530/540/580/600 与 `out/emu03/golden/desktop2/shot-230.png` 在 crop 内 ratio **0.001462（170/116,289）= OP-009d 基线**；panic 0 |


---

## 4. 门禁清单（可复跑）

```bash
# 构建
rm -rf build
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/phase0/configure-ninja.ps1 op040-final-config.log
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/phase0/build-ninja.ps1 op040-final-build.log
# EMU-02
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/emu02/emu02.ps1 -Tag op040-final1 -SkipBuild -Seconds 90
# EMU-03
"C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe" out/emu03/emu03.py --tag op040-golden1 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600
# C4-b（KhiCAS 挂起/恢复 + 回归基线）
"C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe" out/emu03/emu03.py --tag op040-c4b1 --seconds 620 --schedule "130,200,f2@142,enter@195,230,enter@270,320,380,440,shift@490,esc@491,520,home@525,530,540,580,600" --diff-crop "22,190,553,409" --key-hold-ms 600
```

---

## 5. 风险与取舍

1. **纯删除**：三项删的是注释/未启用代码/非构建输入，运行时行为不可能变化；由 §3.1 字节级同哈希与 §3.2 同尺寸交叉证明。
2. **UICore.h 尾部不是死区的部分未动**：`UI_Window` 等历史注释/无效声明仍保留（其中 `widget_chains` 等成员本就被注释），本轮不做重构以免扩大风险面。
3. **SystemUI.c 的 LVGL 注释删除**：该文件有效逻辑只有 `SystemUIInit()` 创建 `UI_Task`；注释里引用的 LVGL 符号已不存在于构建。
4. **KLib/CMakeLists.txt 删除**：`System/KLib/tjpgdec` 的构建入口在别处，clean build 成功即为证据。
5. **脚本误删教训**：一次多行区间删除必须按行号**降序**执行，且删除后做 `#if/#endif` 嵌套与关键符号平衡校验；本次首轮因第二段区间索引错误导致 `#if 0` 未闭合、`UICore.cpp` 报 `SimpShell`/`console` 未声明，已 `git checkout` 回退后重做。
6. **可维护性收益**：维护面 **−5,037 行**，其中源码树 `GuiLite.h`（4,313）+ `UICore.h`（369）+ `SystemUI.c`（213）+ 死配置（142）。

---

## 6. 真机

- 固件镜像与 OP-042 逐字段相同（§3.2），**无新增真机验证项**；既有 D-32 等覆盖不受影响。

---

## 7. 回滚

```bash
git revert ad22dbe
```

或按文件恢复：

```bash
git checkout f4446f6 -- System/graphics/GuiLite.h System/KLib/CMakeLists.txt System/graphics/UICore.h System/graphics/SystemUI.c
```

---

## 8. 实施记录

- 补丁/校验脚本（仓外 `out/op040/`）：`patch_ui.py`（UICore.h/SystemUI.c 字节级降序删除）、`check_h.py`（嵌套平衡）、`base_build.sh`/`after_build.sh`（SDE A/B）、`final_build.sh`、`gates.sh`、`collect.py`（日志告警统计与产物哈希）。
- 日志：`out/phase0/op040-base-{config,build}.log`、`op040-after-build.log`、`op040-final-{config,build}.log`（均为 UTF-16）。
- 证据目录：`out/emu02/runs/op040-final1`、`out/emu03/runs/op040-golden1`、`out/emu03/runs/op040-c4b1`（EMU 目录在仓库外的 `out/`）。
- 提交：`ad22dbe`（4 文件 5,037 删除）；本设计文档 + TASKS/08/09 更新为文档提交。
