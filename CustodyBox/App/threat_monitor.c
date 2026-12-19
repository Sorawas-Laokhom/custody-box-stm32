/**
 * @file    threat_monitor.c
 * @brief   Evidence score with decay, fusion bonus and a 3-level FSM.
 *
 * SCORE in tenths of a point, so the decay (CFG_THREAT_DECAY_PER_S per
 * second) runs in small steps every 100 ms. Capped at 120 points so a long
 * attack cannot pile up a score that takes minutes to drain.
 *
 * BREACH NEEDS THE LID SENSOR: without LDR evidence inside the fusion
 * window the score stops at BREACH-1. Guessing rhythms can reach ALERT,
 * never BREACH; carrying the box (shakes in the dark) adds nothing.
 *
 * FUSION BONUS: light and vibration within CFG_FUSION_WINDOW_US of each
 * other earn CFG_PTS_FUSION once per window. Prying a lid shakes the box AND
 * lets light in; a lamp or a bumped table produces only one of the two.
 *
 * LEVELS
 *   CALM   -> ALERT   score >= CFG_THREAT_ALERT_ENTER
 *   ALERT  -> CALM    score <  CFG_THREAT_ALERT_EXIT for CFG_THREAT_MIN_DWELL_US
 *   any    -> BREACH  score >= CFG_THREAT_BREACH (latched)
 *   any    -> CALM    owner present (threat_set_guarding(false))
 * Two lines with a gap (hysteresis) stop a score that hovers near one line
 * from toggling the level, the chirp and the lock's fail limit.
 */

#include "threat_monitor.h"
#include "app_config.h"
#include "app_profile.h"
#include <stddef.h>

#define TICK_US          ((uint32_t)100000U)
#define SCORE_MAX_X10    ((uint16_t)1200U)
#define DECAY_PER_TICK   ((uint16_t)CFG_THREAT_DECAY_PER_S)   /* x10 / 10 ticks */

#define SHAKE_RING       ((uint8_t)16U)
#define SHAKE_MASK       ((uint8_t)(SHAKE_RING - 1U))
#define NOTE_QUEUE       ((uint8_t)16U)
#define NOTE_MASK        ((uint8_t)(NOTE_QUEUE - 1U))

static threat_level_t level       = THREAT_CALM;
static uint16_t       score_x10   = 0U;
static bool           guarding    = true;
static uint32_t       tick_ref    = 0U;
static uint32_t       level_since = 0U;

static uint32_t last_vib_us   = 0U;
static bool     have_vib      = false;
static uint32_t last_light_us = 0U;
static bool     have_light    = false;
static uint32_t last_bonus_us = 0U;
static bool     have_bonus    = false;

static uint32_t peak_t[SHAKE_RING];
static uint8_t  peak_head     = 0U;
static uint8_t  peak_filled   = 0U;
static uint32_t last_shake_us = 0U;
static bool     have_shake    = false;

static threat_note_t notes[NOTE_QUEUE];
static uint8_t       note_head = 0U;
static uint8_t       note_tail = 0U;

/* ------------------------------------------------------------------------- */

static uint32_t since(uint32_t ref, uint32_t now)
{
    const uint32_t d = (uint32_t)(now - ref);

    return (d < 0x80000000U) ? d : 0U;
}

static void push_note(const threat_note_t *n)
{
    const uint8_t next = (uint8_t)((note_head + 1U) & NOTE_MASK);

    if (next != note_tail)
    {
        notes[note_head] = *n;
        note_head = next;
    }
}

static void set_level(threat_level_t next, uint32_t now_us)
{
    if (next != level)
    {
        threat_note_t n;

        n.is_level_change = true;
        n.evidence        = EV_COUNT;
        n.points          = 0U;
        n.from            = level;
        n.to              = next;
        n.score           = (uint8_t)(score_x10 / 10U);

        level       = next;
        level_since = now_us;
        push_note(&n);
    }
}

static void evaluate(uint32_t now_us)
{
    if (level == THREAT_BREACH)
    {
        /* latched: only threat_set_guarding(false) leaves BREACH */
    }
    else if (score_x10 >= ((uint16_t)CFG_THREAT_BREACH * 10U))
    {
        set_level(THREAT_BREACH, now_us);
    }
    else if ((level == THREAT_CALM)
             && (score_x10 >= ((uint16_t)CFG_THREAT_ALERT_ENTER * 10U)))
    {
        set_level(THREAT_ALERT, now_us);
    }
    else if ((level == THREAT_ALERT)
             && (score_x10 < ((uint16_t)CFG_THREAT_ALERT_EXIT * 10U))
             && (since(level_since, now_us) >= CFG_THREAT_MIN_DWELL_US))
    {
        set_level(THREAT_CALM, now_us);
    }
    else
    {
        /* hold */
    }
}

static bool light_recent(uint32_t now_us)
{
    return have_light && (since(last_light_us, now_us) <= CFG_FUSION_WINDOW_US);
}

static void add_points(threat_evidence_t ev, uint8_t points, uint32_t now_us)
{
    threat_note_t  n;
    const uint16_t add = (uint16_t)((uint16_t)points * 10U);
    const uint16_t cap = light_recent(now_us)
                       ? SCORE_MAX_X10
                       : (uint16_t)(((uint16_t)CFG_THREAT_BREACH - 1U) * 10U);

    if (score_x10 < cap)
    {
        score_x10 = ((uint16_t)(cap - score_x10) > add) ? (uint16_t)(score_x10 + add) : cap;
    }

    n.is_level_change = false;
    n.evidence        = ev;
    n.points          = points;
    n.from            = level;
    n.to              = level;
    n.score           = (uint8_t)(score_x10 / 10U);
    push_note(&n);
}

static uint8_t points_for(threat_evidence_t ev)
{
    uint8_t p;

    switch (ev)
    {
        case EV_SHAKE:      p = CFG_PTS_SHAKE;                    break;
        case EV_DENIED:     p = CFG_PTS_DENIED;                   break;
        case EV_LIGHT_JUMP: p = app_profile()->pts_light_jump;    break;
        case EV_LIGHT_HOLD: p = CFG_PTS_LIGHT_HOLD;               break;
        case EV_FUSION:     p = CFG_PTS_FUSION;                   break;
        default:            p = 0U;                               break;
    }

    return p;
}

static void check_fusion(uint32_t now_us)
{
    const bool vib_recent   = have_vib && (since(last_vib_us, now_us) <= CFG_FUSION_WINDOW_US);
    const bool bonus_recent = have_bonus && (since(last_bonus_us, now_us) <= CFG_FUSION_WINDOW_US);

    if (vib_recent && light_recent(now_us) && !bonus_recent)
    {
        have_bonus    = true;
        last_bonus_us = now_us;
        add_points(EV_FUSION, CFG_PTS_FUSION, now_us);
    }
}

/* ------------------------------------------------------------------------- */

void threat_init(uint32_t now_us)
{
    level       = THREAT_CALM;
    score_x10   = 0U;
    guarding    = true;
    tick_ref    = now_us;
    level_since = now_us;
    have_vib    = false;
    have_light  = false;
    have_bonus  = false;
    have_shake  = false;
    peak_head   = 0U;
    peak_filled = 0U;
    note_head   = 0U;
    note_tail   = 0U;
}

void threat_set_guarding(bool g, uint32_t now_us)
{
    if (!g)
    {
        /* Owner present: the custody record keeps the evidence. */
        score_x10  = 0U;
        have_vib   = false;
        have_light = false;
        set_level(THREAT_CALM, now_us);
    }

    guarding = g;
}

bool threat_on_vibration(uint32_t now_us, bool lid_closed)
{
    uint8_t i;
    uint8_t recent = 0U;
    bool    shake  = false;

    peak_t[peak_head] = now_us;
    peak_head = (uint8_t)((peak_head + 1U) & SHAKE_MASK);
    if (peak_filled < SHAKE_RING)
    {
        peak_filled++;
    }

    for (i = 0U; i < peak_filled; i++)
    {
        if (since(peak_t[i], now_us) <= CFG_SHAKE_WINDOW_US)
        {
            recent++;
        }
    }

    /* A person knocks at most 9 times with clear gaps; a shaken or struck
     * box rings and re-triggers the detector at its dead-time rate.    */
    if ((recent >= CFG_SHAKE_PEAKS)
        && (!have_shake || (since(last_shake_us, now_us) >= CFG_SHAKE_COOLDOWN_US)))
    {
        have_shake    = true;
        last_shake_us = now_us;
        shake         = true;

        if (!guarding)
        {
            /* owner at the box: custody counts the shock, nothing else */
        }
        else if (lid_closed)
        {
            /* In transit: remembered for fusion, no points on its own. */
            have_vib    = true;
            last_vib_us = now_us;
            check_fusion(now_us);
            evaluate(now_us);
        }
        else
        {
            threat_on_evidence(EV_SHAKE, now_us);
        }
    }

    return shake;
}

void threat_clear(uint32_t now_us)
{
    score_x10  = 0U;
    have_vib   = false;
    have_light = false;
    have_bonus = false;
    set_level(THREAT_CALM, now_us);
}

void threat_on_evidence(threat_evidence_t ev, uint32_t now_us)
{
    if (!guarding || (ev >= EV_FUSION))
    {
        return;
    }

    /* Stamp the sensor first, so a light event lifts the BREACH cap for
     * its own points.                                                 */
    if (ev == EV_SHAKE)
    {
        have_vib    = true;
        last_vib_us = now_us;
    }
    else if ((ev == EV_LIGHT_JUMP) || (ev == EV_LIGHT_HOLD))
    {
        have_light    = true;
        last_light_us = now_us;
    }
    else
    {
        /* EV_DENIED: no fusion partner */
    }

    add_points(ev, points_for(ev), now_us);

    if (ev != EV_DENIED)
    {
        check_fusion(now_us);
    }

    evaluate(now_us);
}

void threat_task(uint32_t now_us)
{
    while (since(tick_ref, now_us) >= TICK_US)
    {
        tick_ref += TICK_US;
        score_x10 = (score_x10 > DECAY_PER_TICK) ? (uint16_t)(score_x10 - DECAY_PER_TICK) : 0U;
    }

    if (guarding)
    {
        evaluate(now_us);
    }
}

bool threat_pop_note(threat_note_t *note)
{
    bool ok = false;

    if ((note != NULL) && (note_tail != note_head))
    {
        *note     = notes[note_tail];
        note_tail = (uint8_t)((note_tail + 1U) & NOTE_MASK);
        ok        = true;
    }

    return ok;
}

threat_level_t threat_level(void)
{
    return level;
}

uint8_t threat_score(void)
{
    return (uint8_t)(score_x10 / 10U);
}

const char *threat_level_name(threat_level_t l)
{
    const char *s;

    switch (l)
    {
        case THREAT_CALM:   s = "CALM";   break;
        case THREAT_ALERT:  s = "ALERT";  break;
        case THREAT_BREACH: s = "BREACH"; break;
        default:            s = "?";      break;
    }

    return s;
}

const char *threat_evidence_name(threat_evidence_t ev)
{
    const char *s;

    switch (ev)
    {
        case EV_SHAKE:      s = "piezo: box shaken";     break;
        case EV_DENIED:     s = "wrong rhythm";          break;
        case EV_LIGHT_JUMP: s = "LDR: light jumped";     break;
        case EV_LIGHT_HOLD: s = "LDR: still bright";     break;
        case EV_FUSION:     s = "BONUS piezo+LDR agree"; break;
        default:            s = "?";                     break;
    }

    return s;
}
