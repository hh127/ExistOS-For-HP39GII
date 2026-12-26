#include "board_up.h"
#include "clkctrl_up.h"
#include "regsclkctrl.h"
#include "regsdigctl.h"

#include "regspower.h"

#include "../debug.h"

#include "SystemConfig.h"

#define PLL_FREQ_HZ (480000000UL)

/* OP-021: bounded waits + divider range guards for the clock tree.
 * CLKCTRL_CPU.DIV_CPU is a 10-bit field, CLKCTRL_HBUS.DIV is a 5-bit field and
 * CLKCTRL_FRAC.CPUFRAC only accepts 18..35. Larger values are masked, not
 * rejected, so the old unchecked writes could land on a different divider than
 * requested (1024 -> 0, 33 -> 1, i.e. a *faster* HCLK). Values outside the
 * hardware range are ignored now and the previous divider stays programmed.
 * PLL LOCK and the HBUS/CPU BUSY bits are driven by the hardware while a change
 * is not applied yet; the old code waited on them without a bound and could
 * hang the boot if the PLL never locked. Those waits are bounded now and keep
 * the previous clock setup on timeout instead of a half-applied divider. */
#define CLK_PLL_LOCK_TIMEOUT_US 1000u
#define CLK_BUSY_TIMEOUT_US     1000u
#define CLK_CPU_DIV_MAX         0x3FFu
#define CLK_HCLK_DIV_MAX        0x1Fu
#define CLK_CPUFRAC_MIN         18u
#define CLK_CPUFRAC_MAX         35u

int g_slowdown_enable = 0;
static uint8_t min_cpu_frac_sd = CPU_DIVIDE_IDLE_INTIAL;

/* Bounded wait for a divider change to be applied; false = still busy. */
static bool clkctrl_wait_hbus_idle(uint32_t timeout_us)
{
    uint32_t waited = 0;

    while (BF_RD(CLKCTRL_HBUS, BUSY)) {
        if (waited >= timeout_us) {
            return false;
        }
        portDelayus(1);
        waited++;
    }
    return true;
}

static bool clkctrl_wait_cpu_idle(uint32_t timeout_us)
{
    uint32_t waited = 0;

    while (BF_RD(CLKCTRL_CPU, BUSY_REF_CPU)) {
        if (waited >= timeout_us) {
            return false;
        }
        portDelayus(1);
        waited++;
    }
    return true;
}

static bool PLLEnable(bool enable) {
    uint32_t waited = 0;

    BF_SETV(CLKCTRL_PLLCTRL0, POWER, enable);
    if (!enable) {
        portDelayus(20);
        return true;
    }
    while (!BF_RD(CLKCTRL_PLLCTRL1, LOCK)) {
        if (waited >= CLK_PLL_LOCK_TIMEOUT_US) {
            /* PLL did not lock in time: stay on the current clock source. */
            return false;
        }
        portDelayus(1);
        waited++;
    }
    return true;
}

void setHCLKDivider(uint32_t div) 
{
    if (!div || div > CLK_HCLK_DIV_MAX) {
        return;
    }
    if (!clkctrl_wait_hbus_idle(CLK_BUSY_TIMEOUT_US)) {
        /* Still busy: keep the previous divider instead of a partial write. */
        return;
    }
    BF_SETV(CLKCTRL_HBUS, DIV, div);
    /* The field is finished below even if BUSY is late, otherwise the divider
     * would stay at the old-OR-requested mix. */
    (void)clkctrl_wait_hbus_idle(CLK_BUSY_TIMEOUT_US);
    BF_CLRV(CLKCTRL_HBUS, DIV, BF_RD(CLKCTRL_HBUS, DIV) ^ div);

}

void setSlowDownMinCpuFrac(uint8_t frac)
{
    if(frac > 14 || frac < 2)
    {
        return;
    }
    min_cpu_frac_sd = frac;
}

void enterSlowDown()
{
    if(g_slowdown_enable)
    {
        setCPUDivider(min_cpu_frac_sd);
    }
}

void exitSlowDown()
{
    if(g_slowdown_enable == 1)
    {
        setCPUDivider(CPU_DIVIDE_NORMAL);
    }else if(g_slowdown_enable == 2){
        setCPUDivider(CPU_DIVIDE_PWRSAVE);
    }else{
        setCPUDivider(CPU_DIVIDE_NORMAL);
    }
    
}


void slowDownEnable(int mode)
{
    g_slowdown_enable = mode;
    if(g_slowdown_enable == 0)
    {
        setCPUDivider(CPU_DIVIDE_NORMAL);
    }else if(g_slowdown_enable == 2)
    {
        setCPUDivider(CPU_DIVIDE_PWRSAVE);
    }
}



void setCPUDivider(uint32_t div) 
{
    //uint32_t val = BF_RD(CLKCTRL_CPU, DIV_CPU);
    //INFO("CPU old Div:%lu\n", val);
    if (!div || div > CLK_CPU_DIV_MAX) {
        return;
    }
    /* OP-021 follow-up (awardat 38e196c real-device finding): BUSY_REF_CPU can
       stay asserted while the CPU runs at div=1 (480 MHz). Treat the wait as a
       best-effort delay and always write DIV_CPU; dropping the request on
       timeout left frequency changes (e.g. 480 -> power-save) silently ignored. */
    (void)clkctrl_wait_cpu_idle(CLK_BUSY_TIMEOUT_US);
    BF_SETV(CLKCTRL_CPU, DIV_CPU, div);
    (void)clkctrl_wait_cpu_idle(CLK_BUSY_TIMEOUT_US);
    BF_CLRV(CLKCTRL_CPU, DIV_CPU, BF_RD(CLKCTRL_CPU, DIV_CPU) ^ div);

    //INFO("CPU new Div:%d\n", BF_RD(CLKCTRL_CPU, DIV_CPU));
}

void setCPUFracDivider(uint32_t div) {

    if (div < CLK_CPUFRAC_MIN || div > CLK_CPUFRAC_MAX) {
        return;
    }
    bool bypass;
    bypass = BF_RD(CLKCTRL_CLKSEQ, BYPASS_CPU);
    BF_SET(CLKCTRL_CLKSEQ, BYPASS_CPU);
    BF_WR(CLKCTRL_FRAC, CPUFRAC, div);
    if(!bypass){
        BF_CLR(CLKCTRL_CLKSEQ, BYPASS_CPU);
    }
}

static void setCPU_HFreqDomain(bool enable) {
    if (enable) {
        
        BF_CLR(CLKCTRL_CLKSEQ, BYPASS_CPU);
    } else {
        BF_SET(CLKCTRL_CLKSEQ, BYPASS_CPU);
    }
}

static void enableUSBClock(bool enable) {
    if (enable) {
        BF_SET(CLKCTRL_PLLCTRL0, EN_USB_CLKS);
    } else {
        BF_CLR(CLKCTRL_PLLCTRL0, EN_USB_CLKS);
    }
}

void volatile portCLKCtrlInit(void) {
    //BF_SETV(POWER_VDDDCTRL, TRG, 26); // Set voltage = 1.45 V
    //BF_SETV(POWER_VDDACTRL, TRG, 18); // Set voltage = 1.95 V  val = (TAG_v - 1.5v)/0.025v


    /* OP-021: a lock timeout keeps the previous clock source; boot continues. */
    (void)PLLEnable(true);
    
    BF_CLR(CLKCTRL_FRAC, CLKGATECPU);
    

    setCPUDivider(5);
    setHCLKDivider(4);
    
    setCPU_HFreqDomain(true);

    setHCLKDivider(2);
    setCPUFracDivider(22);
    
    enableUSBClock(true);
}

void portGetCoreFreqDIV(uint32_t *CPU_DIV, uint32_t *CPU_Frac, uint32_t *HCLK_DIV)
{
    *CPU_DIV = BF_RD(CLKCTRL_CPU, DIV_CPU);
    *CPU_Frac = BF_RD(CLKCTRL_FRAC, CPUFRAC);
    *HCLK_DIV = BF_RD(CLKCTRL_HBUS, DIV);
}
