/**
 * @file    drv_iwdg.c
 * @brief   Register-level IWDG driver (CMSIS only, no HAL).
 *
 * LSI is nominally 32 kHz. Prescaler /32 gives one count per millisecond,
 * so RLR holds the timeout in milliseconds directly (maximum 4095).
 * LSI tolerance on the F411 is wide (roughly 17-47 kHz), so the real timeout
 * can be about half to one and a half times the nominal value; the margin in
 * CFG_IWDG_TIMEOUT_MS accounts for that.
 */

#include "drv_iwdg.h"
#include "stm32f4xx.h"

#define IWDG_KEY_START    ((uint32_t)0xCCCCU)
#define IWDG_KEY_UNLOCK   ((uint32_t)0x5555U)
#define IWDG_KEY_RELOAD   ((uint32_t)0xAAAAU)
#define IWDG_PR_DIV32     ((uint32_t)0x03U)   /* 1 count per ms   */
#define IWDG_PR_DIV64     ((uint32_t)0x04U)   /* 1 count per 2 ms */
#define IWDG_RLR_MAX      ((uint32_t)0x0FFFU)

bool drv_iwdg_caused_reset(void)
{
    const bool by_wdg = ((RCC->CSR & RCC_CSR_IWDGRSTF) != 0U);

    /* Reset flags are sticky across resets until cleared explicitly;
     * without clearing, every later reset would still look like this one. */
    RCC->CSR |= RCC_CSR_RMVF;

    return by_wdg;
}

/* PR/RLR updates are clocked by LSI, which only runs once the watchdog is
 * started; waiting for PVU/RVU before that would never finish.          */
static bool started = false;

/** @brief Load prescaler and reload for a timeout; the counter is reloaded. */
static void load_timeout(uint32_t timeout_ms)
{
    uint32_t prescaler = IWDG_PR_DIV32;
    uint32_t reload    = timeout_ms;

    /* Above 4095 ms the /32 prescaler runs out of reload range, so switch
     * to /64, where one count is 2 ms (maximum about 8.2 s).             */
    if (reload > IWDG_RLR_MAX)
    {
        prescaler = IWDG_PR_DIV64;
        reload    = timeout_ms / 2U;
    }

    if (reload == 0U)
    {
        reload = 1U;
    }
    else if (reload > IWDG_RLR_MAX)
    {
        reload = IWDG_RLR_MAX;
    }
    else
    {
        /* in range */
    }

    /* Reload first, with the OLD settings, so the change itself can never
     * be what trips the watchdog.                                       */
    IWDG->KR  = IWDG_KEY_RELOAD;
    IWDG->KR  = IWDG_KEY_UNLOCK;     /* allow writes to PR and RLR        */
    IWDG->PR  = prescaler;
    IWDG->RLR = reload;

    /* PR and RLR cross into the LSI clock domain; the update is finished
     * when the busy flags clear. Bounded: a few LSI cycles.             */
    while ((IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) != 0U)
    {
        /* wait */
    }

    IWDG->KR = IWDG_KEY_RELOAD;
}

void drv_iwdg_start(uint32_t timeout_ms)
{
    /* Freeze the watchdog while the core is halted by the debugger, or
     * every breakpoint would end in a reset.                            */
    DBGMCU->APB1FZ |= DBGMCU_APB1_FZ_DBG_IWDG_STOP;

    IWDG->KR = IWDG_KEY_START;       /* starts LSI and the counter        */
    started  = true;
    load_timeout(timeout_ms);
}

void drv_iwdg_set_timeout(uint32_t timeout_ms)
{
    if (started)
    {
        load_timeout(timeout_ms);
    }
}

void drv_iwdg_kick(void)
{
    IWDG->KR = IWDG_KEY_RELOAD;
}
