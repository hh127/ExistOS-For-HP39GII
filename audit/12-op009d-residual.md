# OP-009d 残差收尾：恢复帧 0.0015 → 0.0000（2026-12-26）

> 对象：`build-125-opt` @ `1e89c3a`（源码修复；随后 golden / docs 提交）
> 分支：`opt/op-009d-tail`（隔离 worktree 验证；已验证的源码补丁已合入 `build-125-opt`）
> 前置：`audit/03-design-OP-009d.md` §7.2 V1（恢复后残余 170 px，0.001462）

## 1. 结论

**C4-b 恢复帧残差 170 px（0.001462）→ 0 px（0.0000）**。两处独立根因均已定位并修复，无 TEMP 残留：

1. `UI_Window::enableFuncKey()` 把 `height` 从 127 缩到 `content_height+1=96`；`refreshWindow()` 使用 `height-1` 作为画框下界，所以恢复后的 `refreshWindow()` 只清/画到 y=95，y=96–126 的左边框与底边缺失（146 px 级别的主体残差）。保持原始 `height` 不缩即可。
2. 首次启动 `checkFS()` 在 x=0 用 `draw_printf(0, ...)` 输出提示/格式化文字；随后 `drawPage()` 的清屏从 x=1 开始（y=13–108），x=0 及 y=109–110 的提示像素永远未被清掉（旧 golden `desktop2`/`e03-khicas-260` 里约 52 px 的“虚线”）。在 `UI_Task` 里 `enableFuncKey(true)` 之后、首次 `drawPage(curPage)` 之前多调一次 `mainw->refreshWindow()`，让首次实页与恢复重绘都从干净背景开始；随之刷新 golden。

## 2. 源码改动（`1e89c3a`，2 files **+8/−1**）

- `System/graphics/UICore.h`：`enableFuncKey()` 删除 `this->height = this->content_height + 1;`，保留 `content_height = FUNCKEY_BAR_Y - WIN_DEFAULT_FONTSIZE` 的内容区收缩逻辑（窗口高仍 127）。
- `System/graphics/UICore.cpp`：`UI_Task` 在 `mainw->enableFuncKey(true);` 与 `drawPage(curPage);` 之间加入 `mainw->refreshWindow();`（清首次启动提示残影；此时 height 仍 127）。
- 回归到 `op009d-tail` worktree 的同一 diff：`out/final-delivery/op009d-tail-fix.patch`。

## 3. 验证（隔离 worktree build）

| 检查 | 结果 |
| :--- | :--- |
| 修复前（旧证据 `op009d-c4b-p1`） | 恢复帧 t=228/242：170 px、0.001462 |
| 仅修根因 1 后（`op009d-tail-fix1-c4b`） | 恢复帧 52 px、0.0004（全部为旧 golden 的提示残影；边框主体残差已消） |
| 两处都修 + 新 golden `op009d-tail-fix2-verify` | golden `desktop2` 3/3 帧 **0.0000**（changed 0/116,289），PASS；285 s、serial_lines 290 |
| 两处都修 + 新 golden `op009d-tail-fix2-c4b` | 进入 KhiCAS → SHIFT+ESC → HOME×4 → 回桌面：t=165/228/242 全部 **0.0000**；actions 9（f2@142、enter@170、enter@182、shift@200、esc@201、home@205/208/211/214）；serial_lines 547；markers 五项负向全 0（`SYSTEM STATUS`=7） |
| e03 golden 刷新后 `op009d-tail-e03-verify` | `e03-khicas-260` 4/4 帧 **0.0000**；315 s、serial_lines 607；KhiCAS 横幅帧仍为 `38bb176c…`（未受本次清理影响） |
| 编码门禁 / diff check | 改后复跑（见 §5）PASS |

- 新 golden：`desktop2` SHA-256：shot-200 `bcaa62a9…`、shot-230 `ff92171f…`、shot-260 `4ca2fea4…`；`e03-khicas-260`：200/230 `2371f20c…`、260 `e43280dd…`、300 `38bb176c…`（见 `verification/golden/manifest.json`）。
- 旧、新 golden 的差别恰好是 52 px（x=0 的 18×2 列 + x=178..185 的 16 px；hint residue）。
- 证据目录：`out/emu03/runs/op009d-tail-fix1-c4b`、`op009d-tail-golden-update`、`op009d-tail-fix2-verify`、`op009d-tail-fix2-c4b`、`op009d-tail-e03-update`、`op009d-tail-e03-verify`；日志 `out/final-delivery/op009d-tail-*.log`。

## 4. 主树（`build-125-opt`）clean 构建与门禁

- `SOURCE_DATE_EPOCH=1700000000` + `cmake --build build --clean-first --parallel 8`：**0 error / 9 warning**（同基线）。
- 产物：`ExistOS.sys` **4,658,640 B**，sha256 `670b05ef61c0430965a4b692c36d533ef94bf88a8d29b89e7ddaae5011bbe434`（大小与旧版相同，字节变化）；`rom.bin` 98,972 B / `79f3c2cd…`（不变）；`OSLoader.sb` 99,200 B；`sys.elf` text 4,654,099 / data 4,532 / bss 28,896 / dec 4,687,527；`rom.elf` 不变。
- 主树门禁（clean tree @ `a6dc518`，`git_dirty=false`）：
  - EMU-02 `op009d-main-emu02` **PASS**：90 s、143 行、Booting 2 / SystemBooting 1 / STATUS 1 / VMEnable 1；五项负向标记全 0、`no_access_invalid=true`。
  - EMU-03 `op009d-main-emu03` **PASS**：285 s、570 行、3 shots；golden `desktop2` t=200/230/260 全部 0.0000（changed 0/116,289）；负向标记全 0。
  - C4-b `op009d-main-c4b` **PASS**：250 s、548 行、actions 9（f2@142、enter@170/182、shift@200、esc@201、home@205/208/211/214）、t=165/228/242 对 `shot-200.png` 全部 0.0000；负向标记全 0。
  - 日志：`out/final-delivery/op009d-main-emu02.log`、`op009d-main-emu03.log`、`op009d-main-c4b.log`；结果：`out/emu02/runs/op009d-main-emu02/result.json`、`out/emu03/runs/op009d-main-emu03/result.json`、`out/emu03/runs/op009d-main-c4b/result.json`。
- 结论：修复只影响 `System` 显示重绘逻辑（不改 loader、不新增 RAM、无任务栈大对象）。

## 5. 收尾检查

```bash
python Script/check_encoding.py
git diff --check
```

- 结果：编码门禁 OK（见 `out/final-delivery/op009d-encoding.log`）；`git diff --check` exit 0。
- 未在真机运行（64 项真机项不因此关闭）；本次纯离线 EMU 结论。
- 回滚：`git revert 1e89c3a`（源码），再 `git revert <golden/docs commit>`（golden 需按 manifest 复原）。
