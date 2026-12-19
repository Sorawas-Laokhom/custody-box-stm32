/**
 * @file    drv_servo.h
 * @brief   Hobby servo on PB7, driven by TIM4 channel 2 at 50 Hz.
 *
 * A servo reads position from pulse WIDTH, repeated every 20 ms:
 *   ~1.0 ms = one end, ~1.5 ms = centre, ~2.0 ms = the other end.
 * The period must stay at 20 ms while only the width changes, which is why
 * the servo owns TIM4 and does not share a timer with the buzzer.
 */

#ifndef DRV_SERVO_H
#define DRV_SERVO_H

#include <stdint.h>

/** Safe pulse range. Driving past the mechanical stops stalls the motor,
 *  which draws its maximum current continuously and heats it up.       */
#define DRV_SERVO_PULSE_MIN_US  ((uint16_t)500U)
#define DRV_SERVO_PULSE_MAX_US  ((uint16_t)2500U)

/**
 * @brief Configure PB7 and TIM4, and move to the given start position.
 * @param start_us  pulse width to output from the very first period.
 *
 * Taking the start position as a parameter matters for fail-secure: the
 * first pulse the servo ever sees after a reset is the LOCKED position,
 * never some default that happens to be open.
 */
void drv_servo_init(uint16_t start_us);

/** @brief Command a new position, clamped to the safe range. */
void drv_servo_set_pulse_us(uint16_t pulse_us);

#endif /* DRV_SERVO_H */
