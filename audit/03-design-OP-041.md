# OP-041 编码治理：源文件统一 UTF-8 与显式字符集契约（设计 + 实施记录）

- 分支：`opt/op-041-encoding`（父提交 `8fd911e` = OP-040 文档提交）
- 改动：固件 4 文件 + 新增门禁脚本（2 个源文件转码、CMake 字符集成对选项、CI 步骤、Script/check_encoding.py）
- 性质：可维护性 / 工具链行为契约；**运行行为逐字节不变**（见 §3.2）

## 1. 问题定义

### 1.1 树内混有两种源码编码

改前全仓扫描（排除 `Libs/`、`System/KLib/`、`build/`、`out/`）覆盖 420 个第一方源文件：413 个 UTF-8/ASCII，2 个 GBK（另有 5 个未参与构建的 `System/emu48/core/*.h`，属 T3 排除区）。

| 文件 | 改前大小 | 行数 | GBK 内容 |
| :--- | ---: | ---: | :--- |
| `System/graphics/UI_Chinese.h` | 1,567 B | 49 | 29 行中文字符串字面量（如 `"应用|终端| | |文件|设置|"`、`"是"`） |
| `System/graphics/UICore.cpp` | 47,864 B | 1,394 | 11 行 GBK 中文注释 |

包含链：`UI_Chinese.h` ← `UI_Language.h:2` ← `UICore.h:4`。即该 GBK 头会随 `UICore.h` 进入**所有**包含 UI 头的翻译单元，而不只是 `UICore.cpp`。

### 1.2 编译器从未被显式告知字符集

- `System/CMakeLists.txt:67-74` 的 `target_compile_options(sys.elf PRIVATE ...)` 中没有任何 `-finput-charset` / `-fexec-charset`；全仓 CMake 文件 grep 零命中。
- 改前 `UICore.cpp` 的实际编译命令（`build/build.ninja`）为：`-O3 -DNDEBUG -std=gnu++2a -mtune=arm926ej-s -mcpu=arm926ej-s -mlittle-endian -mfloat-abi=soft -marm -Os -pipe -DHP39 -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti`，无字符集选项。
- 因此 GBK 字面量能正确进入镜像，完全依赖 GCC 10.3 在默认 `-finput-charset=UTF-8` 下**对非法 UTF-8 字节原样透传**这一未文档化行为。工具链升级、换编译器或启用更严格诊断时，UI 中文串可能静默变乱码或直接编译失败。

### 1.3 为什么不能只给 GBK 文件加 `-finput-charset=GBK`

实测按源文件加 GBK 输入字符集失败：`UICore.cpp` 的包含链**同时**含 GBK 文件（`UI_Chinese.h`）与 UTF-8 文件（`UI_Config.h`、`UICore.h`、`keyboard.h` 等），`-finput-charset=GBK` 会把整条链按 GBK 解码，UTF-8 中文注释随即成为非法 GBK：

```
System/graphics/UICore.cpp:14:28: error: failure to convert GBK to UTF-8
System/graphics/UI_Config.h:3:28: error: failure to convert GBK to UTF-8
System/graphics/UICore.cpp:22:26: error: failure to convert GBK to UTF-8
... （out/phase0/op041-build1.log 中大量此类错误）
```

结论：**一个翻译单元只能有一种输入编码**。要显式化字符集，必须先把源码树统一为 UTF-8，再在执行字符集一侧保持 GBK 输出。

### 1.4 换行与编码没有门禁

仓库事实是 420/420 源文件 CRLF、无混合换行；但此前只存在于审计记录中，没有 CI 或构建期检查。编辑器默认写 LF 会把整文件 diff 化，并可能被补丁脚本误处理。

## 2. 修改方案

### 2.1 源文件统一为 UTF-8（保留 CRLF）

| 文件 | 改前字节 | 改后字节 | 变更行 |
| :--- | ---: | ---: | ---: |
| `System/graphics/UICore.cpp` | 47,864 | 47,959 | 11 行（GBK→UTF-8 注释） |
| `System/graphics/UI_Chinese.h` | 1,567 | 1,705 | 29 行（GBK→UTF-8 字面量） |

转码用字节级脚本 `out/op041/convert.py`：严格 GBK 解码 → UTF-8 编码，逐项断言 无 BOM、无混合换行、行数不变、CRLF 数不变、只有含非 ASCII 的行发生变化。转码后 `git diff --check` 干净，diff 只落在上述行。

### 2.2 在目标级显式声明字符集（成对出现）

`System/CMakeLists.txt` 在 `target_compile_options(sys.elf ...)` 之后新增（+7 行）：

```cmake
# OP-041: pin the source and execution charsets explicitly instead of relying on
# toolchain defaults. Every firmware source is UTF-8 (gate: Script/check_encoding.py),
# but the LCD font renderer indexes glyphs by GBK, so the execution charset stays
# GBK: graphics/UI_Chinese.h literals must keep emitting GBK bytes. The pair must be
# changed together (UTF-8 input without GBK output, or the reverse, garbles the UI).
target_compile_options(sys.elf PRIVATE -finput-charset=UTF-8 -fexec-charset=GBK)
```

- 选目标级而非单文件级：`UI_Chinese.h` 经 `UICore.h` 进入多个翻译单元；若只给 `UICore.cpp` 加 GBK 输出，其余 TU 会把同一批字面量按 UTF-8 再复制一份，既增大镜像又造成 哪份拷贝生效 的歧义。
- 选执行字符集 GBK 而非 UTF-8：显示层按 GBK 编码索引字库（`System/graphics` 字模与 VRAM 文本路径沿用既有口径），保持 GBK 输出即保持既有屏幕字节。

### 2.3 新增编码/换行门禁脚本

新增 `Script/check_encoding.py`（纯 ASCII 源），检查项：

1. 对 `System/`、`OSLoader/`、`include/`、`Script/` 与根级 `CMakeLists.txt`/`toolchain.cmake` 的所有已跟踪源文件（`.c/.h/.cpp/.hpp/.cc/.cmake/.script`，排除 `Libs/`、`System/KLib/`、`System/emu48/`）：必须 CRLF-only 且可 UTF-8 解码；
2. `System/CMakeLists.txt` 必须同时含 `-finput-charset=UTF-8`、`-fexec-charset=GBK` 与 `UI_Chinese.h` 字样（防止成对选项被单边删除后无人察觉）；
3. `UI_Chinese.h` 只能被 `System/graphics/UI_Language.h` 包含（防止再出现第二条 GBK 语义扩散路径）。

本地输出：`encoding gate: OK (350 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)`。

### 2.4 CI 接入

`.github/workflows/build.yml` 在 Initialize submodules 之后新增一步（+2 行）：

```yaml
    - name: Check source encoding and line endings
      run: python3 Script/check_encoding.py
```

放在构建前：编码/换行问题在编译前失败，不浪费工具链安装与编译时间。

## 3. 证据

### 3.1 工具链字符集语义实测（`out/op041`）

| 探测 | 编译选项 | 字面量在汇编中的字节 | 结论 |
| :--- | :--- | :--- | :--- |
| UTF-8 源 + 默认 | 无 | UTF-8 字节（E6 98 AF ...） | 默认执行字符集 UTF-8 |
| UTF-8 源 + 显式 | `-finput-charset=UTF-8 -fexec-charset=GBK` | GBK 字节（D3 A6 D3 C3 ...） | **UTF-8→GBK 转换可用**，与既有镜像字节一致 |
| GBK 源 + 默认 | 无 | GBK 字节（原样透传） | 依赖未文档化行为（问题根源） |
| GBK 源 + 成对 GBK | `-finput-charset=GBK -fexec-charset=GBK` | GBK 字节 | 单文件可行，但整条包含链混合编码失败（§1.3） |

### 3.2 可复现构建：改后镜像与 OP-040 基线逐字节相同

固定 `SOURCE_DATE_EPOCH=1700000000` clean build（日志 `out/phase0/op041-sde-config.log`、`out/phase0/op041-sde-build.log`）：

| 产物/字段 | OP-040 SDE 基线 | OP-041 改后 | 判定 |
| :--- | :--- | :--- | :--- |
| `build/System/ExistOS.sys` | 4,656,440 B / `BDE0DF23742D18EB865E9648CE5573626E490946B5CA47582818E08BFBABB2B7` | 4,656,440 B / 同 sha | **完全一致** |
| `sys.elf` text/data/bss/dec | 4,651,899 / 4,532 / 27,856 / 4,684,287 | 同左 | 一致 |
| `System Symbol Hash` | `40948ec3` | `40948ec3` | 一致 |
| `build/OSLoader/rom.bin` | 96,472 B | 96,472 B | 一致 |
| `build/OSLoader/OSLoader.sb` | 96,704 B | 96,704 B | 一致 |
| 构建告警 | 0 error / 9 warning（=基线，khicas register） | 0 error / 9 warning | 一致 |

⇒ 转码 + 显式字符集对镜像**零字节影响**：UTF-8 源码经 `-fexec-charset=GBK` 生成的 GBK 字节与改前透传字节完全相同。

### 3.3 门禁脚本先红后绿

首次运行脚本时（CMake 选项尚未加入）报 5 条 FAIL（缺 4 个字符集字样 + `graphics/UICore.cpp`）；补齐配置后输出 OK。证明门禁确实能失败，不是空跑。

### 3.4 EMU 门禁结果

- **EMU-02 `op041-final1` PASS**：100 行串口；Booting 2 / SystemBooting 1 / STATUS 1 / VMEnable 1；panic·timeout·psense·noSystem·interrupted 全 0。注入 sys 4,656,440 B、sha `BDE0DF23...`、magic `EF E0 5A EF DE AF CD FE`。目录 `out/emu02/runs/op041-final1`。
- **EMU-03 `op041-golden1` PASS**：250 s、187 行串口、2 截图；t=200/230 ratio **0.0000（0/116,289）**；markers Booting 2 / System Booting 1 / SYSTEM STATUS 2 / VMEnable 1；panic·timeout·psense·noSystem·interrupted 全 0；目录 `out/emu03/runs/op041-golden1`。

## 4. 门禁

1. `python3 Script/check_encoding.py`；
2. clean build：`rm -rf build` + configure + build（0 error / 9 warning）；
3. SDE 复现：`SOURCE_DATE_EPOCH=1700000000` 构建 sha 等于 §3.2；
4. EMU-02 冒烟：`out/emu02/emu02.ps1 -Tag op041-final1 -SkipBuild -Seconds 90`；
5. EMU-03 视觉回归：`out/emu03/emu03.py --tag op041-golden1 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600`。

## 5. 风险与取舍

1. `-fexec-charset=GBK` 作用于 `sys.elf` 全目标的字符串字面量：已扫描确认 sys.elf 源文件中只有 `UI_Chinese.h` 含非 ASCII 字面量（其余非 ASCII 均在注释里），不存在其他字面量被意外转成 GBK 的情况。
2. `OSLoader` 目标未改动，仍用默认 UTF-8 执行字符集；其 `OSLoader/start.c:729,1001` 的 `"°C"` 字面量保持 UTF-8 字节，与改前一致。
3. 7 个固件源文件带 UTF-8 BOM（`OSLoader/HAL/FTL_up.c`、`OSLoader/LowLevelAPI/llapi.c`、`OSLoader/VmMgr/vmMgr.c`、`OSLoader/msc_disk.c`、`OSLoader/vectors.c`、`System/applications/user/khicas/kcasporing_gl.c`、`System/applications/user/khicas/khicas_stub.cpp`）：GCC 接受 BOM，属既有状态；本轮不在门禁中禁止，记为后续可选清理项。
4. 今后若 sys.elf 新增非 ASCII 字面量，必须保证可表示为 GBK（门禁只能检查编码/换行，无法判断语义，需评审配合）。
5. 转码只改 2 个文件、40 行，diff 可逐行审阅；运行行为由镜像 sha 证明不变。

## 6. 真机影响

本项为构建口径治理，镜像逐字节不变，**真机无新增验证项**（`audit/09-device-pending.md` 计数保持 32）。可选观察：中英文界面切换后文字显示正常（既有 UI 项已覆盖）。

## 7. 回滚

```bash
git revert <FW_COMMIT>   # 恢复 GBK 源文件、删除 CMake 选项、删除门禁脚本与 CI 步骤
```

或仅回滚 CMake/CI 而保留 UTF-8 源（不推荐：会失去显式契约）。

## 8. 实施记录

- 分支 `opt/op-041-encoding`，父提交 `8fd911e`。
- 仓外脚本（`out/op041/`）：`convert.py`（转码）、`gbk_test.cpp`/`u8_test.cpp`（工具链探测）、`scan_literals.py`（非 ASCII 字面量扫描）、`readlog.py`（UTF-16 构建日志解析）、`gates.sh`（门禁批跑）。
- 构建日志：`out/phase0/op041-sde-config.log`、`out/phase0/op041-sde-build.log`；被否决的 GBK 输入尝试日志 `out/phase0/op041-build1.log`。
- 门禁产物：`out/emu02/runs/op041-final1`（PASS）、`out/emu03/runs/op041-golden1`（PASS，t=200/230 0.0000）。
- 首轮 EMU-03 以同命令 rc=2 且未建 run 目录（参数层异常），重跑 rc=0；门禁结论以重跑为准。
