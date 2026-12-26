# System 文件系统适配与应用移植胶水层（批次 5 审计报告）

- **仓库 / 基线**：`D:\github\HP39GLL\ExistOS-For-HP39GII`，分支 `upstream/build-125`，HEAD=`af6233575451e3a6420320223734e35674069d54`（纯净上游；`git status --short` 仅未跟踪 `AGENTS.md`/`audit/`/`out/`）。
- **批次范围**（`audit/coverage.md` 批次 5）：**T1 10 文件 / 4,333 行（100% 逐行）** + **T2 140 文件 / 80,540 行（结构化）** —— FatFs 6/23,439 + GMP 4/6,063 + KhiCAS 头 119/47,717 + LibTomMath 7/2,025 + tjpgdec 4/1,296。
- **审计性质**：只读静态审计；本批未构建、未运行模拟器、未反汇编、未读取 git 历史/其他分支/`out/`/既有报告（零复用）。检索黑名单：`Libs/`（本批 T2 头文件与已登记的只读符号级核对除外）、`System/KLib/`、`build/`、`out/`、`.git/`。
- **数据来源**：三条独立只读子审计（A：SystemFS/FatFs；B：KhiCAS 胶水 + 预编译库 ABI 边界；C：键盘头 + GMP/LibTomMath 头）+ 合并者逐条抽检。标记：`✔`=合并者直接核对到该行；`○`=子审计行号（未逐行重读）；**待验证**=需构建/实测/数据手册/跨模块。
- **ABI 取证方法**：审计环境 PATH 中无 `arm-none-eabi-*`；子审计用本机 Python **只读**解析 `Libs/*.libcpp` 的 ar 归档 + ELF32 `.symtab/.strtab`，得到定义/未定义/强弱与成员归属，**不构成链接验证**（全部结论标 `○`/待验证）。合并者复核：vendored 工具链 `D:\tools\existos-dev\arm\gcc-arm-none-eabi-10.3-2021.10\bin\arm-none-eabi-nm.exe` 实际存在但不在 PATH，本批未使用。
- **基线引用**：`audit/00-baseline.md`（`sys.elf` text 5,265,479 / data 4,948 / bss 28,960；vmROM 6 MiB 已用 83.8%；vmRAM 200 KiB；另见 `SysConf.h:16-18`、`Script/sys_ld.script:1-5`）。未标"实测"的字节数均为**推算**。

---

## 0. 结论摘要（先读这里）

1. **FatFs 上游本体健康、裁剪自洽**（R0.14b，`FFCONF_DEF 86631`：`ffconf.h:5,11,18,116-117,196-197,266,283-285`）；风险集中在 **glue 层**：挂载生命周期、错误不可见、热路径调试输出。
2. **挂载是"双入口半成品"**：`SystemFSInit()` 只 `pvPortMalloc(sizeof(FATFS))`，真正的 `f_mount` 整段被注释（`drivers/SystemFs.c:104-140`）；实际挂载发生在 UI 任务的 `checkFS()`（`UICore.cpp:1096,1105,936-963`）→ 任何先于 UI 的 FS 调用都拿到 `FR_NOT_ENABLED`（`ff.c:3354`）。✔
3. **CrashLog 几乎必然失效**：`main_thread` 在挂载完成前无条件 `crash_log_init()`（`core/main.c:141-144`），`f_mkdir` 失败只打印、仍置 `initialized=true`（`CrashLog.c:46-59`），之后 `f_open("/crash/…")` 必败（`:143-153`）。基线 S2 的 `Failed to create crash directory: 13` 即 **FRESULT 13 = FR_NO_FILESYSTEM**（`ff.h:290`），而非基线注记的 "errno 13=EACCES"——该现象正是"未挂载即建目录"的直接观测。✔
4. **错误链对用户不可见**：`disk_status/disk_initialize` 恒 `RES_OK`（`diskio.c:24-38`），读写失败一律 `RES_PARERR`（`:53-57,75-79`），上层坍缩为 `FR_DISK_ERR`；SWI 队列满静默丢调用（`vectors.c:207`、`llapi.c:279`）→ 写失败无感知。✔
5. **共享 FTL 的并发窗口**：guest 每次 `f_sync` → `CTRL_SYNC`（`ff.c:1099-1100`）→ `FTL_Sync()` **绕过 FTL 操作队列**直接 `dhara_map_sync`（`FTL_up.c:405-420`），而 USB MSC（`start.c:1015`，优先级 `MAX-4`）与 LLAPI 任务（`:1021`，`MAX-5`）可并发访问同一映射 —— 批次 2「`FTL_Sync` 无锁」的 guest 侧后果。✔/○
6. **KhiCAS 胶水有多处正确性缺陷**：`memory_load` 成功即释放并返回 NULL（`khicas_stub.cpp:941-947`）、`Bfile_ReadFile_OS` 读未初始化 `fr`（`:745-755`）、`file_exists` 不 `f_close`（`:555-565`）、`vGL_Initialize` OOM 时 `vPortFree(0x02000000)`（`kcasporing_gl.c:27,415-424`）。
7. **资源浪费与渲染放大并存**：`khicas_1bpp=1`（`gl:51`）下 32,512 B `virtual_screen`（`gl:419-420`）从不参与绘制；4,064 B 1bpp 虚拟屏按行展开，**每行一次 SWI = 127 次/帧**（`gl:57-78`），且 300 ms 无条件全刷（`gl:351-356`）。
8. **ABI 边界成立但存在构建配置漂移疑点**：`Bfile_*/Bdisp_*` 因 `porting.h:93-117` 无 `extern "C"` 而为 C++ 修饰名，与 stub 定义逐一匹配（子审计符号表 ○）；但 `gmp.h:2319-2320` 记录的库构建参数是 Cortex-M7/thumb/hard-float/GCC 7.3.1，与固件 ARM926EJ-S/`-marm`/soft（`System/CMakeLists.txt:67`）不一致 —— **最高优先级待验证项**（§6-V1）。
9. **覆盖完成**：T1 10/10、T2 140/140；合并者抽检 22 组、约 210 行（§8.3），并对草稿 7 处关键结论作修正（§8.4），其中 CP936 双表实为**各 87,172 B（合计 ~174 KB）**，而非草稿的"各 43.6 KB"。

---

## 1. 模块职责与关键文件 / 核心函数

### 1.1 A) 文件系统栈（T1 4 + T2 6）

| 文件 | 行数 | 职责 / 关键符号 |
| :-- | ---: | :-- |
| `System/filesystem/SystemFs.h` | 18 | `SystemFSInit`/`GetFsObj` 声明（`extern "C"`）、路径宏 `FS_FLASH_PATH "/"`(`:13`)、`FS_LVGL_FLASH_PATH "A:"`(`:14`) |
| `System/filesystem/warpper.c` | 89 | newlib 系统调用桩：仅 `_write_r` fd<3 走串口（`:48-57`），其余文件类 `ENOTSUP`（`:42-78`），`fsync` 恒 0（`:82-85`） |
| `System/drivers/SystemFs.c` | 187 | `GetFsObj`(`:91-98`)、`SystemFSInit`(`:100-179`)、`SystemFSDeInit`(`:182-187`) |
| `System/filesystem/fatfs/ffconf.h` | 305 | R0.14b 裁剪：2048 B 扇区（`:196-197`）、LFN=3 堆缓冲（`:116-117`）、CP936（`:87`）、TRIM（`:216`）、可重入 Mutex（`:283-285`） |
| `System/filesystem/fatfs/ff.c` | 7,040 | FatFs 核心（`f_mount:3605`、`f_open:3712`、`f_read:3909`、`f_write:4009`、`f_sync:4130`、`f_getfree:4809`、`f_mkfs:5861`）+ 本地补丁 `FS_DeleteIntFile:3646` / `FS_DeleteFolderOrFile:3692` |
| `System/filesystem/fatfs/ff.h` | 424 | 类型/API：`FATFS.win[2048]`(`:175`)、`FIL.buf[2048]`(`:220`)、`FILINFO`(`:247-258`)、`FRESULT`(`:276-297`) |
| `System/filesystem/fatfs/ffunicode.c` | 15,593 | CP936 双表 `uni2oem936:1895` / `oem2uni936:4623`、`ff_wtoupper:15464` |
| `System/filesystem/fatfs/ffsystem.c` | 172 | FreeRTOS 互斥量适配 `ff_req_grant:122-142`、堆函数 |
| `System/filesystem/fatfs/diskio.c` | 133 | 4 个适配函数 + `disk_ioctl`（SYNC/TRIM/GET_*） |
| `System/filesystem/fatfs/diskio.h` | 77 | `DRESULT/DSTATUS` 与 ioctl 码 |

### 1.2 B) 应用移植胶水（T1 4 + KhiCAS 头 T2）

| 文件 | 行数 | 职责 / 关键符号 |
| :-- | ---: | :-- |
| `System/applications/user/khicas/kcasporing_gl.c` | 2,301 | 虚拟 1bpp 显示 + 键盘/控制台轮询：`vGL_FlushVScreen:53`、`vGL_set_pixel:105`、`vGL_SetPoint:121`、`vGL_GetPoint:132`、`vGL_putChar:148`、`vGL_putString:201`、`vGL_clearArea:244`、`vGL_flushTask:341`、`vGL_concurEnable:384`、`vGL_consoleTask:396`、`vGL_chkEsc:453`、`vGL_getkey:468`；字模 `VGA_Ascii_7x14:764-2301` |
| `System/applications/user/khicas/kcasporing_gl.h` | 37 | `VIR_LCD_PIX_W/H = 256/127`(`:4-5`) + 12 个 API 声明（`extern "C"` 包裹） |
| `System/applications/user/khicas/khicas_stub.cpp` | 1,095 | 宿主符号桩：第一个 `extern "C"`(`:47-426`) 键/设置/时钟/睡眠；**块外 C++ 链接** `Bfile_*/Bdisp_*`(`:428-980`)；第二个 `extern "C"`(`:982-1017`)；`chkEsc`/定时器(`:1020-1093`) |
| `System/applications/user/khicas/CMakeLists.txt` | 25 | `aux_source_directory`(`:4`)、`khicas_lib`(`:7`)、`-marm -Os -DHP39`(`:16-24`)，无 `-fno-exceptions/-fno-rtti` |
| `khicas_ico.c`（T3 数据） | — | `gImage_khicas_ico[2304]`(`:1`)；`UICore.cpp:42` 直接 `#include` 二次编译，`:299` 绘制 |

### 1.3 C) ABI 边界（预编译库）与 D) 键盘/数学头

- **预编译库**：`System/CMakeLists.txt:79-92` 链接 `libkcasgui/libcas/libtommath/libgmp`（`.libcpp`）+ 最后的 `khicas_lib`（单遍归档解析语义正确）；`porting.h:129`（`System` 侧经 `-I Libs/src/khicas` 生效）是宿主 ABI 契约；`Libs/src/khicas/keyboard.h:15-40` 把 `GetKey/IsKeyDown` 等包在 `extern "C"`。
- **键盘头（T1）**：`System/drivers/keyboard.h`(134) 与 `keyboard_gii39.h`(142) 为纯声明头，`Keys_t` 51 键码、`Key_state_t`、`sym_table_t` 与 8 个 API 声明（`:120-128`/`:124-134`）；第一方非 KLib 源码中**未找到这些函数的第一方定义**（§6-V2）。
- **数学头（T2）**：GMP 4 头（`gmp.h`2,329、`longlong.h`2,218、`mpfr.h`1,143、`mpfi.h`373，共 6,063 行）与 LibTomMath 7 头（`tommath.h`585、`tommath_class.h`999、`tommath_superclass.h`76、`mtest/{mpi.h,mpi-config.h,mpi-types.h,logtab.h}`365，共 2,025 行）；第一方 12 个目录 376 个文件中**无源码直接 include** 这些头（全量 grep ○），仅经 `khicas_lib` 的 `-I` 间接存在。
- **tjpgdec（T2）**：入口 `jd_prepare/jd_decomp`（`tjpgd.h:94-95`），配置 `JD_SZBUF=2048/JD_FORMAT=2/JD_FASTDECODE=2`（`tjpgdcnf.h:5-27`）；归档符号扫描确认 4 个预编译库**均不引用**，活跃源码亦无调用（唯一使用者在 T3 `System/disable/jpgViewer.c:211`）→ 当前不占 VROM，仅浪费构建（§5-M9）。

---

## 2. 数据流与控制流

### 2.1 文件系统调用链（guest FatFs → NAND）

```
f_read/f_write（ff.c:3909/4009，2048 B 扇区，簇边界可连续多扇区）
 └ disk_read/disk_write（diskio.c:44-80；LBA 直通，无缓存/无校验）
   └ ll_flash_page_read/write（sys_llapi.c:56-59；统一 swi 封装 sys_llapi.c:12-18）
     └ ROM SWI 向量（vectors.c:214-224）→ 组 LLAPI_CallInfo_t → xQueueSendFromISR（vectors.c:207，队列深 8：llapi.c:279）
       └ LLAPI 任务 vTaskSuspend(调用者)（llapi.c:294）→ 逐 2048 B 页处理（llapi.c:525-537,540-563）
         └ FTL_Read/WriteSector（llapi.c:526,552；偏移 +4096 扇区 = 8 MiB 保留区，SystemConfig.h:140）
           └ FTL 操作队列 + xTaskNotifyWait(portMAX_DELAY)（FTL_up.c:321-346,348-376）
             └ FTL 任务 → dhara → MDT → NAND（○，批次 2 已审）
```

### 2.2 扇区/偏移语义（三层一致，但硬编码耦合）

- guest 扇区 = **2048 B**：`ffconf.h:196-197` → 挂载时 `GET_SECTOR_SIZE`（`ff.c:3383-3385`）→ `diskio.c:119-125` → `ll_flash_get_page_size`（`sys_llapi.c:63`）→ `llapi.c:573-575` → `FTL_GetSectorSize`（`FTL_up.c:317-319`）。✔
- guest LBA 是 **FTL 数据区扇区号（0 基）**，llapi 统一加 `FLASH_FTL_DATA_SECTOR=4096`（`llapi.c:526,552,566,570`）；`GET_SECTOR_COUNT = FTL 容量 - 4096`（`:570`）；MSC 采用同一偏移/块数（`msc_disk.c:219-220`）→ 两者暴露同一 FAT 卷（并发风险见 C5）。
- 硬编码 2048：`llapi.c:521,526-527,546,551` 与共享静态页缓冲 `data_page_buffer[512]`（`:284`）；换 4K 页 NAND 会先在 `ff.c:3385` 被 `FF_MAX_SS` 拒绝，但 ROM 侧仍有潜在越界拷贝（M6）。
- TRIM：`remove_chain` 传 `lba[2]`（`ff.c:1448-1450`）→ `diskio.c:101-110` 逐扇区 `ll_flash_page_trim`。

### 2.3 挂载 / 格式化 / CrashLog 时序（关键缺陷区）

1. `main()` 建 UI 任务：栈 800 words、优先级表达式 `configMAX_CO_ROUTINE_PRIORITIES-3` = −1 → 被内核钳到最高档（`SystemUI.c:299`、`FreeRTOSConfig.h:52,86-87`、`tasks.c:926-929`，批次 4 证据）。
2. `UI_Task`（`UICore.cpp:1096`）：`config_init()`(`:1099`) → `checkFS()`(`:1105`)：`pvPortMalloc(sizeof(FATFS))`(`:939`) → `f_mount(fs,"/",1)`(`:942`)；失败才提示按 F2 并 `f_mkfs("/",0,work,FF_MAX_SS)`（`:950-961`），**格式化后不 remount/不校验**（`:959-963`）→ 依赖 `f_mkfs` 清 `fs_type`（`ff.c:5886`）后的隐式重挂（`ff.c:3332-3389`）。✔
3. 并行地 `main_thread`：`SystemUIInit(); SystemFSInit(); crash_log_init();`（`core/main.c:139-144`）。✔
4. `SystemFSInit()` 的 FATFS 分支只做 `pvPortMalloc(sizeof(FATFS))`（`SystemFs.c:107`），`f_mount`/`f_mkfs` 整段被 `/* */` 注释（`:110-140`），且该 `fs` 未注册/未释放。
5. `crash_log_init()` 无条件 `f_mkdir("/crash")`（`CrashLog.c:44-49`），失败也置 `crash_log_initialized=true`（`:59`）→ 目录永不重试，`crash_log_create_file` 的 `f_open` 必败（`:143-153`）。✔
6. 结论：**FS 就绪状态没有任何单一权威**，UI/主线程/CrashLog/KhiCAS 各自假设已挂载（C1/C2/C17）。

### 2.4 接口契约（新代码实际可用面）

- `warpper.c` **不提供文件 API**：`_open/_read/_lseek/_stat/_unlink/_mkdir/_rename/_fstat/_fcntl/_link` 全部 `ENOTSUP`（`:15-78`）；`_write_r` 仅 fd<3 走 `ll_put_str2`（`:48-57`）；`fsync(fd)` 空实现返回 0（`:82-85`）→ 对调用者谎报"已落盘"。
- 实际文件 API = FatFs 公有 API 直调 + `Bfile_*` 映射：每次打开 `pvPortMalloc(sizeof(FIL))`（`stub:574`）；非只读一律 `FA_OPEN_EXISTING|FA_READ|FA_WRITE`，**丢 mode 语义**（`:580`）；写后必 `f_sync`（`:708`）；`Bfile_CreateFile` 用 `f_expand(size,1)` 预分配（`:634`）；`Bfile_FindFirst` 堆分配 `DIR+FILINFO`（`:825-838`）。
- 路径：`"/"` 无盘符 → `CurrVol`(0)（`ff.c:3150-3156`）；合法盘符为 `"0:"` 或 `"FLASH:"`（`ffconf.h:173-174` + `ff.c:3107-3129`）；**`SystemFs.h:14` 的 `"A:"` 在 `FF_VOLUME_STRS="FLASH"` 下不匹配**，会 `FR_INVALID_DRIVE`（当前仅 T3 `System/disable/SystemFs.c` 使用）。
- 错误映射：`ll_flash_*` 任何非 0 → `RES_PARERR`（`diskio.c:53-57,75-79`）→ `ABORT(fs,FR_DISK_ERR)`（`ff.c:1100,4145`）；`RES_ERROR` 从未使用；`disk_status` 恒 0 使介质永远"就绪/可写"。
- SWI 同步性：向量投递后立即 `portRESTORE_CONTEXT`（`vectors.c:214-224`），"同步"依赖 LLAPI 任务优先级更高（`start.c:1021` vs `:1025`）并 `vTaskSuspend` 调用者（`llapi.c:294`）；队满 `xQueueSendFromISR` 返回值被忽略（`vectors.c:207`）→ 调用丢失、R0 残留。
- 无超时：FTL 队列/完成通知全 `portMAX_DELAY`（`FTL_up.c:341,343,367,373`）；`f_mount` 本身不可重入（`ff.c:3605-3644`，会删旧同步对象 `:3626-3629`），而 `checkFS` 无保护（`UICore.cpp:939-942`，○ FatFs 文档语义）。

### 2.5 KhiCAS 胶水控制流

- **启动**：应用页 F1/回车 `StartKhiCAS()`（`UICore.cpp:698-699`）→ `xTaskCreate(khicasTask,"KhiCAS",KhiCAS_STACK_SIZE,prio=configMAX_PRIORITIES-3)`（`core/main.c:131-133`）；`main.c:146` 的调用仍被注释（正常入口是 UI）。
- **入口**：`khicasTask` 先 `SystemUISuspend()`，再 `testcpp()`，返回后 `SystemUIResume()` + `vTaskDelete(NULL)`（`main.c:119-129`）；`testcpp()` 内 `kcas_main(0,0)`（`test.cpp:327`，反向调用 `libcas:main.o` ○）。
- **显示**：giac → `vGL_SetPoint/vGL_putString` → 写 `screen_1bpp`（1bpp，`gl:105-119`）→ `vGL_flushTask` 每 50 ms 检查 `ImmediateRefrush`（`:341-350`），否则每 6 拍（300 ms）无条件刷（`:351-356`）→ `vGL_FlushVScreen` 逐行展开 256 B 灰度行（`:57-76`）→ **每行一次** `ll_disp_put_area`（`:77`）= 127 次 SWI/帧（`sys_llapi.c:42-44`，`llapi_code.h` 0xEE15）。
- **键盘**：`GetKey`（`stub:235-402`）→ `vGL_getkey`（`gl:468-498`）→ `ll_vm_check_key()` 在 `do…while` 中**忙等状态变化**（`gl:478-483`，无 `vTaskDelay`）；`IsKeyDown` 同源（`stub:142`）。
- **文件**：giac → `Bfile_*`（C++ 修饰名）→ FatFs（`stub:567-980`；`SysConf.h:14` `FS_TYPE=FS_FATFS`，littlefs 分支为死代码）。
- **退出**：shift+ON 在 `GetKey` 内 `XcasExitCb()` → `khicasRunning=false` → `vTaskDelay(1000)` → `SystemUIResume()` → `vTaskDelete(NULL)`（`stub:349-388`），即**在按键处理函数内删除主任务**，刷新/控制台任务靠 `khicasRunning` 轮询自删（`gl:359-362,405-408`）。
- **中断/ESC 链疑似断开**：`vGL_chkEsc`（`gl:453-466`）是唯一置位 `ctrl_c/interrupted` 者，但预编译库不引用 `vGL_chkEsc/chkEsc/interrupted/ctrl_c`（符号扫描 ○）→ 长计算期间 ON 中断路径无调用者（§6-V6）。
- **定时器为死代码**：`SetTimer/KillTimer/kcas_timer`（`stub:1038-1093`）未被任何预编译库引用（○）。

### 2.6 ABI 调用方向与链接名

- 固件提供 → 库调用：C 链接名 `GetKey/IsKeyDown/Setup_GetEntry/Setup_SetEntry/Sleep/RTC_GetTicks/RTC_SetDateTime/vGL_SetPoint/vGL_GetPoint/vGL_putString/vGL_FlushVScreen/khicas_1bpp`（`stub:47-426`、`gl`），声明侧在 `Libs/src/khicas/keyboard.h:15-40`（`extern "C"`）。
- C++ 修饰名：`Bfile_StrToName_ncpy/_NameToStr/_OpenFile_OS/_CreateFile/_CloseFile_OS/_WriteFile_OS/_DeleteEntry/_ReadFile/_GetFileSize_OS/_FindFirst/_FindNext/_FindClose`、`Bdisp_AreaFillVRAM/_AllClr_VRAM` 等（14 组），因为 `porting.h:93-117` 是**普通 C++ 作用域**而 stub 定义也在 `extern "C"` 块之外（`:428-980`）→ 两侧同用 g++ 修饰、签名逐一匹配（○ 符号表）。**若把这些定义移入 `extern "C"` 会立即断链**（M3）。
- 反向：固件 → 库 `kcas_main`（`test.cpp:279,327` → `libcas:main.o`）；库间全局 `LCD_WIDTH_PX/LCD_HEIGHT_PX/shell_fontw/shell_fonth/esc_flag` 由 `libkcasgui` 定义、胶水引用（`gl:366`、`test.cpp:23` ○）。
- 头文件副本：`kcasporing_gl.h` 在 `System/applications/user/khicas/` 与 `Libs/src/khicas/` **SHA256 相同**（`C0FEC6…7380`）；`gl:9`/`stub:22` 是同目录引号包含、`test.cpp:6` 是相对路径包含，实际上都命中**本地副本**（草稿"生效的是 Libs 副本"被修正，§8.4）。

---

## 3. 资源占用（标注推算）

| 项 | 规模 / 位置 | 证据 |
| :-- | :-- | :-- |
| FatFs 静态 RAM | < 16 B（`FatFs[1]`+`Fsid`+`CurrVol`；无 exFAT/DirBuf，LFN 走堆） | `ff.c:464-468,518-520`（○ 行号） |
| `FATFS` 对象 | ≈ 2,108 B（`win[2048]` + 字段），**推算** | `ff.h:132-176` |
| `FIL` 对象 | ≈ 2,060 B/句柄（`buf[2048]`，`FF_FS_TINY=0`） | `ffconf.h:227`、`ff.h:219-221`、`stub:574` |
| `DIR` / `FILINFO` / `findHandle_t` | ≈60 B / ≈280 B / ≈324 B | `ff.h:228-241,247-258`、`stub:825-838` |
| LFN 堆缓冲 | 每次带路径 API `ff_memalloc((255+1)*2)` = **512 B**，返回即 free | `ff.c:544-546`、`ffconf.h:116-117` |
| CP936 双表（rodata） | **各 87,172 B，合计 ≈174 KB**（每行 16 个 `WCHAR`；基线 `nm` 实测） | `ffunicode.c:1895-4622,4623-7351`；`00-baseline.md` §6.1 |
| KhiCAS 主任务栈 | `24*1024` words × 4 B = **98,304 B**（≈512 KiB SRAM 的 19.2%），**推算** | `SysConf.h:45`、`main.c:132`、`tasks.c:751` |
| 刷新/控制台任务 | 2 × 512 words = 4 KB | `gl:442-443` |
| 虚拟屏堆 | `256*127` = **32,512 B**；`khicas_1bpp=1` 时**全程闲置** | `gl:51,101,419-420` |
| 1bpp 帧缓冲 | `256*127/8` = **4,064 B**，硬编码 `0x02000000`（不在任何链接段内） | `gl:27`、`kcasporing_gl.h:4-5` |
| 行展开栈缓冲 | 256 B/行 | `gl:58` |
| 零碎 .bss | `ktimer[6]`=72 B、`memLoad_path_buf[270]`=270 B、屏/控制台状态 ≈40 B | `stub:920,1036`、`gl:23-25,39-51` |
| 栈上大对象 | `file_exists` 直接定义 `FIL handle`（≈2 KB 栈） | `stub:559` |
| UI 帧缓冲（批次 4 属主） | 32,768 B 堆 | `UICore.h:34` |
| GMP/MPFR 结构 | `mpz_t` 12 B、`mpf_t` 16 B、`mpq_t` 24 B、`mpfr_t` 16 B、`mpfi_t` 32 B（ARM32 推算） | `gmp.h:150-158,164,174-176,179-220`、`mpfr.h:202-208`、`mpfi.h:42-45` |
| LibTomMath | `mp_int` 16 B + 默认 `MP_PREC=32` digits × 4 B = **128 B/实例**；fast 乘 `W[MP_WARRAY=512]×8 B≈4 KB` 栈（**推算**） | `tommath.h:94-95,102,169,176,178-182` |
| tjpgdec | 当前零占用；若启用最小 pool ≈5–6 KB + 调用者 32/64 KB | `tjpgd.c:961-967,1071-1078`（○） |
| VROM | `sys.elf` text 5,265,479 B 主体为预编译 KhiCAS；本胶水/桩 **6–10 KB 估算**（`--gc-sections` 关闭，无法切分） | `00-baseline.md` §4/§6、`System/CMakeLists.txt:56` |

---

## 4. 优点（带证据）

1. **分层薄且清晰**：FatFs 与硬件之间只有 `diskio.c` 四个函数（`:24-132`），替换后端成本低。✔
2. **扇区语义自洽**：`GET_SECTOR_SIZE/COUNT` 由 llapi 动态提供（`diskio.c:111-125`），与 FTL 2048 B 扇区、8 MiB 保留区一致；MSC 与 guest 同偏移约定（`msc_disk.c:219-220`）。✔
3. **卷级可重入已启用且实现正确**：FreeRTOS 互斥量 + 失败返回 `FR_TIMEOUT`（`ffconf.h:283-285`、`ffsystem.c:122-142`、`ff.c:3355-3357,3570-3579`）。✔
4. **无 RTC 时用固定时间戳避免链接依赖**（`ffconf.h:240-243`）；LFN 用堆缓冲避免静态 BSS 膨胀（`:116-117`）；`FF_MIN_SS/MAX_SS` 让 512–2048 变长扇区可用（`:196-203`）。✔
5. **本地补丁补齐 FatFs 缺失的递归删除**（`ff.c:3646-3705`），文件管理器因此可用（`UICore.cpp:499-545`）。✔
6. **1bpp 虚拟屏设计省内存**：4,064 B 替代 32 KB 全屏 1 B/px（`gl:53-103` vs `UICore.h:34`），符合 512 KB SRAM 约束。✔
7. **宿主符号集中、意图可读**：`porting.h` 一份头定义全部 ABI，胶水单文件实现（`stub:428-980`），便于定位。✔
8. **ABI 实测自洽**（保证级为 ○）：libs 与固件对 `Bfile_*/Bdisp_*` 使用同一 C++ 修饰名，libs 的 `e_flags=0x05000000`（EABI5/soft-float）与固件编译选项一致（`System/CMakeLists.txt:67`）；弹性缺陷见 C19。

---

## 5. 缺点与风险（统一编号 C/P/W/M；严重度=高/中/低；✔/○/待验证）

> 口径：C=正确性、P=性能、W=功耗/资源与寿命、M=可维护性。严重度为本模块视角：**高**=可致数据损坏/崩溃/核心功能长期失效；**中**=特定负载下失效或显著劣化；**低**=健壮性/可维护性。

### 5.1 正确性（C）

| 编号 | 严重度 | 问题与结论 | 证据 | 标记 |
| :-- | :-- | :-- | :-- | :-- |
| C1 | 高 | **挂载生命周期半成品/双入口**：`SystemFSInit` 只 malloc、`f_mount` 被注释；真正挂载在 UI 任务；`GetFsObj` FATFS 分支空实现；无就绪状态查询 | `drivers/SystemFs.c:91-98,104-140`、`UICore.cpp:936-963,1096,1105`、`ff.c:3354` | ✔ |
| C2 | 高 | **CrashLog 初始化必然失败且不可重试**：`f_mkdir` 失败仍置 `initialized=true`，随后 `f_open` 必败；基线 S2 的 `13`=FR_NO_FILESYSTEM 即此现象 | `CrashLog.c:44-59,143-153`、`ff.h:290`、`00-baseline.md` §8 | ✔ |
| C3 | 高 | **异常/断言上下文做 FatFs 文件写**：`configASSERT/vApplicationStackOverflowHook → crash_handler → crash_log_save → f_open/write/close`，会取卷互斥量并可能阻塞；崩溃后从此 `while(1)` 前不得使用任务级原语 | `debug.h:7-21`、`core/main.c:201-207`、`CrashLog.c:317-352`、`FreeRTOSConfig.h:91` | ✔ |
| C4 | 高 | **`memory_load` 条件反转**：`f_read` 返回 0 表示成功，却在成功分支 `vPortFree(mem); return NULL` → 函数恒失败（littlefs 分支同错） | `khicas_stub.cpp:921-980`（`:941-947`） | ✔ |
| C5 | 高 | **guest `f_sync` 与 MSC/VM 并发写同一 FTL 映射**：`CTRL_SYNC → FTL_Sync` 不排队、无锁；MSC 任务优先级高于 LLAPI 任务 → 与批次 2 C8 同一窗口的 guest 侧放大 | `ff.c:1099-1100`、`diskio.c:98-100`、`FTL_up.c:405-420`、`start.c:1015,1021`、`msc_disk.c:219-220` | ✔/○ |
| C6 | 中 | **错误码坍缩 + 无写保护**：`disk_status/initialize` 恒 `RES_OK`；失败一律 `RES_PARERR`；写失败可能已部分改写 FAT；多处 `f_write/f_close/f_sync` 返回值丢弃 | `diskio.c:24-38,53-57,75-79`、`ff.c:1100,4145`、`CrashLog.c:176-195`、`stub:642-643,678-679,708` | ✔ |
| C7 | 中 | **SWI 队满静默丢 + 缓冲区校验多查一页 + 失败不写 `*pRet`**：队列深 8，`xQueueSendFromISR` 返回值忽略；`(pages+1)*2048-1` 会误拒窗口顶端合法缓冲；`break` 不写返回值 → 调用者读陈旧 R0 | `vectors.c:207`、`llapi.c:279,520-523,545-548` | ✔ |
| C8 | 中 | **递归删除缺陷**：`!strcmp(...) && !strcmp(...)` 恒假（应为逻辑或）；`#if _USE_LFN` 引用未定义宏；在调用者缓冲原地拼接路径无长度检查；UI 忽略返回值 → 半删目录无提示 | `ff.c:3652,3668,3662-3673`、`UICore.cpp:534,554` | ✔ |
| C9 | 中 | **`GetFsObj()` FATFS 分支无 return** → 未定义行为；公共 API 声明在 `SystemFs.h:8`，属定时炸弹 | `drivers/SystemFs.c:91-98` | ✔ |
| C10 | 中 | **KhiCAS 文件桩缺陷集**：`file_exists` 不 `f_close`；`Bfile_ReadFile_OS` 的 `FRESULT fr` 仅在 `readpos>=0` 赋值即读；`Bfile_OpenFile_OS` 丢 mode 语义/错误统一 -1；`!handle` 只打印不返回 | `stub:555-565,745-755,580,746-749` | ✔ |
| C11 | 中 | **`vGL_Initialize` OOM 路径 free 野指针**：`screen_1bpp` 恒为 `0x02000000`，失败分支 `vPortFree(screen_1bpp)` → 堆损坏 | `gl:27,412-425` | ✔ |
| C12 | 中 | **定时器/区域边界缺陷**：`SetTimer/KillTimer` 直接 `ktimer[TimerID]` 无边界；`kcas_timer` 退出不清 `ktimer_start` 致二次进入失效；`vGL_clearArea/setArea` 用 `x<x1` 少清最右列/最下行 | `stub:1038-1043,1065-1077,1083-1091`、`gl:244-267,269-291` | ✔ |
| C13 | 中 | **显示/退出并发**：`screen_1bpp` 被主任务与刷新/控制台任务无锁双写；`ImmediateRefrush`/`khicasRunning` 非 `volatile` 跨任务共享；退出后 UI 已 resume 而旧绘制任务最多 500 ms 才自删 | `gl:49-51,341-364,396-410`、`stub:48,366-373` | ✔ |
| C14 | 中 | **键盘事件路径脆弱**（批次 4 属主）：单槽 last-write-wins、无软件去抖、长按计时器为全局单槽（按住 A 再按 B 时 B 继承计时）；`UI_Msgbox::show` 先延时 20 ms 后 `while(!press)` → 旧按键电平可立即放行删除确认框 | `keyboard_up.c:10,51,59`、`UICore.cpp:1187-1222`、`UICore.h:576-590` | ✔/待验证 |
| C15 | 中 | **ON 组合键依赖事件顺序**：每轮扫描只记录首个变化键，ON 在 10 行之后才读；`key_task_capt` state0 只认 ON 先到 → 同时按下/先按功能键时 ON+F2/F5/F6 可能失效 | `stmp_gpio.c:215-238`、`keyboard_up.c:32-77` | ○/待验证 |
| C16 | 低 | **文件时间戳退化为常量 2020-01-01**（`FF_FS_NORTC=1`），而系统有 RTC SWI → 排序/展示失真 | `ffconf.h:240-243`、`sys_llapi.c:74` | ✔ |
| C17 | 低 | **挂载失败后仍 `config_load()`**：`checkFS` 失败（卷不可用）时 UI 继续加载配置 → 静默默认值，用户无感 | `UICore.cpp:1105-1108`、`SystemConfig.c:50-56` | ✔ |
| C18 | 低 | **UI 键扫描变量遮蔽**：`:1185` 的外层 `keyVal` 从未使用，`:1195` 重新声明内层同名变量 | `UICore.cpp:1184-1195` | ✔ |
| C19 | 高(待验证) | **ABI 构建配置漂移**：`gmp.h` 记录 `__GMP_CC/CFLAGS` 为 armv7e-m/thumb/hard-float/Cortex-M7/GCC7.3.1，而固件为 ARM926EJ-S/`-marm`/soft；若 `.libcpp` 真按该配置编译，则硬浮点调用约定与 Thumb-2 指令均不兼容 | `gmp.h:2319-2320`、`System/CMakeLists.txt:67`、`khicas/CMakeLists.txt:16-24` | 待验证 |

### 5.2 性能（P）

| 编号 | 严重度 | 问题与结论 | 证据 | 标记 |
| :-- | :-- | :-- | :-- | :-- |
| P1 | 中 | **每扇区一次 SWI + 挂起/恢复 + FTL 队列往返**；`cc` 个扇区在簇边界串行逐页；`f_getfree` 最坏为卷簇数/1024 次 SWI | `llapi.c:525-537`、`FTL_up.c:321-346`、`ff.c:3955-3960,4070-4075` | ✔ |
| P2 | 高 | **渲染放大**：每帧 127 次同步 SWI（`ll_disp_put_area`），20 Hz 即时刷 + 300 ms 无条件全刷；即使画面未变也全屏重发 | `gl:57-78,341-356`、`sys_llapi.c:42-44`、`llapi.c:447-481`（○ 宿主侧成本） | ✔ |
| P3 | 中 | **每次写后 `f_sync`**：`Bfile_WriteFile_OS` 无条件 `f_sync`（`stub:708`）→ `CTRL_SYNC` → `dhara_map_sync` + `INFO("Sync.\n")` 串口打印 | `stub:702-708`、`ff.c:1099-1100`、`FTL_up.c:405-420` | ✔ |
| P4 | 中 | **TRIM 逐扇区下发**：`remove_chain` 每段簇 → `CTRL_TRIM` for 循环逐页 SWI → 删除/截断大文件 O(扇区) 次 FTL 元数据操作 | `ff.c:1447-1450`、`diskio.c:101-110` | ✔ |
| P5 | 中 | **热路径 printf**：`GET_SECTOR_COUNT/SIZE` 每次挂载/查询打印两次；KhiCAS 打开/路径转换/删除/写各有打印，全部经 `_write_r→ll_put_str2` SWI | `diskio.c:114-125`、`stub:534,544,550,570,700`、`warpper.c:48-57` | ✔ |
| P6 | 中 | **`f_getfree` 全 FAT 扫描**：FSINFO 失效时全表扫描；设置页存储容量显示即触发 | `ff.c:4809-4884`、`UICore.cpp:120-124,252` | ✔ |
| P7 | 中 | **自旋等待**：`vGL_getkey` 纯忙等（无 `vTaskDelay`/信号量）、`Sleep` 软件忙等、`api_get_key(-1)` 忙等 → CPU 满载/功耗上升 | `gl:468-498`、`stub:417-422`、`basic_api.c:250-252` | ✔ |
| P8 | 中 | **LFN 每调用 malloc/free 512 B**：高频文件操作产生碎片与偶发 `FR_NOT_ENOUGH_CORE`，调用方普遍不区分该错误 | `ff.c:544-546`、`stub:574` | ✔ |
| P9 | 低 | **键盘扫描写放大**：每行先把 10 行全部置高再拉低，列读取 5 次独立 DIN1；20 ms 周期；UI 另以 20 ms 轮询同一 SWI | `stmp_gpio.c:94-194,215-238`、`UICore.cpp:1225` | ○ |

### 5.3 功耗 / 资源与寿命（W）

| 编号 | 严重度 | 问题与结论 | 证据 | 标记 |
| :-- | :-- | :-- | :-- | :-- |
| W1 | 中 | **NAND 写放大/寿命**：写后必 `f_sync` + TRIM 逐扇区，叠加 FTL 元数据写；掉电一致性收益未评估 | 同 P3/P4；`ffconf.h:216` | ✔/推算 |
| W2 | 中 | **忙等放大活跃功耗**：键等待/睡眠/工具 API 均自旋，阻止 idle 省电（与 P7 同源，功耗面单列） | 同 P7；`FreeRTOSConfig.h:51` | ✔ |
| W3 | 中 | **内存浪费**：32,512 B `virtual_screen` 全程闲置（`khicas_1bpp=1`）；`SystemFSInit` 的 2.1 KB `FATFS` 纯泄漏；`file_exists` 在栈上放 2 KB `FIL`（违反 AGENTS 大对象禁令） | `gl:51,101,419-420`、`SystemFs.c:107`、`stub:559` | ✔ |
| W4 | 低 | **锁超时粒度粗**：`FF_FS_TIMEOUT=3000` tick × 100 Hz = **30 s**；持锁任务被高优先级 UI/重 I/O 阻塞时 UI 可冻结 30 s | `ffconf.h:283-284`、`FreeRTOSConfig.h:51` | ✔ |
| W5 | 低 | **VROM 冗余**：CP936 双表 ≈174 KB rodata（换页/缓存压力）；`--gc-sections` 关闭 → 无引用的胶水/桩函数全部驻留（6–10 KB 估算） | `ffunicode.c:1895,4623`、`System/CMakeLists.txt:56`、`00-baseline.md` §6.1 | ✔/估算 |

### 5.4 可维护性（M）

| 编号 | 严重度 | 问题与结论 | 证据 | 标记 |
| :-- | :-- | :-- | :-- | :-- |
| M1 | 高 | **分层倒置**：GBK 编码的 UI 文件直接做 `f_mount/f_mkfs`/目录遍历/删除，FS 模块无状态、无 API、无错误上报 | `UICore.cpp:936-963,1000-1065,1105` | ✔ |
| M2 | 中 | **上游文件就地改**：业务函数 `FS_DeleteIntFile/FS_DeleteFolderOrFile` 塞进 `ff.c`/`ff.h`，升级 FatFs 必冲突 | `ff.c:3646-3705`、`ff.h:303-304`（○ 行号） | ✔ |
| M3 | 中 | **C/C++ 链接语义无注释**：`extern "C"` 三处开合、`file_exists` 单独标注；`porting.h` 中 `Bfile/Bdisp` 未包 `extern "C"` → 任何"修正"都会断链；两侧声明重复 | `stub:47-426,555,982-1017`、`porting.h:93-117` | ✔ |
| M4 | 中 | **死代码/双分支**：littlefs 分支整段（`SystemFs.c:143-176`、`stub:552-978`）；`VROMLoader` 唯一入口在 T3；`System/disable` 旧副本；`checkFS` 不 remount | `SystemFs.c:148-171`、`System/CMakeLists.txt:38`、`VROMLoader.c:39` | ✔ |
| M5 | 中 | **三份键码枚举**：`keyboard.h`/`keyboard_gii39.h`（include guard 不互斥，同 TU 同含即重定义）+ OSLoader HAL 一份，无生成机制；键盘头 8 个 API 在第一方源码无定义 | `keyboard.h:30-128`、`keyboard_gii39.h:32-134`、`OSLoader/HAL/keyboard_up.h:42-94` | ✔/○ |
| M6 | 中 | **未用配置/未定义宏**：`FF_USE_STRFUNC=1+FF_PRINT_FLOAT=1`、`FF_FS_RPATH=2`、`FF_USE_FASTSEEK=1`、`FF_FS_MINIMIZE=0` 均无调用者；`#if _USE_LFN` 非 FatFs 宏（应为 `FF_USE_LFN`） | `ffconf.h:18,37,59-61,156`、`ff.c:3652` | ✔ |
| M7 | 中 | **栈语义歧义致 4 倍放大**：`KhiCAS_STACK_SIZE` 注释暗示字节，实际按"字"传入 `usStackDepth` → 96 KB | `SysConf.h:45`、`main.c:132`、`tasks.c:751` | ✔ |
| M8 | 低 | **编码/可读性**：`UICore.cpp`/`UI_Chinese.h` 为 GBK，`khicas/CMakeLists.txt` 中文注释 GBK；`kcasporing_gl.c` 中 1,538 行为字模（`:764-2301`）；调试 printf 无开关宏 | `00-baseline.md` §9、`gl:258`、`stub:544` | ✔ |
| M9 | 低 | **tjpgdec 编译并进链接行但零符号需求**（不计 VROM，浪费构建时间）；`aux_source_directory` 无显式源清单，新增文件被静默纳入 | `System/CMakeLists.txt:46,80`、`khicas/CMakeLists.txt:4` | ✔ |

**统计**：C 19（高 5 / 中 10 / 低 3 / 高-待验证 1）、P 9（高 1 / 中 7 / 低 1）、W 5（中 3 / 低 2）、M 9（高 1 / 中 6 / 低 2）。**高严重度合计 7（另 C19 为"高-待验证"条件性 1 项）**。

---

## 6. 疑点与待验证项（含验证方法）

1. **V1 ABI/链接（最高优先）**：`libgmp/libcas/libkcasgui/libtommath` 的真实编译参数、limb 位宽、软/硬浮点、是否 archive；`gmp.h:2319-2320` 的 Cortex-M7 配置是否只是头内残留。方法：注入工具链 PATH 后 `arm-none-eabi-nm`/`objdump` 核对符号与 `.ARM.attributes`，配合链接 `-Wl,-Map` 与运行时 GMP 冒烟；本批仅静态符号表（○）。
2. **V2 键盘头 API 归属**：`getKey/keyTo_*/toUpperCase/toLowerCase` 是否实现于 `System/KLib/`（本批禁扫）；若无则 `keyboard.h` 为死头（`keyboard.h:120-128`）。
3. **V3 CrashLog 上下文**：`crash_log_save` 的调用者是否只来自异常/断言（`debug.h` 宏）；若是，C3 应升级并改为"仅静态缓冲 + 复位"策略；基线 S2 的 `13` 已由本批定性为 FR_NO_FILESYSTEM。
4. **V4 KhiCAS 可达性**：`main.c:146` 的 `StartKhiCAS()` 被注释，实际入口为 UI 应用页（`UICore.cpp:698-699`）；需在模拟器走 F1 路径确认 KhiCAS 真正启动。
5. **V5 栈高水位**：`configCHECK_FOR_STACK_OVERFLOW=0` 且 `INCLUDE_uxTaskGetStackHighWaterMark=0`（`FreeRTOSConfig.h:68,110`）→ 96 KB KhiCAS 栈是否必要无法测量；需改配置或静态分析。
6. **V6 ON 中断链**：`vGL_chkEsc`/`chkEsc`/`interrupted`/`ctrl_c` 无预编译库引用（○ 符号扫描）→ 长计算是否可中断待实测。
7. **V7 `screen_1bpp=0x02000000` 合法性**：`0x02000000-0x02003FFF` 不在 `sys_ld.script` 任何段内（`Script/sys_ld.script:1-5`），是否与 loader 保留区/其它映射冲突未验证。
8. **V8 ON 组合时序**：同按/先按功能键是否如 C15 推断失效；ON+F6 复位等破坏性组合需真机/模拟器复现。
9. **V9 删除确认框**：`UI_Msgbox::show` 是否被调用时的旧按键电平立即放行（C14，`UICore.h:576-590`）。
10. **V10 性能量级**：`dhara_map_sync` 单次耗时/写放大、TRIM 端到端耗时、`ll_disp_put_area` 127 次/帧的真实毫秒数——三者决定 P2/P3/P4 的收益上限，需模拟器 profile 或真机。
11. **V11 卷几何**：FTL 容量（`FTL_up.c:199-200` 运行时打印）→ guest 卷大小与 FAT16/32，决定 `f_getfree` 扫描成本与 C12/FF 行为。
12. **V12 链接粒度**：`.libcpp` 是 archive 还是单对象，决定未引用成员是否全量入 VROM（无 `--gc-sections` 时更关键）。

---

## 7. 初步优化候选（仅候选；**阶段 2 统一编号与排序**）

| ID | 建议 | 预期收益 | 风险 / 依赖 | 依据 |
| :-- | :-- | :-- | :-- | :-- |
| OP-FS-01 | **统一 FS 初始化入口**：`SystemFSInit()` 内完成 mount/（可选）mkfs/`/crash` 目录创建并返回状态；UI 只读状态并显示错误；`crash_log_init` 失败可重试 | 消除 C1/C2/C17 竞态与"静默无日志" | 改初始化顺序，需回归 UI 启动 | C1/C2/C17 |
| OP-FS-02 | **diskio 错误分层 + 去热路径打印 + TRIM 区间化**：区分 `RES_ERROR/RES_NOTRDY`，去掉 `GET_SECTOR_*` printf，TRIM 批量合并 | 可诊断性 + 串口/CPU 开销 | 需 ROM 侧 trim 接口配合 | C6/P4/P5 |
| OP-FS-03 | **裁剪未用配置**：`FF_USE_STRFUNC=0`（或仅关 `FF_PRINT_FLOAT`）、`FF_FS_RPATH=0`、`FF_USE_FASTSEEK=0`（全仓确认无引用） | 减 ROM 数 KB（估算） | 低；需 grep 全仓确认 | M6 |
| OP-FS-04 | **同步策略**：KhiCAS 写入不再每次 `f_sync`，改按大小/计时/关闭同步；`FF_USE_TRIM` 或批量 trim | 显著降写放大与延迟 | 掉电丢数据窗口增大，需评估 | P3/P4/W1 |
| OP-FS-05 | **CrashLog 轻量化**：静态缓冲 + 简化写路径（避免互斥量/大栈），并明确异常上下文策略 | 崩溃可留痕、无死锁 | 需与批次 4 协作 | C2/C3 |
| OP-FS-06 | **重写递归删除**：迭代 + 深度/缓冲上限 + 明确返回码，修 `&&` 与 `_USE_LFN`；UI 显示失败原因 | 深目录不爆栈、可诊断 | 中；纯 System 侧 | C8 |
| OP-FS-07 | **FTL/LLAPI 超时与错误透传**：`portMAX_DELAY` → 有限超时，队满/超时向上返回 `FR_DISK_ERR` 并可重试 | 卡死可恢复、错误可见 | 与批次 2/3 统一设计 | C5/C7 |
| OP-FS-08 | **`get_fattime` 接 RTC**（`FF_FS_NORTC=0`）或 UI 隐藏时间列 | 时间戳正确 | 需 RTC 读 SWI 可用性确认 | C16 |
| OP-FS-09 | **句柄/缓冲池**：`FF_FS_TINY=1` 或 `Bfile_*` 静态句柄池，消除每句柄 2 KB 与 LFN 512 B malloc/free | 降堆碎片/失败率 | 需核算并发句柄数与 RAM | P8/W3 |
| OP-APP-01 | **修复 KhiCAS 桩正确性缺陷集**（C4/C10/C11/C12）：`memory_load` 反转、`fr` 未初始化、`file_exists` 不关句柄、OOM 野指针 free、`SetTimer` 越界 | 稳定性；无性能风险 | 低；逐项可独立验证 | C4/C10/C11/C12 |
| OP-APP-02 | **显示脏行位图 + 合并相邻行单次 `ll_disp_put_area`，仅有脏才刷** | 砍 SWI 次数与全刷帧（P2） | 中；需保证 300 ms 兜底不破坏交互 | P2 |
| OP-APP-03 | **键/睡等待改阻塞**：`vGL_getkey` 用信号量/通知，`Sleep`→`vTaskDelay`，`api_get_key` 同理 | CPU/功耗下降（P7/W2） | 中；需改键事件通道（与 OP-MATH-03 联动） | P7 |
| OP-APP-04 | **恢复 `--gc-sections` + `-ffunction-sections/-fdata-sections`**，或删除无引用胶水；同步清理头文件双份与 include 顺序 | 省数 KB VROM（估算） | 需保证 `sym_def.c` 等强制保留符号不被误删 | W5/M3 |
| OP-APP-05 | **`KhiCAS_STACK_SIZE` 语义统一**（字节 or 字）+ 高水位实测后收敛 | 最高可省 96 KB SRAM 的一部分 | 需先解 V5 | M7 |
| OP-APP-06 | **`khicas_1bpp=1` 时跳过 `virtual_screen` 分配** | 直接省 32,512 B 堆 | 低；注意 OOM 分支一并修正 | W3 |
| OP-APP-07 | **退出路径资源回收**：FIL/giac context/任务句柄显式释放，退出不在键处理函数内删任务 | 反复进出不泄漏 | 中；需 KhiCAS 会话保存配合 | C13/W3 |
| OP-MATH-01 | **GMP ABI 守护头**：`_Static_assert` 校验 `GMP_LIMB_BITS==32`、`!defined(_LONG_LONG_LIMB)`、`sizeof(mpz_t)==12`、`sizeof(mp_limb_t)==4`；同时复核/重配 `gmp.h` 的 `__GMP_CFLAGS` 记录 | 避免 ABI 静默错配（V1） | 需先有工具链符号核对；不重建 `Libs/` | C19 |
| OP-MATH-02 | **键码枚举单一来源**：收敛 `Keys_t` 到公共头 + 编译期表驱动校验（键名→值） | 消除三副本漂移 | 低 | M5 |
| OP-MATH-03 | **键事件带序号/队列化**：`g_latest_key_status` 扩为 `(seq<<24)+(press<<16)+key` 或独立 seq，UI/应用按 seq 去重 | 修 C14/C15 根因 | 中；改 SWI 返回约定，需批次 4 同步 | C14/C15 |
| OP-MATH-04 | **数学库使用面清理**：确认 mpfr/mpfi/`libtommath` 无引用后从 include/链接行移除；记录 `alloc_mp_div` 补丁来源 | 减小链接体积/构建面 | 需 V1/V4 结论 | M6/C19 |
| OP-MATH-05 | **键盘扫描优化**：`read_col_line` 每行一次读再并行提位、`set_row_line` 预计算掩码写 DOUT/DOE | 降 OSLoader 扫描期 CPU | 低；需硬件确认（极性/二极管） | P9 |

> 排序说明：以上 ID 仅为批次内线索，阶段 2 按"收益 vs 风险"统一编号并去重（尤其 OP-FS-04/05/07 与批次 2/3 的 FTL/SWI 项、OP-APP-02/03 与批次 4 的显示/按键项）。

---

## 8. 覆盖与证据

### 8.1 T1 逐行精读（10/10，共 4,333 行，与 `coverage.md` 批次 5 一致）

| 文件 | 行数 | 文件 | 行数 |
| :-- | ---: | :-- | ---: |
| `System/filesystem/SystemFs.h` | 18 | `System/filesystem/warpper.c` | 89 |
| `System/drivers/SystemFs.c` | 187 | `System/filesystem/fatfs/ffconf.h` | 305 |
| `System/applications/user/khicas/CMakeLists.txt` | 25 | `.../khicas/kcasporing_gl.c` | 2,301 |
| `.../khicas/kcasporing_gl.h` | 37 | `.../khicas/khicas_stub.cpp` | 1,095 |
| `System/drivers/keyboard.h` | 134 | `System/drivers/keyboard_gii39.h` | 142 |
| **合计** | **10 文件 / 4,333 行** | | |

### 8.2 T2 结构化精读（140/140，共 80,540 行）

| 分组 | 文件/行 | 说明 |
| :-- | ---: | :-- |
| FatFs 源（`System/filesystem/fatfs`） | 6 / 23,439 | `ff.c`(7,040)、`ffunicode.c`(15,593)、`ff.h`(424)、`ffsystem.c`(172)、`diskio.c`(133)、`diskio.h`(77)；`ff.c` 采取"全符号表 + 精读关键段（455-634/858-1137/1428-1467/2272-2361/3086-3170/3238-4141/4590-4689/4800-4919/5861-6024）"，`ffunicode.c` 全部 `#if` 分区与表结构，数据表不逐行 |
| GMP 数学头 | 4 / 6,063 | `gmp.h`(2,329)、`longlong.h`(2,218)、`mpfr.h`(1,143)、`mpfi.h`(373)；配置/结构/版本/ARM 段核对 |
| KhiCAS 头（被编译胶水引用） | 119 / 47,717 | `Libs/src/khicas/` 113 个 `.h`（43,398 行）+ 6 个其它文本；只核对胶水实际 include 的声明与 ABI 边界（`porting.h`/`keyboard.h`/`kcasporing_gl.h` 全读），其余按符号 grep |
| LibTomMath 头 | 7 / 2,025 | `tommath.h`(585)、`tommath_class.h`(999)、`tommath_superclass.h`(76)、`mtest/` 4 文件 365 |
| tjpgdec | 4 / 1,296 | `tjpgd.c`(1,152)、`tjpgd.h`(102)、`tjpgdcnf.h`(33)、`CMakeLists.txt`(9) 全读 |
| **合计** | **140 / 80,540** | = `coverage.md` 基准 |

**计数口径说明**：本报告一律采用 `coverage.md` 口径（物理行数，含空行与末尾行）。草稿个别子项与基准差 1–9 行，均属行尾/末尾空行与"是否计入注释块"的统计口径差异，不影响文件/行数总量；合并者以逐文件 `(Get-Content).Count` 近似复核，10 个 T1 文件与全部子项均吻合（如 `ff.c` 7,040、`ffunicode.c` 15,593、`gmp.h` 2,329、`tommath.h` 585、`tjpgd.c` 1,152）。

### 8.3 合并者抽检记录（22 组、约 210 行，均标 `✔`）

`drivers/SystemFs.c:91-98,104-140,148-179`；`diskio.c:24-38,44-80,88-133`；`ffconf.h:5,11,18,37,59-61,87,116-117,136,156,169-203,216,227,240-243,254,266,279-285`；`ff.c:538-548,1090-1101,1438-1453,2308-2321,3376-3393,3596-3705,4125-4160,4805-4892,5878-5891`；`ff.h:88-108,150-176,203-222,245-258,276-297`；`ffunicode.c:1893-1906`（表行宽 16 个 WCHAR）；`ffsystem.c:118-142`；`core/main.c:115-152,154-208`；`crush/CrashLog.c:1-60,136-205,298-372`；`graphics/UICore.cpp`（GBK 解码）`:35-50,240-262,415-430,495-545,548-562,930-963,1000-1065,1090-1145,1180-1244`；`SystemUI.c:288-300`；`third_party/freertos/include/{SysConf.h 全, FreeRTOSConfig.h:44-115}`；`kernel/.../core/tasks.c:742-771`；`utils/{debug.h 全, newlib_stub.c:158-202, basic_api.c:238-256, sys_llapi.c 全, test.cpp:1-30,318-341}`、`core/SystemConfig.c:148-175`；`graphics/UICore.h:24-53,570-597`；`applications/user/khicas/{CMakeLists.txt 全, kcasporing_gl.c:1-17,18-43,45-119,145-239,240-275,336-410,408-502,757-782,2286-2301, kcasporing_gl.h 全, khicas_stub.cpp:44-91,88-111,230-423,421-438,548-607,612-645,684-717,728-763,818-863,918-980,978-1095}`；`Libs/src/khicas/{porting.h:1-129, keyboard.h 全, kcasporing_gl.h（与本地同 SHA256）}`；`Libs/src/gmp/include/{gmp.h:38-51,136-180,2314-2327, longlong.h 符号级}`；`Libs/src/libtommath-0.39/{tommath.h:76-110,164-185,318-329}`；`System/CMakeLists.txt:1-104`；ROM 侧交叉：`OSLoader/{LowLevelAPI/llapi.c:270-301,500-584、vectors.c:195-226、HAL/FTL_up.c:305-420、start.c:1006-1035、msc_disk.c:208-229、drivers/input/{stmp_gpio.c:195-239, keyboard_up.c:30-119,143-171}、Config/FreeRTOSConfig.h:44-68}`。

### 8.4 对草稿的关键修正 / 校准（均经本次源码核对）

1. **CP936 双表体积**：草稿 A 称"每表约 43.6 KB、合计约 87 KB"；实测表行宽为 **16 个 `WCHAR`**（`ffunicode.c:1896`），且基线 `nm` 为 `uni2oem936/oem2uni936` **各 87,172 B**（`00-baseline.md` §6.1）→ 合计 ≈174 KB。草稿低估一半。
2. **基线 S2 的 "13"**：不是 `errno=EACCES`，而是 FatFs `FRESULT 13 = FR_NO_FILESYSTEM`（`ff.h:290`）——恰好证明 C2 的"未挂载先建目录"而非权限问题。
3. **`kcasporing_gl.h` 生效副本**：草稿 B 称"Libs 路径先于本地路径，对 sys.elf 生效的是 Libs 副本"；实际两处包含均为**先命中本地副本**（`gl:9`/`stub:22` 同目录引号包含、`test.cpp:6` 显式相对路径且 `-I System` 在 `System/CMakeLists.txt:3`），Libs 副本因 SHA256 相同而冗余但未生效。
4. **`exf_getfree` 调用位置**：草稿 A 称"UI 主界面调用"；实际在设置页存储子页（`UICore.cpp:252`），主界面不受其全 FAT 扫描影响。
5. **`SystemConfig.c` 写失败**：草稿 A 称"写/同步失败完全不可见"；实际 `f_write` 结果在 `:166` 被检查并 `f_unlink` 半成品文件，未检查的是 `f_close` 返回值（`:163`），且无用户提示。
6. **`arm-none-eabi-nm` 可用性**：草稿 B 称"本机无 nm"；实际 vendored 工具链内存在 `arm-none-eabi-nm.exe`，仅未在 PATH（本批未使用）——ABI 结论仍只能标 ○/待验证。
7. **`UI_keyScanner` 行号**：定义在 `UICore.cpp:1183`（草稿 C 正文的 1139 为 UI_Task 内调用点，两者都对，但抽检需区分）；另新发现 `:1185` 与 `:1195` 的 `keyVal` 变量遮蔽（C18）。

### 8.5 未覆盖 / 边界

- `System/KLib/`（除 tjpgdec 4 文件）、`build/`、`out/`、`.git/`、`Libs/` 其余目录（黑名单）；`libgiac*.libcpp` 未参与链接、未核对；`kcasporing_gl.c` 字模数据、`khicas_ico.c` 像素数据按 T3 处理。
- T3 边界：`filesystem/littlefs` 未编译（`System/CMakeLists.txt:38`）、`System/disable/*` 未收、`KLib/lvgl` 未收（`:45`）、`gb/emu48` 未收（`:44,47`）。
- 未做：构建/运行/反汇编/寄存器手册/Dhara 源码级重读（批次 2 属主）。

---

## 9. 与基线及批次 2/3/4/6 的衔接

- **与基线**：`sys.elf` text 5,265,479 / bss 28,960 与 `00-baseline.md` §4 一致；`vmROM 6 MiB` 中 KhiCAS 预编译库为主，本模块的 CP936 双表 ≈174 KB 与 `ff.c` 是其中可识别的大项。基线 S2 的 CrashLog 失败日志由 C2 解释（见 §8.4-2）。
- **批次 2（`osloader-drivers.md`）**：C5 = 其「`FTL_Sync` 绕过 FTL 队列、无互斥」的 guest 面；其显示层「无帧缓冲/异步刷新」与 P2 的 127 次 SWI/帧叠加；其 NAND/MTD 阻塞时间决定 P1/P3 的真实延迟。验证点：`FTL_Sync` 与 `FTL_Read/WriteSector` 并发压测（guest 写 + USB MSC 同时）。
- **批次 3（`system-kernel.md`）**：C7 与其 C1（慢速 SWI 队满静默丢）同源，本批补上"`f_read/f_write` 返回 `FR_DISK_ERR` 但数据可能已部分写入"的后果面；其 C3（栈保护全关/无高水位）直接决定 V5；`__wrap_malloc`（`newlib_stub.c:185-195`）使 **giac 堆与 RTOS 堆同 arena**，放大 W3 的 32.5 KB 闲置与 P8 的堆碎片。验证点：KhiCAS 峰值期 `_sbrk` 上限（`newlib_stub.c:43`）与 96 KB 栈共存。
- **批次 4（UI 主循环/按键，`system-graphics` 未开始）**：C14/C15 的键盘路径、`UI_Msgbox::show` 旧电平、UI 任务优先级钳位（`SystemUI.c:299`）与 `UI_Display` 32 KB 堆（`UICore.h:34`）归其属主；本批提供 FS 侧证据：`checkFS` 在 `config_init` 之后、`config_load` 之前（`UICore.cpp:1099-1108`），以及 `config_save()` 挂在 UI 强制刷新分支（`:1230-1237`）→ 设置变更后触发 FAT create/write 序列。验证点：删除确认框、长按重复、旧电平放行。
- **批次 6（构建链）**：`#-Wl,--gc-sections` 被注释（`System/CMakeLists.txt:56`）、`-fno-exceptions` 仅注释（`:73`）、`khicas/CMakeLists.txt:16-24` 未加 `-fno-exceptions/-fno-rtti`、`aux_source_directory` 无显式清单（`:4`）、tjpgdec 空链接（`System/CMakeLists.txt:46,80`）、`-lrdimon -nostartfiles`（`:79`）。验证点：`size` 对比 OP-APP-04；C19 的 GMP 配置复核需构建侧配合但**禁止重建 `Libs/`**。
- **移交阶段 2 的跨模块去重线索**：① 挂载/FS 就绪状态（C1/C2/C17）与批次 3 的启动顺序、批次 4 的 UI 初始化合并为"启动就绪契约"；② 写放大（P3/P4/W1）与批次 2 的 FTL/Dhara、批次 3 的 `config_save` 合并；③ 渲染 SWI（P2）与批次 4 的帧缓冲/显示链路合并；④ ABI 风险（C19）与批次 6 的工具链/链接合并。
- **状态**：批次 5 T1/T2 覆盖 **100%**（10/4,333、140/80,540）；阶段 1 累计 T1 116/139 文件、T2 331/356 文件（按 `coverage.md` §5 批次 1-5 计划口径求和：41+30+23+12+10 与 9+158+24+0+140）。
