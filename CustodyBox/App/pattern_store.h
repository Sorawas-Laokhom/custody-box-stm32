/**
 * @file    pattern_store.h
 * @brief   Keep the enrolled knock pattern across power cycles and resets.
 *
 * APPLICATION LAYER, on top of drv_flash and drv_crc.
 *
 * Without this, every power cut or watchdog reset wiped the pattern from
 * RAM, and a box with no pattern cannot be opened by anyone: the owner
 * would have to re-enroll, which (after the ENROLL fix) needs the box open.
 */

#ifndef PATTERN_STORE_H
#define PATTERN_STORE_H

#include <stdbool.h>
#include "knock_analyzer.h"

typedef enum
{
    STORE_LOADED       = 0, /* a valid record was found                     */
    STORE_EMPTY        = 1, /* no record at all: first use                  */
    STORE_CORRUPT      = 2, /* records exist but none passes the CRC check  */
    STORE_NEW_FIRMWARE = 3  /* first start after flashing: key forgotten    */
} store_status_t;

/**
 * @brief Find the newest valid record. Call once at start-up, before the
 *        watchdog is started (a fresh flash erases sector 7: 1-2 s).
 *
 * FIRST START AFTER FLASHING
 * Every newly flashed image starts with NO key, in IDLE_LOCKED, waiting
 * for ENROLL to be held 3 s. Flashing replaces the program that checks
 * the key, so a key enrolled under the old program is not trusted by
 * the new one; for the demo it also means every flash starts clean.
 *
 * How it is detected: the image contains one word that is blank (all
 * ones) as delivered by the programmer. The first start sees it blank,
 * erases the stored key, then programs that word to zero. Later resets
 * and power cycles see zero and load the key normally. Re-flashing,
 * even the identical image, erases that word back to blank.
 */
store_status_t pattern_store_load(knock_pattern_t *out, uint8_t *profile_out);

/**
 * @brief Append a new record (key + item profile). Erases the sector only
 *        when it is full. Changing only the profile also appends a record:
 *        the key is copied unchanged next to the new profile.
 * @return true when the record was written and verified.
 */
bool pattern_store_save(const knock_pattern_t *pattern, uint8_t profile);

/** @brief Records written since the last erase, for the log. */
uint16_t pattern_store_slots_used(void);

#endif /* PATTERN_STORE_H */
