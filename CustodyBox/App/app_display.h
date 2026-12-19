/**
 * @file    app_display.h
 * @brief   OLED screens: state, result of an attempt, item menu, report.
 *
 * PRESENTATION LAYER. The 7-segment and LEDs give instant feedback; the OLED
 * explains. Drawing only touches RAM; drv_oled sends one page per loop.
 */

#ifndef APP_DISPLAY_H
#define APP_DISPLAY_H

#include <stdint.h>
#include <stdbool.h>
#include "fsm_lock.h"

/** @brief Clear the screen model. Safe to call without a display. */
void app_display_init(void);

void app_display_on_state(fsm_state_t state);
void app_display_on_knock(uint8_t count);

/**
 * @brief Show the outcome of an attempt, enrollment step or menu choice.
 *        The patterns are COPIED: the FSM builds them on its own stack.
 */
void app_display_on_result(fsm_notify_t kind, const fsm_info_t *info);

/** @brief Something shown changed (threat, lid, siren): redraw soon. */
void app_display_refresh(void);

/** @brief A shock was counted: show it on the locked screen for 3 s. */
void app_display_on_shock(uint32_t now_us);

/**
 * @brief CALIB while locked: custody report on / off (one page). Display
 *        only; a knock, a state change or CFG_REPORT_HOLD_US closes it.
 */
void app_display_show_report(void);

/** @brief Redraw when needed. Call every main loop. */
void app_display_task(uint32_t now_us, uint8_t remaining_s, uint8_t fail_count);

#endif /* APP_DISPLAY_H */
