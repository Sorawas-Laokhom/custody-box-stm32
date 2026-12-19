/**
 * @file    drv_servo.c
 * @brief   Register-level TIM4 PWM driver for a hobby servo (no HAL).
 *
 * Clock: 16 MHz HSI, APB1 prescaler 1. PSC = 15 gives a 1 MHz count, so one
 * count is one microsecond and the compare register holds the pulse width
 * in microseconds directly: CCR2 = 1500 means a 1.5 ms pulse.
 *
 *     ARR = 19 999   ->  20 000 us period  ->  50 Hz
 */

#include "drv_servo.h"
#include "stm32f4xx.h"

#define SERVO_PIN         ((uint32_t)7U)      /* PB7                      */
#define SERVO_AF2         ((uint32_t)2U)      /* AF2 = TIM4 on PB7        */
#define MODE_ALTERNATE    ((uint32_t)0x02U)
#define FIELD_2BIT_MASK   ((uint32_t)0x03U)
#define FIELD_4BIT_MASK   ((uint32_t)0x0FU)

#define TIM4_PRESCALER    ((uint32_t)15U)     /* 1 count = 1 us           */
#define TIM4_PERIOD_US    ((uint32_t)20000U)  /* 50 Hz frame              */

#define OC_MODE_PWM1      ((uint32_t)0x06U)

static uint16_t clamp_pulse(uint16_t pulse_us)
{
    uint16_t p = pulse_us;

    if (p < DRV_SERVO_PULSE_MIN_US)
    {
        p = DRV_SERVO_PULSE_MIN_US;
    }
    else if (p > DRV_SERVO_PULSE_MAX_US)
    {
        p = DRV_SERVO_PULSE_MAX_US;
    }
    else
    {
        /* already in range */
    }

    return p;
}

void drv_servo_init(uint16_t start_us)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN;
    RCC->APB1ENR |= RCC_APB1ENR_TIM4EN;

    TIM4->CR1  = 0U;
    TIM4->PSC  = TIM4_PRESCALER;
    TIM4->ARR  = TIM4_PERIOD_US - 1U;

    /* Load the start position BEFORE the pin is handed to the timer, so
     * that the very first pulse is already the requested one.            */
    TIM4->CCR2 = (uint32_t)clamp_pulse(start_us);

    /* Channel 2 lives in the high byte of CCMR1. */
    TIM4->CCMR1 &= ~(TIM_CCMR1_OC2M | TIM_CCMR1_CC2S);
    TIM4->CCMR1 |= (OC_MODE_PWM1 << TIM_CCMR1_OC2M_Pos) | TIM_CCMR1_OC2PE;

    TIM4->CCER |= TIM_CCER_CC2E;
    TIM4->CR1  |= TIM_CR1_ARPE;
    TIM4->EGR   = TIM_EGR_UG;                 /* latch PSC, ARR and CCR2 */
    TIM4->CR1  |= TIM_CR1_CEN;

    /* Only now switch PB7 to the timer. Doing it earlier would expose the
     * pin while the timer still held reset values, and a servo reads any
     * stray pulse as a position command.                                */
    GPIOB->AFR[0] &= ~(FIELD_4BIT_MASK << (SERVO_PIN * 4U));
    GPIOB->AFR[0] |=  (SERVO_AF2       << (SERVO_PIN * 4U));
    GPIOB->MODER  &= ~(FIELD_2BIT_MASK << (SERVO_PIN * 2U));
    GPIOB->MODER  |=  (MODE_ALTERNATE  << (SERVO_PIN * 2U));
}

void drv_servo_set_pulse_us(uint16_t pulse_us)
{
    /* Buffered by OC2PE: the new width applies from the next 20 ms frame,
     * so the servo never receives a pulse that is half old, half new.    */
    TIM4->CCR2 = (uint32_t)clamp_pulse(pulse_us);
}
