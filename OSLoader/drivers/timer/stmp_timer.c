

#include "hw_irq.h"
#include "timer_up.h"
#include <stdint.h>
#include "interrupt_up.h"

#include "regsclkctrl.h"
#include "regstimrot.h"

#include "../debug.h"

static uint32_t timer0ReloadVal;
static uint32_t timer1ReloadVal;
/* OP-022: timer 0/1 count the 32.768 kHz XTAL (portTimerInit() selects
 * BV_TIMROT_TIMCTRLn_SELECT__32KHZ_XTAL), so one 32 kHz clock is
 * 1/32768 s = 30.5176 us. The old "us / 32" used the wrong clock rate
 * (32 kHz instead of 32.768 kHz) and truncated (1000 us -> 31). Combined with
 * the wrap semantics below that made the tick 32 clocks = 976.56 us, i.e.
 * +2.4% fast (EmuGII measured 976.60 us / 1023.96 Hz). The ideal length is
 * 1000 us / 30.5176 us = 32.768 clocks, rounded to 33; a period of N clocks
 * is programmed as FIXED_COUNT = N - 1 (the counter holds zero for one clock
 * before wrapping, matching the EmuGII TIMROT model: stmp3770_timer.c "Wrap
 * after one period at 0 in periodic mode"), so the reload becomes 32 =>
 * 33 clocks = 1007.08 us (-0.70%), below 1%.
 * Keep this the only place that converts a period to a FIXED_COUNT value. */
#define TIMROT_XTAL_HZ 32768u

void portTimerInit(void)
{

    BF_CLR(TIMROT_ROTCTRL, SFTRST);
    BF_CLR(TIMROT_ROTCTRL, CLKGATE);
    
    BF_SET(TIMROT_ROTCTRL, SFTRST);
    while(BF_RD(TIMROT_ROTCTRL, CLKGATE) == 0)
        ;
    
    BF_CLR(TIMROT_ROTCTRL, SFTRST);
    BF_CLR(TIMROT_ROTCTRL, CLKGATE);
    
    
    BF_WRn(TIMROT_TIMCTRLn, 0, SELECT, BV_TIMROT_TIMCTRLn_SELECT__32KHZ_XTAL);
    BF_WRn(TIMROT_TIMCTRLn, 1, SELECT, BV_TIMROT_TIMCTRLn_SELECT__32KHZ_XTAL);


}



void portAckTimerIRQ(void)
{
    BF_CLRn(TIMROT_TIMCTRLn, 0, IRQ);
    up_TimerTick();
}

bool portEnableTimerIRQ(int timer, bool enable)
{

        BF_CS1n(TIMROT_TIMCTRLn, 0, IRQ_EN, enable);
        portEnableIRQ(HW_IRQ_TIMER0, enable);
        return true;
}

bool portEnableTimer(int timer, bool enable)
{

        if(enable){
            BF_WRn(TIMROT_TIMCOUNTn, 0, FIXED_COUNT, timer0ReloadVal);          
        }else{
            BF_CS1n(TIMROT_TIMCOUNTn, 0, FIXED_COUNT, 0);
        }
        BF_CS1n(TIMROT_TIMCTRLn, 0, RELOAD, enable);
        BF_CS1n(TIMROT_TIMCTRLn, 0, UPDATE, enable);
        return true;
}

bool portSetTimerPeriod(int timer, unsigned int us)
{


        uint32_t counts;

        /* round to nearest clock: (us * 32768 / 1e6) + 0.5 */
        counts = (uint32_t)(((uint64_t)us * TIMROT_XTAL_HZ + 500000u) / 1000000u);
        /* hardware period = counts + 1 clocks: program counts - 1 (clamped) */
        timer0ReloadVal = counts ? counts - 1u : 0u;
        return true;
        

}

int portGetTimerNum(void){
    return 1;
}


int portGetTimer(void){
    return HW_IRQ_TIMER0;
}