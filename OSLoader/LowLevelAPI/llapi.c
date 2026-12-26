
#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "timers.h"
#include <stdio.h>
#include <string.h>

#include "board_up.h"
#include "display_up.h"
#include "keyboard_up.h"

#include "llapi.h"
#include "llapi_code.h"
#include "llapi_validate.h"

#include "../debug.h"

#include "FTL_up.h"
#include "mmu.h"
#include "vmMgr.h"

#include "tusb.h"

QueueHandle_t LLAPI_Queue;
QueueHandle_t LLIRQ_Queue;
QueueHandle_t LLAPI_KBDQueue;

extern uint32_t g_CDC_TransTo;
extern uint32_t g_latest_key_status;

uint32_t vm_irq_stack_address, vm_svc_stack_address;
uint32_t vm_irq_vector_address, vm_svc_vector_address;

bool vm_enable_irq = false;
bool vm_in_exception = false;
bool vm_key_input_enable = false;
bool vm_serial_enable = false;
volatile uint32_t g_pagefault_pending = 0;  /* P2-5: queued faults; 0 means the VM is free */


TimerHandle_t vm_timer = NULL;
TaskHandle_t vm_sys;

volatile uint32_t vm_saved_context[17 * 5]; //{CPSR, R0-R15}
volatile uint32_t context_ptr = 0;

volatile bool isSaved = false;

volatile uint32_t curExp = 0;

static void vm_load_context(uint32_t *from, bool add_pc_4) {
    if(!isSaved){
        if((from >= vm_saved_context) && (from <= &vm_saved_context[17*5 - 1]))
        {
            INFO("Context has been Loaded!\n");
        }
    }
    isSaved = false;

    uint32_t *pRegFram = (uint32_t *)((volatile uint32_t *)vm_sys)[1];
    pRegFram -= 17;
    // memcpy(&pRegFram[1], from, 16 * 4);
    // pRegFram[0] = from[16];
    memcpy(pRegFram, from, 17 * 4);
    pRegFram[0] &= ~(0x1F);
    pRegFram[0] |= 0x10;
    if (add_pc_4) {
        pRegFram[2 + 15] += 4;
    }
}

void vm_save_context() {/*
    if(isSaved){
        INFO("Context has been saved!\n");
    }*/

    if (context_ptr + 17 > sizeof(vm_saved_context) / sizeof(uint32_t)) {
        INFO("vm_save_context: overflow, depth=%lu\n", (unsigned long)(context_ptr / 17));
        return;
    }

    isSaved = true;

    uint32_t *pRegFram = (uint32_t *)((volatile uint32_t *)vm_sys)[1];
    pRegFram -= 17;
    // memcpy(vm_saved_context, &pRegFram[1], 16 * 4);
    // vm_saved_context[16] = pRegFram[0];


    memcpy((uint32_t *)(&vm_saved_context[context_ptr]), pRegFram, 17 * 4);
    context_ptr += 17;
}

static void get_saved_context(uint32_t *to_addr)
{
    if(context_ptr < 17)
    {
        INFO("No saved context!\n");
        return;
    }
    context_ptr -= 17;
    memcpy(to_addr, (void *)&vm_saved_context[context_ptr], 17 * 4);
}

void vm_jump_irq() 
{
    if(vm_in_exception && (curExp == 1))
    {
        INFO("Reenter IRQ Exception!\n");
        //return;
    }
    curExp = 1;
    vm_in_exception = true;
    uint32_t *pRegFram = (uint32_t *)((volatile uint32_t *)vm_sys)[1];
    pRegFram -= 16;
    pRegFram[-1] = 0x10;
    pRegFram[15] = vm_irq_vector_address;
    pRegFram[13] = vm_irq_stack_address;
}

static void vm_jump_svc() {/*
    if(vm_in_exception  && (curExp == 2))
    {
        INFO("Reenter SVC Exception!\n");
    }*/
    curExp = 2;
    vm_in_exception = true;
    uint32_t *pRegFram = (uint32_t *)((volatile uint32_t *)vm_sys)[1];
    pRegFram -= 16;
    pRegFram[-1] = 0x10;
    pRegFram[15] = vm_svc_vector_address;
    pRegFram[13] = vm_svc_stack_address;
}

void vm_set_irq_num(uint32_t IRQNum, uint32_t r1, uint32_t r2, uint32_t r3) 
{
    uint32_t *pRegFram = (uint32_t *)((uint32_t *)vm_sys)[1];
    pRegFram -= 16;
    pRegFram[0] = IRQNum;
    pRegFram[1] = r1;
    pRegFram[2] = r2;
    pRegFram[3] = r3;
}

#if OP039_ENABLE
/* OP-039: interrupt forwarding observability (tick generation/skips, LLIRQ peak). */
volatile uint32_t g_tick_gen_cnt = 0;
volatile uint32_t g_tick_skip_cnt = 0;
volatile uint32_t g_llirq_overflow_cnt = 0;
volatile uint32_t g_llirq_max_depth = 0;
volatile uint32_t g_llirq_reset_drop = 0;
#endif

#if OP034_ENABLE
/* OP-034: lost-tick compensation.
   A tick the guest cannot take right now - interrupts disabled inside a guest critical
   section, or the 32-deep LLIRQ queue already full - used to be dropped, so guest time
   fell behind real time after every such burst. Owe the tick instead and let LLIRQ_task()
   replay it once the queue is idle and the guest accepts interrupts again. The cap bounds
   the catch-up burst (64 ticks = 640 ms of guest time) so an overloaded guest cannot
   livelock replaying ticks. */
#define OP034_TICK_PENDING_MAX 64
volatile uint32_t g_tick_pending_cnt = 0;
volatile uint32_t g_tick_replay_cnt = 0;
volatile uint32_t g_tick_lost_cnt = 0;

static void llapi_tick_owe(void) {
    if (g_tick_pending_cnt < OP034_TICK_PENDING_MAX) {
        g_tick_pending_cnt++;
    } else {
        g_tick_lost_cnt++;
    }
}
#endif

void tickTimer(TimerHandle_t xTimer) {

    LLIRQ_Info_t curIRQ;
    // if ((eTaskStateGet(vm_sys) == eReady))
    {
#if OP039_ENABLE
        g_tick_gen_cnt++;
#endif
        if (vm_enable_irq) {
            curIRQ.IRQNum = LL_IRQ_TIMER;
            // OP-023: never block the timer daemon on a full LLIRQ queue. A full queue
            // already means at least 32 pending IRQs; another periodic tick adds no value,
            // so drop it. Blocking here parks Tmr Svc and every software timer with it.
            if (xQueueSend(LLIRQ_Queue, &curIRQ, 0) != pdTRUE) {
#if OP039_ENABLE
                g_llirq_overflow_cnt++;
#endif
#if OP034_ENABLE
                /* OP-034: the guest cannot take this tick now; owe it instead of losing it. */
                llapi_tick_owe();
#endif
            }
        }
#if OP039_ENABLE
        else {
            g_tick_skip_cnt++;
        }
#endif
#if OP034_ENABLE
        if (!vm_enable_irq) {
            /* OP-034: the guest had interrupts disabled (critical section); owe this tick
               so it is replayed once the guest lets interrupts back in. */
            llapi_tick_owe();
        }
#endif
    }
}
/*
void LLIO_ScanTask(void *pvParameters) {
    uint32_t val;
    LLIRQ_Info_t curIRQ;
    key_register_notify(xTaskGetCurrentTaskHandle());
    for (;;) {
        if (xTaskNotifyWait(0, 0xFFFFFFFF, (uint32_t *)&val, portMAX_DELAY) == pdTRUE) {
            // INFO("VAL:%08x\n", val);
            // g_latest_key_status = val;

            if (vm_key_input_enable && vm_enable_irq) {

                curIRQ.IRQNum = LL_IRQ_KEYBOARD;
                curIRQ.r1 = val & 0xFFFF;
                curIRQ.r2 = val >> 16;
                xQueueSendToFront(LLIRQ_Queue, &curIRQ, portMAX_DELAY);
            }
        }
    }
}
*/
void LLIO_NotifySerialRxAvailable() {
    LLIRQ_Info_t curIRQ;
    if (vm_serial_enable && vm_enable_irq) {
        curIRQ.IRQNum = LL_IRQ_SERIAL;
        curIRQ.r1 = 1;
        xQueueSend(LLIRQ_Queue, &curIRQ, portMAX_DELAY);
    }
}

void LLIO_NotifySerialTxAvailable() {
    LLIRQ_Info_t curIRQ;
    if (vm_serial_enable && vm_enable_irq) {
        curIRQ.IRQNum = LL_IRQ_SERIAL;
        curIRQ.r1 = 2;
        xQueueSend(LLIRQ_Queue, &curIRQ, portMAX_DELAY);
    }
}

void LL_CheckIRQAndTrap() {
    if ((vm_enable_irq == false) || vm_in_exception) {
        return;
    }
    LLIRQ_Info_t curIRQ;
    if (xQueueReceive(LLIRQ_Queue, &curIRQ, 0) != 0) {


        vm_in_exception = true;
        vm_save_context();
        vm_jump_irq();
        vm_set_irq_num(curIRQ.IRQNum, curIRQ.r1, curIRQ.r2, curIRQ.r3);


    }
}

void LLIRQ_task(void *pvParameters) {

    LLIRQ_Info_t curIRQ;
    //vTaskDelay(pdMS_TO_TICKS(100));
    for (;;) {
#if OP034_ENABLE
        BaseType_t from_pending = pdFALSE;
        if (g_tick_pending_cnt != 0) {
            /* OP-034: keep real IRQs first; replay an owed tick only when the queue is idle. */
            if (xQueueReceive(LLIRQ_Queue, &curIRQ, 0) != pdTRUE) {
                curIRQ.IRQNum = LL_IRQ_TIMER;
                curIRQ.r1 = 0;
                curIRQ.r2 = 0;
                curIRQ.r3 = 0;
                from_pending = pdTRUE;
            }
        } else
#endif
        {
            if (xQueueReceive(LLIRQ_Queue, &curIRQ, portMAX_DELAY) != pdTRUE) {
                continue;
            }
        }
#if OP039_ENABLE
#if OP034_ENABLE
        if (!from_pending)
#endif
        {
            /* P3-8: sample depth including the entry just dequeued. */
            UBaseType_t qdepth = uxQueueMessagesWaiting(LLIRQ_Queue) + 1;
            if (qdepth > g_llirq_max_depth) {
                g_llirq_max_depth = qdepth;
            }
        }
#endif
            //vTaskSuspendAll();
            /*
            vTaskEnterCritical();
            if((vm_enable_irq == false) ||
                vm_in_exception )
            {
                vTaskExitCritical();
                //xTaskResumeAll();
                continue;
            }*/
            
            /*
            while (
                (vm_enable_irq == false) ||
                vm_in_exception ||
                (eTaskStateGet(vm_sys) != eReady)) {
                
                vTaskDelay(10);
            }*/

            do{
                vTaskDelay(2);
            }while(
                (g_pagefault_pending != 0) ||
                (vm_enable_irq == false) ||
                vm_in_exception /*||
                (eTaskStateGet(vm_sys) != eReady)*/
            );

            

            //vm_in_exception = true;

            //vTaskSuspendAll();
            vTaskEnterCritical();
            
            vm_save_context();
            vm_jump_irq();
            vm_set_irq_num(curIRQ.IRQNum, curIRQ.r1, curIRQ.r2, curIRQ.r3);

            vTaskExitCritical();
            //xTaskResumeAll();
#if OP034_ENABLE
            if (from_pending) {
                g_tick_pending_cnt--;
                g_tick_replay_cnt++;
            }
#endif
    }
}

bool LLIRQ_enable(bool enable) {
    bool ret = vm_enable_irq;
    vm_enable_irq = enable;
    return ret;
}

#if OP034_ENABLE
/* OP-034: fast path for the guest's ll_enable_irq() SWI.
   Entering/leaving a guest critical section toggles this single flag through a SWI; the
   slow path queued it to LLAPI Svc, which suspends and resumes the guest task (and forces
   a scheduler pass) for one store. This runs from the SWI exception with host interrupts
   masked, so it is atomic with respect to tickTimer()/LLIRQ_task(), and the guest cannot
   resume before the store retires - the same ordering the slow path provided. The slow
   LL_SWI_ENABLE_IRQ case in LLAPI_Task() is kept as a fallback. */
void LLAPI_SetVMIRQEnable(uint32_t enable) {
    vm_enable_irq = (enable != 0);
}
#endif

void LLIRQ_ClearIRQs() {
    if (LLIRQ_Queue) {
#if OP039_ENABLE
        g_llirq_reset_drop += (uint32_t)uxQueueMessagesWaiting(LLIRQ_Queue);
#endif
#if OP034_ENABLE
        /* OP-034: a reset guest must not receive ticks owed to the previous context. */
#if OP039_ENABLE
        g_llirq_reset_drop += g_tick_pending_cnt;
#endif
        g_tick_pending_cnt = 0;
#endif
        xQueueReset(LLIRQ_Queue);
    }
}

void LLAPI_ClearAPIs() {
    if (LLAPI_Queue) {
        xQueueReset(LLAPI_Queue);
    }
}

void LLAPI_init(TaskHandle_t upSys) {
    vm_sys = upSys;
    LLAPI_Queue = xQueueCreate(8, sizeof(LLAPI_CallInfo_t));
    LLIRQ_Queue = xQueueCreate(32, sizeof(LLIRQ_Info_t));
    vm_timer = xTimerCreate("Tick Timer", pdMS_TO_TICKS(10), pdTRUE, NULL, tickTimer);
}

static uint32_t data_page_buffer[2048 / sizeof(uint32_t)];

bool g_llapi_fin = true;

/* OP-005a: slow-SWI queue observability (ISR only increments drops; task samples depth). */
volatile uint32_t g_llapi_drop_cnt = 0;
volatile uint32_t g_llapi_queue_max = 0;


void __attribute__((target("thumb"))) LLAPI_Task_thumb_entry() {
    LLAPI_CallInfo_t currentCall;
    for (;;) {
        while (xQueueReceive(LLAPI_Queue, &currentCall, portMAX_DELAY) == pdTRUE) {
            g_llapi_fin = false;
            /* OP-005a: sample remaining queue depth at dequeue time.
               P3-1: the dequeued entry still counts towards this burst's high water. */
            UBaseType_t queue_used = uxQueueMessagesWaiting(LLAPI_Queue) + 1;
            if (queue_used > g_llapi_queue_max) {
                g_llapi_queue_max = queue_used;
            }
            vTaskSuspend(currentCall.task);
            switch (currentCall.SWINum) {
            case LL_SWI_SET_IRQ_STACK:
                vm_irq_stack_address = currentCall.para0;
                LLAPI_INFO("SET vm_irq_stack_address:%08x\n", vm_irq_stack_address);
                break;
            case LL_SWI_SET_IRQ_VECTOR:
                vm_irq_vector_address = currentCall.para0;
                LLAPI_INFO("SET vm_irq_vector_address:%08x\n", vm_irq_vector_address);
                break;
            case LL_SWI_SET_SVC_STACK:
                vm_svc_stack_address = currentCall.para0;
                LLAPI_INFO("SET vm_svc_stack_address:%08x\n", vm_svc_stack_address);
                break;
            case LL_SWI_SET_SVC_VECTOR:
                vm_svc_vector_address = currentCall.para0 + 4;
                LLAPI_INFO("SET vm_svc_vector_address:%08x\n", vm_svc_vector_address);
                break;

            case LL_SWI_ENABLE_TIMER: {
                uint32_t enable = currentCall.para0;
                uint32_t period_ms = currentCall.para1;
                if (enable) {
                    xTimerChangePeriod(vm_timer, pdMS_TO_TICKS(period_ms), 0);
                    xTimerStart(vm_timer, 1);
                } else {
                    xTimerStop(vm_timer, 0);
                }
                LLAPI_INFO("Set Timer:%d,%d ms\n", enable, period_ms);
                break;
            }
            case LL_SWI_ENABLE_IRQ:
                vm_enable_irq = currentCall.para0;
                LLAPI_INFO("enable IRQ:%d\n", vm_enable_irq);
                break;

            case LL_SWI_GET_CONTEXT: {
                uint32_t *to_addr = (uint32_t *)currentCall.para0;

                /* OP-014 follow-up (awardat 22af6dab): the 17-word frame written to
                   guest memory must fit a mapped, writable, aligned guest buffer. */
                if ((!llapi_guest_words_ok(currentCall.para0, 17u, MEMORY_SIZE)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0, PERM_W)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0 + 17u * 4u - 1u, PERM_W))) {
                    LLAPI_INFO("GET_CONTEXT rejected:%08x\n", currentCall.para0);
                    break;
                }

                get_saved_context(to_addr);
                LLAPI_INFO("GET_CONTEXT:%08x\n", to_addr);
                break;
            }

            case LL_SWI_RESTORE_CONTEXT: {
                uint32_t *from_addr = (uint32_t *)currentCall.para0;

                /*
                                uint32_t moved[17];
                                moved[0] = from_addr[17];
                                memcpy(&moved[1], &from_addr[0], 16 * 4);
                                vm_load_context(moved);
                */
                /* OP-014 follow-up (awardat 22af6dab): validate the whole 17-word
                   frame, not just its first word. */
                if ((!llapi_guest_words_ok(currentCall.para0, 17u, MEMORY_SIZE)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0, PERM_R)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0 + 17u * 4u - 1u, PERM_R))) {
                    LLAPI_INFO("RESTORE_CONTEXT rejected:%08x\n", currentCall.para0);
                    break;
                }

                vm_load_context(from_addr, false);
                vm_enable_irq = currentCall.para1;
                vm_in_exception = false;
                curExp = 0;
                LLAPI_INFO("RESTORE_CONTEXT:%08x\n", from_addr);
                break;
            }

            case LL_SWI_SET_CONTEXT: {
                /* OP-014: the guest supplies the 17-word register frame that the loader
                   copies into the loader-side context; reject NULL, loader-RAM and
                   unmapped/misaligned sources instead of loading them. */
                if ((!llapi_guest_words_ok(currentCall.para0, 17u, MEMORY_SIZE)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0, PERM_R)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0 + 17u * 4u - 1u, PERM_R))) {
                    LLAPI_INFO("SET_CONTEXT rejected:%08x\n", currentCall.para0);
                    break;
                }
                uint32_t *from_addr = (uint32_t *)currentCall.para0;
                /*
                                uint32_t moved[17];
                                moved[0] = from_addr[17];
                                memcpy(&moved[1], &from_addr[0], 16 * 4);
                                vm_load_context(moved);
                */


                vm_load_context(from_addr, false);
                vm_enable_irq = currentCall.para1;
                LLAPI_INFO("SET_CONTEXT:%08x\n", from_addr);
                break;
            }

            case LL_SWI_WRITE_STRING1: {
                if (vmMgr_checkAddressValid(currentCall.para0, PERM_R)) {
                    char *s = (char *)currentCall.para0;
                    int len = 400;
                    while (len-- && *s) {
                        if ((g_CDC_TransTo == CDC_PATH_SYS)) {
                            tud_cdc_write_char(*s);
                        }
                        putchar(*s++);
                    }
                    if ((g_CDC_TransTo == CDC_PATH_SYS))
                        tud_cdc_write_flush();
                }
                break;
            }

            case LL_SWI_WRITE_STRING2: {
                if (vmMgr_checkAddressValid(currentCall.para0, PERM_R) && vmMgr_checkAddressValid(currentCall.para0 + currentCall.para1, PERM_R)) {
                    char *s = (char *)currentCall.para0;
                    int len = currentCall.para1;
                    while (len--) {
                        if ((g_CDC_TransTo == CDC_PATH_SYS)) {
                            tud_cdc_write_char(*s);
                        }
                        putchar(*s++);
                    }
                    if ((g_CDC_TransTo == CDC_PATH_SYS))
                        tud_cdc_write_flush();
                }
                break;
            }

            case LL_SWI_PUT_CH: {
                putchar(currentCall.para0);
                if ((g_CDC_TransTo == CDC_PATH_SYS)) {
                    tud_cdc_write_char(currentCall.para0);
                    tud_cdc_write_flush();
                }
                break;
            }

            case LL_SWI_SERIAL_RX_COUNT: {
                *currentCall.pRet = tud_cdc_available();
                INFO("get cnt:%ld\n", *currentCall.pRet);
            } break;

            case LL_SWI_SERIAL_GETCH: {
                *currentCall.pRet = tud_cdc_read_char();
            } break;

            case LL_SWI_SET_KEY_REPORT: {
                vm_key_input_enable = currentCall.para0;
            } break;

            case LL_SWI_SET_SERIALPORT: {
                vm_serial_enable = currentCall.para0;
            } break;

            case LL_SWI_DISPLAY_SET_INDICATION:
            {
                DisplaySetIndicate(currentCall.para0, currentCall.para1);
            }
            break;

            case LL_SWI_DISPLAY_FLUSH:

            {
                /*
                if (currentCall.para0 % 4 != 0) {
                    break;
                }*/

                if ((!vmMgr_checkAddressValid(currentCall.para0, PERM_R)) || (!vmMgr_checkAddressValid(currentCall.sp, PERM_R))) {
                    break;
                }
                

                uint8_t *vrambuf = (uint8_t *)currentCall.para0;
                uint16_t x0 = currentCall.para1;
                uint16_t y0 = currentCall.para2;
                uint16_t x1 = currentCall.para3;
                uint16_t y1 = ((uint32_t *)currentCall.sp)[0] - 0;

                /* OP-014: reject rectangles outside the logical panel and guest buffers
                   that do not cover the rectangle before the driver or the flush
                   accounting sees them. */
                if (!llapi_disp_rect_ok(x0, y0, x1, y1, DISP_PANEL_MAX_X, DISP_PANEL_MAX_Y)) {
                    LLAPI_INFO("DISPLAY_FLUSH rejected rect:%u,%u-%u,%u\n", (uint32_t)x0, (uint32_t)y0, (uint32_t)x1, (uint32_t)y1);
                    break;
                }
                uint32_t need = ((uint32_t)x1 - x0 + 1u) * ((uint32_t)y1 - y0 + 1u);
                if ((!llapi_guest_buf_ok(currentCall.para0, need, MEMORY_SIZE)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0 + need - 1u, PERM_R))) {
                    LLAPI_INFO("DISPLAY_FLUSH rejected buf:%08x/%u\n", currentCall.para0, need);
                    break;
                }
/*
                if((y0 >= 127) || (y1 >= 127)
                || (x0 >= 256) || (x1 >= 256)
                ){
                    //break;
                }
                */

                long bufSize = (long)need;
                if ((bufSize <= 0) || (bufSize > 33 * 1024)) {
                    break;
                }

                /* OP-032: single counting point for guest display bandwidth. */
                g_flush_swi_cnt++;
                g_flush_bytes += (uint32_t)bufSize;
                if ((uint32_t)bufSize > g_flush_rect_max) {
                    g_flush_rect_max = (uint32_t)bufSize;
                }
                
                //portDispFlushAreaBuf(x0, y0, x1, y1, (uint8_t *)vrambuf);
                /* OP-009: synchronous flush keeps the guest buffer valid until copied. */
                DisplayFlushArea(x0, y0, x1, y1, (uint8_t *)vrambuf, true);

            } break;

            case LL_SWI_DISPLAY_BEGIN_SUSPEND: {
                /* OP-009h(R4): report the barrier result so the caller can abort
                 * the suspend instead of freeing a buffer that is still queued. */
                bool suspend_ok = DisplayBeginSuspend(500);
                if (!suspend_ok) {
                    INFO("Display suspend barrier timeout.\n");
                }
                *currentCall.pRet = suspend_ok ? 1u : 0u;
            } break;

            case LL_SWI_DISPLAY_END_SUSPEND: {
                DisplayEndSuspend();
            } break;

            case LL_SWI_CLKCTL_GET_DIV: {
                if ((!vmMgr_checkAddressValid(currentCall.para0, PERM_W)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0 + 4, PERM_R)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0 + 8, PERM_R))) {
                    break;
                }
                portGetCoreFreqDIV(
                    (uint32_t *)(currentCall.para0),
                    (uint32_t *)(currentCall.para0 + 4),
                    (uint32_t *)(currentCall.para0 + 8));

            } break;

            case LL_SWI_CLKCTL_SET_DIV: {
                uint32_t CPU_DIV = currentCall.para0;
                uint32_t CPU_FRAC = currentCall.para1;
                uint32_t HCLK_DIV = currentCall.para2;
                /* OP-021: DIV_CPU is a 10-bit field and HBUS.DIV is a 5-bit field;
                 * larger values wrap inside the mask (1024 -> 0, 33 -> 1), so
                 * reject them here too. The driver repeats the range check. */
                if ((CPU_DIV == 0) || (CPU_DIV > 1023)) {
                    break;
                }
                if ((CPU_FRAC < 18) || (CPU_FRAC > 35)) {
                    break;
                }
                if ((HCLK_DIV == 0) || (HCLK_DIV > 31)) {
                    break;
                }
                setHCLKDivider(HCLK_DIV);
                setCPUDivider(CPU_DIV);
                setCPUFracDivider(CPU_FRAC);

            } break;

            case LL_SWI_FLASH_PAGE_READ: { // start page, pages, buf
                int ret = 0;
                uint32_t spage = currentCall.para0;
                uint32_t pages = currentCall.para1;
                uint32_t *buffer = (uint32_t *)currentCall.para2;
                /* OP-012: 只允许访问 FTL 数据区 [FLASH_FTL_DATA_SECTOR, FTL capacity)；
                 * spage/pages 越界或回绕时直接返回 -1，不把保留区（swap/系统图）当 FS 页读。 */
                int limit = FTL_GetSectorCount() - FLASH_FTL_DATA_SECTOR;
                if ((limit <= 0) || (spage >= (uint32_t)limit) || (pages > (uint32_t)limit - spage)) {
                    *currentCall.pRet = -1;
                    break;
                }
                /* OP-014 follow-up (awardat b86ac66): this SWI writes the guest
                   buffer, so require write permission (was PERM_R). */
                if ((!vmMgr_checkAddressValid(currentCall.para2, PERM_W)) ||
                    (!vmMgr_checkAddressValid(currentCall.para2 + (currentCall.para1 + 1) * 2048 - 1, PERM_W))) {
                    break;
                }
                LLAPI_INFO("VM Read:%d, pages:%d, buf:%08x\n", currentCall.para0, currentCall.para1, currentCall.para2);
                while (pages) {
                    ret = FTL_ReadSector(FLASH_FTL_DATA_SECTOR + spage, 1, (uint8_t *)data_page_buffer);
                    memcpy(buffer, data_page_buffer, 2048);
                    buffer += (2048 / sizeof(uint32_t));
                    spage++;
                    pages--;
                    if (ret) {
                        INFO("LL_SWI_FLASH_PAGE_READ FAIL:%d\n", ret);
                        *currentCall.pRet = ret;
                        break;
                    }
                }
                *currentCall.pRet = ret;
            } break;

            case LL_SWI_FLASH_PAGE_WRITE: { // start page, pages, buf
                int ret = 0;
                uint32_t spage = currentCall.para0;
                uint32_t pages = currentCall.para1;
                uint32_t *buffer = (uint32_t *)currentCall.para2;
                /* OP-012: 写路径同样限制在 FTL 数据区，防止 spage 回绕写入 swap/系统图保留扇区。 */
                int limit = FTL_GetSectorCount() - FLASH_FTL_DATA_SECTOR;
                if ((limit <= 0) || (spage >= (uint32_t)limit) || (pages > (uint32_t)limit - spage)) {
                    *currentCall.pRet = -1;
                    break;
                }
                if ((!vmMgr_checkAddressValid(currentCall.para2, PERM_R)) ||
                    (!vmMgr_checkAddressValid(currentCall.para2 + (currentCall.para1 + 1) * 2048 - 1, PERM_R))) {
                    break;
                }
                LLAPI_INFO("VM Write:%d, pages:%d, buf:%08x\n", currentCall.para0, currentCall.para1, currentCall.para2);
                while (pages) {
                    memcpy(data_page_buffer, buffer, 2048);
                    ret = FTL_WriteSector(FLASH_FTL_DATA_SECTOR + spage, 1, (uint8_t *)data_page_buffer);
                    buffer += (2048 / sizeof(uint32_t));
                    spage++;
                    pages--;
                    if (ret) {
                        INFO("LL_SWI_FLASH_PAGE_WRITE FAIL:%d\n", ret);
                        *currentCall.pRet = ret;
                        break;
                    }
                }
                *currentCall.pRet = ret;
            } break;

            case LL_SWI_FLASH_PAGE_TRIM: {
                /* OP-012: para0 为数据区页号，未校验时超大值会回绕到保留区
                 * （如 para0=0xFFFFF000 -> 扇区 0，trim 掉 swap/系统图保留扇区）。 */
                int limit = FTL_GetSectorCount() - FLASH_FTL_DATA_SECTOR;
                if ((limit > 0) && (currentCall.para0 < (uint32_t)limit)) {
                    /* OP-035: surface the FTL trim result to the guest instead of dropping it. */
                    int ret = FTL_TrimSector(FLASH_FTL_DATA_SECTOR + currentCall.para0);
                    *currentCall.pRet = ret;
                    if (ret) {
                        INFO("LL_SWI_FLASH_PAGE_TRIM FAIL:%d\n", ret);
                    }
                } else {
                    *currentCall.pRet = (uint32_t)-1;
                }
            } break;

            case LL_SWI_FLASH_PAGE_NUM: {
                /* OP-012: 容量小于保留区时返回 0，不把负差值透给 guest。 */
                int limit = FTL_GetSectorCount() - FLASH_FTL_DATA_SECTOR;
                *currentCall.pRet = (limit > 0) ? limit : 0;
            } break;

            case LL_SWI_FLASH_PAGE_SIZE_B: {
                *currentCall.pRet = FTL_GetSectorSize();
            } break;

            case LL_SWI_FLASH_SYNC: {
                /* OP-035: report the FTL sync result to the guest. */
                int ret = FTL_Sync();
                *currentCall.pRet = ret;
                if (ret) {
                    INFO("LL_SWI_FLASH_SYNC FAIL:%d\n", ret);
                }
            } break;

            case LL_SWI_CHARGE_ENABLE: 
            {
                portChargeEnable(currentCall.para0);
            }break;

            case LL_SWI_SLOW_DOWN_ENABLE:
            {
                slowDownEnable(currentCall.para0);
            }break;

            case LL_SWI_PWR_SPEED:
            {
                *currentCall.pRet = portGetPWRSpeed();
            }break;

            case LL_SWI_SLOW_DOWN_MINFRAC:
            {
                setSlowDownMinCpuFrac(currentCall.para0);
            }break;

            case LL_SWI_PWR_POWEROFF:
            {
                
                portBoardPowerOff();
            }break;

            case LL_SWI_PWR_RESET:
            case LL_SWI_PWR_HIBERNATE:
                /* OP-042: reserved SWI numbers without a host implementation. Handle
                   them here so the call does not fall into default and bounce an
                   SVC back to the guest. */
                LLAPI_INFO("PWR RESET/HIBERNATE ignored (unimplemented).\n");
                break;

            case LL_SWI_MEM_PHY_INFO:
            {
                //#include "cdmp.h"

                /* OP-014: both out-parameters are guest words written by the loader;
                   reject NULL/loader-RAM/read-only/misaligned targets so this SWI
                   cannot be used as an arbitrary write. */
                if ((!llapi_guest_words_ok(currentCall.para0, 1u, MEMORY_SIZE)) ||
                    (!llapi_guest_words_ok(currentCall.para1, 1u, MEMORY_SIZE)) ||
                    (!vmMgr_checkAddressValid(currentCall.para0, PERM_W)) ||
                    (!vmMgr_checkAddressValid(currentCall.para1, PERM_W))) {
                    LLAPI_INFO("MEM_PHY_INFO rejected:%08x/%08x\n", currentCall.para0, currentCall.para1);
                    *currentCall.pRet = 0;
                    break;
                }
                zram_info((uint32_t *)currentCall.para0, (uint32_t *)currentCall.para1);
                #if VMRAM_USE_FTL
                    *currentCall.pRet = ZRAM_COMPRESSED_SIZE;
                #else
                    *currentCall.pRet = VM_RAM_SIZE_NONE_FTL;
                #endif
                break;
            }

            default: {

                // while (vm_in_exception) {
                //     vTaskDelay(4);
                // }

                //vm_in_exception = true;
                vTaskEnterCritical();
                vm_save_context();
                vm_jump_svc();
                vTaskExitCritical();
            } break;
            }

            vTaskResume(currentCall.task);
            g_llapi_fin = true;
        }
    }
}


void LLAPI_Task()
{
    LLAPI_Task_thumb_entry();
}

