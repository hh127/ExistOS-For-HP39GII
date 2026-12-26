# OP-001 阶段 3 单点设计：USB MSC 应用层边界加固

> **元信息**
> - 生成时间：2026-11-28（Asia/Shanghai）
> - 基线：`upstream/build-125` @ `af6233575451e3a6420320223734e35674069d54`（纯净上游）
> - 来源：`audit/02-summary.md` §3.6 Top10 `OP-001`；`audit/modules/osloader-drivers.md` 批 2 风险项 C52 组
> - 约束：**本文件仅为阶段 3 设计，未修改任何固件源码**（AGENTS.md：阶段 0–3 只读源码、只写 `audit/` Markdown）
> - 状态：**待用户批准（阶段 3 阶段门）**；批准后进入阶段 4，单点单提交

---

## 1. 问题定义

MSC（USB Mass Storage）应用层回调把主机发来的 **任意 lba / bufsize / offset / 数据内容** 当作可信输入，直接用于定长 `memcpy`、`strlen`、`strcat` 与切片下标，缺少长度/空指针/返回码校验。共有 7 个独立缺陷，全部位于同一文件 `OSLoader/msc_disk.c`（另需 1 行声明改动在 `OSLoader/start.c`），属"单文件、无布局依赖、可静态判定"的高确定性修复。

攻击面：USB 主机（含恶意或异常主机、误操作的主机工具）可在 OSLoader 的 EDB / SYS_DATA 两种 MSC 配置下触发越界写、越界读（信息泄漏）、空指针解引用与静默数据丢失。

## 2. 源码证据（当前 HEAD 逐条）

### S1 INQUIRY 定长越界写（3 B）
`OSLoader/msc_disk.c:173-183`：

```c
void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4]) {
    const char vid[] = "ExistOS USB";     // :176  11 字符
    const char pid[] = "Mass Storage";    // :177  12 字符
    const char rev[] = "1.0";             // :178  3 字符
    memcpy(vendor_id, vid, strlen(vid));  // :180  11 B → vendor_id[8]，越界 3 B
    memcpy(product_id, pid, strlen(pid)); // :181  12 B → [16] OK
    memcpy(product_rev, rev, strlen(rev));// :182  3 B  → [4] OK
}
```

TinyUSB 侧契约见 `OSLoader/Component3rd/tinyusb/class/msc/msc_device.h:103-105`：`vendor_id` 最多 8 字符、`product_id` 16、`product_rev` 4。当前代码违反 vendor_id 上限。

### S2 `MscSetCmd` 无条件读 32 B（栈越界读 → USB 泄漏）
`OSLoader/msc_disk.c:367-371`：

```c
void MscSetCmd(char *cmd) {
    memset(MscCmdBuf, 0, sizeof(MscCmdBuf));
    memcpy(MscCmdBuf, cmd, sizeof(MscCmdBuf));  // :369 源长度无关，恒读 32 B
    // strcpy(MscCmdBuf, cmd);                  // :370 旧实现（已注释）
}
```

危险调用点：`OSLoader/start.c:427-432`

```c
char res[16];                              // :427
sprintf(res, "CHKSUM:%02x\n", chk);        // :431  最长约 12 B
MscSetCmd(res);                            // :432  读 32 B → 越界读 20 B 栈
```

随后 `MscCmdBuf` 会被 `tud_msc_read10_cb` 的 `case 40` 原样回传主机（见 S6 证据段 :305-307），即**栈内容经 USB 泄漏给主机**。其余调用点 `start.c:404/417/444/478/487` 传字符串字面量，同样越界读 `.rodata` 相邻字节。

### S3 LBA40 写路径 uint32 下溢任意写
`OSLoader/msc_disk.c:384-390`：

```c
if (lba == 40) {
    buffer[bufsize - 1] = 0;                                  // :385 bufsize==0 → buffer[0xFFFFFFFF]
    if ((strlen((const char *)buffer) - 1) > 0) {             // :386 首字节为 0 → 0-1 无符号回绕
        buffer[(uint32_t)((strlen((const char *)buffer) - 1))] = 0;  // :387 buffer[0xFFFFFFFF] = 0
    }
    parseCDCCommand((char *)buffer);
}
```

两种触发路径（主机发 0 长度写；或写块首字节为 `0x00`）都会执行 `buffer[0xFFFFFFFF] = 0`（`buffer` 为 USB 传输缓冲，位置由 TinyUSB 决定 → 任意地址写）。

### S4 LBA104–167 写无上界（最大越界 1536 B）
`OSLoader/msc_disk.c:392-397`：

```c
if (binBuf != NULL) {
    if ((lba >= 104) && (lba <= 167)) {
        memcpy(&binBuf[512 * (lba - 104)], buffer, bufsize);   // :395 无 bufsize 上界
    }
}
```

- `binBuf` 指向 VM 页缓存池：`OSLoader/start.c:412-414` → `binBuf = (char *)VMMGR_GetCacheAddress();`
- 容量常量：`OSLoader/start.c:386` `#define CDC_BINMODE_BUFSIZE 32768`（= 64 × 512 B，对应 LBA 104–167）
- TinyUSB 可把多块请求合并成一次回调（`msc_device.h:84-101`：返回字节数小于 `bufsize` 会以调整后的参数再次回调，反之一块 2048 B 也可能一次传入）。`lba=167`、`bufsize=2048` 时写入上界 `512*63 + 2048 = 34,304 B`，越过 `binBuf` 末尾 **1,536 B**。

### S5 LBA104–167 读无判空（空指针解引用）
`OSLoader/msc_disk.c:311-318`：

```c
if ((lba >= 104) && (lba <= 167)) {
    if (bufsize <= 2048) {
        memcpy(buffer, &binBuf[512 * (lba - 104)], bufsize);   // :314 binBuf 可能为 NULL
    } else {
        printf("MSC ERR READ\n");
    }
}
```

`binBuf` 初始为 NULL（`start.c:388`），只有主机先发 `RESETDBUF`/`BUFCHK` 才被赋值（`start.c:410-426`）。主机直接读 cluster3 即 `memcpy` 自 `(char*)NULL + 偏移`。

### S6 LBA40 读忽略 offset（协议语义错误，非内存安全）
`OSLoader/msc_disk.c:305-307`：`case 40: memcpy(buffer, MscCmdBuf, sizeof(MscCmdBuf));` 恒返回 `bufsize`（`:363`）。主机读 512 B 块时，TinyUSB 以 `offset=0/32/64…` 回调 16 次，每次都从 `MscCmdBuf[0]` 复制 → 512 B 块变成 32 B 内容重复 16 次。

### S7 FTL 失败被谎报成功
- 读：`OSLoader/msc_disk.c:325-346`（SYS_DATA 分支）：
  - `if (bufsize <= 2048)` 内 `#ifndef RAW_FLASH_ACCESS`：`FTL_ReadSector(FLASH_FTL_DATA_SECTOR + lba, 1, buffer);`（`:336`）**返回值丢弃**；
  - 同块 `#else`：`MTD_ReadPhyPage(lba, offset, bufsize, buffer);`（`:338`）**返回值丢弃**；
  - `else`（`:340-342`，`bufsize > 2048` 的多块/分片读）：仅 `printf` 后落空 → **未读任何数据却返回成功**；
  - 函数末尾恒 `return bufsize;`（`:363`）。
- 写：`OSLoader/msc_disk.c:400-425` `FTL_WriteSector(...)`（`:417`）**返回值丢弃**，函数恒 `return bufsize;`（`:441`）。
- 契约：`msc_device.h:79-80`、`:98-99` 明确"negative 表示 I/O 失败 → STALL endpoint，CSW 返回 failed"；`FTL_up.h:58-59` 返回 `int`，`FTL_up.c:330-333`/`:351-357` 显示失败返回 `-1`。当前实现把失败一律上报成功。

## 3. 最小化修改方案（补丁草案，阶段 4 才落盘）

### M1 `msc_disk.c:173-183`
```c
void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4]) {
    (void)lun;
    const char vid[] = "ExistOS ";   // 8 字符（E x i s t O S 空格）
    const char pid[] = "Mass Storage";
    const char rev[] = "1.0";
    memcpy(vendor_id, vid, sizeof(vid) - 1);                 // 8 B，正好填满
    memset(product_id, ' ', sizeof(uint8_t) * 16);           // 16 B 空格填充（SCSI 惯例）
    memcpy(product_id, pid, sizeof(pid) - 1);
    memset(product_rev, ' ', 4);
    memcpy(product_rev, rev, sizeof(rev) - 1);
}
```
要点：`vendor_id` 恰好 8 B 无 NUL（SCSI INQUIRY 字段按定长处理，不需 NUL）；`sizeof(vid)-1 == 8` 由编译器保证。

### M2 `msc_disk.c:367-371` + `start.c:390`
```c
void MscSetCmd(const char *cmd) {                 // 签名 const 化，防误传
    size_t n = strlen(cmd);
    if (n >= sizeof(MscCmdBuf)) n = sizeof(MscCmdBuf) - 1;
    memset(MscCmdBuf, 0, sizeof(MscCmdBuf));
    memcpy(MscCmdBuf, cmd, n);                    // 最多 31 B，尾部已清零
}
```
`start.c:390` 原型同步改为 `void MscSetCmd(const char *cmd);`（调用点无需改动，字面量与 `char res[16]` 均可隐式转 `const char *`）。

### M3 `msc_disk.c:384-390`
```c
if (lba == 40) {
    if (bufsize == 0) return -1;                  // 显式拒绝 0 长度写
    buffer[bufsize - 1] = 0;
    size_t n = strlen((const char *)buffer);
    if (n > 1) buffer[n - 1] = 0;                 // 语义等价，无无符号回绕
    parseCDCCommand((char *)buffer);
}
```

### M4 `msc_disk.c:392-397`
```c
if ((lba >= 104) && (lba <= 167)) {
    if (binBuf == NULL) return -1;
    uint32_t off = 512 * (lba - 104);
    if (bufsize > (uint32_t)CDC_BINMODE_BUFSIZE - off) return -1;   // 精确上界
    memcpy(&binBuf[off], buffer, bufsize);
}
```
需要把 `CDC_BINMODE_BUFSIZE` 变为 **两文件共享**：当前仅定义在 `start.c:386`。**待验证**落点（候选：`OSLoader/HAL/FTL_up.h` 或新建 `OSLoader/OSLoaderConfig.h`；阶段 4 先查 `msc_disk.c` 现有 include 再定，禁新增散落宏）。

### M5 `msc_disk.c:311-318`
```c
if ((lba >= 104) && (lba <= 167)) {
    if (binBuf == NULL) return -1;
    uint32_t off = 512 * (lba - 104);
    if (bufsize > (uint32_t)CDC_BINMODE_BUFSIZE - off) return -1;
    memcpy(buffer, &binBuf[off], bufsize);
}
```
（删除 `bufsize <= 2048` 特判，精确上界已覆盖。）

### M6 `msc_disk.c:305-307`（可选，协议正确性）
```c
case 40: {
    if (offset >= (uint32_t)sizeof(MscCmdBuf)) { memset(buffer, 0, bufsize); return (int32_t)bufsize; }
    uint32_t n = (uint32_t)sizeof(MscCmdBuf) - offset;
    if (n > bufsize) n = bufsize;
    memcpy(buffer, &MscCmdBuf[offset], n);
    return (int32_t)n;                             // 部分返回，TinyUSB 以新 offset 续传
}
```

### M7 `msc_disk.c:325-346` / `:400-425`
```c
/* 读 */
if (bufsize <= 2048) {
    #ifndef RAW_FLASH_ACCESS
    if (FTL_ReadSector(FLASH_FTL_DATA_SECTOR + lba, 1, buffer) != 0) return -1;
    #else
    if (MTD_ReadPhyPage(lba, offset, bufsize, buffer) != 0) return -1;  /* MTD_ReadPhyPage 返回码语义待验证 */
    #endif
} else {
    return -1;                                     /* 不支持的多块读，明确失败而非静默假成功 */
}
/* 写 */
if (bufsize == 2048) {
    #ifndef RAW_FLASH_ACCESS
    if (FTL_WriteSector(FLASH_FTL_DATA_SECTOR + lba, 1, buffer) != 0) return -1;
    #else
    if (MTD_WritePhyPage(lba, buffer) != 0) return -1;   // MTD_WritePhyPage 返回 int，见 mtd_up.c:364
    #endif
} else {
    printf("RD:lba=%ld, off:%ld, len=%ld\n", lba, offset, bufsize);
    return -1;                                      // 不支持的分片写，明确失败而非静默丢弃
}
```

## 4. 与相邻 OP 的边界

- **OP-007**（`binBuf` 与 VM 页缓存解耦 + LBA 校验）负责"把 `binBuf` 从 `VMMGR_GetCacheAddress()` 剥离"。本 OP 在解耦前**仍沿用现有指针**，只补齐边界/判空，保证解耦前后都安全；两 OP 不冲突，可先后提交。
- **OP-005(a)** 负责 SWI 队列可见化，与本 OP 无代码重叠。
- 本 OP **不**改 FTL/dhara 布局、不改 CDC 命令语义、不改 `binBuf` 容量。

## 5. 预期收益（估算口径）

| 缺陷 | 现状 | 修复后 |
| :--- | :--- | :--- |
| S1 | INQUIRY 结构体内 3 B 越界写（污染相邻字段） | 定长 8 B，无越界 |
| S2 | 每次 `CHKSUM` 命令向主机泄漏约 20 B 栈内容 | 只发 `strlen` 长度，最大 31 B 且全部来自源串 |
| S3 | USB 传输缓冲上 `buffer[0xFFFFFFFF]=0`（任意写，可能 HardFault） | `bufsize==0` 直接拒绝；无回绕 |
| S4 | 最大 1,536 B 越过 VM 缓存池（VM 结构/页表被污染） | 精确上界拒绝 |
| S5 | cluster3 首读即空指针解引用（HardFault） | 返回 -1，主机见失败 |
| S6 | 512 B 块内容错误（32 B 重复 16 次） | 按 offset 正确分片 |
| S7 | NAND 写失败仍报成功（静默丢数据） | 失败上报 CSW failed |

- 性能：零可测变化（每条路径仅增加 1–3 次比较）。
- 内存：0 B（无新缓冲；`MscCmdBuf` 仍 32 B）。
- 代码量：约 +25 / -15 行。

## 6. 风险与副作用

1. **INQUIRY 字符串变化**（`"ExistOS USB"` → `"ExistOS "`）：主机端设备名显示变化；Windows 可能因 INQUIRY 变化重新枚举一次。无功能影响。
2. **S3/S4/S5 返回 `-1`**：异常主机将收到 STALL / CSW failed。这是 TinyUSB 契约规定的正确行为，但旧自动化脚本若依赖"假成功"会失败 —— 预期内。
3. **S7 暴露 FTL 真实失败**：正常路径若存在 FTL 偶发返回非 0，本改动后写入会开始报错（此前静默成功）。**必须作为门禁项验证**：A/B 中抽样确认正常读写 `FTL_ReadSector/FTL_WriteSector` 返回 0（详见 §7-C）。
4. `const` 化 `MscSetCmd`：仅 1 处原型，无 ABI 影响（同编译单元直调）。
5. 不改 MSC 盘布局、不改 CDC 协议，回滚无状态残留。

## 7. A/B 验证方法

**A. 构建门禁（阶段 4 每次提交必做）**
- clean build：0 error；warning 数不高于基线 9（全部为 KhiCAS 第三方 `-Wregister`）。
- `git diff --stat` 仅 `OSLoader/msc_disk.c`、`OSLoader/start.c`（及 M4 决定的 1 个头文件）3 个文件。

**B. 静态门禁**
- 逐条复核 §2 的 7 处源码行号未漂移（用 `git show HEAD:...` 与工作区对比）。
- 可选：对 `msc_disk.c` 单文件跑 `arm-none-eabi-gcc -fanalyzer -Wall -Wextra` 看新增诊断（不改变构建系统）。

**C. FTL 返回码确认（真机/模拟器，EMU-01 后）**
- 正常 MSC SYS_DATA 模式读 64 扇区、写 64 扇区，记录 `FTL_ReadSector/FTL_WriteSector` 返回值全为 0；若存在非 0，则本 OP 需先修 FTL 或降级 S7 为"仅记录计数"。

**D. 主机侧 USB A/B（真机）**
- A 侧（旧固件）/B 侧（新固件）各跑：`INQUIRY` 读 8 B vendor、`PING→PONG`、`BUFCHK`、`RESETDBUF`、cluster3 首读（不先 RESETDBUF）— B 侧应返回失败而非崩溃；cluster3 边界写（lba 160–167，单次 2048 B 请求）— B 侧应拒绝越界写且不崩溃。

**E. 说明**：MSC 路径依赖真实 USB 主机，EmuGII 无 USB 设备模型，故 C/D 属"阶段 4 可交付但需真机/EMU 增强"的验证项；无真机时以 A+B 作为合并门禁，C/D 记录为待验证。

## 8. 回滚方案

- 单 commit（仅 `msc_disk.c` + `start.c` + 可选头文件）→ `git revert <sha>`。
- 无持久状态、无 NAND/FTL 布局变更、无协议版本变更，回滚后主机侧无需重新配对。
- 若需保留部分修复：M1/M2/M3/M4/M5 建一个 commit，M6/M7 单独 commit（便于按需回滚协议/错误上报行为）。

## 9. 待验证项（阶段 4 开工前必须清零）

1. `CDC_BINMODE_BUFSIZE` 的共享头文件落点（M4）。
2. TinyUSB `tud_msc_inquiry_cb` 是否要求 NUL 结尾（依据 `msc_device.c` 内部拼包方式；`msc_device.h` 未写明）。
3. `FTL_ReadSector/FTL_WriteSector` 成功时返回 0（`FTL_up.c:343-345/373-375` 的 `retVal` 由 FTL_Task 赋 0）。
4. `tud_msc_scsi_cb` 的 `resplen` 类型与负值处理（`msc_disk.c:447-484`）。
5. 主机读 LBA40 是否恒以 `offset=0, bufsize=512` 回调（决定 M6 是否必需）。
6. `RAW_FLASH_ACCESS` 编译组合下 `MTD_WritePhyPage` 的返回码语义（`mtd_up.c:364` 起）。

## 10. 阶段 4 提交边界

- 文件：`OSLoader/msc_disk.c`（主）、`OSLoader/start.c`（原型 1 行）、M4 决定的共享头文件（若选）。
- 建议 commit message：`msc: harden MSC callbacks against untrusted host input (OP-001)`
- 拆分建议：commit-1 = M1–M5（内存安全，门禁 A+B）；commit-2 = M6–M7（协议/错误上报，门禁 A+B+C）。
- 固件与模拟器改动严格分离（本 OP 无模拟器侧改动）。

## 11. 实施记录（2026-11-28，阶段 4）

- 分支 `opt/op-001-msc-hardening`（基于 `af62335`），单 commit **`fca3aa2`**：`msc: harden MSC callbacks against untrusted USB host input (OP-001)`。
- 实际改动 3 文件：`OSLoader/msc_disk.c`（主）、`OSLoader/start.c`（删本地宏 + 原型 `const`，3 行）、`OSLoader/Config/SystemConfig.h`（+3 行，`CDC_BINMODE_BUFSIZE 32768` 落点定在此处：`start.c:4` 已包含该头，`msc_disk.c` 经 `FTL_up.h:11` 间接包含）。
- 缺陷→补丁对应：S1 INQUIRY 定长拷贝（vendor 定为 `"ExistOS"` 7 B，第 8 B 依赖 TinyUSB 空格预填）；S2 `MscSetCmd(const char *)` 长度受限拷贝；S3 LBA40 写拒绝 `bufsize==0`/`offset!=0` 并规整 `\r\n`；S4/S5 cluster3 读写双判（`binBuf==NULL`、`off+bufsize>CDC_BINMODE_BUFSIZE`）；S6 LBA40 读按 `offset` 分片返回 `(int32_t)n`；S7 FTL/MTD 返回码检查（FTL `!=0` 失败；RAW `MTD_ReadPhyPage<0` 失败、`1`=空页正常；`MTD_WritePhyPage!=0` 失败）；S8（本次新增，源自 §9-4）`resplen` 改 `int32_t`、截断比较加 `(int32_t)`，未知 SCSI 命令不再假成功。
- §9 待验证项清零：1) 落点=`Config/SystemConfig.h`；2) NUL 非强制（TinyUSB 空格预填 + 定长拷贝）；3) FTL 返回 0=成功（`FTL_up.c:321-346/348-376`）；4) 已随 S8 修复；5) LBA40 回调为整块 512 B、`offset=0`，M6 仍保留为防御；6) `MTD_ReadPhyPage` 返回 −1=坏块 / 1=空页 / 0=正常（`mtd_up.c:330-362`），RAW 分支仅 `<0` 报错。
- A/B 实测（证据：`out/phase4/build-op001-clean.log`、`out/phase4/emu-s1-op001/`）：

| 项 | 基线 `af62335` | 本 commit `fca3aa2` | 差 |
| :--- | :--- | :--- | :--- |
| clean build | 0 error / 9 warning（均 KhiCAS） | 0 error / 9 warning（同上，**零新增**） | 0 |
| 构建墙钟（-j8） | ~9 s | 8.4 s | 噪声 |
| `rom.bin` | 93,012 B | 93,028 B | +16 B |
| `OSLoader.sb` | 93,248 B | 93,264 B | +16 B |
| `rom.elf` text / bss / dec | 90,873 / 391,212 / 484,189 | 90,890 / 391,196 / 484,190 | +17 / −16 / **+1**（SRAM 余 40,098 B） |
| `ExistOS.sys` | 5,274,932 B | 5,274,932 B | 0（System 未触及） |
| EmuGII S1 冒烟 | 通过（77 行，至 `Booting...`） | 通过（73 行，`Virtual Memory Enable.` → `Booting...`，25 s 超时主动 kill） | 里程碑一致 |

- 未闭环（登记待验证）：设计 §7-C/D 的真机 USB 主机侧用例（INQUIRY 读 8 B、PING/PONG、cluster3 首读应失败、lba 160–167 边界写应失败）与 FTL 返回码抽样，需真机或 EMU-01 增强。
- 回滚：`git revert fca3aa2`；无 NAND/FTL/协议状态残留，回滚后主机无需重新配对。
