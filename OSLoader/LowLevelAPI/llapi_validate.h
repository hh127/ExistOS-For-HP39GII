#ifndef __LLAPI_VALIDATE_H__
#define __LLAPI_VALIDATE_H__

#include <stdint.h>
#include <stdbool.h>

/*
 * OP-014/OP-013: pure argument predicates shared by the slow-SWI gates in
 * llapi.c (SET_CONTEXT, DISPLAY_FLUSH, MEM_PHY_INFO) and by
 * vmMgr_checkAddressValid() (OP-013).
 *
 * The firmware pairs each predicate with vmMgr_checkAddressValid(..., PERM_*):
 * the predicate rejects bad geometry, alignment and loader-RAM/NULL pointers
 * that vmMgr_checkAddressValid() answers unconditionally; the VM manager then
 * answers whether the guest bytes are mapped with the required permission.
 *
 * Header-only and free of firmware dependencies so the very same code is
 * compiled by the out-of-tree A/B harness (audit/03-design-OP-014.md).
 */

/* True when addr is 4-byte aligned. */
static inline bool llapi_ptr_aligned(uint32_t addr) {
    return (addr & 0x3u) == 0u;
}

/* True when [addr, addr + size - 1] stays inside the 32-bit address space.
 * size == 0 is rejected. */
static inline bool llapi_range_no_wrap(uint32_t addr, uint32_t size) {
    return (size != 0u) && ((addr + (size - 1u)) >= addr);
}

/* True when addr is outside the loader's private RAM window [0, min_addr):
 * guest-visible addresses always start at MEMORY_SIZE (512 KiB, see
 * include/MemLayout.h LDR_RAM_SIZE). OP-013: vmMgr_checkAddressValid()
 * uses this to keep the loader page pool, TLSF heap and TCBs out of reach
 * of guest-supplied pointers even when perm is PERM_R. */
static inline bool llapi_guest_addr_ok(uint32_t addr, uint32_t min_addr) {
    return addr >= min_addr;
}

/* True when addr may hold a guest 32-bit word buffer of 'words' words:
 * aligned, not inside the loader RAM window (below min_addr), no wrap. */
static inline bool llapi_guest_words_ok(uint32_t addr, uint32_t words,
                                        uint32_t min_addr) {
    return (addr >= min_addr) && llapi_ptr_aligned(addr) &&
           llapi_range_no_wrap(addr, words * 4u);
}

/* True when addr may hold a guest byte buffer of 'size' bytes: not inside the
 * loader RAM window (below min_addr), no wrap. */
static inline bool llapi_guest_buf_ok(uint32_t addr, uint32_t size,
                                      uint32_t min_addr) {
    return (addr >= min_addr) && llapi_range_no_wrap(addr, size);
}

/* True when [x0,y0]-[x1,y1] is a non-empty rectangle inside the logical panel.
 * Same rule as disp_rect_in_panel() in OSLoader/drivers/display/display_up.c. */
static inline bool llapi_disp_rect_ok(uint32_t x0, uint32_t y0, uint32_t x1,
                                      uint32_t y1, uint32_t max_x,
                                      uint32_t max_y) {
    return (x0 <= x1) && (y0 <= y1) && (x1 <= max_x) && (y1 <= max_y);
}

#endif
