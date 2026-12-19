/**
 * @file    drv_timer.h
 * @brief   32-bit free-running microsecond timebase built on TIM5.
 *
 * Every timing decision in the project (knock intervals, the 10 s auto-relock,
 * the 30 s lockout, the 3 s long press, the 50 ms dead-time) is derived from
 * this single counter. One clock source means no two software counters can
 * ever disagree, and no interrupt is needed to keep time.
 */

#ifndef DRV_TIMER_H
#define DRV_TIMER_H

#include <stdint.h>
#include <stdbool.h>

/** Convenience conversions, kept here so the Application never writes raw µs. */
#define DRV_TIMER_MS(x)   ((uint32_t)(x) * 1000UL)
#define DRV_TIMER_SEC(x)  ((uint32_t)(x) * 1000000UL)

/**
 * @brief Start the free-running counter.
 * @note  Must be called once, before any other drv_timer function.
 */
void drv_timer_init(void);

/**
 * @brief Read the current timestamp.
 * @return microseconds since drv_timer_init(), wrapping every ~71.6 minutes.
 */
uint32_t drv_timer_now_us(void);

/**
 * @brief Microseconds elapsed since a previously captured timestamp.
 * @note  Unsigned subtraction stays correct across the counter wrap.
 */
uint32_t drv_timer_elapsed_us(uint32_t start_us);

/**
 * @brief Non-blocking timeout test.
 * @return true once timeout_us have passed since start_us.
 */
bool drv_timer_is_expired(uint32_t start_us, uint32_t timeout_us);

/**
 * @brief Blocking delay.
 * @warning Start-up and bring-up tests only. A blocking delay inside the main
 *          loop would stall knock detection and starve the watchdog.
 */
void drv_timer_delay_us(uint32_t delay_us);

#endif /* DRV_TIMER_H */
