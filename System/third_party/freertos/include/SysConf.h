#ifndef __SYSCONF_H__
#define __SYSCONF_H__

/* OP-026: memory map constants live in include/MemLayout.h (shared with the loader). */
#include "MemLayout.h"

#define INDICATE_LEFT      (1 << 0)
#define INDICATE_RIGHT     (1 << 1)
#define INDICATE_A__Z      (1 << 2)
#define INDICATE_a__z      (1 << 3) 
#define INDICATE_BUSY      (1 << 4)
#define INDICATE_TX        (1 << 5)
#define INDICATE_RX        (1 << 6)

#define FS_FATFS        0
#define FS_LITTLEFS     1
#define FS_TYPE         FS_FATFS

/* OP-026: all three sizes below come from include/MemLayout.h.
   - RAM_BASE:       virtual base of the guest paged RAM window
   - BASIC_RAM_SIZE: conservative heap watermark used by _sbrk and by the
                     graphics emergency frame buffer (historically fixed)
   - BASIC_HEAP_END: end of that watermark, NOT the heap limit; the heap may
                     grow up to GUEST_RAM_LOGICAL_END (276 KiB, ZRAM-backed) */
#define RAM_BASE            (GUEST_RAM_BASE)
#define BASIC_RAM_SIZE      (GUEST_RAM_BASIC_SIZE)
#define BASIC_HEAP_END      (GUEST_RAM_BASIC_END)

#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
_Static_assert(GUEST_RAM_STATIC_END <= GUEST_RAM_LOGICAL_END, "OP-026: static VM RAM window exceeds logical RAM");
_Static_assert(GUEST_RAM_BASIC_END <= GUEST_RAM_LOGICAL_END, "OP-026: basic heap watermark exceeds logical RAM");
_Static_assert((GUEST_RAM_LOGICAL_PAGES * GUEST_RAM_PAGE_SIZE) == GUEST_RAM_LOGICAL_SIZE, "OP-026: logical RAM size mismatch");
#endif



/* OP-036: the unit is StackType_t words (4 B on the ARM926 target), NOT bytes:
 * xTaskCreate(khicasTask, "KhiCAS", KhiCAS_STACK_SIZE, ...) commits
 * 24 * 1024 * 4 = 98,304 B (~96 KiB) of heap through pvPortMalloc().  Kept at
 * 24K words until a trustworthy stack high-water mark is measured
 * (configCHECK_FOR_STACK_OVERFLOW == 0 today, so nothing checks it). */
#define KhiCAS_STACK_SIZE   (24 * 1024)         /* StackType_t words, not bytes */


#endif