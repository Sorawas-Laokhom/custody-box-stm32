/**
 * @file    app_profile.c
 * @brief   The profile table. Every number here is a rule, see app_profile.h.
 *
 * Numbers are chosen so each rule can be shown on the bench: a finger on
 * the NTC reaches 31-34 C within seconds, tapping the table fast for two
 * seconds is one shock, and lifting the cover off the LDR opens the lid.
 * Every profile: one wrong rhythm locks out while the threat is ALERT.
 */

#include "app_profile.h"
#include "app_config.h"

static const app_profile_t table[APP_PROFILE_COUNT] =
{
    /* GENERAL: safe 15-32 C, BROKEN after 60 s outside. */
    {
        "GENERAL",   "Temp 15-32 C",      "3 tries, siren",
        true,  CFG_TEMP_LO_dC, CFG_TEMP_HI_dC, CFG_TEMP_LIMIT_S,
        0U, 0U,
        CFG_PTS_LIGHT_JUMP, CFG_FAIL_LIMIT
    },

    /* MEDICINE: "store below 30 C, protect from light". BROKEN after 20 s
     * above 30 C (a finger on the NTC does it); WARN once the light dose
     * reaches 30 s. Light and heat together count double: both speed up
     * how fast a drug breaks down (NTC + LDR, see custody_monitor.c). */
    {
        "MEDICINE",  "Temp <=30 C, 20 s",  "Light max 30 s",
        true,  20, 300, 20U,
        30U, 0U,
        CFG_PTS_LIGHT_JUMP, CFG_FAIL_LIMIT
    },

    /* FRAGILE: glass, boards, lab samples. Temperature does not matter;
     * three shocks mean it may be damaged, even with nobody breaking in
     * (the idea of a ShockWatch label).                                */
    {
        "FRAGILE",   "Temp not watched",  "3 shocks = WARN",
        false, CFG_TEMP_LO_dC, CFG_TEMP_HI_dC, CFG_TEMP_LIMIT_S,
        0U, 3U,
        CFG_PTS_LIGHT_JUMP, CFG_FAIL_LIMIT
    },

    /* VALUABLES: cash, documents, evidence. Sudden light while sealed is
     * a break-in on its own (80 points = the BREACH line, no second
     * sensor needed) and two wrong rhythms lock out. No lockout after a
     * break-in: the box is already open, a lockout would protect nothing
     * and only keep the owner from switching the alarm off.          */
    {
        "VALUABLES", "Light = BREACH",    "2 tries, siren",
        false, CFG_TEMP_LO_dC, CFG_TEMP_HI_dC, CFG_TEMP_LIMIT_S,
        0U, 0U,
        CFG_THREAT_BREACH, 2U
    }
};

static uint8_t active = (uint8_t)PROFILE_GENERAL;

void app_profile_set(uint8_t id)
{
    active = (id < APP_PROFILE_COUNT) ? id : (uint8_t)PROFILE_GENERAL;
}

uint8_t app_profile_id(void)
{
    return active;
}

const app_profile_t *app_profile(void)
{
    return &table[active];
}

const app_profile_t *app_profile_get(uint8_t id)
{
    return &table[(id < APP_PROFILE_COUNT) ? id : 0U];
}
