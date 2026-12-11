#include <stdio.h>
#include <stdbool.h>

#include "FreeRTOS.h"
#include "task.h"


#include "SysConf.h"

#if FS_TYPE == FS_FATFS
    #include "ff.h"
#else
    #include "filesystem/littlefs/lfs.h"
#endif


//#include "lvgl.h"

#include "debug.h"

#include "SystemFs.h"
#include "SystemUI.h"


#if FS_TYPE == FS_FATFS
    FATFS *fs;
#else
lfs_t lfs;

static char read_buf[2048];
static char write_buf[2048];

int EVM_Flash_Read(const struct lfs_config *c, lfs_block_t block,
            lfs_off_t off, void *buffer, lfs_size_t size)
{
    printf("lfs_read:b:%d,off:%d,size:%d\n",block, off, size);

    //ll_flash_page_read(block, 1, read_buf);
    //memcpy(buffer, &read_buf[off], size);

    ll_flash_page_read(block, 1, buffer);
    return 0;
}

int EVM_Flash_Prog(const struct lfs_config *c, lfs_block_t block,
            lfs_off_t off, const void *buffer, lfs_size_t size)
{
    printf("lfs_prog:b:%d,off:%d,size:%d\n",block, off, size);
    /*
    ll_flash_page_read(block, 1, write_buf);
    memcpy(&write_buf[off], buffer, size);
    ll_flash_page_write(block, 1, write_buf);*/

    ll_flash_page_write(block, 1, (char *)buffer);
    return 0;
}
    
int EVM_Flash_Erase(const struct lfs_config *c, lfs_block_t block)
{
    printf("lfs_erase:b:%d\n",block);
    ll_flash_page_trim(block);
    return 0;
}

int EVM_Flash_Sync(const struct lfs_config *c)
{
    ll_flash_sync();
    return 0;
}


struct lfs_config lfs_cfg = {
    // block device operations
    .read  = EVM_Flash_Read,
    .prog  = EVM_Flash_Prog,
    .erase = EVM_Flash_Erase,
    .sync  = EVM_Flash_Sync,

    // block device configuration
    .read_size = 2048,
    .prog_size = 2048,
    //.block_size = 2048,
    //.block_count = 128,
    .cache_size = 2048,
    .lookahead_size = 64,
    .block_cycles = -1,
};

#endif

 
/* OP-018: one owner for the mounted state.  Before this the UI task mounted
   the volume (UICore.cpp checkFS) while main_thread already called
   crash_log_init(), so a fresh flash booted with a failed mount and a crash log
   system that claimed to be initialized. */
static bool fs_ready = false;

#if FS_TYPE == FS_FATFS
/* Mount (or force-remount) the volume.  Idempotent. */
static FRESULT SystemFSMount(void)
{
    if (fs == NULL) {
        fs = pvPortMalloc(sizeof(FATFS));
        if (fs == NULL) {
            printf("SystemFs: out of memory for the FATFS object\n");
            fs_ready = false;
            return FR_NOT_ENOUGH_CORE;
        }
    }

    FRESULT fres = f_mount(fs, FS_FLASH_PATH, 1);
    fs_ready = (fres == FR_OK);
    printf("f_mount(" FS_FLASH_PATH ") res:%d\n", fres);
    if (!fs_ready) {
        printf("SystemFs: volume is not mounted, formatting is required\n");
    }
    return fres;
}
#endif

void *GetFsObj(void)
{
#if FS_TYPE == FS_FATFS
    return (void *)fs;
#else
    return (void *)&lfs;
#endif
}

void SystemFSInit(void) {
    uint32_t sel;
    int err;

#if FS_TYPE == FS_FATFS
    /* OP-018: mount synchronously, before the UI task exists: every later FS
       user (checkFS, crash_log_init, config_load) then sees one final state. */
    if (fs_ready) {
        return;
    }
    (void)SystemFSMount();
    return;


/*
    fres = f_mount(fs, FS_FLASH_PATH, 1);

    printf("f_mount res:%d\n", fres);
    if (fres != FR_OK) {
        sprintf(textbuf, "Mount Fatfs Failed:-%d, would you like to format the flash?", fres);
        sel = SystemUIMsgBox(NULL, textbuf, "Mount " FS_FLASH_PATH " Failed", SYSTEMUI_MSGBOX_BUTTON_CANCAL | SYSTEMUI_MSGBOX_BUTTON_OK);
        if (sel == 0) {

            lv_obj_t *spinner = lv_spinner_create(lv_scr_act(), 1000, 60);
            lv_obj_set_size(spinner, 50, 50);
            lv_obj_center(spinner);

            BYTE *work = pvPortMalloc(FF_MAX_SS);
            fres = f_mkfs(FS_FLASH_PATH, 0, work, FF_MAX_SS);
            printf("mkfs:%d\n", fres);

            lv_obj_del(spinner);

            vPortFree(work);

            if (fres == FR_OK) {
                SystemUIMsgBox(NULL,"Format " FS_FLASH_PATH " Succeeded.", "Format", 0);
            } else {
                SystemUIMsgBox(NULL,"Format " FS_FLASH_PATH " Failed.", "Format", 0);
            }
        }
        goto mount_flash;
    }

    */


#else

    lfs_cfg.block_size = ll_flash_get_page_size();
    lfs_cfg.block_count = ll_flash_get_pages();

mount_flash:
    
    err = lfs_mount(&lfs, &lfs_cfg);

    if (err) {

        sprintf(textbuf, "Mount LittleFS Failed:-%d, would you like to format the flash?", err);
        sel = SystemUIMsgBox(textbuf, "Mount " FS_FLASH_PATH " Failed", SYSTEMUI_MSGBOX_BUTTON_CANCAL | SYSTEMUI_MSGBOX_BUTTON_OK);
        if (sel == 0) {

            lv_obj_t *spinner = lv_spinner_create(lv_scr_act(), 1000, 60);
            lv_obj_set_size(spinner, 50, 50);
            lv_obj_center(spinner);

            lfs_format(&lfs, &lfs_cfg);
            lfs_mount(&lfs, &lfs_cfg);

            if (err) {
                SystemUIMsgBox("Format " FS_FLASH_PATH " Succeeded.", "Format", 0);
            } else {
                SystemUIMsgBox("Format " FS_FLASH_PATH " Failed.", "Format", 0);
            }
        }
        goto mount_flash;

    }


#endif


}


bool SystemFSIsReady(void)
{
    return fs_ready;
}

int SystemFSFormat(void)
{
#if FS_TYPE == FS_FATFS
    BYTE *work = (BYTE *)pvPortMalloc(FF_MAX_SS);
    if (work == NULL) {
        printf("SystemFs: out of memory for the mkfs work buffer\n");
        return (int)FR_NOT_ENOUGH_CORE;
    }
    FRESULT fres = f_mkfs(FS_FLASH_PATH, 0, work, FF_MAX_SS);
    vPortFree(work);
    printf("f_mkfs(" FS_FLASH_PATH ") res:%d\n", fres);
    if (fres != FR_OK) {
        fs_ready = false;
        return (int)fres;
    }
    /* f_mkfs leaves the volume unmounted: mount it before any user runs. */
    return (int)SystemFSMount();
#else
    int err = lfs_format(&lfs, &lfs_cfg);
    if (err == 0) {
        err = lfs_mount(&lfs, &lfs_cfg);
    }
    fs_ready = (err == 0);
    return err;
#endif
}

void SystemFSDeInit() 
{



}
