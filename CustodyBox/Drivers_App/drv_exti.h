/**
 * @file    drv_exti.h
 * @brief   Interrupt-driven button input built on EXTI.
 *
 * Why buttons must not be sampled in the main loop:
 * the loop already processes an ADC block every 8 ms and will later push
 * several milliseconds of I2C traffic to the OLED. A button pressed during
 * that window would be answered late, and a short press could be missed
 * entirely. EXTI latches the edge in hardware, so no press is ever lost no
 * matter what the CPU is doing.
 *
 * The driver turns electrical edges into logical events. It decides nothing
 * about the lock: the FSM alone knows whether CANCEL means anything in the
 * current state.
 */

#ifndef DRV_EXTI_H
#define DRV_EXTI_H

#include <stdint.h>
#include <stdbool.h>

/** Logical button events delivered to the Application. */
typedef enum
{
    BTN_EVT_NONE         = 0,
    BTN_EVT_ENROLL_SHORT = 1,   /* tapped: no effect in most states       */
    BTN_EVT_ENROLL_LONG  = 2,   /* held 3 s: enter enrollment (T2)        */
    BTN_EVT_CANCEL       = 3,   /* abort current operation (T11)          */
    BTN_EVT_RESEAL       = 4,   /* lock now and start a new custody round */
    BTN_EVT_CALIB        = 5    /* dump raw samples over UART             */
} drv_exti_event_t;

/**
 * @brief Configure SYSCFG, the EXTI lines and their NVIC channels.
 * @note  Call after drv_gpio_init() (which sets the pins to input pull-up)
 *        and after drv_timer_init() (edges are timestamped from TIM5).
 */
void drv_exti_init(void);

/**
 * @brief Service long-press timing. Call once per main loop iteration.
 *
 * A held button produces no edge, so nothing in the ISR can notice that three
 * seconds have passed. The ISR records when the press started; this function
 * is what turns elapsed time into an event.
 */
void drv_exti_task(void);

/**
 * @brief Pop the oldest pending event.
 * @param event  written only when the function returns true.
 * @return true when an event was waiting.
 */
bool drv_exti_get_event(drv_exti_event_t *event);

#endif /* DRV_EXTI_H */
