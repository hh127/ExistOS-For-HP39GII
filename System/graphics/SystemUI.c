#include "FreeRTOS.h"
#include "task.h"
#include <stdbool.h>

#include "SystemUI.h"

#include "sys_llapi.h"

#include "debug.h"
#include "keyboard_gii39.h"

#define SYSTEMUI_MSGBOX_BUTTON_OK       (0)
#define SYSTEMUI_MSGBOX_BUTTON_CANCAL   (1 << 1)
#define isKeyRelease(k) (last_key == k) && (last_press == 1) && (key == k) && (kpress == 0)
#define ALPHA_SELECT(k, a, b, c) \
    do {                         \
        switch (g_AlphaStatus) { \
        case 0:                  \
            k = a;               \
            break;               \
        case 1:                  \
            k = b;               \
            break;               \
        case 2:                  \
            k = c;               \
            break;               \
        }                        \
    } while (0)

#define SHIFT_ALPHA_SELECT(k, normal, s1, s2, a1, a2)   \
    do {                                                \
        k = normal;                                     \
        if (g_ShiftStatus) {                            \
            switch (g_ShiftStatus) {                    \
            case 1:                                     \
                k = s1;                                 \
                break;                                  \
            case 2:                                     \
                if (!g_AlphaStatus)                     \
                    k = s2;                             \
                else                                    \
                    k = (g_AlphaStatus == 1) ? a1 : a2; \
                break;                                  \
            default:                                    \
                break;                                  \
            }                                           \
        } else if (g_AlphaStatus) {                     \
            switch (g_AlphaStatus) {                    \
            case 1:                                     \
                k = a1;                                 \
                break;                                  \
            case 2:                                     \
                k = a2;                                 \
                break;                                  \
            default:                                    \
                break;                                  \
            }                                           \
        }                                               \
    } while (0)

static char *msgbox_button[] = {"OK", "Cancel", ""};

static uint8_t indicator = 0;

//#define DISP_HOR_RES 256
//#define VBUFFER_LINE 127

//uint8_t g_ShiftStatus = 0;
//uint8_t g_AlphaStatus = 0; //2; // 0:normal  1:A..Z  2:a..Z


extern bool OS_UISuspend;

//static TaskHandle_t lvgl_svc_task;
//static TaskHandle_t lvgl_tick_task;

uint32_t g_key;
uint32_t g_ket_press;




static TaskHandle_t pUITask;

void SystemUIInit() {

    //UI_Init();
    xTaskCreate(UI_Task, "UICore", 800, NULL, configMAX_CO_ROUTINE_PRIORITIES - 3, &pUITask);
}

void UI_Resume();
void UI_Suspend();

extern bool UIForceRefresh ;
//void keyMsg(uint32_t key, int state);
void SystemUIRefresh() 
{
    vTaskDelay(pdMS_TO_TICKS(100));
    UIForceRefresh= true;
    //keyMsg(0, -1);
}

void SystemUISuspend() {
    vTaskSuspend(pUITask);
    if (!ll_disp_begin_suspend()) {
        /* OP-009h(R4): display barrier timed out; queued flush ops may still
         * reference disp_buf, so abort the suspend instead of freeing it. */
        INFO("SystemUISuspend: display barrier timeout, suspend aborted.\n");
        ll_disp_end_suspend();
        vTaskResume(pUITask);
        UIForceRefresh = true;
        return;
    }
    UI_Suspend();

}

void SystemUIResume() {
    UI_Resume();
    ll_disp_end_suspend();
    vTaskResume(pUITask);
    ll_disp_set_indicator(0, -1);
    SystemUIRefresh();
}