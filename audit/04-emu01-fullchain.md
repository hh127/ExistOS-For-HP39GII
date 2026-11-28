# EMU-01：EmuGII 全链路冒烟通道（本次构建 Loader + 本次构建 System）

> 状态：阶段 4 补充（用户 m00781「先补 EMU-01 全链路」）。本文只记录**只读分析 + 仓库外脚本/日志**，不改 EmuGII、不改固件源码。
> 证据目录（仓库外）：`D:\github\HP39GLL\out\phase4\emu01\`

## 1. 目的

阶段 4 的前 5 个 OP 冒烟只验证到 loader 阶段（客串口出现 `Booting...` 后即截止），没有证明 **本次构建的 System 镜像**（`build/System/ExistOS.sys`）能在 **本次构建的 loader**（`build/OSLoader/rom.bin`）下真正跑起来。EMU-01 把二者放进同一个 EmuGII 实例：

1. 用本次构建的 `rom.bin` 作为 `-bios`（loader）；
2. 把本次构建的 `ExistOS.sys` 按 `edb` 语义注入 NAND fixture 的 System 起始页（页 1984）；
3. 采集 guest 串口，断言 loader → System → VM/任务调度全链路标记，且无 panic/timeout/psense 错误。

## 2. 结论

**通道成立，可用于全链路回归。** 2026-11-28 三组实测（各 120 s，`-serial stdio` + `snapshot=on`）：

- 三组都从 loader 一路到 guest System 运行态：`Booting...`=2、`System Booting...`=1、`Virtual Memory Enable.`=1、`SYSTEM STATUS` 正常输出，无 `System Panic`、`No System Installed`、`Boot Interrupted`；进程在结束时刻仍存活（被主动 kill），不是提前退出。
- 本次构建（`4d75862`，rom 93,336 B + sys 5,274,932 B）与上游基线（`af62335`，rom 92,992 B + sys 5,274,900 B）到达同一 guest 状态：`Allocate MEM:52/276 KB`、`ZRAM:21/92 KB`、`SRAM Heap Pre-allocated:55 KB`；fixture 旧镜像是 46/276 KB、22/92 KB、48 KB（镜像版本差异，非回归）。
- 本次构建额外输出 OP 计数器且读数健康：`Flash IO_Timeouts:0`、`SWI Queue MaxDepth:0`、`SWI Queue Drops:0`（各 2 次采样，`Flash IO_Reads` 271→301）。
- 未发现 5 个 OP 在此深度的运行时回归；更深的 USB/psense/panic/队满注入仍需真机或后续 EMU 专项（见 §7）。

## 3. 通道事实（已核对）

- EmuGII 根：`D:\tools\existos-dev\EmuGII`；QEMU：`build\qemu\build\qemu-system-arm.exe`（`QEMU emulator version 10.1.5`）。
- **QEMU 需要 MSYS2 mingw64 运行时在 PATH**：否则进程以 `-1073741515`（`0xC0000135 STATUS_DLL_NOT_FOUND`）瞬间退出且零输出；`run-fullchain.ps1` 内已前置 `C:\msys64\mingw64\bin`。
- machine：`stmp3770`（ARM926EJ-S、512 KiB SRAM、GPMI NAND：1024 blocks × 64 pages × 2048 B = 128 MiB 数据区）。
- **NAND 布局为 appended-oob**：数据区 `row*2048`；OOB 追加在数据区之后（每页 64 B，共 4 MiB），运行时 backing 会从 128 MiB 扩到 138,412,032 B。故**只改写数据区字节不会碰 OOB**。
- **EmuGII 不校验 ECC**：`src/hw/block/stmp3770_gpmi.c` 的 `gpmi_bch_complete_read` 把页数据交给 guest 后，aux 状态字节恒为 `0x00`（表示无错），status1 清 nibble；因此直接改镜像数据区不会被 ECC 拒绝。
- **串口后端限制**：这个 fork **没有 `file:` char driver**（`out/phase0/emu/emugii-file.err.log` 有 "is not a valid char driver" 记录）。必须用 `-serial stdio`，并把 QEMU 进程 stdout 重定向为“串口日志”、stderr 重定向为“模拟器日志”。
- 运行用 `-drive file=<img>,if=none,format=raw,snapshot=on`：`snapshot=on` 丢弃所有写（包括 OOB 写），保证注入镜像与 fixture 不被污染。

## 4. 镜像注入方法（对应 `edb -f ExistOS.sys 1984`）

- System 起始页：`FLASH_SYSTEM_BLOCK 31` × 64 页/块 = **页 1984**（`OSLoader/Config/SystemConfig.h:137`）；页 2048 B ⇒ 文件偏移 **4,063,232**。
- loader 校验 `.sys` 头部：首 8 字节魔数 `0xEF5AE0EF / 0xFECDAFDE`（`System/core/init.c:31-32` 产生、`OSLoader/start.c:222` 校验），入口在 `VM_ROM_BASE + 16`（`start.c:254` 起 `bootAddr += 4` 后跳转）。
- VROM 窗口：`VM_ROM_BASE 0x00100000`、`VM_ROM_SIZE 6 MiB` = 3072 个 2 KiB 页（`SystemConfig.h:96-97`；越界访问会被 VM 拦下）。本次 `ExistOS.sys` 5,274,932 B = **2576 页** ≤ 3072 页，落在窗口内（剩余 496 页）。
- 注入脚本：`out/phase4/emu01/prepare-flash.ps1`（复制 fixture → 写入 .sys → 末页余量填 `0xFF` → 回读魔数校验 → 打印 SHA256）。
- 输入/产物：
  - fixture：`D:\tools\existos-dev\EmuGII\tests\ExistOS\flash.initial.bin`（134,217,728 B = 128 MiB，纯数据区）
  - System：`build\System\ExistOS.sys`，SHA256 `53B152ADF178C2755A4CBAD3C1A1E447BC83768147B31174D088FE60BCAD81F8`
  - 注入镜像：`out\phase4\emu01\flash-injected.bin`，SHA256 `A56F2EAD991B99C2FF729DB05F56DF0582345C3CAF10F2AC2BB05342148EEA20`
  - loader：`build\OSLoader\rom.bin`（93,336 B）

## 5. 运行方法

```
run-fullchain.ps1 -Rom <rom.bin> -Flash <flash-injected.bin> -SerialLog <log> -Seconds 120
# 等价命令行：
qemu-system-arm.exe -M stmp3770 -bios <rom.bin> \
  -drive file=<img>,if=none,format=raw,snapshot=on \
  -display none -monitor none -serial stdio
```

- A 组（golden baseline）：fixture `hypervisor-rom.bin` + 原 fixture `flash.initial.bin`，用于证明“通道本身能跑到 guest”。
- B 组（本次构建）：`build\OSLoader\rom.bin` + `flash-injected.bin`。
- 断言脚本：`out/phase4/emu01/verify-serial.ps1`。

## 6. 断言与实测结果

三组（各 120 s，同一 fixture 数据区，`snapshot=on`；串口行数按 `Get-Content` 计）：

| 组 | Loader | System | 串口行 | Booting | SystemBooting | SYSTEM STATUS | VM Enable | panic/timeout/psense | OP 计数器 |
| :-- | :-- | :-- | --: | --: | --: | --: | --: | :-- | :-- |
| A fixture golden | `hypervisor-rom.bin`（fixture） | fixture 内旧 System | 311 | 2 | 1 | 6 | 1 | 0/0/0 | 无（旧镜像，无新计数器） |
| B upstream `af62335` | `base-af62335/build/OSLoader/rom.bin` 92,992 B | 5,274,900 B（SHA256 `D0DDF9F0…`） | 233 | 2 | 1 | 4 | 1 | 0/0/0 | 仅原有 `Flash IO_*` |
| C 本次 `4d75862` | `build/OSLoader/rom.bin` 93,336 B | 5,274,932 B（SHA256 `53B152AD…`） | 318 | 2 | 1 | 6 | 1 | 0/0/0 | `Timeouts:0` / `MaxDepth:0` / `Drops:0`（各 2 次） |

- 日志：`serial-baseline.log`、`serial-upstream.log`、`serial-op-all.log`（+ 同名 `.stderr.txt` 模拟器日志，字节数 55,411 / 55,256 / 57,092）。
- 说明：`run-fullchain.ps1` 用 `Measure-Object -Line` 统计为 296/224/303 行，与 `Get-Content` 计数差约 15 行，是 `EMU-PROFILE` 等无结尾换行的进度输出所致；断言与行数无关。
- `verify-serial.ps1` 经 `-File` 调用时数组参数绑定不可靠（本次改用内联统计），已改为单日志参数、逐日志调用。

## 7. 覆盖与不覆盖

- 覆盖：loader 引导（Flash VROM 读页、ECC/坏块判定、MTD/FTL 读路径）→ System 装载 → VM 启用 → System 任务/调度/显示初始化。
- 不覆盖：USB MSC 主机构建（OP-001 的 USB 面）、真机 NAND psense 错误注入（OP-003）、`VM_Unconscious` panic 面板（OP-004）、慢速 SWI 队满（OP-005a 的注入面）——这些仍需真机或后续 EMU 专项（EMU-02/EMU-03）。
- 说明：串口带 `EMU-PROFILE`/`SVC-HIST` 行由模拟器 stderr 输出，不计入 guest 断言。

## 8. 复现与回滚

- 复现：`prepare-flash.ps1` → `run-fullchain.ps1` → `verify-serial.ps1`，全部在 `out/phase4/emu01/` 内自洽；不写仓库。
- 回滚：删除 `out/phase4/emu01/` 即可；仓库内无任何改动（本文件除外）。
- 镜像可重复生成：`prepare-flash.ps1` 每次从 fixture 重新复制，天然幂等。

## 9. 待验证

- System 在 EMU 中是否受“非真机”分支影响（`g_system_in_emulator` 等标志）——见后续实测。
- 注入镜像只覆盖 .sys 前 2576 页；若后续 .sys 增长超过 3072 页，需要重新评估 VROM 窗口（当前余量 496 页）。
