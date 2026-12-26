/*
 * MemLayout.h - single source of truth for the HP 39gII memory map, shared by
 * the OSLoader (host side) and the System image (guest side).  OP-026.
 *
 * Both sides used to carry their own copies of these numbers (SysConf.h,
 * SystemConfig.h, Script/sys_ld.script, Script/ldr_ld.script), which made it
 * easy for the guest heap and the loader's ZRAM-backed memory to drift apart.
 * Add new constants here and reference them from code; the linker scripts
 * mirror the address constants and carry matching link-time ASSERTs.
 */
#ifndef MEM_LAYOUT_H
#define MEM_LAYOUT_H

/* ---- Guest (System image) paged RAM -------------------------------- */
/* The loader's SystemConfig.h keeps its own VM_RAM_BASE/VM_RAM_SIZE for the
 * 3 MiB virtual address window it maps; the guards below use the GUEST_*
 * names so both can coexist in one translation unit. */
/* Virtual base of guest RAM; the loader maps this window page by page. */
#define GUEST_RAM_BASE            0x02000000
/* Guest page size (keep in sync with USE_TINY_PAGE in SystemConfig.h). */
#define GUEST_RAM_PAGE_SIZE       1024
/* Logical RAM backed by the loader's compressed ZRAM cache: 276 pages,
 * i.e. ZRAM_SIZE (92 KiB) times the 3:1 compression assumption. */
#define GUEST_RAM_LOGICAL_PAGES   276
#define GUEST_RAM_LOGICAL_SIZE    (GUEST_RAM_LOGICAL_PAGES * GUEST_RAM_PAGE_SIZE) /* 282624 B */
#define GUEST_RAM_LOGICAL_END     (GUEST_RAM_BASE + GUEST_RAM_LOGICAL_SIZE)       /* 0x02045000 */

/* Static window reserved by Script/sys_ld.script for .text/.rodata/.data/
 * .bss/.sys_stack.  It does NOT include the heap. */
#define GUEST_RAM_STATIC_BASE     0x02004000
#define GUEST_RAM_STATIC_SIZE     (200 * 1024)
#define GUEST_RAM_STATIC_END      (GUEST_RAM_STATIC_BASE + GUEST_RAM_STATIC_SIZE) /* 0x02036000 */

/* Legacy "basic heap" watermark.  _sbrk starts here conservatively and the
 * graphics layer puts its emergency frame buffer at its end (UICore.h); the
 * value is historically fixed, do not treat it as the heap limit. */
#define GUEST_RAM_BASIC_SIZE      (160 * 1024)
#define GUEST_RAM_BASIC_END       (GUEST_RAM_BASE + GUEST_RAM_BASIC_SIZE)         /* 0x02028000 */

/* ---- OSLoader (host) on-chip SRAM ---------------------------------- */
#define LDR_RAM_BASE           0
#define LDR_RAM_SIZE           (512 * 1024)
#define LDR_RAM_END            (LDR_RAM_BASE + LDR_RAM_SIZE)             /* 0x00080000 */
/* Fixed processor mode stacks below the top of SRAM:
 * ABT guard(4) + UND(0x400) + FIQ(0x200) + IRQ(0x200) + SVC(0x400) + SYS(0x400). */
#define LDR_MODE_STACK_BYTES   (4 + 0x400 + 0x200 + 0x200 + 0x400 + 0x400) /* 0x1004 */
#define LDR_SYS_STACK_ADDR     (LDR_RAM_END - LDR_MODE_STACK_BYTES)        /* 0x0007EFFC */
/* Guard below SYS stack, mirrored by HEAP_END in OSLoader/Config/SystemConfig.h. */
#define LDR_HEAP_RESERVE       0x200
#define LDR_HEAP_END           (LDR_SYS_STACK_ADDR - LDR_HEAP_RESERVE)     /* 0x0007EDFC */

#endif /* MEM_LAYOUT_H */
