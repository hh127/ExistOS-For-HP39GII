# 构建链、链接脚本、打包签名工具与模拟器/验证链（批次 6 审计报告）

- **仓库 / 基线**：`D:\github\HP39GLL\ExistOS-For-HP39GII`，分支 `upstream/build-125`，HEAD=`af6233575451e3a6420320223734e35674069d54`（工作树仅 `AGENTS.md`/`audit/`/`out/` 未跟踪；本报告为唯一新增被写文件）。
- **批次范围**：`audit/coverage.md` 批次 6 —— **T1 23 文件 / 6,629 行**（`tools/sys_signer` 12/6,090 + 根构建/环境 8/333 + 链接脚本与打包描述 3/206）+ **T2 25 文件 / 8,455 行**（`tools/sbtools` 全部源/构建/文档，结构化精读）。
- **数值口径**：T1 合计经本次逐文件实测复核 = **6,629 行**（与 `coverage.md` §2/§5 一致）；草稿 B 报 `tools/sys_signer` 12/6,057 系把 `libelf/elf.h` 记为 4,067 行，**实测 4,100 行（差 33）**，故采用 6,090/6,629。T2 = **25/8,455**（实测）；`coverage.md` 批次 6 行 26/8,475 = 8,455 + `OSLoader/Component3rd/CMakeLists.txt`（20 行，已按批次 2 报告修正归入批次 2）；`TASKS.md:73` 的「26/8,475」为未回填的旧口径。
- **审计性质**：只读静态审计。本批**未构建、未运行模拟器、未执行 edb/sbtoelf/elftosb**；故 `.map`、产物字节、运行期时序类结论一律标「待验证」。
- **数据来源**：本会话 2 份只读草稿（`_draft-build-chain.md`、`_draft-sbtools-signer.md`）+ 合并者本次直接源码抽检；格式与衔接参考批次 1/3/4/5 报告的 §0/§8/§9（仅格式与跨批线索，**不复用其结论**）。
- **标记说明**：`✔`=合并者本次直接核对该源码行；`○`=来自草稿行号、本次未重读；**待验证**=需构建产物/`.map`/实测/数据手册才能定性。
- **基线引用**：`audit/00-baseline.md` §3.2（Ninja/`INCLUDE "../../fonts"` 生成器约束）、§4/§5（产物字节与 `size` 基线）、§7（EmuGII/旧版模拟器环境）、§10.1（EmuGII 外部修改登记）；仅引用其数值与环境事实。
- **零复用与检索黑名单**：未引用 git 历史/其他分支/`out/`/既有报告结论；全仓检索均排除 `Libs/`、`System/KLib/`、`build/`、`out/`、`.git/`。

---

## 0. 结论摘要（先读这里）

1. **构建图清晰但"两目标两套标准"**：根 `CMakeLists.txt` 仅注入工具链并先建 System 后建 OSLoader（`CMakeLists.txt:5,21-22`）；loader 有 `-ffunction-sections/-fdata-sections/--gc-sections` 与 kernel IPO（`OSLoader/CMakeLists.txt:6,91,101-102`），System 这些选项全部被注释（`System/CMakeLists.txt:56,70-72`）→ 同一仓库两种代码生成/回收口径。✔
2. **SB2 打包链可重放但无构建门禁**：`rom.elf → rom.bin → elftosb -z -c Script/build_fw.bd → OSLoader.sb`（`OSLoader/CMakeLists.txt:111-147`）；`elftosb` **丢弃 `sb_write_file` 返回值且 `main` 恒返回 0**（`tools/sbtools/elftosb.c:456,460`），而 `sb_write_file` 存在 OPEN/WRITE/CRYPTO 失败路径（`sb.c:305-309,325-330,500-511`）→ 构建可"成功"而无/半写 `OSLoader.sb`（C1）。✔
3. **`.sys` 的"签名"实为符号哈希回填**：`objcopy → nm -n → tools/sysigner`（`System/CMakeLists.txt:113-119`）；`sysigner` 只校验 2 个魔数并把 32 位弱哈希写入镜像第 4 字（`tools/sys_signer/main.c:27-68,117-133`），唯一消费方是**未参与编译**的 `System/disable/exp_loader.c:125-128`（`System/CMakeLists.txt:29-40` 未收 `disable/`）→ 当前版本无任何实际校验作用（C6/C8）。✔
4. **链接脚本与编译选项存在口径错位（C2/C3，待 `.map` 定论）**：loader 脚本只匹配精确 `.text/.data/.rodata`（`Script/ldr_ld.script:16-34`），而编译开了函数/数据分段 → 大量 `.text.*/.data.*/.rodata.*` 依赖 ld orphan 启发式；`__data_start__/__data_end__` 只包 `.data` 且**OSLoader 全目录无使用者**（loader 启动只清 BSS，`boot_manager.c:106-108`）。System 脚本已含 `*(.data .data.*)`（`sys_ld.script:87`，修正草稿），但 `.text/.rodata` 仍精确匹配，预编译 KhiCAS 的 `.rodata._ZN…` 成 orphan（基线 §5.1 现象），`__init_data`（`:82`）与 `.data` LMA 的等式无 `ASSERT`。✔/待验证
5. **C++ 红线未落实**：`-fno-exceptions` 仅以注释存在（`System/CMakeLists.txt:73`），全仓无 `-fno-rtti`；System 编译 5 个 C++ 文件（`System/CMakeLists.txt:31-32,48`）并链 `-lstdc++`（`:79`），`.ARM.extab/.exidx` 随函数数增长（`Script/sys_ld.script:71-80`）且 `__libc_init_array` 被注释（`System/core/init.c:52`）→ 异常/虚函数错误路径 UB（C4）。✔
6. **堆三口径在构建链上无闭合**：链接窗口 200K@`0x02004000`（`sys_ld.script:3`）、`BASIC_RAM_SIZE` 160K（`SysConf.h:17`）、宿主压缩口径 276K（`OSLoader/Config/SystemConfig.h:51-52`）；`_sbrk` 上限 `RAM_BASE+OnChipMemorySize`=0x02045000 比窗口末 0x02036000 高 60 KiB（`System/utils/newlib_stub.c:43,62`）；loader `HEAP_END`=0x7EDFC 是 C 宏而非链接符号，链接期无终点/无 `ASSERT`（`SystemConfig.h:24`、`ldr_ld.script:39-54`、`stub.c:66`）。✔/待验证（C5）
7. **源码构建不可直接复现**：仓库不构建宿主工具，`tools/sysigner`、`tools/sbtools/elftosb` 被 `.gitignore:74,80` 忽略且当前不存在 → 干净 Linux 下打包步骤必失败（须按 CI/nix/README 先手工构建工具）；Windows 分支改用**入仓预编译** `tools/sbtools_win/elftosb`（`OSLoader/CMakeLists.txt:124`）与 `tools/sysigner`（`System/CMakeLists.txt:117`），来源/版本不可核（C11/M3/M6）。✔
8. **可复现性/CI 缺口是系统性的**：`timestamp.h` 写当前 UTC 进入镜像、SB 带 `timestamp=now`+随机 padding+未播种 `rand()` 的 DEK、CI 每次覆盖被跟踪源码 `UI_build_stamp.h`（M1）；CI 仅 `push: main`、动作未钉版本、工具链下载无 SHA256、release 附 `sys_symtab.txt`（M2）。✔
9. **宿主工具面向不可信输入不设防**：`sb_read_memory` 在 `filesize>=96` 校验前解引用头、`image_size*16` 32 位可回绕、section `offset/size` 直接 `xmalloc+memcpy`、末签名 `buf[filesize-32]` 下溢（`sb.c:739-774,982-983,1011-1015,1154-1168`）；`sysigner` 的 `strcpy`/`%s`/`fread/fwrite` 全无检查（`main.c:79-80,32,36,114-135`）。✔（C9/C10）
10. **模拟器/验证链全在仓库外**：仓库无模拟器源码、无自动化冒烟、无 `flash.initial.bin` 生成规则；`edb` 仅预编译 `tools/edb.exe`（28,672 B，无源码），`tools/edb-unix` 子模块未初始化（`.gitmodules:1-3`）；本地改动登记于 `out/phase0/emugii-local-diff.patch`（基线 §10.1）→ 验证链需求列为 OP-EMU，交阶段 6/EMU 队列。✔

---

## 1. 模块职责与关键文件 / 核心函数（按域 A–F）

| 域 | 文件 | 职责 | 关键行 / 函数 |
| :-- | :-- | :-- | :-- |
| A 构建图 | `CMakeLists.txt`(23) | 工具链注入、C11/C++20、子系统顺序 | `:1,5,12-13,21-22` |
| A | `toolchain.cmake`(10) | 仅声明 `arm-none-eabi-*` 工具与 objcopy/nm/size，无 CPU/ABI/优化 | `:1-10` |
| A | `OSLoader/CMakeLists.txt`(163) | loader 目标、库集合/顺序、`rom.bin`/`OSLoader.sb`/`flash`/`edb_*` 目标 | `rom.elf`(`:62`)、link(`:78-89`)、`rom.bin`(`:115-119`)、`OSLoader.sb`(`:121-147`)、`edb_*`(`:149-163`) |
| A | `System/CMakeLists.txt`(127) | sys 目标、裁剪开关、链接、时间戳、`ExistOS.sys`+symtab+sysigner | `sys.elf`(`:50`)、link(`:52-57,79-92`)、timestamp(`:94-107`)、产物链(`:109-119`)、`edb_flash_sys`(`:121-127`) |
| B 链接脚本 | `Script/ldr_ld.script`(56) | loader 段布局（无 `MEMORY`、无 `ASSERT`、无堆终点） | `ENTRY(_init)`(`:3`)、`.init.text AT(0)`(`:7-10`)、段(`:16-34`)、`.bss`(`:39-50`)、`__HEAP_START`(`:54`) |
| B | `Script/sys_ld.script`(115) | System 段布局（vmROM 6M/0x00100000、vmRAM 200K/0x02004000） | MEMORY(`:1-5`)、`.init.text`(`:13-17`)、`.sysinfo.data`(`:19-23`)、`.ctors`(`:45-53`)、`.text/.rodata`(`:55-69`)、`.ARM.*`(`:71-80`)、`__init_data`(`:82`)、`.data AT>vmROM`(`:83-92`)、`.bss`(`:93-102`)、`.sys_stack`(`:104-108`)、`.heap`(`:109-112`) |
| C SB 链 | `Script/build_fw.bd`(35) | `.bd` 命令文件：`load inputFile > 0x0000; jump 0x0000` | options(`:1-13`)、sources(`:15-19`)、`load`(`:26`)、`jump`(`:30`) |
| C | `tools/sbtools/{elftosb.c,sb.c,dbparser.c,crc.c,crypto.cpp,misc.c}`(T2) | `elftosb` 把 `.bd`+bin 编成 SB2；`sbtoelf` 解包回环；SB1/RSRC legacy | `apply_cmd_file`(`elftosb.c:141-321`)、`sb_write_file`(`sb.c:284-514`)、`sb_read_memory`(`:739-1192`)、`db_parse_file`(`dbparser.c:541-817`) |
| D `.sys` 签名 | `tools/sys_signer/main.c`(141) | 计算 nm 符号地址弱哈希并回填第 4 字；libelf 未被调用 | `calc_sys_sym_hash`(`:27-68`)、`main`(`:75-141`)、写入点(`:129`) |
| E 环境/CI | `.github/workflows/build.yml`(109) | 固定 ARM GCC 10.3 下载、源码构建宿主工具、CMake 构建、发版/上传 | 触发(`:3-6`)、工具链(`:20-24`)、工具构建(`:34-54`)、UI stamp+configure(`:80-85`)、build(`:86-88`)、release(`:89-100`)、upload(`:101-109`) |
| E | `builder.sh`/`default.nix`/`shell.nix`(22/14/11) | nix 路径：拷贝源码→in-source `cmake .`+`make`→仅装 2 个产物 | `builder.sh:11-22`、`default.nix:7-12` |
| E | `99-hp39gii.rules`(2) | udev：USB `066f:3770` 放开 0666 并屏蔽 ModemManager | `:1` |
| E | `System/KLib/CMakeLists.txt`(142) | LVGL 头/源配置——**未被任何 `add_subdirectory` 引用（死文件）** | `System/CMakeLists.txt:18,45` 均为注释；本文件 `:142` |
| F 输入健壮性 | `tools/sbtools/{sb.c,sb1.c,elf.c,dbparser.c,misc.c,sbloader.c}`(T2) | 不可信 SB/ELF/`.bd`/键文件解析与 USB 发送 | 见 §5-C9/C10 |

---

## 2. 数据流与控制流（源码→ELF→镜像/打包→SB/sys→模拟器/EDB）

### 2.1 A/B：源码 → 两个 ELF → 两个裸镜像（✔）
- 顶层：`add_subdirectory(System)` → `add_subdirectory(OSLoader)`（`CMakeLists.txt:21-22`）；基线干净构建 100 个编译步骤（`00-baseline.md:93`）。
- OSLoader：根目录 + `LowLevelAPI/` + `boot/{core,services}/` 的 `aux_source_directory`（`OSLoader/CMakeLists.txt:35-40`）+ 子目录库 `Component3rd(tusb/dhara)/HAL/Scheduler/VmMgr`（`:57-60`）；`LowLevelAPI/llapi.c` 被根 aux 直接编译，而其库目标 `llapi`（`LowLevelAPI/CMakeLists.txt:3`）因无 `add_subdirectory(LowLevelAPI)` **永不构建**（死目标）；`quicklz` 库有定义但链接行注释（`OSLoader/VmMgr/CMakeLists.txt:4`、`OSLoader/CMakeLists.txt:84`）。
- System：`aux_source_directory` 收 core/drivers/graphics/utils/freertos(core,port,memory)/filesystem/fatfs/crush（`System/CMakeLists.txt:29-39`）+ `KLib/tjpgdec`（`:46`）+ `applications/user/khicas`（`:48`）；`KLib(lvgl)/gb/emu48/littlefs` 均注释（`:38,44-45,47`）。
- 编译/链接选项：loader 每库显式 `-mcpu=arm926ej-s -mfloat-abi=soft -Os`（`OSLoader/CMakeLists.txt:64-76`），`rom.elf` 另加 `-Wall/-DNDEBUG/-fdata-sections/-ffunction-sections/-fcommon` 等（`:97-108`），链接经 `add_link_options(-T ${CMAKE_SOURCE_DIR}/Script/ldr_ld.script -Wl,--gc-sections)`（`:6`）；System 只有 `-mtune/-mcpu/-mfloat-abi/-marm -Os -DHP39`（`System/CMakeLists.txt:67-74`），链接 `SHELL:-T${LINKER_SCRIPT} -Wl,--wrap=malloc -Wl,--wrap=free`（`:52-57`）。✔
- 裸镜像：`objcopy -I elf32-little -O binary -R .note -R .comment -S`（`OSLoader/CMakeLists.txt:115-119`；`System/CMakeLists.txt:115`）；两目标 POST_BUILD 仅打 `arm-none-eabi-size`（`:111-113`；`:109-111`）。

### 2.2 C：SB2 打包链（`rom.elf → rom.bin → elftosb → OSLoader.sb`）（✔/○）
- `.bd` 解析：`db_parse_file` 解析 `options/sources/section(0)`（`dbparser.c:541-817`）；`load inputFile > 0x0000` → `CMD_LOAD_AT`（`:744-761`），`jump 0x0000` → `CMD_JUMP_AT`（`:762-775`）；`extern(0)` 由命令行首个非选项参数解析（`elftosb.c:423-424`；`build_fw.bd:17`）。
- 指令生成：`apply_cmd_file` 计数/装载（`elftosb.c:169-321`），`CMD_LOAD_AT → SB_INST_LOAD(addr=0,size=rom.bin)`（`:299-306`）、`CMD_JUMP_AT → SB_INST_JUMP(addr=0)`（`:293-298`）。
- 布局/写出：`compute_sb_offsets` 计块（`sb.c:51-146`）→ 96B 头(6 块)+段头(1)+密钥字典(2,`-z` 时)+段 TAG/LOAD 指令/数据(16B 对齐 padding)+32B 末签名(2 块)（`sb.h:42-163`；`sb.c:318-487`）。`-z`=零密钥（`elftosb.c:388-394`；构建固定 `-z`，`OSLoader/CMakeLists.txt:124,136`）→ 数据用随机 DEK 加密、DEK 由公开零密钥包裹 ⇒ **仅混淆无机密性**（C6）。
- **`.bd` 的 `buildNumber = 0x1` 无消费者**：`apply_cmd_file` 只读取 `componentVersion/productVersion/sbMinorVersion/flags/driveTag/timestampLow/High`（`elftosb.c:147-165`），全工具无 `buildNumber` 引用（`tools/sbtools` 检索仅 `.bd` 自身）→ SB 无构建号语义（C/M 级事实）。

### 2.3 D：`.sys` 头回填（✔）
- `sys.elf → objcopy -O binary → ExistOS.sys`（`System/CMakeLists.txt:115`）→ `nm -n sys.elf > sys_symtab.txt`（`:116`）→ `tools/sysigner sys_symtab.txt ExistOS.sys`（`:117`）。
- `sysigner` 读 `sys_symtab.txt`，按行 `sscanf("%08X %c %s")` 对大写类型符号地址做 `hash ^= addr; hash ^= hash<<16`（`tools/sys_signer/main.c:27-59`），校验头部 `0xEF5AE0EF/0xFECDAFDE`（`:117-121`），把哈希写到镜像第 4 字（offset 12，`:99,129`）；固定读写 128 B（`:99,114,133`）。
- 客态读取：`_init` 前 4 字由 `.init` 段内 `.word` 提供（`System/core/init.c:31-34`），`_init` 从 `[2]/[3]` 取仿真器标志/符号哈希（`:62-63`）；`[3]` 由 sysigner 写入，`[2]` **全仓无写入点**（真机恒 0）。

### 2.4 E：产物→落盘/刷写→模拟器接口（✔/环境引用）
- 产物集合：CI 发版/上传 `build/System/ExistOS.sys`、`build/OSLoader/OSLoader.sb`、`build/System/sys_symtab.txt`（`build.yml:97-100,106-109`）；nix 仅装前两个（`builder.sh:21-22`）。
- 刷写接口（非默认 ALL 目标，需手工触发）：`edb -r -s -f OSLoader.sb 1408 b` / `edb -r -s -f ExistOS.sys 1984`（`OSLoader/CMakeLists.txt:149-153`、`System/CMakeLists.txt:121-125`；README 同页号 `README.md:120,122`）；页号与 `FLASH_LOADER_BLOCK 22`/`FLASH_SYSTEM_BLOCK 31`（`OSLoader/Config/SystemConfig.h:135-137`，22×64=1408、31×64=1984）一致。
- 模拟器/EDB：`tools/edb.exe` 无源码；`tools/edb-unix` 子模块未初始化（`.gitmodules:1-3`）；`flash.initial.bin` 在仓内**无生成规则/引用**（跟踪文本检索无命中；`README.md:282-296` 只给外置 Emulator 下载与"直接替换 `ExistOS.sys`"）；`rom.bin` 可作为 EmuGII `-bios` 载荷（基线 §7.1，仅环境引用）。

---

## 3. 镜像布局与资源（段/地址/堆三口径对照；数值基线取 `00-baseline.md` §4/§5）

### 3.1 OSLoader（无 `MEMORY` 约束，自 0x0 连续放置）
| 段/符号 | 位置/大小 | 证据 |
| :-- | :-- | :-- |
| `.init.text` | LMA 0x0000（`AT(0x0000)`），含 8 条向量、`_boot` 入口、`bootTimes` | `ldr_ld.script:7-10`；`boot_manager.c:24-51` |
| `.init.data`/`.text`/`.data`/`.rodata` | VMA=LMA 顺序连续；`.data` 在 `.rodata` **之前**（少见顺序） | `ldr_ld.script:11-34` |
| `__data_start__/__data_end__` | 仅包 `*(.data)`；**OSLoader 全目录无引用**（loader 不做 data 拷贝） | `ldr_ld.script:21-28`；`boot_manager.c:106-108` |
| `.bss` | `*(.bss .bss.* .gnu.linkonce.b.*)+COMMON`，`ALIGN(4)`，`__bss_start/__bss_end` | `ldr_ld.script:39-50` |
| `__HEAP_START` | bss 尾 + `ALIGN(4)`；**仅起点，无终点符号** | `ldr_ld.script:51-54` |
| 堆上界 `HEAP_END` | `SYS_STACK_ADDR-0x200 = 0x0007EDFC`（C 宏，非链接符号） | `SystemConfig.h:24`；`stub.c:66` |
| 模式栈（物理顶 0x80000） | ABT 0x7FFFC / UND 0x7FBFC / FIQ 0x7F9FC / IRQ 0x7F7FC / SVC 0x7F3FC / SYS 0x7EFFC | `SystemConfig.h:16-21`；`boot_manager.c:81-97` |
| `.bss` 页表 | `L2PTE_BLOCK[TOTAL_VM_SEG*1024+MPTE+1]`；基数 13×1024×4 B=**53,248 B（52 KiB）+ MPTE 表（推算）** | `mmu.c:44`；`SystemConfig.h:121` |
| 基线占用 | `rom.elf` text 90,873 / data 2,104 / bss 391,212 / dec 484,189；`rom.bin` 93,012；`OSLoader.sb` 93,248 | `00-baseline.md` §4 |

### 3.2 System（`vmROM 0x00100000/6M`、`vmRAM 0x02004000/200K`）
| 段/区域 | 地址/大小 | 证据 |
| :-- | :-- | :-- |
| `.init.text`（前 4 字 = 魔数/魔数/仿真器标志/符号哈希） | vmROM 起始 | `sys_ld.script:13-17`；`init.c:28-34` |
| `.sysinfo.data` | 顺序于 vmROM；**代码段名实为 `.sysinfo`，无匹配 → orphan 死节** | `sys_ld.script:19-23` vs `init.c:26` |
| `.text`/`.rodata`（+字库 261,696 行脚本） | vmROM；`.rodata` `ALIGN(8)`、字库前仅 `ALIGN(4)` | `sys_ld.script:55-69`；`fonts/fonts_hzk16s.ld`（3,140,352 B/261,696 行） |
| `.ARM.extab/.ARM.exidx` | vmROM（C++ 异常开启时随函数数膨胀） | `sys_ld.script:71-80` |
| `__init_data` | `.exidx` 后、`.data` LMA 前的"拷贝源标记" | `sys_ld.script:82`；`init.c:44-48` |
| `.data` | VMA `0x02004000`（vmRAM），LMA 在 vmROM | `sys_ld.script:83-92` |
| `.bss`/`.sys_stack`/`.heap` | vmRAM；栈 0x1000（4 KiB）；`.heap` 仅 `ALIGN(16); __HEAP_START=.;`（无终点） | `sys_ld.script:93-112` |
| 基线占用 | `sys.elf` text 5,265,479 / data 4,948 / bss 28,960；`ExistOS.sys` 5,274,932；vmROM 83.8%，vmRAM 静态 33,908 B（16.6%），`.heap` 起点 0x0200c2d0 | `00-baseline.md` §4/§5.1 |

### 3.3 堆三口径对照（★待验证重点）
| 口径 | 数值 | 端点 | 证据 | 判定 |
| :-- | --: | :-- | :-- | :-- |
| 链接窗口（静态段） | 200 KiB | 0x02004000–0x02035FFF | `sys_ld.script:3-4` | 只约束 `.data/.bss/.sys_stack`，不含堆 |
| BASIC_RAM_SIZE | 160 KiB | 0x02000000–0x02028000 | `SysConf.h:16-18` | 名字/用途与运行期不符（注释称 Basic HEAP ~160K） |
| 宿主压缩池 | 92 KiB→×3 = 276 KiB | 0x02000000–0x02045000 | `OSLoader/Config/SystemConfig.h:51-52` | `_sbrk` 实际以 `RAM_BASE+OnChipMemorySize` 为界（`newlib_stub.c:43,62`）→ 比链接窗口末**高 0xF000=60 KiB** |
| loader 堆 | bss 尾→0x7EDFC | 无链接符号 | `ldr_ld.script:54`；`SystemConfig.h:24` | 链接期无断言，bss 增长可静默侵占堆/模式栈 |

---

## 4. 优点（带证据）

1. **双目标职责清晰、选项显式**：loader 每库 `-mtune/-mcpu/-mfloat-abi/-Os` 且全局 `-Wall`（`OSLoader/CMakeLists.txt:64-76,97`）；System 统一 `-marm/-Os/-DHP39`（`System/CMakeLists.txt:67-74`）。
2. **loader 具备函数/数据分段与回收、kernel IPO**（`OSLoader/CMakeLists.txt:6,91,101-102`），System 侧相应开关保留为注释、便于对照（`System/CMakeLists.txt:56,70-72`）——问题在脚本未跟上（C2），而非方向错误。
3. **System 链接脚本对裸机 EABI 细节有交代**：`.ARM.extab/.exidx`、`.fini_array`、`.ctors` 与 `__ctors_start__/__ctors_end__`（`sys_ld.script:37-80`）；`_init` 手工清 BSS、拷 `.data`、跑 ctor，不依赖 libc 启动（`System/core/init.c:28-69`）。
4. **4 字启动头 + 自动哈希回填 + 符号表随产物发布**：魔数/标志/哈希布局（`init.c:31-34`），`sysigner` 自动回填（`tools/sys_signer/main.c:27-68,129`），`sys_symtab.txt` 1,658,621 B 随发版（基线 §4；`build.yml:100`）→ 崩溃日志可符号化。
5. **SB 工具链开源可重放**：`elftosb/sbtoelf/sbloader` 均从源码构建（`tools/sbtools/Makefile:23-33`），SB2 结构、块对齐、`TAG.len` 含 padding 的"坑"均有注释（`sb.c:33-49,238-242`）；`sbtoelf -l` 支持回环重打包（草稿 ○，未执行）。
6. **`.bd` 把"文件布局"与二进制解耦**（`build_fw.bd:15-34`），换镜像/改布局不必改工具。
7. **多入口齐备**：CI 源码构建工具（`build.yml:34-54`）、Windows 预编译分支（`OSLoader/CMakeLists.txt:121-131`）、nix（`default.nix:7-12`）、udev 非 root 刷机（`99-hp39gii.rules:1`）。
8. **最小体积观测入口**：两目标 POST_BUILD 都打 `size`（`OSLoader/CMakeLists.txt:111-113`；`System/CMakeLists.txt:109-111`）。
9. **工具均为宿主程序**，对固件 RAM/Flash/CPU 零占用；SB 头/段/指令布局与 BLTC 启动语义吻合（`sb.h:42-163` 与 `OSLoader/start.c:159-279` 的 16B 头跳转一致）。
10. **链接脚本对 System 使用 `MEMORY` 约束**（`sys_ld.script:1-5`），栈/堆符号显式（`:93-112`）。

---

## 5. 缺点与风险（统一编号 C/P/W/M；严重度=高/中/低；✔/○/待验证）

> 编号仅在本报告内唯一；「同源」列注明与批次 1-5 的对应关系（阶段 2 统一去重，不重复计入跨批结论）。

### 5.1 正确性 / 安全（C）

| 编号 | 严重度 | 问题与结论 | 证据（文件:行） | 标记 | 同源/备注 |
| :-- | :-- | :-- | :-- | :-- | :-- |
| C1 | **高** | **SB 打包失败不进构建门禁**：`elftosb` 调用 `sb_write_file` 不检查返回值、`main` 恒 `return 0`；`sb_write_file` 的 `SB_OPEN/WRITE/CRYPTO` 失败只返回码；CMake 目标无产物存在性/格式校验 → 可"构建成功"而 `OSLoader.sb` 缺失或半写（`fopen("wb")` 已截断） | `tools/sbtools/elftosb.c:456,460`；`sb.c:305-309,325-330,500-511`；`OSLoader/CMakeLists.txt:134-138` | ✔ | 本批独有 |
| C2 | 中 | **loader 链接脚本与分段编译口径不符**：编译开 `-ffunction-sections/-fdata-sections`，脚本只匹配精确 `.text/.data/.rodata`，`.text.*/.data.*/.rodata.*` 全成 orphan；`__data_start__/__data_end__` 仅包 `.data` 且无使用者；orphan 落点依赖 ld 启发式，`__HEAP_START` 是否与 orphan 相交未证 | `Script/ldr_ld.script:16-34,21-28,51-54`；`OSLoader/CMakeLists.txt:101-102`；`boot_manager.c:106-108` | ✔/待验证 | 草稿 A §5.1-1（修正见 §8.4-3） |
| C3 | 中 | **System 脚本 orphan + 拷贝源无断言**：`.text/.rodata` 精确匹配、KhiCAS 预编译段 `.rodata._ZN…` 成 orphan（基线 §5.1）；`__init_data`（`.data` LMA 源标记）与 `.data` LMA 的等式无 `ASSERT`，`_init` 按 dest 终点定长拷 4B 字 | `Script/sys_ld.script:55-69,82,83-92`；`System/core/init.c:44-48`；`00-baseline.md:127` | ✔/待验证 | 与批次 3 C7 同源；基线 S2 冒烟通过→当前工具链未触发 |
| C4 | **高** | **C++ 异常/RTTI 红线未落实**：`-fno-exceptions` 仅注释、全仓无 `-fno-rtti`；System 编译 5 个 C++ 文件并链 `-lstdc++`，`.ARM.extab/.exidx` 保留，`__libc_init_array` 被注释、`__cxa_atexit` 为空 → 异常/虚函数错误路径 UB | `System/CMakeLists.txt:31-32,48,71-74,79`；`System/applications/user/khicas/CMakeLists.txt:16-25`；`sys_ld.script:71-80`；`System/core/init.c:52` | ✔ | 与批次 3 C10、批次 5 §9 同源 |
| C5 | **高** | **堆三口径 + 越窗**：`_sbrk` 上界 0x02045000 比 vmRAM 窗口末 0x02036000 高 60 KiB；loader `HEAP_END` 是 C 宏，链接期无终点/无断言，bss 增长可静默侵占堆与固定模式栈 | `sys_ld.script:3-4,109-112`；`SysConf.h:16-18`；`OSLoader/Config/SystemConfig.h:24,51-52`；`newlib_stub.c:43,62`；`ldr_ld.script:39-54`；`stub.c:66` | ✔/待验证 | 与批次 3 C5 同源（本报告补链接期证据） |
| C6 | **高** | **[安全] 镜像无签名/无认证**：SB2 以全零密钥"加密"（DEK 随机但由公开零密钥包裹）→ 机密性为零；SB 仅 SHA-1/CRC/指令 checksum，可任意重打包；`.sys` 仅 32 位弱哈希；`SB_REAL_KEY` 环境变量/`-k` 明文命令行 | `OSLoader/CMakeLists.txt:124,136`；`sb.c:313,371-377,479-486,942-953`；`elftosb.c:382-412`；`sys_signer/main.c:27-68,129` | ✔/○ | 威胁模型=本地 USB 已可全片写；建议显式文档化（OP-SEC-02） |
| C7 | 中 | **启动头契约不一致**：宿主 magic 判定用 `&&`（两字都坏才拒），sysigner 用 `||`；仅坏 1 字仍 `bootAddr+=4`；头[2] 全仓无写者 → `g_system_in_emulator` 真机恒 0 | `OSLoader/start.c:216,248`；`sys_signer/main.c:117-121`；`init.c:62` | ✔ | 与批次 3 C6 同源 |
| C8 | 中 | **sysigner 健壮性/语义弱**：argv `strcpy` 无界（512B）；`sscanf %s` 无限宽（1024B 栈缓冲）；`fread/fwrite/fclose` 全未检查；固定 128B 读写；哈希只取 nm 大写符号地址，且**遇首个不可解析行即停止**（nm 含无地址/`U` 行时静默只哈希前缀）；无符号名/大小 → 易碰撞 | `tools/sys_signer/main.c:79-80,32,36,99,114-115,27-59,129-140` | ✔/待验证（nm 实输出） | 草稿 B §5.3-11；本报告补"解析提前终止" |
| C9 | 中 | **[安全] sbtools 读不可信 SB 边界缺陷**：未校验 `filesize>=sizeof(header)` 先解引用头；`image_size*16` 32 位乘可回绕绕过长度检查；section `offset/size` 不校验文件长即 `xmalloc+memcpy`；末签名 `buf[filesize-32]` 下溢；`read_section` 按 `load->len` 直接 `memdup/CRC` | `sb.c:739-774,982-983,1011-1015,1109-1116,1154-1168,564-589` | ✔ | 草稿 B §5.4-17/18 |
| C10 | 中 | **[安全] sbtools ELF/DB 解析健壮性**：`e_shstrndx` 未与 `e_shnum` 比较；`strtab` 在判空**之前**解引用；`sh_link/sh_name/st_name` 无边界；`sh_size` 可达 GB 级 `xmalloc` abort；DB 读失败不 `fclose`；数字解析溢出、语法错误 `exit(2)` | `tools/sbtools/elf.c:672-678,683-684,708,734,740,613`；`dbparser.c:551-560,206-215,68-70` | ✔ | 修正草稿 B §5.4-19/20（见 §8.4-6） |
| C11 | 中 | **宿主工具路径/保护条件错误**：非 Windows 分支用 `EXISTS tools/sbtools/`（源码目录恒真）判定，`FATAL_ERROR` 分支不可达；`tools/sysigner`、`tools/sbtools/elftosb` 被 `.gitignore` 且未入仓 → 干净 Linux 构建在打包步骤必失败 | `OSLoader/CMakeLists.txt:133-146`；`.gitignore:74,80`；`README.md:187-219` | ✔ | 新增（草稿仅提现象） |
| C12 | 中 | **链接顺序 / libc 口径**：System 把 `-lm -lc -lrdimon -lgcc -lstdc++` 放在 `tjpgd`、4 个预编译 `.libcpp`、`khicas_lib` **之前**；loader 显式 `-lc_nano` 而 gcc driver 尾部默认再补 `-lc` → 可能混链 full libc/nano；`-lrdimon` 半主机 `BKPT` 风险未证 | `System/CMakeLists.txt:79-92`；`OSLoader/CMakeLists.txt:78-89` | ✔/待验证 | 草稿 A §5.1-9 降级（driver 默认库兜底需 map 验证） |
| C13 | 低 | **`VM_RAM_SEG` 计算错**：用 `VM_ROM_BASE >> 20`（应为 `VM_RAM_BASE`）；当前仅定义、全仓无引用，故未触发 | `OSLoader/Config/SystemConfig.h:103` | ✔ | 草稿 A §5.1-8 |
| C14 | 中 | **地址/页号魔数跨层无联动**：vmRAM 0x02004000/200K、跳转前 `r13=0x02040000-0x40`、atags `(4234-1984)*2048`、machine id 0x02323000、edb 页 1408/1984、`VM_RAM_BASE` 0x02000000 分散在脚本/汇编/C/CMake/README | `sys_ld.script:3-4`；`start.c:249,265-267,271-272`；`SystemConfig.h:101,135-138`；`OSLoader/CMakeLists.txt:151`；`System/CMakeLists.txt:123`；`README.md:120,122` | ✔ | 与批次 1 衔接 |
| C15 | 低 | **`.sysinfo` 死节名**：代码 `section(".sysinfo")` vs 脚本 `*(.sysinfo.data)`；当前为 orphan，唯一消费方 `System/disable/exp_loader.c` 未编译 | `init.c:26`；`sys_ld.script:19-23`；`System/CMakeLists.txt:29-40` | ✔ | 与批次 3 C7 同源 |
| C16 | 低 | **时间戳目标写法**：`ADD_DEPENDENCIES` 被当作 `ADD_CUSTOM_TARGET` 的 COMMAND 参数（语义错误）；但次序由 `add_dependencies(sys.elf timestamp)` 保证，**不构成并行竞态**（修正草稿 A） | `System/CMakeLists.txt:101-107` | ✔ | 草稿 A §5.1-10 修正见 §8.4-4 |
| C17 | 低 | **`VM_SYS_ROM` 未在链接脚本表达**：0x03000000/4M 仅存在于宏与 mmu，sys 脚本只有 vmROM/vmRAM；用途未文档化 | `SystemConfig.h:106-109`；`sys_ld.script:1-5` | ✔ | 草稿 A §3.3 |

### 5.2 性能（P）

| 编号 | 严重度 | 问题与结论 | 证据（文件:行） | 标记 | 同源/备注 |
| :-- | :-- | :-- | :-- | :-- | :-- |
| P1 | 中 | **System 未启分段回收**：`-ffunction-sections/-fdata-sections/--gc-sections` 全部注释 → 5.27 MB `ExistOS.sys`（基线 §4）保留未用函数/数据，KhiCAS orphan 段全量入镜像；vmROM 已用 83.8% | `System/CMakeLists.txt:56,70-72`；`00-baseline.md:123` | ✔ | 与批次 5 §9 同源 |
| P2 | 中 | **libc 口径分裂**：System 全量 `-lc`+`-lrdimon`+`-lstdc++`，loader `-lc_nano` → printf/malloc 体积与启动拷贝差异未量化 | `System/CMakeLists.txt:79`；`OSLoader/CMakeLists.txt:89` | ✔/估算 | 与 C12 关联 |
| P3 | 低 | **字库以文本脚本参与链接**：`fonts_hzk16s.ld` 3,140,352 B/261,696 行经 `INCLUDE` 参与每次链接；`fonts_hzk16h.ld` 同尺寸但未被使用 | `sys_ld.script:67`；实测两文件尺寸 | ✔ | 与批次 4 字库分页联动 |
| P4 | 低 | **构建并行缺失**：CI `cmake --build build` 无 `--parallel`；nix `make` 无 `-j` → 全量串行（基线 `-j8` 约 9 s 仅参考） | `build.yml:88`；`builder.sh:20` | ✔ | — |
| P5 | 低 | **CI 冗余工具构建**：micropython 产物未被链接（`libmpy` 行已注释）仍每次缓存未命中重建；KhiCAS 缓存路径 `Libs/libcasgui.libcpp` 与实际链接的 `libkcasgui.libcpp` 不一致→缓存永不命中 | `System/CMakeLists.txt:84-85`；`build.yml:55-79,70-71` | ✔/待验证（KhiCAS 是否用 mpy） | — |

### 5.3 功耗（W）

| 编号 | 严重度 | 问题与结论 | 证据（文件:行） | 标记 | 同源/备注 |
| :-- | :-- | :-- | :-- | :-- | :-- |
| W1 | 低 | **全局 `-Os`、`-O2` 被注释**，渲染/数学热路径无差异化优化评估；功耗收益未量化 | `OSLoader/CMakeLists.txt:97-99`；`System/CMakeLists.txt:67-68` | ✔ | 与批次 2/5 交叉 |
| W2 | 低 | **无镜像尺寸预算/回归门禁**：CI 只打印 `size` 不判定，`sys` 已 5.27 MB；增长将增加启动拷贝/缺页 I/O，间接抬升功耗 | `OSLoader/CMakeLists.txt:111-113`；`System/CMakeLists.txt:109-111`；`build.yml:86-109`；基线 §4 | ✔ | — |

### 5.4 可维护性 / 可复现性（M）

| 编号 | 严重度 | 问题与结论 | 证据（文件:行） | 标记 | 同源/备注 |
| :-- | :-- | :-- | :-- | :-- | :-- |
| M1 | **高** | **产物不可复现**：`timestamp.h` 写入当前 UTC 并内嵌（`_TIMEZ_`）；SB 带 `timestamp=now`+随机 padding+未播种 `rand()` 生成的 DEK/填充；CI 直接覆盖被跟踪源码 `UI_build_stamp.h`（构建写源） | `System/CMakeLists.txt:94-107`；`init.c:26`；`sb.c:148-157,191-192,313,1199-1205`；`misc.c:42-48`；`build.yml:82-83` | ✔ | 与批次 4 M7 部分同源（版本串） |
| M2 | **高** | **CI/供应链缺口**：仅 `push: main` 触发、无 `pull_request` 门禁；`ACTIONS_ALLOW_UNSECURE_COMMANDS: true`；动作只锁大版本（`@v3`/`@latest`）；工具链下载无 SHA256/版本断言；release 附 `sys_symtab.txt`；`if: ref_name != 'main'` 分支在现有触发下不可达 | `build.yml:3-6,9,16,29,40,55,66,91,20-24,97-100,101-102` | ✔ | 本批独有 |
| M3 | 中 | **四套入口不一致**：CI（out-of-source+源码构建工具）/Windows（预编译）/nix（in-source `cmake .`、只装 2 产物、不生成 build stamp）/README（工具 cp 路径与产物名错误）；根 CMake 不构建宿主工具 | `builder.sh:19-22`；`build.yml:34-54,80-88`；`README.md:187-219`；实测 `tools/sysigner`、`tools/sbtools/elftosb` 缺失 | ✔ | 与 C11 关联 |
| M4 | 中 | **构建类型/NDEBUG 漂移**：OSLoader 在子目录内设 `CMAKE_BUILD_TYPE MinSizeRel`；顶层/System 不设；CI 不传 `-DCMAKE_BUILD_TYPE`（无 `-DNDEBUG`），基线/本地传 Release → assert/日志代码是否进镜像随入口变化 | `OSLoader/CMakeLists.txt:9`；`System/CMakeLists.txt:67-74`；`build.yml:85`；`00-baseline.md:86-90` | ✔ | — |
| M5 | 中 | **死目标/死配置**：`edb_flash_*`/`mscmode`/`reboot` 引用不存在的 `tools/edb`（仓库仅有 `edb.exe`）；README 的 `sb_flash` 目标不存在（实际为 `flash`）；`quicklz`/`llapi` 库定义未链接；`System/KLib/CMakeLists.txt`(142 行) 死文件；`ExternalProject` 未使用 | `OSLoader/CMakeLists.txt:127-163`；`System/CMakeLists.txt:121-127`；`README.md:261-262`；`VmMgr/CMakeLists.txt:4`；`LowLevelAPI/CMakeLists.txt:3`；`CMakeLists.txt:3`；`System/CMakeLists.txt:45` | ✔ | — |
| M6 | 中 | **预编译二进制入仓不可核**：`tools/edb.exe` 28,672 B、`tools/sysigner.exe` 134,481 B、`tools/sbtools_win/elftosb.exe` 1,608,704 B、`sb_loader.exe` 8,658,944 B；Windows 构建直接调用；无哈希/版本来源记录；与源码版行为差异未知（V2） | `OSLoader/CMakeLists.txt:124,129`；`System/CMakeLists.txt:117`；实测文件尺寸 | ✔ | — |
| M7 | 中 | **文档与 CMake 脱节**：README 推荐 Windows 用 Ninja，但 `INCLUDE "../../fonts/…"` 在 Ninja 下解析失败（基线 §3.2）；README `cp sb_loader`（Makefile 实际产物 `sbloader`）、`cp build/sys_signer`（实际 `build/sysigner`） | `README.md:171,192,219,234`；`00-baseline.md:67-73`；`tools/sbtools/Makefile:10,29` | ✔ | — |
| M8 | 低 | **编码/换行混杂**：本批 T1 23 文件全 CRLF；`Script/build_fw.bd:17` 含 UTF-8 中文注释，而第一方其余多为 GBK（如 khicas CMake）→ 编辑/审查易破坏 | 草稿 A §5.3-8（字节级检查，○）；`build_fw.bd:17` | ○ | 与 `00-baseline.md:239` 一致 |
| M9 | 低 | **工具代码质量**：`crc.c` 22 处 9 位十六进制字面量（依赖隐式截断）；`crypto_cbc` 自引用宏；libelf ~5.9k 行被编译但 `main.c` 无 `elf_*` 调用（静态库成员未引用，**不会进入最终二进制**）；printf 格式 `%d/%ld/%u` 混用 | `crc.c:32-36,41-46`；`elftosb.c:45-49`；`sys_signer/CMakeLists.txt:17,24-26`；`main.c:21`；`sb.c:775,813,852-854,494-495` | ✔/○ | 修正草稿 B"编译链接"表述 |
| M10 | 低 | **sbtools 构建面/make 目标**：`Makefile` 恒构建 5 个二进制（含未用的 `elftosb1/rsrctool`）；宿主编译器/依赖版本未固定（PATH `gcc/g++` + `pkg-config libusb/crypto++`）；CI 只 `apt-get install` 不锁版本 | `tools/sbtools/Makefile:2-12`；`build.yml:25-28` | ✔ | — |

**统计**：C 17（高 4 / 中 9 / 低 4）、P 5（中 2 / 低 3）、W 2（低 2）、M 10（高 2 / 中 5 / 低 3）；**高严重度合计 6**（C1、C4、C5、C6、M1、M2），其中 C4/C5 与批次 3 同源（构建链侧证据）、C6 属安全面。

---

## 6. 疑点与待验证项（需构建/`.map`/实测闭环）

| 编号 | 疑点 | 验证方法 |
| :-- | :-- | :-- |
| V1 | **orphan 落点**：loader `.text.*/.data.*/.rodata.*`、System `.rodata.str1.1`/KhiCAS `.rodata._ZN…` 的实际归属；`__init_data == LOADADDR(.data)`？`_init`/向量表是否在 0x0/`0x00100000`？`__HEAP_START` 是否与 orphan 相交？ | `-Wl,-Map=build/<t>.map` 生成 map；脚本断言；`readelf -S/-l` 对照 |
| V2 | **SB 体积自洽**：按源码推算 93,232 B vs 基线 `OSLoader.sb` 93,248 B（差 16 B）——预编译 `elftosb.exe` 与源码版对齐/签名块规则差异？ | 源码版与预编译版各打同一 `rom.bin`，逐字节 diff/`sbtoelf` dump |
| V3 | **头[2]（仿真器标志）写入者**：构建链无写点；是否模拟器加载 `ExistOS.sys` 时 patch？ | dump 真机/模拟器内 `_init` 前 16B；检索 EmuGII/旧模拟器加载逻辑（仓外） |
| V4 | **nm 输出对符号哈希的影响**：`sys_symtab.txt` 是否含无地址行/`U` 行？`calc_sys_sym_hash` 是否只哈希了前缀？ | 用本次 `sys_symtab.txt` 跑改动版 sysigner（打印命中行数）或 awk 统计可解析行 |
| V5 | **libc/半主机**：`-lrdimon` 是否引入 `BKPT 0xAB`；`-lc` 与 `-lc_nano` 是否混链；System 链接顺序是否实际未解析符号 | `readelf -s` 查 `_write/_sbrk/__cxa_throw`；objdump 查 BKPT；map 查 libc 成员来源 |
| V6 | **nix/本地 in-source 路径**：`INCLUDE "../../fonts/fonts_hzk16s.ld"` 在 in-source（CWD=repo/System）是否失败；相对 `CMAKE_TOOLCHAIN_FILE`（`CMakeLists.txt:5`）如何解析 | 按 `builder.sh` 复跑 nix/in-source；或 `cmake .` 实验（需工具链与写权限，本批未做） |
| V7 | **构建类型/NDEBUG 影响**：CI 不传 `-DCMAKE_BUILD_TYPE` 时 assert/`vAssertCalled`/FreeRTOS 钩子是否进镜像、体积差多少 | 两种 configure 各构建一次，`nm`/size 对照 |
| V8 | **`flash.initial.bin` 生成链**：是否由 `edb`/Updater 独占生成，与 `SystemConfig.h:130-141` 的块/页布局（含 FTL 4096 扇区）是否一致 | 只读研究 edb/Updater（仓外）；比对 fixture 的 FTL 头部；本批不执行 |
| V9 | **全链路联合验证**：EmuGII `flash.initial.bin` 内 System/FTL 注入方法与本次 `rom.bin`+`ExistOS.sys` 联合启动 | EMU-01（阶段 6/EMU 队列）：flash 注入或 host 文件桥 + 超时冒烟 |
| V10 | **CRC/SB1/RSRC**：`crc()` 无最终异或是否匹配设备 ROM；`sbtoelf -l` 回环是否保真；SB1/RSRC legacy 目标是否产线使用 | 与设备 ROM bootloader 行为对照（数据手册/实测）；`sbtoelf` 回环 diff；检索产线文档 |

---

## 7. 初步优化候选（OP-BLD / OP-SEC / OP-EMU；仅候选，阶段 2 统一编号与排序）

### 7.1 构建/链接/CI（OP-BLD）

| 编号 | 候选 | 理由 / 证据 | 预期类型 | 优先级 |
| :-- | :-- | :-- | :-- | :-- |
| OP-BLD-01 | 链接脚本加固：两脚本补 `.text.*/.rodata.*/.data.*/.bss.*`(+COMMON)；`ASSERT(__init_data == LOADADDR(.data))`；loader 加 `MEMORY`+`ASSERT(__bss_end <= HEAP_END)`；`.sysinfo` 统一/删除；`__HEAP_START` 至少 16B 对齐；`-Wl,-Map` 纳入产物 | C2/C3/C5/C15；`ldr_ld.script:16-54`、`sys_ld.script:55-112` | 正确性 | **高** |
| OP-BLD-02 | 落实 C++ 红线：System/khicas 增 `-fno-exceptions -fno-rtti`（先确认无 throw/typeid），按需减 `-lstdc++`/`.ARM.exidx` 预算 | C4；`System/CMakeLists.txt:73,79`、`khicas/CMakeLists.txt:16-25` | 正确性/ROM | **高** |
| OP-BLD-03 | System 编译/链接统一：`-ffunction-sections -fdata-sections`+`--gc-sections`、`-Wall -Wextra`、`-fno-common`；评估 `--specs=nano.specs`/去 `-lrdimon`；静态库置于 libc 之前或 `--start-group` | P1/P2/C12 | ROM/启动 | 中 |
| OP-BLD-04 | 构建门禁：CI 增 `pull_request`、`--parallel`、工具链 `--version` 断言+SHA256、`.map`/尺寸预算断言（vmROM≤6M 留白、vmRAM 静态≤200K）、SB/`.sys` 产物存在+`STMP`+段数校验 | C1/C3/M2；基线 §4/§5 | 可复现/质量 | **高** |
| OP-BLD-05 | 工具链/构建类型固定：顶层统一 `CMAKE_BUILD_TYPE` 或显式 NDEBUG 策略；`toolchain.cmake` 带版本校验；nix 钉 gcc-arm-embedded 版本；根 CMake 增加宿主工具构建/预检 | C11/M3/M4 | 可复现 | 中 |
| OP-BLD-06 | 产物可复现：`timestamp.h` 支持 `SOURCE_DATE_EPOCH`；CI 不再覆盖源内 `UI_build_stamp.h`（改到 build 目录生成）；`.bd` 增加 `timestampLow/High` 由环境生成；`generate_random_data` 支持固定种子；发布物记录 SHA256 | M1；`sb.c:148-157,43-47,191-192,313` | 可复现 | 中 |
| OP-BLD-07 | 清理死目标/死文件：删除或修复 `edb_*`/`mscmode`/`reboot`；删 `System/KLib/CMakeLists.txt`、`llapi`/`quicklz` 库定义、未用 `ExternalProject`；README 修正 `sb_flash`→`flash`、`sbloader` 命名与 cp 路径 | M5/M7 | 维护性 | 低 |
| OP-BLD-08 | 字库改二进制对象：`objcopy -I binary -O elf32-littlearm`/`.incbin` 替代 3.14 MB 文本脚本，`fonts_hzk_start` 前 `ALIGN(1024)`；删除未用 `fonts_hzk16h.ld` | P3；`sys_ld.script:61-69` | 构建速度/缺页 | 低 |

### 7.2 SB/签名/输入健壮性（OP-SEC）

| 编号 | 候选 | 理由 / 证据 | 预期类型 | 优先级 |
| :-- | :-- | :-- | :-- | :-- |
| OP-SEC-01 | `elftosb` 检查 `sb_write_file` 返回值并 `return err`；CMake 后置产物校验（存在/大小/`STMP`/段数，可选 `sbtoelf` 回环自检） | C1 | 发布完整性 | **高** |
| OP-SEC-02 | 完整性策略显式化：若需防篡改则为 `.sys`/SB 引入签名或密钥化 MAC（当前零密钥公开）；若接受"物理可刷"威胁模型，则文档化为限制并重命名 `sysigner`→`sys_symtab_patch` | C6；`OSLoader/CMakeLists.txt:124,136` | 安全 | **高** |
| OP-SEC-03 | `sysigner` 加固：路径 `snprintf`+长度检查、`sscanf %1023s` 限宽、校验 `fread/fwrite/fclose` 与文件长度≥128、失败非零退出、哈希纳入符号名（FNV-1a/CRC）并输出供门禁比对；删除或启用 libelf | C8；`main.c:27-68,79-80,114-135` | 工具健壮性 | 中 |
| OP-SEC-04 | sbtools 不可信输入加固：`sb_read_memory` 先判 `filesize>=sizeof(header)`、`image_size*16` 用 64 位、section `offset/size` 与文件长比对、末签名偏移下界；`read_section` 对 `load->len` 做剩余长度校验；`sb1_read_memory` 下溢；ELF `e_shstrndx/sh_link/sh_name` 边界；DB `fclose`/溢出 | C9/C10；`sb.c:739-774,982-983,1154-1168` | 宿主安全 | 中 |
| OP-SEC-05 | 密钥/随机收敛：`SB_REAL_KEY`/`-k` 仅调试路径、构建禁用；`srand`/确定性种子选项；SB1/RSRC legacy 目标标注"不参与构建" | C6/M10 | 可审计性 | 低 |

### 7.3 模拟器/验证链（OP-EMU，**仅候选；阶段 6/EMU 队列**，与 `TASKS.md` 的 EMU-01..04 现状区分）

| 编号 | 候选 | 理由 / 证据 | 预期类型 | 优先级 |
| :-- | :-- | :-- | :-- | :-- |
| OP-EMU-01 | **全链路可复现冒烟**：解决 EmuGII `flash.initial.bin` 的 System/FTL 注入（或等价 host 文件桥），使本次 loader+sys 在同一模拟器联合验证（对应 TASKS EMU-01） | 仓内无模拟器源码/无 `flash.initial` 生成链；`tools/edb.exe` 无源码；`README.md:282-296` 仅外置下载 | 验证链 | **高** |
| OP-EMU-02 | 统一验证脚本：构建→超时冒烟→关键日志断言→机器可读 JSON，并挂 CI/nightly；当前 CI 仅构建/发版（`build.yml:80-109`） | M2 | 验证链 | 中 |
| OP-EMU-03 | 产物接口契约文档化：`rom.bin` 平坦镜像（`AT(0)`）与 SB `load/jump 0`、`.sys` 16B 头/魔数/标志/哈希、edb 页 1408/1984 与块号映射，提供机器可读 manifest | C7/C9/C14；`build_fw.bd:26,30`、`sys_ld.script:13-34` | 验证链/维护性 | 中 |
| OP-EMU-04 | 模拟器观测点对齐：EmuGII `EMU-PROFILE` 与 guest 计数（缺页/ZRAM/堆）对齐；记录外部模拟器版本（EmuGII master@c1d2400 + 本地 diff，基线 §7.1/§10.1）与产物 SHA256 | `00-baseline.md` §7/§10.1（环境引用） | A/B 可度量 | 低 |

---

## 8. 覆盖与证据

### 8.1 T1 逐行精读（23/23，6,629 行；实测复核）
| 分组 | 文件（行数） | 小计 |
| :-- | :-- | --: |
| `tools/sys_signer`（12） | `main.c` 141、`CMakeLists.txt` 27、`builder.sh` 9、`default.nix` 11、`libelf/CMakeLists.txt` 6、`libelf/elf.c` 540、`libelf/elf.h` **4,100**、`libelf/elf_user.h` 524、`libelf/elf32.c` 138、`libelf/elf32.h` 226、`libelf/elf64.c` 142、`libelf/elf64.h` 226 | 6,090 |
| 根构建/环境（8） | `.github/workflows/build.yml` 109、`99-hp39gii.rules` 2、`builder.sh` 22、`CMakeLists.txt` 23、`default.nix` 14、`shell.nix` 11、`System/KLib/CMakeLists.txt` 142、`toolchain.cmake` 10 | 333 |
| 链接脚本/打包（3） | `Script/build_fw.bd` 35、`Script/ldr_ld.script` 56、`Script/sys_ld.script` 115 | 206 |
| **合计** | **23 文件** | **6,629** |

### 8.2 T2 结构化精读（25/25，8,455 行；实测）
- `tools/sbtools`：`elftosb.c` 461、`elftosb1.c` 606、`sb.c` 1,376、`sb1.c` 728、`sb.h` 261、`sb1.h` 167、`dbparser.c` 999、`dbparser.h` 135、`elf.c` 871、`elf.h` 121、`crypto.cpp` 149、`crypto.h` 105、`crc.c` 83、`xorcrypt.c` 199、`misc.c` 347、`misc.h` 84、`sbloader.c` 645、`sbtoelf.c` 473、`rsrc.c` 256、`rsrc.h` 94、`rsrctool.c` 202、`Makefile` 39、`README` 32、`builder.sh` 9、`default.nix` 13。
- **计数口径**：上述 25 文件合计 **8,455 行**（逐文件实测，与 `coverage.md` §5 批次 6 一致）。`coverage.md` §3 行 26/8,475 含 `OSLoader/Component3rd/CMakeLists.txt`（20 行）——该文件按批次 2 报告修正归入批次 2，本批 `Other-T2` 行为空；`TASKS.md:73` 的 26/8,475 为未同步旧值（建议阶段 2 回填时统一）。

### 8.3 合并者抽检记录（≥15 条关键行号，均本次直接核对）
1. `CMakeLists.txt:5`（相对 `CMAKE_TOOLCHAIN_FILE`）、`:21-22`（子系统顺序）✔；2. `builder.sh:19-22`（in-source `cmake .`、`make`、只装 2 产物）✔；3. `toolchain.cmake:1-10`（仅声明工具，无 CPU/优化）✔；4. `default.nix:7-12`/`shell.nix:4-10`（nixpkgs 未钉版本）✔；5. `.github/workflows/build.yml:3-6,9,16,20-24,29-54,66-79,80-88,89-109` ✔；6. `Script/build_fw.bd:1-13,15-19,26,30` ✔；7. `Script/ldr_ld.script:3,7-10,11-14,16-18,21-28,31-34,39-50,51-54` ✔；8. `Script/sys_ld.script:1-5,13-23,37-53,55-69,71-80,82,83-92,93-102,104-112` ✔；9. `OSLoader/CMakeLists.txt:6,8-9,35-40,57-60,62,64-76,78-89,91,97-108,111-119,121-147,149-163` ✔；10. `System/CMakeLists.txt:29-42,46,48,50,52-57,67-74,79-92,94-107,109-119,121-127` ✔；11. `OSLoader/Config/SystemConfig.h:7,16-24,31,42,49-52,88-92,96-109,121,135-141` ✔；12. `System/third_party/freertos/include/SysConf.h:16-18,45` ✔；13. `System/core/init.c:20-34,36-69` ✔；14. `OSLoader/boot/core/boot_manager.c:24-51,70-114` ✔；15. `OSLoader/start.c:159-163,216,247-279` ✔；16. `System/utils/newlib_stub.c:24,34-75`、`OSLoader/stub.c:56-79` ✔；17. `tools/sys_signer/main.c:27-68,75-141`、`CMakeLists.txt:7,17,21,24-26`、`builder.sh:5-9`、`default.nix:7-10`、`libelf/CMakeLists.txt:4-6`、`libelf/elf.c:519-540` ✔；18. `tools/sbtools/sb.h:42-163`、`elftosb.c:45-49,112-117,141-321,456-460`、`sb.c:51-163,148-157,171-210,284-514,739-774,982-983,1011-1015,1109-1116,1154-1188`、`dbparser.c:551-560,694,744-775,800-808`、`crc.c:25-83`、`misc.c:42-48`、`sbloader.c:608,614-622`、`elf.c:636-784`、`Makefile:2-12,20-33`、`default.nix:7-12`、`builder.sh:5-9`、`.gitignore:73-80` ✔；19. `README.md:96-107,114-123,143-154,187-241,261-280,282-296`（文档-构建脱节/模拟器外置）✔；20. 实测文件尺寸（`edb.exe` 28,672 B、`sysigner.exe` 134,481 B、`sbtools_win/*.exe`、`fonts/*.ld` 3,140,352 B）与跟踪状态（`git ls-files`：`.bak`/`System/disable/`/预编译件）✔。

- 未重读（`○`）：`sb1.c/sb1.h/xorcrypt.c/rsrc.c/rsrctool.c/elftosb1.c/crypto.cpp/crypto.h` 的细节行号、`sbtoelf.c` 回环路径、`libelf` 除 `elf.c:519-540` 外其余文件逐行、`System/KLib/CMakeLists.txt` 中间行。

### 8.4 对草稿的关键修正/校准（均经本次源码核对）
1. **T1 计数**：草稿 B 报 `sys_signer` 12/6,057（`libelf/elf.h`=4,067 行）；实测 `elf.h` **4,100 行**、该组 **6,090 行**、T1 合计 **6,629**，与 `coverage.md` 一致（非"统计口径差"，是草稿少计 33 行）。
2. **`System` 链接脚本通配**：草稿 A 称"System 脚本缺通配"不准确——`sys_ld.script:87` 已含 `*(.data .data.*)` 与 `.gnu.linkonce.d.*`；**缺通配的是 `.text`(`:58`) 与 `.rodata`(`:65`)**。
3. **loader `__data_start__/__data_end__` 语义**：脚本 `ldr_ld.script:21-28` 只包 `.data` 且**OSLoader 全目录无消费者**；loader 启动仅清 BSS（`boot_manager.c:106-108`），不存在"数据拷贝不完整"问题——风险应聚焦 orphan 布局与 `__HEAP_START` 相交（C2），草稿 A §5.1-1 的表述已改写。
4. **时间戳目标**：`ADD_DEPENDENCIES` 误用属实，但构建次序由 `add_dependencies(sys.elf timestamp)`（`System/CMakeLists.txt:107`）保证，草稿 A "并行构建窗口"不成立；降级为低（C16）。
5. **链接顺序风险**：gcc driver 默认在命令尾部补 `-lc/-lgcc`，草稿 A"后置库未定义符号可能无法解析"应降为**待验证**（C12），实测需 `.map`/`readelf`。
6. **sbtools ELF 泄漏**：草稿 B 称段循环 `elf.c:762-768` 泄漏 `strtab/shdr`；实际 `:759-760` 已先释放，**无泄漏**；真正缺陷是 `:683` 在 `strtab==NULL` 判断（`:684`）之前解引用 + `:678` 未校验 `e_shstrndx`（C10）。
7. **libelf 链接**：草稿 B 称"编译链接 5.9k 行 libelf"；libelf 为静态库、`main.c` 无 `elf_*` 调用 → 成员不被拉入，**不进最终二进制**（仅编译开销 + 潜伏死代码），已改口径（M9）。
8. **`buildNumber` 无消费者**：`.bd` 的 `buildNumber`（`build_fw.bd:5`）在 `elftosb` 选项处理中无读取（`elftosb.c:147-165`）→ SB 无构建号语义（新增事实，草稿仅称"恒 1"）。
9. **README/CMake 脱节**（新增）：`sb_flash` 目标不存在（实际 `flash`，`OSLoader/CMakeLists.txt:128,139` vs `README.md:261-262`）；`cp sb_loader`（`Makefile:10,29` 实际 `sbloader`）、`cp build/sys_signer`（实际 `build/sysigner`）。
10. **`.gitignore` 忽略的是 Unix 无扩展名工具**（`:74,80`），Windows 预编译 `.exe` 却被跟踪 → 两平台工具来源分叉（C11/M6）。

### 8.5 边界与未做
- 未构建/未运行 simulated：所有 `.map`、SB 字节、CRC、`nm` 实输出、半主机符号类结论均标「待验证」。
- 模拟器：仓库内无源码；EmuGII 属外置仓库（基线 §7.1/§10.1），本报告只评估**仓库内**构建/验证脚本与产物接口。
- `Libs/`（含预编译 `.libcpp`）、`System/KLib/`、`build/`、`out/`、`.git/` 按黑名单不检索、不引用。
- `System/KLib/CMakeLists.txt` 中间 100 余行按"死文件"定性，未逐行核对（不影响结论）。

---

## 9. 与基线及批次 1-5 的衔接、阶段 2 构建门禁建议

| 衔接对象 | 本报告补上的证据 | 阶段 2 构建门禁建议 |
| :-- | :-- | :-- |
| **基线**（`00-baseline.md` §3.2/§4/§5） | 产物字节/`size`/vmROM 83.8%、Ninja 生成器失败、9 s/-j8 基线 | 门禁以基线 §4 为尺寸上限起点，每次 A/B 输出 `size`+`.map`+产物 SHA256 |
| **批次 1（`ldr_ld.script`/启动）** | loader 段布局、`AT(0)`、`__HEAP_START`、模式栈宏（`SystemConfig.h:16-24`）与 `_boot` 关系 | 链接期 `ASSERT`：`_init`@0x0、`__bss_end <= HEAP_END`、`__HEAP_START` 不与 orphan 相交；`rom.bin` 前 16B 校验 |
| **批次 1/2（`start.c` magic、SB 加载）** | SB `load/jump 0`、`.sys` 16B 头、`bootAddr+=4`、atags/机器号（`start.c:216,248-279`） | 构建后校验：`OSLoader.sb` 的 LOAD addr=0/JUMP=0；`ExistOS.sys` 前 16B 魔数对 + 第 4 字 hash≠0；edb 页号与块号一致性断言 |
| **批次 3（`sys_ld.script`/C++ 标志/堆三口径）** | `sys_ld.script` 全文、`-fno-exceptions` 注释、`_sbrk` 越窗 60 KiB、`.ARM.exidx` 布局 | `ASSERT(__init_data == LOADADDR(.data))`；`.ARM.extab/.exidx` 尺寸预算；`-DNDEBUG` 策略固定；`_sbrk` 上限与链接窗口一致性检查 |
| **批次 4（`UI_build_stamp.h`/时间戳）** | 源码版本串 vs CI 覆盖 vs `.bd productVersion` 三脱钩；`timestamp.h` 生成链 | 版本串单一来源（`.bd productVersion`→生成 `UI_build_stamp.h`）；`SOURCE_DATE_EPOCH` 可复现构建 |
| **批次 5（`--gc-sections` 注释）** | `System/CMakeLists.txt:56` 注释行、System 无分段/无回收对 5.27 MB 镜像的贡献 | 打开回收后做 `size`/`.map` 对照，确认 tjpgdec/预编译库段保留、无功能回退 |

**阶段 2 建议的 5 条最小门禁**（按投入排序）：
1. **map 断言门禁**：构建必产 `.map`，脚本断言 `_init`/`__init_data`/`__bss_end`/`__HEAP_START` 四条不变量（OP-BLD-01）。
2. **产物存在性/格式门禁**：`OSLoader.sb`、`ExistOS.sys` 存在且头部 `STMP`/魔数/段数/非零 hash（OP-SEC-01）。
3. **选项门禁**：`-fno-exceptions -fno-rtti` 生效性检查（编译命令含 `-dM -E` 或 `-###` 抓取；OP-BLD-02）。
4. **可复现门禁**：`SOURCE_DATE_EPOCH` 两次构建产物 SHA256 一致（OP-BLD-06）。
5. **PR 门禁**：`pull_request` 触发 + `--parallel` + 工具链版本断言（OP-BLD-04）。

---

**状态**：批次 6 T1 **23/23**、T2 **25/25** 覆盖 **100%**；本批合并 2 份草稿并修正 10 处（§8.4）；阶段 1 全部 6 批 T1/T2 覆盖闭合（待批次 5/6 看板回填后进入阶段门）。
