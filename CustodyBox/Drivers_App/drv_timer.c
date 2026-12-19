/**
 * @file    drv_timer.c
 * @brief   Register-level TIM5 driver (CMSIS only, no HAL).
 *
 * Why TIM5: on the STM32F411RE only TIM2 and TIM5 have a 32-bit counter.
 * TIM2 is reserved to trigger the ADC, so TIM5 becomes the system timebase.
 * A 16-bit timer ticking at 1 MHz would wrap every 65.5 ms, far shorter than
 * the 30 s lockout this project has to measure.
 *
 * Clock assumption: the MCU runs from the 16 MHz HSI after reset and no PLL
 * or bus prescaler is configured, so the timer input clock is 16 MHz.
 */

#include "drv_timer.h"
#include "stm32f4xx.h"

/* 16 MHz / (PSC + 1) = 1 MHz  ->  one count = 1 microsecond */
#define TIM5_PRESCALER  ((uint32_t)15U)

/* Free-running: let the counter use its whole 32-bit range before wrapping. */
#define TIM5_AUTORELOAD ((uint32_t)0xFFFFFFFFU)

void drv_timer_init(void)
{
    /* TIM5 sits on APB1; without this clock every register write is ignored. */
    RCC->APB1ENR |= RCC_APB1ENR_TIM5EN;

    TIM5->CR1 = 0U;                 /* stop the counter while reconfiguring   */
    TIM5->PSC = TIM5_PRESCALER;     /* divide 16 MHz down to 1 MHz            */
    TIM5->ARR = TIM5_AUTORELOAD;    /* wrap at 2^32 - 1                       */
    TIM5->CNT = 0U;

    /* PSC is buffered through a shadow register and only takes effect at the
     * next update event. Forcing UG here loads it immediately, so the very
     * first timestamp is already at the correct 1 MHz rate.                 */
    TIM5->EGR = TIM_EGR_UG;

    /* UG also raised the update interrupt flag. No interrupt is enabled for
     * TIM5, but the flag is cleared to leave the peripheral in a clean state. */
    TIM5->SR = 0U;

    TIM5->CR1 |= TIM_CR1_CEN;       /* start counting                         */
}

uint32_t drv_timer_now_us(void)
{
    /* A single 32-bit read of CNT is atomic on Cortex-M4: no interrupt can
     * split it, so no critical section is required here.                    */
    return TIM5->CNT;
}

uint32_t drv_timer_elapsed_us(uint32_t start_us)
{
    /* Unsigned arithmetic wraps modulo 2^32, which is exactly what is needed.
     * Example: start = 0xFFFFFFF0, now = 0x00000005
     *          0x00000005 - 0xFFFFFFF0 = 0x15 = 21 us, the correct answer.  */
    return (uint32_t)(TIM5->CNT - start_us);
}

bool drv_timer_is_expired(uint32_t start_us, uint32_t timeout_us)
{
    return (drv_timer_elapsed_us(start_us) >= timeout_us);
}

void drv_timer_delay_us(uint32_t delay_us)
{
    const uint32_t start = TIM5->CNT;

    while ((uint32_t)(TIM5->CNT - start) < delay_us)
    {
        /* Busy wait. Used only during bring-up, never inside the main loop. */
    }
}
