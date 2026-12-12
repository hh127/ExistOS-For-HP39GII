#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>

#include "debug.h"

/*
volatile uint32_t isIRQAllowed()
{
    register uint32_t ret;
    asm volatile("mrs %0, cpsr_all" : "=r"(ret));
    ret >>= 7;
    return (~ret) & 1;
}

void debugPutch(char ch)
{
    volatile uint8_t *UARTDBG = (uint8_t *)0x80070000;
    volatile uint32_t *UARTDBG1 = (uint32_t *)0x80070018;
    while(*UARTDBG1 & (1 << 3)){
        ;
    }

    *UARTDBG = ch;
}


void dbg_printhex(int data) {
    int i = 0;
    char c;
    for (i = sizeof(int) * 2 - 1; i >= 0; i--) {
        c = data >> (i * 4);
        c &= 0xf;
        if (c > 9)
            debugPutch(c - 10 + 'A');
        else
            debugPutch(c + '0');
    }
}

void dbg_printhex8(int data) {
    int i = 0;
    char c;
    for (i = sizeof(char) * 2 - 1; i >= 0; i--) {
        c = data >> (i * 4);
        c &= 0xf;
        if (c > 9)
            debugPutch(c - 10 + 'A');
        else
            debugPutch(c + '0');
    }
}

int Pos_Div(int x, int y) {
    int ans = 0;
    int i;
    for (i = 31; i >= 0; i--) {
        if ((x >> i) >= y) {
            ans += (1 << i);
            x -= (y << i);
        }
    }

    return ans;
}

void dbg_printint(int data) {

    int i = 0;
    char str[10] = {0};
    int j = 0;
    while (j < 10 && data) {
        str[j] = data % 10;
        data = Pos_Div(data, 10);
        j++;
    }

    for (i = j - 1; i >= 0; i--) {
        debugPutch(str[i] + '0');
    }
}

void dbg_printf(char *fmt, ...) 
{
    va_list args;
    va_start(args, fmt);
    while (*fmt) {

        if (*fmt == '%') {
            fmt++;
            switch (*fmt) {

            case 'x':
            case 'X':
                dbg_printhex(va_arg(args, int));
                break;
            case 'd':
            case 'D':
                dbg_printint(va_arg(args, int));
                break;
            case '%':
                debugPutch('%');
                break;
            default:
                break;
            }

        } else {
            debugPutch(*fmt);
        }
        fmt++;
    }
    va_end(args);
}

*/

/* OP-024: lock-free single-producer/single-consumer event ring.
 *
 * IRQ handlers are the only producer (the loader runs with IRQs masked inside
 * the handler, so a slot is written completely before the head index is
 * published); TaskUSBLog is the only consumer.  The consumer snapshots the head
 * once, copies the entries and then publishes the tail, so handlers may keep
 * filling the freed slots while the consumer prints.  A compiler barrier is
 * enough on this single-core ARM9: program order is the only ordering that
 * matters, no second observer exists.
 *
 * The drainer aggregates repeats per event id (suffix " xN") instead of one
 * line per interrupt.  Every original marker string is preserved verbatim, so
 * fault observability ("GPMI_OPA_* psense compare ERROR", "GPMI_TIMEOUT_IRQ",
 * brownout lines, ...) is kept; only delivery is deferred to task context.
 * If the ring is full the drop counter is raised and the next drain reports
 * "ISRLOG: N event(s) dropped (ring full)".
 */
#define DBG_BARRIER() __asm volatile("" ::: "memory")

static volatile dbg_isr_evt_t dbg_isr_evt_ring[DBG_ISR_LOG_SIZE];
static volatile uint32_t dbg_isr_log_head = 0;
static volatile uint32_t dbg_isr_log_tail = 0;
static volatile uint32_t dbg_isr_log_drop = 0;

void dbg_isr_log(uint16_t id, uint32_t a, uint32_t b)
{
    uint32_t head = dbg_isr_log_head;
    uint32_t next = (head + 1) & DBG_ISR_LOG_MASK;

    if (next == dbg_isr_log_tail) {
        dbg_isr_log_drop++;
        return;
    }

    dbg_isr_evt_ring[head].id = id;
    dbg_isr_evt_ring[head].a = a;
    dbg_isr_evt_ring[head].b = b;
    DBG_BARRIER();
    dbg_isr_log_head = next; /* publish last */
}

static void dbg_isr_print_evt(uint16_t id, uint32_t a, uint32_t b, uint32_t n)
{
    switch (id) {
    case DBG_EVT_IRQ_UNKNOWN:
        printf("ERR IRQNum:%lu", (unsigned long)a);
        break;
    case DBG_EVT_LCDIF_ERR:
        printf("LCDIF ERR IRQ, Overflow:%lu, Underflow:%lu",
               (unsigned long)a, (unsigned long)b);
        break;
    case DBG_EVT_PWR_VDD5V:
        printf("USB 5V Connect\\Disconnect");
        break;
    case DBG_EVT_PWR_VDD18_BO:
        printf("VDD 1.8v Brownout");
        break;
    case DBG_EVT_PWR_VDDD_BO:
        printf("VDDD Brownout");
        break;
    case DBG_EVT_PWR_VDDIO_BO:
        printf("VDDIO Brownout");
        break;
    case DBG_EVT_PWR_BATT_BO:
        printf("BAT Brownout");
        break;
    case DBG_EVT_PWR_SUM:
        printf("portPowerIRQ");
        break;
    case DBG_EVT_GPMI_TIMEOUT:
        printf("GPMI_TIMEOUT_IRQ");
        break;
    case DBG_EVT_GPMI_DEV:
        printf("GPMI_DEV_IRQ");
        break;
    case DBG_EVT_GPMI_DMA_ERR:
        printf("GPMI_DMA_ERR");
        break;
    case DBG_EVT_PSENSE_READ:
        printf("GPMI_OPA_READ psense compare ERROR");
        break;
    case DBG_EVT_PSENSE_WRITE:
        printf("GPMI_OPA_WRITE psense compare ERROR");
        break;
    case DBG_EVT_PSENSE_ERASE:
        printf("GPMI_OPA_ERASE psense compare ERROR");
        break;
    case DBG_EVT_PSENSE_COPY_READ:
        printf("GPMI_OPA_COPY_READ psense compare ERROR");
        break;
    case DBG_EVT_PSENSE_COPY_WRITE:
        printf("GPMI_OPA_COPY_WRITE psense compare ERROR");
        break;
    case DBG_EVT_LRADC_IRQ:
        printf("LRADC IRQ:%lu, val:%lu", (unsigned long)a, (unsigned long)b);
        break;
    default:
        printf("ISRLOG: unknown event %u", (unsigned)id);
        break;
    }
    if (n > 1) {
        printf(" x%lu", (unsigned long)n);
    }
    printf("\n");
}

void dbg_isr_log_drain(void)
{
    static uint32_t cnt[DBG_EVT_COUNT];
    static uint32_t arg_a[DBG_EVT_COUNT];
    static uint32_t arg_b[DBG_EVT_COUNT];
    uint32_t head, tail, i, drops;

    head = dbg_isr_log_head;
    tail = dbg_isr_log_tail;
    drops = dbg_isr_log_drop;
    if (head == tail && drops == 0) {
        return;
    }

    DBG_BARRIER();
    for (i = 0; i < (uint32_t)DBG_EVT_COUNT; i++) {
        cnt[i] = 0;
    }
    while (tail != head) {
        uint16_t id = dbg_isr_evt_ring[tail].id;
        uint32_t a = dbg_isr_evt_ring[tail].a;
        uint32_t b = dbg_isr_evt_ring[tail].b;

        if (id < DBG_EVT_COUNT) {
            if (cnt[id] == 0) {
                arg_a[id] = a;
                arg_b[id] = b;
            }
            cnt[id]++;
        }
        tail = (tail + 1) & DBG_ISR_LOG_MASK;
    }
    DBG_BARRIER();
    dbg_isr_log_tail = tail; /* slots are free again before printing */
    if (drops != 0) {
        dbg_isr_log_drop -= drops; /* keep drops raised in the meantime */
    }

    for (i = 0; i < (uint32_t)DBG_EVT_COUNT; i++) {
        if (cnt[i] != 0) {
            dbg_isr_print_evt((uint16_t)i, arg_a[i], arg_b[i], cnt[i]);
        }
    }
    if (drops != 0) {
        printf("ISRLOG: %lu event(s) dropped (ring full)\n", (unsigned long)drops);
    }
}
