

#include "FreeRTOS.h"
#include "event_groups.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"

#include "../debug.h"
#include "display_up.h"
#include "font_ascii.h"

uint32_t g_lcd_contrast = 62;

typedef enum {
    DISPOPA_CLEAN,
    DISPOPA_FLUSH_AREA,
    DISPOPA_PUT_CHAR,
    DISPOPA_PUT_STR,
    DISPOPA_HLINE,
    DISPOPA_VLINE,
    DISPOPA_BOX,
    DISPOPA_FILL_BOX,
    DISPOPA_SET_INDICATE,
    DISPOPA_READ_VRAM
    //DISPOPA_CIRCLE,
} DispOpa;

typedef struct DisplayOpaQueue_t {
    DispOpa opa;
    uint32_t parNum;
    uint32_t *pars;
} DisplayOpaQueue_t;

QueueHandle_t DisplayOpaQueue;

static uint32_t DispIndicatorBit = 0, DispBatteryBit = 0;
static uint32_t Last_DispIndicatorBit = 0, Last_DispBatteryBit = 0;

/* OP-009: display queue observability + suspend gate. */
volatile uint32_t g_disp_drop_cnt = 0;
volatile uint32_t g_disp_wait_to_cnt = 0;
volatile uint32_t g_disp_max_pending = 0;
/* OP-009h(R4): blocking ops whose waiter timed out (buffer no longer owned). */
volatile uint32_t g_disp_abandon_cnt = 0;
/* OP-032: guest display flush traffic (counted on the SWI path, sampled by start.c). */
volatile uint32_t g_flush_swi_cnt = 0;
volatile uint32_t g_flush_bytes = 0;
volatile uint32_t g_flush_rect_max = 0;
static volatile bool disp_suspended = false;
static volatile uint32_t disp_in_flight = 0;
#define DISP_SEND_TIMEOUT_MS 100
#define DISP_WAIT_TIMEOUT_MS 1000

static inline void disp_notify(uint32_t waiter) {
    if (waiter) {
        xTaskNotify((TaskHandle_t)waiter, 1, eSetBits);
    }
}

static inline uint32_t disp_prepare_wait(void) {
    ulTaskNotifyTake(pdTRUE, 0);
    return (uint32_t)xTaskGetCurrentTaskHandle();
}

static inline bool disp_wait_done(void) {
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(DISP_WAIT_TIMEOUT_MS)) == 0) {
        g_disp_wait_to_cnt++;
        return false;
    }
    return true;
}

/* OP-009h(R4): after a wait timeout the caller's buffer may be released at any
 * moment (e.g. UI suspend), so flag the queued op; the display task checks
 * pars[6] before it reads pars[4]. */
static inline bool disp_wait_done_owned(uint32_t *pars) {
    if (disp_wait_done()) {
        return true;
    }
    ((volatile uint32_t *)pars)[6] = 1;
    g_disp_abandon_cnt++;
    return false;
}

/* OP-014: DISP_PANEL_MAX_X/Y moved to HAL/display_up.h (single source). */
#define DISP_MAX_PUT_STR_CHARS 32u

/* OP-015: validate a rectangle against the logical panel (x 0..255, y 0..128). */
static inline bool disp_rect_in_panel(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    return (x0 <= x1) && (y0 <= y1) && (x1 <= DISP_PANEL_MAX_X) && (y1 <= DISP_PANEL_MAX_Y);
}

/* OP-015: map a printable ASCII char to a glyph index; reject everything outside 0x20..0x7E. */
static inline bool disp_glyph_index(char c, uint32_t *index) {
    if ((c < 0x20) || (c > 0x7E)) {
        return false;
    }
    *index = (uint32_t)c - 0x20u;
    return true;
}

/* Non-blocking enqueue; on failure caller frees its pars and returns. */
static inline bool disp_send(DisplayOpaQueue_t *opa) {
    if (xQueueSend(DisplayOpaQueue, opa, pdMS_TO_TICKS(DISP_SEND_TIMEOUT_MS)) != pdTRUE) {
        g_disp_drop_cnt++;
        return false;
    }
    return true;
}

void DisplayClean(void) {
    DisplayOpaQueue_t opa;
    opa.opa = DISPOPA_CLEAN;
    opa.parNum = 0;
    opa.pars = NULL;
    if (!disp_send(&opa))
        return;
}

static bool DisplayReadAreaInternal(uint32_t x_start, uint32_t y_start, uint32_t x_end, uint32_t y_end, uint8_t *buf, bool block) {
    if (!disp_rect_in_panel(x_start, y_start, x_end, y_end)) {
        return false;
    }
    if ((x_end - x_start + 1) * (y_end - y_start + 1) > 4096) {
        return false;
    }
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(7 * sizeof(uint32_t)); /* OP-009h(R4): +1 drop flag */
    if (!pars)
        return false;
    uint32_t waiter = block ? disp_prepare_wait() : 0;
    pars[0] = x_start;
    pars[1] = y_start;
    pars[2] = x_end;
    pars[3] = y_end;
    pars[4] = (uint32_t)buf;
    pars[5] = waiter;
    pars[6] = 0;
    opa.opa = DISPOPA_READ_VRAM;
    opa.parNum = 6;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return false;
    }
    if (block) {
        /* buf stays valid until the display task copied the pixels back. */
        return disp_wait_done_owned(pars);
    }
    return true;
}

bool DisplayReadArea(uint32_t x_start, uint32_t y_start, uint32_t x_end, uint32_t y_end, uint8_t *buf, bool block) {
    /* OP-009c: gate asynchronous ops only. A blocking op is synchronous with the
     * guest SWI (llapi.c 同步 flush) and cannot outlive a suspend, so gating it
     * only dropped every KhiCAS flush (OP-009b regression: Drops 0->33401). */
    if (disp_suspended && !block) {
        g_disp_drop_cnt++;
        return false;
    }
    return DisplayReadAreaInternal(x_start, y_start, x_end, y_end, buf, block);
}

bool DisplayFlushArea(uint32_t x_start, uint32_t y_start, uint32_t x_end, uint32_t y_end, uint8_t *buf, bool block) {
    if (!disp_rect_in_panel(x_start, y_start, x_end, y_end)) {
        g_disp_drop_cnt++;
        return false;
    }
    /* OP-009c: gate asynchronous ops only. A blocking op is synchronous with the
     * guest SWI (llapi.c 同步 flush) and cannot outlive a suspend, so gating it
     * only dropped every KhiCAS flush (OP-009b regression: Drops 0->33401). */
    if (disp_suspended && !block) {
        g_disp_drop_cnt++;
        return false;
    }
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(7 * sizeof(uint32_t)); /* OP-009h(R4): +1 drop flag */
    if (!pars)
        return false;

    uint32_t waiter = block ? disp_prepare_wait() : 0;

    pars[0] = x_start;
    pars[1] = y_start;
    pars[2] = x_end;
    pars[3] = y_end;
    pars[4] = (uint32_t)buf;
    pars[5] = waiter;
    pars[6] = 0;

    opa.opa = DISPOPA_FLUSH_AREA;
    opa.parNum = 6;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return false;
    }
    if (block) {
        /* buf stays valid until the display task finished reading it. */
        return disp_wait_done_owned(pars);
    }
    return true;
}

void DisplayPutChar(uint32_t x, uint32_t y, char c, uint8_t fg, uint8_t bg, uint8_t fontSize) {
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));
    if (!pars)
        return;
    pars[0] = x;
    pars[1] = y;
    pars[2] = c;
    pars[3] = fg;
    pars[4] = bg;
    pars[5] = fontSize;
    opa.opa = DISPOPA_PUT_CHAR;
    opa.parNum = 6;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return;
    }
}

bool DisplayPutStr(uint32_t x, uint32_t y, char *s, uint8_t fg, uint8_t bg, uint8_t fontSize) {
    if (s == NULL) {
        return false;
    }
    if ((x > DISP_PANEL_MAX_X) || (y > DISP_PANEL_MAX_Y) || (fontSize == 0)) {
        return false;
    }

    uint32_t max_chars = (DISP_PANEL_MAX_X + 1u - x) / 8u;
    if (max_chars > DISP_MAX_PUT_STR_CHARS) {
        max_chars = DISP_MAX_PUT_STR_CHARS;
    }
    uint32_t len = (uint32_t)strlen(s);
    if (len > max_chars) {
        len = max_chars;
    }
    if (len == 0) {
        return true;
    }

    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));
    char *str = pvPortMalloc(len + 1u);
    if (!pars || !str) {
        vPortFree(pars);
        vPortFree(str);
        return false;
    }
    memcpy(str, s, len);
    str[len] = 0;

    pars[0] = x;
    pars[1] = y;
    pars[2] = (uint32_t)str;
    pars[3] = fg;
    pars[4] = bg;
    pars[5] = fontSize;

    opa.opa = DISPOPA_PUT_STR;
    opa.parNum = 6;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        vPortFree(str);
        return false;
    }
    return true;
}

void DisplayHLine(uint32_t x0, uint32_t x1, uint32_t y, uint8_t c) {
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(4 * sizeof(uint32_t));
    if (!pars)
        return;
    pars[0] = x0;
    pars[1] = x1;
    pars[2] = y;
    pars[3] = c;
    opa.opa = DISPOPA_HLINE;
    opa.parNum = 4;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return;
    }
}

void DisplayVLine(uint32_t y0, uint32_t y1, uint32_t x, uint8_t c) {
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(4 * sizeof(uint32_t));
    if (!pars)
        return;
    pars[0] = y0;
    pars[1] = y1;
    pars[2] = x;
    pars[3] = c;
    opa.opa = DISPOPA_VLINE;
    opa.parNum = 4;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return;
    }
}

void DisplayBoxBlock(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint8_t c) {
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));
    if (!pars)
        return;
    uint32_t waiter = disp_prepare_wait();
    pars[0] = x0;
    pars[1] = y0;
    pars[2] = x1;
    pars[3] = y1;
    pars[4] = c;
    pars[5] = waiter;
    opa.opa = DISPOPA_BOX;
    opa.parNum = 6;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return;
    }
    if (!disp_wait_done()) {
        INFO("Display: box wait timeout\n");
    }
}

void DisplayBox(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint8_t c) {
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));
    if (!pars)
        return;
    pars[0] = x0;
    pars[1] = y0;
    pars[2] = x1;
    pars[3] = y1;
    pars[4] = c;
    pars[5] = 0;
    opa.opa = DISPOPA_BOX;
    opa.parNum = 6;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return;
    }
}

void DisplayFillBoxBlock(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint8_t c) {
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));
    if (!pars)
        return;
    uint32_t waiter = disp_prepare_wait();
    pars[0] = x0;
    pars[1] = y0;
    pars[2] = x1;
    pars[3] = y1;
    pars[4] = c;
    pars[5] = waiter;
    opa.opa = DISPOPA_FILL_BOX;
    opa.parNum = 6;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return;
    }
    if (!disp_wait_done()) {
        INFO("Display: box wait timeout\n");
    }
}

void DisplayFillBox(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint8_t c) {
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));
    if (!pars)
        return;
    pars[0] = x0;
    pars[1] = y0;
    pars[2] = x1;
    pars[3] = y1;
    pars[4] = c;
    pars[5] = 0;
    opa.opa = DISPOPA_FILL_BOX;
    opa.parNum = 6;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return;
    }
}

/*
void DisplayCircle(uint32_t x0, uint32_t y0, uint32_t r, uint8_t c, bool isFill) {
    DisplayOpaQueue_t opa;
    uint32_t *pars = pvPortMalloc(6 * sizeof(uint32_t));
    if (!pars)
        return;
    pars[0] = x0;
    pars[1] = y0;
    pars[2] = r;
    pars[3] = c;
    pars[4] = isFill;
    pars[5] = 0;
    opa.opa = DISPOPA_CIRCLE;
    opa.parNum = 5;
    opa.pars = pars;
    if (!disp_send(&opa)) {
        vPortFree(pars);
        return;
    }
}
*/
/*
bool DisplayOperatesFin() {
    uint32_t len = uxQueueGetQueueNumber((QueueHandle_t)&DisplayOpaQueue);
    // printf("Qlen:%d\n",len);
    return len == 0;
}*/

void DisplaySetIndicate(int Indicate, int batInd) {
    DispIndicatorBit = Indicate;
    DispBatteryBit = batInd;
    /*
        return;
        DisplayOpaQueue_t opa;
        uint32_t *pars = pvPortMalloc(2 * sizeof(uint32_t));
        if(!pars)return;
        pars[0] = Indicate;
        pars[1] = batInd;
        opa.opa = DISPOPA_SET_INDICATE;
        opa.parNum = 2;
        opa.pars = pars;
        xQueueSend(DisplayOpaQueue, &opa, portMAX_DELAY);*/
}

static void innerDispHLine(uint32_t x0, uint32_t x1, uint32_t y, uint8_t c) {
    if (!disp_rect_in_panel(x0, y, x1, y)) {
        return;
    }
    uint32_t len = x1 - x0 + 1;
    uint8_t *buf = pvPortMalloc(len);
    if (!buf) {
        return;
    }
    memset(buf, c, len);
    portDispFlushAreaBuf(x0, y, x1, y, buf);
    vPortFree(buf);
}

static void innerDispVLine(uint32_t y0, uint32_t y1, uint32_t x, uint8_t c) {
    if (!disp_rect_in_panel(x, y0, x, y1)) {
        return;
    }
    uint32_t len = y1 - y0 + 1;
    uint8_t *buf = pvPortMalloc(len);
    if (!buf) {
        return;
    }
    memset(buf, c, len);
    portDispFlushAreaBuf(x, y0, x, y1, buf);
    vPortFree(buf);
}

/*
static void innerDispPoint(uint32_t x0, uint32_t y0, uint8_t c) {
    uint8_t *buf = pvPortMalloc(3);
    memset(buf, c, 3);
    portDispFlushAreaBuf(x0 - 1, y0, x0 + 1, y0, buf);
    vPortFree(buf);
}
*/

void Display_InterfaceInit() {
    portDispInterfaceInit();
}
/*
volatile static bool led_refresh = false;

void vTaskDispLedRefresh() {
    for (;;) {
        if ((Last_DispBatteryBit != DispBatteryBit) || (Last_DispIndicatorBit != DispIndicatorBit)) {
            led_refresh = true;
            portDispSetIndicate(DispIndicatorBit, DispBatteryBit);
        }
        Last_DispBatteryBit = DispBatteryBit;
        Last_DispIndicatorBit = DispIndicatorBit;
        led_refresh = false;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}*/

void DisplayTask() {
    DisplayOpaQueue_t curOpa;

    // xTaskCreate(vTaskDispLedRefresh, "disp led", configMINIMAL_STACK_SIZE, NULL, configMAX_PRIORITIES - 3, NULL);

    for (;;) {
        if ((Last_DispBatteryBit != DispBatteryBit) || (Last_DispIndicatorBit != DispIndicatorBit)) {
            portDispSetIndicate(DispIndicatorBit, DispBatteryBit);
        }
        Last_DispBatteryBit = DispBatteryBit;
        Last_DispIndicatorBit = DispIndicatorBit;

        if (xQueueReceive(DisplayOpaQueue, &curOpa, pdMS_TO_TICKS(50)) == pdTRUE) {
            disp_in_flight = 1;
            {
                uint32_t pending = uxQueueMessagesWaiting(DisplayOpaQueue);
                if (pending > g_disp_max_pending) {
                    g_disp_max_pending = pending;
                }
            }
            // INFO("g:%d\n", curOpa.opa);
            // vTaskDelay(pdMS_TO_TICKS(10));
            // vTaskSuspendAll();

            switch (curOpa.opa) {
            case DISPOPA_CLEAN:
                portDispClean();
                break;
            case DISPOPA_FLUSH_AREA: {
                if (((volatile uint32_t *)curOpa.pars)[6]) {
                    /* OP-009h(R4): the waiter timed out and may have released pars[4]. */
                    vPortFree(curOpa.pars);
                    break;
                }
                uint32_t x_start = curOpa.pars[0];
                uint32_t y_start = curOpa.pars[1];
                uint32_t x_end = curOpa.pars[2];
                uint32_t y_end = curOpa.pars[3];
                uint8_t *buf = (uint8_t *)curOpa.pars[4];
                
                portDispFlushAreaBuf(x_start, y_start, x_end, y_end, buf);

                disp_notify(curOpa.pars[5]);

                vPortFree(curOpa.pars);
            }

            break;
            case DISPOPA_PUT_CHAR: {
                if (curOpa.parNum != 6) {
                    if (curOpa.pars) {
                        vPortFree(curOpa.pars);
                    }
                    break;
                }
                uint32_t x = curOpa.pars[0];
                uint32_t y = curOpa.pars[1];
                char c = (char)curOpa.pars[2];
                uint8_t fg = curOpa.pars[3];
                uint8_t bg = curOpa.pars[4];
                uint8_t fontSize = curOpa.pars[5];

                uint32_t n;
                if ((fontSize < 1u) || (fontSize > 16u) ||
                    (!disp_rect_in_panel(x, y, x + 7u, y + fontSize - 1u)) ||
                    (!disp_glyph_index(c, &n))) {
                    vPortFree(curOpa.pars);
                    break;
                }
                uint8_t *p = &Ascii1608[16u * n];
                uint8_t *buf = pvPortMalloc(8u * fontSize);
                if (!buf) {
                    vPortFree(curOpa.pars);
                    break;
                }
                for (uint32_t row = 0; row < fontSize; row++) {
                    for (uint32_t col = 0; col < 8u; col++) {
                        buf[8u * row + col] = ((p[row] >> (7u - col)) & 1u) ? fg : bg;
                    }
                }
                portDispFlushAreaBuf(x, y, x + 7u, y + fontSize - 1u, buf);
                vPortFree(buf);
                vPortFree(curOpa.pars);
            } break;
            case DISPOPA_PUT_STR: {
                if (curOpa.parNum != 6) {
                    if (curOpa.pars) {
                        vPortFree(curOpa.pars);
                    }
                    break;
                }
                uint32_t x = curOpa.pars[0];
                uint32_t y = curOpa.pars[1];
                char *s = (char *)curOpa.pars[2];
                uint8_t fg = curOpa.pars[3];
                uint8_t bg = curOpa.pars[4];
                uint8_t fontSize = curOpa.pars[5];

                if ((s == NULL) || (fontSize < 1u) || (fontSize > 16u) ||
                    (x > DISP_PANEL_MAX_X) || (y > DISP_PANEL_MAX_Y) ||
                    ((y + fontSize - 1u) > DISP_PANEL_MAX_Y)) {
                    if (s) {
                        vPortFree(s);
                    }
                    vPortFree(curOpa.pars);
                    break;
                }

                uint32_t max_chars = (DISP_PANEL_MAX_X + 1u - x) / 8u;
                if (max_chars > DISP_MAX_PUT_STR_CHARS) {
                    max_chars = DISP_MAX_PUT_STR_CHARS;
                }
                uint32_t str_len = (uint32_t)strlen(s);
                if (str_len > max_chars) {
                    str_len = max_chars;
                }
                if (str_len == 0) {
                    vPortFree(s);
                    vPortFree(curOpa.pars);
                    break;
                }

                uint8_t *font = Ascii1608;
                uint32_t fontWidth = 8u;
                uint32_t buf_size = fontWidth * str_len * fontSize;
                uint8_t *buf = pvPortMalloc(buf_size);
                if (!buf) {
                    vPortFree(s);
                    vPortFree(curOpa.pars);
                    break;
                }
                memset(buf, 0, buf_size);
                for (uint32_t n = 0; n < str_len; n++) {
                    uint32_t ch;
                    if (!disp_glyph_index(s[n], &ch)) {
                        ch = 0;
                    }
                    uint8_t *p = &font[16u * ch];
                    for (uint32_t row = 0; row < fontSize; row++) {
                        for (uint32_t col = 0; col < fontWidth; col++) {
                            buf[fontWidth * str_len * row + n * fontWidth + col] =
                                ((p[row] >> (7u - col)) & 1u) ? fg : bg;
                        }
                    }
                }
                portDispFlushAreaBuf(x, y, x + fontWidth * str_len - 1u, y + fontSize - 1u, buf);
                vPortFree(buf);
                vPortFree(curOpa.pars);
                vPortFree(s);
            } break;
            case DISPOPA_HLINE: {
                uint32_t x0 = curOpa.pars[0];
                uint32_t x1 = curOpa.pars[1];
                uint32_t y = curOpa.pars[2];
                uint8_t c = curOpa.pars[3];
                innerDispHLine(x0, x1, y, c);
                vPortFree(curOpa.pars);
            } break;
            case DISPOPA_VLINE: {
                uint32_t y0 = curOpa.pars[0];
                uint32_t y1 = curOpa.pars[1];
                uint32_t x = curOpa.pars[2];
                uint8_t c = curOpa.pars[3];
                innerDispVLine(y0, y1, x, c);
                vPortFree(curOpa.pars);
            } break;
            case DISPOPA_BOX: {
                uint32_t x0 = curOpa.pars[0];
                uint32_t y0 = curOpa.pars[1];
                uint32_t x1 = curOpa.pars[2];
                uint32_t y1 = curOpa.pars[3];
                uint8_t c = curOpa.pars[4];

                innerDispHLine(x0, x1, y0, c);
                innerDispHLine(x0, x1, y1, c);
                innerDispVLine(y0, y1, x0, c);
                innerDispVLine(y0, y1, x1, c);

                disp_notify(curOpa.pars[5]);
                vPortFree(curOpa.pars);

            } break;
            case DISPOPA_FILL_BOX: {
                uint32_t x0 = curOpa.pars[0];
                uint32_t y0 = curOpa.pars[1];
                uint32_t x1 = curOpa.pars[2];
                uint32_t y1 = curOpa.pars[3];
                uint8_t c = curOpa.pars[4];
                for (int y = y0; y <= y1; y++) {
                    innerDispHLine(x0, x1, y, c);
                }

                disp_notify(curOpa.pars[5]);
                vPortFree(curOpa.pars);
            } break;
            case DISPOPA_SET_INDICATE: {
                /*
                int indicate = curOpa.pars[0];
                int batIndicate = curOpa.pars[1];
                */
                // portDispSetIndicate(indicate, batIndicate);
                vPortFree(curOpa.pars);
            } break;
            case DISPOPA_READ_VRAM: {
                if (((volatile uint32_t *)curOpa.pars)[6]) {
                    /* OP-009h(R4): the waiter timed out and may have released pars[4]. */
                    vPortFree(curOpa.pars);
                    break;
                }
                uint32_t x_start = curOpa.pars[0];
                uint32_t y_start = curOpa.pars[1];
                uint32_t x_end = curOpa.pars[2];
                uint32_t y_end = curOpa.pars[3];
                uint8_t *buf = (uint8_t *)curOpa.pars[4];
                uint32_t waiter = curOpa.pars[5];
                portDispReadBackVRAM(x_start, y_start, x_end, y_end, buf);

                vPortFree(curOpa.pars);
                disp_notify(waiter);
            } break;
            /*
            case DISPOPA_CIRCLE: {
                uint32_t x0 = curOpa.pars[0];
                uint32_t y0 = curOpa.pars[1];
                uint32_t r = curOpa.pars[2];
                uint32_t c = curOpa.pars[3];
                bool isFill = curOpa.pars[4];

                int x1, y1;
                int j;
                int pow_r;
                int y_last;

                for (int rr = r; rr >= 0; rr--) {
                    pow_r = rr * rr;
                    for (x1 = x0 - rr, y_last = y0; x1 <= x0; x1++) {
                        y1 = y0 + __sqrt(pow_r - (x1 - x0) * (x1 - x0));
                        if (y1 - y_last > 1) {

                            for (j = y_last; j < (y1 + y_last) / 2; j++) { // add pixel from y_last to harf
                                innerDispPoint(x1 - 1, j, c);
                                innerDispPoint((x0 << 1) - x1 + 1, j, c);
                                innerDispPoint((x0 << 1) - x1 + 1, (y0 << 1) - j, c);
                                innerDispPoint(x1 - 1, (y0 << 1) - j, c);
                            }
                            for (j = (y1 + y_last) / 2; j < y1; j++) { // add pixel from hart to y_now
                                innerDispPoint(x1, j, c);
                                innerDispPoint((x0 << 1) - x1, j, c);
                                innerDispPoint((x0 << 1) - x1, (y0 << 1) - j, c);
                                innerDispPoint(x1, (y0 << 1) - j, c);
                            }
                        }
                        innerDispPoint(x1, y1, c);
                        innerDispPoint((x0 << 1) - x1, y1, c);
                        innerDispPoint((x0 << 1) - x1, (y0 << 1) - y1, c);
                        innerDispPoint(x1, (y0 << 1) - y1, c);
                        y_last = y1;
                    }
                    if (!isFill)
                        break;
                }

                vPortFree(curOpa.pars);
            } break;
            */
            default:
                if (curOpa.pars) {
                    vPortFree(curOpa.pars);
                }
                break;
            }

            // xTaskResumeAll();
            disp_in_flight = 0;
        }
    }
}

void DisplayInit() {
    DisplayOpaQueue = xQueueCreate(4, sizeof(DisplayOpaQueue_t));
    portDispDeviceInit();
}

/* OP-009: stop accepting buffer-carrying ops, then wait until the queue is
 * empty and the in-flight op finished. Returns false on timeout. */
bool DisplayBeginSuspend(uint32_t timeout_ms) {
    TickType_t start = xTaskGetTickCount();
    bool ok = true;
    disp_suspended = true;
    for (;;) {
        if ((uxQueueMessagesWaiting(DisplayOpaQueue) == 0) && (disp_in_flight == 0)) {
            break;
        }
        if ((xTaskGetTickCount() - start) > pdMS_TO_TICKS(timeout_ms)) {
            g_disp_wait_to_cnt++;
            ok = false;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return ok;
}

void DisplayEndSuspend(void) {
    disp_suspended = false;
}

/*
float __sqrt(int x) {
    x = x << 8; 
    uint32_t mask = 0x800;
    uint32_t root = 0;
    uint32_t trial;
    // uint16_t i, f;
    do {
        trial = root + mask;
        if (trial * trial <= x)
            root = trial;
        mask = mask >> 1;
    } while (mask);

    // i = root >> 4;
    // f = (root & 0xf) << 4;
    return (root >> 4);
}
*/