# OP-042 契约边角统一（设计 + 实施记录）

> 分支 `opt/op-042-contract-edges`（父 `c3b2a39` = OP-026 文档提交）；改动 **5 文件 +187/−116**；固件 commit `aeca819`，文档 commit `本文件 + 3 份 docs（hash 见 `git log -1`）`。
> 依据：`audit/modules/system-kernel.md` C13（:159，VROM 加载器三缺陷）、C14（:160，SWI/IRQ 与 basic_api 边角）、建议项 OP-SWI-06（:233）与 OP-RT-06（:240）。`audit/02-summary.md:171` 定义范围。

## 1. 问题定义

### 1.1 VROM 客态页加载器（C13；当前为死代码）

改前 `System/core/VROMLoader.c`：

1. `VROMMapCheck`（改前 :19-40）：声明为 `int`，循环里只在 `map->next` 非空的节点上做区间判断，既没有覆盖所有路径的 `return`，也没有任何调用者。
2. `VROMLoaderCreateFileMap`（改前 :48-103）：emulator 分支的 `f_lseek`、`f_read` 返回值全部被丢弃，短读同样返回 0，调用方无法得知加载失败。
3. `VROMLoaderDeleteMap`（改前 :108-133）：删除中间节点时执行 `map_prev->next = NULL; vPortFree(map);` —— 被删节点之后的整条链表被截断且泄漏，`findMappedMap` 再也找不到后半个地址空间。
4. `VROMIRQLoad`（改前 :135-150）：返回类型 `int` 却没有任何 `return`；把 fault 的 `vaddr`（非页对齐）直接用于 `f_lseek` 偏移和 `f_read` 目标地址；I/O 失败静默。
5. 可达性：`VROMLoaderCreateFileMap`/`VROMLoaderDeleteMap` 只被未参与构建的 `System/disable/bin_loader.c`、`System/disable/exp_loader.c` 调用，故 `vmmap_list` 恒为 NULL，整条映射路径为死代码；但 `VROMIRQLoad` 仍从 `SysIRQ.c` 的 MMU IRQ 分支可达，且三处缺陷互为放大。

### 1.2 中断/系统调用契约（C14、OP-SWI-06）

- `System/core/SysIRQ.c` 改前 :45-66：`case LL_IRQ_MMU:` 处理完没有 `break`，直接贯穿到 `default`；`case LL_IRQ_SERIAL:` 完全缺失，串口 IRQ 落 `default`（当前同为 no-op，但语义上像是忘记处理）。
- `OSLoader/LowLevelAPI/llapi.c` 改前 :661-680：`LL_SWI_PWR_RESET`、`LL_SWI_PWR_HIBERNATE` 在 `llapi_code.h:44-45` 有编号定义，但 `llapi.c` 没有对应 `case` → 落 `default` 的 `vm_save_context` / `vm_jump_svc`，把未知 SVC「弹回」guest，表现为调用成功却没有效果。
- `SysIRQ.c:109` `SYS_APP_SLEEP_MS` 是空 `case`（原 `vTaskDelay` 已被注释）；在 SVC 上下文阻塞本身非法，需要显式登记为 no-op 并说明原因，而不是留给人误以为可以打开。

### 1.3 basic_api VRAM 边界（C14、OP-RT-06）

`System/utils/basic_api.c` 面向 guest SWI 的 VRAM 绘制 API，帧缓冲固定 256×127 = 32,512 B（`svram`，由 `api_vram_initialize` 注入）。改前缺陷：

| 函数 | 改前缺陷 | 后果 |
| :--- | :--- | :--- |
| `#define abs(x)`（:17） | `(((int32_t)x) < 0 ? (-x) : (x))` 对参数求值两次，且 `-INT_MIN` 溢出 | 宏在 `draw_line` 中使用，极值坐标 UB |
| `api_vram_put_char`（:50） | 无坐标守卫 | 负坐标被转成巨大 `unsigned`，越界写 |
| `api_vram_put_string`（:108） | 先 `int len = strlen(s)`（未使用），`s` 为 NULL 直接崩；换行阈值 `x > 256` / `y > 127` | 非法参数崩溃；边界行/列多写 |
| `api_vram_set_pixel`（:155） | 仅 `(x < 256) && (y < 128)` | `y = 127` 写到第 128 行，越过帧缓冲末尾 256 B |
| `api_vram_draw_HLine`（:166） | `x1 + x2 >= 256` 把两端点之和当边界；负坐标判断用 `(unsigned)` | 合法线被拒（如 200→100）；或负端点未裁掉 |
| `api_vram_draw_VLine`（:189） | `y1 + y2 >= 128` 同类 | 同上 |
| `api_vram_draw_line`（:218） | `abs(x2-x1)` 溢出；无迭代上界 | 恶意坐标可长时间占满 CPU |
| `api_vram_fill_rect`（:250） | `unsigned _w = min(256-_x, w-_x+x)`，`w/h` 为负时 unsigned 下溢成巨大值 | 双层循环越界写（本组最严重） |
| `api_get_key(-1)`（:274） | 忙等循环体是 `;` | 等待按键期间占满一个核（OP-RT-06） |

## 2. 修改

### 2.1 文件清单

| 文件 | Δ | 内容 |
| :--- | :--- | :--- |
| `System/core/SysIRQ.c` | +9/−1 | :58-61 显式 `case LL_IRQ_SERIAL: break;`；:63-66 `(void)VROMIRQLoad(par1); break;`；:109-113 `SYS_APP_SLEEP_MS` 注释说明保留 no-op |
| `llapi_code.h` | +3 | :44-46 注释：RESET/HIBERNATE 保留 ABI 编号、无宿主实现，由 `llapi.c` 显式解析 |
| `OSLoader/LowLevelAPI/llapi.c` | +8 | :667-675 新增 `case LL_SWI_PWR_RESET/HIBERNATE` → `LLAPI_INFO(...); break;`，不再落 `default` 弹回 SVC |
| `System/core/VROMLoader.c` | +54/−41 | 见 2.2 |
| `System/utils/basic_api.c` | +113/−74 | 见 2.3 |

### 2.2 VROMLoader 语义

- 删除 `VROMMapCheck`（无调用者、返回值不可靠）。
- 新增 `static int VROMEmulatorPreload(FIL *f, uint32_t inFileStart, uint32_t memAddress, uint32_t mapSize)`（:20-36）：`f_lseek`、`f_read`、短读三项检查；失败返回 −1，成功与失败都把文件指针复位到 0（与旧行为一致）。
- `VROMLoaderCreateFileMap`（:55-65）：先校验 `f == NULL`、`mapSize == 0`、`memAddress > 0xFFFFFFFF - mapSize`、`inFileStart > 0xFFFFFFFF - mapSize`（32 位回绕）；emulator 分支的预加载移到建节点之前，失败时不产生悬挂 map。
- `VROMLoaderDeleteMap`（:113-134）：`map_prev = NULL` 摘链，头节点更新 `vmmap_list`、中间节点 `map_prev->next = map->next`，其余链表完整保留。
- `VROMIRQLoad`（:136-156）：`page = vaddr & ~((uint32_t)MEM_PAGE_SIZE - 1u)`，`findMappedMap(page)`，`f_lseek`/`f_read`/短读全检查，返回 0/−1。头文件 `VROMLoader.h:20` 本来就把该函数声明为 `int`，签名无需变更。

### 2.3 basic_api 语义

- 删除 `abs` 宏，新增 `static inline uint32_t api_abs_diff(int a, int b)`（:212-216，用 `int64_t` 求差再取绝对值）。
- 所有公共入口先判断 `svram`（未初始化时安全 no-op）；坐标/尺寸守卫统一按 256×127。
- `api_vram_put_string`：删除无用的 `strlen` 与 `len`；`!s` 守卫；换行/终止阈值改 `x >= 256`、`y >= 127`。
- `api_vram_set_pixel`：上限改 `y < 127`。
- `api_vram_draw_HLine` / `_VLine`：先排序端点再裁剪（x∈[0,255]、y∈[0,126]），删除 `x1+x2` 式判断。
- `api_vram_draw_line`：用 `api_abs_diff`；`dx > 512 || dy > 512` 直接拒绝（防长循环）；err/e2 用 `int32_t`。
- `api_vram_fill_rect`：`w <= 0 || h <= 0` 直接返回；`int64_t ex = x + w`、`ey = y + h` 后裁剪到 [0,256)×[0,127)。
- `api_get_key(-1)` 忙等改 `vTaskDelay(1)`。
- `max`/`min` 宏保留（当前唯一剩余引用在 2.2 之前的注释文本里，保留不影响构建，宏本身无告警）。

## 3. 证据

### 3.1 TEMP 金丝雀自测（已完全移除）

- 方法：临时在 `System/core/main.c` 插入 `op042_selftest()`（调度器启动前调用）：`static uint8_t arena[256 * 127 + 32]` 全部填 0x5A，`api_vram_initialize(arena)` 后依次调用：
  - NULL-VRAM 路径：`api_vram_initialize(NULL)` 后调用 clear/put_char/put_string/set_pixel/HLine/VLine/draw_line/fill_rect，要求一个字节都不写；
  - 敌意坐标：put_char ±越界、put_string(−300,−300)、set_pixel(0,127)/(256,0)/(UINT32_MAX, UINT32_MAX)、HLine/VLine 越界与反向端点、draw_line(−1000,−1000,1000,1000) 与 INT_MAX 端点、fill_rect 负尺寸/超界/巨额尺寸；
  - 功能断言：`fill_rect(1,1,2,2,0x77)` 四像素、`HLine(3,0,255,0x33)` 整行 256 像素、`VLine(4,0,126,0x44)` 整列 127 像素、`set_pixel(255,126,0x55)` 与 `set_pixel(0,126,0x66)` 四角；
  - 最后检查 32 B 尾部金丝雀仍为 0x5A。
- 结果：`out/emu02/runs/op042-selftest1/serial.log:70` 为 `OP042 SELFTEST: PASS (fail=0x0)`；该 TEMP 构建 `SYS_BYTES=4,657,544`（+1,160 B）、`bss 60,400`，EMU-02 `op042-selftest1` verdict PASS。
- 说明：改前代码在 `fill_rect(10,10,-5,-5)` 上会因 unsigned 下溢进入超大循环（自测会挂死），因此未做「旧代码跑同一自测」的 A/B；缺陷由 §1.3 静态推导 + 新代码金丝雀 PASS 共同证明。
- TEMP 代码已用 `git checkout -- System/core/main.c` 完全移除；最终 diff 中不含 `main.c`（`git diff --stat` 仅 5 文件）。

### 3.2 尺寸（OP-026 → OP-042）

| 产物 | OP-026 | OP-042 | Δ |
| :--- | ---: | ---: | ---: |
| `System/ExistOS.sys` | 4,656,168 | **4,656,384** | **+216** |
| sys.elf text | 4,651,630 | **4,651,846** | +216 |
| sys.elf data / bss / dec | 4,532 / 27,856 / 4,684,018 | 4,532 / 27,856 / **4,684,234** | 0 / 0 / +216 |
| `OSLoader/rom.bin` | 96,472 | **96,472** | 0 |
| `OSLoader.sb` | 96,704 | **96,704** | 0 |
| rom.elf text/data/bss/dec | 94,356 / 2,116 / 387,648 / 484,120 | 不变 | 0 |

- clean 构建（默认时间戳）sys sha256 `60AC3B3C0231D4C5A13D68D0877823250F267D94C20FC37657A1EC7D2A4E03B4`（每构建因时间戳变化，尺寸稳定）；增量构建同尺寸、sha `AF830ACE964E7B930F2239AD50791138B958AAF1363402B14C48030A69585A46`。
- `System Symbol Hash: b8cea67b`（OP-026 为 726a919b）。
- ROM 侧三产物与 OP-026 完全相同 → loader 未改；R1–R5b/OP-025/027/037/038/026 的 loader 门禁结果继续有效。

### 3.3 门禁

| 门禁 | tag / 日志 | 结果 |
| :--- | :--- | :--- |
| clean build | `out/phase0/op042-build-clean.log` | **0 error / 9 warning（=基线，全部 `Libs/src/khicas/threaded.h` register）**；`verify_sb: OK ... (96704 B, 6044 blocks, v1.1, 1 sections, first tag block 9)` |
| EMU-02 | `op042-final1` | **PASS**：101 行串口；Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1；panic·timeout·psense·noSystem·interrupted 全 0；注入 sys 4,656,384 |
| EMU-03 | `op042-golden1` | **PASS**：250 s、177 行、2 截图；`--golden-set desktop2 --diff-crop 22,190,553,409 --key-hold-ms 600`；t=200/230 ratio **0.0000（0/116,289）** |
| C4-b | `op042-c4b1`（620 s，日程同 OP-026 `op026-c4b1`） | **PASS**：620 s、387 行串口、11 截图、8 distinct frames；串口 188 行 `KhiCAS STACK ADDR:02030eb0`、324 行 `Quit: enter home=0 on=1 shift=1 evt=2`、357 行 `Quit: done home=0 evt=2`；恢复帧 t=520/530/540/580/600 与 `out/emu03/golden/desktop2/shot-230.png` 在 crop 22,190,553,409 内 **ratio 0.001462（170/116,289）= OP-009d 基线**；panic·timeout·psense 全 0、`GPMIWaitTO:0` |

## 4. 门禁清单（可复跑）

```bash
# 1) clean build（仓库目录）
rm -rf build
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/phase0/configure-ninja.ps1 op042-configure.log
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/phase0/build-ninja.ps1 op042-build-clean.log
# 2) EMU-02
powershell.exe -NoProfile -ExecutionPolicy Bypass -File D:/github/HP39GLL/out/emu02/emu02.ps1 -Tag op042-final1 -SkipBuild -Seconds 90
# 3) EMU-03
"C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe" out/emu03/emu03.py --tag op042-golden1 --seconds 250 --schedule "f2@142,200,230" --golden-set desktop2 --diff-crop "22,190,553,409" --key-hold-ms 600
# 4) C4-b
"C:/Users/mrlin/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/python.exe" out/emu03/emu03.py --tag op042-c4b1 --seconds 620 --schedule "130,200,f2@142,enter@195,230,enter@270,320,380,440,shift@490,esc@491,520,home@525,530,540,580,600" --diff-crop "22,190,553,409" --key-hold-ms 600
```

## 5. 风险与取舍

- **正常路径行为不变**：EMU-03 与 golden desktop2 逐像素 0.0000 是主要证据；`basic_api` 合法坐标下的写入路径等价（旧 min/max 公式在 `w/h > 0` 时就是同一个裁剪结果），`fill_rect` 重构只在非法参数上改变行为。
- `VROMLoaderCreateFileMap/DeleteMap` 当前是死代码（`vmmap_list` 恒 NULL），修复后仍不可达；唯一可达变化是 `VROMIRQLoad`：从「静默/可能错页」变为「按页加载并返回状态」。由于 `SysIRQ.c` 不消费其返回值（显式 `(void)`），且 sys 未启用 VROM 分页，实测无差异。
- `LL_SWI_PWR_RESET/HIBERNATE`：旧行为是落 `default` 执行 `vm_save_context`/`vm_jump_svc` 把 SVC 弹回 guest（调用看似成功但无效果）；新行为是显式 case + `break`，不再弹 SVC。`LLAPI_INFO` 在 `OSLoader/debug.h:43` 是空宏（release），因此实际效果是「静默忽略」，不产生串口噪声；若未来打开 LLAPI_INFO 则每次调用打印一行。
- `SysIRQ` 补 break 只消除隐式贯穿（`default` 本就是 `break`），行为等价；新增 `case LL_IRQ_SERIAL` 同理。
- `api_vram_flush` 未加 `!svram` 前置判断（其内部 :30 已有 `if(svram)`），避免重复检查。
- 已知残留（不在本 OP 范围）：`api_vram_put_char` 的字体宽 5 与 8 口径（`audit/modules/system-kernel.md:160` C14）；`LL_IRQ_MMU` 的 fault 状态未上报 guest；`SYS_APP_SLEEP_MS` 仍是 no-op。

## 6. 真机验证

- 无新增必须真机项：全部为防御路径或无效果 SWI，正常引导与渲染由 EMU 覆盖。
- 可选抽检 V-a：真机运行使用 `basic_api` VRAM 接口的 guest 程序（KhiCAS 绘图路径）无花屏/崩溃；V-b：若 guest 有 PWR RESET/HIBERNATE 入口，真机调用只静默返回、不崩溃。

## 7. 回滚

```bash
git revert aeca819
# 或只回退源码：
git checkout c3b2a39 -- OSLoader/LowLevelAPI/llapi.c System/core/SysIRQ.c System/core/VROMLoader.c System/utils/basic_api.c llapi_code.h
```

## 8. 实施记录

- 分支 `opt/op-042-contract-edges`（父 `c3b2a39`）；补丁脚本 `out/op042/patch1.py`（SysIRQ/llapi_code/llapi/VROMLoader）与 `out/op042/patch2.py`（basic_api），TEMP 自测脚本 `out/op042/temp_selftest.py`。
- 构建日志 `out/phase0/op042-build-clean.log`（clean）、`out/phase0/op042-build1.log`（增量）、`out/phase0/op042-selftest-build.log`（TEMP 自测）；证据目录 `out/emu02/runs/op042-selftest1`、`out/emu02/runs/op042-final1`、`out/emu03/runs/op042-golden1`、`out/emu03/runs/op042-c4b1`。
- 固件 commit `aeca819`（5 文件 +187/−116）；文档 commit `本文件 + 3 份 docs（hash 见 `git log -1`）`（本文件 + `audit/TASKS.md`、`audit/08-pr-review.md`、`audit/09-device-pending.md`）。
