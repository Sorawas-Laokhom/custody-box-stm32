/**
 * @file    app_profile.h
 * @brief   Item profiles: what is stored in the box decides how it is guarded.
 *
 * APPLICATION LAYER. The same sensor reading means different things for
 * different contents. A few degrees above 30 C is harmless for cash and
 * ruins a medicine; repeated shaking is "someone carried the box" for
 * documents and "the contents may be broken" for glassware. A profile is
 * one row of constants that tells the custody, threat and lock modules
 * which rules apply.
 *
 * DATA-DRIVEN, NOT IF-ELSE
 * Every rule is a field in a const table (kept in flash, no RAM). The
 * modules read the active row; none of them contains "if MEDICINE then".
 * Adding a profile is adding a row.
 *
 * WHO MAY CHANGE IT
 * Only the owner, from UNLOCKED (FSM state PROFILE_SELECT, T19-T22): the
 * same rule as changing the key. Otherwise a thief could switch a box of
 * medicine to VALUABLES and turn the temperature watch off.
 *
 * The choice is stored in flash next to the key and survives resets; a
 * newly flashed firmware starts again from GENERAL.
 */

#ifndef APP_PROFILE_H
#define APP_PROFILE_H

#include <stdint.h>
#include <stdbool.h>

typedef enum
{
    PROFILE_GENERAL   = 0,
    PROFILE_MEDICINE  = 1,
    PROFILE_FRAGILE   = 2,
    PROFILE_VALUABLES = 3
} profile_id_t;

#define APP_PROFILE_COUNT   ((uint8_t)4U)

typedef struct
{
    const char *name;               /**< "MEDICINE", max 9 characters      */
    const char *rule1;              /**< OLED line, max 20 characters      */
    const char *rule2;              /**< OLED line, max 20 characters      */

    bool        temp_watch;         /**< temperature is part of custody    */
    int16_t     temp_lo_dC;         /**< safe band, tenths of a degree C   */
    int16_t     temp_hi_dC;
    uint16_t    temp_limit_s;       /**< seconds outside band -> BROKEN    */

    uint16_t    light_limit_s;      /**< lid-open seconds -> WARN, 0 = off */
    uint8_t     shock_limit;        /**< shocks -> WARN, 0 = off           */

    uint8_t     pts_light_jump;     /**< threat points for a light jump    */
    uint8_t     fail_limit;         /**< wrong rhythms before LOCKOUT      */
} app_profile_t;

/** @brief Select the active profile. Out-of-range ids fall back to GENERAL. */
void app_profile_set(uint8_t id);

/** @brief Active profile id (0 .. APP_PROFILE_COUNT-1). */
uint8_t app_profile_id(void);

/** @brief Active profile row. Never NULL. */
const app_profile_t *app_profile(void);

/** @brief Any row by id, for the selection screen. Never NULL. */
const app_profile_t *app_profile_get(uint8_t id);

#endif /* APP_PROFILE_H */
