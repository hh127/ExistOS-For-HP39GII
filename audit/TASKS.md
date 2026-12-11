# ExistOS 固件与模拟器优化任务看板（纯净上游分支）

> **说明**：本文件为动态进度看板，由 DeepSeek Harness 在每轮任务/批次结束时同步更新。所有规则与硬约束见根目录 `AGENTS.md`。
> **写权限边界（阶段 0–4）**：阶段 3 及以前仅允许写 `audit/` 下的 Markdown；**阶段 4 起按设计文档改动固件源码**（必须独立分支 `opt/op-*`、单点单提交、固件与模拟器改动分开）。构建产物只写 Git 忽略的 `build/`；构建/冒烟日志与脚本写仓库外 `D:\github\HP39GLL\out\phase0\`（阶段 4 A/B 证据在 `out/phase4/`）。**`upstream/build-125` 分支保持零改动**。

---

## 当前状态

- **当前分支 / Commit**：`build-125-opt` / **`ad22dbe`**（+ 本记录 docs）（**91 commits ahead** of `af62335` = 32 既有 + 阶段 5 设计 docs `d2b32ba` + OP-009c `8a181fe` + OP-039 `99eff8e`/`69ad475`/`c468c62` + `2a2d6d6` + OP-010 `8ded3af` / 回退 `9281348` / `c3a4e57` + OP-032 `d915de5`/`e1de985` + OP-010b `aa80359` + OP-007 `c2b2af6`/`1054438` + OP-009d `235576b` + 收口/实测/PR v4 docs + OP-009e 设计 `29a615b` + OP-009e 实施 `8865f62` + OP-009e 记录 `cff64fb` + PR v5 docs `8fac7d5` + 评审 docs `664481e` + OP-009f `2bdf865` + OP-009g `7892e7b` + OP-009h `617d17a` 及本次 docs（R4 记录 + device-pending 更新）+ OP-009i `753d268` 及本次 docs（R5a 记录 + device-pending 更新）+ OP-009j `b334e0f` 及本次 docs（R5b 记录 + device-pending 更新）+ OP-025 `9aac045` 及本次 docs（OP-025 记录）+ OP-028 `e352266` 及本次 docs（OP-028 记录）+ OP-038 `70c5e67`/`9473519` 及本次 docs（OP-038 记录）+ OP-027 `3f5b14b` 及本次 docs（OP-027 记录）+ OP-037 `9b55ed5` 及本次 docs（OP-037 记录）+ OP-026 `fbb2435` 及本次 docs（OP-026 记录）+ OP-042 `aeca819` 及本次 docs（OP-042 记录）+ OP-040 `ad22dbe` 及本次 docs（OP-040 记录）；`tag build-125` 与 `upstream/build-125` 仍指 `af62335`，零改动）
- **当前所处阶段**：**阶段 5 实施中 —— OP-009c、OP-039 已完成并合并；OP-010 曾因 EMU-03 门禁发现 guest panic 回退（§14），现已由 **OP-010b** 修复并重新合并（掩码对齐根因，§15）；OP-032 已完成并合并（2 固件 commit + EMU-02/EMU-03 双门禁，见 §14）；**OP-007 已完成并合并**（私有 32 KiB DAT + VROM 128 页 + offset/短读写加固，见 §13）；**`OP-009 C4-b/C5/C6` 验证已完成**（C5/C6 注入闭环 PASS；C4-b 恢复后残差 0.0183–0.0184 待 OP-009d，见 `03-design-OP-009-C4C6.md` §14）**；**OP-009d 已完成并合并**（恢复整屏重绘：C4-b 恢复残差 0.0183–0.0184→**0.0015**，EMU-03 golden 0.0000，见 `03-design-OP-009d.md` §7）；**阶段 5 已收口**（总结 `audit/05-stage5-wrapup.md`：实施总表/门禁/实测/遗留 V1–V5）；**OP-009e 已完成并合并**（阶段 4：计数器证明 H1 不成立——loader `Evt==Capt`、`Ovf=0`；`Taper HOME` 为入口横幅、`memory error` 为入口内存不足对话框；新增键/退出计数与入口键锁存复位，见 `03-design-OP-009e.md` §11）；PR v4 物料已重建（`out/pr`，58 patches），OP-032 A/B 实测已入档；**PR 代码评审（2026-12-02）已完成**：`audit/08-pr-review.md`（4 路独立评审 + 主控复核，P1×4/P2×13/P3×15；建议 R1–R3 修完再推 PR）；**OP-009f（R1）已完成并合并 2026-12-04**（P1-3 确认框不可见修复、P1-4 降级为防御性硬化、P2-3 恢复白闪修复，见 `03-design-OP-009f.md` §9）；**OP-009g（R3）已完成并合并 2026-12-11**（P1-2 文件管理器刷新失败后的 UI 崩溃路径：`refreshDir()` 失败统一复位 + `drawPage` 防御早退，见 `03-design-OP-009g.md` §9）；**OP-009h（R4）已完成并合并 2026-12-11**（P2-1 显示屏障失败中止 suspend + 等待超时 op 丢弃；P2-2 `restoreBuffer()` 失败 emergency 兜底，见 `03-design-OP-009h.md` §9）；**OP-009i（R5a）已完成并合并 2026-12-11**（P2-4 FSR 文案、P2-5 pending 计数、P2-7 LBA/FTL 限界、P2-8 脏位图临界区、P2-10 ktimer/intBit 复位、P3-1/P3-8 采样 +1，见 `03-design-OP-009i.md` §8）；**OP-009j（R5b）已完成并合并 2026-12-11**（P2-6 GPMI 自旋限界 + 重试前通道复位、P2-11 路径截断返回 bool + F5 拒删、P2-12 `UI_OOM` 安全点、P2-13 SHIFT+ON 兜底、P3-2 键队列非阻塞、P3-9 脏行 −1，见 `03-design-OP-009j.md` §9）。**OP-025（构建期硬约束）已完成并合并 2026-12-11**（C++ 目标 `-fno-exceptions -fno-rtti` 构建期强制、去未引用 `-lrdimon`，sys −692 B，见 `03-design-OP-025.md` §8）。**OP-028（SB 打包产物门禁）已完成并合并 2026-12-11**（`elftosb` 传播写失败退出码、`fclose` 失败判错、构建期 `verify_sb.cmake` 校验签名/版本/image_size/section 边界，见 `03-design-OP-028.md` §9）。**OP-038（可复现构建与 CI 门禁）已完成并合并 2026-12-11**（`SOURCE_DATE_EPOCH` 消除 sys 时间戳非确定性、sbtools 时间戳/随机填充可复现、CI 加 PR 触发+工具链断言+sys/rom 复现门禁，见 `03-design-OP-038.md` §9）。**OP-027（链接契约与引导镜像头校验）已完成并合并 2026-12-11**（头校验 `&&`→`||`、链接脚本通配 + 显式 unwind 表 + 10 条链接期 ASSERT、sys/rom map 生成；sys −111,228 B、rom.bin −712 B，RAM 布局逐字节不变，见 `03-design-OP-027.md` §8）。**OP-037（System `--gc-sections`）已完成并合并 2026-12-11**（sys 链接 GC + `-ffunction-sections -fdata-sections`、`.sysinfo`/`.init` KEEP 修正；`sys` −510,492 B（−9.88%）、RAM 起点不变、堆余量 +1,600 B，见 `03-design-OP-037.md` §8）。**OP-026（堆口径统一与链接期内存契约）已完成并合并 2026-12-11**（`fbb2435`；8 文件 **+87/−38** + 新增 `include/MemLayout.h` 52 行；三档 guest 容量单一来源 + 9 条编译期/3 条链接期断言 + guest 堆上界 clamp；默认构建行为不变、`sys` +184 B、loader 逐字节相同，见 `03-design-OP-026.md` §8）。**OP-042（契约边角统一）已完成并合并 2026-12-11**（`aeca819`；VROM 客态加载器三缺陷修复、`LL_SWI_PWR_RESET/HIBERNATE` 显式忽略不再弹 SVC、`basic_api` VRAM 边界/裁剪/忙等统一；`sys` +216 B、loader 逐字节不变，见 `03-design-OP-042.md` §8）。**OP-040（死代码与影子框架清理）已完成并合并 2026-12-11**（`ad22dbe`；删除 `GuiLite.h`（4,313 行）、`UICore.h` 两处 `#if 0`（369 行）、`SystemUI.c` LVGL 注释（213 行）、`System/KLib/CMakeLists.txt`（142 行），共 **−5,037 行**；镜像逐字节不变，见 `03-design-OP-040.md` §8）。
- **合并记录（2026-11-28 步骤①）**：`build-125-opt` 由 `4eccca0` 快进至 `77d66a3`（后追加 `ff9408e`/`ef16a92`/`e66ab9a`/`8884ab5`/`03bde63`）；6 个 `opt/op-*` 中 **5 个审计分支**（op-001 / op-002-003 / op-004 / op-005a / op-006）均已是祖先并包含；**`opt/from-build125`（tip `03be4ba`，早期 devkit/perf-boot 实验，含 `devkit/setup-*.ps1` 等 43 文件差异）与本审计无关，未并入**（其 `devkit/` 脚本仅作 EMU-03 只读参考，存于 `out/emu03/ref/`）
- **OP-008 合并（2026-11-29）**：`opt/op-008-uicore-bounds` 以 `--ff-only` 并入 `build-125-opt`（`5d48736..e43ac52`，4 commits：design `5d48736`、`b82ba80`、`5eb5ecc`、docs `e43ac52`）；合入后 `build-125-opt` 为 22 commits ahead（加本记录 commit 共 23），源码 diff 10 files **+345/−102**（`System/` 由 0 → +150/−32）
- **最终门禁（2026-11-28，HEAD `03bde63`，删 `build/` 后 clean build）**：**0 error / 9 warning（=基线）**、12 s；`ExistOS.sys` 5,274,932 B（不变）、`rom.bin` 93,760 B、`OSLoader.sb` 93,984 B；EMU-02 `-Tag pr-validate-final` **PASS**（102 行、Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1、panic·timeout·psense·noSystem·interrupted 全 0、`git_dirty=false`）
- **PR 范围**：17 commits（源码 8 files **+195/−70**，`System/` 零改动；总 diff 31 files +5376/−71）；离线物料 `out/pr/{patches×17, build-125-opt.bundle, evidence×4, PR.md}`；**建议 `--no-ff` 合并、不要 squash**（逐点可 revert）
- **OP-008 门禁（2026-11-28，`opt/op-008-uicore-bounds`）**：commit `b82ba80`（`UICore.h` +32/−9，S1–S4）+ `5eb5ecc`（`UICore.cpp` +118/−23，S5–S8）；clean build **0 error / 9 warning（=基线）**，`ExistOS.sys` 5,274,932→**5,275,772 B（+840）**、rom/sb 不变、SRAM 余 40,098 B；**EMU-02 PASS**（`op008-verify` 100 行 / `op008-final` 94 行，panic·timeout·psense 全 0）；**EMU-03 稳定态 golden match 0.0011（136/124785，<0.5%）**=视觉零回归；**文件管理器路径实测跑通**（F2→F5：`1 item(s)…exitos_config.json`，无 panic）；详见 `audit/03-design-OP-008.md` §12
- **EMU-03（2026-11-28 修订）**：**V3 稳定态 golden 门禁可用**（键盘对照 match ratio 0.0011）；**V1 点击结论回退 —— 本 build 不响应 QMP 点击**（400/800 ms hold 仍停在未格式化提示屏；此前“0 差异”系 golden 早采的假通过）；交互验证改用键盘（F2 格式化、F5 文件管理器均成功）；golden 集 `desktop2`（200/230/260 s，crop `22,190,553,409`（2026-11-29 起；原 425 含逻辑 127 行面板之外的物理行，见 `03-design-OP-032.md` §14）），证据 `out/emu03/runs/{emu03-g-old,emu03-k-cmp,emu03-c-cmp,emu03-click2,emu03-filemgr2}`；详见 `audit/06-emu03-graphics-keys.md` §4.3/§4.4
- **OP-009e 门禁实测（2026-11-30）**：commit `8865f62`（6 文件 **+77/−1**）；clean build **0 error / 9 warning（=基线）** 10 s；`rom.elf` text 94,167 / data 2,112 / bss 387,804 / **dec 484,083（−3）**、`rom.bin` **96,316**、`OSLoader.sb` 96,544、`ExistOS.sys` **5,277,756**（+560）；EMU-02 `op009e-final2` **PASS**（449 行、错误 0）；EMU-03 `op009e-golden2` **PASS**（t=200/230 `ratio=0.0000`）；C4-b `op009e-c4b-final`（C1-only 镜像）**2/2 退出成功**、`Evt==Capt 18/18`、`Ovf 0`、桌面恢复 0.0015；含复位镜像 `op009e-c4b-final2` **1/1 退出**（第二循环未按调度进入，登记 V8）；`Taper HOME`/`memory error` 语义已由 `Libs/src/khicas/kdisplay.cc` 源码定案（入口横幅 / 入口内存不足对话框），**未实施 M1**（事件语义切换前提不成立）；详见 `03-design-OP-009e.md` §11
- **OP-009f 门禁实测（2026-12-04，R1）**：固件 commit `2bdf865`（2 文件 **+14/−8**）；clean build **0 error / 9 warning（=基线）11 s**；`sys` 5,277,756→**5,277,796（+40 B）**、`sys.elf` 5,268,329/4,964/29,024/5,302,317；loader 未改（`dec 484,083`=基线、`rom.bin` 96,316、`sb` 96,544）；EMU-02 `op009f-final3` **PASS**（399 行、错误 0；首次 `op009f-final` 为 qemu 瞬时启动失败，非回归）；EMU-03 `op009f-golden2` **PASS**（t=200/230 `0.0000`）；A/B：删除确认框可见（`op009f-dialog2` sha `7C5DD654…`）vs 无修复同帧=文件管理器（sha `AF47ADBB…`）；停机帧两版逐字节相同（`A8F64156…`）⇒ P1-4 降级；C4-b 恢复帧 `0.0015` 无回归；真机待验：停机帧可见性、白闪消除
- **OP-009g 门禁实测（2026-12-11，R3）**：固件 commit `7892e7b`（1 文件 **+11/−0**）；clean build **0 error / 9 warning（=基线）**；`sys` 5,277,796→**5,277,860（+64 B）**、`sys.elf` text 5,268,393 / data 4,964 / bss 29,024 / dec 5,302,381；loader 未改（`dec 484,083`=基线、`rom.bin` 96,316、`sb` 96,544）；EMU-02 `op009f-r3-final6` **PASS**（110 行、panic 0）；EMU-03 `op009f-r3-golden3` **PASS**（t=200/230 `0.0000`，golden set `desktop2`，crop `22,190,553,409`）；TEMP 注入 `f_opendir` 失败：`op009f-r3-tempA`/`tempB` 两轮 PASS（265 s、1043/999 行、`SYSTEM STATUS` 15、UI 未挂）；真机待验：V-a 插拔/删目录不挂、V-b 失败后恢复、V-c 频繁失败观感
- **OP-009h 门禁实测（2026-12-11，R4）**：固件 commit `617d17a`（8 文件 **+64/−14**，loader 5 + System 3）；clean build **0 error / 9 warning（=基线）**；`sys` 5,277,860→**5,278,068（+208 B）**、`sys.elf` text 5,268,599 / data 4,964 / bss 29,024 / dec 5,302,587；loader 首次改动：`rom.bin` 96,316→**96,424（+108）**、`sb` 96,544→**96,656（+112）**、`rom.elf` dec 484,083=基线；EMU-02 `op009h-r4-final2` **PASS**（`git_dirty=false`，panic·timeout·psense 全 0）；EMU-03 `op009h-r4-golden2` **PASS**（t=200/230 均 0.0000）；C4-b `op009h-r4-c4b2` **PASS**（进/出 KhiCAS，恢复帧 0.001462=OP-009d 基线，`Abandon:0`）；TEMP **E-07**（强制首屏障失败）串口 `SystemUISuspend: display barrier timeout, suspend aborted.`、KhiCAS 未挂起仍可进/退、恢复 0.000206；**E-08**（强制首次 restore 分配失败）串口 `UI display: restore buffer failed, using emergency buffer.`、桌面恢复（ratio 0.0188、无冻屏）、panic 0；真机待验 V-a/V-b/V-c/V-d + loader 余量 D-28
- **OP-009i 门禁实测（2026-12-11，R5a）**：固件 commit `753d268`（7 文件 **+80/−30**：loader 5 + System 2）；clean build **0 error / 9 warning（=基线）**；`sys` 5,278,068→**5,278,164（+96 B）**、`sys.elf` text 5,268,695 / data 4,964 / bss 29,024 / dec 5,302,683；`rom.bin` 96,424→**96,640（+216）**、`sb` 96,656→**96,864（+208）**、`rom.elf` text 94,488 / bss 387,480 / dec 484,080；EMU-02 `op009i-r5a-final1` **PASS**（103 行、panic·timeout·psense 全 0）；EMU-03 `op009i-r5a-golden1` **PASS**（t=200/230 `0.0000`）；C4-b `op009i-r5a-c4b1` **PASS**（293 行、进/出 KhiCAS、恢复帧 0.001462、`Abandon:0`、`IRQMax` 32→33 印证采样 +1）；真机待验 V-a~V-e（D-13/D-18/D-22/D-23）
- **OP-009j 门禁实测（2026-12-11，R5b）**：固件 commit `b334e0f`（7 文件 **+110/−64**：loader 3 + System 4）；clean build **0 error / 9 warning（=基线）**；`sys` 5,278,164→**5,278,396（+232 B）**、`sys.elf` text 5,268,929 / data 4,964 / bss 29,024 / dec 5,302,917；`rom.bin` 96,640→**97,184（+544）**、`sb` 96,864→**97,408（+544）**、`rom.elf` text 95,031 / bss 386,936 / dec 484,079；EMU-02 `op009j-r5b-final2` **PASS**（103 行、panic·timeout·psense 全 0）；EMU-03 `op009j-r5b-golden2` **PASS**（t=200/230 `0.0000`）；C4-b `op009j-r5b-c4b4` **PASS**（clean 二进制 620 s、进/出 KhiCAS、恢复帧 0.001462=OP-009d 基线；退出瞬间 `WaitTO:3 Abandon:3` 为 R4 丢弃路径真实触发、`GPMIWaitTO:0`）；真机待验 D-14/D-19/D-20/D-21/D-29
- **OP-025 门禁实测（2026-12-11，构建期硬约束）**：固件 commit `9aac045`（2 文件，仅构建脚本）；clean build **0 error / 9 warning（=基线）**；`sys` 5,278,396→**5,277,704（−692 B）**、`sys.elf` text 5,268,237 / dec 5,302,225、.ARM.exidx/.extab −652 B；loader 未改（`rom.bin` 97,184、`sb` 97,408 不变）；去 `-lrdimon` 同对象重链 sha256 相同（`533f74a4…`）；EMU-02 `op025-final1` **PASS**；EMU-03 `op025-golden1` **PASS**（t=200/230 0.0000）；C4-b `op025-c4b2` **PASS**（800 s、进/出 KhiCAS、`Quit: done` 串口 3768 行、恢复帧 t=700–780 **0.001462**=OP-009d 基线；`op025-c4b1` 620 s 日程因启动抖动无效）；真机无新增项（构建选项变更，由整批回归覆盖）
- **OP-028 门禁实测（2026-12-11，SB 打包产物门禁）**：固件/工具 commit `e352266`（4 文件 **+98/−2**：`OSLoader/CMakeLists.txt`、`Script/verify_sb.cmake`（新增）、`tools/sbtools/elftosb.c`、`tools/sbtools/sb.c`）；clean build **0 error / 9 warning（=基线）**，构建内 `verify_sb: OK ... (97408 B, 6088 blocks, v1.1, 1 sections, first tag block 9)`；产物不变：`sys` 5,277,704、`rom.bin` 97,184、`sb` 97,408；脚本级 7 例（合法 rc0、截断/坏签名/尾部追加/`image_size` 不符/`major=2`/缺失 均 rc1）；失败传播 selftest 使 `ninja` rc=1（已还原）；EMU-02 `op028-final1` **PASS**（102 行、panic·timeout·psense 全 0）；EMU-03 `op028-golden1` **PASS**（t=200/230 `0.0000`）；残余：Windows 构建用预编译 `tools/sbtools_win/elftosb.exe`（C 修复仅 Unix/CI 生效）、sbtools C 改动未本地编译验证；真机无新增项
- **OP-038 门禁实测（2026-12-11，可复现构建与 CI 门禁）**：构建/工具 commit `70c5e67`（4 文件 **+26/−9**：`System/CMakeLists.txt`、`tools/sbtools/sb.c`、`tools/sbtools/misc.c`、`.gitignore`）+ CI commit `9473519`（1 文件 **+23/−2**：`.github/workflows/build.yml`）；clean build **0 error / 9 warning（=基线）**；默认构建 `sys` **5,277,704（=OP-028，零变化）**、`rom.bin` 97,184、`sb` 97,408；`SOURCE_DATE_EPOCH=1700000000` 两次独立 clean build：`sys` 5,277,760 两次 sha256 均 `F934CE00…`、`rom.bin` 两次均 `538D79E4…`（逐字节一致）；`sb` 两次不同（本机预编译 elftosb 不读 SDE）；CI 增加 PR 触发/工具链断言（10.3.1 + arm-none-eabi）/`build-repro` 二次构建 `sys`+`rom@cmp`，`sb` 只记录；EMU-02 `op038-final1` **PASS**（158 行、panic·timeout·psense 全 0）；EMU-03 `op038-golden1` **PASS**（t=200/230 0.0000）；残余：`sb.c:294 crypto_iv` 未初始化致 SB 仍不可完全复现（未修，V-c）、CI 首跑待推送（V-a）、SDE 版 SB 真机烧录 D-30
- **OP-027 门禁实测（2026-12-11，链接契约与引导镜像头校验）**：固件 commit `3f5b14b`（5 文件 **+36/−8**：loader 3 + 构建/链接脚本 2）；clean build **0 error / 9 warning（=基线）**，10 条链接期 ASSERT 一次通过；sys orphan 段 21,358→**18**（`.text.*` 10,886 + `.rodata.*` 10,454 全部消除）、rom 203→**12**（145/12/34→0）；sys alloc 5,448,259→5,341,565（**−106,694** 纯对齐填充）、`sys` 5,277,704→**5,166,476（−111,228 B）**、`rom.bin` 97,184→**96,472（−712）**、`sb` 97,408→**96,704（−704）**；RAM 布局逐字节不变（sys `__data_start` 0x02004000 / `_ebss` 0x0200b320 / `SYSTEM_STACK=__HEAP_START` 0x0200c320；loader `__HEAP_START` 0x00076318）；EMU-02 `op027-final2` **PASS**（101 行、panic·timeout·psense 全 0）；EMU-03 `op027-golden1` **PASS**（t=200/230 均 0.0000）；半损坏头 A/B：legacy loader 接受并进系统（串口 Booting×2/SysBooting×1/STATUS×1、LCD 首启提示）vs fixed loader 拒绝（`No System Installed`）；真机待验 V-a/V-b/V-c（D-31）
- **OP-037 门禁实测（2026-12-11，System `--gc-sections`）**：构建/链接 commit `9b55ed5`（2 文件 **+6/−6**：`System/CMakeLists.txt`、`Script/sys_ld.script`）；clean build **0 error / 9 warning（=基线）**；`sys` 5,166,476→**4,655,984（−510,492 B，−9.88%）**、sys.elf text 4,651,446 / data 4,532 / bss 27,856 / dec 4,683,834；loader 未改（`rom.bin` 96,472、`sb` 96,704 不变）；GC 丢弃 **11,727 段 / 704,835 B**（Libs archives 350,711 / libstdc++ 334,056 / System 15,001）；RAM 起点不变（`__data_start` 0x02004000、`__HEAP_START` 0x0200c320→0x0200bce0，堆余量 +1,600 B）；字库载荷逐字节未变（261,696 B，`9989af5f…`）；EMU-02 `op037-final1` **PASS**；EMU-03 `op037-golden1` **PASS**（t=200/230 0.0000）；C4-b `op037-c4b1` **PASS**（620 s、进/出 KhiCAS、恢复帧 t=520–600 **0.001462**=OP-009d 基线）；真机新增 D-32（gc 后 CAS/少用功能抽检）
- **OP-026 门禁实测（2026-12-11，堆口径统一与内存契约）**：固件 commit `fbb2435`（8 文件 **+87/−38** + 新增 `include/MemLayout.h` 52 行）；clean build **0 error / 9 warning（=基线）**，9 条编译期 `_Static_assert` + 3 条链接期 ASSERT 通过、构建内 `verify_sb: OK`；`sys` 4,655,984→**4,656,168（+184 B）**、`sys.elf` text 4,651,630 / data 4,532 / bss 27,856 / dec 4,684,018；loader 零字节改动（`rom.bin` 96,472 / `sb` 96,704 / `rom.elf` 94,356 不变）；RAM 布局逐字节不变（`__data_start` 0x02004000 … `__HEAP_START` 0x0200bce0）；EMU-02 `op026-final1` **PASS**（409 行、panic·timeout·psense 全 0）；EMU-03 `op026-golden1` **PASS**（t=200/230 0.0000）；C4-b `op026-c4b1` **PASS**（620 s、进/出 KhiCAS、恢复帧 0.001462=OP-009d 基线）；真机无新增项
- **OP-042 门禁实测（2026-12-11，契约边角统一）**：固件 commit `aeca819`（5 文件 **+187/−116**：`System/core/VROMLoader.c`、`System/core/SysIRQ.c`、`System/utils/basic_api.c`、`OSLoader/LowLevelAPI/llapi.c`、`llapi_code.h`）；clean build **0 error / 9 warning（=基线）**；TEMP 金丝雀自测（32 B 尾部 canary + 256×127 帧缓冲边界/功能断言）在 EMU-02 `op042-selftest1` 串口输出 `OP042 SELFTEST: PASS (fail=0x0)`，TEMP 代码已完全移除；`sys` 4,656,168→**4,656,384（+216 B）**、sys.elf text 4,651,846 / data 4,532 / bss 27,856 / dec 4,684,234；loader 零字节改动（`rom.bin` 96,472 / `sb` 96,704 / `rom.elf` 94,356 不变）；EMU-02 `op042-final1` **PASS**（101 行、panic·timeout·psense 全 0）；EMU-03 `op042-golden1` **PASS**（250 s、t=200/230 0.0000）；C4-b `op042-c4b1` **PASS**（620 s、`KhiCAS STACK ADDR:02030eb0`、`Quit: done`、恢复帧 0.001462=OP-009d 基线）；- **OP-040 门禁实测（2026-12-11，死代码与影子框架清理）**：固件 commit `ad22dbe`（4 文件 **5,037 删除 / 0 插入**：`GuiLite.h` 4,313 行整删、`System/KLib/CMakeLists.txt` 142 行（`System/CMakeLists.txt:45` 的 `add_subdirectory(KLib)` 已注释）、`UICore.h` 两处 `#if 0` 369 行、`SystemUI.c` LVGL 注释 213 行）；clean build **0 error / 9 warning（=基线）**；**`SOURCE_DATE_EPOCH` A/B 逐字节一致**（改前/改后 `sys` 均 4,656,440 B、sha256 `BDE0DF23…`）；默认构建 `sys` **4,656,384（=OP-042，0 B）**、`rom.bin` 96,472 / `sb` 96,704 / `rom.elf` 全字段不变、`System Symbol Hash` b8cea67b 不变；EMU-02 `op040-final1` **PASS**（102 行、panic·timeout·psense 全 0）；EMU-03 `op040-golden1` **PASS**（t=200/230 `0.0000`）；C4-b `op040-c4b1` **PASS**（620 s、进/出 KhiCAS、恢复帧 0.001462=OP-009d 基线）；真机无新增项
- **PR v5 物料（2026-12-01，评审用）**：`audit/07-pr-build-125-opt.md` 重写为 v5（61 commits = **23 个有效固件 commit**（含 1 review cleanup）+ 1 对已抵消的 OP-010 试验/revert + 36 文档/验证链；代码 29 files **+1,320/−240**、总 diff 62 files **+9,973/−241**；`sys` 5,277,756（+2,824）、`rom.bin` 96,316（+3,304）、`sb` 96,544（+3,296）、`dec 484,083（−106）`；验证矩阵含 OP-009e）；`out/pr/` 重建：`patches/` **62**、`build-125-opt.bundle`、`evidence/` **21 份** `result.json`、`PR.md`；**只生成不推送**，`upstream/build-125` 保持 `af62335`
- **下一步动作**：① **OP-010b** ✅ 已完成并合并（§15）：根因 `ZRAM_SLOT_MASK (~7u)` 误设 8 B 对齐（本仓库 TLSF 仅 word 对齐）→ 改 `~3u` + `ZRAM[] aligned(4)`；A/B/C 证据齐全，EMU-02+EMU-03 双门禁 PASS；② **OP-007** ✅ 已完成并合并（§13）：`binBuf` 私有 32 KiB `.bss` + `NUM_CACHEPAGE_VROM 160→128` + `offset`/短读写/编译期断言；TEMP 别名击打 A/B + EMU-02/EMU-03 双门禁 PASS；③ `OP-009 C4-b`/C5/C6 ✅ 验证完成（§14）：C5-i 注入→FAIL 0.9587→还原→PASS 0.0000；C6-null PASS（`q=0 inflight=0 dirty=0`）、C6-combined 注入态 FAIL；C4-b 进入/退出可成功但不稳定，**恢复后桌面残差 0.0183–0.0184（行 y=374–377 全宽 + 列 x=32/33）**，建议 OP-009d 整屏重绘修复（待批）；④ OP-002·OP-003 真机注入仍待真机；⑤ 对外 PR：**暂不合并上游**，待全部开发完成后统一合并/提 PR（用户 2026-11-29 决策）；⑥ **OP-009e** ✅ 已完成并合并（§11）：键/退出观测 + 入口键锁存复位，H1（电平接口丢事件）被实测否定，M1 未实施；⑦ **PR 代码评审** ✅ 完成（2026-12-02，`audit/08-pr-review.md`）：P1×4/P2×13/P3×15，修复批次 R1–R5，建议 R1–R3 后再推 PR；⑧ **OP-009f（R1）** ✅ 已完成并合并：P1-3 对话框不可见修复（A/B 截图闭环）、P1-4 停机 flush（EMU 不可复现→防御性）、P2-3 恢复白闪（强制重绘先于首刷），EMU-02/EMU-03 双门禁 PASS；⑨ **OP-009g（R3）** ✅ 已完成并合并 2026-12-11：`refreshDir()` 失败统一复位 + `drawPage` 防御早退（TEMP 强制 `f_opendir` 失败两轮 PASS、EMU-02/EMU-03 双门禁 PASS）；⑩ **OP-009h（R4）** ✅ 已完成并合并 2026-12-11：P2-1 屏障失败中止 suspend + 超时 op 丢弃、P2-2 emergency 兜底（E-07/E-08 TEMP 注入 + EMU-02/EMU-03/C4-b 三跑 PASS）；⑪ **OP-009i（R5a）** ✅ 已完成并合并 2026-12-11：P2-4/P2-5/P2-7/P2-8/P2-10 + P3-1/P3-8（`753d268`；EMU-02 `op009i-r5a-final1`、EMU-03 `op009i-r5a-golden1`、C4-b `op009i-r5a-c4b1` 三门禁 PASS）；⑫ **OP-009j（R5b）** ✅ 已完成并合并 2026-12-11：P2-6 GPMI 自旋限界 + 重试前通道复位、P2-11 路径截断返回 bool + F5 拒删、P2-12 `UI_OOM` 安全点、P2-13 SHIFT+ON 兜底、P3-2 键队列非阻塞、P3-9 脏行 −1（`b334e0f`；EMU-02 `op009j-r5b-final2`、EMU-03 `op009j-r5b-golden2`、C4-b `op009j-r5b-c4b4` 三门禁 PASS）；⑬ **OP-025（构建期硬约束）** ✅ 已完成并合并 2026-12-11：C++ 目标构建期强制 `-fno-exceptions/-fno-rtti` + 去未引用 `-lrdimon`（`9aac045`；EMU-02 `op025-final1`、EMU-03 `op025-golden1`、C4-b `op025-c4b2` 三门禁 PASS；sys −692 B）；⑭ **OP-028（SB 打包产物门禁）** ✅ 已完成并合并 2026-12-11（`e352266`；构建期 `verify_sb.cmake` + sbtools 写失败传播；EMU-02 `op028-final1`、EMU-03 `op028-golden1` 双门禁 PASS）；⑮ **OP-038（可复现构建与 CI 门禁）** ✅ 已完成并合并 2026-12-11：`SOURCE_DATE_EPOCH` 消除 sys 时间戳非确定性、sbtools 时间戳/随机填充可复现、CI 加 PR 触发+工具链断言+sys/rom 复现门禁（`70c5e67`/`9473519`；EMU-02 `op038-final1`、EMU-03 `op038-golden1` 双门禁 PASS）；⑯ **OP-027（链接契约与引导镜像头校验）** ✅ 已完成并合并 2026-12-11（`3f5b14b`；EMU-02 `op027-final2`、EMU-03 `op027-golden1`、半损坏头 A/B 均 PASS；sys −111,228 B、rom.bin −712 B、RAM 布局不变）；⑰ **OP-037（System `--gc-sections`）** ✅ 已完成并合并 2026-12-11（`9b55ed5`；EMU-02 `op037-final1`、EMU-03 `op037-golden1`、C4-b `op037-c4b1` 三门禁 PASS；`sys` −510,492 B、RAM 起点不变）；⑱ **OP-026（堆口径统一与链接期内存契约）** ✅ 已完成并合并 2026-12-11（`fbb2435`；`include/MemLayout.h` 单一来源 + 9 条编译期/3 条链接期断言 + guest 堆上界 clamp；EMU-02 `op026-final1`、EMU-03 `op026-golden1`、C4-b `op026-c4b1` 三门禁 PASS；`sys` +184 B、loader 逐字节不变）；⑲ **OP-042（契约边角统一）** ✅ 已完成并合并 2026-12-11（`aeca819`；VROM 加载器三缺陷 + PWR SWI 显式忽略 + basic_api VRAM 边界/裁剪/忙等；EMU-02 `op042-final1`、EMU-03 `op042-golden1`、C4-b `op042-c4b1` 三门禁 PASS；`sys` +216 B、loader 逐字节不变）；⑳ **OP-040（死代码与影子框架清理）** ✅ 已完成并合并 2026-12-11（`ad22dbe`；删除 `GuiLite.h`/`UICore.h` 两处 `#if 0`/`SystemUI.c` LVGL 注释/死 `System/KLib/CMakeLists.txt`，共 **−5,037 行**；固定 SDE 构建逐字节一致、默认 `sys` 0 B 变化；EMU-02 `op040-final1`、EMU-03 `op040-golden1`、C4-b `op040-c4b1` 三门禁 PASS）；下一项 **离线批**（OP-031/041/043/044/012）→ 之后 EMU 可验证批（OP-018/019/015/036/033/035）；OP-029 待用户决策
- **分支策略（2026-11-29 决策）**：opt/op-* 开发分支完成后一律快进并入 uild-125-opt（当前 9 个 opt/op-* 全部 unmerged=0，已全部合并）；upstream/build-125 仅作基线、保持 f62335 不动；opt/from-build125（早期 devkit/启动提速实验线，28 commits / 43 files +9370−24）**保持排除不合并**（用户确认）
- **OP-009 门禁实测（2026-11-29）**：clean build 0 error / 9 warning（=基线）21 s；`rom.bin` 94,372 B（+612 vs OP-008）、`sb` 94,608 B（+624）、`sys` 5,275,852 B（+80）；EMU-02 `op009-verify`(398 行)/`op009-wait1s`(222 行)/`op009-final`(178 行) 全 PASS；EMU-03 `op009-c3` 三段 `ratio=0.0000`、`op009-c3-final` t=200 `ratio=0.0000`；`Disp Stats WaitTO` 由 200 ms 的 7 次降为 1000 ms 的 0 次 ⇒ 等待超时取 1000 ms
- **OP-009c 门禁实测（2026-11-29）**：`8a181fe`（`display_up.c` **+8/−2**，闸门收窄为 `disp_suspended && !block`）；clean build **0 error / 9 warning** 13 s，`rom.bin` 94,380 B（+8）、`sb` 94,608 B、`sys` 5,275,852 B 不变；EMU-02 `op009c-final2` **PASS**（99 行，panic·timeout·psense 全 0）；EMU-03 golden `op009c-golden` 三帧 **ratio=0.0000**；C4-a `op009c-c4a-05`：KhiCAS 进入（`KhiCAS STACK ADDR:02031550`）、`Drops` 全程 **0**（修复前 `probe2` 为 33,401）、画面 ratio 0.2337/0.1073 ≠ 桌面、barrier/panic 0；C4-b `op009c-c4b-01` 确认退出键序（SHIFT+ON→退出保护→HOME×N），`op009c-c4b-02` 单次 ENTER 丢失未获退出证据（登记待验证）
- **OP-039 门禁实测（2026-11-29）**：3 commits（`99eff8e` C1 栈水位 +120、`69ad475` C2 计数 +66、`c468c62` C3 输出 +37，6 文件 **+223/−0**，无 squash）；clean build **0 error / 9 warning（=基线）** 14 s，`rom.elf` text 93,505 / data 2,108 / bss 388,576 / **dec 484,189（RAM 总量=基线）**，`rom.bin` **95,648**（+1,268）、`OSLoader.sb` 95,872（+1,264）、`ExistOS.sys` **5,276,116**（+264）；`OP039_ENABLE=0` 与基线 `dc26f76` 同路径对照：`rom.elf`/`rom.bin`/`sb` **逐字节一致**（`sys` +8 B 为 -D 选项顺序假象）；EMU-02 `op039-final5` **PASS**（95 行、错误 0）；新增行实测：`Stk Stats Min:Battery Mon Free:153/260`、`PF E:658 VRAM:370 VROM:282`、`Queue IRQMax:32 TickGen:1649 TickSkip:0`、`Mem HeapMin:9492 ZRAM:20544/94208 Cr:20% ZOOM/ZOOMp/Swp*=0`、`SysStk IRQ:72/1280 SVC:20/2816`；设计偏差 3 处（M2 改懒填充、不碰 `SysIRQ.c`；M5 双分支；宏=0 体积=基线），详见 `03-design-OP-039.md` §13
- **OP-010 门禁实测（2026-11-29）**：固件 `8ded3af`（4 文件 **+182/−23**：`SystemConfig.h` +18、`vmMgr.h` +3、`vmMgr.c` +145/−17、`start.c` +16/−6）；clean build **0 error / 9 warning（=基线）** 13 s，`rom.elf` text 93,946 / data 2,108 / bss 388,136 / **dec 484,190（+1）**，`rom.bin` **96,088**（+440）、`OSLoader.sb` 96,320、`ExistOS.sys` 5,276,116（不变）；EMU-02 `op010-final` **PASS**（201 行、错误 0）；正常路径 `Mem Stats: HeapMin:7276 ZRAM:4240/94208 Cr:5% ZOOM:0 ZOOMp:0 SwpOut:0 SwpIn:0 Raw:0 RFail:0 Peak:4240`、`Memory Compression Rate:0.31`；**TEMP A/B/C**：基线 `op010-tempA2` 复现 `ZRAM OUT OF MEMORY`+P:1 冻结，修复 `op010-tempB3`（150 s，EMU-02 PASS）`RFail:33 SwpOut:32 SwpIn:6 Cr:112%`、32 次 FTL RMW 写与 6 次读回全通过、panic 0，关溢出 `op010-tempC` 回到 OOM/冻结；TEMP 已还原（命中 0）；**2026-11-29 19:55 EMU-03 门禁复核发现 guest `System Panic![MEMORY UNMAP]`（`Access Invalid` 0→1、`Create UI Display.` 消失、golden 0.8206），EMU-02 未覆盖图形/panic 语义 → 已回退 `9281348`；回退后 235 s 长跑 fault=0、CreateUI=1（ratio 0.2138 为 F2 时机既有现象）**；详见 `03-design-OP-010.md` §13/§14。**OP-010b 修复（2026-11-29）**：固件 `aa80359`（4 文件 **+187/−24**，`vmMgr.c` +150/−18 含 `ZRAM_SLOT_MASK (~3u)` 与 `ZRAM[] __attribute__((aligned(4)))`）；clean build **0 error / 9 warning（=基线）** 13 s，`rom.elf` text 94,082 / data 2,108 / bss 388,000 / **dec 484,190（+1）**，`rom.bin` **96,224**（+576）、`sb` 96,448、`ExistOS.sys` 5,277,124（不变）；EMU-02 `op010b-final` **PASS**（406 行，`Create UI Display.`=1、`Access Invalid`=0、panic 0、`Mem Stats ZRAM:22056/94208 Cr:21% Peak:22056`）；EMU-03 `op010b-golden` **PASS**（t=200/230 `ratio=0.0000`，crop 22,190,553,409）；**A/B/C**：mask 还原 `~7u`（`op010b-tempA`，130 s）复现 `Access Invalid Address:01006c06`（与 §14 完全一致），修复后 `op010b-fixed`（130 s）无 fault；TEMP B（缩池+强制不可压缩，`op010b-tempB` 150 s）`SwpOut:134 SwpIn:119 RFail:134 Cr:112%`，TEMP C（满池+强制，`op010b-tempC` 140 s）`Raw:152 RFail:0`，两者 panic 0 / CreateUI 1 ⇒ M2/M3 路径均健康；TEMP 提交前命中 0；详见 `03-design-OP-010.md` §15
- **OP-032 门禁实测（2026-11-29）**：2 固件 commit `d915de5`（guest 3 文件 **+187/−27**：`UICore.h`/`UICore.cpp`(GBK)/`kcasporing_gl.c`）+ `e1de985`（loader 7 文件 **+49/−20**：`board_up.c/.h`、`display_up.c/.h`、`llapi.c`、`stmp_lcdif.c`、`start.c`），10 文件 **+236/−47**；clean build **0 error / 9 warning（=基线）12 s**，`rom.elf` text 93,641（+136）/ data 2,108 / bss 388,440（−136）/**dec 484,189（=基线，RAM 零增长）**，`rom.bin` **95,784**（+136）、`sb` 96,016、`ExistOS.sys` **5,277,124**（+1,008）；EMU-02 `op032-final` **PASS**（109 行、错误 0、panic·timeout·psense 全 0）；EMU-03 `op032-golden4` **PASS**（t=200/230 `ratio=0.0000`，116,289 px）；KhiCAS `op032-khicas`：任务运行（CPU 27%→39%）、`Drops` **0**、`Flush:44 FlushKB:284`、`shot-255` 显示 Xcas 文本、panic 0；**golden crop 变更** `22,190,553,425`→`22,190,553,409`（原 425 含逻辑 127 行面板外的物理行 135：基线把 `FUNCKEY_BAR` 底边 y1=127 的越界读 flush 到该行，golden 上是堆残留像素；OP-032 让越界行不再 flush，该 2 px 行变面板默认色 → 原 crop 下 ratio 0.0077=956 px 全集中于此行，收窄后 0.0000）；TEMP 命中 0；详见 `03-design-OP-032.md` §14
- **OP-007 门禁实测（2026-11-29）**：2 固件 commit `c2b2af6`（`msc_disk.c` +25/−13、`SystemConfig.h` +9 = +34/−13）+ `1054438`（`start.c` +6/−7、`SystemConfig.h` +2/−2 = +8/−9），3 文件 **+42/−22**；clean build **0 error / 9 warning（=基线）13 s**，`rom.elf` text 94,058 / data 2,112 / bss 387,916 / **dec 484,086（−104）**，`rom.bin` **96,204**（−20）、`sb` 96,432、`ExistOS.sys` 5,277,124（不变）；EMU-02 `op007-final` **PASS**（407 行、错误 0）；EMU-03 `op007-golden` **PASS**（t=200/230 `ratio=0.0000`）；**TEMP 别名击打 A/B**（每 3 s 写 32 KiB DAT 缓冲）：`op007-tempA`（`binBuf=0x4c000` 旧别名）→ guest `Access Invalid Address:05050aaa`（1 次），`op007-tempB`（`binBuf=0x17834` 私有区）→ 无 fault；TEMP 提交前命中 0；PF Stats 基线 `VROM:284`→`286`（+2，未见回归）；净 RAM 实测 −104 B（设计预估 −1,024 B，差 920 B 为 `.bss` 对齐 padding，登记 V13）；详见 `03-design-OP-007.md` §13
- **阶段 1 进度**：**T1 139/139（100%）、T2 356/356（100%）**；六批模块报告全部完成（`osloader-core.md`/`osloader-drivers.md`/`system-kernel.md`/`system-graphics.md`/`system-fs-apps.md`/`build-and-emu.md`）

---

## 阶段门确认记录（2026-11-27，用户确认）

### A. T3 排除项 —— **已接受（26 类 / 8,036 文件全部排除）**

- 用户明确接受 `coverage.md` §4 的 T3 排除口径；`Libs/*.libcpp/libc` 维持「只做符号级核对、不反编译、不重建」。
- 后续若需改动排除边界：必须在 `coverage.md` 说明理由并同步本看板。

### B. 环境信息与决策 —— **按建议执行，已生效**

| 编号 | 决策 | 执行状态 |
| :--- | :--- | :--- |
| ENV-01 | **批准**：阶段 1 可只读研究 EmuGII `flash.initial.bin` 的 System/FTL 注入（不改仓库源码，脚本放仓外） | **已完成（EMU-01/EMU-02，2026-11-28）** |
| ENV-02 | **批准**：图形截图/按键注入等验证链增强放**仓库外脚本**（`D:\github\HP39GLL\out\phase0\`） | **已完成（EMU-03，2026-11-28）**：`out/emu03/emu03.py`，见 `audit/06-emu03-graphics-keys.md` |
| ENV-03 | **统一以 EmuGII 为唯一基准模拟器**；旧版 Emulator 仅作旁证 | 已生效（`00-baseline.md` §7） |
| ENV-04 | **同意固化仓外构建脚本** | 已创建 `out/phase0/build.ps1`（构建入口，不写入仓库） |
| ENV-05 | **先记录 EmuGII 本地修改**再取数 | 已保存 `out/phase0/emugii-local-diff.patch` 并登记 SHA256（见 `00-baseline.md` §10.1） |
| ENV-06 | **接受**所有资源/性能/功耗结论标注为「模拟器实测」或「估算」 | 已生效（阶段 2 起执行） |
| ENV-07 | `tools/edb-unix` 子模块**暂不初始化** | 已生效（仅影响 Linux 侧 `edb`，Windows 用 `tools/edb.exe`） |

### C. 遗留文件

- `audit/modules/coverage.md`（1,708 B，2026-11-27 12:51）经用户确认为**有用的全量源码覆盖清单模板，予以保留**；本会话未读取其内容，不作为证据。

---

## 阶段 0：纯净基线与测绘（只读）——已完成

- [x] 核实 Git 状态、`arm-none-eabi-gcc 10.3` 工具链与构建命令
- [x] 执行首次干净构建，记录固件产物大小与 `size`/`nm` 分布至 `audit/00-baseline.md`
- [x] 带超时运行模拟器冒烟测试，记录初始启动日志与可观测能力
- [x] 扫描全仓并填充 `audit/coverage.md`（T1 / T2 / T3 分级初版 + 分批计划）
- [x] **[阶段门] 用户确认阅读范围与 T3 排除项**（2026-11-27，见上节）

### 阶段 0 基线速查（详见 `00-baseline.md`）

| 项目 | 基线值 |
| :--- | :--- |
| 构建 | 成功；0 error / 9 warning（全部为 KhiCAS 第三方头文件 `-Wregister`）；100 编译步骤；`-j8` 约 9 s |
| 产物 | `ExistOS.sys` 5,274,932 B；`OSLoader.sb` 93,248 B；`rom.bin` 93,012 B |
| 内存 | System vmROM 6 MiB 已用 83.8%（余 1,021,029 B）；OSLoader 512 KiB SRAM 已用 92.3%（余 40,099 B） |
| 覆盖清单 | 跟踪文件 8,531：T1 **139** 文件/35,045 行；T2 **356** 文件/243,519 行；T3 **8,036** 文件（已确认排除） |
| 冒烟 | 本次 `rom.bin` 在 EmuGII 启动至 `Booting...`；本次 `ExistOS.sys` 在旧版模拟器完整启动至 `SYSTEM STATUS`（4.2 s）；**全链路联合冒烟已完成（2026-11-28，EMU-01/EMU-02）**：本次 loader + 本次 System 在 EmuGII 跑到 guest `SYSTEM STATUS` |

---

## 阶段 1：分模块全量源码审计（只读）——已完成（2026-11-27）

| 批次 | 主题 | 产出 | T1 文件/行 | T2 文件/行 | 状态 |
| ---: | :--- | :--- | ---: | ---: | :--- |
| 1 | OSLoader 启动链、虚拟内存、页表与 SWI 边界 | `audit/modules/osloader-core.md` | 41 / 6,564 | 9 / 12,262 | **已完成（2026-11-27）** |
| 2 | OSLoader 外设驱动与 HAL（显示/键盘/时基/调频/NAND/FTL/USB/电源） | `audit/modules/osloader-drivers.md` | 30 / 6,925 | 158 / 118,183 | **已完成（2026-11-27）** |
| 3 | System 启动链、FreeRTOS 内核适配与内存管理 | `audit/modules/system-kernel.md` | 23 / 2,987 | 24 / 24,079 | **已完成（2026-11-27）** |
| 4 | System 图形层与 UI 交互主循环 | `audit/modules/system-graphics.md` | 12 / 7,607 | 0 / — | **已完成（2026-11-27）** |
| 5 | System 文件系统适配（FatFs）与应用移植胶水层 | `audit/modules/system-fs-apps.md` | 10 / 4,333 | 140 / 80,540 | **已完成（2026-11-27）** |
| 6 | 构建链、链接脚本、打包签名工具与模拟器/验证脚本 | `audit/modules/build-and-emu.md` | 23 / 6,629 | 25 / 8,455 | **已完成（2026-11-27）** |
| — | **[阶段门]** T1/T2 覆盖率达 100%，排除项均已确认（A 已完成） | — | — | — | **已完成（2026-11-27）** |

> 每批报告强制包含：模块职责/核心函数、数据流与控制流、资源占用（RAM/栈/堆/CPU/外设/DMA）、优点、缺点与风险（正确性/性能/功耗/可维护性，带 `file:line`）、疑点与待验证项、初步优化候选。

### 批次 1 完成快照（2026-11-27）

- [x] OSLoader 启动与异常/SWI 链（start/vectors/stub/debug/utilities/msc_disk/stmp37xxNandConf）
- [x] LLAPI 契约（`llapi_code.h`、`LowLevelAPI/llapi.c/h`）
- [x] 引导管理与会话服务（`boot/core`、`boot/services/*`、HAL/board、clkctrl、interrupt、`stmp_irqController.c`）
- [x] 虚拟内存/MMU/页表（`VmMgr/vmMgr`、`mmu`、`mapList`）
- [x] 压缩页后端结构化核对（tlsf/minilzo/quicklz）
- [x] 汇总写入 `audit/modules/osloader-core.md`（445 行）并回填 `coverage.md` 批次 1 状态
- **覆盖**：T1 41/41 文件（6,564 行）、T2 9/9 文件（12,262 行），本批 100%
- **发现**：正确性 23 项 / 性能 13 项 / 功耗 4 项 / 可维护性 12 项；初步优化候选 24 条；待验证 20 项
- **最高优先级风险**：① 缺页标志 `g_vm_in_pagefault` 四类出口不清零 → VM 中断停摆（`vmMgr.c:683-699,925,953-955,992-996`）；② ZRAM 按 3:1 硬编码、OOM 直接杀 guest（`SystemConfig.h:52`、`vmMgr.c:365-392,742-753`）；③ 慢速 SWI 队满静默丢失（`llapi.c:279`、`vectors.c:207-209`）；④ `checkAddressValid` 对 <512KB 无条件放行且忽略 perm（`vmMgr.c:529-532`）；⑤ LZO 定长解压 + 接受 overrun（`vmMgr.c:779-788`）；⑥ MSC 固定缓冲越界/判空不对称（`msc_disk.c:180,311-318,392-397`）；⑦ 字符串字面量 `strcat`（`start.c:337`+`vectors.c:252`）

### 批次 2 完成快照（2026-11-27）

- [x] 5 条只读审计流（T1 显示/输入/时基/电源；T1 存储/USB；T2 tinyusb+dhara；T2 FreeRTOS；T2 寄存器头）全部完成
- [x] 合并为 `audit/modules/osloader-drivers.md`（459 行，寄存器二轮复核后）：统一编号 C52/P12/W6/M11（高严重度 19）；优化候选 OP-DRV/STO/USB/LIB 共 44 条
- [x] 合并者直接抽检 52 处源码行段/符号（正文 ✔ 171 处），修正草稿 A–L；寄存器流完成第二轮复核（ICOLL 运行路径修正、APBX_CHn 地址缺陷升级）
- **覆盖**：T1 30/30（6,925 行）、T2 158/158（118,183 行；机器口径 `out/phase0/batch2-files.csv`；`coverage.md` 原 157/118,163 少计 `Component3rd/CMakeLists.txt` 20 行，已修正为归入批次 2）
- **最高优先级风险**：① USB MSC 内存安全面（INQUIRY 3B 溢出 `msc_disk.c:176-182`；`MscSetCmd` 32B 定长越界读 `:367-370`；空首字节任意写 `:384-388`；`binBuf` 实为 VM 页缓存池 `start.c:412-425`）；② GPMI 写/擦完成描述符比较错链→失败静默成功 `stmp_gpmi.c:1286-1299`；③ MTD 重试计数 `retry_cnt--` 不可达→任务挂死 `mtd_up.c:144-169`；④ `FTL_Sync`/`FTL_ClearAllSector` 绕队列直调 dhara `FTL_up.c:405-420`；⑤ 显示右缘漏刷/异步 TOCTOU `stmp_lcdif.c:490-509`、`display_up.c:69-93`；⑥ tick 偏快 2.4–5.7%；⑦ 寄存器 APBX_CHn 地址偏移 0xC0（休眠代码）

### 批次 2 执行计划（已完成，2026-11-27）

- **范围**：T1 30 文件/6,925 行 + T2 157 文件/118,163 行（`coverage.md` 批次 2 行；清单底表 `out/phase0/batch2-files.csv`）
- **并行审计流**（均为只读，草稿写入 `audit/modules/`）：
  - `drv-display`：显示/输入/时基/电源/时钟/板级/音频/RTC（22 文件 ≈3,136 行）
  - `drv-storage-usb`：GPMI/NAND、MTD、FTL(dhara 适配)、USB DCD/描述符/tusb 配置（8 文件 ≈3,655 行）
  - `t2-usb-dhara`：tinyusb 编译子集 + dhara API（81 文件 ≈25,120 行，结构化）
  - `t2-rtos`：OSLoader FreeRTOS 源/port/配置（28 文件 ≈25,443 行，结构化）
  - `t2-registers`：STMP3770 寄存器头 48 文件（≈67,739 行，按被引用宏/位域反查）
- **合并产出**：`audit/modules/osloader-drivers.md`；合并者抽检关键行号后回填 `coverage.md`/本看板
- **承接批次 1 线索**：FTL 扇区语义与 swap 区重叠、`MTD_ReadPhyPage` 返回值丢弃、ICOLL BY4、UART/LCD/键扫时序、MSC 缓冲落点

---

### 批次 3 完成快照（2026-11-27）

- [x] 3 条只读审计流（System 启动/运行时基础；FreeRTOS 移植层与 SWI 胶水；T2 System FreeRTOS 内核与头文件）全部完成
- [x] 合并为 `audit/modules/system-kernel.md`（306 行）：统一编号 C14/P6/W3/M7，高严重度 5 条；优化候选 OP-KRN/OP-SWI/OP-RT
- [x] 合并者直接抽检 35 组源码段落、90+ 行（正文 ✔），修正草稿 9 处（T2 计数 24/24,079、tasks.c diff 方向、DECDEF_LLSWI 50、IRQ/SVC 共享 4KB 栈描述等）；后再按批次 2 实际报告更新跨批衔接
- **覆盖**：T1 23/23（2,987 行）、T2 24/24（24,079 行）
- **最高优先级风险**：① 慢速 SWI 队满静默丢/无错误码（宿主 `vectors.c:207-209`、`llapi.c:279,455-457`）；② 临界区期间 tick 丢弃 + 临界区计数双状态（`llapi.c:145-149,325-328`、`portISR.c:46,116-138`）；③ 栈保护全关 + IRQ/SVC 共用 4KB `.sys_stack`（`FreeRTOSConfig.h:68,110`、`sys_ld.script:104-108`）；④ 伪 IRQ 上下文内 printf/VROMLoaderLoad/vTaskDelete（`SysIRQ.c:27-28,53,58-60,100-101`）；⑤ 内存三口径 200K/160K/276K，`_sbrk` 超链接窗口 60KiB（`llapi.c:613`）；⑥ C++ 红线未落实（`System/CMakeLists.txt:73` 注释、全仓无 `-fno-rtti`、`-lrdimon`）

### 批次 4 完成快照（2026-11-27）

- [x] 2 条只读审计流（UI 核心/SystemUI/CrashLog；GuiLite 与语言/配置资源）完成
- [x] 合并为 `audit/modules/system-graphics.md`（305 行）：统一编号 C15/P9/W3/M9（高严重度 8）；优化候选 OP-UI-01..13、OP-RES-01..06
- [x] 合并者直接核对关键行 >40 处（正文 ✔），修正草稿（GuiLite 实测 4,313 行 / 120,705 B；状态栏/渲染量化复算；GUI 死代码结论核实）
- **覆盖**：T1 12/12（7,607 行），T2 0
- **最高优先级风险**：① 帧缓冲生命周期与异步 flush 冲突/UAF（`UICore.cpp:343-345`、`display_up.c:69-93`、`llapi.c:479`）；② SimpShell `\b` 无符号下溢越界写（`UICore.h:915,1041-1051`）；③ 窗口标题 `pvPortMalloc(strlen)`+`strcpy` 堆溢出（`UICore.h:426-427`）；④ 无界 vsprintf 踩 3.2KB 栈（`UICore.h:219-222`）；⑤ 文件管理器堆/字符串无界（`UICore.cpp:525,546-576`）；⑥ 渲染放大 ≈32.7×/帧（614 SWI、1.06MB/整屏，估算）；⑦ `GuiLite.h` 死代码 4,313 行；⑧ GBK 字模索引无校验（`UICore.h:175-181`）

### 批次 5 完成快照（2026-11-27）

- [x] 3 条只读审计流（SystemFS/warpper/FatFs；KhiCAS 应用胶水 + tjpgdec；键盘头 + GMP/LibTomMath 头）完成
- [x] 合并为 `audit/modules/system-fs-apps.md`（333 行）：统一编号 C19/P9/W5/M9（高严重度 7）；优化候选 OP-FS-01..09、OP-APP-01..07、OP-MATH-01..05
- [x] 合并者抽检 22 组、约 210 行（正文 ✔），修正草稿 7 处（CP936 双表 ~174KB、FR_NO_FILESYSTEM 语义、kcasporing_gl.h 本地副本、vendored 工具链含 arm-none-eabi-nm 等）
- **覆盖**：T1 10/10（4,333 行）、T2 140/140（80,540 行）
- **最高优先级风险**：① 挂载半成品/双入口（`SystemFs.c:104-140`、`UICore.cpp:936-963`）；② CrashLog 必然失效（`CrashLog.c:46-59`、`main.c:141-144`）；③ 断言/异常上下文写 FatFs（`CrashLog.c:317-352`）；④ `memory_load` 条件反转（`khicas_stub.cpp:941-947`）；⑤ guest `f_sync` 与 MSC/VM 并发同一 FTL 映射（`ff.c:1099-1100`、`FTL_up.c:405-420`）；⑥ KhiCAS 96KB 栈 + 32.5KB 未用虚屏；⑦ 渲染 127 SWI/帧、无脏矩形；⑧ C++ ABI/异常符号风险（libcas 引用 `__throw_bad_alloc`）

### 批次 6 完成快照（2026-11-27）

- [x] 2 条只读审计流（构建链/链接脚本/CI/nix；sbtools SB 打包 + sys_signer）完成
- [x] 合并为 `audit/modules/build-and-emu.md`（303 行）：统一编号 C17/P5/W2/M10（高严重度 6）；优化候选 OP-BLD-01..08、OP-SEC-01..05、OP-EMU-01..04
- [x] 合并者抽检 20 组 40+ 处行段（正文 ✔），修正草稿 10 处（T1 计数 6,629、System 脚本 `.data.*` 通配、libelf 不进最终二进制、elf.c 缺陷定位等）
- **覆盖**：T1 23/23（6,629 行）、T2 25/25（8,455 行）；`Other-T2` 空（`OSLoader/Component3rd/CMakeLists.txt` 已归批次 2）
- **最高优先级风险**：① SB 打包失败无门禁（`elftosb.c:456,460`、`sb.c:500-511`、`OSLoader/CMakeLists.txt:134-138`）；② C++ 异常/RTTI 红线（`System/CMakeLists.txt:73,79`）；③ 堆三口径/越窗 60KiB（`sys_ld.script:3`、`newlib_stub.c:43`、`SystemConfig.h:24`）；④ 镜像无签名/可重打包（`sb.c:313,371-377,479-486`、`sys_signer/main.c:129`）；⑤ 产物不可复现（`System/CMakeLists.txt:94-107`、`sb.c:148-157`、`build.yml:82-83`）；⑥ 链接脚本通配缺失→orphan 段落点待 `.map` 验证

## 阶段 2：全量总表与瓶颈排行（只读）——已完成（2026-11-27）

- [x] 汇总输出《全量优缺点总表》至 `audit/02-summary.md`（364 行；6 模块横向对比 + 10 主题瓶颈 + OP-001..OP-044）
- [x] 完成跨模块结构性瓶颈扫描（10 主题：内存三维/显示/SWI 与临界区/时基/键盘/存储与 FS/USB MSC/构建与验证/栈与并发/编码债）
- [x] 输出去重并按“收益 vs 风险”排序的 `OP-XXX` 候选清单（原始 147 条 → 44 条：高 27/中 16/低 1；Top10 按 AGENTS §6 模板展开）
- [x] **[阶段门]** 用户选定进入阶段 3 的优化项（2026-11-28 全选：OP-001、OP-002+OP-003、OP-004、OP-005a）
- [x] 输出阶段 3 单点设计 5 份：`audit/03-design-OP-001.md`、`03-design-OP-002.md`、`03-design-OP-003.md`、`03-design-OP-004.md`、`03-design-OP-005a.md`
- [x] **[阶段门]** 用户批准设计并下令按序实施（2026-11-28 m00211「批准，按顺序开始」；决策：OP-002 D1=重试 1 次、D2-A 超时视为失败并关 GPMI 中断清挂起；OP-003 D1 失败码统一 `1`；OP-005a D1 全量失败写 `-1`）
- [x] 阶段 4 实施：**OP-001/OP-002/OP-003/OP-004/OP-005a 全部完成**（5 个 commit，单点单提交；实测与 A/B 见下方队列表）

---

## 阶段 3–6：固件增量优化队列（阶段 3 设计完成，阶段 4 已实施 9 项 + OP-009c 热修）

### 阶段 3 设计快照（2026-11-28，仅 `audit/`，源码 diff 为空）

| 编号 | 简短标题 | 设计文档 | 改动文件（预计） | 状态 | 实测收益（A/B 摘要） | Commit |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `OP-001` | MSC 应用层边界加固（8 缺陷：INQUIRY/命令缓冲/下溢/binBuf 越界/NULL/FTL 返回码/SCSI resplen） | `03-design-OP-001.md` | `msc_disk.c`、`start.c`、`Config/SystemConfig.h` | **已完成 2026-11-28** | clean build 0 error/9 warning（零新增）；rom.bin 93,012→93,028 B、OSLoader.sb 93,248→93,264 B、ExistOS.sys 不变、SRAM dec 484,189→484,190 B（余 40,098 B）；EmuGII S1 通过至 `Booting...` | `fca3aa2` |
| `OP-002` | MTD 超时重试计数死循环（`retry_cnt--` 不可达）；超时视为失败并清 GPMI 挂起 | `03-design-OP-002.md` | `mtd_up.c`、`start.c`（计数输出） | **已完成 2026-11-28** | clean build 0 error/9 warning（零新增）；rom.bin 93,012→93,188 B、sb 93,424 B、sys 不变、text 91,049 / bss 391,036 / dec 484,189 B；**TEMPORARY 超时注入 A/B**：`MTD Waiting Timeout!` 15 条、每 op ≤2 次尝试（`!1`→`!0`）、无挂死、串口继续至 189 行；S1 冒烟 85 行至 `Booting...` | `63caa01` |
| `OP-003` | GPMI 写/擦完成判定比较错链（失败谎报成功） | `03-design-OP-003.md` | `stmp_gpmi.c` | **已完成 2026-11-28** | clean build 0 error/9 warning；3+/3−；rom.bin 93,196 B、sb 93,424 B、sys 不变；S1 冒烟 81 行、`psense compare ERROR` 0 / `MTD Waiting Timeout` 0 / 至 `Booting...`（正常路径无误报）；真实 psense 失败注入待真机 | `95f8133` |
| `OP-004` | `VM_Unconscious` 字符串字面量 `strcat`（UB + 求值顺序） | `03-design-OP-004.md` | `start.c`、`vectors.c`、`vmMgr.c`（原型） | **已完成 2026-11-28** | clean build 0 error/9 warning；3 files +17/−4；rom.bin 93,172 B、sb 93,408 B、sys 不变、text 91,033 / bss 391,052 / dec 484,189 B；S1 冒烟 91 行、panic 0、至 `Booting...` | `8220f95` |
| `OP-005a` | 慢速 SWI 队满静默丢：最小可见化（计数 + 失败写 `pRet`） | `03-design-OP-005a.md` | `vectors.c`、`llapi.c`、`start.c` | **已完成 2026-11-28** | clean build 0 error/9 warning；+19/−1；rom.bin 93,336 B、sb 93,568 B、sys 不变、text 91,198 / bss 390,888 / dec 484,190 B；S1 150 s / 200 s 冒烟 95 / 121 行、panic/timeout/psense 全 0、至 `Booting...`；**队满注入未完成、计数器无运行时读数**（待验证）；FreeRTOS 返回值语义已静态确认 | `4d75862` |

**实施顺序建议（与用户选定一致）**：OP-001（证据最硬、单文件）→ OP-002+OP-003（同一失败链两端，连续 commit、共用 A/B）→ OP-004（数行、panic 路径、低风险）→ OP-005a（可观测性，与 OP-004 同批不同 commit）。

### 阶段 5 设计快照（2026-11-28，仅 `audit/`，源码 diff 为空）

| 编号 | 简短标题 | 设计文档 | 改动文件（预计） | 状态 | 预期收益（估算） | Commit |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `OP-008` | UI 堆/字符串安全批修（复核 **8 条缺陷** S1–S8：标题 NUL 越界+未判空、标题作格式串、`vsprintf`+256 B 栈缓冲（长路径可溢出 ≤1791 B）、GBK 下标下溢/单侧上界、目录项 255 vs `FF_LFN_BUF+1`=256、路径/`getWholePath` 无界、进入目录 `strlen+1`+`strcat` 尾斜杠 **必然越界 1 B**、`getSuffix` 无界 `strncpy`） | `03-design-OP-008.md` | `System/graphics/UICore.h`、`System/graphics/UICore.cpp`（**GBK 编码**） | **已完成 2026-11-28（门禁全过，待验收/合并）** | 2 commits **+150/−32**；clean build 0 error/9 warning；`sys` **+840 B**（5,275,772）、rom/sb 不变、SRAM 余 40,098 B；EMU-02 PASS（100/94 行，错误 0）；EMU-03 稳定态 golden **match 0.0011**；文件管理器路径实测无回归 | `b82ba80` / `5eb5ecc` |
| `OP-009` | 显示帧缓冲生命周期与异步 flush 解耦（复核 **9 条缺陷** S1–S9：栈悬垂 `&fin`、队列 `portMAX_DELAY` 永久阻塞、`UI_Suspend` 释放缓冲时队列 ≤4 个 flush 持裸指针（UAF）、guest VRAM 指针跨 SWI 异步读（撕裂/换页）、挂起期无闸门、`DisplayReadArea` 同类、`DisplayPutStr` `malloc(strlen)` 少 1 B、无计数、`emergencyBuffer` 静态地址被 `vPortFree`） | `03-design-OP-009.md` | `OSLoader/drivers/display/display_up.c`、`OSLoader/HAL/display_up.h`、`OSLoader/LowLevelAPI/llapi.c`、`OSLoader/start.c`；`System/graphics/SystemUI.c`(GBK)、`UICore.h`、`System/utils/sys_llapi.*`、`llapi_code.h` | **已完成并合并（`86da719`+`c0bb0bd`）** | 消除 4 类 UAF/UB（栈悬垂、suspend UAF、跨 SWI 撕裂、队列永久阻塞）+ 2 处越界写；`sys` +80 B、RAM 约 +16 B；EMU-02 三跑 PASS、EMU-03 稳定态 golden `ratio=0.0000` | `86da719`、`c0bb0bd` |
| `OP-006` | 缺页标志出口统一收口清零（复核确认 **8 个**出入口，S1–S8，非仅 4 类） | `03-design-OP-006.md` | `vmMgr.c`、`vectors.c`、`llapi.c`、`start.c` | **已完成 2026-11-28（待验收）** | clean build 0 error/9 warning（零新增）、+53/−19；rom.bin 93,336→**93,580 B**、sb 93,808 B、sys 5,274,932 不变、text 91,440 / bss 390,644 / dec 484,188（SRAM 余 **40,100 B**）；**EMU-02 A/B PASS**（新 95 行 vs 基线 `3201337` 93 行，标记全一致、panic/timeout/psense=0）；**TEMP 机制注入**：强制标志残留 → guest 失去虚拟中断（205 行、`PageFault Entries:554`），还原后签名恢复（86 行/Info=0） | `84c93da` |
| `OP-009c` | **P0 回归热修**：`disp_suspended` 闸门把**同步** flush 也丢弃 → KhiCAS 进入后每行 flush 全丢（EMU 实测 295 s `Drops`=33,401、画面停在桌面） | `03-design-OP-009-C4C6.md` §3.2 + §13 | `display_up.c`（`DisplayReadArea`/`DisplayFlushArea` 闸门） | **已完成并合并 2026-11-29** | **+8/−2**；clean build 0 error/9 warning、`rom.bin` 94,380 B（+8）、`sb` 94,608 B、`sys` 不变；EMU-02 `op009c-final2` PASS（99 行、错误 0）；EMU-03 golden 三帧 `ratio=0.0000`；**C4-a `op009c-c4a-05` PASS**：KhiCAS 显示、`Drops` 全程 **0**（修复前 33,401）、barrier/panic 0 | `8a181fe` |
| `OP-010` | ZRAM OOM 回退与不可压缩直存（M1 写回事务化 / M2 原页直存 / M3 池满 swap 溢出 / M4 错误码+计数 / M5 配置 / M6 压缩率修正） | `03-design-OP-010.md`（423 行） | `vmMgr.c`、`SystemConfig.h`、`start.c` | **已完成并合并 2026-11-29（OP-010b 修复）** | 先回退（§14：guest 二进制不变，loader 触发 `[MEMORY UNMAP]`，EMU-02 无法发现），再定位根因（§15：`ZRAM_SLOT_MASK (~7u)` 误设 8 B 对齐，本仓库 TLSF 仅 word 对齐 → `~3u` + `ZRAM[] aligned(4)`）；A/B 复现与修复一致，TEMP B/C 覆盖溢出与原页直存；EMU-02+EMU-03 golden（0.0000）双门禁 PASS | `8ded3af` → revert `9281348` → 修复 `aa80359` |
| `OP-039` | 可观测性收尾（M1 loader 任务栈水位 / M2 `.sys_stack` 水位 / M3 TickGen+Skip / M4 HeapMin+ZRAM 计数 / M5 统一输出 / M6 开关） | `03-design-OP-039.md`（386 行，§13 实施记录） | 两套 `FreeRTOSConfig.h`、`start.c`、`llapi.c`、`vmMgr.c`、`memMang.c`、`main.c` | **已完成并合并 2026-11-29** | 6 文件 **+223/−0**；clean build 0 error/9 warning 14 s；`rom.bin` 95,648（+1,268）、`sys` 5,276,116（+264）、**dec 484,189 = 基线（RAM 零增长）**；EMU-02 `op039-final5` PASS；`OP039_ENABLE=0` 体积=基线（rom.bin/sb 逐字节）；loader 栈水位 151–155/260 | `99eff8e` / `69ad475` / `c468c62` |
| `OP-032` | 显示性能：脏矩形聚合+全宽行带批量+状态栏整行+忙等可观测+KhiCAS 脏行 | `03-design-OP-032.md`（449 行 + §14 实施记录） | `UICore.h/.cpp`（GBK）、`kcasporing_gl.c`；`stmp_lcdif.c`、`board_up.c`、`display_up.c/.h`、`llapi.c`、`start.c` | **已完成并合并 2026-11-29** | 10 文件 **+236/−47**；clean build 0/9 warning 12 s；`dec 484,189`=基线（RAM 零增长）、`rom.bin` +136、`sys` +1,008；EMU-02 `op032-final` PASS；EMU-03 `op032-golden4` 两帧 `ratio=0.0000`（crop 22,190,553,409）；KhiCAS 脏行路径实测显示且 `Drops`=0；整屏 SWI/带宽收益 [估] 660→1–3 次、1.06 MB→24.8 KB | `d915de5` / `e1de985` |
| `OP-007` | binBuf 与 VM 页缓存解耦 + offset/短读写加固（LBA 上界已由 OP-001 关闭） | `03-design-OP-007.md`（308 行 + §13 实施记录） | `msc_disk.c`、`start.c`、`SystemConfig.h` | **已完成并合并 2026-11-29** | 3 文件 **+42/−22**；DAT 改私有 `binBufStorage` 32 KiB（0x17834/0x8000，与 `CachePageTotal` 0x4c000/0x2a000 不重叠）+ VROM 160→128（ZRAM 仍 92 页）；cluster3 支持 `offset`/短读写并拒绝越界与块内偏移 ≥512；`_Static_assert` 锁定 64×512 几何；PROGP 前 `mmu_clean_dcache`；clean build 0/9、`dec 484,086`（−104）、EMU-02+EMU-03 golden 0.0000 PASS；TEMP 击打 A/B：旧别名 → guest `Access Invalid`，私有区 → 无 fault | `c2b2af6` / `1054438` |
| `OP-009 C4-b/C5/C6` | OP-009 缺失门禁：C4-b 挂起/恢复循环、C5 悬垂缓冲注入、C6 跳过 barrier 注入 | `03-design-OP-009-C4C6.md` §14 | 无固件改动（TEMP 注入仅实验；仓外 `emu03.py` 增 `--diff-ref`） | **验证完成 2026-11-29（C4-b 残差待修）** | C5-i 注入 FAIL ratio 0.9587 → 还原 PASS 0.0000（M1/M2 闭环）；C6-null PASS（`q=0 inflight=0 dirty=0`）、C6-combined FAIL 0.9587；C4-b：进入/退出可成功（`Drops`=0/Max=0/无 barrier 超时），但恢复后桌面 **0.0183–0.0184**（`probe1`/`run1` 两跑一致，差异集中行 y=374–377、列 x=32/33），8 循环受 300 s 上限与退出丢键/KhiCAS `memory error` 限制；TEMP 全清、最终 EMU-02+EMU-03 双 PASS | 文档 commit（无固件） |
| `OP-009d` | 恢复（resume）后桌面残差：`restoreBuffer()` 未初始化新缓冲→未绘制背景为堆残留、被相邻行 flush 推上 LCD | `03-design-OP-009d.md`（88 行 + §7 实施记录） | `System/graphics/UICore.h`、`UICore.cpp`（GBK） | **已完成并合并 2026-11-30** | 2 文件 **+15/−0**；clean build 0 error/9 warning 13 s；`sys` 5,277,196（+72）、`rom.bin`/`sb` 不变（loader 未改）、`dec 484,086` 不变 | EMU-02 `op009d-final` PASS（159 行）；EMU-03 `op009d-golden` 两帧 0.0000；C4-b `op009d-c4b-p1` 恢复帧 **0.0015**（170 px，原 0.0183–0.0184）；`mc2` 复测同为 0.0015（2 次独立成功恢复） | `235576b` |
| `OP-009e` | KhiCAS 退出键序不稳定（V2）：实测否定「电平接口丢事件」；`Taper HOME` 是入口横幅、`memory error` 是入口内存不足对话框 | `03-design-OP-009e.md`（§11 实施记录） | `keyboard_up.c`、`start.c`；`kcasporing_gl.c/.h`、`khicas_stub.cpp`、`test.cpp` | **已完成并合并 2026-11-30** | 6 文件 **+77/−1**；clean build 0/9 warning 10 s；`sys` 5,277,756（+560）、`dec 484,083`；EMU-02 `op009e-final2` PASS；EMU-03 `op009e-golden2` 两帧 0.0000；C4-b `op009e-c4b-final` 2/2 退出、`Evt==Capt 18/18`、`Ovf 0`、恢复 0.0015；M1 未实施（前提不成立），入口键锁存复位已加；真机 V6/V8 待验 | `8865f62` |
| `OP-009f` | R1：显示批处理残留 flush 缺口（确认框不可见 P1-3 / 停机帧 P1-4 / 恢复白闪 P2-3） | `03-design-OP-009f.md`（§9 实施记录） | `UICore.h`、`UICore.cpp`（GBK） | **已完成并合并 2026-12-04** | 2 文件 **+14/−8**；clean build 0/9 warning 11 s；`sys` +40 B、loader 不变（`dec 484,083`=基线）；EMU-02 `op009f-final3` PASS（399 行）；EMU-03 `op009f-golden2` 两帧 0.0000；A/B：确认框修复后可见（sha `7C5DD654…`）vs 无修复不可见（sha `AF47ADBB…`）；停机帧两版相同（EMU 不可复现→防御性）；C4-b 恢复 0.0015 无回归 | `2bdf865` |
| `OP-009g` | R3：文件管理器刷新失败后的 UI 崩溃路径（P1-2：`refreshDir()` 失败不复位 `*filesCount` → `drawPage()` 解引用 NULL → UI HardFault） | `03-design-OP-009g.md`（§9 实施记录） | `UICore.cpp`（GBK） | **已完成并合并 2026-12-11** | 1 文件 **+11/−0**；clean build 0/9 warning；`sys` +64 B（5,277,860）、loader 不变（`dec 484,083`=基线）；EMU-02 `op009f-r3-final6` PASS；EMU-03 `op009f-r3-golden3` 两帧 0.0000；TEMP 强制 `f_opendir` 失败（`tempA`/`tempB`）两轮 PASS、UI 未挂；真机 V-a/V-b/V-c 待验 | `7892e7b` |
| `OP-009h` | R4：显示生命周期加固（P2-1 屏障/等待超时后仍释放缓冲的 UAF；P2-2 `restoreBuffer` 失败静默冻屏） | `03-design-OP-009h.md`（§9 实施记录） | `UICore.h`/`SystemUI.c`/`sys_llapi.*`/`llapi.c`/`display_up.c/.h`/`start.c` | **已完成并合并 2026-12-11** | 8 文件 **+64/−14**；clean build 0/9 warning；`sys` +208 B（5,278,068）、`rom.bin` +108、`sb` +112；EMU-02 `op009h-r4-final2` PASS；EMU-03 `op009h-r4-golden2` 两帧 0.0000；C4-b `op009h-r4-c4b2` PASS（恢复 0.001462）；TEMP E-07/E-08 均 PASS；真机 V-a/V-b/V-c/V-d + loader 余量 D-28 待验 | `617d17a` |
| `OP-009i` | R5a：观测/语义清理（P2-4 FSR 文案、P2-5 pagefault 计数、P2-7 LBA/FTL 限界、P2-8 脏位图临界区、P2-10 ktimer/intBit 复位、P3-1/P3-8 采样 +1） | `03-design-OP-009i.md`（§8 实施记录） | `vmMgr.c`、`vectors.c`、`llapi.c`、`msc_disk.c`、`FTL_up.c`；`kcasporing_gl.c`、`khicas_stub.cpp` | **已完成并合并 2026-12-11** | 7 文件 **+80/−30**；clean build 0/9 warning；`sys` +96 B（5,278,164）、`rom.bin` +216、`sb` +208；EMU-02 `op009i-r5a-final1` PASS；EMU-03 `op009i-r5a-golden1` 两帧 0.0000；C4-b `op009i-r5a-c4b1` PASS（恢复 0.001462、`IRQMax` 32→33）；真机 V-a~V-e 待验 | `753d268` |
| `OP-009j` | R5b：驱动自旋限界、路径截断拒绝、OOM 安全点、KhiCAS 退出兜底（P2-6/P2-11/P2-12/P2-13 + P3-2/P3-9） | `03-design-OP-009j.md`（§9 实施记录） | `stmp_gpmi.c`、`mtd_up.c`、`start.c`、`keyboard_up.c`；`UICore.h`/`UICore.cpp`、`khicas_stub.cpp` | **已完成并合并 2026-12-11** | 7 文件 **+110/−64**；clean build 0/9 warning；`sys` +232 B（5,278,396）、`rom.bin` +544、`sb` +544；EMU-02 `op009j-r5b-final2` PASS；EMU-03 `op009j-r5b-golden2` 两帧 0.0000；C4-b `op009j-r5b-c4b4` PASS（恢复 0.001462）；真机 D-14/D-19/D-20/D-21/D-29 待验 | `b334e0f` |
| `OP-025` | 构建期硬约束：C++ `-fno-exceptions`/`-fno-rtti` + 去未引用 `-lrdimon` | `03-design-OP-025.md`（§8 实施记录） | `System/CMakeLists.txt`、`System/applications/user/khicas/CMakeLists.txt` | **已完成并合并 2026-12-11** | 2 文件（构建脚本）；clean build 0/9；`sys` −692 B（5,277,704）、异常表 −652 B；同对象去 rdimon 重链 sha256 相同；EMU-02 `op025-final1` PASS；EMU-03 `op025-golden1` 0.0000；C4-b `op025-c4b2` 恢复 0.001462 | `9aac045` |
| `OP-028` | SB 打包产物门禁：`elftosb` 忽略写失败、`fclose` 错误丢弃、构建期无产物校验 | `03-design-OP-028.md`（§9 实施记录） | `OSLoader/CMakeLists.txt`、`Script/verify_sb.cmake`（新增）、`tools/sbtools/elftosb.c`、`tools/sbtools/sb.c` | **已完成并合并 2026-12-11** | 4 文件 **+98/−2**；clean build 0/9；构建内 `verify_sb: OK`；脚本级 7 例全部符合预期（合法 rc0 / 六类损坏 rc1）；失败传播 selftest rc=1（已还原）；EMU-02 `op028-final1` PASS；EMU-03 `op028-golden1` 0.0000；产物尺寸不变（`sys` 5,277,704 / `rom.bin` 97,184 / `sb` 97,408） | `e352266` |
| `OP-038` | 可复现构建与 CI 门禁：`SOURCE_DATE_EPOCH` 驱动 sys 时间戳、sbtools 时间戳/随机填充、PR 触发 + 工具链断言 + sys/rom 复现门禁 | `03-design-OP-038.md`（§9 实施记录） | `System/CMakeLists.txt`、`tools/sbtools/sb.c`、`tools/sbtools/misc.c`、`.gitignore`、`.github/workflows/build.yml` | **已完成并合并 2026-12-11** | 5 文件 **+49/−11**（构建 `+26/−9` / CI `+23/−2`）；clean build 0/9；默认构建 `sys` 尺寸不变（5,277,704）；SDE 双构建 `sys`/`rom` 逐字节一致、`sb` 仍不确定；CI 增加 PR 触发/工具链断言/`build-repro` 比较；EMU-02 `op038-final1` PASS；EMU-03 `op038-golden1` 0.0000；SB 复现性待 `crypto_iv` 定案（V-c） | `70c5e67` / `9473519` |
| `OP-027` | 链接契约与引导镜像头校验：通配段收集 + 显式 unwind 表 + 10 条链接期 ASSERT + 头校验 `&&`→`||` | `03-design-OP-027.md`（§8 实施记录） | `OSLoader/start.c`、`Script/ldr_ld.script`、`Script/sys_ld.script`、`System/CMakeLists.txt`、`OSLoader/CMakeLists.txt` | **已完成并合并 2026-12-11** | 5 文件 **+36/−8**；clean build 0/9；`sys` −111,228 B（5,166,476）、`rom.bin` −712（96,472）、`sb` −704（96,704）；orphan 段 sys 21,358→18 / rom 203→12；RAM 布局逐字节不变；EMU-02 `op027-final2` PASS；EMU-03 `op027-golden1` 两帧 0.0000；半损坏头 A/B（legacy 接受 vs fixed 拒绝）LCD 取证 | `3f5b14b` |
| `OP-037` | System 镜像启用 `--gc-sections`：编译 `-ffunction-sections -fdata-sections` + 链接 GC + `.sysinfo/.init` KEEP 修正 | `03-design-OP-037.md`（§8 实施记录） | `System/CMakeLists.txt`、`Script/sys_ld.script` | **已完成并合并 2026-12-11** | 2 文件 **+6/−6**；clean build 0/9；`sys` −510,492 B（4,655,984，−9.88%）、`rom.bin`/`sb` 不变；GC 丢弃 11,727 段/704,835 B；RAM 起点不变、堆余量 +1,600 B；字库载荷逐字节一致；EMU-02 `op037-final1` PASS；EMU-03 `op037-golden1` 两帧 0.0000；C4-b `op037-c4b1` 恢复 0.001462；真机 D-32 待验 | `9b55ed5` |
| `OP-026` | 堆口径统一与链接期内存契约：`include/MemLayout.h` 单一来源 + guest/loader 常量接线 + 9 条编译期/3 条链接期断言 + guest 堆上界 clamp | `03-design-OP-026.md`（§8 实施记录） | `include/MemLayout.h`（新增）、`CMakeLists.txt`、`SysConf.h`、`SystemConfig.h`、`vmMgr.c`、`newlib_stub.c`、`main.c`、`sys_ld.script`、`ldr_ld.script` | **已完成并合并 2026-12-11** | 8 文件 **+87/−38** + 新增头 52 行；clean build 0/9；`sys` +184 B（4,656,168）、`rom.bin`/`sb` 不变（loader 逐字节一致）；RAM 布局不变；9 条静态断言 + 3 条链接 ASSERT 通过；EMU-02 `op026-final1` PASS；EMU-03 `op026-golden1` 0.0000；C4-b `op026-c4b1` 恢复 0.001462 | `fbb2435` |
| `OP-042` | 契约边角统一：VROM 加载器缺陷（预加载失败传播/摘链/页对齐返回值）+ 未实现 PWR SWI 显式忽略 + `basic_api` VRAM 边界/裁剪/忙等统一 | `03-design-OP-042.md`（§8 实施记录） | `VROMLoader.c`、`SysIRQ.c`、`basic_api.c`、`llapi.c`、`llapi_code.h` | **已完成并合并 2026-12-11** | 5 文件 **+187/−116**；clean build 0/9；TEMP 金丝雀自测 PASS；`sys` +216 B（4,656,384）、loader 三产物不变；EMU-02 `op042-final1` PASS；EMU-03 `op042-golden1` 0.0000；C4-b `op042-c4b1` 恢复 0.001462；真机无新增项 | `aeca819` |
| `OP-040` | 死代码与影子框架清理：GuiLite 整头、`UICore.h` 两处 `#if 0`、`SystemUI.c` LVGL 注释、死 `System/KLib/CMakeLists.txt` | `03-design-OP-040.md`（§8 实施记录） | `GuiLite.h`（删）、`System/KLib/CMakeLists.txt`（删）、`UICore.h`、`SystemUI.c` | **已完成并合并 2026-12-11** | 4 文件 **5,037 删除 / 0 插入**；clean build 0/9；固定 SDE 改前/改后 `sys` 同 sha256（`BDE0DF23…`）证明零字节影响；默认 `sys` 4,656,384（=OP-042，0 B）、loader 三产物不变；EMU-02 `op040-final1` PASS；EMU-03 `op040-golden1` 两帧 0.0000；C4-b `op040-c4b1` 恢复 0.001462 | `ad22dbe` |

### 阶段 5 评审快照（2026-12-02，仅 `audit/`，源码 diff 为空）

| 编号 | 简短标题 | 文档 | 状态 | 结果 | Commit |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `PR-REVIEW` | 23 个有效固件 commit 的合并前代码评审（4 路独立评审 + 主控复核） | `08-pr-review.md` | **评审完成 2026-12-02** | P1×4 / P2×13 / P3×15；无架构阻塞项；修复批次 R1–R5（R1–R3 建议 PR 前修）；已核对无问题项 16 组 | 本次 docs commit |

### 阶段 5 设计批（2026-11-29，5 份 + OP-009c；设计仅 `audit/`，OP-009c 已落地 `8a181fe`）

**待批准决策（均为各设计文档推荐项）**
- `OP-009c`：**A 闸门只拦异步 op**（`disp_suspended && !block`），保留 drain barrier；备选 B「drain 成功即清闸门」。证据 `display_up.c:114-125`、`llapi.c:489`；实测 `op009-c4-probe2`。
- `OP-039`：D1 默认开、D2 内置 watermark、D3 entry-SP、D4 EMU 只断言出现、D5 zram 计数归 039、D6 loader 侧 tick、D8 3 s+30 s 双频、D9 `volatile` 单写者、D10 保留旧行前缀。
- `OP-010`：D1 分层（直存→swap 溢出）、D2 指针低位标志、D3 硬 OOM 保留 panic 带码+计数、D4 独立开关（不改 guest `mem_swap_enable`）、D5 计数进 release、D6 不改容量、D7 顺手修压缩率。
- `OP-032`：D1 聚合放 guest `UI_Display`、D2 全宽行带+16 B 位图、D3 `UI_keyScanner` 每轮末 flush、D4 保留 `setBatch(false)` 兜底、D5 连续段 ≤4、D6 状态栏整行、D7 指示器 86 B 栈缓冲、D8 忙等有界可计数（不砍常量）、D9 不引行缓冲、D10 M6 复用 `virtual_screen`。
- `OP-007`：D1 私有静态区 + M5 加固、D2 VROM 160→128（净 −1,024 B，须 A/B 缺页）、D3 不引 mutex、D4 编译期断言锁定 LBA 常量、D6 越界统一 `return -1`。

**设计阶段对既有结论的修正（后续汇总须沿用）**
1. **OP-009b 回归（P0，已修复）**：`disp_suspended` 在 KhiCAS 整个生命周期置位，而 KhiCAS 与 UI 共用 `LL_SWI_DISPLAY_FLUSH`→`DisplayFlushArea(...,true)` 同步路径（`llapi.c:489`），闸门把 KhiCAS 每行 flush 全丢（EMU `probe2`：295 s `Drops`=33,401、画面停在桌面）。OP-009 验收未覆盖 KhiCAS，故漏检；**修复 = `8a181fe`（OP-009c，闸门只拦异步 op），C4-a `op009c-c4a-05` 已 PASS（`Drops`=0、KhiCAS 显示）**。
2. **OP-007**：`msc_disk.c:323-326,420-425` 的 LBA 越界/NULL 判空**已由 OP-001 `fca3aa2` 修复**；剩余真实缺口 = `offset` 参数未计入上界、短读短写、无编译期断言。OP-036 的 32,512 B 在 guest 堆，对 OSLoader **0 B 可回收**。
3. **OP-032**：真正初始化忙等在 `stmp_lcdif.c:558-578`（约 820 ms）与 `board_up.c:17-53`（非 `display_up.c`）；整屏 SWI 复算 ≈660；空闲流量按全宽行带只能 ↓89.6%（95% 需窄矩形打包，已否决）。
4. **OP-010**：不可压缩容量精确为 77 页（LZO 最坏）/88 页（直存）；3:1 下 276 页从未真正可用（缺口 6,168 B，需 ≥3.19:1）。
5. **OP-039**：guest 任务栈水位已有实测（`vTaskList`），真缺口是 OSLoader 侧 15 任务（trace=0/watermark=0）、4 KiB `.sys_stack`、tick 丢弃、堆低水位。
6. **OP-009 C4-C6**：C4-a 可执行（进入+挂起）；C4-b/C5/C6 的恢复段受 **V1**（EMU 注入 SHIFT/ON 未达 guest，`FP-IN` 到前端面板但固件未响应）阻塞；`esc`=ON/C 已由仓外 EmuGii 键表确证（`hp39gii_frontpanel.c:699`）。

**阶段 4 门禁（每个 OP 必做）**
- 构建：clean build 0 error、warning 数不高于基线 9；`git diff --stat` 仅触及设计文档列出的文件。
- 静态：设计文档 §2 行号未漂移；ISR/异常路径无新增长路径或阻塞调用。
- A/B：按各设计文档 §7 执行；无真机/EMU-01 时以"构建 + 静态"为合并门禁，运行时项登记为待验证。
- 拆分：固件 commit 与模拟器（`EMU-*`）改动严格分离；OP-002/003 成对连续提交。

**设计决策点（已定，2026-11-28 用户批准）**
- OP-002：**D1=M1+M2（重试 1 次，即最多 2 次尝试）**；**D2-A（超时视为失败：关 GPMI 中断、清挂起、`MTD_upOpaFin(0x0E0E0E0E)`）**。
- OP-003：**D1 写/擦失败码统一 `1`**（与读链坏块 −1、空页 1 区分开，`1` 表示"操作失败"）；"读链立即失败"与"统一出口"**不并入**本次，留后续。
- OP-005a：**D1 对所有慢速 SWI 失败路径写 `-1`**（A 全量；契约扩展/50 条包装留 005b）。
- OP-006：**D1-A（内联 `pagefault_end`/`pagefault_fail` 收口 + `volatile`）、D2（E4/E6/E7 静默出口改 panic）、D3-A（ISR 队满计数+清标志）、D4（保留 `g_pagefault_stuck_cnt`）、D5（不改死码分支）**；2026-11-28 批准并已实施（`84c93da`）。

**待验证项（阶段 4 后余留，按优先级）**
- **OP-001**：真机 USB MSC 枚举与 INQUIRY 字段（vendor/product/rev）、LBA40 命令通道往返、cluster3 RAW 读语义（设计 §9 共 6 项）。
- **OP-002**：真机 NAND 超时/坏块注入（当前仅 TEMPORARY 软件注入，非硬件故障场景）。
- **OP-003**：真机 psense 失败注入，确认写/擦错误链实际命中且返回失败。
- **OP-004**：panic 面板人工触发（UND/DAB/VM OOM 路径），确认 `System Panic!` 与原因串正常显示。
- **OP-005a**：队满注入的可复现脚本仍未完成；**计数器运行时读数已取得**（EMU-01 全链路 120 s，`SWI Queue MaxDepth:0` / `SWI Queue Drops:0`，各 2 次采样）；队满失败分支运行时行为仍未实测。
- **OP-006**：V1 `reload_DFLPT_seg()==2`（E1）的真实触发频率与真机 DFLPT 段命中场景（TEMP 注入只模拟"标志残留"机制，非 E1 精确路径）；V2 队满概率/长时间 fault storm；V3 多任务并发下 `bool` 语义；V5 `VM_Unconscious` 是否返回；**计数器采样已解决（OP-006b，`ff9408e`）**：`vBatteryMon`（`start.c:915-935`，每 3 s）追加 `PF Stats: E/P/D` 与 `Queue Stats: SWI MaxDepth/Drops/IO_Timeouts`，EMU-02 120 s 采到 24 次（E 0→573 与 Info 块一致）；`vTask1` 的 `printTaskList` 仍可能被饿死（`start.c:133-145`），故不再依赖它。
- **OP-008**：V4 `filesCount` 上限与 +1 B/项内存增量；V5 `fonts_hzk` 实际长度；V6 GBK 整体往返一致性；V7 `getSuffix` `uint16_t` 下标（不可达）；V8 EMU-03 稳定态 136 px 差异来源；真机文件管理器长名/深层路径边界用例。
- **OP-009c**：**C4-b 8 循环未跑**（单循环只验证了进入；退出键序 = `SHIFT+ON` 触发保护提示后连按 `HOME`，`op009c-c4b-02` 因单次 ENTER 丢失未取得退出/恢复证据），C5（异步回退+缓冲中毒注入）与 C6（跳过 barrier 注入）未做；ENTER 注入成功率需多次注入或更长按住（600 ms 已比 180 ms 稳，但仍非 100%）。
- **汇总看板**：新增 `audit/09-device-pending.md`（2026-12-11）——把 R2–R5、OP-009f/009g 与既有 OP 的真机待验项、EMU 可补做项集中登记（必须真机 27 项 / EMU 可补做 8 项 / 用户决策 1 项）；完成一项即回填设计文档 §7 并更新计数。
- **通用**：**EMU-01 全链路已完成（2026-11-28）**（方法/证据：`audit/04-emu01-fullchain.md`；脚本与日志在仓库外 `out/phase4/emu01/`）：fixture / 上游 `af62335` / 本次 `4d75862` 三组均 boot 到 guest `SYSTEM STATUS`，`Virtual Memory Enable.`=1，panic/timeout/psense 全 0；5 个 OP 的运行时回归随之从 loader 引导段提升到 guest 全链路（USB/psense 注入/panic 面板/队满注入仍属真机或 EMU 专项）。
- **验证链**：**EMU-02 统一入口已完成（2026-11-28）**（脚本 `out/emu02/emu02.ps1`，产物 `out/emu02/runs/<tag>/result.json`）：一条命令完成「构建 → 注入 → 限时运行 → 标记断言 → PASS/FAIL」；说明见 `audit/05-emu02-harness.md`。build 模式假失败已修复（2026-11-28，`Invoke-NativeToLog` 直读 stdout/stderr + 三重成败判定）；自测 `op006-buildfix`/`op006b-counters` 均 build.ok=true；详见该文件 §7-7。

---

## 模拟器与验证链优化队列（与固件 Commit 严格隔离）

| 编号 | 优化目标 | 状态 | 验证结果 | Commit |
| :--- | :--- | :--- | :--- | :--- |
| `EMU-01` | 无头全链路冒烟：跑本次 loader + 本次 System 到 guest `SYSTEM STATUS`；采用“fixture NAND 镜像页 1984 注入”法，不改 EmuGII | **已完成 2026-11-28** | 三组 A/B/C 全链路通过（fixture/上游 `af62335`/本次 `4d75862`）；本次构建多输出 `Flash IO_Timeouts:0`、`SWI Queue MaxDepth:0`、`SWI Queue Drops:0`，panic/timeout/psense 全 0；方法见 `audit/04-emu01-fullchain.md` | `—`（仅 audit 文档；源码/模拟器零改动） |
| `EMU-02` | 统一验证入口：构建 → 注入 → 限时冒烟 → 关键日志断言 → 机器可读结果（`result.json` + 单行 `RESULT`） | **已完成 2026-11-28** | 入口 `out/emu02/emu02.ps1`（仓库外）；自测两条均 PASS（仅运行时 95 行串口 / 含构建 13 s、0 error / 0 warning），断言覆盖 Booting/SystemBooting/SYSTEM STATUS/VM Enable 与 panic/timeout/psense 零值；说明见 `audit/05-emu02-harness.md` | `—`（仅 audit 文档与仓外脚本；源码/模拟器零改动） |
| `EMU-03` | 图形/按键自动化：LCD 截图 + 键盘注入 + **稳定态**像素 golden 门禁，支撑图形层视觉回归 | **部分完成 2026-11-28（修订）**：V3 已完成；V2/V4/V5 未做；**V1 点击不成立（已回退）** | V3：键盘对照 match ratio 0.0011、mismatch→FAIL；V1：QMP 点击 400/800 ms 均无效果（早前“0 差异”为假通过）；F2→F5 文件管理器路径实测可达；详见 `audit/06-emu03-graphics-keys.md` §4.3/§4.4 | `—`（仅 audit 文档与仓外脚本；源码/模拟器零改动） |
| `EMU-04` | EmuGII 外部修改（`stmp3770_lcdif.c`）登记与基线还原策略 | **已完成登记**（`out/phase0/emugii-local-diff.patch`） | — | — |
