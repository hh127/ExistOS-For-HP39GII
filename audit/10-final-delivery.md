# 最终离线交付复验（2026-12-26）

> 对象：`build-125-opt` @ `102a9e0`（154 commits ahead of `af62335`；本次仅新增文档提交，无固件源码改动）
> 目的：无真机条件下的最终交付收口——固定 `SOURCE_DATE_EPOCH` 干净构建 + EMU-02 + EMU-03 + 编码门禁 + PR 物料刷新。
> 证据根（仓外）：`D:\github\HP39GLL\out\final-delivery\`、`out\emu02\runs\lead-final-emu02\`、`out\emu03\runs\lead-final-emu03\`；PR 包 `out\pr\`（v6，随本文件同批生成）。

## 1. 结论

| 门禁 | 结果 | 摘要 |
|---|---|---|
| 固定 SDE clean build | **PASS** | 0 error / 9 warning（=基线）；`sys` 4,658,640 B、`rom.bin` 98,972 B 与 canonical 哈希逐字节一致 |
| EMU-02 `lead-final-emu02` | **PASS** | 90 s / 223 行 / Booting 2 / SystemBooting 1 / SYSTEM STATUS 2 / VMEnable 1；panic·timeout·psense·noSystem·interrupted = 0；`git_dirty=false` |
| EMU-03 `lead-final-emu03` | **PASS** | 285 s / 600 行 / 3 shots / golden `desktop2` 3 帧全部 0.0000（changed 0/116,289）；异常标记 0；`git_dirty=false` |
| 编码门禁 | **PASS** | `encoding gate: OK (353 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)` |
| `git diff --check` | **PASS** | exit 0 |

本次未修改任何固件源码；上述门禁的 `git_dirty` 均为 `false`。

## 2. 干净构建（固定 `SOURCE_DATE_EPOCH=1700000000`）

- 环境：Windows；`arm-none-eabi-gcc 10.3.1`（`D:/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10`）；CMake 3.31.6；Ninja（`D:/tools/existos-dev/pyninja/bin/ninja.exe`）；`CMAKE_BUILD_TYPE=Release`。
- 步骤：先把旧 `build/` 移走备份（`out/final-delivery/build-old-102a9e0`）→ 全新 `cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=.../toolchain.cmake` → `cmake --build build --parallel 8`（122 步）。
- 结果：**0 error / 9 warning**（9 条全部为 KhiCAS 第三方头 `-Wregister`，=基线）；构建内 `verify_sb: OK ... (99200 B, 6200 blocks, v1.1, 1 sections, first tag block 9)`；`System Symbol Hash:9ac35d6f`。
- ELF size：`sys.elf` text 4,654,099 / data 4,532 / bss 28,896 / dec 4,687,527；`rom.elf` text 96,856 / data 2,116 / bss 389,244 / dec 488,216。

| 产物 | 字节 | SHA-256 |
|---|---:|---|
| `build/System/ExistOS.sys` | 4,658,640 | `085adc397ccd6c6da3489eee512242ea7f1de935a4e1b64431f80b876bd5e4f4` |
| `build/OSLoader/rom.bin` | 98,972 | `79f3c2cd5fff63d604311dab2878b93d01d492af733cac4a3f3fa7facbf2bdc4` |
| `build/OSLoader/OSLoader.sb` | 99,200 | `fe7fbd4799ce5f3e1210648d55026bd934425d6387db34f8737eca8678687884`（仅记录本次构建；SB 含 `crypto_iv` 未定义行为，不承诺可复现） |

`sys` 与 `rom.bin` 的 SHA-256 与批 4 canonical 值（`085adc39…` / `79f3c2cd…`）完全一致，说明文档/验证链/工具链改动没有改变最终固件字节。

## 3. EMU 门禁

命令（在仓库根目录，`EXISTOS_PATH_PREPEND` 前置 QEMU DLL 目录 + 工具链 + cmake + ninja）：

```bash
python verification/emugii_gate.py --skip-build --tag lead-final-emu02 --seconds 90
python verification/emu03_visual.py --tag lead-final-emu03 --seconds 285 \
  --schedule 'f2@142,200,230,260' --golden-set desktop2 \
  --diff-crop '22,190,553,409' --key-hold-ms 600
```

### EMU-02 `lead-final-emu02`

- `result.json`：`git_head=102a9e0`、`git_dirty=false`、`verdict=PASS`；`serial_lines=223`；`run.seconds=90`。
- markers：`Booting...`=2、`System Booting...`=1、`SYSTEM STATUS`=2、`Virtual Memory Enable.`=1；`System Panic` / `MTD Waiting Timeout` / `psense compare ERROR` / `No System Installed` / `Boot Interrupted` 全 0。
- `inject.sys_sha256=085adc39…`（4,658,640 B）；`image_sha256=1ce4d7da2a93062edaff392feb2c0fe9980feab24bd78aecc561dae8ae29f622`（与批 4 相同）；fixture sha `f0d0917d…`；QEMU 10.1.5，lock warnings/errors 空。

### EMU-03 `lead-final-emu03`

- `result.json`：`git_head=102a9e0`、`git_dirty=false`、`verdict=PASS`；`serial_lines=600`、3 shots（576×1152）、distinct 2（t=200 与 t=230 同一帧，t=260 为 F2 后画面，与批 4 相同）；action `f2@142`。
- golden `desktop2`、crop `[22,190,553,409]`：t=200 / 230 / 260 全部 `ratio=0.0000`（changed 0 / 116,289）。
- markers：`Booting...`=2、`System Booting...`=1、`SYSTEM STATUS`=8、`Virtual Memory Enable.`=1；异常标记全 0；`inject.sys_sha256=085adc39…`。

## 4. 边界与剩余项

- **必须真机：64 项（D-01–D-64）保持不变**（见 `audit/09-device-pending.md`）；本次不关闭任何真机项，EMU 不可替代真实时序/电气/功耗验证。
- EMU 可补做 0、仅需用户决策 0（沿用 2026-12-12 决策：OP-029 选 B、OP-035 接受 ≤4096 B/≤500 ms、OP-036 保持 `VGL_BAND_ROWS=4`）。
- 仍未闭环的非真机残留：SB 可复现性（`tools/sbtools/sb.c` 的 `crypto_iv` 未初始化，需真机 A/B 才能定案）、CI 首次真实运行（待推送）、OP-020 的 OOM 注入用例、E-03 golden 集留在仓外未入库。
> 2026-12-26 后续：OP-020 OOM 注入与 E-03 golden 入库已补做，见 `audit/11-offline-tail.md`。
> 2026-12-26 后续：OP-009d 残差收尾（170→0 px）见 `audit/12-op009d-residual.md`。
> 2026-12-26 后续：CI 首次真实运行已通过（fork run 3 `51891493654`）见 `audit/13-ci-first-run.md`。
- `upstream/build-125` 仍为 `af62335`，零改动；2026-12-26 已推送 `origin/build-125-opt` 与 fork 草稿 PR #1（仅 CI，不合并；见 `audit/13-ci-first-run.md`），正式上游 PR 未开。

## 5. 本次刷新产物

- `audit/TASKS.md`：当前状态头部增加最终离线交付摘要并修正 HEAD/commit 计数/阶段文字。
- `audit/07-pr-build-125-opt.md`：重写为 PR v6（44 OP 总表 + 最终复验 + 材料清单 + 复现命令）。
- `out/pr/`（仓外）：v6 包 —— `PR.md` 副本、`patches/`（155 个 `af62335..HEAD` 的 patch）、`build-125-opt.bundle`、`evidence/`（本次 final 结果 + 各 lead 验证结果 + 证据索引）。旧 v5 包备份在 `out/final-delivery/pr-v5-superseded/`。

## 6. 复现命令

```bash
cd D:/github/HP39GLL/ExistOS-For-HP39GII
export SOURCE_DATE_EPOCH=1700000000
export EXISTOS_PATH_PREPEND='D:/tools/existos-dev/EmuGII/build/qemu/build;D:/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin;D:/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin;D:/tools/existos-dev/pyninja/bin'
# 工具链/cmake/ninja 的 bin 目录也需在 PATH 中
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=D:/github/HP39GLL/ExistOS-For-HP39GII/toolchain.cmake \
  -DCMAKE_MAKE_PROGRAM=D:/tools/existos-dev/pyninja/bin/ninja.exe
cmake --build build --parallel 8
python verification/emugii_gate.py --skip-build --tag lead-final-emu02 --seconds 90
python verification/emu03_visual.py --tag lead-final-emu03 --seconds 285 --schedule 'f2@142,200,230,260' --golden-set desktop2 --diff-crop '22,190,553,409' --key-hold-ms 600
python Script/check_encoding.py
```

## 7. 证据索引（仓外）

- `out/final-delivery/configure.log`、`build.log`、`emu02.log`、`emu03.log`、`encoding.log`、`git-diff-check.log`：本次原始日志
- `out/emu02/runs/lead-final-emu02/{result.json,serial.log,serial.log.stderr.txt,flash-injected.bin}`
- `out/emu03/runs/lead-final-emu03/{result.json,serial.log,qemu.stderr.log,shot-200.png,shot-230.png,shot-260.png}`
- `out/pr/evidence/`：`lead-final-*`、`lead-batch1/3/4-*` 等 `result.json` 与 `INDEX.md`
- 历史 canonical：`out/emu02/runs/lead-batch4-emu02/result.json`、`out/emu03/runs/lead-batch4-emu03/result.json`
