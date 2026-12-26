# OP-043 头文件自洽与键码/语言表单一定义（设计 + 实施记录）

> 分支：`opt/op-043-headers`（从 OP-041 文档提交 `e4ea618` 切出）。
> 范围：5 个已跟踪头文件修改 **+26/−276**，另新增 `include/KeyCodes.h` 96 行；无 `.c/.cpp`、无链接脚本、无 CMake 改动（include 路径由 OP-026 的根 `include_directories(./include)` 提供）。
> 固件提交：`4b35284`。文档提交见 `git log -1 -- audit/03-design-OP-043.md`。

---

## 1. 问题定义（源码证据）

### 1.1 三份键码枚举 + 守卫不互斥

| 文件 | 原行号 | 内容 | 守卫 |
| :--- | :--- | :--- | :--- |
| `System/drivers/keyboard.h` | 30–83 / 84–89 / 90–? / 94–? | `Keys_t`（51 键码）+ `Key_state_t` + `key_string_mode_t` + `sym_table_t` + 8 个键盘 API 声明 | `__KEYBOARD_H__` |
| `System/drivers/keyboard_gii39.h` | 32–86 / 88–93 / 94–? / 98–? | 与上一份**逐值相同**的四个枚举 + 同一组 API 声明（共 141 行） | `__KEYBOARD_GII39_H__` |
| `OSLoader/HAL/keyboard_up.h` | 42–94 | 第三份 `Keys_t`（HAL 侧） | `__KEYBOARD_UP_H__` |

- 两个 guest 头守卫不同名、内容重复：同一 TU 同时包含 `keyboard.h` 与 `keyboard_gii39.h` 必然触发 `redeclaration of enum`，只靠调用者不双含来回避。
- `keyboard_gii39.h` 被 `System/graphics/UI_Config.h:3` 以及大量 `System/applications/**` 直接包含；`keyboard.h` 被 `System/core/main.c:10`、`System/applications/user/khicas/porting.h:5` 包含。

### 1.2 与第三方 khicas 头守卫同名（本轮构建期暴露）

- `Libs/src/khicas/keyboard.h:1-2` 同样使用 `#ifndef __KEYBOARD_H__ / #define __KEYBOARD_H__`。
- khicas 编译单元（`kcasporing_gl.c`、`khicas_stub.cpp`）先经 `Libs/src/khicas/*` 包含链定义 `__KEYBOARD_H__`，随后 `System/drivers/keyboard.h` 的**整个主体被守卫跳过**，`KEY_ON`/`KEY_HOME`/`KEY_F1` 等全部不可见——这是既有隐患，本次头文件改造首次把它变成硬编译错误（见 §3.1）。

### 1.3 `UI_Config.h` 使用未包含的头

- `UI_Config.h:29-32` 的 `FUNCKEY_BAR_Y/X/WITDH` 直接展开 `LCD_PIX_H`/`LCD_PIX_W`，而这两个宏定义在 `System/graphics/SystemUI.h:4-5`；`UI_Config.h` 自身未包含 `SystemUI.h`，依赖调用者先包含。

### 1.4 `UICore.h` 不自包含

- `UICore.h` 只用 `#include "UI_Config.h"` / `"UI_Language.h"`（原 :3-4），但内联体使用：
  - `pvPortMalloc`（原 :58、:152、:426）→ 需 `FreeRTOS.h`；
  - `RAM_BASE + BASIC_RAM_SIZE`（原 :136）→ 需 `SysConf.h`；
  - `LCD_PIX_*` 等 UI 常量（原 :455 起多处）→ 需 `SystemUI.h`；
  - `memset`/`memcpy`/`strlen`/`calloc`/`size_t`/`uint32_t`（原 :423、:425-428、:467、:560-565、:749、:779）→ 需 `string.h`/`stdlib.h`/`stddef.h`/`stdint.h`。
- 目前靠 `UICore.cpp:4,16,18` 的包含顺序兜住；任何新 TU 直接包含 `UICore.h` 都可能失败。

### 1.5 语言表：头中定义全局变量

- `System/graphics/UI_Language.h:10-39` 在头文件中**定义** 21 个非 `static` 全局 `const char *`（`UI_Yes = "Y"`、`UI_No = "N"` … `UI_Enable_Mem_Swap`）。
- 当前仅 `UICore.cpp:18-20` 与 `calc_ui_HEAD.cpp:35-36` 包含它，后者不在任何 `CMakeLists.txt` 中，因此实际只有 1 个 TU，重复定义未爆发；一旦第二个 TU 包含即链接期 `multiple definition`。
- 同一头还被 `SET_LANG` 的 21 项重绑（`UICore.cpp:138-179`）使用，属“可运行时切换语言”的既有设计。

### 1.6 CN-only 文案（既有功能缺口，不属于本轮）

- `UI_Chinese.h:24-26` 的 `UI_FS_init1/2/3` 只有中文文案，却被 `UICore.cpp:1049/1050/1059` 无条件使用；`UI_Chinese.h:29` `UI_LANGUAGE_CHINESE_CN "中文"` 在语言菜单（`UICore.cpp:288`）使用，与 `"EN"` 组成有意双语文案。
- 补英文会改变首启提示/语言菜单的既有屏显，需连同 golden 截图基线变更，故本轮仅记录、不改。

---

## 2. 修改方案

### 2.1 文件表（最终 `git diff --numstat`）

| 文件 | 增 | 删 | 说明 |
| :--- | ---: | ---: | :--- |
| `include/KeyCodes.h`（新增） | 96 | 0 | 四个枚举的唯一来源 |
| `System/drivers/keyboard.h` | 4 | 86 | 守卫改名 `__SYSTEM_KEYBOARD_H__`；删四个枚举，改为 `#include "KeyCodes.h"`；保留键盘 ASCII 示意图与 8 个 API 声明（133 → 51 行） |
| `System/drivers/keyboard_gii39.h` | 5 | 137 | 改为 10 行兼容壳：保留原守卫名，仅 `#include "keyboard.h"`（141 → 10 行） |
| `OSLoader/HAL/keyboard_up.h` | 2 | 53 | 删第三份 `Keys_t`，改 `#include "KeyCodes.h"`；保留 HAL 函数声明/注释（117 → 66 行） |
| `System/graphics/UICore.h` | 12 | 0 | 补 `stdint/stddef/stdlib/string.h` + `FreeRTOS.h`/`SysConf.h`/`SystemUI.h`，置于 `UI_Config.h` 之前（874 → 886 行） |
| `System/graphics/UI_Config.h` | 3 | 0 | `keyboard_gii39.h` 之后补 `#include "SystemUI.h"`（35 → 38 行） |

### 2.2 `include/KeyCodes.h`（96 行，UTF-8 + CRLF）

- 守卫 `__KEY_CODES_H__`；内容从 `keyboard.h` **原样提取**，枚举值、顺序、尾哨（`KEY_ON = (10 << 3)`、`SYM_NUM`）逐字节一致——因此不改变任何键码数值。
- 定义：`Keys_t`（51 键）、`Key_state_t`（`KEY_PRESS`/`KEY_RELEASE`）、`key_string_mode_t`、`sym_table_t`（`SYM_XTPHIN`…`SYM_NUM`）。
- 由 guest `keyboard.h`、`keyboard_gii39.h`（间接）、OSLoader `keyboard_up.h` 三处共同包含，宏展开后与改造前完全等价。

### 2.3 守卫重命名（关键修复）

- `System/drivers/keyboard.h` 的 `__KEYBOARD_H__` → `__SYSTEM_KEYBOARD_H__`，使 guest 键盘头与 `Libs/src/khicas/keyboard.h` 的第三方守卫不再互相吞掉。
- 全仓再无其他文件定义/读取 `__SYSTEM_KEYBOARD_H__`；`keyboard_gii39.h` 保留自己的 `__KEYBOARD_GII39_H__` 作为兼容入口名。

### 2.4 兼容壳语义

- 保留 `System/drivers/keyboard_gii39.h` 文件名与守卫名（大量 app 直接包含该路径），正文仅 `#include "keyboard.h"`，杜绝第二份枚举。

### 2.5 自包含包含清单

- `UICore.h`：`stdint.h`、`stddef.h`、`stdlib.h`、`string.h`、`FreeRTOS.h`、`SysConf.h`、`SystemUI.h`，随后才是原有 `UI_Config.h`/`UI_Language.h`。
- `UI_Config.h`：`keyboard_gii39.h`、`SystemUI.h`。

---

## 3. 证据

### 3.1 首轮构建失败 → 三类根因（均已修复）

首次 clean 构建（`out/phase0/op043-sde-build.log`）**126 条 error**，按根因归为三类：

| # | 报错样例 | 根因 | 修复 |
| :--- | :--- | :--- | :--- |
| a | `keyboard.h:33: redeclaration of enum Key_state_t`、`SystemConfig.c` 经 `UI_Config.h:3 → keyboard_gii39.h:8 → keyboard.h` 触发 | 首版补丁只删了 `Keys_t`，`Key_state_t`/`key_string_mode_t`/`sym_table_t` 残留在 `keyboard.h`，与 `KeyCodes.h` 重复 | 删除残留 31 行枚举块（`out/op043/fix_kb.py`） |
| b | `kcasporing_gl.c:567: KEY_ON undeclared`、`khicas_stub.cpp:157: KEY_F1 was not declared` | `__KEYBOARD_H__` 与 `Libs/src/khicas/keyboard.h:1` 同名，System 头被第三方守卫跳过 | 守卫改名（§2.3） |
| c | `UICore.h:4: str does not name a type` | 注释正文出现 `mem*/str*`，`*/` 提前闭合注释 | 改为 `mem* / str*`（`out/op043/fix2.py`） |

修复后 clean 构建：**0 error / 9 warning**（9 条与基线完全相同，均为 `Libs/src/khicas` 的 ISO C++17 `register` 告警）。

### 3.2 SDE 逐字节一致（核心证明）

固定 `SOURCE_DATE_EPOCH=1700000000` 做 clean 构建（`out/op043/sde_build.sh`，日志 `out/phase0/op043-sde-config.log`、`out/phase0/op043-sde-build.log`；`KeyCodes.h` 转 CRLF 后重跑 `op043-sde-build2`）：

| 产物/字段 | OP-041 基线 | OP-043（本轮） |
| :--- | :--- | :--- |
| `build/System/ExistOS.sys` | 4,656,440 B | **4,656,440 B** |
| sys sha256 | `BDE0DF23…BABB2B7` | **`BDE0DF23742D18EB865E9648CE5573626E490946B5CA47582818E08BFBABB2B7`** |
| sys.elf text/data/bss/dec | 4,651,899 / 4,532 / 27,856 / 4,684,287 | **完全相同** |
| `System Symbol Hash` | `40948ec3` | **`40948ec3`** |
| `rom.bin` / `OSLoader.sb` | 96,472 / 96,704 | **96,472 / 96,704**（`rom.bin` sha `73FF50C9…` 不变） |

⇒ 枚举/守卫/包含关系的重组未产生任何代码或数据差异，纯编译期重构。

### 3.3 编码门禁（OP-041 引入）

- `include/KeyCodes.h` 必须先落成 **UTF-8 + CRLF**（新建时误为 LF，`out/op043/crlf.py` 已转换）；
- `python Script/check_encoding.py` → `encoding gate: OK (350 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)`。

### 3.4 门禁

| 门禁 | tag | 结果 | 摘要 |
| :--- | :--- | :--- | :--- |
| EMU-02 | `op043-final1` | **PASS** | 102 行串口；Booting 2 / SystemBooting 1 / STATUS 1 / VMEnable 1；panic/timeout/psense/noSystem/interrupted 全 0；注入 sys 4,656,440 B、sha `BDE0DF23…`、magic `EF E0 5A EF DE AF CD FE` |
| EMU-03 | `op043-golden1` | **PASS** | 250 s、166 行、2 截图、2 distinct frames；`--schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600`；t=200/230 ratio **0.0000（0/116,289）**；panic 0 |

---

## 4. 门禁复跑命令

```bash
# 编码门禁
python Script/check_encoding.py
# clean 构建（固定 SDE）
rm -rf build && export SOURCE_DATE_EPOCH=1700000000
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/phase0/configure-ninja.ps1 op043-sde-config.log
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/phase0/build-ninja.ps1 op043-sde-build.log
# EMU-02 / EMU-03
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/emu02/emu02.ps1 -Tag op043-final1 -SkipBuild -Seconds 90
python out/emu03/emu03.py --tag op043-golden1 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600
```

---

## 5. 风险与取舍

1. **头文件布局变化、产物零变化**：SDE 构建逐字节一致（§3.2），且枚举值/符号表（`Symbol Hash 40948ec3`）不变，故无运行时风险。
2. **`UI_Language.h` 的头中全局定义本轮保留**：改成 `extern` + 定义搬到 `.cpp` 会改变 `.data` 布局与符号，且当前只有一个 TU、无实际收益；留待 C++ 化/i18n 专项，风险已记录于本节而非隐藏。
3. **CN-only 文案未补英文**（§1.6）：属功能缺口，不在“编译期自洽”范围；补文案需同步 golden 截图基线。
4. **`keyboard_gii39.h` 变成转发壳**：若某些第三方 app 依赖其“自带一份枚举”的副作用（例如在不包含 `keyboard.h` 的 TU 里靠它拿到键码），现在由 `keyboard.h → KeyCodes.h` 完整提供，行为只会更一致。
5. **`KeyCodes.h` 落位 `include/`**：依赖 OP-026 引入的根 `include_directories(./include)`，guest 与 loader 两个目标都能解析；若该路径被移除会立即编译失败（而非静默）。
6. **守卫改名影响面**：全仓仅 `Libs/src/khicas/keyboard.h` 占用旧名，改名后其自身的 `KEYWAIT_*` 宏不受影响（两个头无宏交集）。

---

## 6. 真机待验

- 本轮为纯编译期重构，**无新增必须真机项**（`audit/09-device-pending.md` 保持 32 项）。
- 可选抽检 V-a：常规键盘路径（F1/F6、ON、方向键、SHIFT）在真机上无错键——用于确认键码来源统一后行为不变（EMU golden 已覆盖桌面与 KhiCAS 主路径）。

---

## 7. 回滚

```bash
git revert 4b35284
# 或仅回滚源码：
git checkout e4ea618 -- System/drivers/keyboard.h System/drivers/keyboard_gii39.h \
    OSLoader/HAL/keyboard_up.h System/graphics/UICore.h System/graphics/UI_Config.h && rm -f include/KeyCodes.h
```

---

## 8. 实施记录

- 分支 `opt/op-043-headers`，父提交 `e4ea618`（OP-041 文档）。
- 脚本（仓外 `out/op043/`）：`patch_op043.py`（主补丁）、`fix_kb.py`（删除残留枚举）、`fix2.py`（守卫改名 + 注释终止符）、`crlf.py`（KeyCodes.h 转 CRLF）、`sde_build.sh`（clean SDE 构建）、`gates.sh`（EMU-02/03）。
- 构建日志：`out/phase0/op043-sde-config.log`、`op043-sde-build.log`（首轮 126 error）、`op043-build2.log`、`op043-build3.log`（增量 0 error）、`op043-sde-build2.log`（CRLF 后重建，sha 不变）。
- 门禁产物：`out/emu02/runs/op043-final1`、`out/emu03/runs/op043-golden1`；`out/op043/gates.log`、`out/op043/emu03.log`。
- 提交：固件 `4b35284`（5 文件 +26/−276 + 新增 `include/KeyCodes.h` 96 行）；文档提交见文首。
