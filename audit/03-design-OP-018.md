# OP-018 实施记录：文件系统就绪契约统一

> 分支 `opt/op-018-fs`（父 `4a1c5c3`，OP-031 docs 提交）；固件提交 `1af24a8`，本文档随 docs 提交入库（目标 105 commits ahead `af62335`）。
> 验证环境：Windows 10 + arm-none-eabi-gcc 10.3（固定 SOURCE_DATE_EPOCH=1700000000）、QEMU 10.1.5（EmuGII）、fixture `D:/tools/existos-dev/EmuGII/tests/ExistOS/flash.initial.bin`（未格式化 NAND，sha f0d0917d…）。

## 1. 问题定义

### 1.1 背景与期望契约

系统启动路径上有四个参与者：

- `System/core/main.c` 的 `main_thread()`：创建 UI 任务并初始化文件系统与崩溃日志；
- `System/drivers/SystemFs.c`：FATFS 全局对象与挂载/卸载入口；
- `System/graphics/UICore.cpp` 的 `UI_Task` / `checkFS()`：首启提示格式化、加载配置；
- `System/crush/CrashLog.c`：崩溃日志目录与文件创建。

正确的契约应当是：

1. mount 成功是文件系统唯一的就绪判据；
2. 格式化 = mkfs + remount + 校验，三者不可分割；
3. 崩溃日志目录只能在 mount 成功之后创建；
4. 配置加载只能在 mount 成功之后进行。

改前四者各自维护状态，不存在统一的就绪判定（下表）。

### 1.2 改前缺陷清单

| 编号 | 位置 | 缺陷 | 后果 |
| --- | --- | --- | --- |
| C1 | `System/drivers/SystemFs.c:91-98` | `GetFsObj()` 的 FATFS 分支为空 body、无 return | 返回值不确定（UB），调用方随时钟/寄存器垃圾值取指针 |
| C2 | `System/core/main.c:200-217` | `crash_log_init()` 在 `SystemFSInit()` 之后、但无论 mount 是否成功都调用；`CrashLog.c:59` 失败仍置 `crash_log_initialized=true` | 首次启动（NAND 未格式化）崩溃日志目录创建失败（FR_NO_FILESYSTEM），却永久标记为已初始化 ⇒ 本次启动崩溃日志全部丢失且不再重试 |
| C3 | `System/drivers/SystemFs.c:100-179` | `SystemFSInit()` 只 `pvPortMalloc(sizeof(FATFS))`，真正的 `f_mount` 整段被注释 | 名为初始化实为空操作；`fs` 从未挂载 |
| C4 | `System/graphics/UICore.cpp:1038-1067` | `checkFS()` 自己再 malloc 一个 `FATFS` 并 `f_mount`（第二份状态）；`f_mkfs` 之后不 remount、不校验 | 与 SystemFs 全局 `fs` 分裂；格式化后卷仍未挂载，后续 `f_mkdir` 必然失败 |
| C5 | `System/core/SystemConfig.c:50-56` | `config_init()` = `config_reset_to_default()` + `config_load()`，由 `UI_Task` 在 `checkFS()` 之前调用 | 挂载前读 `/existos_config.json` 静默失败；`:1253` 又调一次 `config_load()`（重复加载） |
| C6 | `System/drivers/SystemFs.c:182-187` | `SystemFSDeInit()` 空实现 | 无法卸载/重置就绪状态，格式化或失败后无恢复路径 |
| C7 | `System/filesystem/SystemFs.h:7-8` | 头文件只暴露 `SystemFSInit()` 与 `GetFsObj()` | 没有就绪查询、格式化 API，调用方只能各自试探 |

### 1.3 改前实测证据（串口节选，tag `op018-base`，HEAD 4a1c5c3）

fixture 为未格式化 NAND，改前串口出现：

```
:197 Failed to create crash directory: 13
:198 Crash log system initialized
```

`13` = `FR_NO_FILESYSTEM`。这是 C2 的现场证据：mount 未成功、目录未创建，日志系统却宣告初始化成功。同次运行的 UI 停在 `Press [F2] to format.`（提示画在 LCD，不进串口），因此串口看不到后续。

### 1.4 本次建立的不变式

- I1：任何文件系统操作（`f_mkdir`/`f_open`/配置读写）前 `SystemFSIsReady()` 必须为真；
- I2：挂载唯一入口为 `SystemFSInit()`（幂等），格式化唯一入口为 `SystemFSFormat()`（mkfs + remount）；
- I3：`crash_log_init()` 只能在 I1 成立后调用，且失败不得把 `crash_log_initialized` 置真；
- I4：`config_load()` 只在 mount 成功后调用一次（`UI_Task` 的 `checkFS()` 之后）。

## 2. 修改方案

### 2.1 文件表

| 文件 | 改动 | 角色 |
| --- | --- | --- |
| `System/drivers/SystemFs.c` | +88/-?（净 +约 78 行） | 新增 mount 状态、`SystemFSMount`、`SystemFSIsReady`、`SystemFSFormat`；`SystemFSInit` 幂等化；`GetFsObj` 返回值修复 |
| `System/filesystem/SystemFs.h` | +9 | 导出 `SystemFSIsReady`/`SystemFSFormat` |
| `System/core/main.c` | +11/-? | `SystemFSInit()` 提到 `SystemUIInit()` 之前；移除 `crash_log_init()` |
| `System/crush/CrashLog.c` | +11 | 就绪门；目录创建失败改为 return（不置 initialized） |
| `System/graphics/UICore.cpp` | +27/-? | `checkFS()` 改为 查询就绪 → 提示/F2 → 格式化 → 校验 → `crash_log_init()` |
| `System/core/SystemConfig.c` | +6/-? | `config_init()` 不再 `config_load()` |

合计 `124 insertions(+), 28 deletions(-)`（6 文件）。

### 2.2 SystemFs.c / SystemFs.h

新增与修改的接口：

- `static bool fs_ready`：挂载成功后为真（`SystemFs.c:92`）；
- `static FRESULT SystemFSMount(void)`（`:96-118`）：malloc `FATFS`、`f_mount(fs, FS_FLASH_PATH, 1)`、按返回值打印 `f_mount(/) res:%d`，成功置 `fs_ready`，失败打印 `SystemFs: volume is not mounted, formatting is required`；
- `void SystemFSInit(void)`（`:130-213`）：`fs_ready` 为真直接返回（幂等），否则调用 `SystemFSMount()`；FATFS 分支在 mount 后 `return`，原 littlefs 分支与注释块保留；
- `bool SystemFSIsReady(void)`（`:216`）：返回 `fs_ready`；
- `int SystemFSFormat(void)`（`:221-246`）：`f_mkfs(FS_FLASH_PATH, 0, work, FF_MAX_SS)`，成功后**必须**调用 `SystemFSMount()` remount，返回 `FRESULT`（0 成功）；
- `void *GetFsObj(void)`（`:121-128`）：FATFS 分支 `return (void *)fs`；
- `void SystemFSDeInit(void)`（`:248-253`）：`fs_ready=false` 并 `f_mount(NULL, FS_FLASH_PATH, 0)`。

### 2.3 main.c

`main_thread()`（`:200-222`）顺序改为：

1. `SystemFSInit();`（挂载先于 UI 任务创建，消除与 `UI_Task` 的竞态）；
2. `SystemUIInit();`（创建 UI 任务）；
3. 3 秒空转后继续。

删除原 `crash_log_init()` 调用（注释说明移到 UI 任务、在格式化之后）。

### 2.4 CrashLog.c

`crash_log_init()`（`:34-72`）开头新增：

- `if (!SystemFSIsReady()) { printf(...not ready...); return; }`；
- `f_mkdir("/crash")` 失败分支改为 `return;`（不置 `crash_log_initialized`），保留 `crash_log_save()` 的懒重试。

### 2.5 UICore.cpp 的 checkFS

`checkFS()`（`:1040-1076`）不再自己 mount/mkfs：

1. `SystemFSInit();`（幂等，防御 UI 任务独立启动）；
2. `if (!SystemFSIsReady())`：画原 4 行提示（`The flash is not initialized.` / `Press [F2] to format.` / UI_FS_init1..3），轮询 `ll_vm_check_key()` 直到 F2，画 `Formatting...`；
3. `FRESULT fres = (FRESULT)SystemFSFormat();`；若 `fres != FR_OK || !SystemFSIsReady()` 画 `Format failed, the flash is not writable.`；
4. 无论是否格式化，最后调用 `crash_log_init()`（此时 I1 成立或已知失败）。

### 2.6 SystemConfig.c

`config_init()`（`:50-56`）只保留 `config_reset_to_default()`；`config_load()` 由 `UI_Task` 在 `checkFS()` 之后显式调用（`UICore.cpp:1253`）。

### 2.7 语义取舍

| 取舍 | 说明 |
| --- | --- |
| 未格式化启动串口出现两次 `f_mount(/) res:13` | `main_thread` 一次、`checkFS` 幂等重试一次；保留重试以便 UI 独立启动，属预期日志噪音 |
| 格式化失败只画屏、不阻塞 | 旧行为格式化成功后直接进入桌面；失败时保持可重试（下次启动再提示），避免死循环 |
| `SystemFSFormat` 返回 `int` 而非 `FRESULT` | 头文件不引入 ff.h，保持 `SystemFs.h` 轻量（调用方强转） |
| `crash_log_init` 从 main_thread 移到 UI 任务 | 格式化路径只有 UI 知道结果，崩溃日志必须在其后初始化 |

## 3. 证据

### 3.1 构建（固定 SDE，脚本 out/op018/sde_build.sh）

- clean 构建（rm -rf build）：`CONFIG_RC=0`、`BUILD_RC=0`；
- `warning:` 9 条（= 基线 khicas register 告警），`error:` 0 条；
- 日志：`out/op018/logs/sde-config.log`、`out/op018/logs/sde-build.log`。

### 3.2 产物 A/B（基线 = HEAD 4a1c5c3，改后 = 1af24a8）

| 产物 | 基线 | 改后 | 差异 |
| --- | --- | --- | --- |
| `System/ExistOS.sys` | 4,656,440 B `bde0df23…` | **4,657,064 B `9bc0c798…`** | +624 B |
| `sys.elf` text | 4,651,899 | **4,652,523** | +624 B |
| `sys.elf` data/bss/dec | 4,532 / 27,856 / 4,684,287 | 4,532 / 27,856 / 4,684,911 | 0 / 0 / +624 |
| `OSLoader/rom.bin` | 96,600 B `f1962a50…` | 96,600 B `f1962a50…` | 不变（OSLoader 未改） |
| `rom.elf` text/data/bss | 94,484 / 2,116 / 387,520 | 94,484 / 2,116 / 387,520 | 不变 |
| `OSLoader.sb` | 96,832 B | 96,832 B | 每次 sha 不同（预编译 elftosb.exe 无 SDE 支持，SB 头随机填充，既有非确定） |

+624 B 全部来自 `sys`（SystemFs 新函数、checkFS 重写、CrashLog 就绪门），系统镜像已注入新的 `ExistOS.sys`。

### 3.3 EMU-02（`verification/emugii_gate.py`，tag `op018-final1`，--seconds 90）

- 结果：**PASS**；`serial_lines=484`（基线 483）；
- markers：`Booting...=2`、`System Booting...=1`、`SYSTEM STATUS=6`、`Virtual Memory Enable.=1`；panic/timeout/psense/noSystem/interrupt 全 0；
- 串口 FS 行：`:160-161` 与 `:175-176` 各出现一次 `f_mount(/) res:13` + `SystemFs: volume is not mounted, formatting is required`（main_thread 一次、checkFS 幂等重试一次）；
- 因 fixture 未格式化、无 F2 注入，UI 停在格式化提示，`crash_log_init()` 未执行 ⇒ 本 tag 无 Crash log 行（符合 I3：不会在未就绪时假初始化）；
- run 目录：`out/emu02/runs/op018-final1`。

### 3.4 EMU-03（`verification/emu03_visual.py`，tag `op018-golden1`，250 s，F2@142/200/230）

- 结果：**PASS**；`serial_lines=1294`、`shots=2`、`actions=1`、`distinct_frames=1`；
- 关键串口序列：`:162-163`、`:177-178` mount 失败 → `:772 f_mkfs(/) res:0` → `:774 f_mount(/) res:0` → `:776 Crash log system initialized`，**证明 格式化→remount→崩溃目录创建 顺序正确**（改前 mkfs 后不 remount，此序列不可能出现）；
- 视觉：t=200 / t=230 对 golden `desktop2` crop `22,190,553,409` 的 ratio 均 **0.0000（0/116,289）**，桌面与基线逐像素一致；
- markers：panic/timeout/psense/noSystem/interrupt 全 0；
- run 目录：`out/emu03/runs/op018-golden1`。

### 3.5 静态与门禁

- `Script/check_encoding.py`：`encoding gate: OK (351 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)`；
- `git diff --check`：通过（无空白错误）；
- 逐行复核：SystemFs.c 的 mount/格式化/DeInit 路径、CrashLog.c 就绪门、UICore.cpp 新 checkFS、main.c 新顺序、SystemConfig.c 去 load 均已读回确认。

## 4. 复跑命令

```bash
# 构建（需 PATH 含 arm-none-eabi-gcc 10.3 / ninja / cmake）
bash out/op018/sde_build.sh
# 编码门禁
python Script/check_encoding.py
# EMU-02（跳过构建，使用 build/System/ExistOS.sys）
python verification/emugii_gate.py --skip-build --tag op018-final1 --seconds 90
# EMU-03 视觉门禁（F2 注入格式化，桌面截图比对）
python verification/emu03_visual.py --tag op018-golden1 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600
```

## 5. 风险与残余

1. **格式化失败分支未实测**：`Format failed, the flash is not writable.` 需要底层写失败才能触发，EMU fixture 无法构造；只能静态保证（`fres != FR_OK || !SystemFSIsReady()` 画屏）。
2. **`Crash log system not ready` 文案未触发**：EMU 流程中 UI 总会先格式化成功再调用 `crash_log_init()`；该分支仅在直接调用或极端失败路径出现，属防御性代码。
3. **`f_mount` 重试日志**：未格式化启动会打印两次 res:13（main_thread + checkFS 防御性重试），不影响功能，但会改变串口行数（483→484），依赖行数的外部脚本需注意。
4. **crash_log_init 时机后移**：UI 任务创建到 checkFS 完成之间的崩溃不再有日志目录（改前该窗口内 init 也是失败的假成功，实际无日志能力，故不劣化）。
5. **SystemFSInit 幂等假设**：依赖单线程调用（main_thread 与 UI_Task 串行），FreeRTOS 多任务并发调用需额外锁；当前两处调用天然有序。
6. **镜像 +624 B**：sys 只增不减，ROM 预算仍有余量；`rom.bin` 完全不变。

## 6. 真机验证

本次无新增真机项，`audit/09-device-pending.md` 必须真机项保持 **32** 项；变化仅在模拟器可验证的启动/格式化路径。

## 7. 回滚

```bash
git revert 1af24a8
```

回滚后恢复改前行为：SystemFsInit 空挂载、checkFS 自行 mount、crash 日志假初始化。

## 8. 实施记录

1. 分支 `opt/op-018-fs` 从 `4a1c5c3` 切出；
2. 勘察 SystemFs.c/main.c/CrashLog.c/UICore.cpp/SystemConfig.c 与 ffconf.h、SysConf.h，确认 C1-C7；
3. 设计统一契约（I1-I4）并落盘 17 处编辑（6 文件，+124/-28）；
4. clean SDE 构建：0 error / 9 warning；sys +624 B，rom 不变；
5. EMU-02 基线（`op018-base`）复现 C2；改后 `op018-final1` PASS；
6. EMU-03 `op018-golden1` PASS，串口证明 格式化→remount→crash init 顺序，桌面 ratio 0.0000；
7. 固件提交 `1af24a8`；docs 更新与本文档随后入库。
