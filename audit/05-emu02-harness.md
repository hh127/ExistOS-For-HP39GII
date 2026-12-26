# EMU-02 统一验证入口（构建 → 注入 → 冒烟 → 断言 → 机器可读结果）

> 状态：**已完成（2026-11-28）**。仓库零改动；脚本与运行产物全部在仓库外。
> 上游方法说明见 `audit/04-emu01-fullchain.md`；本文件记录把该方法固化为**单一命令 + JSON 结果**的封装。

## 1. 目的

EMU-01 已证明“本次 loader + 本次 System 可在 EmuGII 联合跑到 guest 运行态”，但当时是 `prepare-flash.ps1` / `run-fullchain.ps1` / `verify-serial.ps1` 三个脚本 + 手工拼参数。后续每个优化点（阶段 5 起）都要重复同一套动作，因此 EMU-02 把它收敛为：

```text
build（可跳过）→ 注入 System 到 fixture NAND 页 1984 → qemu 限时运行 → 串口标记断言 → result.json + 单行 RESULT
```

一次调用即得到 `PASS/FAIL` 与退出码，便于后续批量回归与机器比对。

## 2. 位置

| 项目 | 路径 |
| :--- | :--- |
| 入口脚本 | `D:\github\HP39GLL\out\emu02\emu02.ps1`（仓库外） |
| 运行产物 | `D:\github\HP39GLL\out\emu02\runs\<Tag>\`：`serial.log`、`serial.log.stderr.txt`、`build.log`、`flash-injected.bin`、`result.json` |

仓库内只保留本文件与 `audit/TASKS.md` 记录；`.gitignore` 已加 `/out/`（见 commit `ad75108`）。

## 3. 用法

```powershell
# 完整链路（会增量构建 build/，约 13 s）
powershell -NoProfile -ExecutionPolicy Bypass -File D:\github\HP39GLL\out\emu02\emu02.ps1 -Tag smoke-op006 -Seconds 90

# 只验证运行时（跳过构建）
powershell -NoProfile -ExecutionPolicy Bypass -File ...\emu02.ps1 -SkipBuild -Seconds 90

# A/B：追加一组基线（旧 loader + 旧 System），结果写 result.json 的 baseline 字段
powershell ... -SkipBuild -Seconds 120 `
  -BaselineRom <old>\build\OSLoader\rom.bin -BaselineSys <old>\build\System\ExistOS.sys
```

主要参数：`-Tag`（产物目录名）、`-Seconds`（模拟器运行时长，默认 90）、`-SkipBuild`、`-Rom`/`-Sys`（显式指定本次产物）、`-BaselineRom`/`-BaselineSys`、`-ExpectedWarnings`（默认 9，即基线 KhiCAS `-Wregister` 数量）、`-SystemPage`/`-PageSize`（默认 1984/2048）。

退出码：`0` = PASS，`1` = 断言失败，`2` = 构建/注入/路径错误。

## 4. 断言规则（PASS 条件）

- 串口必须出现：`Booting...` ≥1、`System Booting...` ≥1、`SYSTEM STATUS` ≥1、`Virtual Memory Enable.` ≥1；
- 不得出现：`System Panic`、`MTD Waiting Timeout`、`psense compare ERROR`、`No System Installed`、`Boot Interrupted`（均须 =0）；
- 若执行了构建：`errors = 0` 且 `warnings ≤ ExpectedWarnings`。

`result.json` 同时记录 `git_head`、`git_dirty`、`build`（耗时/错误/警告数/日志）、`inject`（fixture 与 sys 字节数、SHA256、注入偏移、回读魔数）、`run`（运行秒数、是否主动 kill、串口行数、stderr 字节数）、`markers`、`checks`、`verdict`、`exit_code`、`baseline`、`artifacts`。

## 5. 自测证据（2026-11-28，HEAD `ad75108`，worktree 干净）

| 场景 | 命令要点 | 构建 | 串口 | 标记 | 结论 |
| :--- | :--- | :--- | --: | :--- | :--- |
| 仅运行时 | `-SkipBuild -Seconds 90 -Tag selftest-op005a` | 跳过 | 95 行 | Booting 2 / SystemBooting 1 / STATUS 1 / VMEnable 1；panic·timeout·psense 全 0 | **PASS**（exit 0） |
| 含构建 | `-Seconds 90 -Tag selftest-withbuild` | 13 s，0 error / 0 warning（增量） | 89 行 | 同上 | **PASS**（exit 0） |
| 含构建（build 段修复后复测） | `-Seconds 90 -Tag op006-buildfix` | 6 s，0 error / 0 warning（增量；`build.ok=true`、`errors=0`） | 237 行 | 同上 + `OS Loader Info` 1 次 | **PASS**（exit 0） |
| 含构建 + 计数器采样（HEAD `ff9408e`） | `-Seconds 120 -Tag op006b-counters` | 4 s，0 error / 0 warning | 369 行 | Booting 2 / SystemBooting 1 / STATUS 6 / VMEnable 1；panic·timeout·psense 全 0；`PF Stats` 24 次、`Queue Stats` 24 次、`OS Loader Info` 2 次 | **PASS**（exit 0） |

两次产物分别在 `out/emu02/runs/selftest-op005a/` 与 `out/emu02/runs/selftest-withbuild/`。

## 6. 覆盖与不覆盖

**覆盖**：构建门禁（错误/警告计数）、System 镜像注入正确性（魔数回读 + SHA256）、loader 引导、VROM 映射、guest System 启动到状态输出、panic/超时/psense 错误标记、可选 A/B 基线对照。

**不覆盖**（与 EMU-01 相同边界）：USB MSC 主机侧（OP-001）、真机 psense 失败注入（OP-003）、panic 面板视觉（OP-004，需 EMU-03 截图）、慢速 SWI 队满注入（OP-005a）、NAND 硬件故障。

## 7. 已知限制

1. `-serial stdio` 是该 EmuGII/QEMU 分支唯一的串口通道，`file:` 后端不存在；本脚本用进程重定向落地日志。
2. QEMU 依赖 MSYS2 mingw64 运行库，脚本内部已把 `C:\msys64\mingw64\bin` 前置到 PATH（缺失时进程以 `0xC0000135` 静默退出）。
3. `-drive ...,snapshot=on` 保证不写回镜像/OOB；NAND 侧 ECC 在本模型中恒不报错（见 `04-emu01-fullchain.md` §3）。
4. `ExistOS.sys` 的 SHA256 在两次构建间不同（尺寸恒为 5,274,932 B），疑为构建时间戳/签名随机量，**待验证**；因此 `sys_sha256` 只作该次运行的身份记录，不作构建可复现指纹。
5. 90 s 可稳定到 `SYSTEM STATUS` ≥1；若需要更完整的 guest 任务统计（IDLE/UICore 行、ZRAM 水位等），使用 `-Seconds 120`。
6. `result.json` 中 `run.exit_code` 为 `null` 表示进程被脚本主动 kill（预期行为，非失败）。
7. **（2026-11-28 已修复）带 build 模式的假失败**：原实现 `& $cmake --build ... *>> $buildLog | Out-Null` 在 PS5.1 + 全局 `$ErrorActionPreference='Stop'` 下会把 gcc 写到 stderr 的首行（如 `In file included from .../khicas/poly.h:27,`）转成 `NativeCommandError` 并 `throw`，脚本报 `build.ok=false`、exit=1，**但构建产物其实已经生成**。现改为 `System.Diagnostics.Process` 直读 `StandardOutput/StandardError` 后写日志（完全不经过 PowerShell 原生管道），成败判定 = `exit code == 0` **且** 日志 `error:` 计数为 0 **且** `build/OSLoader/rom.bin`、`build/System/ExistOS.sys` 均存在。自测见 §5 第 3 行。

## 8. 回滚

删除仓库外 `D:\github\HP39GLL\out\emu02\` 即完全回滚；仓库内唯一痕迹是本文件与 `audit/TASKS.md` 的记录（可 `git revert` 对应 commit）。
