# 离线尾巴补做记录（2026-12-26）

> 对象：`build-125-opt` @ `2ba2f8c`（E-03 golden 入库提交；随后本文档 docs 提交）。
> 范围：`audit/10-final-delivery.md` §4 列出的离线可补项中完成两项——**E-03 golden 集入库**与 **OP-020 OOM 注入验证**；未改固件源码。

## 1. E-03 golden 集入库（`e03-khicas-260`）

- 入库：`verification/golden/e03-khicas-260/shot-200.png`（23,198 B，`9f556b2b…`）、`shot-230.png`（23,198 B，与 200 同像素）、`shot-260.png`（23,207 B，`e4cbf0b7…`）、`shot-300.png`（20,966 B，KhiCAS 横幅 `38bb176c…`）；`verification/golden/manifest.json` 增加该集 4 个条目（共 7 帧）。
- `verification/README.md` 已把“4 帧扩展集在仓外、不入库”改为仓内路径并给出复验命令。
- 仓内复验：`e03-shipped-r01`（315 s，`--schedule "f2@142,200,230,260,enter@265,300"`，`--golden-set e03-khicas-260 --diff-crop 22,190,553,409 --key-hold-ms 600`）→ **PASS**；`git_head=2ba2f8c`、`git_dirty=false`；serial_lines 685、shots 4、distinct 3、actions `f2@142`/`enter@265`；4/4 golden `match`、`ratio=0.0000`（changed 0/116,289）；负向标记全 0。
- 证据：`out/emu03/runs/e03-shipped-r01/result.json`；`audit/04-emu-harness-E01E02E03E06.md` §4.1 已记录。

## 2. OP-020 OOM 注入验证（TEMP，不提交）

### 2.1 方法

- 隔离工作树 `wt/op020-oom`（临时分支 `opt/op-020-oom-test`，基底 `2ba2f8c`），TEMP 注入**不提交**；注入 diff 归档在 `out/final-delivery/op020-oom-temp-negative.patch`。
- 注入点 A：`System/utils/test.cpp` 的 `testcpp()` 在 `vGL_Initialize()` 前临时置 `khicas_1bpp = 0`（进入 `vGL_Initialize` 的 `!khicas_1bpp` 分支）；失败返回时恢复 `khicas_1bpp = 1`。
- 注入点 B：`System/applications/user/khicas/kcasporing_gl.c` 的 `vGL_vscreen()` 在 `pvPortMalloc` 前临时 `return NULL`，并打印 `OP020 TEMP OOM: forced vGL_vscreen failure`（模拟该次分配 OOM）。
- 运行：`python verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op020-oom --tag <tag> --seconds 250 --schedule 'f2@142,175,enter@180,210,240' --key-hold-ms 600`（每次 250 s）。

### 2.2 修复后臂 `op020-oom-fixed`

- 构建：`sys` 4,658,696 B / sha256 `18b66571…`；`git_dirty=true`（TEMP 注入未提交，预期）；`git_head=2ba2f8c`。
- 串口出现 `OP020 TEMP OOM: forced vGL_vscreen failure` → `OP020 TEMP OOM: vGL_Initialize returned -1, returning to UI`；**无 System Panic、无 Access Invalid、无 fault**；serial_lines 540；markers 五项负向全 0。
- 截图 shot-175 → shot-210/240：进程从 KhiCAS 启动页返回同一菜单并继续刷新（无 Panic 画面，KhiCAS 未停留在未初始化状态）；说明 OOM 失败路径正常返回 UI，未执行对固定 VRAM 指针的 `vPortFree`。
- 结果：`out/emu03/runs/op020-oom-fixed/result.json`（verdict PASS；`inject.sys_sha256=18b66571…`）。

### 2.3 负向对照臂 `op020-oom-prefix-neg`

- 在同一 TEMP 注入上再临时加回修复前的 `vPortFree(screen_1bpp)`（`if (!vGL_vscreen())` 分支；对应 OP-020 改前 :571），重建 `sys` 4,658,704 B / sha256 `eab7e728…`。
- 同一 schedule、同一注入：串口第 427–428 行 `OP020 TEMP OOM: forced vGL_vscreen failure` → **`Access Invalid Address:01fffffc`**、`Area is not mapped.`、`DAB`；shot-210/240（PNG sha `abc8a196…`）显示 **`System Panic![MEMORY UNMAP]`**。
- **重要发现（验证链缺口，已补）**：该负向臂 `result.json` 的 `verdict` 仍是 **PASS**——运行时 EMU-02/EMU-03 的负向 marker 只列 `System Panic` 等 5 项，串口里没有字面 `System Panic`（panic 文案是屏幕上的 `System Panic![MEMORY UNMAP]`，串口是 `Access Invalid Address`），所以自动判据漏报。随后已把 `Access Invalid Address` 加入两个 gate 的默认失败判据并更新 README（§3、commit `baa8eb7`）。
- 本对照证明：注入的 OOM 确实会命中缺陷路径，修复后臂的“无 fault”不是注入未生效。
- 结果：`out/emu03/runs/op020-oom-prefix-neg/result.json`（verdict PASS 为假阴性，需按串口/截图人工判读）；TEMP 注入已从 main 工作树清除，临时工作树与分支已移除；主树无 TEMP 命中。

## 3. 验证链补丁：Access Invalid Address 失败判据（`baa8eb7`）

- 改动：`verification/emugii_gate.py` 的 `MARKERS` 新增 `Access Invalid Address`，`checks` 新增 `no_access_invalid`；`verification/emu03_visual.py` 的 `markers` 新增同名字段，verdict 增加 `markers["Access Invalid Address"] == 0` 条件；`verification/README.md` 的断言列表与说明同步更新。
- 提交：`baa8eb7`（仅 3 个 verification 文件，+9/−1；无固件源码改动）。
- 加强判据后的干净复跑（`git_dirty=false`，`git_head=baa8eb7`）：
  - EMU-02 `lead-tail-emu02` **PASS**：90 s、221 行；`checks.no_access_invalid=true`、markers 含 `Access Invalid Address`=0，其余负向标记 0。
  - EMU-03 `lead-tail-emu03` **PASS**：285 s、599 行、3 shots；golden `desktop2` t=200/230/260 全 0.0000；markers 含 `Access Invalid Address`=0，其余负向标记全 0。
- 回放核验：`op020-oom-prefix-neg/serial.log` 的 `Access Invalid Address` 计数 = 1（该旧 run 的 `result.json` 仍是当时判据下的 PASS；按新判据应为 FAIL）；`lead-final-emu02/03`、`e03-shipped-r01`、`op020-oom-fixed` 的 serial.log 均为 0，不会被新判据误杀。
- 证据：`out/emu02/runs/lead-tail-emu02/result.json`、`out/emu03/runs/lead-tail-emu03/result.json`、`out/final-delivery/tail-emu02.log`、`tail-emu03.log`。

## 4. 目前仍未做

- `audit/10-final-delivery.md` §4 的其余离线候选：~~OP-009d 0.0015 残差打磨~~（2026-12-26 收尾，见 `audit/12-op009d-residual.md`）、SB 可复现 `crypto_iv`（需真机 A/B）、~~CI 首跑（需推送）~~（2026-12-26 已通过，见 `audit/13-ci-first-run.md`）。
- 真机 64 项 D-01–D-64 不变。
