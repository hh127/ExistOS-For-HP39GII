# 全仓覆盖清单（T1/T2/T3 分级与分批阅读计划）

> 本文件由 `out/phase0/gen-coverage.ps1`（仓库外脚本）基于 `git ls-files` 机械生成，保证可从当前纯净提交复现。
> **状态**：随批次回填（已完成批次：1、2、3、4、5、6；其余未开始）。
> **证据来源约定**：只登记**当前分支被 Git 跟踪的文件**；`build/`、`out/`、`.git/`、未跟踪遗留目录（`devkit/`）一律不计入仓库档案。

## 1. 统计总览

| 层级 | 文件数 | 代码/文本行数 | 口径 |
| :--- | ---: | ---: | :--- |
| T1 逐行精读 | 139 | 35045 | 第一方固件源码、胶水层、链接脚本、构建/打包/CI 配置 |
| T2 结构化精读 | 356 | 243519 | 参与构建的第三方上游（按符号/调用路径/本地改动核对，不逐行复查上游注释） |
| T3 显式排除 | 8036 | — | 未参与构建的上游源码、纯数据表、二进制、文档；**须用户确认**（见第 4 节） |
| 合计 | 8531 | — | git ls-files 全量 |

构建参与面核对依据（本阶段已核实）：
- 顶层 `CMakeLists.txt` 仅 `add_subdirectory(System)`、`add_subdirectory(OSLoader)`；`System/CMakeLists.txt` 用 `aux_source_directory` 纳入 core/drivers/graphics/utils/kernel(freertos core,port,memory)/filesystem(+fatfs)/crush，并 `add_subdirectory(KLib/tjpgdec)`、`add_subdirectory(applications/user/khicas)`。
- `System/KLib/{lvgl,mpy}`、`System/{emu48,gb,disable}`、`filesystem/littlefs` 未参与构建（对应 `add_subdirectory`/`aux_source_directory` 行已注释或缺失）。
- `OSLoader/CMakeLists.txt` 只纳入根目录 `.c`、`LowLevelAPI/`、`boot/{core,services}/` 与 `add_subdirectory(Component3rd,HAL,Scheduler,VmMgr)`；`VmMgr` 仅链接 `mapList.c/vmMgr.c/tlsf/mmu.c/minilzo.c`（`quicklz` 编译但不链接）。
- `Libs/` 仅 `libcas.libcpp`、`libkcasgui.libcpp`、`libtommath.libcpp`、`libgmp.libcpp` 参与链接；`Libs/src` 中仅 khicas 头文件 / gmp 头文件 / libtommath 头文件被编译单元引用。

## 2. T1 逐行精读清单（必读，100% 覆盖）

| 批次 | 分组 | 文件数 | 行数 | 文件清单 | 状态 |
| ---: | :--- | ---: | ---: | :--- | :--- |
| 1 | LLAPI 接口约定 (llapi_code.h) | 1 | 104 | `llapi_code.h` | 已完成（2026-11-27） |
| 1 | OSLoader 启动链/VM/SWI | 40 | 6460 | `OSLoader/boot/core/boot_manager.c`、`OSLoader/boot/core/boot_manager.h`、`OSLoader/boot/services/display_service.c`、`OSLoader/boot/services/ftl_service.c`、`OSLoader/boot/services/key_service.c`、`OSLoader/boot/services/llapi_service.c`、`OSLoader/boot/services/mtd_service.c`、`OSLoader/boot/services/services.h`、`OSLoader/boot/services/usb_service.c`、`OSLoader/boot/services/vm_service.c`、`OSLoader/CMakeLists.txt`、`OSLoader/Config/SystemConfig.h`、`OSLoader/debug.c`、`OSLoader/debug.h`、`OSLoader/HAL/board_up.c`、`OSLoader/HAL/board_up.h`、`OSLoader/HAL/clkctrl_up.c`、`OSLoader/HAL/clkctrl_up.h`、`OSLoader/HAL/CMakeLists.txt`、`OSLoader/HAL/Hardware/stmp_irqController.c`、`OSLoader/HAL/interrupt_up.c`、`OSLoader/HAL/interrupt_up.h`、`OSLoader/Include/stmp_NandControlBlock.h`、`OSLoader/Include/stmp37xxNandConf.h`、`OSLoader/LowLevelAPI/CMakeLists.txt`、`OSLoader/LowLevelAPI/llapi.c`、`OSLoader/LowLevelAPI/llapi.h`、`OSLoader/msc_disk.c`、`OSLoader/start.c`、`OSLoader/stmp37xxNandConf.c`、`OSLoader/stub.c`、`OSLoader/utilities.c`、`OSLoader/vectors.c`、`OSLoader/VmMgr/CMakeLists.txt`、`OSLoader/VmMgr/mapList.c`、`OSLoader/VmMgr/mapList.h`、`OSLoader/VmMgr/mmu.c`、`OSLoader/VmMgr/mmu.h`、`OSLoader/VmMgr/vmMgr.c`、`OSLoader/VmMgr/vmMgr.h` | 已完成（2026-11-27） |
| 2 | OSLoader 外设驱动与 HAL | 30 | 6925 | `OSLoader/Config/FreeRTOSConfig.h`、`OSLoader/Config/tusb_config.h`、`OSLoader/drivers/display/display_up.c`、`OSLoader/drivers/display/stmp_lcdif.c`、`OSLoader/drivers/input/keyboard_up.c`、`OSLoader/drivers/input/stmp_gpio.c`、`OSLoader/drivers/stmp_audioout.c`、`OSLoader/drivers/stmp_board.c`、`OSLoader/drivers/stmp_clkctrl.c`、`OSLoader/drivers/stmp_gpmi.c`、`OSLoader/drivers/stmp_lradc.c`、`OSLoader/drivers/stmp_power.c`、`OSLoader/drivers/stmp_rtc.c`、`OSLoader/drivers/stmp_uartdbg.c`、`OSLoader/drivers/stmp_uartdbg.h`、`OSLoader/drivers/stmp_usbdcd.c`、`OSLoader/drivers/timer/stmp_timer.c`、`OSLoader/drivers/timer/timer_up.c`、`OSLoader/HAL/display_up.h`、`OSLoader/HAL/FTL_up.c`、`OSLoader/HAL/FTL_up.h`、`OSLoader/HAL/keyboard_up.h`、`OSLoader/HAL/mtd_up.c`、`OSLoader/HAL/mtd_up.h`、`OSLoader/HAL/rtc_up.c`、`OSLoader/HAL/rtc_up.h`、`OSLoader/HAL/timer_up.h`、`OSLoader/HAL/uart_up.c`、`OSLoader/HAL/uart_up.h`、`OSLoader/HAL/usb_descriptors.c` | 已完成（2026-11-27） |
| 3 | System 内核/运行时胶水 | 23 | 2987 | `System/CMakeLists.txt`、`System/core/getentropy.c`、`System/core/init.c`、`System/core/main.c`、`System/core/SysIRQ.c`、`System/core/SystemConfig.c`、`System/core/SystemConfig.h`、`System/core/VROMLoader.c`、`System/core/VROMLoader.h`、`System/kernel/scheduler/freertos/port/port.c`、`System/kernel/scheduler/freertos/port/portISR.c`、`System/kernel/scheduler/freertos/port/portmacro.h`、`System/third_party/freertos/include/FreeRTOSConfig.h`、`System/utils/atexit.cpp`、`System/utils/basic_api.c`、`System/utils/basic_api.h`、`System/utils/debug.h`、`System/utils/newlib_stub.c`、`System/utils/pure_virtual.cpp`、`System/utils/sym_def.c`、`System/utils/sys_llapi.c`、`System/utils/sys_llapi.h`、`System/utils/test.cpp` | 已完成（2026-11-27） |
| 4 | System 图形层与 UI | 12 | 7607 | `System/crush/CrashLog.c`、`System/crush/CrashLog.h`、`System/graphics/GuiLite.h`、`System/graphics/SystemUI.c`、`System/graphics/SystemUI.h`、`System/graphics/UI_build_stamp.h`、`System/graphics/UI_Chinese.h`、`System/graphics/UI_Config.h`、`System/graphics/UI_English.h`、`System/graphics/UI_Language.h`、`System/graphics/UICore.cpp`、`System/graphics/UICore.h` | 已完成（2026-11-27） |
| 5 | System 文件系统适配与应用胶水 | 10 | 4333 | `System/applications/user/khicas/CMakeLists.txt`、`System/applications/user/khicas/kcasporing_gl.c`、`System/applications/user/khicas/kcasporing_gl.h`、`System/applications/user/khicas/khicas_stub.cpp`、`System/drivers/keyboard.h`、`System/drivers/keyboard_gii39.h`、`System/drivers/SystemFs.c`、`System/filesystem/fatfs/ffconf.h`、`System/filesystem/SystemFs.h`、`System/filesystem/warpper.c` | 已完成（2026-11-27） |
| 6 | sys 签名工具 (tools/sys_signer) | 12 | 6090 | `tools/sys_signer/builder.sh`、`tools/sys_signer/CMakeLists.txt`、`tools/sys_signer/default.nix`、`tools/sys_signer/libelf/CMakeLists.txt`、`tools/sys_signer/libelf/elf.c`、`tools/sys_signer/libelf/elf.h`、`tools/sys_signer/libelf/elf_user.h`、`tools/sys_signer/libelf/elf32.c`、`tools/sys_signer/libelf/elf32.h`、`tools/sys_signer/libelf/elf64.c`、`tools/sys_signer/libelf/elf64.h`、`tools/sys_signer/main.c` | 已完成（2026-11-27） |
| 6 | 根构建/环境配置 | 8 | 333 | `.github/workflows/build.yml`、`99-hp39gii.rules`、`builder.sh`、`CMakeLists.txt`、`default.nix`、`shell.nix`、`System/KLib/CMakeLists.txt`、`toolchain.cmake` | 已完成（2026-11-27） |
| 6 | 链接脚本与固件打包描述 | 3 | 206 | `Script/build_fw.bd`、`Script/ldr_ld.script`、`Script/sys_ld.script` | 已完成（2026-11-27） |

## 3. T2 结构化精读清单（按符号/调用路径/本地改动核对）

| 批次 | 分组 | 文件数 | 行数 | 阅读要点 | 状态 |
| ---: | :--- | ---: | ---: | :--- | :--- |
| 1 | OSLoader/VmMgr 第三方压缩 (tlsf/minilzo/quicklz) | 9 | 12262 | 核对 tlsf/minilzo/quicklz 的 API 与 `vmMgr.c` 调用点：压缩页生命周期、`__HEAP_START` 之后的堆布局 | 已完成（2026-11-27） |
| 2 | OSLoader/Component3rd dhara | 12 | 2200 | FTL 映射日志/检查点 API 与 `FTL_up.c/ftl_service.c` 的调用契约、掉电一致性假设 | 已完成（2026-11-27） |
| 2 | OSLoader/Component3rd tinyusb | 69 | 22906 | 只读被编译子集（tinyusb 根/common/device/class/{cdc,msc}）：描述符、EP 回调、`tusb_config.h` 本地化改动、与 `msc_disk.c/usb_service.c` 的接口 | 已完成（2026-11-27） |
| 2 | OSLoader/Component3rd 构建清单 | 1 | 20 | 按符号/调用路径核对 | 已完成（2026-11-27） |
| 2 | OSLoader/Scheduler FreeRTOS | 28 | 25318 | OSLoader 侧 FreeRTOS 移植契约：`port.c/portISR.c` 与 `Config/FreeRTOSConfig.h` 的节拍/中断优先级/栈换算 | 已完成（2026-11-27） |
| 2 | STM32/STMP3770 寄存器头文件 | 48 | 67739 | 仅按被 `drivers/`、`HAL/` 引用的宏/结构体反查寄存器语义与位定义；48 个头文件按外设分组抽读 | 已完成（2026-11-27） |
| 3 | System FreeRTOS 内核源 | 5 | 10098 | System 侧内核对象实现（tasks/queue/list/stream_buffer/memMang）与 `port.c/portISR.c` 的对接，重点堆管理 `memMang.c` | 已完成（2026-11-27） |
| 3 | System FreeRTOS 配置/头文件 | 19 | 13981 | `FreeRTOSConfig.h` 的 tick/优先级/堆上限/钩子配置，核对与 `SystemConfig.c` 一致性 | 已完成（2026-11-27） |
| 5 | FatFs 源 (System/filesystem/fatfs) | 6 | 23439 | `ff.c/ffsystem.c/ffunicode.c` 与 `warpper.c`、`diskio.c` 的调用契约；`ffconf.h`(T1) 的裁剪项 | 已完成（2026-11-27） |
| 5 | GMP 数学库头文件 | 4 | 6063 | 预编译 `libgmp.libcpp` 的 ABI 声明与 KhiCAS 使用面 | 已完成（2026-11-27） |
| 5 | KhiCAS 头文件 (被编译胶水引用) | 119 | 47717 | 只核对 `System/applications/user/khicas/*`、`System/utils/test.cpp` 实际 include 的头文件与 ABI 边界（预编译库符号） | 已完成（2026-11-27） |
| 5 | LibTomMath 头文件 | 7 | 2025 | 预编译 `libtommath.libcpp` 的 ABI 声明与 KhiCAS 使用面 | 已完成（2026-11-27） |
| 5 | tjpgdec 解码库 | 4 | 1296 | JPEG 解码入口 API 与 `SystemUI`/应用侧调用点、栈/内存需求 | 已完成（2026-11-27） |
| 6 | sbtools 打包工具源 | 25 | 8455 | SB 镜像格式/签名流程（`elftosb.c/sb.c/crypto.cpp`）与 `Script/build_fw.bd`、`ldr_ld.script` 的一致性 | 已完成（2026-11-27） |

> T2 精确文件清单（共 356 项）见 `out/phase0/tier-classification-final.csv` 的 `Tier=T2` 行；本报告按组汇总，阶段 1 每批回填“已核对符号/调用路径/本地改动点”。

## 4. T3 显式排除清单（**已于 2026-11-27 经用户确认**）

| 分组 | 文件数 | 排除理由 | 确认状态 |
| :--- | ---: | :--- | :--- |
| 未参与构建的上游 MicroPython 源码树（当前仅使用预编译 libmpy.libc，且 System/CMakeLists 已注释其引入） | 4132 | 例：`Libs/src/micropython-master/.git-blame-ignore-revs`、`Libs/src/micropython-master/.gitattributes`、`Libs/src/micropython-master/.github/FUNDING.yml` | 已确认（2026-11-27） |
| 未参与构建的上游 GMP 6.1.2 源码（链接的是预编译 Libs/libgmp.libcpp） | 1995 | 例：`Libs/src/gmp-6.1.2/.gdbinit`、`Libs/src/gmp-6.1.2/AUTHORS`、`Libs/src/gmp-6.1.2/COPYING` | 已确认（2026-11-27） |
| 未参与构建的 LVGL 上游源码（System/CMakeLists 中 add_subdirectory/KLib 已注释，改用自绘 GuiLite/UICore） | 1168 | 例：`System/KLib/lvgl/.codecov.yml`、`System/KLib/lvgl/.editorconfig`、`System/KLib/lvgl/.github/FUNDING.yml` | 已确认（2026-11-27） |
| 未参与构建的 LibTomMath 源码/样例（仅头文件 T2，链接预编译 Libs/libtommath.libcpp） | 215 | 例：`Libs/src/libtommath-0.39/.gitignore`、`Libs/src/libtommath-0.39/CVS/Entries`、`Libs/src/libtommath-0.39/CVS/Repository` | 已确认（2026-11-27） |
| 未参与构建的 MicroPython 适配源码（引用被注释） | 180 | 例：`System/KLib/mpy/extmod/virtpin.c`、`System/KLib/mpy/extmod/virtpin.h`、`System/KLib/mpy/genhdr/moduledefs.h` | 已确认（2026-11-27） |
| 未参与构建的 KhiCAS 源码（预编译 libcas/libkcasgui 已提供实现；仅头文件 T2） | 137 | 例：`Libs/src/khicas/MainIcon.bmp`、`Libs/src/khicas/Makefile`、`Libs/src/khicas/README` | 已确认（2026-11-27） |
| README 截图图片资源 | 49 | 例：`Image/0.png`、`Image/1.png`、`Image/10.png` | 已确认（2026-11-27） |
| 未参与构建的文件系统备选实现（System/CMakeLists 中 littlefs 行已注释） | 44 | 例：`System/filesystem/littlefs/.gitignore`、`System/filesystem/littlefs/DESIGN.md`、`System/filesystem/littlefs/LICENSE.md` | 已确认（2026-11-27） |
| 未参与构建的 Saturn 模拟器应用（add_subdirectory(emu48) 已注释） | 43 | 例：`System/emu48/CMakeLists.txt`、`System/emu48/MacTypePatch.h`、`System/emu48/MacWinAPIPatch.h` | 已确认（2026-11-27） |
| 未参与构建的 GameBoy 模拟器应用（add_subdirectory(gb) 已注释） | 19 | 例：`System/gb/CMakeLists.txt`、`System/gb/cpu.c`、`System/gb/cpu.h` | 已确认（2026-11-27） |
| 被禁用/归档的旧实现目录（不在任何 CMake 源清单中） | 13 | 例：`System/disable/SourceHanSans11.c_off`、`System/disable/SystemFs.c`、`System/disable/SystemFs.h` | 已确认（2026-11-27） |
| 预编译二进制库（链接目标；严禁重建/覆盖，只做符号级核对） | 6 | 例：`Libs/libcas.libcpp`、`Libs/libgiac.libcpp`、`Libs/libgmp.libcpp` | 已确认（2026-11-27） |
| 纯字模数据与生成辅助（fonts_hzk16*.ld 由链接脚本 INCLUDE，属二进制数据表） | 6 | 例：`fonts/dump.sh`、`fonts/fonts.txt`、`fonts/fonts_hzk16h` | 已确认（2026-11-27） |
| 文档/样例/日志类文件（非源码） | 5 | 例：`OSLoader/Component3rd/dhara/map_internals.txt`、`OSLoader/Scheduler/License/license.txt`、`OSLoader/Scheduler/include/stdint.readme` | 已确认（2026-11-27） |
| 预编译二进制工具（Windows 打包/烧写直接使用；其源码在 tools/sbtools 与 tools/sys_signer） | 4 | 例：`tools/edb.exe`、`tools/sbtools_win/elftosb.exe`、`tools/sbtools_win/sb_loader.exe` | 已确认（2026-11-27） |
| 纯字模/图像数据表（参与链接但无可读逻辑） | 4 | 例：`OSLoader/Fonts/font_ascii.h`、`OSLoader/Include/logo.h`、`System/graphics/ExistOSlogo.h` | 已确认（2026-11-27） |
| 文档/元数据 | 4 | 例：`.clang-format`、`.gitignore`、`.gitmodules` | 已确认（2026-11-27） |
| 第三方库归档压缩包（源码树已解压，归档不参与构建） | 3 | 例：`OSLoader/Component3rd/dhara.7z`、`OSLoader/Component3rd/tinyusb0.14.0.zip`、`OSLoader/Component3rd/tinyusb0.7.0.7z` | 已确认（2026-11-27） |
| 备份/废弃文件（不参与构建，内容与现役版本可能不一致） | 2 | 例：`OSLoader/boot.c.bak`、`OSLoader/services.c.bak` | 已确认（2026-11-27） |
| 被 .dis 后缀禁用的 FreeRTOS timers 源（不参与构建） | 1 | 例：`System/third_party/freertos/timers.c.dis` | 已确认（2026-11-27） |
| 纯图标像素数据表（无逻辑） | 1 | 例：`System/applications/user/khicas/khicas_ico.c` | 已确认（2026-11-27） |
| Git 子模块（未初始化，内容不可用） | 1 | 例：`tools/edb-unix` | 已确认（2026-11-27） |
| 未参与构建的 LVGL 配置文件（LVGL 整体未参与构建） | 1 | 例：`System/KLib/lv_conf.h` | 已确认（2026-11-27） |
| 未参与构建的应用（applications 仅引入 user/khicas） | 1 | 例：`System/applications/system/clockman.c` | 已确认（2026-11-27） |
| FreeRTOS 上游说明文本（非源码） | 1 | 例：`System/third_party/freertos/include/stdint.readme` | 已确认（2026-11-27） |
| 未参与构建的独立内存测试程序（不在 CMake 源清单） | 1 | 例：`System/memtest.c` | 已确认（2026-11-27） |

## 5. 分批阅读计划（阶段 1）

| 批次 | 主题 | 产出文件 | T1 文件/行 | T2 文件/行 | 状态 |
| ---: | :--- | :--- | ---: | ---: | :--- |
| 1 | OSLoader 启动链、虚拟内存、页表与 SWI 边界 | `audit/modules/osloader-core.md` | 41 / 6564 | 9 / 12262 | 已完成（2026-11-27） |
| 2 | OSLoader 外设驱动与 HAL（显示/键盘/时基/调频/NAND/FTL/USB/电源） | `audit/modules/osloader-drivers.md` | 30 / 6925 | 158 / 118183 | 已完成（2026-11-27） |
| 3 | System 启动链、FreeRTOS 内核适配与内存管理 | `audit/modules/system-kernel.md` | 23 / 2987 | 24 / 24079 | 已完成（2026-11-27） |
| 4 | System 图形层与 UI 交互主循环 | `audit/modules/system-graphics.md` | 12 / 7607 | 0 /  | 已完成（2026-11-27） |
| 5 | System 文件系统适配（FatFs）与应用移植胶水层 | `audit/modules/system-fs-apps.md` | 10 / 4333 | 140 / 80540 | 已完成（2026-11-27） |
| 6 | 构建链、链接脚本、打包签名工具与模拟器/验证脚本 | `audit/modules/build-and-emu.md` | 23 / 6629 | 25 / 8455 | 已完成（2026-11-27） |

## 6. 检索黑名单与扫描口径（硬约束执行记录）

- 全仓内容检索必须显式排除：`Libs/`（6,615 文件）、`System/KLib/`（1,354 文件）、`build/`、`out/`、`.git/`、未跟踪 `devkit/`。
- 本清单的“全仓”指 `git ls-files` 跟踪文件（8,531 项）；对 T3 大目录只做**清单级**统计，不逐文件读内容。
- 排除目录之外仍可能有历史会话遗留的未跟踪产物（仓库内 `out/` 与 `devkit/`、工作区 `out/`）；按“零复用”铁律，它们不作为任何分析证据，也不计入本清单。

## 7. 附：机器可读底表（均在仓库外，随本文档一同交付）

- `out/phase0/tier-classification-final.csv`：8,531 项逐文件层级分类（Tier/Path）
- `out/phase0/tier-lines-final.csv`：T1/T2 逐文件行数
- `out/phase0/gen-coverage.ps1`：本清单生成脚本（可复现）

---
_阶段 1 回填约定：每批结束后将对应行状态改为「已完成（YYYY-MM-DD）」并在 `audit/modules/<模块>.md` 记录 `file:line` 证据；若发现新的 T2/T3 边界，先更新本文件并说明理由。_
