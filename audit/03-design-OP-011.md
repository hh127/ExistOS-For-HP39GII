# OP-011: FTL_Sync / FTL_ClearAllSector 队列化（正确性）

- 分支: `opt/op-011-ftl-sync`（base `3e197bc`）
- 相关: `audit/03-design-OP-035.md`（FTL_Sync 返回 int 并接入 CTRL_SYNC 的 SWI 契约）
- 本记录只依据当前仓库源码与本机实测，不引用历史分支结论。

**结论**: 两个绕过 FTL 服务任务的 dhara map 入口（`FTL_Sync`、`FTL_ClearAllSector`）改为 FTL 操作队列请求，由唯一 FTL worker 串行执行，并加 5 s 等待上限。宿主 stub-FTL 并发 A/B 从 5/5 损坏变为 5/5 干净；固件 rom.bin +300 B；EMU-02 PASS、EMU-03 PASS（见 5.3）。

## 1. 动机

guest 文件系统的 `f_sync` 路径为
`ff.c sync_fs -> disk_ioctl(CTRL_SYNC) -> ll_flash_sync -> LL_SWI_FLASH_SYNC -> FTL_Sync`，
它在 guest 任务里直接调用 dhara 的 `dhara_map_sync`。同时 USB MSC 停机回调（TinyUSB 任务）、CDC `clearall`（`FTL_ClearAllSector`）也会直接调用 dhara map 接口。这些调用与 MSC/LLAPI 的读写 trim 落在同一个 `struct dhara_map FTLmap` 上，而 dhara 的 journal/map 没有任何内部锁：

- `dhara_map_sync` 会循环 `raw_gc`/`pad_queue`，改写 journal 索引并写 checkpoint 页；
- `dhara_map_write`/`trim` 同样改写 journal/页映射。

两条任务路径并发进入 dhara 时，journal 计数、checkpoint、页映射可能交错，导致写丢失或读回旧/错误数据（map/journal 数据竞争）。`FTL_ReadSector`/`FTL_WriteSector`/`FTL_TrimSector` 早已经 `FTL_Operates_Queue` 由 FTL 任务串行执行，`FTL_Sync` 与 `FTL_ClearAllSector` 是漏网的两个直通入口。OP-035 之后 `FTL_Sync` 已是 `int` 且其返回值透传给 guest，本 OP 保持该契约不变，只把执行位置移进队列。

## 2. 源码证据

修改前（base `3e197bc`）:

- `OSLoader/HAL/FTL_up.c:187-189` — `void FTL_ClearAllSector() { dhara_map_clear(&FTLmap); }`，完全绕过队列。
- `OSLoader/HAL/FTL_up.c:405-437` — `int FTL_Sync()` 直接 `dhara_map_sync(&FTLmap, &err)` 后返回；紧随其后的队列化代码被整段注释（`:424-434`，含 `xQueueSend`/`xTaskNotifyWait` 与 `return retVal;`）。
- `OSLoader/HAL/FTL_up.c:273` — FTL worker: `xQueueReceive(FTL_Operates_Queue, &curOpa, portMAX_DELAY)`；各分支 `xTaskNotify(curOpa.task, ret, eSetValueWithOverwrite)`（`:291/:311/:317/:326`）是唯一串行化出口。

并发来源（当前源码行号）:

- guest f_sync: `System/filesystem/fatfs/ff.c:1099-1100` `disk_ioctl(fs->pdrv, CTRL_SYNC, 0)`；`System/filesystem/fatfs/diskio.c:103-109` `CTRL_SYNC -> ll_flash_sync()`（非 0 返回 `RES_ERROR`）；`OSLoader/LowLevelAPI/llapi.c:696-703` `LL_SWI_FLASH_SYNC -> int ret = FTL_Sync()`，返回值写回 `*currentCall.pRet`（OP-035 契约）。
- USB MSC: `OSLoader/msc_disk.c:256-283` `tud_msc_start_stop_cb`（TinyUSB 任务）在 `:266`、`:275` 调 `FTL_Sync()`。
- System 任务退出 MSC: `OSLoader/start.c:279-283` `FTL_Sync()`。
- CDC 命令: `OSLoader/start.c:692-696` `"clearall" -> FTL_ClearAllSector(); printf("clear all sector.\n");`（任务上下文，非 ISR）。
- 竞争对象: `OSLoader/Component3rd/dhara/map.c:490-510` `dhara_map_sync`（`dhara_journal_is_clean/peek/raw_gc/pad_queue/dequeue`），以及同文件的 `dhara_map_write/trim/read`；journal 状态在各 API 间共享，无锁。
- 任务优先级: `OSLoader/start.c:1143` `xTaskCreate(vFTLSvc, "FTL Svc", ..., configMAX_PRIORITIES - 3, ...)`；调用方（TinyUSB MAX-4、LLAPI MAX-5、System MAX-7）均低于 FTL worker，不存在 worker 反被调用者阻塞的死锁结构。
- 全部调用点均为 FreeRTOS 任务上下文，无 `...FromISR` 语义需求。

## 3. 最小修改

只改 2 个文件（`git show --stat faf4719`：2 files changed, 50 insertions(+), 22 deletions(-)）：

- `OSLoader/HAL/FTL_up.h:24-30` — `enum FTL_OPAS` 增加 `FTL_CLEAR_ALL`（`FTL_SYNC` 已存在）。
- `OSLoader/HAL/FTL_up.c:169-171` — `#define FTL_QUEUE_TIMEOUT_MS 5000`，注释说明用途。
- `OSLoader/HAL/FTL_up.c:191-214` — `FTL_ClearAllSector`：`!FTL_inited()` 直接返回；填 `newOpa.opa = FTL_CLEAR_ALL; newOpa.task = xTaskGetCurrentTaskHandle()`；`xTaskNotifyStateClear(NULL)` 后 `xQueueSend(..., FTL_QUEUE_TIMEOUT_MS)`，失败 `FTL_WARN("FTL CLEAR QUEUE FULL\n")` 返回；再 `xTaskNotifyWait(..., FTL_QUEUE_TIMEOUT_MS)`，失败 `FTL_WARN("FTL CLEAR TIMEOUT\n")` 返回；`retVal` 非 0 打 `FTL CLEAR FAIL`。
- `OSLoader/HAL/FTL_up.c:329-334` — FTL_task 新增 `case FTL_CLEAR_ALL:` 在 worker 上下文执行 `dhara_map_clear(&FTLmap)`，`ret = 0`，`xTaskNotify` 回报。
- `OSLoader/HAL/FTL_up.c:439-464` — `FTL_Sync`：保留 OP-035 的 `int` 契约；`!FTL_inited() -> -1`；入队 `FTL_SYNC`（同 5 s 上限，失败 `FTL SYNC QUEUE FULL -> -1`）；等待 notify（失败 `FTL SYNC TIMEOUT -> -1`）；`retVal` 非 0 打 `FTL SYNC FAIL:%d`，成功后保持原有 `INFO("Sync.\n")`，返回 `retVal`。删除旧注释死代码（原 `:424-434`）。
- 未改：dhara 库、调用方（msc_disk.c/start.c/llapi.c 无 diff）、LLAPI SWI 返回值契约、队列深度 32、其它 FTL 操作仍为 `portMAX_DELAY`（本 OP 范围外）。

## 4. 预期收益

1. 正确性：所有 `dhara_map_*` 调用现在只发生在 FTL worker 任务上下文，guest `f_sync` 与 MSC/LLAPI 写不再交错破坏 journal/map。
2. 顺序语义：入队的 MSC 写先于 guest sync 执行，因此 sync 返回时先前写刷盘完成（MSC 停机 sync 也会等待在途写完成）。
3. 可诊断性/防挂死：队列满或 worker 异常时 5 s 后返回 -1，guest 通过 OP-035 契约看到 `FR_DISK_ERR`，而不是无限阻塞或静默丢数据。
4. 代码体积代价：rom +300 B（见 5.2）。

## 5. A/B 验证

### 5.1 宿主 stub-FTL 并发基准（正确性 A/B）

Harness（新建，位于 `out/op011/host/`，不属于仓库源码）：`nand_ram.c` 提供真实 `struct dhara_nand` 的 RAM 实现（2048 B 页、64 页/块、64 块、programmed 位图；每个 NAND 操作后 `SwitchToThread()` 强制交错）；`ftl_ab.c` 链接仓库内真实 `OSLoader/Component3rd/dhara/{map,journal,error}.c`，用线程模拟 FTL worker 顺序消费操作队列。两个变体：

- `base`：guest 线程直接 `dhara_map_sync`（等价 base 固件行为），同时 worker 线程执行 MSC 写；
- `new`：guest 的 sync 也入队，由 worker 串行执行（等价本 OP 行为）。

每次运行 128 次 guest 写 + 128 次 MSC 写 + 128 次 sync，结束后单线程 final sync，并新建 `dhara_map_init+resume` 模拟掉电恢复，读回最后 16 个扇区校验；60 s 看门狗。命令 `./ftl_ab.exe <base|new> 128`，各 5 次：

| 变体 | 干净轮次 | 校验失配扇区（16 中） | NAND program | NAND erase |
|---|---|---|---|---|
| base | 0/5 | 1, 3, 7, 4, 1 | 405, 410, 397, 397, 400 | 38, 39, 41, 37, 38 |
| new | 5/5 | 0, 0, 0, 0, 0 | 384, 384, 384, 384, 384 | 32, 32, 32, 32, 32 |

（base 变体中有 4/5 轮同时在“power-cycle 后读回”阶段失配；base 的 NAND program/erase 更高是并发 checkpoint/GC 重复写所致。完整日志 `out/op011/host-ab.log`。）

结论：直通 sync 在并发下确实产生错误数据（journal/map 交错破坏），队列化后 5/5 干净。该实验是调度注入式正确性 A/B，不等价于真机时序；但它直接覆盖本次修改的数据结构竞争。

### 5.2 固件构建 A/B

同一 `SOURCE_DATE_EPOCH=1700000000` Release 构建：

| 指标 | base `3e197bc` | 修改后 `faf4719` |
|---|---|---|
| 构建结果 | 0 error / 9 warning | 0 error / 9 warning |
| rom.bin 大小 | 97,308 B | 97,608 B（+300） |
| rom.bin sha256 | `f3d530c998c99ffe797ccdf209495c230a6d4b28d3b5b26d05a9ba4969757721` | `3025cbd365b50527b6871a08b43de1f79014bd2ba99d38d7bb9c7941759e18f8` |
| rom.elf text/data/bss | 95192 / 2116 / 386812 | 95492 / 2116 / 386512 |
| ExistOS.sys | 见下 | 4,658,568 B, sha256 `ad8fd1effd500497082461a1bdc39f1e533ef2b19971659c43255f8e955b2e33` |

9 个 warning 全部来自 `Libs/src/khicas` 的 `-Wregister`（threaded.h/gen.h/gausspol.h），与 base 一致。注：System 的 `sys.elf` 链接需要构建目录相对路径 `../../fonts/fonts_hzk16s.ld` 可解析；在本机通过 `D:\github\HP39GLL\wt\fonts` → 仓库 `wt/op011/fonts` 的目录联接（junction，worktree 外环境设置，非源码改动）解决。该 prerequisite 与 `audit/03-design-OP-035.md:134` 一致。

### 5.3 门禁

- **EMU-02**: `"$PY" verification/emugii_gate.py --tag op011-emu02 --skip-build --seconds 90`
  verdict **PASS**；head `faf4719`，git_dirty=false；serial 115 行；markers: Booting...
×2, System Booting...×1, SYSTEM STATUS×1, Virtual Memory Enable.×1；panic/timeout/psense/noSystem/interrupted 全 0；injected sys sha256 与构建产物一致。
  产物: `D:\github\HP39GLL\wt\out\emu02\runs\op011-emu02\{result.json,serial.log,flash-injected.bin}`。
- **EMU-03**（clean 树最终复跑）: `"$PY" verification/emu03_visual.py --repo D:/github/HP39GLL/wt/op011 --tag op011-emu03-clean --seconds 250 --qmp-port 43463 --schedule "f2@142,200,230" --key-hold-ms 600 --golden-set desktop2 --diff-crop 22,190,553,409`
  verdict **PASS**（exit 0）；head `039a81a`（docs commit），git_dirty=false；serial 174 行；shots t=200/230；与 golden `desktop2` 逐帧 **match ratio=0.0000（0/116,289 px，阈值 0.005）**；markers 全 0（panic/timeout/psense/noSystem/interrupted）。
  产物: `D:\github\HP39GLL\wt\out\emu03\runs\op011-emu03-clean\{result.json,shot-200.png,shot-230.png,serial.log}`。
  （过程记录：首轮按任务模板无 `--schedule` 的 `op011-emu03` shots t=20/45/75/100 与 desktop2 的 200/230/260 帧无交集，golden 全 `missing`（空洞 PASS）；随后 `op011-emu03-golden`（head `faf4719`，dirty=true 仅因设计文档尚未跟踪）以仓库既有标准参数 `--schedule "f2@142,200,230" --key-hold-ms 600` 真实 match 0.0000；最终在本 docs commit 后 clean 树复跑即上表。）

说明：任务书模板把 EMU-03 写成 `emugii_gate.py --qmp-port ... --golden-set ... --diff-crop ...`，但 `emugii_gate.py` 的 argparse 不接受这三个参数（会直接退出），仓库里这三个参数属于 `verification/emu03_visual.py`；按 `out/emu03/runs/op038..op044` 的既有方式调用 `emu03_visual.py`（同样的 golden set/crop/qmp 端口参数）。

## 6. 风险与残余风险

1. **5 s 超时是新行为**：`dhara_map_sync` 最坏情况要 flush 整个 journal 并做 `DHARA_MAX_RETRIES=8` 次重试，慢 NAND 上可能超过 5 s。此时 sync 返回 -1（guest 得到 `FR_DISK_ERR`），clearall 只打 warn 日志。未在真机测量最坏 sync 时延 —— 需要真机测（见下）。
2. **FTL_ClearAllSector 变为异步返回**：它 `void`，队列化后调用点 `start.c:693` 在入队/等待完成后才 printf 并跳转，语义与直调近似，但超时情况下 clearall 可能未实际完成；属于低概率行为变化。
3. **队列满风险低**：深度 32；只有同时有 >32 个在途 FTL 操作才可能满（同步调用者最多 MSC/LLAPI/System 数个任务）。
4. **优先级/阻塞**：FTL worker（MAX-3）可抢占所有调用者；调用者阻塞在 notify 上且 worker 不依赖调用者资源，无优先级反转结构。FTL worker 本身若卡在 NAND，调用者最坏等 5 s 后返回错误（此前是 portMAX_DELAY 无限等待）。
5. **门禁不直接压测该竞争**：EMU-02 只验证启动 marker，EMU-03 只验证面板/视觉与 golden 帧；二者不证明 f_sync×MSC 并发在真实 USB 栈/NAND 时序下无问题。正确性主证据是 5.1 的宿主 A/B。
6. **未覆盖**：真机 USB MSC 大文件拷贝与 guest 写并发、DFU/恢复场景、连续 clearall、掉电恢复（harness 只模拟 init+resume）。

建议新增真机条目：
- R1: 挂载 USB MSC 向 FAT 分区拷贝 >10 MB 文件，同时 guest 侧循环写小文件并 `f_sync`，完成后弹出并读回校验。
- R2: 反复插拔 MSC + `f_sync`（含 MSC 停机 sync 返回 false 的路径），验证文件系统可重新挂载。
- R3: CDC `clearall` 后重启，校验分区/交换区状态与 `clear all sector.` 输出。
- R4: 大量脏页后连续 `f_sync`，用串口时间戳测量单次 sync 最大时延，确认 < 5 s；同时观察是否出现 `FTL SYNC TIMEOUT/QUEUE FULL` 日志。

## 7. 回滚

固件代码回滚（单 commit `faf4719`）：

```
git revert --no-edit faf4719
```

或只还原两个文件：

```
git checkout 3e197bc -- OSLoader/HAL/FTL_up.c OSLoader/HAL/FTL_up.h
```

然后重新 `cmake --build build`。文档回滚：`git revert <docs-commit>`。无数据迁移、无配置/ABI 变化（`FTL_CLEAR_ALL` 仅 FTL_up.c/.h 内部使用）。
