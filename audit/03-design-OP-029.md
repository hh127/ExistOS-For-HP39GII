# OP-029：镜像完整性策略显式化（SB 零密钥 / 弱哈希 / 威胁模型）

> 分支 `opt/op-029-integrity`（基于 `27ecbe8`）。**本文件是决策分析，不含任何源码 / 工具 / 构建脚本改动**：工作树在 `27ecbe8` 上 `git diff` 为空，本文件为唯一新增内容。OP-029 状态维持 **待用户决策**（威胁模型未定，不进入实现）。

## 1. 现状：SB 校验链实际做了什么

### 1.1 结论表

| 问题 | 结论 | 证据 |
|---|---|---|
| 构建是否"签名"了镜像？ | **否**。构建命令用 `elftosb -z`，即"加入全零密钥"，不是真实密钥 | `OSLoader/CMakeLists.txt:124`（Windows）、`:136`（Unix）；`tools/sbtools/elftosb.c:388-394` |
| 所谓"密钥"是什么？ | **公开常量**：AES-128 全零密钥（16 B 0x00），任何人可复算 | `tools/sbtools/sb.c:1410-1414`（`sb_get_zero_key()`） |
| 每个镜像是否另有密钥？ | 有随机 DEK（16 B），但仅用于加密 payload，且 DEK 自身用零密钥加密后写进 key dictionary | `sb.c:320`（随机 DEK）、`sb.c:368-376`（字典条目）、`sb.h:73-77` |
| CBC-MAC 覆盖什么？ | 头部 + 全部 section header；**IV 固定为 0**，密钥 = 构建密钥（即零密钥） | `sb.c:345-350`、`sb.c:360-365`；验证端 `sb.c:896-900` |
| 加密 IV 从哪来？ | **SB 头前 16 B**（= 头部 SHA-1 的前 16 B），不是随机 nonce | 写端 `sb.c:342`；读端 `sb.c:928` |
| 末尾 32 B 是什么？ | `SHA-1(image[:-32])` + 12 B 随机数，AES-CBC 加密；**密钥 = 该镜像的 DEK**（不是零密钥；零密钥只保护 DEK） | `sb.c:486-493`；验证端 `sb.c:1189-1198` |
| 谁在验这个 SHA-1？ | 宿主工具（`sbtoelf -d` / `elftosb -d`）会验；**构建门禁不验**（`verify_sb.cmake` 只查结构）；代码注释明言**引导 ROM 忽略该 SHA-1** | `sb.c:1184-1223`；`Script/verify_sb.cmake:13-75`；`sb.c:1213-1215` |
| `sys_signer` 是签名工具吗？ | **不是**。它把 `sys_symtab.txt` 中符号**地址**做 XOR 校验和，写入 `ExistOS.sys` 的第 4 个 32 位字；不读代码字节 | `tools/sys_signer/main.c:27-68`、`:150-162`；`System/CMakeLists.txt:125-131` |
| 引导时验了什么？ | 只验 System 镜像头两个 magic word（`0xEF5AE0EF`、`0xFECDAFDE`）；sys_signer 写入的 word[3] 不被 loader 使用 | `System/core/init.c:31-34`；`OSLoader/start.c:302-304` |

**一句话结论**：当前 SB 镜像的"完整性"是**公开可复算的校验和**——能防意外损坏/截断（宿主工具层面），**不是认证**（不防有意篡改），**也不提供机密性**（零密钥解出 DEK 后可解出全部 payload，见 §3 第 3b 步）。

### 1.2 写链（`tools/sbtools/sb.c:290-511`）

1. 生成 16 B 随机 DEK（`:320`）；写头部，头部 SHA-1 覆盖整个头（`:339`）。
2. `memcpy(crypto_iv, &sb_hdr, 16)`（`:342`）→ IV 取头部前 16 B，可预测、不含秘密。
3. 对每个构建密钥做"头部 + section header"的 CBC-MAC（`:345-350`、`:360-365`），并写 key dictionary：`hdr_cbc_mac` + 用构建密钥加密的 DEK（`:368-376`）。
4. 用 DEK 加密 tag 命令与 payload（`:408-452`），CBC 链从 `crypto_iv` 重新起算（`:423-436`）；NOP 随机填充（`:463`）。
5. 末尾写 `SHA-1(已有内容) || 12 B 随机`，再用**当前加载的密钥（DEK）**加密（`:486-493`）。

### 1.3 读/验证链（`sb.c:880-1223`）

1. 对每个"配置的密钥"重算头部+section header 的 CBC-MAC（IV=0），与字典条目的 `hdr_cbc_mac` 比对（`:896-921`）。
2. 命中后用该密钥 + IV=镜像[0:16) 解出 DEK（`:928-930`），并 `crypto_setup(&real_key)`（`:981`）。
3. 末尾 32 B 用 DEK 解密，比较前 20 B 与 `SHA-1(image[:-32])`（`:1189-1209`）；不符为致命 `SB_CHECKSUM_ERROR`，除非显式 `-i` 忽略（`:1211-1222`）。

### 1.4 构建链中的三个"看起来像安全"的环节

- `OSLoader/CMakeLists.txt:121-147`：每次构建都跑 `elftosb -z`——`-z` 是"零密钥"标记，不是 sign 开关。
- `OSLoader/CMakeLists.txt:151-157`（OP-028 门禁）：`verify_sb.cmake` 只验 magic/version/`image_size`/边界，**不验任何哈希或签名**（`Script/verify_sb.cmake:13-75`）。
- `System/CMakeLists.txt:125-131`：`sys_signer` 只把符号地址校验和写入 SysBin 头，用于运行期 ABI/符号布局标识，不保护内容。

## 2. 威胁模型选项

记号：**T1** 意外损坏/传输错误；**T2** 能改发行文件但不能合法重打包的人（如下载源单字节替换）；**T3** 拿到仓库 + 公开工具（`-z`）的人，可完整重打包并生成通过所有校验的镜像；**T4** 能改构建/发布链的人。

### 选项 A：保持现状 + 显式文档化（最小改动）

- **攻击者假设**：只考虑 T1；明确声明镜像"未签名、仅开发/自用"。
- **能防**：宿主工具可发现意外损坏（SHA-1）；`verify_sb.cmake` 能拦下截断/错位产物（OP-028）。
- **不能防**：T2/T3/T4 的有意篡改；不能证明来源。
- **改动面**：文档（`audit/`、README、发布说明），0 行代码。
- **成本**：最低（1 次文档提交）。
- **构建/发布影响**：无。
- **局限**：如果文档措辞不够醒目，读者仍可能把 `-z`/`sys_signer`/CBC-MAC 误读为"已签名"（这正是 OP-029 要消除的误解）。

### 选项 B：构建/发布期"强度显式化"（推荐用于无真机路线）

- **攻击者假设**：覆盖 T1 + T2（下载/镜像站层面），不声称抵抗 T3。
- **能防**：错刷/损坏镜像、下载被截断或替换（前提：用户按发布页的 SHA-256 清单核对）；发布页/README 明示"development / unsigned image"后，误信"已签名"的风险下降。
- **不能防**：T3（有仓库与工具者可重打包，见 §3 演示）；T4。
- **改动面**：`audit/` 文档 + README/发布文案 + 一个"发布哈希清单"生成步骤（可先手工，或 CMake 打印 SHA-256）；固件源码 0 改动。
- **成本**：低（文档 + 脚本/发布流程各 1 项；无密钥管理）。
- **构建/发布影响**：CI/发布需记录 `ExistOS.sys`、`rom.bin`、`OSLoader.sb` 的 SHA-256。注意 SB 含随机 DEK/随机填充/时间戳，**每次构建哈希不同**（§5 实测），所以清单必须"每次发布重新生成"；可复现的 `ExistOS.sys`/`rom.bin` 可采用固定 `SOURCE_DATE_EPOCH` 做 A/B 核对（本轮已验证字节一致）。
- **可验证性**：现在就能在 CI/本机完成，无需真机。

### 选项 C：引入真签名（OTP 密钥 + 真实密钥打包）

- **攻击者假设**：要抵抗 T3（持仓库/工具者伪造镜像）。
- **能防**：只有"镜像由持有私钥/真实密钥的一方生成"这一点成立时才有效；需要引导 ROM 用**不在镜像内**的密钥（OTP/fuse）验证 key dictionary。
- **不能防**：T4（构建链被改）；密钥泄露后的全部镜像。
- **改动面**：`OSLoader/CMakeLists.txt` 改为 `--real-key`（`elftosb.c:334` 已有该选项，`sb.c:378-384` 有 override 路径）+ 密钥文件/CI secret + 真机 OTP 注入流程 + 发布文档。
- **成本**：高且不可逆：OTP/密钥烧写通常一次性；密钥保管、轮换、丢失恢复都要制度；本仓库内**未见**可审计的 OTP 注入流程，ROM 是否按预期校验 key dictionary **无法从本仓库验证（待验证）**。
- **构建/发布影响**：所有发布构建都依赖真实密钥；CI 需安全注入；无法再靠 `-z` 复现历史镜像。
- **风险**：在无真机验证条件下承诺 C，可能得到"看起来签名了、真机却不验"的假安全；若 OTP 写错可能变砖。**不建议在无真机路线落地。**

### 2.4 对比

| 维度 | A 现状+文档 | B 强度显式化 | C 真签名 |
|---|---|---|---|
| 抵抗 T1（意外损坏） | 是（宿主工具可验） | 是 | 是 |
| 抵抗 T2（下载/镜像站替换） | 否（无发布哈希可核对） | 是（发布 SHA-256 + 声明） | 是 |
| 抵抗 T3（持工具重打包） | 否 | 否（诚实声明） | 是（前提：ROM 真验 OTP 密钥） |
| 代码改动 | 0 | 0（可加发布脚本） | CMake + 密钥 + 工具链 |
| 真机需求 | 无 | 无 | **有（OTP 不可逆）** |
| 本仓库内可验证 | 是 | 是 | 否（ROM/OTP 行为待验证） |
| 成本 | 低 | 低 | 高 |

## 3. 只读重打包演示（未改仓库、未刷机）

全部在 `out/op029/` 对 `build/` 产物的**副本**操作；脚本见 `out/op029/demo/run_demo.sh`，完整日志 `out/op029/demo-run.log`。解释器为独立的纯 Python 校验器 `out/op029/verify_sb.py`（自带 AES-128-CBC 与 FIPS-197 自检，不依赖第三方 crypto 包），校验：magic / 版本 / `image_size` / 头部 SHA-1 / section 边界 / **零密钥 CBC-MAC** / **零密钥解出 DEK** / **DEK 解密末尾 SHA-1**。

| # | 命令/动作 | 关键输出（实测） |
|---|---|---|
| 0 | 复制 `build/OSLoader/OSLoader.sb` + `rom.bin` | SB 97,056 B sha256 `2d8e84d2…`；rom 96,820 B sha256 `828f6c4f…` |
| 1 | `python verify_sb.py orig-OSLoader.sb` | **ALL CHECKS PASS**；header SHA-1 `916ee34d…`；字典 MAC `8dfe86ef…` == 零密钥重算值；解出 DEK `3ebd607d…`；末尾 SHA-1 `744a40b7…`；section[0] = [160,97024) 96,864 B |
| 2 | 改 `rom.bin` 4 字节（0x800: `48 00 00 0a` → `12 5a 5a 50`） | `tampered-rom.bin` 96,820 B |
| 3 | `tools/sbtools_win/elftosb.exe -z -c Script/build_fw.bd -o forged-OSLoader.sb tampered-rom.bin` | forged SB 97,056 B sha256 `9c3b81a6…`；**ALL CHECKS PASS**（零密钥 MAC `9d1b6645…`、DEK `f6dd7ff6…`、末尾 SHA-1 `0d921e29…` 全部自洽） |
| 3b | 用解出的 DEK 解两段密文 `[144,160)`+`[160,97024)` | 明文 96,880 B；tag 命令两者相同 `1a01010000000000a617000001000000`；LOAD 头 `d002…`→`8302…`；明文仅 **21 B 不同**（偏移 17、29-32、2081-2084=被改的 4 B、96853-96864=随机填充）→ 篡改内容确实进入镜像 |
| 4 | 对成品 SB 偏移 0x2000 翻转 1 bit（不重算哈希） | `header_sha1_unkeyed` 仍 OK，`file_sha1_encrypted_dek` **FAIL** → `VERIFICATION FAILED`（EXPECTED_FAILURE=1）→ 能发现**意外**损坏 |
| 5 | 对同一 tampered rom 再打包一次 | forged2 sha256 `9feab276…`，**ALL CHECKS PASS**；两次打包产物 **96,622 B 不同**（随机 DEK）→ 无秘密、无 nonce，任何人可无限重打包 |

安全性：演示只执行 `elftosb.exe -z`（纯文件生成）与 Python 校验；**未运行** `sb_loader` / `flash` / `edb` 目标，**未**擦 NAND、**未**写 OTP、**未**刷机。演示前后仓库 `git status --porcelain` 为空。

补充：预编译的 `tools/sbtools_win/elftosb.exe -d` 不打印源码里的 "Real key:" 调试行（`out/op029/demo/elftosb-debug.log` 只有 LOAD/JUMP），因此"密钥公开"由独立校验器**复算**证明，而非依赖工具自述。

## 4. 建议与需用户决策

**建议：无真机路线选 B；把 A 的措辞作为 B 的基线文案；C 先记录为"待硬件/OTP 政策决定后再评估"，本轮不实施。**

理由（均基于 §3 实测）：

1. 当前镜像可被任何持有 `-z` 工具的人完整重打包，且重打包结果通过全部可用的校验（§3 第 3 步）——因此任何"已签名"的表述都不成立，必须消除。
2. A 成本最低但保留了被误读的空间；B 只增加"发布 SHA-256 清单 + 明示 unsigned/development"即可覆盖偶然损坏与下载替换这类现实风险，且 0 固件改动。
3. C 只有在引导 ROM 确实以 OTP 密钥验证时才成立，而该行为本仓库不可审计、且 OTP 写入不可逆——在无真机验证条件下落地 C 属于"承诺了无法验证的安全"。

**需用户决策（1-3）：**

- **Q1（威胁模型范围）**：对外分发的镜像是否需要抵抗"持有仓库/工具的人重新打包"（T3）？若"是"，A/B 均不满足，只能走 C；若"否/暂不需要"（只需防意外损坏与下载替换），B 足够。
- **Q2（发布形态）**：是否接受"发布页/README 明示 development/unsigned + 每次发布附 SHA-256 清单"？清单形式选手工发布（低成本）还是 CMake/CI 自动打印（可复现、推荐）。
- **Q3（C 的可行性）**：是否允许未来在真机写 OTP 烧密钥（不可逆）？若不接受，C 从安全策略中移除，OP-029 以"文档化（B）"关闭；若接受，需另开真机项评估密钥保管与 ROM 验证行为（当前"待验证"）。

## 5. 对构建产物的影响（本 OP 不改代码）

- `git diff 27ecbe8` 为空（HEAD 仍为 `27ecbe8`，本次仅新增本文件）→ 固件/工具/构建脚本零改动。
- 两次 clean build（`SOURCE_DATE_EPOCH=1700000000`，日志 `out/op029/build-A.log` / `build-B.log`）：均 **0 error / 9 warning（=基线**，全部为 `Libs/src/khicas/*.h` 的 `-Wregister`）。

| 产物 | build A | build B | 结论 |
|---|---|---|---|
| `System/ExistOS.sys` | 4,657,824 B sha256 `faa0a0f4…` | 4,657,824 B sha256 `faa0a0f4…` | 字节一致 |
| `sys.elf` text/data/bss/dec | 4,653,283 / 4,532 / 27,856 / 4,685,671 | 同左 | 一致 |
| `OSLoader/rom.bin` | 96,820 B sha256 `828f6c4f…` | 96,820 B sha256 `828f6c4f…` | 字节一致 |
| `OSLoader/OSLoader.sb` | 97,056 B sha256 `4b0aeb47…` | 97,056 B sha256 `2d8e84d2…` | 不同（随机 DEK/pad/timestamp；预编译 `elftosb.exe` 忽略 SDE） |
| `sys_signer` 输出 | `System Symbol Hash:57c03ca3` | 同左 | 一致 |

- EMU-02 `op029-final1`：**PASS**（90 s，串口 115 行；`Booting...` 2 / `System Booting...` 1 / `SYSTEM STATUS` 1 / `Virtual Memory Enable.` 1；panic·timeout·psense·noSystem·interrupted 全 0；注入 `ExistOS.sys` sha256 `faa0a0f4…`）。日志 `out/op029/emu02-op029-final1.log`，运行目录 `out/emu02/runs/op029-final1/`。
- 结论：本 OP 交付**不改变任何构建产物字节**；唯一外部可见变化是推荐采用的发布哈希清单（选项 B，未实施）。

## 6. 真机项

无新增真机项。`audit/09-device-pending.md:9-14` 的计数保持 **必须真机 32 / EMU 可补做 6 / 仅需用户决策 1（= OP-029）**；`:68` 的 OP-029 描述在用户回答 Q1-Q3 前不变。OP-029 仍是**决策项**，不是真机项（2026-12-12 决策后「仅需用户决策」= 0，见 §10）。

## 7. 回滚

纯文档：`git revert <docs commit>`（或 `git rm audit/03-design-OP-029.md`）。无构建/固件/刷机影响；`out/op029/` 为外部未跟踪证据目录，可直接删除。

## 8. 复现与证据索引

- 文档：本文件。
- 演示脚本：`out/op029/demo/run_demo.sh`（含 `tamper_bin.py`、`flip_byte.py`、`sb_payload.py`）。
- 校验器：`out/op029/verify_sb.py`（`python out/op029/verify_sb.py <sb file>`；纯 Python AES-128-CBC + FIPS-197 自检）。
- 日志：`out/op029/demo-run.log`（总）、`demo/verify-*.log`、`demo/payload-*.log`、`demo/repack-diff.log`、`out/op029/build-A.log`、`build-B.log`、`out/op029/emu02-op029-final1.log`。
- 附注（待核对，不改代码）：`audit/TASKS.md:26` 的残留描述"sb.c:294 crypto_iv 未初始化"与当前树不符——当前 `sb.c:297` 声明、`sb.c:342` 在首次使用（`:373`/`:418`/`:492`）前由 `memcpy(crypto_iv, &sb_hdr, 16)` 初始化。

## 9. 实施记录

| 项 | 内容 |
|---|---|
| 分支 / 基线 | `opt/op-029-integrity`，基线 `27ecbe8` |
| 代码 commit | 无（本 OP 不做代码改动） |
| 文档 commit | 本文件；hash 见 `git log -1 -- audit/03-design-OP-029.md` |
| 证据 | clean build A/B（9 warning = 基线，sys/rom 字节一致）；只读重打包演示 §3 五步；EMU-02 `op029-final1` PASS |
| 状态 | **已决策并实施**（选项 B，`881af96`）；实施细节与验证见 §10 |

## 10. 决策与选项 B 实施记录（2026-12-12）

- **用户决策**（2026-12-12）：Q1 **不要求抗 T3**——持 `-z` 工具重打包者不在威胁模型内；Q2 **采用选项 B**——明示 unsigned/development，并在每次发布自动生成 SHA-256 清单；Q3 **不写 OTP**——选项 C 本轮及可见规划内不实施，OTP 写密钥与 ROM 验证行为保持「待验证」。
- **实施**（`881af96`，5 文件 **+104/−0**，0 固件源码改动）：①`Script/gen_release_manifest.cmake`（新增 81 行）对 `System/ExistOS.sys`、`OSLoader/rom.bin`、`OSLoader/OSLoader.sb` 生成 `<build>/release-manifest.sha256`；头部写明 development/UNSIGNED、`elftosb -z` 公开全零密钥、无认证/无机密性、`commit:`（`git rev-parse --short HEAD`）、`built-at:`（`SOURCE_DATE_EPOCH`），并注明 `OSLoader.sb` 含随机 DEK/pad、每版不同仅作参考；哈希行为 `sha256sum -c` 兼容格式（`<sha256>  <path>`），尾部附字节数注释。②根 `CMakeLists.txt` 新增 `add_custom_target(release-manifest ...)`，**不进入默认构建**，显式 `cmake --build build --target release-manifest` 触发。③`README.md`/`README_en.md` 在安装节前加入「签名状态（2026-12-12）」提示块：开发/未签名镜像、无认证/无机密性、下载后按 manifest 核对 `sys`/`rom.bin`、链接本文档。④`.github/workflows/build.yml` 新增 `Generate release SHA-256 manifest` 步骤（每次构建生成并打印），发布附件 `files:` 与分支 `upload-artifact` 路径均加入 `build/release-manifest.sha256`。
- **验证**（固定 `SOURCE_DATE_EPOCH=1700000000` clean build）：**0 error / 9 warning（=基线）**；`System/ExistOS.sys` 4,658,568 B sha256 `0e2ed5873be82f659ecb0ac88324395c4efbae60d55f51d57d8352e219bf0871`、`OSLoader/rom.bin` 97,040 B sha256 `0d722293872e4a07d71c132e60cabb9674aef6327236e6c82ba6fbb4d467e7b7` **均与 OP-036 canonical 逐字节一致**（本 OP 不改变任何固件产物）；`OSLoader/OSLoader.sb` 97,264 B sha256 `03502509…`（随机 DEK，仅参考）；manifest `sha256sum -c` **3/3 OK**、无格式警告，提交后重生成头部 `commit: 881af96`；EMU-02 `lead-op029b-emu02` **PASS**（90 s、473 行、Booting 2/SystemBooting 1/STATUS 6/VMEnable 1、panic/timeout/psense/noSystem/interrupted 全 0、注入 sys sha `0e2ed587…`、head `881af96` dirty=False）；`git diff --check` 通过、编码门禁 OK（351 files）。
- **验证中修复的脚本缺陷**：CMake list 分隔符是 `;`，头部注释 `only; System/...` 被拆成两项、第二项退化为非哈希行，`sha256sum -c` 报 `WARNING: 1 line is improperly formatted`；改为 `only. System/...` 后 3/3 OK、stderr 空。
- **残余**：manifest 只覆盖确定性产物与 SB 的参考哈希，**不提供认证/机密性**（Q1 已接受该威胁模型）；SB 随机 DEK/pad 使 `OSLoader.sb` 哈希每版不同（文档已注明）；CI 步骤只在 GitHub Actions 上实际执行，本地仅验证等价命令；清单权威性依赖发布渠道安全（HTTPS/仓库账号），超出固件范围。
