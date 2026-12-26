# 真机 / EMU 未完成验证项汇总（device-pending）

> 用途：把分散在各设计文档 §7、`08-pr-review.md` 与 `TASKS.md`「待验证项」里的**非离线可闭环**项集中登记，作为无真机阶段的交付清单。每项在拿到真机（或补做 EMU 专项）后按「验证方法」取证，再回填对应设计文档并勾掉本表。
>
> 更新：2026-12-26（最终离线交付复验）。来源行号对应当前 `build-125-opt` @ `102a9e0`（+ 本次最终交付 docs）。

> **最终复验（2026-12-26）**：固定 SDE 干净构建 + EMU-02 `lead-final-emu02` PASS + EMU-03 `lead-final-emu03` PASS（golden 3 帧 0.0000）；**真机计数保持 64，无新增/关闭**；详见 `audit/10-final-delivery.md`。
>
> **awardat fork 修复合入追加（2026-12-26）**：新增 D-65–D-75（必须真机 64→75）；对应 `audit/15-awardat-fixes.md`。

## 0. 当前阻塞概览

| 类别 | 数量 | 说明 |
|---|---|---|
| 必须真机 | 75 | USB MSC/NAND 注入/面板时序/真机时序类（含 R4 loader 余量 D-28）；R5a 的 P2-5/P2-7/P2-8/P2-10 静态修复已完成，真机确认仍待（D-13/D-18/D-22/D-23）；R5b 的 P2-6/P2-11/P2-12/P2-13 静态修复已完成，真机确认仍待（D-14/D-19/D-20/D-21），新增 D-29（P3-2 满队列丢键）；OP-025 仅改构建选项（`-fno-exceptions/-fno-rtti`、去 rdimon），无新增真机项；OP-028 仅改构建期 SB 校验与 sbtools 退出码，无新增真机项；OP-038 仅改构建确定性与 CI（默认构建 `sys` 尺寸不变），新增 D-30（SDE 构建 SB 真机烧录/引导）；OP-027 无固件功能变更（仅链接布局 + 头校验），新增 D-31（新 loader 布局/头校验真机引导）；OP-037 启用 sys `--gc-sections`（仅链接/编译选项 + KEEP 修正），新增 D-32（GC 后 CAS/少用功能真机抽检）；OP-026 统一 guest/loader 内存口径（新增 `include/MemLayout.h` + 9 条静态断言 + 3 条链接期 ASSERT + guest 堆上界 clamp），默认构建行为不变，无新增真机项；OP-042 仅防御性契约修正（VROM 加载器死代码/未实现 PWR SWI/`basic_api` VRAM 边界），默认路径不变，无新增真机项；OP-040 仅删除不进镜像的死代码/注释/死配置（固定 SDE 构建逐字节一致），无新增真机项；OP-041 仅统一源码编码/字符集并加编码门禁（镜像逐字节不变），无新增真机项；OP-043 仅头文件自洽/键码单一来源（固定 SDE 镜像逐字节不变），；OP-012 仅防御性边界/静态断言（swap 扇区上界、LLAPI flash 页读写/trim 上界与回绕、MSC 容量负值 clamp），正常路径数值与镜像字节不变，无新增真机项；OP-044 仅把仓外 EMU 验证链固化进 `verification/`（锁定模拟器/fixture/golden，fail-closed），无固件字节变化，无新增真机项；OP-031 仅加固宿主工具源码（sys_signer/sbtools 对不可信输入的边界检查），改动不进入固件镜像（`sys`/`rom.bin` 逐字节不变），无新增真机项；OP-018 统一文件系统就绪契约（mount 成功判据 + 格式化后 remount + crash 日志就绪门 + 配置加载时机），默认未格式化路径已由 EMU-03 覆盖，无新增真机项 |；OP-019（崩溃日志故障路径加固）仅改变崩溃后行为（RAM-only + 串口提示，不触碰正常启动/桌面/FS 路径），无新增真机项；OP-015（显示层边界与面板等待加固）仅加固越界/失败路径与面板等待观测（合法路径坐标本就在面板内），无新增真机项。OP-023/OP-020/OP-014/OP-016（离线批 2，2026-12-12 合并 `3c3ecda`）均为既有缺陷修正/资源回收，未新增真机项，真机计数 32→43（新增 D-33–D-43：OP-013 1、OP-022 1、OP-024 5、OP-011 4）。离线批 4（OP-030/021/017/034，2026-12-12 合并 `e27a5bd`）为 USB/时钟/键盘/tick 的健壮性修复与快路径，真机计数 43→64（新增 D-44–D-64：OP-030 6、OP-021 5、OP-017 5、OP-034 5）。离线批 5（EMU E-01..E-06，2026-12-12 合并 `7c1cbe3`）为纯离线验证链扩展（EMU-03 opt-in --expect-marker / combo: 动作 + golden 扩容 + C5/C6 注入 A/B），无固件改动、无新增真机项，真机计数保持 64。
| EMU 可补做 | 0 | 已全部完成（2026-12-12，批 5）：E-01–E-06 见 08 §48 与 `audit/04-emu-harness-E01E02E03E06.md`、`audit/04-emu-inject-E04E05.md`；E-07/E-08 已于 R4 完成 |
| 仅需用户决策 | 0 | 已全部决策（2026-12-12）：OP-029 选 B 并已实施（`881af96`，见 §3）；OP-035 接受写同步合并窗口并定版参数（见 §3）；OP-036 保持 `VGL_BAND_ROWS=4`（见 §3） |
| 已被后续修复覆盖 | 3 | P1-3、P1-4（降级防御性）、P2-3 已修，见 `03-design-OP-009f.md` |

## 1. 必须真机

| 编号 | 项 | 验证方法 | 来源 |
|---|---|---|---|
| D-01 | OP-001 USB MSC 枚举与 INQUIRY 字段（vendor/product/rev）、LBA40 命令通道往返、cluster3 RAW 读语义（6 项） | 真机 USB 接主机，抓 MSC 枚举与 SCSI 命令 | `03-design-OP-001.md` §9 |
| D-02 | OP-002 真机 NAND 超时/坏块注入（当前仅软件 TEMP 注入） | 真机注入硬件故障/坏块场景，确认 2 s 上限与失败上报 | `TASKS.md:240` |
| D-03 | OP-003 真机 psense 失败注入，确认写/擦错误链命中且返回失败 | 真机 psense 注入脚本 | `TASKS.md:241` |
| D-04 | OP-004 panic 面板人工触发（UND/DAB/VM OOM），确认原因串显示 | 真机触发异常 | `TASKS.md:242` |
| D-05 | OP-005a 队满注入可复现脚本 + 队满失败分支运行时行为 | 真机/EMU 队满注入 | `TASKS.md:243` |
| D-06 | OP-006 V1 `reload_DFLPT_seg()==2` 真实触发频率与 DFLPT 命中场景 | 真机长时间擦写 | `TASKS.md:244` |
| D-07 | OP-006 V5 `VM_Unconscious` 是否返回 | 真机 fault storm | `TASKS.md:244` |
| D-08 | OP-008 V4 `filesCount` 上限与 +1 B/项内存增量；V5 `fonts_hzk` 实际长度；V6 GBK 往返一致性；V7 `getSuffix` 下标；V8 EMU-03 136 px 差异来源 | 真机长名/深层路径边界用例 | `TASKS.md:245` |
| D-09 | OP-009c C4-b 8 循环（单循环只验证进入） | 真机/EMU 长时序按键脚本 | `TASKS.md:246` |
| D-10 | OP-009f V-a 真实掉电时序下停机画面可见；V-b 恢复白闪消除；V-c 对话框期间功耗 | 真机抓屏/功耗计 | `03-design-OP-009f.md` §7 |
| D-11 | OP-009g V-a 插拔 SD/删除正在浏览目录后 UI 不挂；V-b 失败后恢复列表；V-c 频繁失败观感 | 真机文件管理器操作 | `03-design-OP-009g.md` §7 |
| D-12 | R2（P1-1）读错误上报闭环：TinyUSB 2 行 stage 补丁或保守修 | 真机 USB 读失败注入（V4/V5） | `08-pr-review.md` §6 R2 |
| D-13 | P2-7 SYS_DATA LBA 限界 + FTL 减法边界（**静态已完成 R5a `753d268`**：`msc_disk` 限界 + FTL 回绕安全判界；真机确认回绕不可达） | 真机 SCSI 越界 LBA | `08-pr-review.md` P2-7 |
| D-14 | P2-6 OP-002 残余：驱动内无界自旋使 2 s 上限失效（**R5b 已静态完成 `b334e0f`**：28 处 GPMI 自旋有界 + 500 ms 上限 + 重试前通道复位） | 真机 NAND 忙/坏块 | `08-pr-review.md` P2-6 |
| D-15 | P2-9 指示器逐行 `0x2C` 面板假设（golden crop 不覆盖指示器区） | 真机抓屏对比整屏 | `08-pr-review.md` P2-9 |
| D-16 | R4 P2-1 屏障失败中止 suspend 的真机时序验证 | 真机挂起/恢复压力 | `08-pr-review.md` §6 R4 |
| D-17 | R4 P2-2 `restoreBuffer` 失败 emergency 保底的真机内存压力验证 | 真机 KhiCAS 反复进出 | `08-pr-review.md` §6 R4 |
| D-18 | R5 P2-3 KhiCAS `ktimer_start`/`intBit` 复位后二次进入闪烁/定时逻辑（**R5a 已复位 `753d268`**） | 真机二次进入 KhiCAS | `08-pr-review.md` P2-10 |
| D-19 | R5 P2-11 `ui_path_append` 超长路径截断（约 8 层可达；**R5b 已静态完成 `b334e0f`**：截断返回 false、F5 拒删） | 真机深层目录删除用例 | `08-pr-review.md` P2-11 |
| D-20 | R5 P2-12 `UI_OOM` 上下文安全点（**R5b 已静态完成 `b334e0f`**：只置标志，UI 任务安全点渲染） | 真机内存压测 | `08-pr-review.md` P2-12 |
| D-21 | R5 P2-13 SHIFT+ON 退出兜底（**R5b 已静态完成 `b334e0f`**：`XcasExitCb==NULL` 兜底恢复 UI） | 真机 KhiCAS 退出异常 | `08-pr-review.md` P2-13 |
| D-22 | R5 P2-5 `g_pagefault_pending` 计数化后的并发验证（**R5a 已计数化 `753d268`**） | 真机长时间 fault storm | `08-pr-review.md` P2-5 |
| D-23 | R5 P2-8 KhiCAS 1bpp 脏位图临界区（**R5a 已加临界区 + 快照清零 `753d268`**） | 真机 KhiCAS 绘图与 flush 并发 | `08-pr-review.md` P2-8 |
| D-24 | OP-016 SimpShell 退格闪烁（见 02-summary 候选） | 真机 Shell 退格 | `TASKS.md` 待办 |
| D-25 | OP-017 键盘多键/长按矩阵（见 02-summary 候选） | 真机按键矩阵 | `02-summary.md` |
| D-26 | OP-021/OP-022/OP-030 数据完整性与电源（见 02-summary 候选） | 真机断电/电池 | `02-summary.md` |
| D-27 | OP-020 KhiCAS 桩缺陷闭环（静态修可先做，结局需真机 KhiCAS） | 真机 KhiCAS 交互 | `02-summary.md` |
| D-28 | loader 加载区余量（R4 首次改 OSLoader，R5a +216/+208、R5b +544/+544：`rom.bin` **96,472** / `sb` **96,704**（OP-027 布局回收 −712/−704），较 2026-11-28 门禁 93,760/93,984 累计 **+2,712/+2,720 B**） | 真机 NAND 引导加载新 `OSLoader.sb`，确认引导区余量充足、无覆盖 | `03-design-OP-009h.md` §5 |
| D-29 | R5b P3-2 满队列丢键/`Ovf` 计数真实性（**R5b 已非阻塞 `b334e0f`**） | 真机连按/长按 | `08-pr-review.md` P3-2 |
| D-30 | SDE 构建的 `OSLoader.sb` 真机烧录/引导（头部 timestamp 固定、随机填充置零，字节与旧版不同） | 真机 NAND 引导加载 SDE 版 SB | `03-design-OP-038.md` §7 V-b |
| D-31 | OP-027 新 loader 布局与头校验语义真机复核（段合并、`rom.bin` 96,472 / `sb` 96,704；单魔数损坏镜像应被拒绝并显示 `No System Installed`） | 真机 NAND 引导新 `OSLoader.sb` + 基本 UI 抽查（损坏镜像烧写为可选高风险） | `03-design-OP-027.md` §6 |
| D-32 | OP-037 gc 后 KhiCAS 实际 CAS 运算与较少使用功能抽检（GC 依赖静态可达性，整数常量函数指针表无静态保证） | 真机 KhiCAS 运算抽查 | `03-design-OP-037.md` §6 V-a |
| D-33 | OP-013 loader-RAM 越权拒绝后的真机全链路回归（启动、桌面交互、常用功能抽检） | 真机常规启动+桌面交互 | `03-design-OP-013.md` §残余 |
| D-34 | OP-022 1 kHz tick 标定真机对照（当前 `+1` 稳态语义仅 EmuGII 定时器模型支持） | 真机秒表 10 min 对照；回滚 `counts-1u`→`counts` | `03-design-OP-022.md` §残余 |
| D-35 | OP-024 按键后 PrintTask `Key IRQ:n` 递增，且不再每键一行串口输出 | 真机连按/长按观察 30 s 状态块 | `03-design-OP-024.md` §残余 |
| D-36 | OP-024 USB 插拔/掉电事件标记延迟 ≤200 ms 且不丢 | 真机插拔 USB + 串口观察 | 同上 |
| D-37 | OP-024 EDB PING 挂起 USB Log 后制造事件，恢复后核对 `ISRLOG: N event(s) dropped`（32 深环） | 真机 EDB PING + 事件注入 | 同上 |
| D-38 | OP-024 大批 MTD/格式化压力下 `psense`/`MTD Waiting Timeout` 等故障标记仍可见 | 真机 NAND 压测 | 同上 |
| D-39 | OP-024 电池报告 3 s→15 s 的粒度满足现场诊断 | 真机长跑观察串口 | 同上 |
| D-40 | OP-011 MSC 大文件写入 + guest `f_sync` 后读回一致 | 真机 MSC 大文件读写+读回校验 | `03-design-OP-011.md` §残余 |
| D-41 | OP-011 反复插拔 MSC 与 guest 写并发无损坏 | 真机插拔压力 | 同上 |
| D-42 | OP-011 CDC clearall 后重启/重新枚举正常 | 真机 CDC 命令 + 重启 | 同上 |
| D-43 | OP-011 大量脏页时 `f_sync` 时延 <5 s 超时阈值 | 真机大量写后 f_sync 计时 | 同上 |
| D-44 | OP-030 USB 拔出后 `DCD_EVENT_UNPLUGGED` 上报、主机侧 connected/addressed/cfg 清零 | 真机拔插 USB 观察 CDC/MSC 重枚举 | `03-design-OP-030.md` §残余 |
| D-45 | OP-030 DeviceAddr 在 EP0 IN 状态阶段前装载、首次枚举地址稳定 | 真机首次枚举后地址通信回归 | 同上 |
| D-46 | OP-030 EP0 SETUP 忙等 1000 µs 超时后 USB 服务恢复（不再 3 s 停摆） | 真机 USB 异常/热插拔压力 | 同上 |
| D-47 | OP-030 CDC 768 B 大包不静默截断 | 真机 768 B 连续串口输出比对 | 同上 |
| D-48 | OP-030 串口日志环回绕 1 B 边界不越界 | 真机长时间满日志输出 | 同上 |
| D-49 | OP-030 USB 常规枚举/MSC/CDC 传输回归 | 真机 MSC+CDC 基本功能 | 同上 |
| D-50 | OP-021 PLL LOCK 1 ms 有界等待下默认频率与基线一致 | 真机频率/串口计时基线 | `03-design-OP-021.md` §9 |
| D-51 | OP-021 冷启动压力/欠压上电不挂死 | 真机反复冷启动 + 低压 | 同上 |
| D-52 | OP-021 非法分频注入（CPU_DIV>1023 / HCLK_DIV>31）被拒绝 | 真机/调试注入 | 同上 |
| D-53 | OP-021 分频边界 1/1023/31 下时钟正确 | 真机频率实测 | 同上 |
| D-54 | OP-021 默认初始化写值下功耗/频率与基线一致 | 真机功耗测量 | 同上 |
| D-55 | OP-017 ON 键真机极性/电平（EmuGII 模型高有效） | 真机按键电平测量 | `03-design-OP-017.md` §9 |
| D-56 | OP-017 ON+F5 同批按下进入 Device Maintenance Menu | 真机同批按键 + 截图 | 同上 |
| D-57 | OP-017 ON+F6/F3 复位/关机组合 | 真机组合键 | 同上 |
| D-58 | OP-017 ON+F2 截屏/对比度组合 | 真机组合键 | 同上 |
| D-59 | OP-017 单键与先后按矩阵回归 | 真机矩阵回归 | 同上 |
| D-60 | OP-034 临界区压测下 tick 补偿不积压（Pend 有界） | 真机长跑串口 Tick Stats | `03-design-OP-034.md` §残余 |
| D-61 | OP-034 guest 时间漂移 30 min 内低于阈值 | 真机时钟对比 | 同上 |
| D-62 | OP-034 并发临界区 + IRQ 下无丢中断 | 真机压力 | 同上 |
| D-63 | OP-034 睡眠/唤醒后 tick 补偿与时间正确 | 真机睡眠唤醒 | 同上 |
| D-64 | OP-034 30 min 长稳无挂死/无 tick livelock | 真机长跑 | 同上 |
| D-65 | A1：重启后 `enable_mem_swap` 持久化（设置页打开 MEM SWAP → 断电重启仍为开） | 真机修改设置→重启→读 `/config.json` 与设置页 | `15-awardat-fixes.md` A1 |
| D-66 | A2：非法 GET/RESTORE_CONTEXT 指针被拒；正常启动/中断/上下文切换不受影响 | 真机或 TEMP 非法参数注入 | `15-awardat-fixes.md` A2 |
| D-67 | A3：合法 EDB 刷写流程完整；畸形 ERASEB/PROGP/MKNCB 返回 ERR 且 NAND 不被改写 | 真机 EDB + 手工 CDC 命令 | `15-awardat-fixes.md` A3 |
| D-68 | A4：EDB PING 后直接关端口/拔线，任务与 VM 恢复、档位恢复、可继续用；REBOOT 路径无回归 | 真机 CDC/EDB 会话 | `15-awardat-fixes.md` A4 |
| D-69 | B1：CPU BUSY 长时间置位时 480→标准/省电降频仍生效，重复改频无回归 | 真机设置页切档 + 串口频率读数 | `15-awardat-fixes.md` B1 |
| D-70 | A5a：FTL `mark_bad`/`copy` 分配失败注入，确认安全返回、无空指针解引用/泄漏 | OOM 注入（EMU 或真机低内存） | `15-awardat-fixes.md` §5.1 |
| D-71 | A5b：坏块缓存多次探测/GC 结果一致，并测真机读次数/耗时（EMU 90 s `Flash IO_Reads` 无可测差异） | 真机坏块场景 + 计时/计数 | `15-awardat-fixes.md` §5.2 |
| D-72 | A6：KhiCAS `screen_1bpp` 改 4 KB 堆分配后，进入/退出与低内存行为正常（e03 EMU golden 已 PASS） | 真机低内存抽检 | `15-awardat-fixes.md` §5.3 |
| D-73 | A7a：KhiCAS 文件浏览器能看到 `samples/` 等无扩展名目录/文件（0 字节文件判目录仍受 Libs 限制） | 真机文件浏览器 | `15-awardat-fixes.md` §5.4 |
| D-74 | A7b：KhiCAS 新建/保存空文件成功，不再因 `f_expand(0)` 失败 | 真机新建空脚本/文件 | `15-awardat-fixes.md` §5.4 |
| D-75 | A7c：vGL_getkey 5 ms 延迟后按键无丢失/明显延迟，待机电流是否下降 | 真机按键 + 电流表 | `15-awardat-fixes.md` §5.4 |


## 2. EMU 可补做（无需真机）

| 编号 | 项 | 方法 | 备注 |
|---|---|---|---|
| E-01 | ✅ 已完成（2026-12-12，08 §48）：EMU-03 V2（按键注入稳定性，ENTER 600 ms 仍非 100%） | 加长按住/多次注入 | `06-emu03-graphics-keys.md` |
| E-02 | ✅ 已完成（2026-12-12，08 §48）：EMU-03 V4（长时序/多窗口截图用例） | 扩展 `emu03.py` 调度 | 同上 |
| E-03 | ✅ 已完成（2026-12-12，08 §48）：EMU-03 V5（golden 集扩容到 260 s / KhiCAS 帧） | `--update-golden` 需单独评审后使用 | 同上；golden 已于 2026-12-26 入库 `verification/golden/e03-khicas-260/`，仓内复验 `e03-shipped-r01` 4/4 ratio 0；OP-036 已产出 KhiCAS 横幅候选帧 `out/op036/shots/emu03-khicas-banner.png`（sha `38bb176c…`，1bpp 渲染与改前逐字节一致） |
| E-04 | ✅ 已完成（2026-12-12，08 §48）：C5 异步回退 + 缓冲中毒注入 | TEMP 注入 + EMU-03 | `03-design-OP-009-C4C6.md` §14 |
| E-05 | ✅ 已完成（2026-12-12，08 §48）：C6 跳过 barrier 注入 | 同上 | 同上 |
| E-06 | ✅ 已完成（2026-12-12，08 §48）：C4-b 8 循环（受 300 s 上限/丢键限制） | 分片运行或提高 `--seconds` | `TASKS.md:246` |
| E-07 | ✅ 已完成（R4） | TEMP 强制首次 `DisplayBeginSuspend` 失败 + EMU-03 | `op009h-r4-tempe07` PASS：串口 `SystemUISuspend: display barrier timeout, suspend aborted.`、KhiCAS 未挂起仍可进/退、恢复 0.000206、panic 0；见 `03-design-OP-009h.md` §3.2 |
| E-08 | ✅ 已完成（R4） | TEMP 强制首次 `restoreBuffer` 分配失败 + EMU-03 | `op009h-r4-tempe08` PASS：串口 `UI display: restore buffer failed, using emergency buffer.`、桌面恢复（ratio 0.0188、无冻屏）、Flush 11→27、panic 0；见 §3.2 |

## 3. 已决策事项（2026-12-12 用户确认）

- **OP-029**：决策分析已出（`audit/03-design-OP-029.md`，commit `4a62c77`；0 代码/工具/构建改动，canonical 构建产物字节不变；EMU-02 `lead-op029-emu02` PASS、EMU-03 `lead-op029-emu03b` PASS）。**已决策（2026-12-12）**：**Q1 不要求抗 T3**（持 `-z` 工具重打包者不在威胁模型内）；**Q2 选 B**（明示 unsigned/development + 每版自动生成 SHA-256 清单）；**Q3 不写 OTP**（C 不实施）。**已实施 `881af96`**：`Script/gen_release_manifest.cmake` + 非默认 CMake target `release-manifest` + README/README_en 签名状态提示 + CI 生成并随发布上传；0 固件源码改动、`sys`/`rom.bin` 逐字节不变、manifest `sha256sum -c` 3/3 OK、EMU-02 `lead-op029b-emu02` PASS（详见 `audit/03-design-OP-029.md` §10）。

- **OP-035**：写同步合并的掉电窗口与参数已获用户确认。`khicas_stub.cpp:587-611,763-782` 把同一句柄同逻辑写序列内的 `f_sync` 合并为「≤4096 B 或 ≤500 ms」，`Bfile_CloseFile_OS` 是提交点；正常保存返回后完整性不变，但写入到 close 之间掉电可能丢失最多一个尾部块（≤4096 B）。同时待确认参数 `BF_SYNC_MAX_BYTES`/`BF_SYNC_MAX_AGE_MS` 是否按 4096 B/500 ms 定版（若要求「每次 write 返回即落盘」则回滚该 coalescing，回滚命令见 `audit/03-design-OP-035.md` §7）。**已确认（2026-12-12）**：接受该掉电窗口；`BF_SYNC_MAX_BYTES=4096`/`BF_SYNC_MAX_AGE_MS=500` 按此定版；不新增真机项（不安排真机掉电测试），真机计数保持 32。

- **OP-036**：已确认保持 `VGL_BAND_ROWS=4`（净 guest 堆回收 31,488 B；不改 8/16 行）。

## 4. 使用约定

- 每完成一项：在对应设计文档 §7 勾掉/补证据，再更新本表计数（§0）。
- 真机证据要求：抓屏/串口日志/功耗读数至少其一，全部落到 `out/`（仓外）；文档只引用路径与结论。
- 本表不重复 `TASKS.md` 的看板细节；两处冲突时以设计文档 §7 与实测日志为准。
