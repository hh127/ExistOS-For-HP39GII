# OP-009g：文件管理器刷新失败后的 UI 崩溃路径（R3 阶段 4 实施记录）

- 来源：`audit/08-pr-review.md` P1-2（`refreshDir()` 失败路径不复位 `*filesCount`，随后 `drawPage()` 解引用 NULL）。
- 基线：`build-125-opt` @ `0925617`（65 commits ahead `af62335`）。
- 分支：`opt/op-009f-r3-refreshdir`；固件 1 commit + 文档 1 commit。
- 用户授权：m00085「那你的建议来」（无真机推进路线）。

## 1. 问题定义

OP-008b（`8865f62`）在 `refreshDir()` 开头先 free 并置 NULL `dirItemNames` / `dirItemInfos`，再调用 `f_opendir` / `f_readdir`（`System/graphics/UICore.cpp:1128` 起，数组释放后紧跟 `f_opendir` 于 `:1149`）。

若 `f_opendir` 或 `f_readdir` 失败，函数直接返回，**`*filesCount` / `*pageNow` / `*pageAll` / `*selectedItem` 仍保持上一个目录的值**。所有调用点都紧随 `drawPage(curPage)`（`:547/:569/:652/:697/:712/:801` 附近），而 `drawPage()` 的 case 2 用 `*filesCount > 0` 决定是否遍历 `dirItemInfos` / `dirItemNames` → 解引用 NULL → UI 任务 HardFault；`pUITask` 无人重建，界面永久挂死。

触发条件（真机）：删除正在浏览的目录、刷新时 SD 卡拔出、FAT 错误等 `f_opendir`/`f_readdir` 返回非 `FR_OK` 的场景。

## 2. 修改（1 文件 +11/−0）

`System/graphics/UICore.cpp`（GBK 文件，按字节级脚本 `out/r3_patch.py` 插入，未破坏编码/CRLF；`TEMP` 命中 0）：

1. `refreshDir()` 释放数组之后、`f_opendir` 之前，统一复位目录状态并说明原因（`:1141-1147`）：
   ```c
   /* OP-009g(R3): the item arrays were just released.  Until the refresh
      succeeds a stale *filesCount would make drawPage() read through a
      NULL/dangling array, so report an empty directory instead. */
   *filesCount = 0;
   *pageNow = 1;
   *pageAll = 0;
   *selectedItem = 1;
   ```
2. `drawPage()` 的 `case 2` 开头加防御式早退（`:342-344`）：
   ```c
   if ((dirItemNames == NULL) || (dirItemInfos == NULL)) {
       break; /* OP-009g(R3): never dereference a failed refresh. */
   }
   ```

两处职责不同：复位把「失败后的可见状态」定义成空目录；防御早退保证即使将来出现新的调用顺序（数组为 NULL 而计数非 0），也绝不解引用。

## 3. A/B 证据（仓外 `D:\github\HP39GLL\out\emu03\runs\`、`out\emu02\runs\`）

| 项 | 结果 | 说明 |
|---|---|---|
| 强制刷新失败注入（修复后） | `op009f-r3-tempA` / `op009f-r3-tempB` 均 **PASS**：265 s、1043 / 999 行串口、`SYSTEM STATUS` 15 次、panic 0；键序 f2@142 → f5@205 → f5@235 → enter@245 | 用 `TempFail_OP009F_R3=1` 让 `f_opendir` 失败（`out/r3_tempa.py` 注入、`out/r3_clean.py` 清除，源码无残留）。UI 未挂死、可继续响应按键 |
| 修复前对照 | 仅代码路径推导（P1-2 分析：`*filesCount` 保持旧值 → case 2 解引用 NULL → HardFault） | 未单独构建「关掉修复」的脏树镜像：崩溃点确定且修复最小，回滚路径明确 |
| 正常路径无回归 | `op009f-r3-golden3`：250 s，`f2@142,200,230`，`--golden-set desktop2 --diff-crop 22,190,553,409`，golden set `desktop2` 两帧 `ratio=0.0000`（0/116,289） | 与 R1 `op009f-golden2` 同参数、同结果 |
| 启动闭环 | `op009f-r3-final6`（EMU-02）：**PASS**，110 行串口；Booting 2 / System Booting 1 / SYSTEM STATUS 1 / VM Enable 1；panic、MTD timeout、psense、noSystem、interrupted 全 0 | 新二进制（`sys_sha256 99cecf19…`）|

## 4. 门禁（全部通过）

- clean build：**0 error / 9 warning（=KhiCAS 基线）**；`ExistOS.sys` = 5,277,860 B。
- EMU-02 `op009f-r3-final6`：PASS（见 §3）。
- EMU-03 `op009f-r3-golden3`：PASS，t=200/230 两帧 `0.0000`（0/116,289）。
- 环境注记（ENV-04 变更，非代码问题）：本机 `C:\msys64` 已不存在，`out/phase0/build.ps1` 的 Unix Makefiles 生成器报 `C:/msys64/usr/bin/make.exe` 不存在。改用 **Ninja** 生成器构建：`cmake -S . -B build -G Ninja -DCMAKE_MAKE_PROGRAM=<pyninja>` + `ninja -C build -j8`；`Script/sys_ld.script:67` 的 `INCLUDE "../../fonts/fonts_hzk16s.ld"` 依赖链接 CWD，Ninja 下用仓外 junction `D:\github\HP39GLL\fonts` → 仓库 `fonts/` 满足，构建后即移除 junction。QEMU 直跑还缺 glib/pixman DLL，已把 `D:\tools\existos-dev\EmuGII\build\EmuGii\bin\*.dll`（15 个）复制到 `D:\tools\existos-dev\EmuGII\build\qemu\build\`（工具目录，不在仓库内）；未修时 EMU-02 `op009f-r3-final4/5` 现象为 serial 0 行、stderr 0 B，属环境而非固件回归。
- 尺寸哈希注记：`System/CMakeLists.txt:95-107` 每次构建写入 UTC 时间戳，`sys` 字节数不变但 sha256 每构建必变；证据记录以运行目录内 `result.json` 的 `sys_sha256` 为准。

## 5. 尺寸

- `ExistOS.sys` 5,277,796 → **5,277,860（+64 B）**；`sys.elf` text 5,268,393 / data 4,964 / bss 29,024 / dec 5,302,381。
- loader 未改：`rom.elf` dec **484,083（=基线）**、`rom.bin` 96,316、`OSLoader.sb` 96,544。

## 6. 风险与副作用

- 刷新失败时界面显示「空目录」并把页码/选中项重置到第 1 页：这是失败后的**降级显示**，下一次成功刷新会重新填充列表；代价是失败瞬间失去原选中项（远小于崩溃）。
- `drawPage()` 早退期间该帧不重绘（沿用上一帧像素），覆盖窗口仅限「数组已释放且刷新失败」的瞬间，正常路径不触发。
- 无新增内存/栈开销（4 条赋值 + 1 个空指针判断）；无配置开关、无数据格式变化。

## 7. 待验证（真机）

- V-a：SD 卡拔出 / 删除正在浏览目录 / FAT 错误后，UI 不挂死，显示空目录并可继续返回桌面。
- V-b：失败后重新插卡或返回上级再进入，列表与选中项恢复正常。
- V-c：频繁 `f_opendir` 失败的极端场景下，是否出现「每次刷新都跳回第 1 页」的观感抖动（预期仅在真正失败时发生）。

## 8. 回滚

`git revert <固件 commit>` 即回到 `0925617` 行为（无配置开关、无数据格式变化）。

## 9. 实施记录

| 项 | 值 |
|---|---|
| 分支 | `opt/op-009f-r3-refreshdir`（自 `0925617` = `build-125-opt` 同点） |
| 固件 commit | 见 `git log`（`disp: reset dir state on failed refresh and guard drawPage (OP-009g/R3)`） |
| 文档 commit | 本文件 + `audit/08-pr-review.md` §6/PR 判断 + `audit/TASKS.md` |
| 门禁证据 | `out/emu02/runs/op009f-r3-final6`、`out/emu03/runs/op009f-r3-golden3`、`out/emu03/runs/op009f-r3-tempA`、`op009f-r3-tempB` |
| 合并 | `git merge --ff-only` → `build-125-opt` |
