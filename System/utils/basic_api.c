#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "SystemUI.h"
#include "FreeRTOS.h"
#include "task.h"

#include "sys_llapi.h"

#include "ff.h"

#include "keyboard_gii39.h"

#define max(a,b) ((a) >= (b) ? (a) : (b))
#define min(a,b) ((a) <= (b) ? (a) : (b))

extern const unsigned char VGA_Ascii_5x8[];
extern const unsigned char VGA_Ascii_6x12[];
extern const unsigned char VGA_Ascii_8x16[];

static uint8_t *svram = NULL; 
void api_vram_initialize(uint8_t *vram_addr)
{
    svram = vram_addr;
}

void api_vram_flush(void)
{
    if(svram)
    {
        ll_disp_put_area(svram, 0, 0, 255, 126);
    }
}

void *api_vram_get_current(void)
{
    return svram;
}

void api_vram_clear(uint16_t color)
{
    if (!svram) {
        return;
    }
    memset(svram, color & 0xFFu, 256 * 127);
    api_vram_flush();
}

void api_vram_put_char(int x0, int y0, char ch, int fg, int bg, int fontSize) 
{
	if (!svram) {
		return;
	}
	if ((x0 < 0) || (y0 < 0) || (x0 >= 256) || (y0 >= 127)) {
		return;
	}
	char *fbuff = (char *)svram;
    int font_w;
    int font_h;
    const unsigned char *pCh;
    unsigned int x = 0, y = 0, i = 0, j = 0;

    if ((ch < ' ') || (ch > '~' + 1)) {
        return;
    }

    switch (fontSize) {
    case 8:
        font_w = 8;
        font_h = 8;
        pCh = VGA_Ascii_5x8 + (ch - ' ') * font_h;
        break;

    case 12:
        font_w = 8;
        font_h = 12;
        pCh = VGA_Ascii_6x12 + (ch - ' ') * font_h;
        break;

    case 16:
        font_w = 8;
        font_h = 16;
        pCh = VGA_Ascii_8x16 + (ch - ' ') * font_h;
        break;

    default:
        return;
    }

    while (y < font_h) {
        while (x < font_w) {
            if (((x0 + x) < 256) && ((y0 + y) < 127))
                if ((*pCh << x) & 0x80U) {
                    fbuff[(x0 + x) + 256 * (y0 + y)] = fg;
                } else {
                    fbuff[(x0 + x) + 256 * (y0 + y)] = bg;
                }
            x++;
        }
        x = 0;
        y++;
        pCh++;
    }

}

void api_vram_put_string(int x0, int y0, char *s, int fg, int bg, int fontSize)
{
    int font_w;
    int font_h;
    int x = 0, y = 0;

    if (!svram || !s) {
        return;
    }

    if (fontSize <= 16) {
        switch (fontSize) {
        case 8:
            font_w = 5;
            break;
        case 12:
            font_w = 6;
            break;
        case 16:
            font_w = 8;
            break;
        default:
            font_w = 8;
            break;
        }

        font_h = fontSize;
        while (*s) {
            api_vram_put_char((x0) + x, (y0) + y, *s, fg, bg, fontSize);
            s++;
            x += font_w;
            if (x >= 256) {
                x = 0;
                y += font_h;
                if (y >= 127) {
                    break;
                }
            }
        }
    }
}

static inline void setPixelUnsafe(uint32_t x, uint32_t y, uint8_t c)
{
    svram[(x) + 256 * (y)] = c;
}

void api_vram_set_pixel(uint32_t x, uint32_t y, uint8_t c)
{
    if (!svram) {
        return;
    }
    if ((x < 256) && (y < 127))
       svram[(x) + 256 * (y)] = c;
}



void api_vram_draw_HLine(int y, int x1, int x2, unsigned short c)
{
    int xa, xb;

    if (!svram || (y < 0) || (y >= 127)) {
        return;
    }
    xa = (x1 < x2) ? x1 : x2;
    xb = (x1 < x2) ? x2 : x1;
    if ((xb < 0) || (xa > 255)) {
        return;
    }
    if (xa < 0) {
        xa = 0;
    }
    if (xb > 255) {
        xb = 255;
    }
    for (; xa <= xb; xa++) {
        setPixelUnsafe((uint32_t)xa, (uint32_t)y, (uint8_t)c);
    }
}

void api_vram_draw_VLine(int x, int y1, int y2, unsigned short c)
{
    int ya, yb;

    if (!svram || (x < 0) || (x > 255)) {
        return;
    }
    ya = (y1 < y2) ? y1 : y2;
    yb = (y1 < y2) ? y2 : y1;
    if ((yb < 0) || (ya > 126)) {
        return;
    }
    if (ya < 0) {
        ya = 0;
    }
    if (yb > 126) {
        yb = 126;
    }
    for (; ya <= yb; ya++) {
        setPixelUnsafe((uint32_t)x, (uint32_t)ya, (uint8_t)c);
    }
}

static inline uint32_t api_abs_diff(int a, int b)
{
    int64_t d = (int64_t)a - (int64_t)b;
    return (uint32_t)((d < 0) ? -d : d);
}

void api_vram_draw_line(int x1, int y1, int x2, int y2, unsigned short c)
{
    uint32_t dx = api_abs_diff(x2, x1);
    uint32_t dy = api_abs_diff(y2, y1);
    int sx = (x1 < x2) ? 1 : -1;
    int sy = (y1 < y2) ? 1 : -1;
    int32_t err;
    int32_t e2;

    if (!svram) {
        return;
    }
    /* OP-042: bound the iteration count so hostile coordinates cannot spin the
       system; any line with both endpoints on screen is far below this limit. */
    if ((dx > 512u) || (dy > 512u)) {
        return;
    }
    err = (int32_t)dx - (int32_t)dy;
    while (!((x1 == x2) && (y1 == y2))) {
        api_vram_set_pixel((uint32_t)x1, (uint32_t)y1, (uint8_t)c);
        e2 = 2 * err;
        if (e2 > -((int32_t)dy)) {
            err = err - (int32_t)dy;
            x1 = x1 + sx;
        }
        if (e2 < (int32_t)dx) {
            err = err + (int32_t)dx;
            y1 = y1 + sy;
        }
    }
}

void api_vram_fill_rect(int x, int y, int w, int h, unsigned short c)
{
    int x0, y0, x1, y1, i, j;
    int64_t ex, ey;

    if (!svram || (w <= 0) || (h <= 0)) {
        return;
    }
    /* OP-042: clip with 64-bit arithmetic so negative sizes cannot underflow the
       unsigned bounds used by the old min()/max() formulation. */
    ex = (int64_t)x + (int64_t)w;
    ey = (int64_t)y + (int64_t)h;
    x0 = (x < 0) ? 0 : ((x > 256) ? 256 : x);
    y0 = (y < 0) ? 0 : ((y > 127) ? 127 : y);
    x1 = (ex > 256) ? 256 : ((ex < 0) ? 0 : (int)ex);
    y1 = (ey > 127) ? 127 : ((ey < 0) ? 0 : (int)ey);
    for (j = y0; j < y1; j++) {
        for (i = x0; i < x1; i++) {
            setPixelUnsafe((uint32_t)i, (uint32_t)j, (uint8_t)c);
        }
    }
}


int api_get_key(int check_key)
{
    uint32_t keys = ll_vm_check_key();
    uint32_t keys2 = keys;
    uint16_t key, press;
    key = keys & 0xFFFF;
    press = keys >> 16;

    if(check_key >= 0)
    {
        if(check_key == key)
        {
            return press;
        }
    }else{
        while((keys = ll_vm_check_key()) == keys2){
            vTaskDelay(1);
        }
        return keys & 0xFFFF;
    }
    return 0;
}
