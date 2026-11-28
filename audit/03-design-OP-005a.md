# OP-005(a) 阶段 3 单点设计：慢速 SWI 队满静默丢 —— 最小可见化

> **元信息**
> - 生成时间：2026-11-28（Asia/Shanghai）
> - 基线：`upstream/build-125` @ `af6233575451e3a6420320223734e35674069d54`
> - 来源：`audit/02-summary.md` §3.6 Top10 `OP-005`；批 1/批 3 跨模块风险
> - **范围界定（用户已选定）**：本设计**只做 (a) 最小可见化**——返回值检查 + 满队计数 + 失败写 `pRet`；**契约扩展（`LLAPI_CallInfo_t` 错误字段）与 50 条 guest 包装改造留作 OP-005(b)**，不在本次范围
> - 约束：**仅设计，未修改源码**；状态：**待用户批准（阶段 3 门）**

---

## 1. 问题定义

Guest 的慢速 SWI（`swi 0x00/0xAC/0xEE`）在 SVC 异常入口被组装成 `LLAPI_CallInfo_t`，通过 `xQueueSendFromISR()` 投递到深度 8 的 `LLAPI_Queue`，由 `LLAPI_Task` 串行执行。投递**返回值被丢弃**：队列满时（8 条未处理）调用被静默丢弃，Guest 任务并未被挂起（`:294` 的 suspend 只在 LLAPI_Task 侧执行），于是 Guest 继续执行、把这次调用当成功 —— 显示刷新、串口写、FLASH 页写、`SET_SVC_STACK` 等副作用**永久丢失且无任何记录**。

本次目标（最小可见化）：**不改变队列深度、不改 guest ABI**，只让"丢"这件事可被观测、可被 guest 感知到错误。

## 2. 源码证据（当前 HEAD）

### 2.1 投递侧（丢弃点）
`OSLoader/vectors.c:195-211`：
```c
case 0xAC:
case 0:
case 0xEE:
    // vm_in_exception = true;
    currentCall.task   = xTaskGetCurrentTaskHandle();   // :199
    currentCall.SWINum = SWINum;                        // :200
    currentCall.para0  = pRegFram[0 + 2];               // :201
    currentCall.para1  = pRegFram[1 + 2];               // :202
    currentCall.para2  = pRegFram[2 + 2];               // :203
    currentCall.para3  = pRegFram[3 + 2];               // :204
    currentCall.sp     = pRegFram[13 + 2];              // :205
    currentCall.pRet   = &pRegFram[0 + 2];              // :206 指向保存帧 R0 槽
    xQueueSendFromISR(LLAPI_Queue, &currentCall, &SwitchContext);  // :207 返回值丢弃
default:
    vTaskSwitchContext();                                // :209
    break;
```
（`:208` 的 `default:` 是 `case` 落穿目标——**有意**：投递后总是切上下文，让 LLAPI_Task 运行。）

### 2.2 队列与消费侧
`OSLoader/LowLevelAPI/llapi.c:279`：`LLAPI_Queue = xQueueCreate(8, sizeof(LLAPI_CallInfo_t));`（深度 8，无发送侧超时）。
`OSLoader/LowLevelAPI/llapi.c:289-295`：
```c
void __attribute__((target("thumb"))) LLAPI_Task_thumb_entry() {
    LLAPI_CallInfo_t currentCall;
    for (;;) {
        while (xQueueReceive(LLAPI_Queue, &currentCall, portMAX_DELAY) == pdTRUE) {  // :292
            g_llapi_fin = false;        // :293
            vTaskSuspend(currentCall.task);  // :294 挂起发起者，直到本调用处理完
            switch (currentCall.SWINum) {    // :295
```

### 2.3 返回约定（为何 `pRet` 能传递返回值）
- 结构：`OSLoader/LowLevelAPI/llapi.h:21-31`
  ```c
  typedef struct LLAPI_CallInfo_t {
      TaskHandle_t task; uint32_t SWINum;
      uint32_t para0, para1, para2, para3;
      uint32_t *pRet;      // 指向被挂起任务的保存帧 R0
      uint32_t sp;
  } LLAPI_CallInfo_t;      // 无错误码字段
  ```
- Guest 侧包装：`System/utils/sys_llapi.c:12-18` 用 `NAKED` + `swi` + `bx lr`，返回值即 R0；宿主把结果写回 `*pRet` 即写回保存帧 R0。
- 现状：约 50 条 SWI 中只有约 12 处在 llapi.c 写 `pRet`（`llapi.c:425,426,430,533,537,558,562,570,574,593,613,615`）；其余函数要么无返回值，要么**静默不写**——Guest 读到的是保存帧里的陈旧值。

### 2.4 现有可观测通道
`OSLoader/start.c:82-115` `printTaskList()`（由 `vTask1` 每 30 次循环调用，`start.c:121-129`）已用 `printf` 输出 NAND/VM 计数（`:96-104`），是现成的低频统计输出点，可直接追加计数器。

## 3. 最小化修改方案

### M1 `vectors.c:206-209`：检查返回值 + 失败写 `pRet` + 计数
```c
    currentCall.pRet   = &pRegFram[0 + 2];
    if (xQueueSendFromISR(LLAPI_Queue, &currentCall, &SwitchContext) != pdTRUE) {
        g_llapi_drop_cnt++;                 /* 见 M2 定义 */
        *currentCall.pRet = (uint32_t)-1;   /* 写回保存帧 R0：Guest 侧读到 -1 */
    }
default:
    vTaskSwitchContext();
    break;
```
要点：
- 队列满时调用**未入队**，Guest 任务未挂起且随后会被 `vTaskSwitchContext()` 切走/切回，`*pRet` 的写入直接落在该任务的保存帧上，异常返回后 R0 = `0xFFFFFFFF`。
- 保持 `default` 落穿不变（投递成功/失败都切上下文）。
- ISR 内只做加法与一次赋值，无 printf、无阻塞调用。

### M2 `llapi.c`：定义计数器 + 队列水位（在 LLAPI_Task 内统计，ISR 零额外成本）
```c
volatile uint32_t g_llapi_drop_cnt = 0;      /* 队满被丢弃的慢速 SWI 次数 */
volatile uint32_t g_llapi_queue_max = 0;     /* LLAPI_Queue 历史最大占用（0..8） */

/* LLAPI_Task_thumb_entry 内，xQueueReceive 之后 */
UBaseType_t w = uxQueueMessagesWaiting(LLAPI_Queue);
if (w > g_llapi_queue_max) g_llapi_queue_max = w;
```
（`uxQueueMessagesWaiting` 在任务上下文调用安全；不改变消费循环时序。）

### M3 `start.c:100-104` 附近：把计数并入现有状态输出
```c
printf("SWI Queue MaxDepth:%lu\n", g_llapi_queue_max);
printf("SWI Queue Drops:%lu\n",  g_llapi_drop_cnt);
```
需在 `start.c` 现有 `extern` 区（`start.c:65-69` 附近）加 2 行 `extern volatile uint32_t ...;`。

### 设计决策点 D1（`-1` 的适用范围）
把 `0xFFFFFFFF` 写进 R0 对**无返回值 SWI**无害；对**有返回值 SWI**（如 `ll_get_time_us`/`ll_flash_get_pages`）Guest 可能把 `-1` 当巨大数值参与运算。两个选项：
- **D1-A（简单，推荐先行）**：所有被丢弃的慢速 SWI 统一写 `-1`。理由：丢弃已意味着副作用缺失，返回假值比继续返回"看似正常"的陈旧值更诚实；且 `-1` 是 32 位全 1，Guest 侧 `if (ret == (uint32_t)-1)` 可立即识别（契约文档留待 OP-005(b)）。
- **D1-B（保守）**：按 `llapi_code.h` 中"声明了返回值"的 SWI 白名单，仅对无返回值者写 `-1`，有返回值者保持旧状（只计数）。代价：需维护白名单表。
- 建议：**阶段 4 实施 D1-A**，A/B 中确认 Guest 正常路径无 `-1` 误判（正常路径不丢包，故风险仅在异常负载下暴露）。

### 明确不做（留 OP-005(b)）
- 不加深队列（8 → N）：RAM 余量 40,099 B 虽够，但属资源决策，且掩盖问题而非暴露。
- 不改 `LLAPI_CallInfo_t` 结构（不加 `err` 字段）。
- 不改 50 条 `DECDEF_LLSWI` guest 包装的错误处理。
- 不改 `LLAPI_Task` 的串行语义/优先级。

## 4. 预期收益（估算）

- 把"静默丢弃"变为**可量化**：`g_llapi_drop_cnt` / `g_llapi_queue_max` 可直接从既有状态输出读取，用于判断"UI 卡顿/绘制缺块/串口丢字"是否源于 SWI 队满。
- Guest 侧获得最小错误信号：被丢弃调用的 R0 = `0xFFFFFFFF`（配合 OP-005(b) 契约后可由 Guest 判断）。
- 性能：正常路径 +1 次 `xQueueSendFromISR` 返回值判断（纳秒级）；LLAPI_Task 每接收 1 条 +1 次 `uxQueueMessagesWaiting`（极其轻量）。R0 写回仅发生在异常路径。
- 内存：+8 B（两个 `uint32_t`）；代码量：约 +8 行。
- 可维护性：与 OP-002/OP-003 的 `g_mtd_timeout_cnt`、现有 `g_mtd_*_cnt` 形成统一"错误计数进状态输出"风格。

## 5. 风险与副作用

- **R1 `-1` 误用**（D1-A）：Guest 若把 `ll_get_time_*` 等返回值当"上一次时间"做差值，可能得到巨大间隔。缓解：正常负载不触发；异常负载下"巨大值"通常表现为超时/重绘而非崩溃；OP-005(b) 会给出正式错误契约。A/B 需在 Guest 侧搜索所有 `ll_*` 返回值使用点（**待验证**：`System/` 与 `Applications/` 应用侧对返回值的使用方式）。
- **R2 ISR 内写保存帧**：`pRegFram` 是该任务异常入口保存的帧；在 SVC 返回前写入 R0 槽是既有 `pRet` 机制的统一做法（成功路径由 LLAPI_Task 写），无额外竞态（同一任务已在该帧上暂停，单核）。
- **R3 计数器溢出**：`uint32_t` 回绕即可（99% 场景无需处理）；输出为十进制 `%lu`。
- **R4 误报**：`xQueueSendFromISR` 在"队列未满但 `SwitchContext` 需要"时返回 `pdTRUE`，不影响；仅队列满返回 `pdFALSE`。**待验证** FreeRTOS 版本（`OSLoader/Scheduler/`）`xQueueSendFromISR` 在 `pxHigherPriorityTaskWoken` 参数下的返回值语义（标准 FreeRTOS：成功 `pdPASS`，队列满 `errQUEUE_FULL`）。
- 不改 Guest ABI/结构体布局，回滚干净。

## 6. A/B 验证方法

**A. 构建门禁**：clean build 0 error，warning 不增加；`git diff` 仅 `OSLoader/vectors.c`、`OSLoader/LowLevelAPI/llapi.c`、`OSLoader/start.c` 三个文件。

**B. 静态门禁**
- 确认 ISR 分支无 printf/无阻塞/无新增长路径；
- 确认 `LLAPI_Queue` 深度、`LLAPI_CallInfo_t` 布局未变（`llapi.h` diff 为空）；
- 复核 `xQueueSendFromISR` 返回值取值（FreeRTOS 源码 `OSLoader/Scheduler/queue.c`，**待验证**具体语义）。

**C. 运行时验证**
1. 正常启动 + 运行 10 分钟：`SWI Queue Drops: 0`、`SWI Queue MaxDepth` 稳定 ≤ 8（记录峰值，作为后续调优依据）。
2. **人为制造队满（本地验证构建，不合并）**：临时把 `LLAPI_Queue` 深度改为 1 或临时把 LLAPI_Task 优先级降到最低/插入忙等，触发一次绘制风暴，确认：Guest 不崩溃、`SWI Queue Drops` 增长、对应 Guest 调用拿到 `0xFFFFFFFF`（可在 Guest 侧临时打印）。
3. 恢复后跑 UI 密集操作（滚动列表、文件管理器刷新、KhiCAS 绘制），记录 `SWI Queue MaxDepth` 峰值是否接近 8（若接近，说明 OP-005(b) 的"加深队列/背压"确有需求）。

**D. 真机/EMU 说明**：Guest SWI 行为可在 EmuGII 全链路（EMU-01 完成后）观察；此前以 A+B 为合并门禁，C-2 作为可选本地验证。

## 7. 回滚方案

- 单 commit revert（3 文件）。
- 计数变量新增在 `.bss`，无持久状态；`-1` 写回仅异常路径。回滚后立即恢复原"静默丢弃"行为。
- 若只回滚 D1（不写 `-1`）保留计数：拆成两个 commit（M2+M3 计数先行；M1 的 `-1` 写回单独 commit）。

## 8. 待验证项

1. FreeRTOS `xQueueSendFromISR` 返回 `pdFALSE` 的确切条件（队列满）与 `pxHigherPriorityTaskWoken` 无影响。
2. Guest 侧对慢速 SWI 返回值的使用方式（`System/`、`Applications/`，决定 D1-A 风险）。
3. LLAPI_Task 优先级与 UI/显示任务优先级关系（决定"队满是否可达"）——`llapi.c` 创建点与 `FreeRTOSConfig.h` 优先级配置。
4. `g_llapi_fin`（`llapi.c:286,293,635`）语义，确认本 OP 不触碰其不变量。
5. 队满时可用的既有调试输出路径（避免新增 `printf` 到高频路径）。

## 9. 阶段 4 提交边界

- 文件：`OSLoader/vectors.c`、`OSLoader/LowLevelAPI/llapi.c`、`OSLoader/start.c`（各数行）。
- commit message：`llapi: make slow-SWI queue drops observable and report failure to guest (OP-005a)`
- 与 OP-005(b)（契约扩展 + 50 条包装）**分阶段**；本 commit 不改 `llapi.h`。
- 与 OP-004 同为"低风险可观测性"类改动，可同批但独立 commit；固件与模拟器改动严格分离。

## 10. 阶段 4 实施记录（2026-11-28，已完成）

- **分支 / Commit**：`opt/op-005a-swi-visibility` / `4d75862`（父 `8220f95`）；`git diff --numstat HEAD~1 HEAD` = `OSLoader/LowLevelAPI/llapi.c` 9/0、`OSLoader/start.c` 4/0、`OSLoader/vectors.c` 6/1（合计 +19/−1）；`git ls-files --eol` 三文件均 `i/lf w/crlf`，无整文件行尾 diff。
- **落地（按 §3 M1–M3，无偏离，采用 D1-A 全量写 `-1`）**：`OSLoader/vectors.c:26` `extern volatile uint32_t g_llapi_drop_cnt;`，`:208-212` 检查 `xQueueSendFromISR` 返回值，失败时 `g_llapi_drop_cnt++`、`*currentCall.pRet = (uint32_t)-1`，并保留原 `default:` 落穿到 `vTaskSwitchContext()`；`OSLoader/LowLevelAPI/llapi.c:289-290` 定义 `g_llapi_drop_cnt` / `g_llapi_queue_max`，`:299-301` 在 `xQueueReceive` 后用 `uxQueueMessagesWaiting(LLAPI_Queue)` 采样峰值；`OSLoader/start.c:68-69` extern、`:109-110` 输出 `SWI Queue MaxDepth` / `SWI Queue Drops` 两行。`llapi.h` 未改（契约扩展留 OP-005b）。
- **构建门禁**：clean build **0 error / 9 warning**（全部 KhiCAS `-Wregister`，与基线一致）；`System/ExistOS.sys` 5,274,932 B 不变、`OSLoader/OSLoader.sb` 93,568 B、`OSLoader/rom.bin` 93,336 B；`rom.elf` text 91,198 / data 2,104 / bss 390,888 / dec 484,190（SRAM 余约 40,098 B）。日志 `out/phase4/build-op005a-clean.log`。
- **S1 冒烟（正常路径）**：EmuGII 150 s（`out/phase4/emu-s1-op005a/serial150.log`，95 行）与 200 s（`serial200.log`，121 行）：`Virtual Memory Enable.` 1 次、`Booting...` 出现，`System Panic` / `MTD Waiting Timeout` / `psense compare ERROR` 均为 0；guest 已运行并输出任务统计（IDLE/System/UICore 占用、`ZRAM:22/92 KB`），无新告警 ⇒ **正常路径零回归**。
- **§6-C2 队满注入**：**未完成**。三次本地注入尝试分别因 PowerShell 双引号转义、`String.Split` 把字符串当 `char[]` 导致唯一性误判、以及一次完整 `git status` 巨量输出而中止，未产生证据；工作区已用 `git checkout-index -f` 恢复为索引字节，`Select-String TEMP` = 0。因此**失败分支的运行时行为仍为待验证**；其返回码语义已静态确认：`OSLoader/Scheduler/include/queue.h:1241-1242` 宏定义，`OSLoader/Scheduler/queue.c:1304` 成功 `pdPASS`、`:1309` 满队 `errQUEUE_FULL`，故 `!= pdTRUE` 判定正确（§8-1 清零）。
- **计数器读数**：host 侧 `printTaskList`（`OS Loader Info` 横幅与新两行）在 150–200 s 窗口内未出现，**新计数器尚无运行时读数**，登记为待验证（需更长运行或 guest 主动进入 host 状态打印路径）。
- **回滚**：`git revert 4d75862`（3 文件）；计数变量只在 `.bss`，`-1` 写回只发生在异常路径，无 ABI/结构体变化，回滚后立即恢复原"静默丢弃"行为。
- **EMU-01 全链路复核（2026-11-28，`audit/04-emu01-fullchain.md`）**：前文"新计数器尚无运行时读数"已解除——本次 loader + 本次 System 联合运行 120 s，host `printTaskList` 实际执行 2 次（`OS Loader Info` 横幅），实测 `SWI Queue MaxDepth:0`、`SWI Queue Drops:0`，即正常负载下队列无积压、无丢弃；`-1` 失败分支仍需队满注入（EMU 专项/真机），当前仍为待验证。证据 `out/phase4/emu01/serial-op-all.log`。
- **遗留到后续阶段**：OP-005(b) 契约扩展（`LLAPI_CallInfo_t` 错误码字段 + 50 条 guest 包装），以及队满注入的可复现脚本（建议写入仓库外 `out/phase4/`）。
