# OP-038 可复现构建与 CI 门禁（实施记录）

> 关联：`audit/02-summary.md` OP-038 条目。分支 `opt/op-038-reproducible-build`；构建确定性 commit `70c5e67`、CI commit `9473519`；文档 commit 见 `git log -1`。

## 1. 问题定义

### 1.1 构建期时间戳使 sys 不可复现

- `System/CMakeLists.txt:94-107` 在配置期写入 `build/timestamp.cmake`（`STRING(TIMESTAMP TIMEZ UTC)`），构建期 custom target `timestamp` 执行它生成 `build/timestamp.h`（`#define _TIMEZ_ "..."`），`sys.elf` 依赖该 target。
- `_TIMEZ_` 被 `System/core/init.c:26`（`.sysinfo` 段 `system_build_time[]`）与 `System/graphics/UICore.cpp:316-317`（About/构建时间文案）使用。
- 后果：同一源码在同一宿主机上多次 clean build，`ExistOS.sys` 字节数稳定但 **sha256 每次不同**（前批各轮均已观测）。

### 1.2 sbtools 打包的时间戳与随机填充

- `tools/sbtools/sb.c:148-163` `sb_generate_timestamp()` 原实现 `time(NULL) - mktime(tm_base)`，`tm_base` 为 2000-01-01 **本地时区** → 头部 timestamp 随运行时刻与 `TZ` 变化，跨机器不可复现。
- `tools/sbtools/sb.c:191-192` 头部 `rand_pad0/rand_pad1` 与 `tools/sbtools/misc.c:42-48` `generate_random_data()` 均取 `rand()`（未播种 → 同机稳定、跨 libc/平台不同）。

### 1.3 CI 缺 PR 触发、工具链断言与产物复现门禁

- `.github/workflows/build.yml` 原 `on: push: branches: [main]`（无 `pull_request`）；无编译器版本断言；`UI_build_stamp.h` 由 CI 覆盖为 `Release build ${{ github.run_number }}`（跨 run 不可复现）；无二次构建/`cmp` 门禁。

## 2. 修改

| 文件 | 修改 |
|---|---|
| `System/CMakeLists.txt` | timestamp 生成脚本增加 `SOURCE_DATE_EPOCH` 分支：设置时 `_TIMEZ_` 写 `Reproducible build (SOURCE_DATE_EPOCH=<epoch>)`，否则维持原 UTC 时间戳；生成脚本内 `$ENV{...}` 以 `\$ENV{...}` 延迟到构建期展开 |
| `tools/sbtools/sb.c` | `sb_generate_timestamp()` 基准改固定 UTC `946684800`（2000-01-01T00:00:00Z，去掉本地时区 `mktime`）；有 `SOURCE_DATE_EPOCH` 时以它为 `now`，否则仍 `time(NULL)`；返回值仍为微秒 |
| `tools/sbtools/misc.c` | `generate_random_data()` 在 `SOURCE_DATE_EPOCH` 存在时 `memset(p,0,sz)` 返回（不再读取宿主机 `rand()`），否则维持原逻辑 |
| `.gitignore` | 增加 `build-repro/` |
| `.github/workflows/build.yml` | ① `on` 增加 `pull_request: branches: [main]`；② gcc 安装后新增 **Assert pinned toolchain**（`-dumpfullversion` 必须 `10.3.1`、`-dumpmachine` 必须 `arm-none-eabi`）；③ KhiCAS 构建后新增 **Set reproducible build environment**（`SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)` 写入 `$GITHUB_ENV`）；④ `UI_build_stamp.h` 改为 `Release build $(git rev-parse --short HEAD)`（跨 run 可复现，替代 `run_number`）；⑤ `cmake --build build --parallel`；⑥ 新增 **Reproducibility check**：`build-repro` 二次配置+构建，对 `System/ExistOS.sys`、`OSLoader/rom.bin` 做 `sha256sum` + `cmp`（阻塞门禁），`OSLoader.sb` 仅记录 sha256 |

### 2.1 为什么 CI 只对 sys/rom 设门禁、不对 sb 设门禁

- 本地 Windows 构建使用**预编译** `tools/sbtools_win/elftosb.exe`（`OSLoader/CMakeLists.txt:121-147` Windows 分支），它不读 `SOURCE_DATE_EPOCH`：实测在 `build_fw.bd` 中追加 `timestampHigh=0; timestampLow=0;` 无效（两次 SB 头部 timestamp 均为真实值 850305954000000），且 `rand_pad0` 两次不同（`21367367…` / `8dae7367…`）→ **本地无法验证 SB 复现性**，CI 才用源码构建的 sbtools 走补丁路径。
- 另有阻塞项：`tools/sbtools/sb.c:294` 的 `byte crypto_iv[16]` **未初始化**即作为 IV 传入 `crypto_apply()`（`tools/sbtools/crypto.cpp:39-96` 的 CBC-MAC 把 `iv[16]` 作为**输入**并 `Resynchronize(iv,16)`），其值取决于宿主栈残留 → SB 头部/字典 MAC 依赖未定义行为。本轮**不修** `crypto_iv`：任何固定值都会改变 SB 字节并可能影响真机引导兼容性，需真机 A/B 后才可定，登记为后续项（§7 V-c）。
- 因此 SB 暂列「记录不阻塞」，待 `crypto_iv` 定案与真机验证后再纳入门禁。

### 2.2 语义取舍

- 设置 `SOURCE_DATE_EPOCH` 时 `_TIMEZ_` 不再显示构建时刻，而显示 `Reproducible build (SOURCE_DATE_EPOCH=…)`，避免把固定 epoch 伪装成真实时间；UI 构建时间栏随之显示该文案（`UICore.cpp:316-317`）。
- CI 的 release 产物将在 `SOURCE_DATE_EPOCH` 下构建（时间戳=提交时间、SB 随机填充置零），产物字节与旧版不同但结构/长度不变；真机烧录属新增验证项（D-30）。

## 3. 复现性证据（本地实测）

### 3.1 SDE 双构建 A/B（`SOURCE_DATE_EPOCH=1700000000`，两次独立 clean build）

| 产物 | 字节数 | sha256 |
|---|---|---|
| `System/ExistOS.sys`（A/B 相同） | 5,277,760 | `F934CE00BDF4528C535CC51CF08FFD14826C06F6B7270F1952A97DD18F6C68D9` |
| `OSLoader/rom.bin`（A/B 相同） | 97,184 | `538D79E44CC1232ADED90EA79D2F23D6E5339EC2CA8941024B41A7A401588CEA` |
| `OSLoader/OSLoader.sb`（A/B **不同**） | 97,408 | A `7FEFFC2710079B266BAA0E1EEF1A5DB4FFFCE37FC9E41C752EFB1ACF4B76DA0B` / B `C40186281251918AB1C63A34D383F362C0CE5C157EFBC92F7F043DF833863EBE` |

- `build/System/timestamp.h` 两次均为 `#define _TIMEZ_ "Reproducible build (SOURCE_DATE_EPOCH=1700000000)"`。
- 结论：源码级时间戳注入被消除后，**sys 与 rom 逐字节可复现**；SB 因预编译 sbtools 的不确定性在本机不可复现（CI 走源码路径，见 §2.1）。

### 3.2 默认构建 C（无 SDE，最终产物）

- `build/System/timestamp.h` = `#define _TIMEZ_ "2026-12-11T04:10:13Z"`（原有行为保留）。
- `sys` 5,277,704 B / sha256 `E4563C56E48FC05D80A2C603A6D040755EFCA3679E5B98D0265A1B27C8EA505B`（**尺寸与 OP-028 完全一致 → 确定性改造对默认构建零体积代价**）；`rom.bin` 97,184 B（sha256 与 A/B 相同，印证 loader 不含时间戳）；`sb` 97,408 B。
- 构建日志：`out/phase0/op038-configure-{A,B,C}.log`、`out/phase0/op038-build-{A,B,C}.log`。

### 3.3 sbtools 源码改动静态检查

- 本机无宿主 C 编译器（无 gcc/cc/clang/cl，无 WSL/docker），改用锁定的交叉编译器做语法/告警检查：`arm-none-eabi-gcc -fsyntax-only -std=c99 -Wall tools/sbtools/misc.c tools/sbtools/sb.c` → 通过，仅有既有告警（`misc.c` char-subscripts、`sb.c` packed-member 等），**改动函数无新增告警**。
- `tools/sbtools/Makefile` 使用 `-std=c99`（`strtoull` 可用）、无 `-Werror`，改动不引入构建失败风险。

## 4. 门禁

- clean build（默认构建 C）：**0 error / 9 warning（=基线，全为 `Libs/` 侧 register 告警）**。
- EMU-02 `op038-final1` **PASS**：158 行串口；`Booting...` 2 / `System Booting...` 1 / `SYSTEM STATUS` 2 / `Virtual Memory Enable.` 1；panic·timeout·psense·noSystem·interrupted 全 0；`sys_sha256` `E4563C56…`（大小写不敏感）。
- EMU-03 `op038-golden1` **PASS**：250 s，schedule `f2@142,200,230`，`--golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600`；t=200/230 均 `ratio 0.0000`（0/116,289）；panic 0。
- CI 门禁本机不可执行（无 GitHub Actions runner）；已用 PyYAML 解析校验工作流结构（`on` 含 `pull_request`、步骤名与命令齐全），shell 片段逐一人工核对；**首次实际运行待 §7 V-a**。

## 5. 尺寸与开销

| 项 | OP-028 | OP-038 默认构建 | 说明 |
|---|---|---|---|
| `System/ExistOS.sys` | 5,277,704 | **5,277,704（±0）** | 确定性改造零体积代价 |
| `OSLoader/rom.bin` | 97,184 | 97,184 | loader 未改 |
| `OSLoader/OSLoader.sb` | 97,408 | 97,408 | sbtools 改动不影响镜像结构 |
| SDE 构建 `sys` | — | 5,277,760（+56） | `_TIMEZ_` 字符串变长所致，仅复现性构建出现 |

CI 开销：Reproducibility check 会再完整构建一次（约翻倍 job 时长）；`pull_request` 触发增加 PR 侧运行次数（无 secret 使用）。

## 6. 风险与副作用

- **语义**：SDE 构建的 `_TIMEZ_`/UI 文案为「Reproducible build (SOURCE_DATE_EPOCH=…)」而非真实时刻；默认构建行为不变。
- **SB 字节变化**：CI release 产物在 SDE 下生成 → 头部 timestamp 固定、随机填充置零、`UI_build_stamp` 为 commit 短 sha；结构/SHA-1/CRC 由工具重算，长度不变；真机引导兼容性待 D-30。
- **未修复的未定义行为**：`sb.c:294 crypto_iv` 未初始化仍存在（仅在 `-z`/`CRYPTO_KEY` 路径生成字典 MAC 时使用），是 SB 完全复现的剩余阻塞。
- **本地 Windows 盲区**：本机仍用预编译 sbtools，SDE 对本地 SB 无效（仅 CI/Unix 生效），故本机无法回归 CI 的 SB 行为。
- **CI 首跑不确定性**：apt 安装的 gcc-arm-none-eabi 版本字符串、`cmake --build --parallel` 与 GitHub runner 资源；若断言失败需调整断言依据（`-dumpfullversion` 输出）。

## 7. 待验证

- **V-a**：CI 首次实际运行（PR 触发 + 工具链断言 + 复现门禁）——需要推送到 GitHub，属用户决策范围。
- **V-b（D-30）**：SDE 构建的 `OSLoader.sb` 真机烧录/引导验证（字节与旧版不同）。
- **V-c**：SB 打包复现性（`crypto_iv` 未初始化）后续项，需真机 A/B 兼容性证据后才能固定 IV。

## 8. 回滚

- 完整回滚：`git revert 9473519 70c5e67`（CI 与构建确定性各自独立提交，可单独回滚）。
- 仅撤销 CI：`git revert 9473519`；仅撤销构建确定性：`git revert 70c5e67`（回滚后 sys 恢复每次构建哈希变化）。

## 9. 实施记录

| 项 | 内容 |
|---|---|
| 分支 | `opt/op-038-reproducible-build`（自 `build-125-opt` @ `e352266`） |
| 固件/工具 commit | `70c5e67` `build: honour SOURCE_DATE_EPOCH for reproducible builds (OP-038)`（4 文件 **+26/−9**：`System/CMakeLists.txt`、`tools/sbtools/sb.c`、`tools/sbtools/misc.c`、`.gitignore`） |
| CI commit | `9473519` `ci: add PR trigger, toolchain assert and reproducibility gate (OP-038)`（1 文件 **+23/−2**：`.github/workflows/build.yml`） |
| 文档 commit | 本文件 + `TASKS.md`/`08-pr-review.md`/`09-device-pending.md`（hash 见 `git log -1`） |
| 门禁证据 | `out/phase0/op038-{configure,build}-{A,B,C}.log`；`out/emu02/runs/op038-final1`；`out/emu03/runs/op038-golden1` |
| 合并 | `git merge --ff-only opt/op-038-reproducible-build` → `build-125-opt` 81 commits ahead `af62335` |
