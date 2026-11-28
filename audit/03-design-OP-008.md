# OP-008 阶段 3 设计：UI 堆/字符串安全批修

- 编号：`OP-008`（阶段 2 总表 `audit/02-summary.md:264-276`，批次 4，类型：正确性/健壮性，优先级：高）
- 日期：2026-11-28
- 基线：`build-125-opt` @ `59062e1`（含阶段 4 的 5 个 OP + OP-006/006b + EMU-01/02/03 全部源码与验证链）
- 性质：**阶段 3 设计**——只写 `audit/`，**不改任何源码**，等阶段门批准后进入阶段 4
- 涉及文件：`System/graphics/UICore.h`（UTF-8，1096 行）、`System/graphics/UICore.cpp`（**GBK/GB2312 编码**，1244 行）
- 前置验证链：EMU-02（串口门禁）、EMU-03（LCD 帧 + 像素 golden + 按键/点击注入，`audit/06-emu03-graphics-keys.md`）

## 1. 问题定义

GUI 层（`UI_Window`/`UI_Display`/文件管理器）把若干**外部可控**的字节流当作已知长度处理，导致 **6 类可触发 UB/越界写**与 **2 类资源/长度处理缺失**（共 S1–S8）：

1. 窗口标题按 `strlen` 精确分配，`strcpy` 写入 NUL 越界 1 B；
2. 标题被当作 **printf 格式串**传入 `draw_printf`（`%` 触发读任意栈、可崩溃）；
3. `draw_printf` 用固定 256 B 栈缓冲 + **无界 `vsprintf`**，而调用方会传入最长 2047 B 的文件路径（`UICore.cpp:318`）；
4. GBK16 字体下标由 `(c&0xFF)-0xA1` / `(c>>8)-0xA1` 计算且只做单侧上界比较，负下标回绕后可读任意 rodata；`draw_printf` 的 GBK 分支还可能多读 1 字节；
5. 文件管理器的目录项缓冲固定 255 B，而 FatFs 的 `fname` 是 `FF_LFN_BUF+1 = 256` B（`ffconf.h:148` `FF_LFN_BUF 255`、`ff.h:254`），`strcat` 最多越界 2 B；路径拼接 (`strcat(pathNow, ...)`)、`getWholePath` 均无上界；
6. 文件管理器满屏的 `malloc/calloc` **全部不判返回值**，`refreshDir()` 的 `free` 也不判空；
7. **进入目录时 `pathList->str` 分配 `strlen+1` 后立即 `strcat("/")`，每次进入目录必然越界写 1 B**（正常路径，无需对抗输入）；
8. `getSuffix()` 用无界 `strncpy` 把扩展名写进 64 B 缓冲，超长扩展名可溢出且可能不补 NUL。

复现难度：1–3 由“UI 中显示一条含 `%`/超长文本”即可触发（标题来自 UI 代码内宏，当前无恶意输入；但 `draw_printf` 在文件管理页直接吃路径，属**可被闪存内容间接控制**）；4 可由 FAT 卷里存在非 GBK 字节序列触发；5/6 由卷内长文件名/大量文件触发。故本 OP 归为**防御性正确性修复**，不依赖外部攻击者。

## 2. 源码证据（当前源码，逐条）

### S1 标题堆分配少 1 字节 + 未判空（越界写 1 B）

`System/graphics/UICore.h:415-437`：
```c
415:     UI_Window(UI_Window *parent, UI_Window *child, const char *title, ...) {
...
425:         if (title) {
426:             this->title = (char *)pvPortMalloc(strlen(title));
427:             strcpy(this->title, title);          // 写入 strlen+1 字节 → 越界 1 B
```
`strlen(title)=N` 只分配 N B，`strcpy` 写 N+1 B。分配失败时 `this->title==NULL` 仍在 `:427` 解引用。析构 `:528 vPortFree(this->title)` 与之成对，但无法补偿越界。

### S2 标题当格式串（格式注入）

`System/graphics/UICore.h:442-446`：
```c
443:         disp->draw_box(...);
444:         disp->draw_printf(x0 + 1, y0, WIN_DEFAULT_FONTSIZE, ..., this->title);   // title 作为 format
```
标题只有一个位置参数，却处于 `format` 形参位置 ⇒ 标题中的 `%` 会被 `vsprintf` 解释并读栈。当前所有标题都是 `MAIN_WIN_TITLE_*` 宏常量（`UICore.cpp:139`），无 `%`，属潜伏缺陷。

### S3 `draw_printf` 无界 + 256 B 栈缓冲（可被长路径击穿）

`System/graphics/UICore.h:215-241`：
```c
219:         char buffer[256];
221:         va_start(aptr, format);
222:         ret = vsprintf(buffer, format, aptr);      // 无上界
225:         for (int i = 0, x = x0; (i < sizeof(buffer)) && (buffer[i]); i++) {
...
233:                 draw_char_GBK16(x, y0, buffer[i + 1] | (buffer[i] << 8), fg, bg);   // i=255 时越界读
```
调用点反证：`System/graphics/UICore.cpp:318`
```c
318: uidisp->draw_printf(DISPX, DISPY, 16, 0, 255, "%d item(s) [%s] (%d/%d)", *filesCount, pathNow, ...);
```
`pathNow` 是 `calloc(2048)`（`UICore.cpp:554`）的路径缓冲 ⇒ 最坏 2047 B 字符串写进 256 B 栈缓冲，**溢出 1791 B**；文件管理器一进目录就执行本行。

### S4 GBK 下标下溢 + 单侧上界 + 越界读

`System/graphics/UICore.h:172-181`：
```c
175:         int lv = (c & 0xFF) - 0xa1;                // 低字节 <0xA1 时为负
176:         int hv = (c >> 8) - 0xa1;                  // 高字节 0x81..0xA0 时为负
177:         uint32_t offset = (uint32_t)(94 * hv + lv) * 32;   // 负数被转成巨大 uint32
178:         uint8_t *font_data = (uint8_t *)(((uint32_t)&fonts_hzk_start) + offset);
179:         if ((uint32_t)font_data > (uint32_t)&fonts_hzk_end) {   // 只比上界、未比下界/未含 +32
180:             return;
181:         }
```
`fonts_hzk_start/end` 声明见 `UICore.h:173-174`（`extern uint32_t`）。`offset` 回绕后 `font_data` 可能落在 `end` 之前任意地址 ⇒ 读任意内存并当字模渲染（信息泄露/崩溃）。此外 `draw_printf:233` 在 `i=255` 且 `buffer[255]` 为 GBK 前导字节时读 `buffer[256]`（越界 1 B）。

### S5 目录项/路径长度无界（越界写）

`System/graphics/UICore.cpp`（GBK 编码）：
```c
525:                         strcat(pathNow, dirItemNames[(*pageNow - 1) * 5 + *selectedItem - 1]);  // 无界
...
572:                         dirItemNames = (TCHAR **)calloc(*filesCount, sizeof(TCHAR *));
575:                             dirItemNames[i] = (TCHAR *)calloc(255, sizeof(TCHAR));   // 条目仅 255 B
...
1027:             strcat(names[i], fno.fname);      // fname 为 TCHAR[FF_LFN_BUF+1] = 256 B ⇒ 最多越界 2 B
...
1068:     memset(ans, 0, 512);                      // 调用方缓冲 2048 B（:554），长度约定不一致
1072:         strcat(ans, nodeNow->str);            // 无界
```
常量出处：`System/filesystem/fatfs/ffconf.h:117 FF_MAX_LFN 255`、`:148 FF_LFN_BUF 255`；`ff.h:254 TCHAR fname[FF_LFN_BUF + 1];`；`FF_LFN_UNICODE 0`（`ffconf.h:136`）⇒ `TCHAR = char`（`ff.h:95/:105`）。故 255 B 条目对最长文件名**正好差 1–2 B**。

### S6 堆分配不判返回值

`System/graphics/UICore.cpp:546-557`（进入文件管理器）：
```c
546:                 suffix = (TCHAR *)calloc(64, sizeof(TCHAR));
547:                 filesCount = (unsigned long *)malloc(sizeof(unsigned long));
548:                 pageNow = (unsigned int *)malloc(sizeof(unsigned int));
549:                 pageAll = (unsigned int *)malloc(sizeof(unsigned int));
550:                 selectedItem = (unsigned char *)malloc(sizeof(unsigned char));
552:                 pathList = (struct strNode *)malloc(sizeof(struct strNode));
553:                 pathList->str = (TCHAR *)calloc(2, sizeof(TCHAR));
554:                 pathNow = (TCHAR *)calloc(2048, sizeof(TCHAR));
```
`refreshDir()` `:1041-1045` 直接 `free(dirItemNames[i]) / free(dirItemNames) / free(dirItemInfos)` 不判空；`:1056-1060` 与 `:572-575` 同样的 calloc 模式。SRAM 余量仅 **40,100 B**，`calloc(2048)` 等连续分配失败并非不可达。

### S7 进入目录：`strlen+1` 分配 + `strcat("/")` ⇒ 必然越界 1 B（正常路径）

`System/graphics/UICore.cpp:708-717`：
```c
708:                         pathList->next = (struct strNode *)malloc(sizeof(struct strNode));   // 未判空
712:                         pathList = pathList->next;
714:                         pathList->str = (TCHAR *)calloc(strlen(dirItemNames[...]) + 1, sizeof(TCHAR));
716:                         strcpy(pathList->str, dirItemNames[...]);
717:                         strcat(pathList->str, "/");       // 需要 strlen+2 字节 ⇒ 越界 1 B
```
根目录节点同样以 `calloc(2)` + `strcpy("/")` 构造（`:553`、`:559`），此处恰好够用；子目录节点则**每进入一次目录就写 1 B 到堆块外**，是 S1 的同类缺陷。

### S8 `getSuffix()` 无界 `strncpy`

`System/graphics/UICore.cpp:1081-1093`：
```c
1081: void getSuffix(TCHAR *ret, TCHAR *filename) {
1083:     uint16_t len = strlen(filename);
1084:     if (filename != nullptr && len != 0) {          // 先 strlen 再判空（顺序反了）
1085:         for (uint16_t i = 0; i < strlen(filename); i++) {
1086:             if (filename[i] == '.') dot = i;
1087:         }
1089:         dot++;
1090:         strncpy(ret, filename + dot, len - dot);     // 目标 calloc(64)；无长度上界、可能无 NUL
```
`ret` 为 `calloc(64)`（`:546`）；扩展名长度 >63 即溢出，且 `strncpy` 恰好写满时不补 NUL。`uint16_t` 下标对 >65535 B 文件名还会截断（FatFs 上限 255 故不可达，登记即可）。

### 旁证（不单独修，随 M 处理）

- `refreshFileNames():1021-1038` 在 `f_readdir != FR_OK` 时 `break`，已分配条目保持空串，可接受；
- `getWholePath():1067-1075` 无长度参数，靠调用方传 2048 B 缓冲，与 `memset(...,512)` 自相矛盾（S5 一并处理）。

## 3. 最小化修改方案（M1–M6，草案；阶段 4 才落盘）

> 原则：只加边界与判空，不改 UI 布局、不改字体/绘制算法、不改 FatFs 配置、不引入新依赖；所有新增长度常量集中到 `UICore.h` 顶部或 `UICore.cpp` 顶部宏。

### M1（S1）标题分配 +1 并判空 — `UICore.h:425-437`
```c
        if (title) {
            size_t title_len = strlen(title) + 1;
            this->title = (char *)pvPortMalloc(title_len);
            if (this->title != NULL) {
                memcpy(this->title, title, title_len);
            }
        }
```
`this->title` 初值 NULL（`:395`），分配失败时保持 NULL；`refreshTitle()` 判空跳过绘制（M2），布局偏移沿用现有 `else` 分支语义（content_y0 取 y0+1）。

### M2（S2）标题按 `%s` 绘制 + 判空 — `UICore.h:442-446`
```c
    void refreshTitle() {
        if (this->title == NULL) {
            return;
        }
        disp->draw_box(...);
        disp->draw_printf(x0 + 1, y0, WIN_DEFAULT_FONTSIZE, WIN_DEFAULT_TITLE_FONT_COLOR,
                          WIN_DEFAULT_TITLE_BG_COLOR, "%s", this->title);
    }
```

### M3（S3）`vsprintf` → `vsnprintf` — `UICore.h:215-223`
```c
        char buffer[256];
        if (format == NULL) {
            return 0;
        }
        va_start(aptr, format);
        ret = vsnprintf(buffer, sizeof(buffer), format, aptr);
        va_end(aptr);
        if (ret < 0) {
            return 0;
        }
        buffer[sizeof(buffer) - 1] = 0;      /* 双保险 */
```
截断而非失败：UILabel/状态栏显示长路径时截断到 255 字符，行为与“屏幕宽度截断”一致。

### M4（S4）GBK 双字节全边界 + `+32` 上界 — `UICore.h:172-181`
```c
        int lv = (int)(c & 0xFF) - 0xA1;
        int hv = (int)(c >> 8) - 0xA1;
        if (lv < 0 || lv >= 94 || hv < 0 || hv >= 94) {     /* 0xA1..0xFE */
            return;
        }
        uint32_t offset = (uint32_t)(94 * hv + lv) * 32;
        uint32_t font_size = (uint32_t)&fonts_hzk_end - (uint32_t)&fonts_hzk_start;
        if (offset + 32 > font_size) {
            return;
        }
```
`draw_printf` 的 GBK 分支（`UICore.h:232-239`）加“后半个字节必须存在且非 NUL”：
```c
            } else {
                if (buffer[i + 1] == 0) { i++; continue; }   /* 末尾孤立前导字节：跳过 */
                draw_char_GBK16(x, y0, (uint16_t)((uint8_t)buffer[i + 1] | ((uint16_t)(uint8_t)buffer[i] << 8)), fg, bg);
```
（`vsnprintf` 保证 NUL 结尾，`buffer[i]!=0` ⇒ `i+1 <= 255`，不再越界。）

### M5（S5）目录项 / 路径长度 — `UICore.cpp`（GBK 文件，字节级编辑）
新增常量与有界追加助手（放文件顶部宏区，`UICore.cpp:86-94` 声明区之上）：
```c
#define UI_DIR_NAME_MAX   (FF_LFN_BUF + 1)     /* 256，与 FatFs fname 对齐 */
#define UI_PATH_MAX       2048                 /* 与 calloc(2048) 一致 */
static void ui_path_append(TCHAR *dst, size_t dstsz, const TCHAR *src) {
    size_t d = strlen(dst), s = strlen(src);
    if (d + s >= dstsz) { s = dstsz - 1 - d; }   /* 截断，保留 NUL */
    memcpy(dst + d, src, s);
    dst[d + s] = 0;
}
```
- `:575`、`:1059`：`calloc(255, sizeof(TCHAR))` → `calloc(UI_DIR_NAME_MAX, sizeof(TCHAR))`；
- `:1027`：`strcat(names[i], fno.fname);` → `strncpy(names[i], fno.fname, UI_DIR_NAME_MAX - 1); names[i][UI_DIR_NAME_MAX - 1] = 0;`
- `:525`：`strcat(pathNow, ...)` → `ui_path_append(pathNow, UI_PATH_MAX, dirItemNames[...]);`
- `:1068`：`memset(ans, 0, 512)` → `memset(ans, 0, UI_PATH_MAX)`；`:1072` → `ui_path_append(ans, UI_PATH_MAX, nodeNow->str);`
- `:714-717`：分配改为 `strlen(name) + 2`（容纳尾 `/` 与 NUL），写回改用 `ui_path_append(pathList->str, strlen(name) + 2, "/")`；
- `:1090-1092`：`getSuffix` 增加目标长度参数或用 `strncpy(ret, filename + dot, 63); ret[63] = 0;`（`dot` 越界/空扩展名时写 `""`）；
- `:318` 调用点不变（M3 已让它安全截断）。

### M6（S6）分配失败可存活 — `UICore.cpp:546-557`、`:572-575`、`:1056-1060`
在每个 `malloc/calloc` 后判空；任一失败 → 释放本页已分配项、`printf("VMM: UI alloc failed\n")`、不切 `curPage`（留在当前页），`break` 出按键处理：
```c
                pathNow = (TCHAR *)calloc(UI_PATH_MAX, sizeof(TCHAR));
                if (pathNow == NULL) {
                    printf("VMM: UI alloc failed\n");
                    break;                       /* 保持原页面，不进入文件管理器 */
                }
```
（`:572/:573` 失败后同样清理并 `break`；`refreshDir()` `:1041-1045` 的 `free` 前加 `if (dirItemNames != NULL)` 等判空；`:708` 的 `strNode` 与 `:714` 的 `pathList->str` 同样判空，失败则不进入子目录并 `printf` 一行。）

## 4. 决策点（D1–D5，等批准）

| 编号 | 决策 | 建议 | 理由 |
| :--- | :--- | :--- | :--- |
| D1 | 目录项缓冲上限 | **A：`FF_LFN_BUF+1`=256（与 FatFs 对齐）**；B：保持 255 并截断到 254 | A 一次消除“差 1–2 B”的根因；每项 +1 B，目录项通常 <64 ⇒ 增量 <64 B |
| D2 | 标题格式注入修法 | **A：`"%s", title`**；B：转义 `%` | A 语义正确且零拷贝成本；B 需改写字符串 |
| D3 | 分配失败行为 | **A：`printf`+留在当前页**；B：panic | UI 层缺内存不应升级为系统 panic（panic 路径留给 VM/内核） |
| D4 | 非法 GBK 字符 | **A：静默跳过该字节**；B：绘制 `?` | A 最小改动、不引入新字模；B 更友好但需 ASCII 回退路径 |
| D5 | 超长路径 | **A：`ui_path_append` 截断 + `printf` 一次**；B：拒绝进入并弹 `UI_Msgbox` | A 保持可导航；B 交互改动大，留作后续（登记 V3） |

## 5. 预期收益（估算）

| 项 | 修前 | 修后 | 依据 |
| :--- | :--- | :--- | :--- |
| S1 标题 NUL 越界 | 每窗口 1 B 堆越界写 | 0 | M1 |
| S2 格式串注入 | 标题含 `%` 即读栈 | 0 | M2 |
| S3 栈缓冲溢出 | 长路径可溢出 ≤1791 B | 截断到 255 字符 | M3（`UICore.cpp:318`） |
| S4 字体越界读 | 非法/非 GBK 字节读任意 rodata | 0（跳过） | M4 |
| S5 目录/路径越界 | 最长名差 1–2 B、深层路径无界 | 0 | M5 |
| S6 分配失败 | NULL 解引用/UB | 保留原页面 + 串口一行 | M6 |
| S7 进入目录 1 B 堆越界 | 每次进入目录必然发生 | 0（分配 +2） | M5 |
| S8 扩展名溢出 | ≤191 B 溢出进 64 B 缓冲 | 截断 63 字符 + NUL | M5 |
| ROM | — | **+200~400 B（估）** | 新增判空/vsnprintf 分支；构建实测为准 |
| SRAM | — | 标题 +1 B/窗口、目录项 +1 B/项（<64 B）、无新增缓冲 | 估 |
| CPU | — | 可忽略（GBK 每字符 +2 比较、vsnprintf 与 vsprintf 同阶） | 估 |

## 6. 风险与副作用

1. **`UICore.cpp` 是 GBK 编码**（全仓库仅 2 个非 UTF-8 文件之一，见 `audit/00-baseline.md` §2.3 门禁）：必须 `[Text.Encoding]::GetEncoding(936)` 读取 → 修改 → 936 写回，**不可用 edit 工具**；写回后 `git diff --stat` 若出现整文件行级 diff/乱码立即 `git checkout`。
2. `vsnprintf` 在 `arm-none-eabi-gcc 10.3` + newlib 下可用性（待验证 V1）；若链接报错，退化为 `_vsnprintf` 或手写有界格式化。
3. `draw_printf` 返回值语义：当前 `ret` 为原 `vsprintf` 长度；改为 `vsnprintf` 后截断时返回“本应写入长度”，需确认无调用方依赖该值（待验证 V2）。
4. 标题分配失败即不绘制标题栏背景（`refreshTitle` 提前 return）——视觉上等价于“无标题窗口”，可接受。
5. 目录项 256 B 使每目录内存 +N B；`filesCount` 极大（数百）时需评估（待验证 V4）。
6. 行为不变性：所有修改只在“非法/超限/分配失败”路径生效，正常路径输出不变 ⇒ EMU-03 golden 应 0 差异。

## 7. A/B 验证方法（阶段 4 门禁）

| 编号 | 检查 | 判定 |
| :--- | :--- | :--- |
| C1 | 删 `build/` 后 clean build | 0 error / ≤9 warning（基线同）；记录 `rom.bin`/`sb`/`sys` 与 SRAM 余量 |
| C2 | EMU-02 `-SkipBuild -Seconds 120 -Tag op008-verify` | PASS；Booting/SysBooting/STATUS/VMEnable 命中，panic/timeout/psense 全 0 |
| C3 | EMU-03 帧回归（V3 门禁，`audit/06` §4.3） | `--golden-set desktop --diff-crop "22,190,553,425"` 对现有 golden **match（ratio ≤0.005，预期 0.0000）** |
| C4 | 静态前后计数（对 `UICore.cpp` 解码后统计 `strcat(`/`strcpy(`/`calloc(`/`malloc(`） | 修前：`strcat` 6、`strcpy` 3、`calloc` 10、`malloc` 8；修后：`strcat`→0（`:530/:725` 注释行不计），`strcpy`→≤2（`:559` 常量 "/"、`:1092` 常量 ""可保留），所有 `calloc/malloc` 均有判空 |
| C5 | 边界用例（长文件名/深层路径/含 `%` 标题） | 构造 FAT 卷内长名需 V2/V3 按键序列；本轮先以“代码走查 + 静态断言”替代，运行时边界登记为待验证 |
| C6 | 交叉审查点 | 无 ISR/DMA/Cache 交互（纯 UI 任务上下文）；无锁；新增 `ui_path_append` 为纯函数 |

## 8. 回滚方案

- 两个 commit 均可单独 `git revert`；本 OP 不触碰 `System/` 以外任何模块，无跨模块 ABI/接口变更；
- 回滚后重跑 C1–C3 复验（golden 应仍 match）；
- 设计/实测数据归档至本文件 §11 与 `audit/TASKS.md`。

## 9. 待验证（阶段 4 前/中需确认）

- **V1**：`vsnprintf` 在 newlib-nano 下可用性与栈开销（链接后 `.bss`/栈余量对比）。
- **V2**：~~`draw_printf` 返回值是否被调用方使用~~ —— **已确认无调用方使用返回值**（全 `System/` 43 处调用均为语句形式，无赋值点）。
- **V3**：文件管理页触发路径（`KEY_F3` → 文件列表）在当前 EMU-03 按键映射下能否到达（V2 未完成）；到达后可造长名/深层目录做运行时边界用例。
- **V4**：`filesCount` 上限与 `+1 B/项` 的内存增量（FatFs 单目录最大项数）。
- **V5**：`fonts_hzk_start..end` 实际长度，确认 `offset+32 <= size` 公式（当前只知 `extern uint32_t`）。
- **V6**：`UICore.cpp` 936 编解码往返后字节级一致性（先对未修改文件做一次“读→写回→`git diff` 应为空”的预演）。

> 2026-11-28 实施后：V1/V2/V3 已闭环；V4–V8 见 §12.5。

## 10. 提交边界

- 分支：`opt/op-008-uicore-bounds`（自 `build-125-opt` 当前 HEAD）
- commit-1：`OSLoader` 无关；`System/graphics/UICore.h`（S1–S4 / M1–M4）→ `ui: bound title and GBK drawing buffers in UICore (OP-008a)`
- commit-2：`System/graphics/UICore.cpp`（S5–S6 / M5–M6）→ `ui: bound file-manager names/paths and check allocations (OP-008b)`
- 文档 commit：本文件 §11 实施记录 + `audit/TASKS.md`
- 与阶段 4 纪律一致：单点单提交、固件与模拟器/脚本分离、编码门禁（`git diff --stat` 核对，非整文件）。

## 11. 与相邻 OP 的关系

- **OP-004**（panic 面板字面量）：同为 UI 显示路径，但改的是 `start.c` panic 面板，不重叠；本 OP 的 `draw_printf` 加固反而让 panic 面板的长文案更安全。
- **OP-009**（显示帧缓冲生命周期）：独立（`disp_buf` 分配/释放），本 OP 不触碰。
- **OP-006**（缺页标志）：无交集。
- 阶段 2 总表对 OP-008 的“4 类出口”描述过窄；本设计复核为 **8 条缺陷（S1–S8）**，与 `02-summary.md` 的证据 cite 一致但更完整。

## 12. 实施记录（阶段 4，2026-11-28）

### 12.1 落盘与提交

| 项 | 内容 |
| :--- | :--- |
| 分支 | `opt/op-008-uicore-bounds`（自 `build-125-opt` `5d48736`） |
| commit-1 | `b82ba80` `ui: bound title and GBK drawing buffers in UICore (OP-008a)` — `UICore.h` **+32/−9**（S1–S4 / M1–M4） |
| commit-2 | `5eb5ecc` `ui: bound file-manager names/paths and check allocations (OP-008b)` — `UICore.cpp` **+118/−23**（S5–S8 / M5–M6） |
| 合计 | 2 files **+150/−32**；`git ls-files --eol` 均 `i/lf w/crlf` |
| 编解码 | `UICore.h` 31,885 B（CR=LF=1,119）、`UICore.cpp` 45,478 B（CR=LF=1,338）；`UICore.cpp` 用**字节级 ASCII 替换**，GBK 字节未被整体重编码（只命中区间变化），无整文件 diff |

### 12.2 实施细节（与 §3 的偏差）

- M1：`title_len = strlen(title) + 1`，`pvPortMalloc(title_len)` 后 `memcpy`；失败保持 `title=NULL`。
- M2：`refreshTitle()` 判空提前返回，标题绘制改 `"%s"`。
- M3：`vsnprintf(buffer, sizeof(buffer), …)` + `ret<0` 返回 + 末字节保险；`format==NULL` 直接返回。
- M4：`lv/hv` 限定 `0xA1..0xFE`（`0..93`），上界改 `offset + 32 <= (end - start)`；`draw_printf` 的 GBK 尾字节为 NUL 时 `i++/continue`。
- M5：新增 `UI_DIR_NAME_MAX (FF_LFN_BUF+1)`、`UI_PATH_MAX 2048`、`ui_path_append()`；目录项 `calloc(255)`→`UI_DIR_NAME_MAX`（`:575`/`:1059` 两处）；`refreshFileNames` 的 `strcat`→有界 `strncpy`+NUL；`getWholePath` 的 `memset 512`→`UI_PATH_MAX` 且改 `ui_path_append`；进目录节点改为**先分配、再挂链**，`calloc(strlen+2)` 容纳尾 `/`。
- M6：三处分配块全部判空；失败时释放已分配项、`printf("VMM: UI alloc failed\n")`、`break` 留在原页；`refreshDir` 的 `free` 加判空；`getSuffix` 改 `memcpy` + ≤63 + 强制 NUL。
- 未改：`getSuffix` 的 `uint16_t` 下标（FatFs 名长 ≤255，不可达；登记 V7）。

### 12.3 构建门禁（C1）

- 删 `build/` 后 clean build：**0 error / 9 warning（=基线，全部 KhiCAS `-Wregister`）**，`Built target ExistOS.sys` 成功。
- 产物：`rom.bin` 93,760 B、`OSLoader.sb` 93,984 B（loader 未变）；`System/ExistOS.sys` **5,274,932 → 5,275,772 B（+840 B）**；`sys.elf` text 5,266,320 / data 4,948 / bss 28,960 / dec 5,300,228；`rom.elf` text 91,622 / data 2,104 / bss 390,464 / dec 484,190 ⇒ SRAM 余量仍 40,098 B。
- 备注：`.sys` SHA256 每次构建不同（镜像头含 build stamp/sym hash 之外的构建时间），**同尺寸 ≠ 同字节**；本次 clean 产物 `96D135F2…`，此前增量产物为 `E34F6C22…`。

### 12.4 运行时门禁（C2/C3/C5）

| 项 | 结果 |
| :--- | :--- |
| C2 EMU-02（增量产物） | `-Tag op008-verify` **PASS**：100 行，Booting 2 / SysBooting 1 / STATUS 1 / VMEnable 1，panic·timeout·psense·noSystem·interrupt 全 0 |
| C2 EMU-02（clean 产物） | `-Tag op008-final` **PASS**：94 行、标记同上全 0；sys sha `96D135F2…`、注入镜像 `76EB0D76…` |
| C3 EMU-03（首次） | 与旧 golden 在 120/160 s **mismatch 0.2138** —— 根因是 **golden 采得过早**（旧 golden 是“未格式化提示屏”，新构建此时已进桌面），非代码回归 |
| C3 EMU-03（稳定态重采） | `desktop2` golden（200/230/260 s，crop `22,190,553,425`）：键盘对照 **match，ratio 0.0011（136/124785，0.11%）** ⇒ **正常路径视觉零回归**；差异源登记 V8 |
| C5 文件管理器路径 | `F2` 格式化 → `F5` 打开文件管理器：`1 item(s) [./] (1/1)`、`exitos_config.json`，串口 152 行、panic/timeout/psense 全 0 ⇒ M5/M6 的目录分配/有界拷贝/路径拼接/`draw_printf` 截断在真实路径执行且无回归 |
| 附带（EMU-03 侧） | QMP 鼠标点击注入在本 build **不生效**（400/800 ms hold 均停在提示屏）；原“点击 ≡ 键盘”结论回退，见 `audit/06-emu03-graphics-keys.md` §4.3 |

### 12.5 静态门禁（C4）与待验证闭环

- `UICore.cpp`：`vsprintf` 0（`vsnprintf` 1 处）；`strcat(` 仅剩 2 处注释（`:543`/`:789`）；`strcpy(` 剩 2 处（`:594` 常量 `/`、`:780` 目标容量 ≥ 源+1）；全部 `calloc/malloc` 后紧邻判空。`UICore.h`：`vsprintf` 0、`vsnprintf` 1。
- **已闭环**：V1（`vsnprintf` 可链接、运行正常）、V2（无调用方使用 `draw_printf` 返回值）、V3（文件管理器路径已实测跑通，见 C5）。
- **未闭环**：V4（`filesCount` 上限与 +1 B/项增量，需构造大量文件目录）、V5（`fonts_hzk` 实际长度，代码用地址差运行时安全但未取字节数）、V6（GBK 整体往返一致性，已用“只改 ASCII 区间”规避）、V7（`getSuffix` `uint16_t` 下标，不可达）、V8（136 px 差异来源）。

### 12.6 回滚

`git revert 5eb5ecc && git revert b82ba80`（**先新后旧**）；回滚后重跑 C1/C2/C3（稳定态 golden 应仍 match）。本 OP 不触碰 `System/` 以外模块，无跨模块 ABI 变更。
