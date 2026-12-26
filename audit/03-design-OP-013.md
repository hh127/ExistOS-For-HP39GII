# OP-013：vmMgr_checkAddressValid() 取消 <512 KiB 白名单并按 perm 校验

| 项 | 值 |
| --- | --- |
| 分支 | opt/op-013-addr-validate（基线 3e197bc） |
| 代码 commit | e5ad9d2dc0e65cb4b95845d8252ffe4d8153f1e3（op013: reject loader-RAM pointers in vmMgr_checkAddressValid） |
| 文档 commit | 本文件所在提交 |
| 风险级别 | 中：所有带 guest 指针的慢速 SWI 入口行为变化，需全量回归 |
| 证据目录 | out/op013/（仓外，不提交） |

## 1. 动机（问题定义）

### 1.1 缺陷：白名单在 perm 判断之前无条件放行 loader 私有 RAM

3e197bc:OSLoader/VmMgr/vmMgr.c:695-700 原文：

    bool inline __attribute__((target("thumb"))) vmMgr_checkAddressValid(uint32_t address, uint32_t perm) {
        if (address < MEMORY_SIZE) {
            return true;
        }

- MEMORY_SIZE = LDR_RAM_SIZE（OSLoader/Config/SystemConfig.h:11），值为 512 KiB = 0x00080000（include/MemLayout.h:42-43）。
- 该窗口是 loader 私有片上 SRAM：系统栈顶 LDR_SYS_STACK_ADDR = 0x0007EFFC（include/MemLayout.h:47）、TLSF 堆上界 LDR_HEAP_END = 0x0007EDFC（include/MemLayout.h:50），运行期还有 VM 页池与 TCB。guest 可见地址从 VM_ROM_BASE = 0x00100000（SystemConfig.h:99）与 VM_RAM_BASE = 0x02000000（SystemConfig.h:104）开始，永不为 < 0x80000。
- 关键在顺序：这条 return true 在任何 perm/映射表判断之前，因此 PERM_W 同样被放行——越权写也成立。
- 本构建 VMRAM_USE_FTL = 1（SystemConfig.h:33），函数里 VMRAM_USE_FTL == 0 的分支不参与编译；FTL 分区映射在 VM_RAM_BASE（vmMgr.c:1255），与白名单窗口无关。

### 1.2 受影响入口（llapi.c 全部 checkAddressValid 调用点，base 3e197bc 实测）

| llapi.c 行 | SWI | guest 指针用途 | 旧 gate 行为 |
| --- | --- | --- | --- |
| 401 | LL_SWI_RESTORE_CONTEXT | 17 字（68 B）读入 SVC 上下文 | <512 KiB 放行 |
| 418-420 | LL_SWI_SET_CONTEXT | 17 字读入 SVC 上下文（OP-014 已加 llapi_guest_words_ok 前置检查） | 前置检查已拦；底层白名单同样放行 |
| 440 | LL_SWI_WRITE_STRING1 | 至多 400 B 字符串读到串口 | <512 KiB 放行（可读 loader RAM） |
| 456 | LL_SWI_WRITE_STRING2 | para1 字节字符串读到串口 | <512 KiB 放行 |
| 511 | LL_SWI_DISPLAY_FLUSH | para0 缓冲首字节 + currentCall.sp 读 | <512 KiB 放行 |
| 525-534 | LL_SWI_DISPLAY_FLUSH | 像素缓冲 need 字节（<= 33 KiB，:544）+ 末字节 checkAddressValid | OP-014 已加 llapi_guest_buf_ok 前置检查；末字节仍走白名单 |
| 576-578 | LL_SWI_CLKCTL_GET_DIV | 向 para0/+4/+8 写 3 个 32 位字 | <512 KiB 放行（任意 12 B 写） |
| 619-620 | LL_SWI_FLASH_PAGE_READ | 源缓冲 (para1+1)*2048 B 读 | <512 KiB 放行 |
| 650-651 | LL_SWI_FLASH_PAGE_WRITE | 源缓冲 (para1+1)*2048 B 读 | <512 KiB 放行 |
| 746-749 | LL_SWI_MEM_PHY_INFO | 两个 4 B out 指针写（OP-014 已加 llapi_guest_words_ok） | 前置检查已拦；底层白名单同样放行 |

### 1.3 后果（读/写两类）

- 读/泄露：WRITE_STRING1（<=400 B）、WRITE_STRING2（para1 B）把 loader RAM 内容 putchar/CDC 到串口（llapi.c:441-448、457-464）；DISPLAY_FLUSH 把 <=33 KiB loader RAM 当像素显示到面板（llapi.c:516、529-544）；FLASH_PAGE_* 把 loader RAM 当 flash 页缓冲（llapi.c:619-620、650-651）。
- 读入特权上下文：RESTORE_CONTEXT 从 para0 读 68 B 直接 vm_load_context(from_addr, false)（llapi.c:393-406）——guest 可让 loader 用自己的 RAM 当寄存器帧；与 12 B 写原语组合可形成控制流劫持链（写入目标 PC/SP 后 RESTORE_CONTEXT）。
- 写/破坏：CLKCTL_GET_DIV 通过 portGetCoreFreqDIV() 向 para0/+4/+8 写 3 个 32 位字（OSLoader/drivers/stmp_clkctrl.c:146-151 写 *CPU_DIV/*CPU_Frac/*HCLK_DIV）→ 12 B 任意写进页池/TLSF/TCB/异常栈；MEM_PHY_INFO 两个 out 指针各写 1 字（llapi.c:746-757）。
- 说明：OP-014 已给 SET_CONTEXT / DISPLAY_FLUSH / MEM_PHY_INFO 增加 llapi_*_ok(..., MEMORY_SIZE) 前置检查。本项修的是这些 gate 底下的公共白名单，以及 OP-014 未覆盖的 RESTORE_CONTEXT / WRITE_STRING* / CLKCTL / FLASH_PAGE_*。

### 1.4 合法地址语义（必须保持）

- guest 合法指针一定落在映射表窗口内：VROM 0x00100000-0x005FFFFF PERM_R、VRAM 0x02000000-0x022FFFFF PERM_R|PERM_W（vmMgr.c:1252、1255 注册；vmMgr.c:70-87 mapList_findVirtAddrInWhichMap 查表）。
- guest 启动早期即调用 ll_mem_phy_info、任务切换路径走 SET_CONTEXT/RESTORE_CONTEXT、UI 走 DISPLAY_FLUSH，这些合法调用传入的地址全部在上述窗口内，永不为 0x00000000-0x0007FFFF。
- 结论：把「<512 KiB 一律 true」换成「<512 KiB 一律 false」，对合法调用者等价（guest 原本就拿不到该窗口的地址）。

## 2. 修复（2 文件 +21/−4）

### 2.1 新增谓词（OSLoader/LowLevelAPI/llapi_validate.h:33-39）

    /* True when addr is outside the loader's private RAM window [0, min_addr): ... */
    static inline bool llapi_guest_addr_ok(uint32_t addr, uint32_t min_addr) {
        return addr >= min_addr;
    }

同时把文件头注释从「OP-014 三处慢速 SWI」扩为「OP-014 三处慢速 SWI 与 vmMgr_checkAddressValid()（OP-013）共用」。该头是 OP-014 引入的 header-only 纯谓词，无全局状态、无依赖。

### 2.2 vmMgr.c（:14、:696-708）

    #include "llapi_validate.h"
    ...
    bool inline __attribute__((target("thumb"))) vmMgr_checkAddressValid(uint32_t address, uint32_t perm) {
        /* OP-013: [0, MEMORY_SIZE) is the loader's private on-chip SRAM ... */
        if (!llapi_guest_addr_ok(address, MEMORY_SIZE)) {
            return false;
        }
        #if (VMRAM_USE_FTL == 0)
        ...（原样保留）
        MapList_t *ret = mapList_findVirtAddrInWhichMap(address);
        if (ret) { if (ret->perm & perm) { return true; } }
        return false;

映射表 + perm 判断原样保留：合法 guest 地址仍按 VROM/VRAM 的 perm 生效。

### 2.3 明确不做（最小改动边界）

- 保留 VMRAM_USE_FTL == 0 分支：本构建不可达，且其窗口指向 guest RAM（0x02000000）而非 loader RAM；
- LL_SWI_GET_CONTEXT（llapi.c:377-388）仍无校验，见 5.1；
- 不重构 LLAPI_Task_thumb_entry() 的 switch，不改 SWI 编号/ABI/返回值，不加日志、不加全局数据。

## 3. 证据

### 3.1 clean SDE 构建 A/B（SOURCE_DATE_EPOCH=1700000000，两棵全新 build/)

| 项 | 基线 3e197bc | 本项 e5ad9d2 | 变化 |
| --- | --- | --- | --- |
| 构建结果 | 0 error / 9 warning | **0 error / 9 warning** | 无新增 warning |
| warning 分布 | 9x ISO C++17 does not allow 'register' storage class specifier [-Wregister] | 同左 | 0 |
| build/System/ExistOS.sys | 4,658,568 B | 4,658,568 B | 0（guest 未改） |
| sys sha256 | 381553e80eedf6559fd55442ef7b5407d6bd2ae7a4da333de1d06785d02e8a06 | 同左 | 逐字节相同 |
| build/OSLoader/rom.bin | 97,308 B | 97,308 B | 0 |
| rom sha256 | 73cec293428ba31f1f51c8edb7118f04e19fe68ebd2ea6ec8395a3af92682e47 | 9e9dd01340e8d2f7285eab91f1a3db8342321bc282e1c873f10e686030cc2b22 | 新 |
| build/OSLoader/OSLoader.sb | 97,536 B | 97,536 B | 0 |
| sys.elf text/data/bss | 4,654,027 / 4,532 / 28,896 | 同左 | 0 |
| rom.elf text/data/bss | —（未记录） | 95,192 / 2,116 / 386,812 | — |
| System Symbol Hash | 8d9c0e27 | 8d9c0e27 | 0 |

完整日志：out/op013/build-baseline.log、out/op013/build-fixed.log（后者为 --clean-first 全量构建）。rom.bin 字节数不变、sha 改变符合预期：白名单分支是指令数相同的整数比较（旧 cmp #0x80000; bcc 返回 true → 新 cmp #0x80000; bcc 返回 false），无新增全局对象；llapi_guest_addr_ok 被内联（rom.elf 的 nm 无该符号）。

rom.elf 反汇编节选（vmMgr_checkAddressValid 入口，符号地址 0xe700）：

    0000e700 <vmMgr_checkAddressValid>:
        e700: 2380        movs r3, #128
        e702: b570        push {r4, r5, r6, lr}
        e704: 031b        lsls r3, r3, #12      ; r3 = 0x00080000 (MEMORY_SIZE)
        e706: 000d        movs r5, r1
        e708: 2400        movs r4, #0
        e70a: 4298        cmp  r0, r3
        e70c: d307        bcc.n e71e            ; address < 0x80000 -> r4 = 0 -> return false
        e70e: f7ff fef3   bl   e4f8 <mapList_findVirtAddrInWhichMap>
        ...
        e71e: 0020        movs r0, r4
        e720: bd70        pop  {r4, r5, r6, pc}

### 3.2 ARM 裸机 A/B harness（仓外 out/op013/harness/，RESULT:PASS）

容器内无 x86 C 编译器，沿用 OP-014 的方法：arm-none-eabi-gcc -mcpu=cortex-m3 -mthumb -O2 编出裸机 ELF，qemu-system-arm -M lm3s6965evb -kernel harness.elf -semihosting -nographic 运行（out/op013/harness/link.ld 与 OP-014 相同）。semihosting 输出函数加 noinline：-O2 下若被内联，GCC 会把多次 bkpt 合并成「一次 mov r0,#4 + 连续 bkpt」，第二次调用 R0 已被破坏，qemu 报 Unsupported SemiHosting SWI 0xdeadbeef；加 noinline 后正常。

harness（ab_main.c，264 行）结构：

- A 臂：复刻改前语义——address < MEMORY_SIZE(0x80000) → true，否则走 model oracle（VROM R / VRAM R|W / 未映射 → false）；
- B 臂：逐字复刻修复后 gate——!llapi_guest_addr_ok(address, MEMORY_SIZE) → false，否则同 oracle；include 真实 llapi_validate.h（不复制谓词）；
- 向量 75 条 = 39 条地址类 + 36 条真实调用点类（每个 llapi.c 调用点 1 条合法 + 1 条把 guest 指针替换成 <512 KiB 地址的非法向量）；
- 判定条件：B 不接受任何非法向量、B 不拒绝任何合法向量、A 不拒绝合法向量、A 至少放行一条非法向量。

结果（out/op013/harness/run.log，81 行，sha256 f91a1b610104c1f06e6471389dfca1d6c7f2b5ba7c98a40857301f94312f6a82；qemu 进程 rc=0）：

    unit=39 callsites=36 vectors=75 A_accept_illegal=29 B_accept_illegal=0 A_reject_legal=0 B_reject_legal=0
    RESULT:PASS

- A 臂放行的 29 条非法向量 = 12 条地址类（0x0 的 R/W/RW、0x4、页池 0x800、TLSF 0x40000、堆顶 0x7EDFC、末字节 0x7FFFC 的 R/W、未对齐 0x103、0x7FFFF、系统栈 0x7F000）+ 17 条调用点类（RESTORE_CONTEXT、WRITE_STRING1/2、DISPLAY_FLUSH、CLKCTL、FLASH_PAGE_READ/WRITE、MEM_PHY_INFO 等各把合法 guest 指针换成 <512 KiB 地址）；B 臂全部拒绝。
- 合法向量无误杀：39 条中的 16 条地址类（ROM 读、VRAM 的 R/W/RW、guest stack 0x0203F000、guest static 0x02004000、guest heap 0x02020000、RAM 末字 0x022FFFFC、未对齐 guest 0x02000001/0x02000003）与 36 条调用点类中的 18 条合法向量，A/B 两臂均接受，A_reject_legal=0、B_reject_legal=0。
- 两臂都拒绝的边界（说明不是把判定改成恒 false）：0x00080000（=MEMORY_SIZE，不在白名单且未映射）、ROM 写（0x00100000/0x00300000，PERM_W）、gap 0x01000000、0x02300000、0x03000000、0x80000000。
- 局限（如实记录）：harness 不链接真实 llapi.c/vmMgr.c，验证的是 gate 的判定语义（表达式 + 真实谓词 + oracle 模型）；端到端可达性由 3.4 与 EMU 双门禁补足。harness 源与 elf 均不提交（out/op013/harness/ab_main.c sha256 758705dca0dc33e280abce18921aa947df8a623f901a7676cf989788ad674e5e，harness.elf 71,116 B）。

### 3.3 编码与 diff 门禁

- python Script/check_encoding.py → encoding gate: OK (353 firmware files, UTF-8 + CRLF, paired UTF-8 input / GBK output)（改动后实测，含新增谓词的 llapi_validate.h）；
- git diff --check / git diff --cached --check 干净（无空白错误）；
- 两个改动文件保持 CRLF-only、无 BOM；llapi_validate.h 2,799 B / 64 行（+12/−2），vmMgr.c +9/−2 行（含 7 行注释）。

### 3.4 合法调用者可用性：静态清单 + EMU 串口/golden 证据

- 静态：1.2 表中每个调用点的合法 guest 指针都在 VROM/VRAM 窗口内；3.2 的 18 条合法调用点向量 B 臂全部接受。
- 动态（EMU-02，4.2）：boot 到 SYSTEM STATUS，串口 116 行，markers Booting...=2 / System Booting...=1 / SYSTEM STATUS=1 / Virtual Memory Enable.=1，panic/timeout/psense/noSystem/interrupted 全 0 → guest 启动早期 ll_mem_phy_info（out 指针在 VRAM）、每次任务切换的 SET_CONTEXT/RESTORE_CONTEXT 都没有被误杀。
- 动态（EMU-03，4.3）：desktop2 golden 两帧逐字节一致（ratio 0.0000）→ DISPLAY_FLUSH 路径未误杀 UI 绘制；250 s 脚本全程无 panic/timeout。
- 发布构建 LLAPI_INFO 是空宏（OSLoader/debug.h:43），拒绝不会出现在串口；因此判据是 boot 成功 + golden 逐字节一致，而不是「串口有没有 reject 行」（同 OP-014）。

## 4. 门禁（可复跑）

### 4.1 构建

    export PATH=/d/tools/existos-dev/cmake-3.31.6-windows-x86_64/bin:/d/tools/existos-dev/pyninja/bin:/d/tools/existos-dev/arm/gcc-arm-none-eabi-10.3-2021.10/bin:$PATH
    export SOURCE_DATE_EPOCH=1700000000
    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release '-DCMAKE_EXE_LINKER_FLAGS=-Wl,-L,D:/github/HP39GLL/wt/op013/build/System'
    cmake --build build --clean-first
    # 期望 0 error / 9 warning

### 4.2 EMU-02

    python verification/emugii_gate.py --repo D:/github/HP39GLL/wt/op013 --tag op013-emu02 --skip-build --seconds 90

结果：tag=op013-emu02 head=e5ad9d2 dirty=False verdict=PASS；serial_lines=116；markers Booting...=2、System Booting...=1、SYSTEM STATUS=1、Virtual Memory Enable.=1、System Panic=0、MTD Waiting Timeout=0、psense compare ERROR=0、No System Installed=0、Boot Interrupted=0；sys_sha256=381553e8...、image_sha256=a6f0794d4786bd0d0e7983cdfdfbb25d3859857028c967893ba54b2a9ccad02a、offset=4063232/page=1984。运行产物：D:/github/HP39GLL/wt/out/emu02/runs/op013-emu02/。

### 4.3 EMU-03（任务指定命令的等价实测：golden desktop2）

任务书写的 verification/emugii_gate.py 不接受 --qmp-port/--golden-set/--diff-crop（实测 argparse 报 unrecognized arguments），仓内 EMU-03 的可视化/golden 门禁脚本是 verification/emu03_visual.py；按仓内既有约定（OP-014 §4.3）用等价参数执行：

    python verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op013 --tag op013-emu03-golden --seconds 250 \
      --schedule 'f2@142,200,230' --qmp-port 43460 --golden-set desktop2 --diff-crop '22,190,553,409' --key-hold-ms 600

结果：tag=op013-emu03-golden head=e5ad9d2 dirty=False verdict=PASS；serial_lines=171、shots=2、actions=1；帧均为 576x1152，distinct_frames=2；golden set=desktop2 ok=True frames=2 crop=[22, 190, 553, 409] max_ratio=0.005：

    t=200 match ratio=0.0000 (changed=0/116289)
    t=230 match ratio=0.0000 (changed=0/116289)

markers：Booting...=2、System Booting...=1、SYSTEM STATUS=2、Virtual Memory Enable.=1、System Panic=0、MTD Waiting Timeout=0、psense compare ERROR=0、No System Installed=0、Boot Interrupted=0。运行产物：D:/github/HP39GLL/wt/out/emu03/runs/op013-emu03-golden/（result.json、serial.log、shot-200.png、shot-230.png）。

### 4.4 汇总

| 门禁 | 期望 | 实测 | 结论 |
| --- | --- | --- | --- |
| clean build | 0 error / 9 warning | 0 error / 9 warning | PASS |
| 编码 | check_encoding.py OK | OK（353 文件） | PASS |
| A/B harness | A 放行非法、B 全拒且不误杀合法 | A 29 / B 0 / A 误杀 0 / B 误杀 0 | PASS |
| EMU-02 | verdict=PASS，markers 0 | PASS，markers 0 | PASS |
| EMU-03 golden | verdict=PASS，两帧 ratio <=0.005 | PASS；ratio 0.0000 / 0.0000（changed 0/116,289） | PASS |

## 5. 残余风险

### 5.1 LL_SWI_GET_CONTEXT 仍无任何校验（本项未纳入，最高残余）

llapi.c:377-388 的 GET_CONTEXT 直接把 currentCall.para0 交给 get_saved_context()（llapi.c:90-99）写 17 字（68 B）——不受 vmMgr_checkAddressValid 约束，且是「写」原语：guest 可让 loader 把 SVC 上下文写进 loader RAM 任意地址（页池/TLSF/TCB/异常栈）。本项按「只修 checkAddressValid」的范围边界没有改它；修复方式与 SET_CONTEXT 同构（llapi_guest_words_ok + 首尾 checkAddressValid），建议作为后续单点。

### 5.2 RESTORE_CONTEXT 只校验首地址

llapi.c:401 只对 para0 调用一次 checkAddressValid，随后 vm_load_context(from_addr, false) 读 17 字（68 B）；帧末尾 64 B 不校验，guest 帧起点若落在映射窗口末尾 64 B 内可越界读取映射末尾之后的内存。旧代码同样如此，本项未加严（与 OP-014 §5.1 记录的缺口同源，loader-RAM 部分已由本项关闭）。

### 5.3 FLASH_PAGE_* 的 uint32 末地址计算

llapi.c:620/651 用 para2 + (para1+1)*2048 - 1 做末字节校验，para1 极大时 uint32 加法可回绕；本项未改这段算术（与旧行为一致），只保证落在 <512 KiB 的地址不再被放行。建议后续单点加 llapi_range_no_wrap。

### 5.4 CLKCTL_GET_DIV 的 perm 语义不一致

llapi.c:576-578 对 para0 要求 PERM_W、对 para0+4/+8 只要求 PERM_R，但 portGetCoreFreqDIV()（OSLoader/drivers/stmp_clkctrl.c:146-151）实际写三个字。本项只保证这三个地址不在 loader RAM，没有收紧 perm 语义（避免行为扩散）；该不一致是既有代码问题，建议后续单点。

### 5.5 发布构建没有拒绝日志

LLAPI_INFO 在发布构建为空宏（debug.h:43），所有 gate 都是静默 break；越权请求被拒绝后 guest 只看到 SWI 的既有返回值语义（部分 SWI 为 void），排查困难。与 OP-014 相同。

### 5.6 性能与体积

- 新增代码是 1 次 32 位比较 + 1 次条件分支，位于每个慢速 SWI 入口，无循环、无内存访问；rom.bin 字节数 97,308 B 与基线相同（sha 变），sys 不变。
- 未新增全局数据/bss 符号。

### 5.7 真机待验与回滚

- 建议真机条目（如无写「无」）：真机做一次常规启动 + 桌面交互（显示刷新、任务切换、SD 卡读写、时钟/频率相关界面）确认无可感知回归。不需要专门构造越权用例——guest 侧没有用户可控的任意 SWI 参数入口，本项是防御纵深。
- 回滚：git revert --no-edit e5ad9d2（或 git checkout 3e197bc -- OSLoader/VmMgr/vmMgr.c OSLoader/LowLevelAPI/llapi_validate.h），然后重跑 4.1 构建 + 4.2/4.3 门禁。

## 6. 实施记录（2026-12-12）

- 侦察：确认缺陷在 vmMgr.c:696 而非 audit 记录的 529-532（audit 行号来自旧快照）；全仓 grep 确认 vmMgr_checkAddressValid 唯一调用方是 llapi.c（12 处）。
- 改动：llapi_validate.h 新增 llapi_guest_addr_ok 谓词并更新头注释；vmMgr.c include 该头 + 把白名单换成谓词判定。两文件保持 CRLF。
- 构建 A/B：基线 3e197bc 全新 build（0 error/9 warning）→ 改后 --clean-first 全量 build（0 error/9 warning，rom.bin sha 变化、sys 逐字节不变）。
- A/B harness：ARM 裸机 + qemu semihosting，75 向量，A_accept_illegal=29 → B_accept_illegal=0，合法向量无误杀，RESULT:PASS。
- 门禁：EMU-02 PASS（serial 116 行，markers 0）；EMU-03 desktop2 golden PASS（详见 4.3）。
- 代码 commit e5ad9d2；文档 commit 见本文件所在提交。
