# CI 首跑记录（2026-12-26）

> 对象：`build-125-opt`（推送前 `81cf0ae`，修复后 `10e1f001`）。目标：关闭 OP-038 / `audit/10-final-delivery.md` §4 的「CI 首次真实运行（需推送）」。本轮只改编码门禁脚本与 CI 配置，不改固件、loader 源码。

## 1. 触发方式与边界

- 分支已推送到 fork：`origin` = `hh127/ExistOS-For-HP39GII` → `origin/build-125-opt`。
- `.github/workflows/build.yml` 只在 `push main` 与 `pull_request -> main` 触发，因此创建 fork 内**草稿 PR #1**（`build-125-opt` → `main`，base `af62335`）以 `pull_request` 事件触发 CI：https://github.com/hh127/ExistOS-For-HP39GII/pull/1 。该 PR 只用于 CI 验证，**不合并**；后续每次推送 `build-125-opt` 都在同一 PR 上重跑（`synchronize`）。
- **未**向 `ExistOS-Team/ExistOS-For-HP39GII` 提正式 PR：`upstream/main` 已到 `c4a463c`（领先基线 `af62335` 47 commits，与本分支 166 commits 分叉（截至 `bc116a9e`）），对外 PR / 合并方式仍由维护者决定。`upstream/build-125` 与 `origin/main` 均未改动。

## 2. Run 序列

| Run | id | head（推送的源码头） | 结果 | 失败点 / 摘要 |
| ---: | ---: | :--- | :--- | :--- |
| 1 | `51890957332` | `81cf0ae` | **FAIL**（10 s） | `Check source encoding and line endings`：353 个文件 `line endings are not CRLF-only` |
| 2 | `51891163061` | `b1b8e740` | **FAIL**（约 1 min 47 s） | `Build micropython`：ubuntu-26.04 的 GCC 15 报 54 个 `-Werror=unterminated-string-initialization` |
| 3 | `51891493654` | `10e1f001` | **PASS**（4 min 23 s，job `160433740663`） | 全部 23 步成功（`Create GitHub release` 按设计对非 main skip），artifact 上传成功 |

- Run 4（docs-only，`bc116a9e`，id `51892122654`，2026-12-26T03:44:04Z→03:44:58Z）：**PASS**（约 54 s）。该 run 命中 sbtools/sys_signer/micropython/KhiCAS 缓存（对应构建步骤 skip），编码门禁、工具链断言、双构建复现、manifest 与 artifact 上传仍全部成功；证明记录文档提交本身不破坏 CI。
- Run 1：https://github.com/hh127/ExistOS-For-HP39GII/actions/runs/51890957332
- Run 2：https://github.com/hh127/ExistOS-For-HP39GII/actions/runs/51891163061
- Run 3：https://github.com/hh127/ExistOS-For-HP39GII/actions/runs/51891493654

## 3. Run 1 → 编码门禁的 LF/CRLF 平台盲区（`b1b8e740`）

- **现象**：`encoding gate: 353 problem(s) in 353 file(s)`，353 条全部为 `FAIL: <file>: line endings are not CRLF-only`；UTF-8 与字符集接线检查均通过。
- **根因**：仓库索引/对象里的文本是 LF（Windows 本地因 `core.autocrlf=true` 检出为 CRLF，本地门禁因此误绿）；Ubuntu runner 默认 `core.autocrlf=false`，检出即 LF，而 `Script/check_encoding.py` 原先要求工作树 CRLF-only。不是源码换行被 CI 改坏，也不是 UTF-8 回归。
- **修复**：`b1b8e740`（仅 `Script/check_encoding.py`，+11/−4）。门禁改为接受**纯 LF** 或**纯 CRLF**，只拒绝混合换行与裸 CR（`bare_cr or (crlf and bare_lf)`）；成功文案改为 `UTF-8 + consistent line endings`。
- **本地复核**（2026-12-26）：
  - Windows 工作树（CRLF）：`encoding gate: OK (353 firmware files, ...)`，exit 0；
  - 临时 worktree + `core.autocrlf=false` 造出纯 LF 检出（`CMakeLists.txt` CRLF=0/LF=34）：`encoding gate: OK (353 firmware files, ...)`，exit 0；
  - 在 LF 检出中注入 1 条 CRLF 行 → `FAIL: CMakeLists.txt: mixed or bare-CR line endings`，exit 1；再改为 LF+裸 CR → 同样 exit 1。

## 4. Run 2 → GCC 15 的新警告被 mpy-cross 的 `-Werror` 放大（`10e1f001`）

- **现象**：ubuntu-26.04 runner；`Build micropython` 在 `make -C ../../mpy-cross/` 处失败。`py/emitinlinethumb.c` 54 条 `error: initializer-string for array of ... truncates NUL terminator ... [-Werror=unterminated-string-initialization]`（如 `{3, "r3\0"}`）；`cc1: all warnings being treated as errors`。
- **根因**：vendored MicroPython 的 `mpy-cross/Makefile` 使用 `CWARN = -Wall -Werror`；GCC 15（Ubuntu 26.04）新增该警告。寄存器名定长表本来就不需要 NUL 空位，是旧的灰区代码被新编译器告警。
- **修复**：`10e1f001`（仅 `.github/workflows/build.yml`，+4/−1）。`Build micropython` 步骤改为 `make CFLAGS_EXTRA="-Wno-error=unterminated-string-initialization"`；命令行变量随 `$(MAKE) -C ../../mpy-cross/` 传入子 make，`mpy-cross/Makefile` 已把 `$(CFLAGS_EXTRA)` 放在 `CWARN` 之后。**仅把这一条警告降级为非致命**，不改 vendored 源码，不改 arm-none-eabi 固件编译选项。
- Run 3 日志中 micropython 步骤仍有 76 条 warning（含 54 条 `unterminated-string-initialization`），但 0 error；其余 host 构建（KhiCAS 44 条、sbtools 9 条）也为 warning。

## 5. Run 3（PASS）关键证据

- runner：`ubuntu-26.04`（runner 2.338.2），`pull_request` 合成合并提交 `fdb6300`（Merge `10e1f001` into `af62335`）。
- `Check source encoding and line endings`：`encoding gate: OK (353 firmware files, UTF-8 + consistent line endings, paired UTF-8 input / GBK output)`。
- `Assert pinned toolchain`：`arm-none-eabi-gcc -dumpfullversion` = `10.3.1`，`-dumpmachine` = `arm-none-eabi`。
- `CMake configure`/`CMake build`/`Reproducibility check`：均成功；`CMake build` 与 `build-repro` 各 9 条 warning（=基线 `-Wregister`）、0 error；`System Symbol Hash:a4c3442f`；`verify_sb: OK ... (99264 B, 6204 blocks, v1.1, 1 sections, first tag block 9)`。
- 双构建（`build` 与 `build-repro`）`sha256sum` + `cmp` 全部一致：

| 产物 | 字节 | SHA-256（build = build-repro） |
| :--- | ---: | :--- |
| `System/ExistOS.sys` | 4,658,704 | `158a5386a28b4576c2aa1402df72916a04a06c267297e334d69ab6159d9b4bfb` |
| `OSLoader/rom.bin` | 99,032 | `1cfdabf7c92ac15ccf7df3d8882470056406a9fba02ed93048e0e6d8f9a68532` |
| `OSLoader/OSLoader.sb` | 99,264 | `adb5bef3d5348c0ebb0abb8fe58d77526cd8e4c859feb9c4645e4b92ea5829d7` |

- `Generate release SHA-256 manifest` 成功：`# commit: fdb6300`、`# built-at: SOURCE_DATE_EPOCH=1798256276`（= `git log -1 --format=%ct`）；manifest 的 3 条 sha256 与上表/构建日志一致。
- `Upload Build outputs` 成功：artifact `Build-outputs`（id `17889413336`，zip 3,111,684 B，sha256 `389480ad…`，2026-12-26T03:42:21Z），本次已下载解包并复核：`System/ExistOS.sys` `158a5386…`、`OSLoader/OSLoader.sb` `adb5bef3…`、`System/sys_symtab.txt` `989ab28b…`、`release-manifest.sha256` `396c2670…`。
- `Create GitHub release` 被条件跳过（`github.ref_name == 'main'` 才执行；PR 的 ref 是 `refs/pull/1/merge`），符合预期。
- **与本地 canonical 哈希的差异**：本 CI 的 `sys` 4,658,704 / `158a5386…`、`rom.bin` 99,032 / `1cfdabf7…` 不等于本地 SDE=1700000000 的 canonical（`sys` 4,658,640 / `670b05ef…`、`rom.bin` 98,972 / `79f3c2cd…`）。原因是 workflow 显式设置 `SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)`（1798256276）并把 `UI_build_stamp.h` 重写为 `Release build <short sha>`（本地是 `Dev build v1.1.8`）；**CI 自己的两次构建逐字节一致**，满足 OP-038 门禁口径。

## 6. 观察与遗留（未改动）

- 维护者若要将改动提上游：`upstream/main` 已前进 47 commits，先决定 merge/rebase 与冲突处理策略；本分支只在 fork 内验证。
- 运行结束时 GitHub 提示 Node.js 20 deprecation：`actions/checkout@v3`、`actions/cache@v3`、`actions/upload-artifact@v4` 被强制跑在 Node 24；本次均成功，不做顺带升级。
- `Upload Build outputs` 的路径清单不含 `build/OSLoader/rom.bin`（manifest 有该项哈希）；本次未改动上传清单。
- SB 的 `crypto_iv` 可复现性问题仍未关闭（需真机 A/B），真机 64 项 D-01–D-64 不变。

## 7. 证据索引（仓外 `D:\github\HP39GLL\out\ci-first-run\`）

- run/job JSON：`run.json`（run 1）、`jobs.json`（run 1）、`run-51891163061.json`、`jobs-51891163061.json`、`run-51891493654.json`、`jobs-51891493654.json`、`runs.json`、`artifacts-run3.json`
- 完整 job 日志：`job-logs.txt`（run 1）、`job-logs-run2.txt`、`job-logs-run3.txt`（含每步输出与 sha256sum/cmp）
- run 3 artifact：`artifact-run3.zip`、解包目录 `artifact-run3/`；`extract_artifact.py` 为解包/校验脚本
- PR API 返回：`pr-created.json`；CI 辅助脚本：`ci.sh`；两处修复的字节级补丁脚本：`patch_encoding_gate.py`、`patch_workflow_mpy.py`

## 8. 本轮提交

| Commit | 内容 |
| :--- | :--- |
| `b1b8e740` | `build: accept LF-only checkouts in encoding gate (OP-041 CI fix)` — `Script/check_encoding.py` |
| `10e1f001` | `ci: make GCC 15 unterminated-string warning non-fatal for mpy-cross` — `.github/workflows/build.yml` |
| `bc116a9e` | `docs: record CI first-run closure (3 runs, 2 CI fixes)` — 新增本文件；`audit/TASKS.md`、`audit/07-pr-build-125-opt.md`、`audit/10-final-delivery.md`、`audit/11-offline-tail.md` 同步 CI 已通过 |
