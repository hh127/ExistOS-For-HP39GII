
#include "FreeRTOS.h"
#include "task.h"

#include "clkctrl_up.h"
#include "uart_up.h"
#include "interrupt_up.h"

#include "board_up.h"
#include "mtd_up.h"
#include "display_up.h"
#include "keyboard_up.h"
#include "rtc_up.h"

#include "../debug.h"

/* OP-032: count panel wait timeouts (semantics: true = condition met, false = timeout). */
volatile uint32_t g_lcd_wait_to_cnt = 0;

bool driverWaitTrueF(bool (*f)(), TickType_t timeout)
{
    uint32_t start = portBoardGetTime_us();
    while(((*f)()) == false)
    {
        if(timeout != portMAX_DELAY)
        {
            if((portBoardGetTime_us() - start) >= (uint32_t)timeout)
            {
                g_lcd_wait_to_cnt++;
                return false;
            }
        }
        portDelayus(1);
    }
    return true;
}

bool driverWaitFalseF(bool (*f)(), TickType_t timeout)
{
    uint32_t start = portBoardGetTime_us();
    while(((*f)()) == true)
    {
        if(timeout != portMAX_DELAY)
        {
            if((portBoardGetTime_us() - start) >= (uint32_t)timeout)
            {
                g_lcd_wait_to_cnt++;
                return false;
            }
        }
        portDelayus(1);
    }
    return true;
}

void boardInit(void)
{
    INFO("portBoardInit\n");
    
    CLKCtrlInit();

    

    portBoardInit();

    uartInit();
    
    IRQInit();
    
    MTD_InterfaceInit();
    
    Display_InterfaceInit();
    
    portKeyboardGPIOInit();

    
    rtc_init();

    
#ifdef ENABLE_AUIDIOOUT
    stmp_audio_init();
#endif
}

 
