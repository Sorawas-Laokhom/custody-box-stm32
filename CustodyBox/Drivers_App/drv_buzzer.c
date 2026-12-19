/**
 * @file    drv_buzzer.c
 * @brief   Register-level TIM3 PWM driver for a passive buzzer (no HAL).
 *
 * Clock: 16 MHz HSI, APB1 prescaler 1, so the timer runs at 16 MHz.
 * PSC = 15 gives a 1 MHz count, which makes the arithmetic direct:
 *
 *     ARR  = 1 000 000 / f - 1        (period, in microseconds minus one)
 *     CCR3 = (ARR + 1) / 2            (50 % duty, the loudest square wave)
 */

#include "drv_buzzer.h"
#include "stm32f4xx.h"

#define BUZZER_PIN        ((uint32_t)0U)      /* PB0                      */
#define BUZZER_AF2        ((uint32_t)2U)      /* AF2 = TIM3 on PB0        */
#define MODE_ALTERNATE    ((uint32_t)0x02U)
#define FIELD_2BIT_MASK   ((uint32_t)0x03U)
#define FIELD_4BIT_MASK   ((uint32_t)0x0FU)

#define TIM3_PRESCALER    ((uint32_t)15U)     /* 16 MHz / 16 = 1 MHz      */
#define TICKS_PER_SECOND  ((uint32_t)1000000U)

/* OCxM = 110: PWM mode 1, output high while CNT < CCR. */
#define OC_MODE_PWM1      ((uint32_t)0x06U)

void drv_buzzer_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN;
    RCC->APB1ENR |= RCC_APB1ENR_TIM3EN;

    /* PB0 to alternate function 2, so TIM3_CH3 drives the pin directly. */
    GPIOB->MODER  &= ~(FIELD_2BIT_MASK << (BUZZER_PIN * 2U));
    GPIOB->MODER  |=  (MODE_ALTERNATE  << (BUZZER_PIN * 2U));
    GPIOB->AFR[0] &= ~(FIELD_4BIT_MASK << (BUZZER_PIN * 4U));
    GPIOB->AFR[0] |=  (BUZZER_AF2      << (BUZZER_PIN * 4U));

    TIM3->CR1 = 0U;
    TIM3->PSC = TIM3_PRESCALER;
    TIM3->ARR = 999U;                         /* placeholder: 1 kHz      */
    TIM3->CCR3 = 0U;                          /* 0 % duty = silent       */

    /* Channel 3 lives in CCMR2 (channels 3 and 4), low byte.
     * OC3PE buffers CCR3 so a new duty value takes effect at the next
     * update event, never halfway through a period.                     */
    TIM3->CCMR2 &= ~(TIM_CCMR2_OC3M | TIM_CCMR2_CC3S);
    TIM3->CCMR2 |= (OC_MODE_PWM1 << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE;

    TIM3->CCER |= TIM_CCER_CC3E;              /* connect channel to pin  */

    /* ARPE buffers ARR the same way. Without it, shortening the period
     * while CNT is already past the new ARR makes the counter run all the
     * way to 65535 first, which is heard as a click between notes.       */
    TIM3->CR1 |= TIM_CR1_ARPE;

    TIM3->EGR = TIM_EGR_UG;
    TIM3->CR1 |= TIM_CR1_CEN;
}

void drv_buzzer_tone(uint16_t freq_hz)
{
    if ((freq_hz < DRV_BUZZER_FREQ_MIN) || (freq_hz > DRV_BUZZER_FREQ_MAX))
    {
        /* Out of range, including 0, means silence. Holding the output low
         * with 0 % duty is quieter than stopping the timer, which could
         * freeze the pin high and leave the buzzer drawing current.      */
        TIM3->CCR3 = 0U;
    }
    else
    {
        const uint32_t period = TICKS_PER_SECOND / (uint32_t)freq_hz;

        TIM3->ARR = period - 1U;

#if (DRV_BUZZER_ACTIVE == 1)
        /* Active buzzer: hold the pin high for the whole note. In PWM mode 1
         * a compare value above ARR keeps the output permanently high, so
         * the same timer path gives plain on/off without a second mode.  */
        TIM3->CCR3 = period + 1U;
#else
        TIM3->CCR3 = period / 2U;
#endif
    }
}
