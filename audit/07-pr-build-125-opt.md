# PR：`build-125-opt` — 审计驱动的固件加固与性能优化（44 OP · 最终离线交付版 v6.2）

> 状态：**评审就绪（可合并）** ｜ 生成时间：2026-12-26（Asia/Shanghai；**v6.2** = v6.1 + OP-009d 残差收尾：恢复帧 0.0015 → 0.0000）
> 基线：`af62335`（`upstream/build-125` = `tag build-125`，**零改动**） ｜ 主头：**`a6dc518`**（分支 `build-125-opt`，**162 commits**；含 OP-009d 收尾源码 `1e89c3a` 与 golden/docs `a6dc518`；本文件提交后共 163 commits）
> 上一版：v5（2026-12-01，61 commits，`cff64fb`）；v6 补齐评审修复批次、OP-025–044 及离线批 2–5，并新增 2026-12-26 最终复验
> 仓库：`ExistOS-For-HP39GII` ｜ 平台：HP 39gII（STMP3770 / ARM926EJ-S + FreeRTOS + 自研 VM/UI）

## 1. 摘要

`build-125-opt` 把阶段 0–2 审计得到的 **44 条 OP 全部收口**：41 条实现并合并，OP-029 的发布完整性策略（选 B：明文 unsigned + SHA-256 清单）、OP-035 的写同步合并窗口（接受 ≤4096 B / ≤500 ms）、OP-036 的 KhiCAS 内存收敛（保持 `VGL_BAND_ROWS=4`）按用户决策落地；另完成 2026-12-02 代码评审的 R1–R5b 修复批次（OP-009f–009j）和离线批 2–5。

- **正确性 / 安全**：MSC 应用层 8 缺陷、NAND MTD/GPMI 错链与超时、缺页出口、binBuf/页缓存别名、UI 堆/字符串越界、ZRAM OOM、LLAPI 地址/坐标校验、FTL 同步队列、USB DCD/CDC、CrashLog、KhiCAS 桩、tick/时钟等。
- **性能 / 内存**：显示脏行批量（首屏 flush 554→11、数据 969 KB→128 KB 实测）、TLB flush 合并（boot 9,218→2）、`--gc-sections`（System −510,492 B）、KhiCAS 1bpp 路径回收 31,488 B 堆、堆口径统一与链接期契约、tick 丢失补偿。
- **构建 / 质量**：C++ `-fno-exceptions/-fno-rtti`、SB 产物门禁、`SOURCE_DATE_EPOCH` 可复现、编码门禁、死代码清理（−5,037 行）、头文件/键码单一来源、宿主工具加固。
- **验证链**：`verification/`（EMU-01/02/03）入库，模拟器/fixture/golden 锁定，EMU-02 冒烟 + EMU-03 截图/按键/像素回归可复跑；2026-12-26 复验 PASS（见 §5）。

## 2. 规模与指纹

- `af62335..a6dc518`：**162 commits**、**173 files、+21,817 / −6,176**。
  分组：`OSLoader/` 35 files +1,948/−473；`System/` 30 files +1,386/−5,651；`include/` 2 +148；`Script/` 5 +290/−8；`tools/` 6 +171/−41；`.github/` 1 +34/−2；根文件 6 +162/−1；`audit/` 75 +16,324；`verification/` 13 +1,354。
- 固件字节表（固定 `SOURCE_DATE_EPOCH=1700000000` 干净构建）：

| 产物 | 基线 `af62335` | 最终 `a6dc518` | 变化 | SHA-256（final） |
| :--- | ---: | ---: | ---: | :--- |
| `ExistOS.sys` | 5,274,932 B | **4,658,640 B** | **−616,292 B（−11.68%）** | `670b05ef61c0430965a4b692c36d533ef94bf88a8d29b89e7ddaae5011bbe434` |
| `rom.bin` | 93,012 B | **98,972 B** | +5,960 B | `79f3c2cd5fff63d604311dab2878b93d01d492af733cac4a3f3fa7facbf2bdc4` |
| `OSLoader.sb` | 93,248 B | **99,200 B** | +5,952 B | 本次实测 `638fb704…`（仅记录；SB 含未定义 `crypto_iv`，不承诺可复现） |

- `sys.elf` text 4,654,099 / data 4,532 / bss 28,896 / dec 4,687,527；`rom.elf` text 96,856 / data 2,116 / bss 389,244 / dec 488,216；`System Symbol Hash:9ac35d6f`。
- 最新复验（2026-12-26，主树 `a6dc518`，`git_dirty=false`）：**0 error / 9 warning**（=基线）、EMU-02 `op009d-main-emu02` **PASS**（90 s、143 行）、EMU-03 `op009d-main-emu03` **PASS**（285 s、570 行，golden 3 帧 0.0000）、C4-b `op009d-main-c4b` **PASS**（250 s、548 行，t=165/228/242 全部 0.0000）、编码门禁 OK（353 files）、`git diff --check` OK。详见 `audit/12-op009d-residual.md`。
- **OP-009d 残差收尾**：恢复帧 **170 px（0.001462）→ 0 px（0.0000）**；根因 `enableFuncKey()` 将 `height` 缩到 96（恢复后 `refreshWindow()` 只画到 y=95）+ 首次启动 `checkFS()` 的 x=0 提示残影 52 px；源码 `1e89c3a`（2 files +8/−1）；`desktop2` / `e03-khicas-260` golden 已刷新并 4/4、3/3 复验 0.0000。详见 `audit/12-op009d-residual.md`。
- 离线尾巴（见 `audit/11-offline-tail.md`）：E-03 golden 集已入库并复验 `e03-shipped-r01` PASS（315 s、4/4 ratio 0.0000）；OP-020 OOM 注入 fixed 臂 PASS、负向对照命中 `Access Invalid Address:01fffffc`；跨 gate 加入 `Access Invalid Address` 失败判据（`baa8eb7`）后 `lead-tail-emu02` / `lead-tail-emu03` 复跑 PASS（新 marker=0）。

## 3. OP 总表

| OP | 主题 | 结果 / 要点 |
| :--- | :--- | :--- |
| OP-001 | MSC 应用层边界 | 已合并：INQUIRY/命令缓冲/LBA40/返回值 8 缺陷 |
| OP-002 | MTD 超时重试 | 已合并：重试有界，超时视为失败并清 GPMI 挂起 |
| OP-003 | GPMI psense 完成链 | 已合并：写/擦失败不再静默成功 |
| OP-004 | `VM_Unconscious` 字面量写 | 已合并：局部缓冲替代 `strcat` |
| OP-005 | 慢速 SWI 队满（005a） | 已合并：计数 + 失败写 `pRet`，不再静默丢 |
| OP-006 | 缺页标志出口 | 已合并：出口统一清零 + 计数（006b） |
| OP-007 | binBuf 与 VM 页缓存解耦 | 已合并：私有 32 KiB `binBuf`，VROM cache 160→128 |
| OP-008 | UI 堆/字符串安全 | 已合并：标题/格式串/GBK/路径/目录 8 类缺陷 |
| OP-009 | 显示帧缓冲生命周期 | 已合并：009c 同步闸门、009d 恢复整屏重绘；009f–009j 为评审修复批次 |
| OP-010 | ZRAM OOM 回退 | 已合并（010b 修槽位掩码对齐）：不可压缩直存 + swap 溢出 |
| OP-011 | FTL sync / clear-all 队列化 | 已合并：统一经 FTL 服务任务，消除数据竞争 |
| OP-012 | swap/数据区边界 | 已合并：2 KB 扇区口径、静态断言、flash 页上界校验 |
| OP-013 | loader-RAM 指针校验 | 已合并：`checkAddressValid` 按权限校验，取消白名单 |
| OP-014 | 慢速 SWI 参数校验 | 已合并：三处指针/矩形校验补齐 |
| OP-015 | 显示层边界与面板等待 | 已合并：矩形/字模/字符串边界 + 等待超时显式化 |
| OP-016 | SimpShell 退格下溢 | 已合并：第 0 列下溢修复 + 编辑键映射 |
| OP-017 | ON 组合键 | 已合并：ON 采样前移，恢复 ON+Fx 同批组合 |
| OP-018 | FS 就绪契约 | 已合并：mount 成功为唯一就绪判据 + mkfs 后 remount |
| OP-019 | CrashLog 故障路径 | 已合并：SP 校验、按故障 SP 采样、短写检查、重入守卫 |
| OP-020 | KhiCAS 桩缺陷 | 已合并：memory_load 反转/fr/句柄泄漏/OOM 野指针 free（OOM 注入未做） |
| OP-021 | 时钟 LOCK/BUSY 有界等待 | 已合并：PLL 1 ms 上限 + 分频范围校验（CPU 1..1023 / HCLK 1..31） |
| OP-022 | tick 精度校准 | 已合并：1 kHz reload 按 32.768 kHz XTAL 标定 |
| OP-023 | 定时器守护任务阻塞 | 已合并：队满丢 timer IRQ、不阻塞（可观测） |
| OP-024 | 调试输出治理 | 已合并：ISR 日志改无锁环 + 状态打印限频 |
| OP-025 | C++ 红线 | 已合并：构建期强制 `-fno-exceptions/-fno-rtti`，去 `-lrdimon` |
| OP-026 | 堆口径统一 | 已合并：`include/MemLayout.h` 单一来源 + 9 编译期/3 链接期断言 |
| OP-027 | 链接契约与镜像头 | 已合并：通配段收集 + unwind 表 + 10 条 ASSERT + 头校验 `&&`→`||` |
| OP-028 | SB 打包产物门禁 | 已合并：`verify_sb.cmake` + 写失败传播 + 产物结构校验 |
| OP-029 | 镜像完整性策略 | 已决策并实施：选项 B（unsigned 明示 + 每版 SHA-256 清单，0 固件改动） |
| OP-030 | USB DCD/CDC | 已合并：DCD 有界等待、UNPLUGGED 上报、DeviceAddr、768 B CDC、环回绕 |
| OP-031 | 宿主工具加固 | 已合并：sys_signer/sbtools 不可信输入边界（27+10 语料） |
| OP-032 | 显示性能 | 已合并：脏行聚合 + 全宽行带 + 状态栏整行 + 脏行 KhiCAS |
| OP-033 | 缺页/页表性能 | 已合并：TLB flush 合并（boot 9,218→2，释放页 76.31→13.91 ms） |
| OP-034 | 临界区快路径 + tick 补偿 | 已合并：`ll_enable_irq` SWI 快路径 + owed tick 上限 64（640 ms） |
| OP-035 | FS 写放大与错误分层 | 已合并：同一句柄写同步合并 ≤4096 B/≤500 ms；错误码/TRIM 返回值透传 |
| OP-036 | KhiCAS 内存收敛 | 已合并：1bpp 路径静态 4 行带 + 8bpp 虚屏惰性分配，净回收 31,488 B |
| OP-037 | System `--gc-sections` | 已合并：sys −510,492 B（−9.88%），RAM 起点不变 |
| OP-038 | 可复现构建与 CI 门禁 | 已合并：`SOURCE_DATE_EPOCH`、PR 触发/工具链断言/双构建 `cmp`；CI 首跑 2026-12-26 通过（run 3，见 `audit/13-ci-first-run.md`） |
| OP-039 | 可观测性 | 已合并：栈水位、tick 丢/补、ZRAM/swap、堆低水位、统一统计行 |
| OP-040 | 死代码与影子框架清理 | 已合并：GuiLite.h 等共 −5,037 行（镜像字节不变） |
| OP-041 | 编码治理 | 已合并：源码 UTF-8 + `-finput-charset/-fexec-charset` + 编码门禁 |
| OP-042 | 契约边角统一 | 已合并：VROM 加载器/ PWR SWI / `basic_api` VRAM 边界与裁剪 |
| OP-043 | 头文件自洽与键码单一来源 | 已合并：`include/KeyCodes.h` 归一、头守卫冲突修复 |
| OP-044 | EMU 验证链固化 | 已合并：`verification/` 9 文件入库，fixture/QEMU/golden 锁定，fail-closed |

评审修复批次：OP-009f `2bdf865`（R1）、OP-009g `7892e7b`（R3）、OP-009h `617d17a`（R4）、OP-009i `753d268`（R5a）、OP-009j `b334e0f`（R5b）。逐 OP 的完整 commit 列表、设计证据、A/B 数据、回滚命令见 `audit/TASKS.md` 与 `audit/03-design-OP-*.md`。

## 4. 评审重点（按风险优先看）

1. **显示语义变化**（OP-009/009c/009d/009f–009j/015/032）：guest flush 改同步；挂起/恢复 barrier（500 ms 超时仅计数）；恢复整屏重绘；批量绘制 16 B 行位图、≤4 段、flush 上限 32,512 B。看 `OSLoader/drivers/display/display_up.c`、`OSLoader/LowLevelAPI/llapi.c`、`System/graphics/UICore.{h,cpp}`。
2. **内存布局 / ZRAM**（OP-007/010b/026/036/037）：`binBuf` 32 KiB 私有区；ZRAM 槽位低 2 位编码 + `~3u` 掩码 + 4 B 对齐；`MemLayout.h` 单一来源；`--gc-sections` 的 KEEP 符号。看 `OSLoader/start.c`、`OSLoader/VmMgr/vmMgr.c`、`System/applications/user/khicas/kcasporing_gl.c`。
3. **调度 / 时基**（OP-034/022/023）：`ll_enable_irq` SWI 入口快路径直接写 `vm_enable_irq`；owed tick 上限 64 防追帧 livelock；tick 标定常量。看 `OSLoader/vectors.c`、`OSLoader/LowLevelAPI/llapi.c`、`OSLoader/drivers/timer/stmp_timer.c`。
4. **文件系统**（OP-011/035）：FTL sync/clear-all 经 FTL 任务；同句柄写同步合并（close/句柄切换/删除/写失败强制 flush）；掉电窗口 ≤4096 B / ≤500 ms 已经用户确认。看 `OSLoader/HAL/FTL_up.c`、`System/applications/user/khicas/khicas_stub.cpp`、`System/filesystem/fatfs/diskio.c`。
5. **外设 / 时钟 / 键盘**（OP-017/021/030）：ON 采样前移改变同批键的时序；PLL LOCK 1 ms 上限与分频范围；USB DCD 有界等待和 CDC 768 B 大包。看 `OSLoader/drivers/input/stmp_gpio.c`、`OSLoader/drivers/stmp_clkctrl.c`、`OSLoader/drivers/stmp_usbdcd.c`。
6. **构建 / 链接**（OP-025/027/028/037/038/041）：C++ 编译选项、链接 ASSERT、`verify_sb` 门禁、`SOURCE_DATE_EPOCH` 与 CI 复现检查、编码/CRLF 门禁。看 `System/CMakeLists.txt`、`OSLoader/CMakeLists.txt`、`Script/sys_ld.script`、`.github/workflows/build.yml`。

## 5. 验证与证据

| 检查（2026-12-26 最终复验） | 结果 |
| :--- | :--- |
| 固定 SDE clean build | **PASS**：0 error / 9 warning；`verify_sb: OK`；`sys`/`rom.bin` 与 canonical 哈希一致 |
| EMU-02 `lead-final-emu02` | **PASS**：90 s、223 行；Booting 2 / SystemBooting 1 / STATUS 2 / VMEnable 1；panic/timeout/psense/noSystem/interrupted 全 0；`git_dirty=false` |
| EMU-03 `lead-final-emu03` | **PASS**：285 s、600 行、3 shots；golden `desktop2` 三帧 t=200/230/260 全部 `ratio=0.0000`（changed 0/116,289）；异常标记全 0；`git_dirty=false` |
| 编码门禁 | **PASS**：`encoding gate: OK (353 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)` |
| `git diff --check` | **PASS**（exit 0） |

- 复验命令、markers 与完整证据索引：`audit/10-final-delivery.md`、`audit/11-offline-tail.md`；原始日志在仓外 `out/final-delivery/`，运行结果在 `out/emu02/runs/lead-final-emu02/`、`out/emu03/runs/lead-final-emu03/`、`out/emu03/runs/lead-tail-emu03/` 等。
- 加强判据后复跑（`baa8eb7`, dirty=false）：`lead-tail-emu02` PASS（90 s、221 行、`no_access_invalid=true`）、`lead-tail-emu03` PASS（285 s、599 行、golden 0.0000）。
- OP-009d 收尾后主树复跑（`a6dc518`, dirty=false）：`op009d-main-emu02` PASS、`op009d-main-emu03` PASS（golden 0.0000）、`op009d-main-c4b` PASS（3 帧 0.0000）。
- 历史 canonical（批 4）：`out/emu02/runs/lead-batch4-emu02/`、`out/emu03/runs/lead-batch4-emu03/`；各 OP 的 A/B、TEMP 注入、C4-b/负向测试见对应 design 文档与 `audit/TASKS.md`。
- 可复现性：`sys` 与 `rom.bin` 逐字节可复现（与批 4 哈希一致）；`OSLoader.sb` 因 `crypto_iv` 未定义行为尚不承诺可复现（待真机 A/B）。

## 6. 未覆盖 / 待真机（不阻塞评审）

| 类别 | 数量 | 说明 |
| :--- | ---: | :--- |
| 必须真机 | **64** | D-01–D-64，见 `audit/09-device-pending.md`：USB MSC/CDC 枚举与插拔、NAND 超时/psense 注入、面板时序、掉电、KhiCAS 进出、键速/组合键、时钟/分频边界、tick 长稳、loader 余量等；**EMU 不能替代** |
| EMU 可补做 | 0 | 原清单 E-01–E-06 已于 2026-12-12 完成（E-07/E-08 于 R4 完成） |
| 仅需用户决策 | 0 | OP-029 选 B、OP-035 参数、OP-036 `VGL_BAND_ROWS=4` 已定 |

其它未闭环：SB 可复现 `crypto_iv` 仍待真机 A/B；CI 首次真实运行已于 2026-12-26 通过（run 3 `51891493654`；首跑两次修复 `b1b8e740`/`10e1f001`，见 `audit/13-ci-first-run.md`）。OP-020 OOM 注入、E-03 golden 入库（`audit/11-offline-tail.md` §1–§3）与 OP-009d 残差收尾（`audit/12-op009d-residual.md`）已于 2026-12-26 完成。

## 7. 合并建议

- **不要 squash**，保留逐点 revert 粒度；完整 163 个 patch 按时间序在 `out/pr/patches/`，可直接 `git am`。
- 也可使用 `out/pr/build-125-opt.bundle`（`af62335..build-125-opt`，需本地已有 `af62335`）。
- `upstream/build-125` 保持 `af62335` 零改动；本分支已推送到 `origin/build-125-opt`，fork 草稿 PR #1（仅触发 CI、不合并；见 `audit/13-ci-first-run.md`）；正式上游 PR/合并由维护者决定。
- CI 首跑已通过：run 3 `51891493654`（2026-12-26，ubuntu-26.04；工具链断言 + 双构建可复现门禁 + manifest + artifact）；首跑修复见 `audit/13-ci-first-run.md`。

## 8. 材料清单（`out/pr/`）

- `PR.md`：本文件副本（v6.2）
- `patches/`：**163 个 `.patch`**（`git format-patch af62335..HEAD`，到包含本文档的最终 docs 提交）
- `build-125-opt.bundle`：`af62335..build-125-opt` 的离线 bundle
- `evidence/`：`lead-final-emu02/03`、`lead-tail-emu02/03`、`e03-shipped-r01`、`op020-oom-fixed` / `op020-oom-prefix-neg`、`op009d-tail-*`（fix1 / fix2 verify / fix2 C4-b / e03 update+verify）与 `op009d-main-emu02` / `op009d-main-emu03` / `op009d-main-c4b` 结果、`INDEX.md` 证据索引、TEMP 注入 diff 与日志；各 `lead-*` 验证结果
- `SHA256SUMS`：包内文件校验清单（`sha256sum -c SHA256SUMS`）

## 9. 复现命令

```bash
cd D:/github/HP39GLL/ExistOS-For-HP39GII
export SOURCE_DATE_EPOCH=1700000000
export EXISTOS_PATH_PREPEND='D:/tools/existos-dev/EmuGII/build/qemu/build;D:/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin;D:/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin;D:/tools/existos-dev/pyninja/bin'
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=D:/github/HP39GLL/ExistOS-For-HP39GII/toolchain.cmake \
  -DCMAKE_MAKE_PROGRAM=D:/tools/existos-dev/pyninja/bin/ninja.exe
cmake --build build --parallel 8
python verification/emugii_gate.py --skip-build --tag lead-final-emu02 --seconds 90
python verification/emu03_visual.py --tag lead-final-emu03 --seconds 285 \
  --schedule 'f2@142,200,230,260' --golden-set desktop2 \
  --diff-crop '22,190,553,409' --key-hold-ms 600
python Script/check_encoding.py
```

## 10. 文档索引

- `audit/TASKS.md` — 总进度看板（OP 状态、commit、A/B、回滚）
- `audit/00-baseline.md` — 阶段 0 基线；`audit/02-summary.md` — 阶段 2 总表与 OP 排行
- `audit/03-design-OP-001..044.md` — 每项设计、实施、证据、残留
- `audit/08-pr-review.md` — 代码评审（P1/P2/P3）与 R1–R5b 回填
- `audit/09-device-pending.md` — 真机 64 项 + EMU/决策记录
- `audit/10-final-delivery.md` — 2026-12-26 最终离线交付复验；`audit/11-offline-tail.md` — 离线尾巴；`audit/12-op009d-residual.md` — OP-009d 残差收尾
- `verification/README.md` — EMU-01/02/03 验证链用法与锁定资产
