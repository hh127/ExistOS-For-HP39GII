# OP-002 阶段 3 单点设计：MTD 超时重试计数死循环

> **元信息**
> - 生成时间：2026-11-28（Asia/Shanghai）
> - 基线：`upstream/build-125` @ `af6233575451e3a6420320223734e35674069d54`
> - 来源：`audit/02-summary.md` §3.6 Top10 `OP-002`；批 2 风险项（`osloader-drivers.md`）
> - 与 **OP-003 成对**：本 OP 给挂起加上限，OP-003 让硬件失败可见；两者合起来才构成"失败链"闭环（详见 §4）
> - 约束：**仅设计，未修改源码**；状态：**待用户批准（阶段 3 门）**

---

## 1. 问题定义

`MTD_Task` 对下发的 NAND 操作做 2000 ms 超时轮询；超时后意图"最多重试 5 次，然后用错误码结束"。但 `retry_cnt--` 写在 `goto retry` **之后**，是不可达代码，计数器永远保持 5 —— 于是任何一次硬件无响应都会进入**无限次"重发 + 每次再等 2000 ms"** 的循环。`MTD_Task` 是全局唯一的 NAND 操作串行化任务，它挂死等于所有 FTL/文件系统/VM 换页/NAND 访问永久阻塞（整机现象：卡死，无错误、无恢复）。

## 2. 源码证据（当前 HEAD）

`OSLoader/HAL/mtd_up.c:64-76`：
```c
uint32_t retry_cnt;                       // :64 全局，非 static
void MTD_Task() {
    while(1){
        if(xQueueReceive(MTD_Operates_Queue, &curOpa, portMAX_DELAY) == pdTRUE) {
            enterSlowDown();              // :72
            retry_cnt = 5;                // :75
            retry:                        // :76 标签
            MTD_INFO("MTD REC OPA\n");
            mtd_opa_done = false;         // :79
            switch (curOpa.opa) { ... }   // :81-143 重新下发硬件操作
```

`OSLoader/HAL/mtd_up.c:144-169`：
```c
uint32_t start_tick = xTaskGetTickCount();                       // :144
while(mtd_opa_done == false)                                      // :145
{
    if(xTaskGetTickCount() - start_tick > pdMS_TO_TICKS(2000)){   // :147 2000 ms
        INFO("MTD Waiting Timeout! %ld\n", retry_cnt);            // :148
        ... 5 行 INFO 打印（:149-153）
        if(retry_cnt)
        {
            goto retry;             // :156
            retry_cnt--;            // :157 ← 不可达，retry_cnt 恒 5
        }else{
            mtd_opa_done = true;    // :159
            ECCResult = 0x0E0E0E0E; // :160 超时统一错误码
        }
    }
}
```

补充事实：
- `mtd_opa_done` / `ECCResult` 由 ISR 侧 `MTD_upOpaFin(uint32_t eccResult)` 置位（`mtd_up.c:54-62`），并发安全依赖 `volatile`（`mtd_up.c:26` `static volatile bool mtd_opa_done`；`mtd_up.c:19` `static uint32_t ECCResult`）。
- 调用方以 `xTaskNotifyWait(..., portMAX_DELAY)` 等结果，无自身超时（`mtd_up.c:358`、`:406`、`:435`、`:489`、`:556`、`:591`）：`MTD_Task` 不返回 → 调用方永久阻塞。
- 现有"成功/失败/空页"映射与 `0x0E0E0E0E` 兼容：READ 完成后按 `ECCResult` 判断坏块（四 nibble 均为 `0xE` → 通知 `-1`，`mtd_up.c:188-196`），`0x0E0E0E0E` 恰好命中该模式 → 调用方得到 `-1`。即"超时被视为坏块/失败"是现有设计的既有语义。

## 3. 最小化修改方案

### M1（必做，2 行）修正递减顺序
```c
if(retry_cnt)
{
    retry_cnt--;      // 先递减
    goto retry;       // 再重发
}else{
    mtd_opa_done = true;
    ECCResult = 0x0E0E0E0E;
}
```
效果：单次操作最坏 `6 × 2000 ms = 12 s` 后以 `0x0E0E0E0E` 返回失败，不再无限挂起。

### M2（推荐，重试失效语义收紧）
把 `retry_cnt = 5;`（`:75`）改为 `retry_cnt = 1;`（即最多 2 次尝试，最坏 4 s）。理由：
- 2000 ms 已是正常 NAND 单操作（页读/写/擦通常 < 1 ms，最坏擦除量级 100 ms）的 20–2000 倍，超时说明硬件/链路已异常，继续重发收益极低；
- 每次重发都可能在硬件层留下未完成操作，重发次数越多，陈旧完成中断干扰越大（见 R2）。

**设计决策点 D1**：若用户希望保留 5 次重试语义，可只做 M1（最坏 12 s）；推荐 M1+M2。

### M3（可观测性，与 OP-005(a) 同风格）
新增 `volatile uint32_t g_mtd_timeout_cnt;`（`mtd_up.c` 计数器段，与 `g_mtd_write_cnt` 等同处 `:28-32`），在 `:154` 进入重试分支时 `g_mtd_timeout_cnt++;`；`OSLoader/start.c:100-104` 的 `printTaskList()` 中按现有格式追加一行：
```c
printf("Flash IO_Timeouts:%lu\n", g_mtd_timeout_cnt);
```

### 设计决策点 D2（陈旧完成中断，需选择）
超时后重发时，**上一次操作可能仍在硬件中运行**。若它在重发期间完成，`portMTD_DMA_ISR()` 会调用 `MTD_upOpaFin(...)`（`stmp_gpmi.c:1256-1327`），把"上一次的失败/成功"记到"这一次"头上。两个可选收口：
- **D2-A（保守，推荐）**：重试前先关中断+清挂起标志，再重发。参考证据：GPMI IRQ 使能点 `stmp_gpmi.c:883-884`（`portEnableIRQ(HW_IRQ_GPMI,true)` / `portEnableIRQ(HW_IRQ_GPMI_DMA,true)`），ISR 内清标志点 `stmp_gpmi.c:1261-1262`（`BF_CLR(APBH_CTRL1, CH4_CMDCMPLT_IRQ/CH4_AHB_ERROR_IRQ)`）。草案：
  ```c
  portEnableIRQ(HW_IRQ_GPMI_DMA, false);
  BF_CLR(APBH_CTRL1, CH4_CMDCMPLT_IRQ);
  BF_CLR(APBH_CTRL1, CH4_AHB_ERROR_IRQ);
  portEnableIRQ(HW_IRQ_GPMI_DMA, true);
  retry_cnt--; goto retry;
  ```
  **待验证**：清挂起标志能否终止进行中的 DMA（大概率不能，只能丢弃已完成的中断）；真正 abort 需要复位 APBH 通道（`APBH_CTRL0` 的 SFTRST/CLKGATE 位）——阶段 4 先查寄存器头 `OSLoader/drivers/` 是否有现成 helper，若无则不做（保持 D2-B）。
- **D2-B（最小）**：不做中断控制，只做 M1+M2；接受"极端情形下陈旧中断可能让重试误报成功"的残余风险，并在文档中登记为已知限制（`g_mtd_timeout_cnt` 可观测）。

## 4. 与 OP-003 的关系（成对提交约束）

| 组合 | 后果 |
| :--- | :--- |
| 只修 OP-002 | 挂死变成 12 s（或 4 s）后报错；但 OP-003 的写/擦失败仍被 ISR 谎报为成功 → **数据损坏仍静默** |
| 只修 OP-003 | 写/擦失败可见（立即返回错误）；但 READ 超时路径仍无限重发 → **硬件异常时仍整机挂死** |
| 002 + 003 | 失败路径闭环：硬件失败 → 立即（或 ≤4 s）返回错误 → 上层 FTL/dhara 可重试/标记坏块 |

建议 **OP-002 与 OP-003 分两个 commit、同一批次连续提交**，A/B 验证一起做（`audit/TASKS.md` 中记为成对项）。

## 5. 预期收益（估算）

- 挂死概率：任何 NAND 操作超时 → 由"永久阻塞"变为"≤12 s（M1）或 ≤4 s（M2）后返回 `0x0E0E0E0E`"。
- 系统可用性：恢复"错误可传播→上层可处理"的基本能力；不再需要整机断电。
- 性能：正常路径零变化（仅在超时分支多 1 次递减）。
- 内存：+4 B（`g_mtd_timeout_cnt`，若采纳 M3）。
- 代码量：M1 2 行移动；M2 1 行改常量；M3 约 +3 行。

## 6. 风险与副作用

- **R1 早失败**：若某些真实慢操作（大块擦除、坏块密集区）本来会在 2000 ms 附近完成，收紧到 2 次尝试会把它判失败。缓解：A/B 中统计正常批量操作耗时；`0x0E0E0E0E` 语义仍是"失败"，FTL 会按坏块/失败处理，与原设计意图一致。
- **R2 陈旧中断**（D2 决策点）：未做 abort 的重试可能让上一次完成事件污染本次结果。缓解：M3 计数可观测；D2-A 降低概率；文档登记残余风险。
- **R3 `retry_cnt` 是全局非 static**（`:64`）：若其他编译单元引用（**待验证**，全仓 grep `retry_cnt` 出现在 `mtd_up.c` 内为主），改动仅限本文件不影响 ABI。
- 不改 NAND 时序、不改描述符链、不改 FTL 布局。

## 7. A/B 验证方法

**A. 构建门禁**：clean build 0 error，warning 不增加；`git diff` 仅 `OSLoader/HAL/mtd_up.c`（M3 另含 `OSLoader/start.c` 两行）。

**B. 静态门禁**：确认 `goto retry` 前递减（编译器 CFG 人工核对）；确认无新增递归/无重入（`mtd_opa_done` 路径不变）。

**C. 超时路径注入（不合并的临时构建变体）**
1. 临时把 `pdMS_TO_TICKS(2000)` 改为 `pdMS_TO_TICKS(1)`（仅本地验证，不提交），构造必然超时的操作（例如对未初始化/异常页读写）；
2. 观察日志：`MTD Waiting Timeout!` 出现 ≤6 次（M1）或 ≤2 次（M2），随后调用方返回 `0x0E0E0E0E`（READ 侧表现为 `-1`）；
3. 恢复 2000 ms 后做正常批量读/写/擦，确认零超时、返回码不变。

**D. 真机长稳**：MSC 模式下连续写 10 MB + 文件系统反复 mount/unmount，`g_mtd_timeout_cnt` 必须为 0。

## 8. 回滚方案

- 单 commit revert（`mtd_up.c`，M3 含 `start.c`）。
- M1 与 M2 可拆两 commit：M1 纯正确性（必留），M2 常量收紧（可独立回滚）。
- 无持久状态变化；回滚后行为即恢复"原有（无限重试）"语义。

## 9. 待验证项

1. `portEnableIRQ` / `BF_CLR(APBH_CTRL1, ...)` 能否安全用于"重试前丢弃挂起完成"（D2-A），以及是否存在 APBH 通道 abort helper（D2-B 前提）。
2. `retry_cnt` 是否被其他编译单元引用（决定是否改 `static`）。
3. 正常最坏 NAND 操作耗时实测（决定 M2 的 `retry_cnt=1` 是否安全）。
4. 是否有硬件看门狗会在 12 s 内复位（影响 M1-only 的实际表现）——`audit/00-baseline.md` 未见 WDT 结论，**待验证**。

## 10. 阶段 4 提交边界

- 文件：`OSLoader/HAL/mtd_up.c`（必）、`OSLoader/start.c`（M3 两行，可选）。
- commit message：`mtd: bound operation retries on timeout (OP-002)`
- 与 OP-003 连续提交、共用一次 A/B 记录。

---

## 11. 阶段 4 实施记录（2026-11-28，已完成）

- **Commit**：`63caa01` — `mtd: bound operation retries and disable/clear GPMI IRQ on timeout (OP-002)`（2 文件 +27/−2：`OSLoader/HAL/mtd_up.c`、`OSLoader/start.c`）。
- **落地补丁（当前工作区行号）**
  - M1：`OSLoader/HAL/mtd_up.c:161` `retry_cnt--;` 已移到 `goto retry;`（`:162`）之前；原 `:157` 不可达递减消除。
  - M2：`OSLoader/HAL/mtd_up.c:79` `retry_cnt = 1;`（每次操作最多 2 次尝试 = 2 × 2000 ms）。
  - M3：`OSLoader/HAL/mtd_up.c:36` `uint32_t g_mtd_timeout_cnt = 0;`、`:158` 超时自增；`OSLoader/start.c:53` extern、`:108` `printf("Flash IO_Timeouts:%lu\n", g_mtd_timeout_cnt);`。
  - D2-A：超时分支先关 `HW_IRQ_GPMI`/`HW_IRQ_GPMI_DMA`、`BF_CLR(APBH_CTRL1, CH4_CMDCMPLT_IRQ/CH4_AHB_ERROR_IRQ)` 清挂起，再恢复中断（重试前 `:165-170`；最终失败前 `:176-181`），随后 `mtd_opa_done = true; ECCResult = 0x0E0E0E0E;`。**未做 APBH 通道 abort**（保持设计 §3 的保留项）。
  - `mtd_up.c` 新增 `#include "interrupt_up.h"`、`"regsapbh.h"`、`"hw_irq.h"`；CMake 已包含 `HAL/Hardware/registers` 与 HAL 目录，无需改构建。
- **构建门禁**：clean build **0 error / 9 warning**（与基线同、零新增）；`ExistOS.sys` 5,274,932 B 不变、`OSLoader.sb` 93,424 B、`rom.bin` 93,188 B；`rom.elf` text 91,049 / data 2,104 / bss 391,036 / dec 484,189（SRAM 余量与基线一致）。日志：`out/phase4/build-op002-clean.log`、`out/phase4/build-op002-final.log`。
- **A/B 结果（超时注入，本地验证构建，已还原）**：临时 `pdMS_TO_TICKS(1)` + 屏蔽 READ 完成路径 → `out/phase4/emu-timeout-inject/serial.log` 共 189 行、`MTD Waiting Timeout!` 15 条，同一操作严格 `! 1` 后 `! 0`（最多 2 次尝试）→ 不再无限重发；系统继续启动、无 panic。还原后 clean build 产物回到 93,188 B，S1 冒烟 `out/phase4/emu-s1-op002/serial.log` 85 行至 `Booting...`。`grep TEMP` = 0（无诊断残留）。
- **§9 待验证项状态**：1) APBH 通道 abort helper：**未采纳**，D2-A 仅"丢弃已完成中断"，进行中 DMA 无法中止；2) `retry_cnt` 其他编译单元引用：仅 `mtd_up.c`（保持非 static，未改属性）；3) 最坏 NAND 操作耗时：**待真机**；4) 硬件 WDT 12 s 内是否复位：**待验证**（模拟器不可观测）。
- **EMU-01 全链路复核（2026-11-28，`audit/04-emu01-fullchain.md`）**：本次 loader + 本次 System 联合运行 120 s 至 guest `SYSTEM STATUS`，`Flash IO_Timeouts:0`（2 次采样）、`MTD Waiting Timeout` 0 条、无 panic；正常路径无回归。证据 `out/phase4/emu01/serial-op-all.log`。
- **回滚**：`git revert 63caa01`（`mtd_up.c` + `start.c`）。
