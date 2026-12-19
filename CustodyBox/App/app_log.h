/**
 * @file    app_log.h
 * @brief   Everything the lock prints on UART, in one place.
 *
 * APPLICATION LAYER (presentation). Two views of the same events:
 *   SHOW  (key 'p', default)  one readable line per thing that matters
 *   DEBUG (key 'v')           machine lines for the Web Serial console:
 *                             "[ms] EVENT ...", "TLM key=value ...", "WAV ..."
 */

#ifndef APP_LOG_H
#define APP_LOG_H

#include <stdint.h>
#include <stdbool.h>
#include "fsm_lock.h"
#include "custody_monitor.h"
#include "pattern_store.h"
#include "threat_monitor.h"

typedef enum
{
    LOG_SHOW  = 0,
    LOG_DEBUG = 1
} log_mode_t;

void       app_log_set_mode(log_mode_t mode);
log_mode_t app_log_mode(void);

void app_log_boot(bool by_watchdog, bool oled_found, store_status_t store, uint8_t stored_knocks);
void app_log_fsm(fsm_notify_t kind, const fsm_info_t *info, uint16_t knock_dev);
void app_log_custody(custody_event_t event);
void app_log_threat(const threat_note_t *note);
void app_log_store(bool ok);

/** @brief Siren started (break-in) or stopped by itself. */
void app_log_alarm(bool siren_on);

void app_log_knock_ignored(void);

/** @brief Custody report and detector status (CALIB while locked). */
void app_log_status(void);

void app_log_note(const char *text);

/** @brief One event line: "[ms] NAME text" (debug) or "[NAME] text". */
void app_log_event(const char *name, const char *text);

/** @brief Piezo peak per 8 ms block, batched as "WAV ..." (DEBUG only). */
void app_log_wave(uint16_t peak_dev);

/** @brief "TLM key=value ..." 4 times a second (DEBUG only). */
void app_log_telemetry(uint32_t now_us);

#endif /* APP_LOG_H */
