/**
 * @file    drv_buzzer.h
 * @brief   Passive buzzer on PB0, driven by TIM3 channel 3 PWM.
 *
 * A passive buzzer has no oscillator of its own: it sounds at whatever
 * frequency it is driven with. That is why it needs a timer, and why it gets
 * a timer to itself. Every channel of one timer shares the same period, so a
 * buzzer that changes pitch on every note cannot share a timer with a servo
 * that must stay at exactly 50 Hz.
 */

#ifndef DRV_BUZZER_H
#define DRV_BUZZER_H

#include <stdint.h>

/**
 * Buzzer type fitted to the board.
 *
 *   0 = PASSIVE : no oscillator inside; pitch follows the PWM frequency.
 *   1 = ACTIVE  : has its own oscillator and one fixed pitch; it only needs
 *                 to be switched on and off. Driving it with a chopped PWM
 *                 still makes sound, but a rough one, because its internal
 *                 oscillator keeps losing power thousands of times a second.
 *
 * PASSIVE mode is the safe default: it produces sound from BOTH kinds.
 * ACTIVE mode would leave a passive buzzer silent (DC only gives one click),
 * so switch to 1 only after confirming the part really is active.
 */
#ifndef DRV_BUZZER_ACTIVE
#define DRV_BUZZER_ACTIVE     (0)
#endif

/** Audible range accepted by drv_buzzer_tone(). */
#define DRV_BUZZER_FREQ_MIN   ((uint16_t)100U)
#define DRV_BUZZER_FREQ_MAX   ((uint16_t)10000U)

/** @brief Configure PB0 and TIM3, buzzer silent. */
void drv_buzzer_init(void);

/**
 * @brief Sound a square wave at the given frequency.
 * @param freq_hz  100..10000 to play, 0 to silence.
 *
 * Returns immediately; the timer keeps the tone going with no CPU at all.
 */
void drv_buzzer_tone(uint16_t freq_hz);

#endif /* DRV_BUZZER_H */
