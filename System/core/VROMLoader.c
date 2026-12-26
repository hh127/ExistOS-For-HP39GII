#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"

#include "VROMLoader.h"

static VROMMapInfo_t *vmmap_list;

extern bool g_system_in_emulator;

void VROMLoader_Initialize() {
    printf("Running in Emulator:%d\n", g_system_in_emulator);

}

/* OP-042: load the mapped window up front when running inside the emulator so a
   failed read is reported to the caller instead of being silently ignored. */
static int VROMEmulatorPreload(FIL *f, uint32_t inFileStart, uint32_t memAddress, uint32_t mapSize) {
    UINT br = 0;

    if (f_lseek(f, inFileStart) != FR_OK) {
        return -1;
    }
    if (f_read(f, (void *)memAddress, mapSize, &br) != FR_OK) {
        (void)f_lseek(f, 0);
        return -1;
    }
    if (br != mapSize) {
        (void)f_lseek(f, 0);
        return -1;
    }
    (void)f_lseek(f, 0);
    return 0;
}

int VROMLoaderCreateFileMap(FIL *f, uint32_t inFileStart, uint32_t memAddress, uint32_t mapSize) {
    /*
    FRESULT fr;
    FIL *f = pvPortMalloc(sizeof(FIL));
    if(!f)
    {
        return -1;
    }
    fr = f_open(f, filePath, FA_OPEN_EXISTING | FA_READ);

    if(fr)
    {
        vPortFree(f);
        return -1;
    }
    */

    if ((f == NULL) || (mapSize == 0u) ||
        (memAddress > (0xFFFFFFFFu - mapSize)) ||
        (inFileStart > (0xFFFFFFFFu - mapSize))) {
        return -1;
    }

    if (g_system_in_emulator) {
        if (VROMEmulatorPreload(f, inFileStart, memAddress, mapSize) != 0) {
            return -1;
        }
    }

    VROMMapInfo_t *map;
    if (vmmap_list == NULL) {
        vmmap_list = pvPortMalloc(sizeof(VROMMapInfo_t));
        if (!vmmap_list) {
            return -1;
        }
        map = vmmap_list;
    } else {
        map = vmmap_list;
        while (map->next) {
            map = map->next;
        }
        map->next = pvPortMalloc(sizeof(VROMMapInfo_t));
        if (!map->next) {
            return -1;
        }
        map = map->next;
    }

    memset(map, 0, sizeof(VROMMapInfo_t));

    map->map_f = f;
    map->map_file_start = inFileStart;
    map->map_vm_addr = memAddress;
    map->map_size = mapSize;
    map->next = NULL;

    return 0;
}

static VROMMapInfo_t *findMappedMap(uint32_t addr) {
    if (!vmmap_list) {
        return NULL;
    }
    VROMMapInfo_t *map = vmmap_list;

    while (map) {
        if ((addr >= map->map_vm_addr) && (addr < map->map_vm_addr + map->map_size)) {
            return map;
        }
        map = map->next;
    }

    return NULL;
}

int VROMLoaderDeleteMap(uint32_t vaddr) {
    VROMMapInfo_t *map = vmmap_list;
    VROMMapInfo_t *map_prev = NULL;

    /* OP-042: unlink the removed node instead of truncating the list; the old
       code freed a middle node and dropped every map behind it. */
    while (map) {
        if ((vaddr >= map->map_vm_addr) && (vaddr < map->map_vm_addr + map->map_size)) {
            if (map_prev == NULL) {
                vmmap_list = map->next;
            } else {
                map_prev->next = map->next;
            }
            vPortFree(map);
            return 0;
        }
        map_prev = map;
        map = map->next;
    }

    return 0;
}

int VROMIRQLoad(uint32_t vaddr) {
    UINT br = 0;
    uint32_t page = vaddr & ~((uint32_t)MEM_PAGE_SIZE - 1u);
    VROMMapInfo_t *map = findMappedMap(page);

    /* OP-042: fault addresses are not page aligned; load the page containing the
       fault and report I/O failures to the IRQ dispatcher. */
    if (map == NULL) {
        return -1;
    }
    if (f_lseek(map->map_f, page - map->map_vm_addr + map->map_file_start) != FR_OK) {
        return -1;
    }
    if (f_read(map->map_f, (uint8_t *)page, MEM_PAGE_SIZE, &br) != FR_OK) {
        return -1;
    }
    if (br != MEM_PAGE_SIZE) {
        return -1;
    }
    return 0;
}
