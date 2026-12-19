/**
 * @file    drv_iwdg.h
 * @brief   Independent watchdog: the hardware half of fail-secure (T14).
 *
 * The IWDG runs from its own 32 kHz RC oscillator (LSI), independent of the
 * main clock. If the firmware hangs, whatever the cause, nothing refreshes
 * the counter and the chip resets. After a reset the FSM starts in
 * IDLE_LOCKED and the servo is driven to LOCKED before anything else runs,
 * so a hang can never leave the box open.
 *
 * Once started, the IWDG cannot be stopped by software. That is deliberate:
 * a watchdog that buggy code could switch off would protect nothing.
 */

#ifndef DRV_IWDG_H
#define DRV_IWDG_H

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief True if the LAST reset was caused by the watchdog. Clears the flag.
 * @note  Call once, early in main(), before anything else can reset.
 */
bool drv_iwdg_caused_reset(void);

/** @brief Start the watchdog with the given timeout (1..8190 ms). */
void drv_iwdg_start(uint32_t timeout_ms);

/** @brief Refresh the counter. Call once per complete main loop iteration. */
void drv_iwdg_kick(void);

/**
 * @brief Change the timeout of a running watchdog (1..8190 ms).
 *
 * Used around a flash sector erase, which freezes the CPU for up to 2 s:
 * longer than the normal timeout, and nothing can kick during it. The
 * caller stretches the timeout, erases, and restores it.
 */
void drv_iwdg_set_timeout(uint32_t timeout_ms);

#endif /* DRV_IWDG_H */
