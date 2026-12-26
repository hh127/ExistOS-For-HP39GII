

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#include "keyboard.h"
#include "llapi_code.h"
#include "sys_llapi.h"

#include "SysConf.h"

#include "FreeRTOS.h"
#include "task.h"

//#include "ff.h"

#include "debug.h"
#include "crush/CrashLog.h"

#include "SystemFs.h"
#include "SystemUI.h"

#include "VROMLoader.h"

#include "filesystem/fatfs/ff.h"
//#include "mpy_port.h"
void check_emulator_status();

/* OP-024: keyboard IRQ counter incremented in SysIRQ.c (no printf in IRQ). */
extern volatile uint32_t g_key_irq_cnt;

uint32_t OnChipMemorySize = BASIC_RAM_SIZE;
uint32_t SwapMemorySize = 0;
uint32_t TotalAllocatableSize = BASIC_RAM_SIZE;
bool MemorySwapEnable = false;

/* OP-026: the loader reports the ZRAM-backed logical RAM size through
   LL_SWI_MEM_PHY_INFO.  Never let the guest heap believe in more memory than
   the host can actually back. */
static void clampOnChipMemorySize(void) {
    if (OnChipMemorySize > GUEST_RAM_LOGICAL_SIZE) {
        printf("HEAP: loader reported %lu KiB > logical %u KiB, clamped.\n",
               (unsigned long)(OnChipMemorySize / 1024), (unsigned)(GUEST_RAM_LOGICAL_SIZE / 1024));
        OnChipMemorySize = GUEST_RAM_LOGICAL_SIZE;
    }
}

void enableMemSwap(bool enable) {
    MemorySwapEnable = enable;
    ll_mem_swap_enable(enable);
    if (enable) {
        SwapMemorySize = ll_mem_swap_size();
    } else {
        SwapMemorySize = 0;
    }
    TotalAllocatableSize = OnChipMemorySize + SwapMemorySize;
}

volatile unsigned long ulHighFrequencyTimerTicks;

#if OP039_ENABLE
/* OP-039: .sys_stack high-water marks.
 * The 4 KiB .sys_stack region (Script/sys_ld.script:104-108) backs the IRQ
 * handler stack ([SYSTEM_STACK-0x500, SYSTEM_STACK)) and the SWI handler stack
 * ([SYSTEM_STACK-0x1000, SYSTEM_STACK-0x500), see main() below). Boot code uses
 * the region while the scheduler starts, so the first printTaskList() call
 * paints the whole region with 0xA5 with guest IRQs masked; every later scan
 * reports the deepest word overwritten since that moment. */
extern uint32_t SYSTEM_STACK; // in ld script
#define OP039_SYS_STACK_SIZE  0x1000u
#define OP039_SYS_STACK_SPLIT 0x500u
#define OP039_STACK_PATTERN   0xA5A5A5A5u
static uint32_t op039_stack_filled = 0;

static void op039_stack_fill(void) {
    uint32_t top = (uint32_t)&SYSTEM_STACK;
    uint32_t *p;
    if (op039_stack_filled) {
        return;
    }
    ll_enable_irq(false); /* no exception handler may use the region meanwhile */
    for (p = (uint32_t *)(top - OP039_SYS_STACK_SIZE); (uint32_t)p < top; p++) {
        *p = OP039_STACK_PATTERN;
    }
    op039_stack_filled = 1;
    ll_enable_irq(true);
}

static uint32_t op039_stack_used(uint32_t region_lo, uint32_t region_hi) {
    uint32_t *p;
    if (!op039_stack_filled) {
        return 0;
    }
    for (p = (uint32_t *)region_lo; (uint32_t)p < region_hi; p++) {
        if (*p != OP039_STACK_PATTERN) {
            return region_hi - (uint32_t)p;
        }
    }
    return 0;
}
#endif

char pcWriteBuffer[4096];
void printTaskList() {

    size_t getOnChipHeapAllocated();
    size_t getSwapMemHeapAllocated();
    uint32_t getHeapAllocateSize();

    vTaskList((char *)&pcWriteBuffer);
    printf("=============SYSTEM STATUS=================\r\n");
    printf("Task Name         Task Status   Priority   Stack   ID\n");
    printf("%s\n", pcWriteBuffer);
    printf("Task Name                Running Count         CPU %%\n");
    vTaskGetRunTimeStats((char *)&pcWriteBuffer);
    printf("%s\n", pcWriteBuffer);
    printf("Status:  X-Running  R-Ready  B-Block  S-Suspend  D-Delete\n");
    printf("Key IRQ:%lu\n", (unsigned long)g_key_irq_cnt);

    uint32_t free, total;
    float mem_cmpr = ll_mem_comprate();
    uint32_t total_phy_mem = ll_mem_phy_info(&free, &total);
    total_phy_mem /= 1024;
    free /= 1024;
    total /= 1024;

    printf("Allocate MEM:%d/%d KB\n", getHeapAllocateSize() / 1024, TotalAllocatableSize / 1024);
    printf("ZRAM:%d/%d KB\n", total - free, total);
    printf("Compression_rate: %.2f\n", mem_cmpr);
    printf("SRAM Heap Pre-allocated: %d KB\n", getOnChipHeapAllocated() / 1024);
    printf("Swap Heap Pre-allocated: %d KB\n", getSwapMemHeapAllocated() / 1024);
#if OP039_ENABLE
    {
        uint32_t top;
        op039_stack_fill();
        top = (uint32_t)&SYSTEM_STACK;
        printf("SysStk: IRQ:%lu/%u SVC:%lu/%u\n",
               (unsigned long)op039_stack_used(top - OP039_SYS_STACK_SPLIT, top),
               (unsigned)OP039_SYS_STACK_SPLIT,
               (unsigned long)op039_stack_used(top - OP039_SYS_STACK_SIZE, top - OP039_SYS_STACK_SPLIT),
               (unsigned)(OP039_SYS_STACK_SIZE - OP039_SYS_STACK_SPLIT));
    }
#endif
    //    printf("Free memory:   %d Bytes\n", (unsigned int)xPortGetFreeHeapSize());
}

void vTask1(void *par1) {
    /* OP-024: PrintTask keeps full, human-readable output but at 1/3 the rate
       (10 s -> 30 s).  The first dump still happens immediately at boot, which
       is what the EMU-02 "SYSTEM STATUS" marker relies on. */
    while (1) {
        printTaskList();
        vTaskDelay(pdMS_TO_TICKS(30000));
    }
}

void softDelayMs(uint32_t ms) {
    uint32_t cur = ll_get_time_ms();
    while ((ll_get_time_ms() - cur) < ms) {
        ;
    }
}

void delay_ms(uint32_t ms) {
    vTaskDelay(pdMS_TO_TICKS(ms));
}

void vTask2(void *par1) {
    uint32_t ticks = 0;
    while (1) {
        printf("SYS Run Time: %d s\n", ticks);
        ticks++;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void vApplicationIdleHook(void) {
    ll_system_idle();
}

void exp_exec(void *par);
static bool time_lable_refresh = true;

#define EMU_DATA_PORT ((volatile uint8_t *)0x20000000)
extern bool g_system_in_emulator;

void khicasTask(void *_) {

    SystemUISuspend();

    void testcpp();
    testcpp();

    SystemUIResume();

    vTaskDelete(NULL);
}

void StartKhiCAS() {
    xTaskCreate(khicasTask, "KhiCAS", KhiCAS_STACK_SIZE, NULL, configMAX_PRIORITIES - 3, (NULL));
}

void main_thread() {

    // printf("R13:%08x\n", get_stack());

    void SystemUIInit();

    /* OP-018: mount before the UI task exists so the whole boot sees one
       filesystem state; SystemUIInit() creates the UI task, which then only
       reports/repairs a failed mount in checkFS(). */
    SystemFSInit();
    SystemUIInit();
    
    /* OP-018: crash_log_init() moved to the UI task (checkFS, after the mount
       state is final); calling it here raced the mount and permanently
       disabled crash logging on a fresh flash. */

    // StartKhiCAS();

    for (;;) {

        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

uint32_t __attribute__((naked)) getCurStackAdr() {
    __asm volatile("mov r0,r13");
    __asm volatile("mov pc,lr");
}
extern uint32_t SYSTEM_STACK; // in ld script
void main() {
    void IRQ_ISR();
    void SWI_ISR();
    ll_set_irq_stack((uint32_t)&SYSTEM_STACK);
    ll_set_irq_vector(((uint32_t)IRQ_ISR) + 4);
    ll_set_svc_stack(((uint32_t)&SYSTEM_STACK) - 0x500);
    ll_set_svc_vector(((uint32_t)SWI_ISR) + 4);
    ll_enable_irq(false);

    ll_cpu_slowdown_enable(false);

    uint32_t memsz, phy_total, phy_free;
    memsz = ll_mem_phy_info(&phy_free, &phy_total);
    if (memsz > OnChipMemorySize) {
        OnChipMemorySize = memsz;
    }
    clampOnChipMemorySize();

    VROMLoader_Initialize();

    printf("System Booting...\n");

    printf("SP:%08x\n", getCurStackAdr());

    uint32_t free, total, total_comp;
    total_comp = ll_mem_phy_info(&free, &total);
    if (total_comp > OnChipMemorySize) {
        OnChipMemorySize = total_comp;
    }
    clampOnChipMemorySize();
    SwapMemorySize = ll_mem_swap_size();
    TotalAllocatableSize = OnChipMemorySize + SwapMemorySize;

    xTaskCreate(vTask1, "PrintTask", 400, NULL, configMAX_PRIORITIES - 1, NULL);
    xTaskCreate(main_thread, "System", 400, NULL, configMAX_PRIORITIES - 3, NULL);

    vTaskStartScheduler();

    for (;;) {
        void symtab_def();
        symtab_def();
    }
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName) {
    STACK_OVERFLOW("SYS StackOverflowHook:%s\n", pcTaskName);
}

void vAssertCalled(char *file, int line) {
    ASSERT_FAIL("SYS ASSERTION FAILED AT %s:%d\n", file, line);
}

void vApplicationGetTimerTaskMemory(StaticTask_t **ppxTimerTaskTCBBuffer,
                                    StackType_t **ppxTimerTaskStackBuffer,
                                    uint32_t *pulTimerTaskStackSize) {
    *ppxTimerTaskTCBBuffer = (StaticTask_t *)pvPortMalloc(sizeof(StaticTask_t));
    *ppxTimerTaskStackBuffer = (StackType_t *)pvPortMalloc(configMINIMAL_STACK_SIZE * 4);
    *pulTimerTaskStackSize = configMINIMAL_STACK_SIZE;
}

void vApplicationMallocFailedHook() {

    void UI_OOM();
    UI_OOM();
    OUT_OF_MEMORY("SYS ASSERT: Out of Memory.\n");
}

void check_emulator_status() {

    if (g_system_in_emulator) {
        if (EMU_DATA_PORT[0]) {
            FIL savef;
            FRESULT fr;
            UINT br;
            char *fname = (char *)&EMU_DATA_PORT[10];
            uint32_t fsz = ((uint32_t *)(&EMU_DATA_PORT[4]))[0];
            printf("File send command detected.\n");
            printf("Receive file:%s\n", fname);
            printf("file size:%d\n", fsz);

            fname--;
            *fname = '/';
            fr = f_open(&savef, fname, FA_CREATE_ALWAYS | FA_WRITE);
            if (fr) {
                printf("Failed to create file:%s\n", fname);
            } else {
                f_write(&savef, (const void *)&EMU_DATA_PORT[200], fsz, &br);
                printf("File wrote to:%s, wsz:%d\n", fname, br);
                f_close(&savef);

                char *testname = fname + 1;
                while (*testname) {
                    if (
                        (testname[0] == '.') &&
                        (testname[1] == 'e') &&
                        (testname[2] == 'x') &&
                        (testname[3] == 'p') &&
                        (testname[4] == 0)) {
                        // xTaskCreate(exp_exec, fname + 1, configMINIMAL_STACK_SIZE, fname, configMAX_PRIORITIES - 3, NULL);
                    }
                    testname++;
                }
            }

            EMU_DATA_PORT[0] = 0;
        }
    }
}
