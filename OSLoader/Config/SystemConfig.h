
#include "FreeRTOSConfig.h"

/* OP-026: SRAM/heap layout constants live in include/MemLayout.h. */
#include "MemLayout.h"

#define VERSION     "0.2.0"


#define MEMORY_BASE     (LDR_RAM_BASE)
#define MEMORY_SIZE     (LDR_RAM_SIZE)

#define SYS_LOG_BUFSIZE    (512)
#define CDC_PATH_LOADER  0
#define CDC_PATH_SYS     1
#define CDC_PATH_SCRCAP  2


#define ABT_STACK_ADDR      (MEMORY_BASE + MEMORY_SIZE - 4)
#define UND_STACK_ADDR      (ABT_STACK_ADDR - 0x400)
#define FIQ_STACK_ADDR      (UND_STACK_ADDR - 0x200)
#define IRQ_STACK_ADDR      (FIQ_STACK_ADDR - 0x200)
#define SVC_STACK_ADDR      (IRQ_STACK_ADDR - 0x400)
#define SYS_STACK_ADDR      (SVC_STACK_ADDR - 0x400)


#define HEAP_END        (SYS_STACK_ADDR - LDR_HEAP_RESERVE)


#define SEG_SIZE            1048576

#define USE_TINY_PAGE        (1)
#define VMRAM_USE_FTL        (1)
#define USE_HARDWARE_DFLPT   (1)

#define SEPARATE_VMM_CACHE  VMRAM_USE_FTL

#if SEPARATE_VMM_CACHE
    #define NONE     0
    #define MINILZO  1      // 2 KB Work Buffer
    #define QUICKLZ  2      // 60 KB Work buffer
    #define MEM_COMPRESSION_ALGORITHM     (MINILZO) //algorithm
#endif

#define TOTAL_MEM_PAGE  (260) /* OP-007: 32 Ki pages donated to binBuf private area */

#if VMRAM_USE_FTL
    #if USE_TINY_PAGE
        #if USE_HARDWARE_DFLPT
            #if SEPARATE_VMM_CACHE
                #if MEM_COMPRESSION_ALGORITHM
                    #define NUM_CACHEPAGE_VROM             ( 128 ) /* OP-007: 160->128, 32 pages freed for binBuf */  
                    #define NUM_CACHEPAGE_VRAM             ( 40 ) 
                    #define ZRAM_SIZE                      ( (TOTAL_MEM_PAGE - NUM_CACHEPAGE_VROM - NUM_CACHEPAGE_VRAM) * 1024 ) 
                    #define ZRAM_COMPRESSED_SIZE           ( (int)GUEST_RAM_LOGICAL_SIZE ) /* OP-026: 276 KiB logical RAM, see include/MemLayout.h */
                #else 
                    #define NUM_CACHEPAGE_VROM             ( 64 )  
                    #define NUM_CACHEPAGE_VRAM             ( 64 ) 
                    #define ZRAM_SIZE                      ( 170 * 1024 ) // compression ratio = 1
                    #define ZRAM_COMPRESSED_SIZE           ( ZRAM_SIZE ) // 1:1
                #endif
            #else
                #define NUM_CACHEPAGE             ( 292 ) // 292 KB (Reserve 4KB for OSL)
            #endif
        #else
        
            #if SEPARATE_VMM_CACHE
                #define NUM_CACHEPAGE_VROM             ( 64 )  
                #define NUM_CACHEPAGE_VRAM             ( 32 ) 
                #define ZRAM_SIZE                      ( 128 * 1024 )
            #else
                #define NUM_CACHEPAGE             ( 260 ) // 292 KB (Reserve 4KB for OSL)
            #endif
        #endif
    #else
        #define NUM_CACHEPAGE             ( 79 ) // 79 * 4 = 316 KB
    #endif
#else
    #if USE_TINY_PAGE
        #define NUM_CACHEPAGE             ( 32 )
        #define VM_RAM_SIZE_NONE_FTL      ( 256 * 1024 )
    #else
        #define NUM_CACHEPAGE             ( 32 )
        #define VM_RAM_SIZE_NONE_FTL      ( 168 * 1024 )
    #endif
#endif




#if USE_TINY_PAGE
    #define PAGE_SIZE           (1024)
#else
    #define PAGE_SIZE           (4096)
#endif

#define PAGES_SWAPFILE      (SIZE_SWAPFILE_MB * 1048576 / PAGE_SIZE)

#define VM_ROM_BASE             (0x00100000)
#define VM_ROM_SIZE             (1048576 * 6)
#define VM_ROM_SEG              (VM_ROM_BASE >> 20)
#define VM_ROM_NUM_SEG          (VM_ROM_SIZE / SEG_SIZE)

#define VM_RAM_BASE             (0x02000000)
#define VM_RAM_SIZE             (1048576 * 3)
#define VM_RAM_SEG              (VM_ROM_BASE >> 20)
#define VM_RAM_NUM_SEG          (VM_RAM_SIZE / SEG_SIZE)

#define VM_SYS_ROM_BASE         (0x03000000)
#define VM_SYS_ROM_SIZE         (1048576 * 4)
#define VM_SYS_ROM_SEG          (VM_SYS_ROM_BASE >> 20)
#define VM_SYS_ROM_NUM_SEG      (VM_SYS_ROM_SIZE / SEG_SIZE)

/*
#define VM_SYS_RAM_BASE         (0x02000000)
#define VM_SYS_RAM_SIZE         (1048576 * 6)
#define VM_SYS_RAM_SEG          (VM_ROM_BASE >> 20)
#define VM_SYS_RAM_NUM_SEG      (VM_RAM_SIZE / SEG_SIZE)
*/

#define VM_CACHE_ENABLE     (true)
#define VM_BUFFER_ENABLE    (true)

#define TOTAL_VM_SEG        ((VM_SYS_ROM_SIZE + VM_ROM_SIZE + VM_RAM_SIZE) / SEG_SIZE)


#define SIZE_SWAPAREA_MB    (VM_RAM_SIZE / 1048576)

#define CPU_DIVIDE_NORMAL       1
#define CPU_DIVIDE_PWRSAVE      3
#define CPU_DIVIDE_IDLE_INTIAL  10

// Flash is divided in sectors of size 2K,
// a block is 64 sectors, i.e. 128K,
// the flash is on blocks number 0 to 1024 (excluded)
// or on pages (sectprs) 0 to 65536 (excluded)
// edb writes pages 16 by 16 (32K)
#define FLASH_LOADER_BLOCK      22 // page 22*64=1408 (*2K)
#define FLASH_CONFIG_BLOCK      23
#define FLASH_SYSTEM_BLOCK      31 // page 31*64=1984 (*2K)
#define FLASH_DATA_BLOCK        160 // page 10240 (*2K), also named DATA_START_BLOCK 

#define FLASH_FTL_DATA_SECTOR   4096    //8MB Start

/* OP-010: ZRAM 写回回退策略（见 audit/03-design-OP-010.md §4.6）。
 * 正常路径不变；仅当压缩块分配失败时按 原页直存 -> swap 溢出 分层回退。
 * 三者均可用 -D 覆盖，用于 TEMP A/B 与紧急关闭。 */
#ifndef ZRAM_DIRECT_STORE
#define ZRAM_DIRECT_STORE       (1)          /* 不可压缩页原页直存 RAM */
#endif
#ifndef ZRAM_RAW_THRESHOLD
#define ZRAM_RAW_THRESHOLD      (PAGE_SIZE)  /* LZO 输出 >= 此值即直存（1,023 B 以下压缩才更省） */
#endif
#ifndef ZRAM_SWAP_OVERFLOW
#define ZRAM_SWAP_OVERFLOW      (1)          /* 池满溢出到保留 swap 扇区 */
#endif
/* OP-012: swap 溢出区按 FTL 扇区（2 KB）回写（vmMgr.c: onSector = offset/2048），
 * 上界必须用扇区口径；改前用 VM_RAM_SIZE/PAGE_SIZE（guest 页数）比较
 * FLASH_FTL_DATA_SECTOR（扇区数）：USE_TINY_PAGE=0（PAGE_SIZE=4096）配置下
 * 页数只有扇区数一半，guest RAM 扩展时会漏判越界。 */
#define ZRAM_SWAP_SECTOR_BASE   (0)
#if (ZRAM_SWAP_SECTOR_BASE + (VM_RAM_SIZE / 2048)) > FLASH_FTL_DATA_SECTOR
#error "swap overflow region overlaps FTL data area (see OP-012)"
#endif

#define MSC_CONF_OSLOADER_EDB   0
#define MSC_CONF_SYS_DATA       1

// MSC CDC 二进制数据缓冲（EDB cluster3: lba 104..167 × 512 B = 32 KB），start.c 的 binBuf 容量
#define CDC_BINMODE_BUFSIZE     32768

// MSC EDB cluster3 (DAT) geometry: LBA 104..167 x 512 B = 32 KiB
#define MSC_EDB_DAT_FIRST_LBA   104
#define MSC_EDB_DAT_SECTORS     64
#define MSC_EDB_DAT_SECTOR_SIZE 512
_Static_assert(CDC_BINMODE_BUFSIZE == MSC_EDB_DAT_SECTORS * MSC_EDB_DAT_SECTOR_SIZE,
               "CDC_BINMODE_BUFSIZE must match EDB cluster3 DAT geometry");
_Static_assert((CDC_BINMODE_BUFSIZE % PAGE_SIZE) == 0,
               "CDC_BINMODE_BUFSIZE must be page aligned");

#define VM_STATUS_SUSPEND           1
#define VM_STATUS_RUNNING           2
#define VM_STATUS_UNCONSCIOUS       3