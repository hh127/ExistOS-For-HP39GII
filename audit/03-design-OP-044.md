# OP-044 EMU 验证链固化（设计 + 实施记录）

> 分支：`opt/op-044-verify`（父 `842866e` = OP-012 文档提交）。
> 提交：验证链 `256259a`（verification/ 9 文件）+ `f640c03`（CI 语法门）+ 本设计文档提交。
> 仓库外依赖：EmuGII `master` @ `c1d2400`（QEMU 子模块 `29e39cbd`，运行版本「QEMU emulator version 10.1.5」）。

## 1. 问题定义（改动前）

### 1.1 验证链全部位于仓库之外
阶段 0/1 建立的两条端到端验证链（EMU-02 启动冒烟、EMU-03 视觉回归）只存在于工作区外：
- `out/emu02/emu02.ps1`（294 行）：构建→NAND 注入→qemu 90 s→串口 marker 断言→`result.json`；
- `out/emu03/emu03.py`（519 行）：按键日程注入→PPM 截图→golden 裁剪比对；
- `out/phase0/{configure-ninja,build-ninja}.ps1`：构建封装。
`00-baseline.md:208` 已记录「仓库内无模拟器源码、无自动化验证脚本」；这些脚本不入版本库，换机器/换会话即丢失，任何回归都无法复现。

### 1.2 外部模拟器未锁定版本
EmuGII 是独立 Git 仓（`00-baseline.md:183-194`）：位于 `D:\tools\existos-dev\EmuGII`，分支 `master` @ `c1d2400`；且有**未提交本地修改** `src/hw/display/stmp3770_lcdif.c`（+4 行）。换一次 `git pull` 或重建，验证结论就可能不再可比，而仓库内没有任何记录。

### 1.3 NAND 注入契约靠脚本常量约定
把 `ExistOS.sys` 注入 128 MiB flash fixture 的方式是隐式契约：page 大小 2048 B、payload 1984 B、首个系统页 1984、目标偏移 1984×2048=4,063,232、尾部 pad `0xFF`、注入后读回双魔数 `EF E0 5A EF DE AF CD FE`。这些常量散落在仓外脚本里，fixture 本身（`tests/ExistOS/flash.initial.bin`）也没有哈希登记。

### 1.4 失败不可机器判定
两个脚本只打印人读文本：成功/失败均以 0 退出（或依赖人工查看截图 ratio），CI 无法据此判红；缺少「环境缺失 / 注入失败 / 断言失败」的分类退出码。

### 1.5 golden 基准未入库
`desktop2` 三帧基准截图只存在于 `out/emu03/golden/`，既无哈希清单也无版本记录，无法判断基准何时被谁刷新。

## 2. 方案（改动后）

### 2.1 新增文件表
全部新增于 `verification/`（另改 `.gitignore` 与 CI）：

| 文件 | 规模 | 作用 |
| --- | --- | --- |
| `emugii_gate.py` | 422 行 / 18,480 B | EMU-01/02：环境校验→可选构建→注入→运行→断言→`result.json`，fail-closed |
| `emu03_visual.py` | 564 行 / 24,953 B | EMU-03：按键日程、截图、golden 比对，fail-closed |
| `emulator-lock.json` | 47 行 | 模拟器/fixture/注入参数/期望 marker 的锁定清单 |
| `emugii-local-diff.patch` | 3,442 B | EMU-04：外部仓本地修改登记（+4 行） |
| `golden/manifest.json` | 12 行 | golden 三帧 sha256 清单 |
| `golden/desktop2/shot-{200,230,260}.png` | 23,739 / 23,748 / 23,750 B | 基准帧（576×1152） |
| `README.md` | 106 行 | EMU-01..04 对应表、前置条件、env、命令、退出码、刷新流程 |
| `.gitignore` | +4 行 | 忽略 `__pycache__/` 与 `*.pyc` |
| `.github/workflows/build.yml` | +2 行 | CI 对两个脚本做 `py_compile` 语法门 |

### 2.2 路径可移植化
两个脚本不再硬编码 `D:\…`：
- 模拟器根：`EXISTOS_EMUGII_ROOT` 覆盖，缺省按「脚本所在仓库同级 tools」探测，找不到即 exit 2；
- 仓库根/输出根/golden 目录：`EXISTOS_REPO`、`EXISTOS_VERIFY_OUT`、`--golden-dir`，缺省 `<script>/golden`；
- PATH 前置：`EXISTOS_PATH_PREPEND`（缺省 `C:/msys64/mingw64/bin`）；
- 构建器：`EXISTOS_CMAKE`/`EXISTOS_MAKE`；
- 结果目录沿用 `out/{emu02,emu03}/runs/<tag>` 约定，便于历史比对。

### 2.3 锁定与失败语义
`emulator-lock.json` 记录四类事实：
1. **溯源**：EmuGII commit `c1d2400`、QEMU 子模块 `29e39cbd`、运行版本 `10.1.5`；
2. **资产哈希**：`qemu-system-arm.exe` 33,521,483 B / `a4e4ba25…`、`EmuGii.exe` 78,585 B / `5e8fa88d…`、fixture 134,217,728 B / `f0d0917d…`；
3. **注入契约**：page_size/system_page/system_offset/pad/magic；
4. **期望 marker**：Booting 2、System Booting 1、SYSTEM STATUS 1、VM Enable 1，其余 0。
校验策略：**fixture 哈希为硬失败**（不匹配 exit 2）；qemu/launcher 哈希默认仅 WARN（允许同版本重建导致的字节漂移），`--strict-lock` 时升级为硬失败。
退出码：**0** 通过；**1** 断言失败（有 run 目录、`result.json` verdict=FAIL）；**2** 环境/构建/注入错误（fail-closed，不产生误导性 PASS）。

### 2.4 注入契约显式化（与改前常量一致）
| 参数 | 值 |
| --- | --- |
| NAND page_size | 2048 B |
| 系统 payload（system_page） | 1984 B |
| 首系统页索引 | 1984（= 4,063,232 B 偏移） |
| 尾部填充 | `0xFF` |
| 镜像有效标记 | `EF E0 5A EF DE AF CD FE` |
| 读回校验 | 注入后重读首 1984 B 的首 8 B 必须等于 magic，否则 exit 2 |

### 2.5 EMU-04 边界
模拟器本体仍留在仓库外（本仓不 vendoring qemu）。`verification/emugii-local-diff.patch` 与 lock 中的 `local_modifications` 字段共同登记外部仓的本地改动；README 说明如何按 lock 的 commit 重建。

### 2.6 CI 边界
GH Actions 运行在 ubuntu 且无模拟器/flash fixture/Pillow v2.2 环境，故 CI 只做**语法门**（`python3 -m py_compile`），不做 e2e；e2e 明确要求 Windows + `C:/msys64/mingw64/bin` + EmuGII 构建产物，由 `verification/README.md` 的前置条件一节声明。

## 3. 证据

### 3.1 入库资产与锁定值
- golden 三帧 sha256：`shot-200` `64e06625b4b8206ea082b724b9837a948bc80883e2b67c11f02343f67b7242d9`、`shot-230` `b8f21ec4b27cb4018a36ac2c786bab8f1288a820952da9409221df332c6c3de4`、`shot-260` `46ea25e603f82b0ac961a388ae5f3675c1aef15ec1ecc7fb77050208dfbe9624`；与 `out/emu03/golden/desktop2/` 逐一 sha256 核对一致。
- 本地修改补丁 sha256：`699ad8675f3051729507c232df94413d9f52a7c4eb777c182493dde6dda7f488`（3,442 B），与外部仓登记文件字节相同。
- lock 内 pinned：qemu `a4e4ba25…`、launcher `5e8fa88d…`、fixture `f0d0917d…`（全部为仓库外实测值）。

### 3.2 环境校验
`python verification/emugii_gate.py --check-env` → exit 0：
- `fixture_sha256` = lock 值 `f0d0917d…`；
- `qemu_version` = `QEMU emulator version 10.1.5`；
- `rom_exists`/`sys_exists`/`qemu_exists` 全 true。

### 3.3 EMU-02（EMU-01/02 合一）实测
`python verification/emugii_gate.py --tag op044-final1 --skip-build --seconds 90` → **PASS**（GATE_RC=0）：
- run 目录 `out/emu02/runs/op044-final1`，串口 115 行；
- markers：Booting 2 / System Booting 1 / SYSTEM STATUS 1 / Virtual Memory Enable 1；panic、timeout、psense、noSystem、interrupted 全 0；
- 注入：sys 4,656,440 B / `bde0df23…`（= OP-012 SDE 构建），image sha256 `d9ff47b166a69ed75155da6f96e0ce0e7b4067df5e585842e7d9d45045a117f6`；
- 与仓外脚本历史记录 `op012-final1` 的 image sha256 **完全一致**，证明固化版与仓外版行为等价；
- 90 s 硬超时后 `killed_alive=true`，stderr 41,015 B（含 EMU-PROFILE/SVC-HIST）。

### 3.4 EMU-03 视觉回归实测
`python verification/emu03_visual.py --tag op044-golden1 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600` → **PASS**（VIS_RC=0）：
- 250 s、串口 167 行、截图 2 帧（576×1152）、actions 1（f2@142）；
- golden `desktop2` ok=True，crop `[22,190,553,409]`，**t=200/230 ratio 均 0.0000（changed 0 / 116,289）**；
- markers：Booting 2 / System Booting 1 / SYSTEM STATUS 2 / VM Enable 1，异常项全 0；
- run 目录 `out/emu03/runs/op044-golden1`。

### 3.5 负向测试（fail-closed）
| 场景 | 结果 |
| --- | --- |
| `--fixture build/System/ExistOS.sys` | exit 2；stderr `ERROR: NAND fixture mismatch: … is 4656440 B sha256=bde0df23…, lock expects 134217728 B sha256=f0d0917d…`；未生成 run 目录 |
| `--sys out/op027/ExistOS-corrupt.sys`（第二魔数被改成 `21 AF CD FE`） | exit 2；`inject failed: injected magic mismatch: EF E0 5A EF 21 AF CD FE`；run 目录 `out/emu02/runs/op044-neg-magic` |

### 3.6 静态与格式检查
- `python -W error::SyntaxWarning -m py_compile verification/emugii_gate.py verification/emu03_visual.py` → OK（首版 docstring 有 `\e` 转义告警，已改 raw docstring）；
- 两个脚本与 README/lock/manifest 均为 ASCII + CRLF，符合仓库文本约定；golden PNG 未被 ignore（`git check-ignore` 无命中）。

## 4. 复跑命令

```bash
# 0) 环境自检
python verification/emugii_gate.py --check-env
# 1) 构建 + 启动冒烟（0 error，warning ≤ 9）
python verification/emugii_gate.py --tag local-final1 --seconds 90
# 2) 只跑冒烟（复用现有 build/）
python verification/emugii_gate.py --tag local-final2 --skip-build --seconds 90
# 3) 视觉回归
python verification/emu03_visual.py --tag local-golden1 --seconds 250 \
  --schedule "f2@142,200,230" --golden-set desktop2 \
  --diff-crop "22,190,553,409" --key-hold-ms 600
```

## 5. 风险与取舍
1. **qemu 重建哈希漂移**：同版本重建也可能字节不同 → qemu/launcher 哈希默认只 WARN，fixture（真正决定 NAND 初态）硬失败；需要严格复现时用 `--strict-lock`。
2. **golden 对字体/主题/UI 文案敏感**：任何屏显变化都会让 ratio 上升；因此保留 crop 区域（状态栏之外）与 `max_ratio 0.005` 阈值，并在 README 给出「确认无回归后刷新 golden + manifest」流程。
3. **Windows + msys64 依赖**：qemu 需要 `C:/msys64/mingw64/bin` 在 PATH；脚本用 `EXISTOS_PATH_PREPEND` 前置，Linux/CI 上 e2e 不可用（CI 只做语法门）。
4. **Pillow 依赖**：`emu03_visual.py` 需 Pillow 做 PPM 解码/裁剪比对；缺失时脚本以 exit 2 明确报环境错误。
5. **模拟器仍在仓库外**：本仓只固化「链条 + 锁定清单 + 差异登记」，不 vendoring qemu；重建需按 README 操作（clone EmuGII @ c1d2400、应用 patch、build）。
6. **负载敏感性**：90 s/250 s 为固定时长，慢机器上若 KhiCAS 尚未就绪，marker 断言会红 → 属于真实失败信号，不自动放宽。

## 6. 真机验证
无新增真机项（保持 32 项）：本 OP 只固化验证链与锁定清单，不改变固件字节（见 §3.3 sys sha 与 OP-012 相同）。

## 7. 回滚
```bash
git revert f640c03 256259a   # 先撤 CI 语法门，再撤 verification/
```
回滚后仓外脚本（`out/emu02`/`out/emu03`）仍可独立使用，二者互不依赖。

## 8. 实施记录
- 新增文件拷贝：golden PNG 与本地修改 patch 用文件复制（sha256 逐一核对），文本文档经 UTF-8/CRLF 规范化；
- 首次 e2e 暴露 `emugii_gate.py` 的 `SyntaxWarning`（docstring 内 `D:\` 转义）与 golden/manifest 行尾问题，已在提交前修正；
- 提交：验证链 `256259a`（10 文件 +1,155）、CI `f640c03`（+2）、本设计文档与 docs 更新见下一提交；
- 后台任务：EMU-02/EMU-03 与负向测试串跑（tag `op044-final1`/`op044-golden1`/`op044-neg-magic`）。
