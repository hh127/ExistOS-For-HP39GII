# OP-003 阶段 3 单点设计：GPMI 写/擦完成判定比较错链

> **元信息**
> - 生成时间：2026-11-28（Asia/Shanghai）
> - 基线：`upstream/build-125` @ `af6233575451e3a6420320223734e35674069d54`
> - 来源：`audit/02-summary.md` §3.6 Top10 `OP-003`；批 2 风险项（`osloader-drivers.md`）
> - 与 **OP-002 成对**（同一失败链两端；见 `audit/03-design-OP-002.md` §4）
> - 约束：**仅设计，未修改源码**；状态：**待用户批准（阶段 3 门）**

---

## 1. 问题定义

GPMI DMA 通过"描述符链 + psense 校验失败分支"判定 NAND 操作是否成功：失败时控制器跳到链尾的**错误描述符**并触发完成中断。`portMTD_DMA_ISR()` 用 `APBH_CHn_CURCMDAR`（当前命令地址）与错误描述符地址比较，判断"这次完成是成功还是失败"。

读链分支正确（比 `&chains_read[8]`，`stmp_gpmi.c:349`），但**写链和擦链的失败分支尾部分别是 `&chains_write[10]` 和 `&chains_erase[8]`，ISR 却仍拿 `&chains_read[8]` 去比**（`:1286`、`:1294`，COPY 写相位 `:1311` 同错）。比较永不成立 → 走 `else` 分支 `MTD_upOpaFin(0)` → 把 NAND 写/擦失败谎报为成功。后果：坏块/写失败被当作成功，FTL 层映射继续指向未写成功的页 → **静默数据损坏**（掉电/坏块场景下表现为文件系统损坏或数据丢失，且无任何错误日志）。

## 2. 源码证据（当前 HEAD）

### 2.1 失败分支的目标描述符（链构造侧）
- 读链：`stmp_gpmi.c:349` `chains_read[3].dma_bar = (uint32_t)&chains_read[8];` → 读 psense 失败跳 `chains_read[8]`。
- 写链：`stmp_gpmi.c:602` `chains_write[5].dma_bar = (uint32_t)&chains_write[10];`（Phase6 psense）、`stmp_gpmi.c:655` `chains_write[8].dma_nxtcmdar = &chains_write[9]`、`stmp_gpmi.c:665` `chains_write[8].dma_bar = (uint32_t)&chains_write[10];`（Phase9 psense）→ 写失败统一跳 `chains_write[10]`。
- 擦链：`stmp_gpmi.c:778` `chains_erase[3].dma_bar = (uint32_t)&chains_erase[8];`、`stmp_gpmi.c:840` `chains_erase[6].dma_bar = (uint32_t)&chains_erase[8];` → 擦失败跳 `chains_erase[8]`。
- 错误描述符：`chains_write[10]`（`stmp_gpmi.c:682-688`）与 `chains_erase[8]`（`stmp_gpmi.c:855-861`）置 `IRQONCMPLT | SEMAPHORE | NO_DMA_XFER` 且 `dma_bar = 0; dma_nxtcmdar = 0;`（链终止 + 触发完成中断）。

### 2.2 ISR 判定侧（`portMTD_DMA_ISR`，`stmp_gpmi.c:1256-1327`）
```c
void portMTD_DMA_ISR() {
    uint32_t error = BF_RD(APBH_CTRL1, CH4_AHB_ERROR_IRQ);      // :1258
    BF_CLR(APBH_CTRL1, CH4_CMDCMPLT_IRQ);                       // :1261
    BF_CLR(APBH_CTRL1, CH4_AHB_ERROR_IRQ);                      // :1262
    if(error) { INFO("GPMI_DMA_ERR\n"); }                       // :1264-1267
    switch (GPMI_curOpa) {
    case GPMI_OPA_READ:
        if(BF_RDn(APBH_CHn_CURCMDAR, NAND_DMA_Channel, CMD_ADDR) == (uint32_t)&chains_read[8]){
            INFO("GPMI_OPA_READ psense compare ERROR\n");       // :1277-1279 只打日志
        }
        break;                                                  // :1281
    case GPMI_OPA_WRITE:
        if(BF_RDn(APBH_CHn_CURCMDAR, NAND_DMA_Channel, CMD_ADDR) == (uint32_t)&chains_read[8]){   // :1286 ← 应为 chains_write[10]
            INFO("GPMI_OPA_WRITE psense compare ERROR\n");
            MTD_upOpaFin(1);                                    // :1288 永不执行
        }else{
            MTD_upOpaFin(0);                                    // :1290 一律成功
        }
        break;
    case GPMI_OPA_ERASE:
        if(BF_RDn(APBH_CHn_CURCMDAR, NAND_DMA_Channel, CMD_ADDR) == (uint32_t)&chains_read[8]){   // :1294 ← 应为 chains_erase[8]
            INFO("GPMI_OPA_ERASE psense compare ERROR\n");
            MTD_upOpaFin(1);                                    // :1296 永不执行
        }else{
            MTD_upOpaFin(0);                                    // :1298 一律成功
        }
        break;
    case GPMI_OPA_COPY:
        if(GPMI_CopyState == 0) {
            if(... == (uint32_t)&chains_read[8]) { INFO(...); } // :1305-1307 读相位：正确（读链）
            return;                                             // :1308
        }
        if(GPMI_CopyState == 1){
            if(... == (uint32_t)&chains_read[8]){               // :1311 ← 应为 chains_write[10]
                INFO("GPMI_OPA_COPY_WRITE psense compare ERROR\n");
                MTD_upOpaFin(0x0E0E0E0E);                       // :1313
            }else{
                MTD_upOpaFin(CopyECCResult);                    // :1315
            }
        }
        break;
    }
    GPMI_curOpa = GPMI_OPA_NONE;                                // :1325
}
```

### 2.3 失败码传播链
- `MTD_upOpaFin(1)` → `ECCResult = 1; mtd_opa_done = true;`（`mtd_up.c:54-62`）
- `MTD_Task` ERASE/WRITE/WRITE_META 完成分支 `xTaskNotify(curOpa.task, ECCResult, eSetValueWithOverwrite)`（`mtd_up.c:218-227`）→ 调用方 `xTaskNotifyWait` 得 `retVal = 1` → 非 0 即失败（`mtd_up.c:358,406,435,489,556,591`）
- 若 `MSC`/FTL 上层不判空 → 由此进入 OP-001-S7 的"谎报成功"叠加路径。

## 3. 最小化修改方案

三处比较常量替换（各 1 行，共 3 行）：

```c
/* :1286 写 */
if(BF_RDn(APBH_CHn_CURCMDAR, NAND_DMA_Channel, CMD_ADDR) == (uint32_t)&chains_write[10]){
/* :1294 擦 */
if(BF_RDn(APBH_CHn_CURCMDAR, NAND_DMA_Channel, CMD_ADDR) == (uint32_t)&chains_erase[8]){
/* :1311 COPY 写相位 */
if(BF_RDn(APBH_CHn_CURCMDAR, NAND_DMA_Channel, CMD_ADDR) == (uint32_t)&chains_write[10]){
```

可选（建议同批，1 行）：读链失败分支当前只打日志（`:1277-1279`），失败后不通知 → `MTD_Task` 只能在 2000 ms 超时后由 OP-002 收口。为让读失败**立即**可见，改为：
```c
if(... == (uint32_t)&chains_read[8]){
    INFO("GPMI_OPA_READ psense compare ERROR\n");
    MTD_upOpaFin(0x0E0E0E0E);   // 与 COPY 写失败同码；READ 侧按四 nibble==0xE 判坏块 → 调用方得 -1
    return;                     // 注意：需在返回前恢复 GPMI_curOpa（或统一走 :1325）
}
```
**实现注意**：`:1308` 的 COPY 读相位分支已经 `return` 而未复位 `GPMI_curOpa`（既有缺陷/设计，**待验证**是否为有意的两相位状态机）。新增 READ 早退时**不要**复制该模式，应改为 `GPMI_curOpa = GPMI_OPA_NONE; return;` 或调整结构使统一出口执行 `:1325`。建议阶段 4 用"统一出口"写法：把 `MTD_upOpaFin` 调用改为设置局部 `fin_code` + `bool do_fin`，switch 结束后统一 `if(do_fin) MTD_upOpaFin(fin_code); GPMI_curOpa = GPMI_OPA_NONE;`。若用户只想最小改动，则先只替换 3 个常量（可选读链改动留作后续）。

## 4. 与 OP-002 的关系（成对提交约束）

- 只修 OP-003：写/擦失败立即可见（`retVal=1`），但 READ 超时仍无限重发（OP-002 问题）→ 硬件异常时整机仍挂死。
- 只修 OP-002：超时有界，但写/擦失败仍被 `MTD_upOpaFin(0)` 谎报成功 → 数据损坏静默。
- **两者合并**才闭环。建议 commit 顺序：OP-003 先（让失败可见）→ OP-002（让挂起有界），或反之；A/B 一次性做完。

## 5. 预期收益（估算）

- 将"NAND 写/擦 psense 失败"从**静默成功**改为**可观测失败**：上层 FTL/dhara 可执行重试/坏块标记，避免映射指向写失败的页。
- 失败延迟：写/擦从"永久静默成功"→ 立即（ISR 内）返回错误；读（若采纳可选改动）从"2 s×N 超时"→ 立即 `-1`。
- 性能：零影响（仅比较常量变化，均在 ISR 内一次 32 位比较）。
- 内存：0 B；代码量：3 行（可选 +6 行统一出口重构）。

## 6. 风险与副作用

- **R1 暴露既有失败**：量产/老化设备上若存在真实 psense 失败（此前被吞掉），修复后会开始出现 FTL 写入失败/坏块标记。这是**期望行为**，但会在 A/B 中表现为"新固件写入错误率上升"——需与"修复前静默损坏"对比解释，不能误判为回归。
- **R2 错误码语义**：`MTD_upOpaFin(1)` 中 `1` 在 READ 侧表示"空页"（`mtd_up.c:197-199` → notify 1），但 WRITE/ERASE 侧仅判非 0。若上层某处把 WRITE 的 `retVal==1` 当"空页"解释，会产生歧义（**待验证**：搜索 `retVal == 1` 语义消费点）。建议写/擦失败统一用 `0x0E0E0E0E`（明确"硬件失败"），与 READ 的坏块模式区分。**设计决策点 D1**：`MTD_upOpaFin(1)` 是否改为 `0x0E0E0E0E`。
- **R3 COPY 读相位 `return` 未复位 `GPMI_curOpa`**：既有代码，是否两相位有意为之**待验证**；本 OP 不改变该行为（除非采用统一出口重构）。
- 不改描述符链构造、不改 NAND 时序、不改 FTL 布局。

## 7. A/B 验证方法

**A. 构建门禁**：clean build 0 error，warning 不增加；`git diff` 仅 `OSLoader/drivers/stmp_gpmi.c`。

**B. 静态门禁**
- 三处比较常量与链构造侧一一对应：`:1286→chains_write[10]`（构造 `:602,:665`）、`:1294→chains_erase[8]`（构造 `:778,:840`）、`:1311→chains_write[10]`。
- 复核 ISR 无新增长路径（无循环/无阻塞调用）。

**C. 失败注入（需真机或可控硬件异常；模拟器/EMU 覆盖待验证）**
1. 在 `mtd_up.c` 临时注入（不合并）：令某页写操作返回 psense 失败（例如向只读/坏块页写，或临时把写链 psense 校验值改坏）；
2. 旧固件：`MTD_WritePhyPage` 返回 0（假成功）且无 `GPMI_OPA_WRITE psense compare ERROR` 日志；
3. 新固件：出现该日志，`MTD_WritePhyPage` 返回非 0，`g_mtd_ecc_fatal_cnt`/FTL 失败计数增加；
4. 擦除同理（`GPMI_OPA_ERASE psense compare ERROR`）。

**D. 正常路径回归**：批量读/写/擦（≥1,000 页）零误报，`g_mtd_ecc_cnt` 与基线一致（基线见 `audit/00-baseline.md` / `printTaskList` 输出）。

## 8. 回滚方案

- 单 commit revert（`stmp_gpmi.c`）。
- 可选读链改动与统一出口重构若拆分 commit，可独立回滚，仅保留 3 个常量修正。
- 无持久状态/格式变化。

## 9. 待验证项

1. `BF_RDn(APBH_CHn_CURCMDAR, ...)` 在错误描述符完成时是否确实读到错误描述符地址（读链既有用法隐含成立，但写/擦链需在 D 阶段实测确认）。
2. `MTD_upOpaFin(1)` 的 `1` 在上层是否与"空页"语义冲突（D1）。
3. COPY 读相位 `return` 未复位 `GPMI_curOpa` 是否有意（R3）。
4. `chains_write[10]` / `chains_erase[8]` 描述符的 `IRQONCMPLT` 是否保证中断在错误描述符处触发（构造见 `:682-688`/`:855-861`）。
5. 是否存在其他 `GPMI_curOpa` 分派遗漏（如 `GPMI_OPA_NONE` 完成事件）。

## 10. 阶段 4 提交边界

- 文件：`OSLoader/drivers/stmp_gpmi.c`。
- commit message：`gpmi: fix psense error-descriptor comparison for write/erase (OP-003)`
- 建议：先提交 3 常量修正（必需），再视 A/B 结果决定是否追加"读链立即失败"与"统一出口"（可作 OP-003b）。
- 与 OP-002 同一验证批次，但独立 commit；固件与模拟器改动严格分离。

---

## 11. 阶段 4 实施记录（2026-11-28，已完成）

- **Commit**：`95f8133` — `gpmi: fix psense error-descriptor comparison for write/erase (OP-003)`（1 文件 +3/−3）。
- **落地补丁（当前行号）**：`OSLoader/drivers/stmp_gpmi.c:1286` 写链比较 `&chains_write[10]`；`:1294` 擦链比较 `&chains_erase[8]`；`:1311` COPY 写相位比较 `&chains_write[10]`。读链 `:1277` 未改（原本正确）；错误码沿用既有 `MTD_upOpaFin(1)`（决策 D1：维持 `1` 作为"操作失败"，未改为 `0x0E0E0E0E`；COPY 写相位保留 `0x0E0E0E0E`）；"读链立即失败/统一出口"按批准**不并入**。
- **构建门禁**：clean build **0 error / 9 warning**（零新增）；`ExistOS.sys` 5,274,932 B 不变、`OSLoader.sb` 93,424 B、`rom.bin` 93,196 B。日志：`out/phase4/build-op003-clean.log`、`out/phase4/build-op003-final.log`。
- **回归（正常路径）**：S1 冒烟 `out/phase4/emu-s1-op003/serial.log` 81 行，`psense compare ERROR` 0、`MTD Waiting Timeout` 0、经 `Virtual Memory Enable.` 至 `Booting...` —— 正常操作未因比较修正而误报失败。
- **失败注入**：**未做**。需要可控的 NAND psense 失败源，EmuGII 不注入硬件错误；登记为**待真机/故障注入**（设计 §7-C）。
- **CRLF 索引事故与修正（工程留痕）**：首次 commit 因 `core.autocrlf=true` 且工作区为 CRLF，出现 `1418/1418` 全文件行级 diff（仓库 blob 约定为 LF）。修正：`git hash-object -w --path=OSLoader/drivers/stmp_gpmi.c` 生成 LF blob → `git update-index --cacheinfo 100644,<sha>,<path>` → `git commit --amend --no-edit`，最终 `git diff --numstat HEAD~1 HEAD` = 3/3、`git ls-files --eol` = `i/lf w/crlf`。**纪律：每次 `git add` 后必须核对 `git diff --cached --numstat` 是否等于预期改动行。**
- **§9 待验证项状态**：1) 错误描述符完成时 `CURCMDAR` 是否确为错误链地址：**待真机**；2) `MTD_upOpaFin(1)` 与"空页"语义冲突：上层写/擦仅判非 0（D1 保持）；3) COPY 读相位 `return` 未复位 `GPMI_curOpa`：既有行为，本 OP 未触碰；4) 错误描述符 `IRQONCMPLT`：静态构造已确认（`:682-688`/`:855-861`），运行时待真机；5) 其他 `GPMI_curOpa` 分派遗漏：本 OP 未发现新增。
- **回滚**：`git revert 95f8133`。
