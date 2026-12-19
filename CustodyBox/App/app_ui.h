/**
 * @file    app_ui.h
 * @brief   Turns lock state into LEDs and the 7-segment digit.
 *
 * PRESENTATION LAYER. Nothing here decides anything: it reads what the FSM
 * reports and renders it. Keeping it separate means the blink patterns can be
 * redesigned, or an OLED added, without editing a single transition.
 *
 * Why the 7-segment and not only the future OLED: updating the OLED means
 * pushing several milliseconds of I2C traffic, which must not happen while a
 * rhythm is being timed. A digit is one GPIO write and is safe at any moment,
 * so the live knock counter lives here and the detail goes on the OLED once
 * the sequence is over.
 */

#ifndef APP_UI_H
#define APP_UI_H

#include <stdint.h>
#include <stdbool.h>
#include "fsm_lock.h"
#include "threat_monitor.h"

/** @brief Clear all indicators. */
void app_ui_init(void);

/** @brief Follow a state change. */
void app_ui_on_state(fsm_state_t state);

/** @brief Show the live knock counter. */
void app_ui_on_knock(uint8_t count);

/** @brief Brief confirmation that an attempt succeeded or failed. */
void app_ui_on_result(bool granted);

/**
 * @brief Drive blinking and countdowns. Call every main loop iteration.
 * @param now_us       current timebase reading.
 * @param remaining_s  seconds left on the FSM timer, 0 if none.
 */
void app_ui_task(uint32_t now_us, uint8_t remaining_s);

/** @brief Show the threat level on the red LED while locked and idle. */
void app_ui_set_threat(threat_level_t level);

#endif /* APP_UI_H */
