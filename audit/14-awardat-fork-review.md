# awardat/ExistOS-For-HP39GII 固件改动复核（2026-12-26，只读）

## 0. 范围与方法

- fork：<https://github.com/awardat/ExistOS-For-HP39GII>，`main` = `0e2512b86e4c0fc6fc74cbe5028be85a2620c66a`（build 149 开发中；最新发布 tag `build-148` = `ab9e27f`）。
- 共同祖先 `af6233575451e3a6420320223734e35674069d54`；fork 该点之后 454 个非 merge commit，我们的 `build-125-opt` 该点之后 167 个 commit（当前 HEAD `8c205335`，本次复核默认的"主线"）。本地 `main` = `adf0d142` 另含 49 个 P0/ExistCalc 提交；抽查的候选点除串口日志 ring（P0-9）外均未覆盖。
- 复核方法：在仓外 `out/fork-awardat/` 建 bare clone 与 worktree，做 `git diff`、逐提交读 diff、`git apply --check` 和主机端 JSON 扫描复现；**未编译、未跑 EMU、未真机验证，未改任何固件源码**。
- 结论针对 `build-125-opt`；该分支已包含的修复不要从 fork 重复搬（见 §3）。

## 1. 建议优先合入（当前尚未覆盖，且范围小、说清依据）

### A1 配置持久化：`enable_mem_swap` 每次重启回到 false（**必修**）

- 现状：`System/core/SystemConfig.c:39` 的数字/布尔扫描只遇到 `, } 空格` 结束；`config_save()` 输出的最后一个键是 `"enable_mem_swap": %s\n}`（`:146,:151`）。`"true\n"` 与 `"true"` 不相等，`:124` 恒得 false——保存正常，重启后 MEM SWAP 配置丢。
- 复现（按同算法的主机脚本，`out/fork-awardat/json-repro.mjs`）：扫描停在 `}`，value = `"true\n"`，parsed enable = false。
- 顺带：`config_load()` 的 `buffer[bytes_read] = '\0'` 在 `f_read` 返回值检查之前（`:90-96`）；`f_read` 失败时可能用未定义的 `bytes_read` 写缓冲区。`sprintf(search_key,...)` → `snprintf` 同属这一组小修。
- fork：`d05cbe11`（JSON 扫描结束符补 `\n\r\t` + 尾部空白），`6f794050`（`bytes_read` 顺序、snprintf）。对 `d05cbe11 -- System/core/SystemConfig.c` 的 `git apply --check` 在 build-125-opt 上通过。
- 结论：**立即手工/摘录合入**；0 行为风险（合法配置结果不变，只修非法/边界输入）。

### A2 补全 OP-013/OP-014 的 SWI 边界（**安全，优先**）

| 缺口（build-125-opt） | fork 修复 |
| :--- | :--- |
| `OSLoader/LowLevelAPI/llapi.c:455-468` GET_CONTEXT 完全未校验 guest 指针，loader 直接写 68 字节 | `6f794050` 加首字 `PERM_W` 校验，`22af6dab` 补末字节 |
| `:470-490` RESTORE_CONTEXT 只校验首字，68 字节可跨出合法映射 | `22af6dab` 补末字 `PERM_R` |
| `:73-88` `vm_save_context()` 无深度检查；`vm_saved_context[17*5]` 只容 5 组 | `6f794050` 加 `context_ptr + 17 > 85` 早退 |
| `:688-704` FLASH_PAGE_READ 的目的缓冲用 `PERM_R`（应写权限 `PERM_W`） | `b86ac66` 改 `PERM_W`（另加 pages 上限，OP-012 已先做页数边界，可不要） |

- 我们的 OP-014 已给 SET_CONTEXT/DISPLAY_FLUSH/MEM_PHY_INFO 加了 `llapi_guest_words_ok()` + 首末字校验；GET/RESTORE 补查时建议同样复用 `llapi_guest_words_ok()`，补上对齐与 loader-RAM 拒绝。
- 适用性：`git show 6f794050 -- OSLoader/LowLevelAPI/llapi.c | git apply --check` 通过；`22af6dab`、`b86ac66` 的 llapi 上下文依赖前序提交，需按最终 fork 代码手工折入（约 10 行）。
- 这些只是拒绝非法 guest 指针，正常调用路径不受影响。fork 低区 `PERM_W` 拒绝弱于我们 OP-013 的全拒绝，**不要**用 fork 的 `vmMgr_checkAddressValid` 替换我们的版本。

### A3 CDC 刷写命令参数校验（**安全，优先**）

- 现状 `OSLoader/start.c:541-598`：`ERASEB` / `PROGP` / `MKNCB` 的 `sscanf` 返回值未检查，且保留默认值 `erase_blk=30`、`prog_page=1111`。畸形 `ERASEB` 会擦块 30；畸形 `PROGP` 会向默认页写 16 页；块/页号也没有上界。
- fork：`b86ac66`（`ERR:INV`/`ERR:BLK`/`ERR:PG` + 参数与上界校验，删除默认值），`22af6dab`（PROGP 改减法防 uint32 回绕）。`git show b86ac66 -- OSLoader/start.c | git apply --check` 通过；**同提交的 TaskUSBLog 快照 hunk 不要取**（见 §3）。
- 保留 `ERASEALL` 行为（EDB 刷写依赖，fork 也未改）。合法命令路径不变；仅改 USB CDC loader 通道，不影响 EMU 启动。

### A4 CDC `PING` 后断开：被挂起的任务永远不恢复（**高影响，中风险**）

- 现状：`start.c:503-518` 的 `PING` 挂起 `pMainThread/pUSBLOGTask/pDispTask/pStatusPrintTask/pKevSvcTask/pBattmon` 并 `VMSuspend()`；`tud_cdc_line_state_cb` (`:622-657`) 在 `dtr=false` 时没有恢复路径，`start.c` 其余地方也没有 `vTaskResume`。主机 `PING` 后直接关端口（不发 `REBOOT`）时，System 永久停摆到断电。
- fork：`5f1654c5`（dtr=false 恢复 6 个 loader 任务）→ `59e95002`（补 `VMResume()`、保存/恢复 PING 前的 `g_slowdown_enable`；后续加 `cdc_ping_saved` 仅对真正 PING 过的会话恢复档位）。
- 5f1654c5 的 start.c 段 `git apply --check` 通过；59e95002 的代码因上下文需手工折入。建议按 fork 最终实现，但把"恢复任务"也放在 `cdc_ping_saved` 门槛内（fork 是无条件 resume；只对 PING 会话做更保守）。

### A5 FTL 的两个小修 / 一个性能项

1. **OOM 守卫**（`2266d67`，可 appl）：`OSLoader/HAL/FTL_up.c:54-66` `dhara_nand_mark_bad` 两处 `pvPortMalloc` 未判空→空指针解引用；`:140-165` `dhara_nand_copy` 分配失败不返回且读错误路径漏 `vPortFree`。`git show 2266d67 -- OSLoader/HAL/FTL_up.c | git apply --check` 通过。
2. **坏块 RAM 缓存**（`083bd9d5`，可 appl）：`dhara_nand_is_bad` 每次读 NAND 元数据；fork 加每块 2 bit 状态表（256 B loader .bss，未知/好/坏），`mark_bad` 同步置位。fork 真机体感变快，未附可复现数字；属于性能项，需真机/统计验证。`git apply --check` 通过。
3. fork 的 `FTL_Sync` 入队已由我们 OP-011 覆盖（且我们有超时），**不要**取 fork 版（无超时）。

### A6 KhiCAS `screen_1bpp` 固定地址 0x02000000

- `System/applications/user/khicas/kcasporing_gl.c:35` 仍为 `(char*)0x02000000`；OP-020/OP-036 审计明确登记过 `V7` 合法性未验证，但保持固定地址；该地址不在 `sys_ld.script` 任何段（0x02000000-0x02003FFF 空档）。fork 报"偶发全黑"，`58c31f91` 初始值改 0，走既有 `vGL_Initialize()` 的 `pvPortMalloc(H*W/8)`（4,096 B）。
- 我们的文件中 `vGL_Initialize` 已具备 `if (!screen_1bpp) screen_1bpp=pvPortMalloc(...)`，OP-020/036 也已删掉非法 `vPortFree(screen_1bpp)` 路径；因此只需改 `:35` 的初始值（fork 补丁不能直接 apply，因为 OP-036 已改了上下文）。
- 代价：首次进 KhiCAS 后 4 KB 堆常驻（不释放），OP-036 已净回收 31,488 B，净仍回收约 27 KB；需 EMU 冒烟确认 KhiCAS 首屏/低内存。

### A7 小型 KhiCAS 胶水修复（按需）

- `b5243928`：`Bfile_FindFirst` 的 `*.*` → `*`（`khicas_stub.cpp:927`），修复 `samples/` 这类无扩展名目录被 FatFs 过滤；**build-125-opt 可 clean apply**。
- ⚠ fork 同时改 `Libs/src/khicas/file.cc` 用 `FILE_INFO.property`（FAT 属性）判目录；`property` 的填充在 stub，但消费方在预编译 `libcas/libkcasgui` 里。按我们的 `AGENTS.md` 禁止重建/覆盖 `Libs/` 预编译库，**这部分不能直接并入**；只做 `*` 模式时目录可见，但 0 字节文件仍会按 `fsize==0` 被当目录。是否放开 Libs 重建应单独立项。
- `520d6843`：`Bfile_CreateFile(size=0)` 跳过 `f_expand`（`khicas_stub.cpp:681` 当前无条件调用，FatFs 对 size=0 返回 FR_DENIED）；此 hunk 与 OP-035 的上下文冲突，手工加 `if (size > 0)` 即可。
- `92276bfd`：`vGL_getkey` 的空闲轮询加 `vTaskDelay(pdMS_TO_TICKS(5))`，功耗项（fork 报 80–90→~50 mA），可 clean apply；不是正确性修复，需按键延迟/响应实测。
- fork 在 `Libs/src/khicas` 的 save_script 0 字节（`5eabee1`/`520d684`）、菜单 ENTER 选中（`640cd8cc`）、中文渲染、KhiCAS 用完 8bpp 等也改了；**均需要重编 KhiCAS 预编译库，按当前边界排除**（若将来放开，`640cd8cc` / `save_script` 是真实高价值修复，需单独评估 ABI 与许可）。

## 2. 可评估但不要直接并入的 fork 改动

- **时钟/功耗**（`47304978`）：HCLK 240→120 MHz（文档上限）、空闲 PFM/DC_HALFCLK、LOOPCTRL 推荐位。可以单独真机 A/B 评估；会影响外设时序，且和我们的 OP-021 冲突（见 §4）。
- **CPU 档位/电池加速档**（大量提交，最终 `CPU_DIVIDE_STD/SAVE/BOOST`；只有外接 5V 才能 boost、开机 20 s 宽限）：深度耦合 UI 文案、配置字符、充电状态，且是作者本机电池老化后的保底结论，不适合直接搬。
- **充电状态机重写**（`d5a5d01e` 等十几年提交）：电压阈值/静置 60 s/1.4 V+2h/24 h，本机为改过的 4 并镍氢；不可移植。`EN_RCSCALE` 等位可单独评估。
- **栈保护**（`-fstack-protector-strong`、`__stack_chk_guard`、System `configCHECK_FOR_STACK_OVERFLOW=2`、UI_Task 800→2048）：fork 自己记录启用后 KhiCAS/RPN39 退出 PANIC，先把栈拉到 2048；我们的 `SystemUI.c:88` 仍 800 字，直接开可能触发 PANIC。我们的本地 `main` 已有 P0-5 的 1024 + 栈检查，build-125-opt 尚未；若要合，先做栈审计/水位，不要直接照搬 2048。
- **`getentropy` 熵源增强**（`6f794050`）：可从 RTC/tick/栈地址混种，低风险小改；属于质量项。
- **清掉 emu48、旧 micropython、LVGL 媒体解码器等**（大量删除）：属于 fork 自己的仓库清理策略，不适用我们的 OP-040/OP-037 路径，别 cherry-pick。
- **PrintTask 移除**（fork `System/core/main.c`）：我们的 EMU-02 gate 依赖首次 `SYSTEM STATUS` 输出（OP-024 特意保留首次打印）；不能照搬删除；若要去轮询，保留 boot 首帧。

## 3. 已被我们覆盖，**不要重复合**（fork 等价物通常更弱）

| fork 改动 | 我们已有更强/等价实现 |
| :--- | :--- |
| `vmMgr_checkAddressValid` 低区仅禁写 | OP-013 把 `[0,MEMORY_SIZE)` 全部拒绝（连读也拒），更强 |
| ZRAM `cdmp_alloc` 空指针检查 | OP-010b 事务化 realloc + 对齐根因；OP-010 后修正 |
| `FTL_Sync` 入队 | OP-011（带 5 s 队列/通知超时） |
| `msc_disk` EDB 读写/0 长度、binBuf 越界 | OP-001/OP-007；`msc_disk` binBuf 已私有化 |
| `DisplayPutStr` malloc/长度 | OP-015 加强版（长度上限、null、边界） |
| ON 组合键顺序 | OP-017 整个 ON 状态机重做 |
| `VM_Unconscious` `strcat` 字面量 | OP-004 本地缓冲合成 |
| CrashLog SP 校验 | OP-019 完整 SP 窗口/回绕/故障上下文加固 |
| VROMLoader 返回值 | OP-042（并修对齐/失败传播） |
| `SystemFS` littlefs 死分支 / `GetFsObj` 空 return | OP-018 文件系统就绪契约 + 保留我们的 fs_ready 逻辑 |
| 串口日志 ring 越界/竞态（fork 快照版） | 本地 `main` 的 P0-9（`c8b78eb7`）在临界区里快照+拷贝，强于 fork 的 volatile 快照；build-125-opt 仅 OP-030 修了 1 B 越界，**竞态仍缺**，应收 P0-9 而不是 fork 版 |
| `vTask1` "忙循环"（`0e7513b`） | **不成立**：我们的 `check_frequency()` 本身 `vTaskDelay(1000)`（`start.c:117-123`），该循环每秒才跑一次；不要合 fork 的 50 ms delay（反而把状态打印降成十分钟） |
| `getSuffix`/路径/UIForceRefresh/RefreshDir 等 | OP-009g/OP-009j/OP-009f 已做（getSuffix 仍缺 null-first 检查，价值很小） |
| `VROMLoader`、`SystemConfig` 之外的工具链/CI、linker ASSERT、toolchain 检查 | OP-027/028/038 + CI 已有更强版本 |

## 4. ⚠ 反向发现：fork 真机经验与我们 OP-021 的 CPU BUSY 等待冲突

- fork `38e196c1` 明确回退了一次 setCPUDivider 的 BUSY 等待：**"真机 div=1/480M 时 BUSY 位可能不降，档位切换卡住导致退出后系统无响应"**；最终 fork 的 `stmp_clkctrl.c` 里两处 `while (BF_RD(CLKCTRL_CPU,BUSY_REF_CPU))` 都保持注释（不等待）。
- 我们 OP-021 的 `setCPUDivider()`（`OSLoader/drivers/stmp_clkctrl.c:151-158`）新增 `clkctrl_wait_cpu_idle(1ms)`：**写前超时就 return，不写 DIV**。而基线 `CPU_DIVIDE_NORMAL=1` 就是 480 MHz。若真机上该 BUSY 位在 div=1 不降，从 480→省电 的降频会被静默丢弃（OP-021 设计 §7 亦只把它列为真机待验）。
- EMU 读一次 `CLKCTRL_CPU` 就清 BUSY（OP-021 设计 §2.2 记载），所以 EMU 门禁不能证明它。**建议在真机前改**：像 fork 一样不等 CPU BUSY，或超时后继续写 DIV（不能不写），并登记真机观察项。

## 5. 适用性/验证状态汇总

`git apply --check`（对 build-125-opt，工作区干净）**通过**：`d05cbe11`（SystemConfig.c）、`6f794050`（llapi.c 段）、`b86ac66`（start.c 段 + llapi 段不可直上）、`5f1654c5`（start.c）、`083bd9d5`（FTL_up.c）、`2266d67`（FTL_up.c）、`b5243928`（khicas_stub.cpp）、`92276bfd`（kcasporing_gl.c）。**需手工**：`22af6dab`/`b86ac66` 的 llapi、`59e95002`、`58c31f91`、`520d6843`。

以上只做 `git apply --check` 与主机端 JSON 复现；**没有构建、没有 EMU-02/EMU-03、没有真机**。合入前应按项目门禁：clean build（0 error / 9 warning 基线）、EMU-02、EMU-03 golden；A5 缓存/A6 4 KB 堆建议真机或至少统计 A/B。

## 6. 执行状态（2026-12-26 后续）

- 第一批已合入 **A1–A4** + **OP-021 follow-up（B1）**：`1b745f4f`、`d3ad91ec`、`a9a19b23`、`62f6a2b7`、`c3c4a552`；第二批 **A5–A7** 也已合入（`dc320ecf`、`907544fe`、`d4775b3c`、`2ebc8a0d`、`e8bdaa84`、`3b9fa39c`）。实现与门禁见 `audit/15-awardat-fixes.md`。
- 所有 Libs 依赖项仍未动（`file.cc` 的属性判目录、`save_script`、ENTER 键等）；本报告 §2 的评估仍有效。
