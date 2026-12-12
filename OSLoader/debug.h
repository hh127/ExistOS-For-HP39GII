#ifndef __DEBUG_H__
#define __DEBUG_H__

#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>

volatile uint32_t isIRQAllowed();

void dbg_printf(char *fmt, ...);

/* OP-024: deferred logging for interrupt context.
 *
 * INFO()/PANIC() end in printf(), which reaches stub.c _write_r(): a per-byte
 * uart_putc() that busy-waits on UARTDBGFR.BUSY and uses newlib stdio state
 * that is not re-entrant.  That is fine in a task, but an IRQ handler must not
 * block on the UART nor touch a task's stdio buffers.  ISR code records one
 * fixed-size event into this lock-free ring instead; a task drains it with
 * dbg_isr_log_drain().  PANIC()/fault paths keep printing directly: they are
 * terminal.  Ring indices are static in debug.c; repeat events are aggregated
 * (" xN") by the drainer and the original marker text is preserved verbatim.
 */
#define DBG_ISR_LOG_SIZE 32
#define DBG_ISR_LOG_MASK (DBG_ISR_LOG_SIZE - 1)

enum {
    DBG_EVT_IRQ_UNKNOWN = 0,   /* unhandled ICOLL vector                 */
    DBG_EVT_LCDIF_ERR,         /* LCDIF overflow/underflow IRQ            */
    DBG_EVT_PWR_VDD5V,         /* USB 5V connect/disconnect               */
    DBG_EVT_PWR_VDD18_BO,      /* VDD 1.8V brownout                       */
    DBG_EVT_PWR_VDDD_BO,       /* VDDD brownout                           */
    DBG_EVT_PWR_VDDIO_BO,      /* VDDIO brownout                          */
    DBG_EVT_PWR_BATT_BO,       /* battery brownout                        */
    DBG_EVT_PWR_SUM,           /* power IRQ 63 (aggregated status)        */
    DBG_EVT_GPMI_TIMEOUT,      /* GPMI TIMEOUT_IRQ                        */
    DBG_EVT_GPMI_DEV,          /* GPMI DEV_IRQ                            */
    DBG_EVT_GPMI_DMA_ERR,      /* APBH channel AHB error                  */
    DBG_EVT_PSENSE_READ,       /* OPA read  psense compare error          */
    DBG_EVT_PSENSE_WRITE,      /* OPA write psense compare error          */
    DBG_EVT_PSENSE_ERASE,      /* OPA erase psense compare error          */
    DBG_EVT_PSENSE_COPY_READ,  /* OPA copy read psense compare error      */
    DBG_EVT_PSENSE_COPY_WRITE, /* OPA copy write psense compare error     */
    DBG_EVT_LRADC_IRQ,         /* LRADC channel completion                */
    DBG_EVT_COUNT
};

typedef struct {
    volatile uint16_t id;
    volatile uint16_t pad;
    volatile uint32_t a;
    volatile uint32_t b;
} dbg_isr_evt_t;

/* ISR context only: never blocks, never calls printf(). */
void dbg_isr_log(uint16_t id, uint32_t a, uint32_t b);
/* Task context only: prints queued events, aggregating repeats. */
void dbg_isr_log_drain(void);

#define PANIC(...)  do{printf(__VA_ARGS__);while(1);}while(0)


//#define INFO(...) do{dbg_printf(__VA_ARGS__);}while(0)
/* OP-024: task context only -- printf() ends in a UART busy-wait and newlib
 * stdio is not re-entrant.  IRQ handlers use dbg_isr_log() instead. */
#define INFO(...) do{printf(__VA_ARGS__);}while(0)



//#define MTD_INFO(...) do{printf(__VA_ARGS__);}while(0)
#define MTD_INFO_READ(...)  
#define MTD_INFO_WRITE(...) 
#define MTD_INFO_ERASE(...) 
/*
#define MTD_INFO_READ(...)  do{printf(__VA_ARGS__);}while(0)
#define MTD_INFO_WRITE(...) do{printf(__VA_ARGS__);}while(0)
#define MTD_INFO_ERASE(...) do{printf(__VA_ARGS__);}while(0)
*/
#define MTD_INFO(...) 
#define MTD_WARN(...) do{printf(__VA_ARGS__);}while(0)

#define FTL_INFO(...) 
#define FTL_WARN(...) do{printf(__VA_ARGS__);}while(0)



//#define VM_INFO(...) do{printf(__VA_ARGS__);}while(0)
#define VM_INFO(...) 
#define FAULT_INFO(...) 
//#define FAULT_INFO(...) do{printf(__VA_ARGS__);}while(0)

#define VM_ERR(...) do{printf(__VA_ARGS__);}while(0)

#define LLAPI_INFO(...)
//#define LLAPI_INFO(...) do{printf(__VA_ARGS__);}while(0)



#endif