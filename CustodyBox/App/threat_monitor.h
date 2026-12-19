/**
 * @file    threat_monitor.h
 * @brief   Sensor fusion: piezo + LDR + wrong rhythms -> threat level.
 *
 * APPLICATION LAYER. Each sensor on its own is a weak witness:
 *
 *   LDR alone    room light switched on looks like a lid being opened
 *   piezo alone  a bumped table, or carrying the box, looks like forcing it
 *
 * This module turns their observations into EVIDENCE POINTS, adds a bonus
 * when the two different sensors agree within a few seconds, lets the total
 * decay, and maps it onto three levels:
 *
 *     CALM  <-->  ALERT  ---->  BREACH (latched)
 *
 *   ALERT   someone is at the box: one wrong rhythm is now a lockout
 *   BREACH  the lid has really been opened by force: siren, the custody
 *           record says BROKEN. Needs LDR evidence; vibration alone tops
 *           out at ALERT. Ends only when the owner opens with the key.
 *
 * Temperature is not threat evidence: heat damages the contents but is
 * not a break-in. It lives in the custody record instead.
 */

#ifndef THREAT_MONITOR_H
#define THREAT_MONITOR_H

#include <stdint.h>
#include <stdbool.h>

typedef enum
{
    THREAT_CALM   = 0,
    THREAT_ALERT  = 1,
    THREAT_BREACH = 2
} threat_level_t;

typedef enum
{
    EV_SHAKE      = 0,   /* piezo: burst of peaks faster than any rhythm  */
    EV_DENIED     = 1,   /* wrong rhythm knocked                          */
    EV_LIGHT_JUMP = 2,   /* LDR: sudden rise while sealed                 */
    EV_LIGHT_HOLD = 3,   /* LDR: still bright, repeated every interval    */
    EV_FUSION     = 4,   /* bonus: piezo and LDR agreed in time           */
    EV_COUNT      = 5
} threat_evidence_t;

/** One thing worth reporting: points added, or a level change. */
typedef struct
{
    bool              is_level_change;
    threat_evidence_t evidence;     /* valid when !is_level_change */
    uint8_t           points;       /* valid when !is_level_change */
    threat_level_t    from;         /* valid when is_level_change  */
    threat_level_t    to;
    uint8_t           score;        /* score after the event       */
} threat_note_t;

/** @brief Start at CALM, guarding, with an empty score. */
void threat_init(uint32_t now_us);

/**
 * @brief Owner absent (true) or present (false). While the owner is at the
 *        box, light and vibration are expected: evidence is ignored and
 *        the level returns to CALM (this is also what ends BREACH).
 */
void threat_set_guarding(bool guarding, uint32_t now_us);

/**
 * @brief One piezo peak the lock did not cause itself.
 * @param lid_closed  LDR says the lid is shut (dark).
 * @return true when it completed a SHAKE (box shaken or struck). Detected
 *         in every state so custody can count shocks.
 *
 * TRANSIT OR BREAK-IN: the piezo says a force hit the box, the LDR says
 * what it was. A shake in the dark is the box being carried: no threat
 * points (the vibration is still remembered for the fusion bonus, so a
 * lid that opens within 5 s turns it into prying). A shake with light
 * coming in is someone working on the lid: +CFG_PTS_SHAKE.
 */
bool threat_on_vibration(uint32_t now_us, bool lid_closed);

/**
 * @brief The owner answered the alarm with the key (T18): score to zero,
 *        level CALM, still guarding. The custody record keeps the
 *        evidence.
 */
void threat_clear(uint32_t now_us);

/** @brief Add one piece of evidence. */
void threat_on_evidence(threat_evidence_t evidence, uint32_t now_us);

/** @brief Decay and level evaluation. Call every main loop. */
void threat_task(uint32_t now_us);

/** @brief Pop the oldest note for the log. */
bool threat_pop_note(threat_note_t *note);

threat_level_t threat_level(void);
uint8_t        threat_score(void);

const char *threat_level_name(threat_level_t level);
const char *threat_evidence_name(threat_evidence_t evidence);

#endif /* THREAT_MONITOR_H */
