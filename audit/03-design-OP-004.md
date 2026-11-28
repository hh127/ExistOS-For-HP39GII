# OP-004 阶段 3 单点设计：`VM_Unconscious` 字符串字面量 `strcat`

> **元信息**
> - 生成时间：2026-11-28（Asia/Shanghai）
> - 基线：`upstream/build-125` @ `af6233575451e3a6420320223734e35674069d54`
> - 来源：`audit/02-summary.md` §3.6 Top10 `OP-004`；批 1 风险项（`osloader-core.md`）
> - 定位：**低改动、零功能风险的"热身项"**（数行、panic 路径、可与 OP-001 同批提交）
> - 约束：**仅设计，未修改源码**；状态：**待用户批准（阶段 3 门）**

---

## 1. 问题定义

`VM_Unconscious()`（系统 Panic 显示函数）位于所有异常/致命错误的公共出口。它对调用方传入的**只读字符串字面量**执行 `strcat(res, " ")` —— 向字符串字面量尾部写入 1 字节（C 标准明确为未定义行为），同时把"panic 原因"字符串所在的常量区污染。所有 10 个调用点传入的都是字面量（`"[UND]"`、`"[UNK]"`、`"[SWAP NOT ENABLE]"` 等），因此每次 Panic 都会触发。

附带缺陷：`240 - 8 * strlen(res)` 与 `strcat(res, " ")` 是同一个函数调用的两个实参，**求值顺序未定义**；若 `strcat` 先求值，则 `strlen` 已含追加的空格，x 坐标左移 8 px（显示轻微偏移）。

## 2. 源码证据（当前 HEAD）

`OSLoader/start.c:318-338`：
```c
void VM_Unconscious(TaskHandle_t task, char *res, uint32_t address) {   // :318 形参非 const
    char buf[32];                                                       // :319
    {
        vTaskSuspend(pLLIRQTask);                                       // :324
        vTaskSuspend(pLLAPITask);                                       // :325
        LLIRQ_enable(false);                                            // :326
        uint32_t *pRegFram = (uint32_t *)(((uint32_t *)pSysTask)[1]);   // :328
        pRegFram -= 16;                                                 // :329
        DisplayClean();                                                 // :331
        DisplayFillBox(4, 4, 252, 20, 0);                               // :332
        DisplayPutStr(16, 5, "System Panic! ", 255, 0, 16);             // :333
        DisplayFillBox(8, 24, 248, 120, 208);                           // :334
        if (res != NULL) {
            DisplayPutStr(240 - 8 * strlen(res), 5, strcat(res, " "), 208, 0, 16);  // :337
        }
        DisplayPutStr(24, 16 * 2 - 8, "[ON+F5] > Maintenance Menu", 96, 208, 16);   // :340
        // :352-369 sprintf(buf, ...) 打印 R12/R0/R13/R1/.../CPSR/FAR
```

调用点（全部为字符串字面量，`grep VM_Unconscious` 已确认）：
- `OSLoader/vectors.c:252` `VM_Unconscious(NULL, "[UND]", pRegFram[2 + 15]);`
- `OSLoader/VmMgr/vmMgr.c:174,177,180,183,187,190,193,196`：`"[UNK]"` / `"[ACCESS UNALIGN]"` / `"[INS FETCH]"` / `"[WR RO]"` / `"[MEMORY UNMAP]"` / `"[ZRAM OOM]"` / `"[SWAP NOT ENABLE]"` / `"[???]"`

声明：`OSLoader/vectors.c:238`、`OSLoader/VmMgr/vmMgr.c:158`（均为 `char *res` 原型）。

`DisplayPutStr` 原型：`OSLoader/HAL/display_up.h:38` `bool DisplayPutStr(uint32_t x, uint32_t y, char *s, uint8_t fg, uint8_t bg, uint8_t fontSize);`（非 const，故需本地缓冲）。

平台事实：
- OSLoader 由 boot ROM 载入 SRAM 后执行（`audit/00-baseline.md`：`OSLoader.sb` 93,248 B 载入 512 KiB SRAM）。因此 `.rodata` 大概率位于**可写 SRAM**：写入不会立即触发 MPU/总线错误，而是**静默改写相邻常量**（具体相邻对象取决于链接布局，**待验证** `OSLoader/sys_ld.script`）。若未来改为 NAND XIP 执行，同一代码会变成写只读存储 → 直接 Fault（二次崩溃，可能掩盖原始 panic 原因）。
- 无论落在 SRAM 还是 XIP，均属 C 标准 UB。

## 3. 最小化修改方案

### M1 `start.c:318` 签名 const 化（仅定义 + 2 处声明）
```c
void VM_Unconscious(TaskHandle_t task, const char *res, uint32_t address);
```
调用点无需改动（字面量隐式转 `const char *`，C 中字符串字面量类型为 `char[]`，可直接传）。

### M2 `start.c:336-338` 改为本地缓冲拼接（消除 UB 与求值顺序歧义）
```c
if (res != NULL) {
    char msg[24];                              /* 最长 "[SWAP NOT ENABLE]"=17 + 空格 + NUL = 19 B */
    size_t n = strlen(res);
    if (n > sizeof(msg) - 2) n = sizeof(msg) - 2;
    memcpy(msg, res, n);
    msg[n] = ' ';
    msg[n + 1] = 0;
    int32_t x = 240 - 8 * (int32_t)(n + 1);    /* 与"含空格"文本真实宽度一致 */
    if (x < 0) x = 0;                          /* 防止 uint32 下溢成巨值 */
    DisplayPutStr((uint32_t)x, 5, msg, 208, 0, 16);
}
```
说明：
- 缓冲 24 B 覆盖现有全部调用点（最长 19 B）；截断保护避免未来新增长字符串溢出。
- `x` 用有符号中间量并在 `<0` 时钳位，因为 `DisplayPutStr` 的 x 为 `uint32_t`，负值会变成 4294967xxx（远超面板宽度）。
- `buf[32]`（`:319`）保持不变；本改动不新增栈压力（+24 B，`VM_Unconscious` 运行在 `pSysTask`/异常栈上，**待验证**该栈余量，基线见 `sys_ld.script:104-108` `.sys_stack` 4 KiB 与 `FreeRTOSConfig.h:68,110` 栈保护关闭）。

### M3（可选）`sprintf` 缓冲区加固
`:352-369` 用 `sprintf(buf, ...)` 写 `buf[32]`，现有格式化串最长约 20 B（安全）。本 OP 不改，仅登记：若后续增加字段，应改 `snprintf(buf, sizeof(buf), ...)`。

## 4. 预期收益（估算）

- 消除每 Panic 1 字节的 `.rodata` 写入（UB），消除"panic 显示破坏其他常量"的隐患。
- 消除实参求值顺序导致的 x 偏移 8 px 抖动（显示一致性）。
- 性能：纯函数内几次 strlen/memcpy，panic 路径无性能意义。
- 内存：24 B 栈；代码量：约 +12 / -2 行。
- 风险：**极低**（IRQ 已关闭、任务已挂起、无并发路径；不改任何全局状态）。

## 5. 风险与副作用

- `const` 化：2 处原型 + 1 处定义，无 ABI 影响（同仓库内直调）。
- 显示文本多 1 个尾随空格的宽度被正确计入（原实现可能少算 8 px）→ 视觉上 panic 标题右移/不右移 8 px，属修正。
- 若某调用点未来传入**可写缓冲区并期望被追加空格**，改动后不再被修改 —— 当前无此用法（全部字面量，已 grep 确认）；契约改为 const 后编译器会阻止此类误用。
- 25 B 栈：见 §3 M2 待验证项。

## 6. A/B 验证方法

**A. 构建门禁**：clean build 0 error；warning 不增加；`git diff` 仅 `OSLoader/start.c`（+ 若改声明则 `OSLoader/vectors.c`、`OSLoader/VmMgr/vmMgr.c` 各 1 行）。注意：仅改定义不改变原型时，C 编译器不会报冲突但会保留"弃用 const"隐患，**建议连声明一起改**。

**B. 静态门禁**
- `grep -n 'strcat' OSLoader/` 复核 panic 路径不再有字面量写入（本 OP 只处理该处，其他 `strcat` 另行登记）。
- 编译器 `-Wwrite-strings`（仅本地单文件编译验证，不改构建系统）应无新增诊断。

**C. 运行时验证（模拟器/真机）**
- 触发一次 dump/panic（guest 访问非法地址，或临时在 start.c 注入一次 `VM_Unconscious` 调用——**仅本地验证构建，不合并**），确认：
  1. 屏幕第一行正常显示 `System Panic!` + 原因（含尾随空格，宽度正确）；
  2. 后续寄存器行（`:352-369`）显示不变；
  3. 用链接 `.map` 或 `nm` 对比 panic 前后常量区内容（可在注入版本中 memcmp 检查）—— 应无变化。
- EMU-03（截图自动化）完成后可做视觉回归；此前以人工/日志为准。

## 7. 回滚方案

- 单 commit revert（`start.c` + 2 处原型声明）。
- 无状态、无布局、无协议变化；回滚即恢复原显示（含 UB，但功能可见效果相同）。

## 8. 待验证项

1. `.rodata` 实际所在段与可写性（`OSLoader/sys_ld.script`）；决定"静默污染"还是"直接 Fault"。
2. `VM_Unconscious` 运行栈余量（`pSysTask` 栈大小、`.sys_stack` 4 KiB 是否被异常帧占用）。
3. 是否存在除 `strcat` 外的 panic 路径字面量写入（`vectors.c`/`vmMgr.c` 其他行）。
4. 最长可显示原因的像素宽度（240 - 8*19 = 88，面板宽 256，安全）。

## 9. 阶段 4 提交边界

- 文件：`OSLoader/start.c`（主）、`OSLoader/vectors.c`、`OSLoader/VmMgr/vmMgr.c`（原型 const 化）。
- commit message：`panic: stop writing into string literals in VM_Unconscious (OP-004)`
- 可与 OP-001 同批但**独立 commit**；无模拟器侧改动。

---

## 10. 阶段 4 实施记录（2026-11-28，已完成）

- **Commit**：`8220f95` — `panic: stop writing into string literals in VM_Unconscious (OP-004)`（3 文件 +17/−4：`OSLoader/start.c`、`OSLoader/vectors.c`、`OSLoader/VmMgr/vmMgr.c`）。
- **落地补丁（当前行号）**
  - `OSLoader/start.c:324` 定义改 `void VM_Unconscious(TaskHandle_t task, const char *res, uint32_t address)`。
  - `OSLoader/start.c:343-355` 原 `strcat(res, " ")` 删除，改为局部 `char msg[24]`（`:344`）：`strlen` 截断到 `sizeof(msg)-2`、`memcpy`、追加空格与 NUL、`int32_t x = 240 - 8*(int32_t)(n+1)` 并在 `x < 0` 时钳位 0，最后 `DisplayPutStr((uint32_t)x, 5, msg, 208, 0, 16)`。`.rodata` 字面量不再被写。
  - `OSLoader/vectors.c:243`、`OSLoader/VmMgr/vmMgr.c:158` 原型加 `const`；`vmMgr.c:174-196` 的 8 处字面量调用点无需改动。
- **构建门禁**：clean build **0 error / 9 warning**（零新增）；`ExistOS.sys` 5,274,932 B 不变、`OSLoader.sb` 93,408 B、`rom.bin` 93,172 B；`rom.elf` text 91,033 / data 2,104 / bss 391,052 / dec 484,189。日志：`out/phase4/build-op004-clean.log`。
- **回归（正常路径）**：S1 冒烟 `out/phase4/emu-s1-op004/serial90.log` 91 行；`Virtual Memory Enable.` 1 次、`Booting...` 2 次（双写通道）、`System Panic`/`MTD Waiting Timeout`/`psense compare ERROR` 均 0 —— 仅 panic 路径改动，正常启动零回归。
- **未做**：panic 路径运行时验证（S1 无故障注入，无法触发 `VM_Unconscious`）。因此"字面量不再被改写/显示宽度含尾随空格"仍待真机故障注入或 EMU-03 截图回归（对应 §8-1/§8-2）。
- **§8 待验证项状态**：1) `.rodata` 段可写性：**待验证**（决定原实现是"静默污染"还是"直接 Fault"）；2) `VM_Unconscious` 栈余量：**待验证**（新增 24 B 局部缓冲）；3) 其他 panic 路径字面量写入：已 `grep strcat` 复核 panic 路径无新增；4) 最长原因宽度（240 − 8×19 = 88 < 256）：静态成立。
- **回滚**：`git revert 8220f95`。
