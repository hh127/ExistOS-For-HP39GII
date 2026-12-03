# OP-009f：显示批处理残留 flush 缺口（R1 阶段 4 实施记录）

- 来源：`audit/08-pr-review.md` P1-3（确认框不可见，OP-032 回归）、P1-4（SHIP 停机画面空白，降级为防御性）、P2-3（OP-009d 恢复白闪）。
- 基线：`build-125-opt` @ `664481e`（63 commits ahead `af62335`）。
- 分支：`opt/op-009f-display-flush`；固件 1 commit + 文档 1 commit。
- 用户授权：m02750「直接开始」（R1+R3）。

## 1. 问题定义

OP-032 引入批量绘制（`UI_Display::mark_rows()` 只置脏位，由 `flush_dirty()` 统一提交）。flush 点原本只覆盖「UI 主循环轮末 / suspend / OOM / Refrush」，凡**在 UI 主循环之外长出同步等待或直接改缓冲**的路径就不再提交像素：

1. **P1-3 确认框不可见**：`UI_Msgbox::show()`（`System/graphics/UICore.h:711-725`）先 `drawPage()` 画对话框，再 `do { key = ll_vm_check_key(); } while(!press)` **纯忙等**；该循环阻塞 UI 任务，唯一的周期 flush（`System/graphics/UICore.cpp:1351`）永远到不了。用户看不到「Delete File / Press ENTER to confirm.」却被要求按 ENTER。
2. **P1-4 停机画面**：`System/graphics/UICore.cpp:445-463` KEY_ON 分支 `ll_disp_begin_suspend()` 后画 Xcas Logo+Shutting down，再 `keyMsg()` 等松键，队列空期间返回并停在 `while(cpus==0);`；显式 flush 在其后，被批量推迟。
3. **P2-3 恢复白闪**：`UI_Resume()` 只 `restoreBuffer()+invalidateAll()`；`UIForceRefresh` 由 `drawPage()` 消费，但强制重绘要等 `cnt%45`（约 900 ms）→ 缓冲 0xFF 先被 `flush_dirty()` 推上屏，最后一行可能滞留。

## 2. 修改（2 文件 +14/−8）

- `System/graphics/UICore.h`（`UI_Msgbox::show()`）：进入模态轮询前**一次性** `disp->flush_dirty();`（注释说明批量延迟）；`do` 循环内加 `vTaskDelay(pdMS_TO_TICKS(20))` 让出 CPU（原纯忙等）。不做逐轮 flush，避免对话框打开期间每 20 ms 重复提交约 64 行 ×256 B。
- `System/graphics/UICore.cpp`：
  - `printf("Trig Power Off\n");` 后 `uidisp->flush_dirty();`（掉电前确定可见）；
  - `msgbox->setText("Please wait..."); drawPage(curPage);` 后 flush（延时过程可见）；
  - `UI_Resume()` 在 `invalidateAll()` 后置 `UIForceRefresh = true;`
  - UI 主循环把「`UIForceRefresh` 强制重绘 + `config_save()`」从 `cnt % 45` 块移到**每轮 `flush_dirty()` 之前**，保证恢复后先重绘整屏再首刷（白闪窗口 ≤20–40 ms）。
- GBK 文件用 latin-1 字节级脚本插入（`out/r1_patch.py`、`out/r1_show2.py`），未破坏编码/换行；`TEMP` 命中 0。

## 3. A/B 证据（仓外 `D:\github\HP39GLL\out\emu03\runs\`）

| 项 | 修复后 | 对照（修复关掉） | 结论 |
|---|---|---|---|
| 删除确认框（F2→F5→F5，t=255） | `op009f-dialog/shot-255.png`、`op009f-dialog2/shot-255.png` 均可见 “Delete File / Press ENTER to confirm.”（sha256 `7C5DD654…`） | `op009f-dialog-nofix/shot-255.png` 与 `shot-225.png`（文件管理器）逐字节相同（sha256 `AF47ADBB…`），无对话框 | P1-3 复现→闭环 |
| 停机画面（t=214） | `op009f-shutdown/shot-214.png` | `op009f-shutdown-nofix/shot-214.png`，**两版逐字节相同**（sha256 `A8F64156…`） | EMU 下不可复现（keyMsg 返回后轮末 flush 仍在模拟掉电前执行）→ P1-4 降级为防御性硬化，保留显式 flush 作为真机时序确定性 |
| 恢复无回归（C4-b） | `op009f-c4b`：t=160 桌面 `0.0000`、t=200 KhiCAS `0.2464`、t=240/255 恢复帧 `0.0015`（170 px = OP-009d 基线） | — | 无回归；白闪 ≤20–40 ms 无法截图，真机待验 |

## 4. 门禁（全部通过）

- clean build（删 `build/`）：**0 error / 9 warning（=KhiCAS 基线）11 s**；增量重建 0 error。
- EMU-02 `op009f-final3`：**PASS**（399 行；Booting 2 / System Booting 1 / SYSTEM STATUS 4 / VM Enable 1；panic、MTD timeout、psense、noSystem、interrupted 全 0）。
- EMU-03 `op009f-golden2`（250 s，`f2@142,200,230`，`--golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600`）：**PASS**，t=200/230 `ratio=0.0000`（0/116,289）。
- 说明：首次 `op009f-final` 出现 qemu 瞬时启动失败（serial 0 行、stderr 292 B、killed_alive=false；build 段仍 ok），同二进制重跑即 PASS，归因环境瞬时，非代码回归。

## 5. 尺寸

- `ExistOS.sys` 5,277,756 → **5,277,796（+40 B）**；`sys.elf` text 5,268,329 / data 4,964 / bss 29,024 / dec 5,302,317。
- loader 未改：`rom.elf` 94,167/2,112/387,804/**dec 484,083（=基线）**、`rom.bin` 96,316、`OSLoader.sb` 96,544。

## 6. 风险与副作用

- 对话框打开期间仅多 1 次局部 flush（约 64 行），静置后无重复流量；`vTaskDelay(20)` 使模态轮询不再独占 CPU。
- 每轮检查 `UIForceRefresh`（原 45 轮一次）多一次布尔判断与极少数情况下的整屏重绘+`config_save()`（仅在恢复瞬间为真）。
- 掉电 flush 增加 1 次同步 SWI（≤33,792 B 校验内），仅在 KEY_ON 路径。

## 7. 待验证（真机）

- V-a 停机画面在真实掉电时序下可见（EMU 无法取证）。
- V-b 恢复白闪是否消除（EMU 截图分辨率/时序不足；以代码顺序与 0.0015 无回归为间接证据）。
- V-c 对话框打开期间功耗/任务延迟影响（预计可忽略）。

## 8. 回滚

`git revert <固件 commit>` 即回到 `664481e` 行为（无配置开关、无数据格式变化）。

## 9. 实施记录

| 项 | 值 |
|---|---|
| 分支 | `opt/op-009f-display-flush`（自 `664481e`） |
| 固件 commit | 见 `git log`（`disp: flush pending batch before modal waits and at power-off (OP-009f)`） |
| 文档 commit | 本文件 + `audit/08-pr-review.md` §9 + `audit/TASKS.md` |
| 门禁证据 | `out/emu02/runs/op009f-final3`、`out/emu03/runs/op009f-golden2`、`out/emu03/runs/op009f-dialog2`、`op009f-dialog-nofix`、`op009f-shutdown(-nofix)`、`op009f-c4b` |
| 合并 | `git merge --ff-only` → `build-125-opt` |
