# OP-009d 阶段 3 设计：恢复（resume）后桌面残差修复

> 来源：OP-009 C4-b 验证（`audit/03-design-OP-009-C4C6.md` §14）发现「KhiCAS 退出/`SystemUIResume` 后桌面与 golden 存在稳定细线残差」。
> 仓库 `ExistOS-For-HP39GII`｜分支 `build-125-opt`｜HEAD `3d778d1`（开工时工作区干净）｜2026-11-30
> 阶段 3：只读源码，只写 `audit/`。

## 0. 结论摘要

1. 残差可复现且**只出现在恢复路径**：`probe1 t=242` ratio **0.0184**（2,138 px）、`run1 t=230/240` **0.0183**（2,126 px），而同一 run 的 `t=165`（挂起前桌面）**0.0000**；两次独立运行量级一致。
2. 差异高度集中：**LCD 行 y=374–377（全宽 504–512 px）+ 列 x=32/33**（另一次 x≈518），恰为窗口边框旁的**未被任何绘图原语覆盖的背景像素**。
3. 根因：`UI_Display::restoreBuffer()`（`UICore.h:150-155`）`pvPortMalloc` 后**没有初始化**，而构造函数（`UICore.h:56-70`）在 `memset(disp_buf,0xFF,...)` 后整屏 flush。挂起时 `releaseBuffer()` 释放缓冲；恢复时新缓冲中是堆残留，重绘只写“内容像素”，背景像素保持垃圾 → 被相邻行的 flush 一并推到 LCD。
4. 修复：M1 `restoreBuffer()` 分配成功后 `memset(0xFF)`；M2 新增 `invalidateAll()`（全行置脏）并在 `UI_Resume()` 调用，保证恢复后整屏重绘一次（32,512 B，单次 flush，< llapi 33 KiB 上限）。
5. 预计改动 2 文件约 +12/−0 行，RAM 0、ROM < 100 B、guest `sys` +几十 B；恢复路径每次多一次 memset（32 KiB）+ 一次整屏 flush。

## 1. 问题证据

- C4-b：`op009-c4b-probe1`（250 s）退出后 `t=242` 与 `desktop2/shot-200` 比值 0.0184；`op009-c4b-run1`（300 s）两循环均能回桌面，`t=230/240` 0.0183、第二循环 `t=299` 0.0068。
- 同 run `t=165`（ENTER 前）比值 0.0000 ⇒ 残差不是采样/时钟造成，是恢复后新绘制的差异。
- 像素定位（`crop 22,190,553,409`）：差异行 `y=374–377` 全宽 504–512 px，差异列 `x=32/33`（左侧边框内侧）与一次 `x≈518`（右侧边框内侧）；残差为**背景色带/边框旁 1–2 px**，与“未绘图背景=堆残留”一致。

## 2. 源码证据（当前 HEAD 行号）

| 位置 | 行为 |
| :--- | :--- |
| `System/graphics/UICore.h:56-70` | 构造函数：`pvPortMalloc` → `memset(disp_buf,0xFF,w*h)` → `drawf(整屏)`；建立“未绘制像素=0xFF 背景”的不变式 |
| `System/graphics/UICore.h:140-148` | `releaseBuffer()`：先 `flush_dirty()`，再 `vPortFree(disp_buf)`，`disp_buf=NULL`；挂起路径调用（`UICore.cpp:369-372`） |
| `System/graphics/UICore.h:150-155` | **`restoreBuffer()`：`pvPortMalloc` 后直接返回，没有 memset**（缺陷点） |
| `System/graphics/UICore.h:81-133` | `flush_dirty()`：按 `dirty_mask` 行段 flush，段数 ≤4 逐段 `drawf`，超限单并集；行范围受 `disp_h` 限制 |
| `System/graphics/UICore.cpp:369-376` | `UI_Suspend()` = flush + release；`UI_Resume()` = restore（无重绘标记） |
| `System/graphics/SystemUI.c:309-329`（GBK） | `SystemUIRefresh()`：延时 100 ms 后置 `UIForceRefresh=true`；`SystemUISuspend()`=vTaskSuspend+`ll_disp_begin_suspend`+`UI_Suspend`；`SystemUIResume()`=`UI_Resume`+`ll_disp_end_suspend`+vTaskResume+indicator+`SystemUIRefresh` |
| `System/graphics/UICore.cpp:363-367` | `UI_Refrush()` = `refreshWindow()` + `drawPage()` + `flush_dirty()`（强制刷新时执行） |
| `System/graphics/UICore.cpp:374-376` | `UI_Resume()` 仅 `restoreBuffer()`，不置脏、不重绘 |

⇒ 恢复后：新缓冲=堆残留；`refreshWindow/drawPage` 只写内容像素；相邻行 flush 时把残留背景一起推到 LCD → 细线残差。

## 3. 修复方案

### M1（根因修复）`restoreBuffer()` 初始化背景

```c
void restoreBuffer() {
    if (!disp_buf) {
        this->disp_buf = (uint8_t *)pvPortMalloc(disp_w * disp_h);
        this->disp_emergency = false;
        if (this->disp_buf) {
            memset(this->disp_buf, 0xff, (size_t)disp_w * disp_h); /* OP-009d */
        }
    }
}
```

### M2（保证整屏重绘）新增 `invalidateAll()` 并在 `UI_Resume()` 调用

```c
void invalidateAll() {                    /* OP-009d */
    if (!this->disp_buf) return;
    for (int i = 0; i < 4; i++) this->dirty_mask[i] = 0xFFFFFFFFu;
    this->dirty_any = true;
}
```

`UI_Resume()`：`uidisp->restoreBuffer(); uidisp->invalidateAll();`

flush 尺寸：整屏 256×127 = 32,512 B < `llapi.c` 的 33×1024 上限（`llapi.c:510`），单段 flush 一次 SWI；恢复不是热路径，开销可忽略。

**决策**：D1 采用 M1+M2（M1 修根因，M2 兜底“挂起期间 LCD 已被 KhiCAS 改写”的情况，确保恢复后整屏与初始桌面一致）；不做“记住恢复前缓冲内容”（KhiCAS 已覆盖屏幕，必须整屏重画）。

## 4. 预期收益与风险

- 正确性：C4-b B2 恢复后 ratio 0.0183→目标 **0.0000**（≤0.005 判据）。
- 成本：guest `sys` +约 40–80 B（memset 调用 + invalidateAll 循环）；RAM 0；恢复时多一次 32 KiB memset + 一次整屏 flush（≈1 次 SWI）。
- 风险：R1 恢复期间 flush 是否被闸门拦截 —— `llapi.c` 同步 flush（`block=true`）已由 OP-009c 放行，且 `UI_Resume` 后 `flush_dirty` 发生在 `ll_disp_end_suspend` 之后（`SystemUIResume` 顺序），安全；R2 若 `pvPortMalloc` 失败（OOM），`invalidateAll` 对 NULL 直接返回，行为与现状一致（`restoreBuffer` 不检查 NULL 是既有行为，保持不变）；R3 整屏 flush 与 OP-032 计数（`Flush`/`FlushKB`/`RectMax`）会各 +1/32/32512，属预期。

## 5. A/B 与门禁

1. 自然 A/B（已有）：修复前 `op009-c4b-probe1/run1` 恢复后 0.0183–0.0184；修复后再跑同 schedule，判据 ≤0.005（目标 0.0000）。
2. clean build：0 error / ≤9 warning（基线 9 条 KhiCAS `-Wregister`）。
3. EMU-02：PASS（标记齐全、panic/timeout/psense=0）。
4. EMU-03 golden：`142,f2@142,200,230,260` 稳定态 **0.0000**（确认正常桌面路径无回归）。
5. C4-b 复测：`f2@142` + 2 循环（enter→SHIFT/ON→HOME×4）+ `--diff-ref shot-200`，要求所有“回桌面”帧 ≤0.005，且 `Drops/Max/WaitTO` 不增长、无 barrier timeout、无 panic。
6. TEMP：本 OP 为自然 A/B（无需注入）；若需定位可在 `invalidateAll` 加临时计数，提交前清零。

## 6. 提交边界与回滚

- 分支 `opt/op-009d-resume-repaint`；**1 个固件 commit**：`System/graphics/UICore.h`（restoreBuffer memset + invalidateAll）、`System/graphics/UICore.cpp`（UI_Resume 调用，GBK 字节级编辑）；**1 个文档 commit**：本文档 §7 实施记录 + `audit/TASKS.md`。
- 回滚：`git revert <固件 commit>`（两文件），随后重跑 clean build + EMU-02 + EMU-03 golden + C4-b 复测。

## 7. 实施记录（2026-11-30）

- 分支 `opt/op-009d-resume-repaint`（自 `3d778d1`）；**固件 commit `235576b`** `disp: repaint full screen after resume (OP-009d)`（2 文件 **+15/−0**：`System/graphics/UICore.h` +14、`System/graphics/UICore.cpp` +1）。
- 改动：`restoreBuffer()` 分配成功后 `memset(this->disp_buf, 0xff, (size_t)disp_w * disp_h)`（恢复构造函数建立的“未绘制像素=0xFF”不变式）；新增 `UI_Display::invalidateAll()`（`dirty_mask[0..3]=0xFFFFFFFF`、`dirty_any=true`，NULL 直接返回）；`UI_Resume()` 在 `restoreBuffer()` 后调用 `invalidateAll()`，随后的 `UIForceRefresh → UI_Refrush` 把整屏（32,512 B，单段，< `llapi.c` 33 KiB 上限）重绘并 flush。

### 7.1 门禁数据

| 项 | 结果 |
| :--- | :--- |
| clean build（删 `build/`） | **0 error / 9 warning（=基线）**，13 s |
| `sys.elf` | text 5,267,731 / data 4,964 / bss 28,976 / dec 5,301,671；`ExistOS.sys` **5,277,196 B（+72）** |
| `rom.elf` / `rom.bin` / `sb` | 94,058 / 2,112 / 387,916 / **dec 484,086（不变，loader 未改）**；`rom.bin` 96,204、`sb` 96,432（均不变） |
| EMU-02 `op009d-final` | **PASS**（120 s，159 行；Booting 2/SysBooting 1/STATUS 2/VMEnable 1；panic、timeout、psense、noSystem、interrupted 全 0） |
| EMU-03 `op009d-golden` | **PASS**：`f2@142,200,230`，t=200/230 均 **ratio=0.0000**（crop 22,190,553,409） |
| C4-b `op009d-c4b-p1`（250 s） | `--diff-ref shot-200`：t=170 **0.0000**；t=228/242 **0.0015**（170 px，原 `probe1`/`run1` 为 **0.0183–0.0184**）⇒ ≤0.005 判据通过 |

### 7.2 残差说明与遗留

- 修复后仍余 **170 px（0.0015）**，全部位于屏幕列 x=32/33（即 LCD 面板左侧 x≈10/11 的 1–2 px 竖边），行分布从内容区顶部到 F 键栏上方；为“某边框/阴影在恢复重绘时未覆盖”的残余，**不再包含整行背景带**（原 0.0183 的主要成分已消失）。
- 该残余与 C4-b 退出稳定性无关（`memory error` 为 KhiCAS 侧既有问题，见 `03-design-OP-009-C4C6.md` §14）。登记 **V1**：如需 0.0000，下一轮可在 `invalidateAll()` 前额外把 `disp_buf` 全填 0xFF 后**先整屏 flush 一次**（当前实现是先重绘再 flush，若某元素依赖“首帧=背景”的绘制假设会留下一列差异）；或核对 `mainw->refreshWindow()` 的边框绘制范围是否覆盖 x=10/11。
- `dirty_mask[3]` 的 bit31 对应行 127（≥`disp_h`=127），`flush_dirty()` 行循环受 `disp_h` 限制，不会越界；无新增 RAM。

### 7.4 C4-b 多循环回归（2026-11-30）

| tag | schedule 摘要 | 结果 |
| :--- | :--- | :--- |
| `op009d-c4b-p1`（250 s） | enter@170/182 → shift@200/esc@201 → home×4@205–214 | 进入 KhiCAS、退出回桌面；t=228/242 **0.0015**（170 px） |
| `op009d-c4b-mc2`（300 s） | enter@165/178 → shift@200/esc@202 → home×5@210–222 | t=190 = KhiCAS 屏 0.1147；t=235/250 **0.0015**、golden verdict **PASS** |
| `op009d-c4b-mc1`（300 s，2 循环计划） | 第 1 循环 enter@165/177 → shift@195/esc@196 → home×4 | 进入成功但**退出失败**：t=230/240 仍为 KhiCAS 屏 0.2279、t=299 0.1474；无法在 300 s 内完成 2 完整循环 |

- 结论：修复后**每一次成功恢复**的桌面均稳定在 **0.0015**（原 0.0183–0.0184 的整行残差带消失）；共取得 **2 次独立成功挂起/恢复循环**（`p1` 与 `mc2`），数值完全一致。
- 退出可靠性（SHIFT+ON 后需连按 HOME；偶发丢键或 KhiCAS `memory error`）属既有 KhiCAS 键序问题，**非本 OP 引入**，登记 V1（同 `03-design-OP-009-C4C6.md` §14）；300 s 上限下单 run 最多 1–2 循环。

### 7.3 TEMP / 回滚

- 本 OP 使用**自然 A/B**（修复前后同 schedule 的 C4-b 恢复帧），未插入任何 TEMP 标记；`git grep -n "TEMP" -- System/graphics/UICore.h System/graphics/UICore.cpp` 无命中。
- 回滚：`git revert 235576b`（2 文件），随后重跑 clean build + EMU-02 + EMU-03 golden + C4-b 复测。


## 8. 2026-12-26 残差收尾（V1 关闭）

- 恢复帧残差 **170 px（0.001462）→ 0 px（0.0000）**，见 `audit/12-op009d-residual.md`。
- 根因 1：`enableFuncKey()` 把 `height` 从 127 缩到 96，恢复后的 `refreshWindow()` 只画到 y=95（左边框 y=96–126 与底边缺失）。修复：保留原 height。
- 根因 2：首次启动 `checkFS()` 的提示字形在 x=0 / y=109–110 残留（旧 golden 约 52 px）；`UI_Task` 在首次 `drawPage()` 前增加 `refreshWindow()`。
- 源码提交 `1e89c3a`（`System/graphics/UICore.h` / `UICore.cpp`，+8/−1）；golden `desktop2` / `e03-khicas-260` 已刷新并复验 0.0000。
