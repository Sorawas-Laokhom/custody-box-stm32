/**
 * @file    custody_monitor.c
 * @brief   Seal by light, temperature time-out-of-band, shocks, verdict.
 *
 * LIGHT EVENTS (while ARMED)
 *   delta = brightness - baseline          how far above the sealed level
 *   rise  = brightness - brightness 200 ms ago
 *
 *   bright     = delta > DELTA_MIN, or the lid reads open (>= LID_OPEN_B)
 *   LIGHT_JUMP : bright and rise > RISE_MIN               (fast path)
 *   LIGHT_HOLD : bright, repeated every CFG_LIGHT_HOLD_US
 *
 *   "or the lid reads open" covers a dim room: a cloth at 1500 and a room
 *   at 2300 is only +800, which alone would never count, yet the lid
 *   sensor already says the box is open.
 *
 *   These are EVIDENCE for threat_monitor, which decides together with the
 *   piezo whether this is a break-in. When it decides so, main.c calls
 *   custody_register_tamper(), which is what puts it on the record.
 *   (History below: the slow-path hole was found when this module still
 *   decided on its own; the HOLD event keeps that hole closed.)
 *
 *   The first design had only the fast path, with a baseline that always
 *   followed the light. That had a hole: open the lid slowly enough and the
 *   rise never qualifies while the baseline creeps up behind the light, so
 *   the delta never qualifies either. The box could be opened silently.
 *   Two changes close it: the baseline now only follows SMALL drift
 *   (|delta| below half the limit), so an opening cannot drag it along,
 *   and a sustained high level is a tamper on its own, however slowly it
 *   was reached. The fast path is kept because it reports a snatch-open
 *   at once instead of a second later.
 *
 *   Verified in simulation: instant open, 10 s slow open and a 100 ms peek
 *   (lid lifted and dropped) are all reported; 60 s of +-150 drift and a
 *   legitimate open while UNLOCKED are not. A reflection or glint changes
 *   brightness far less than an opening and fails the delta test.
 *
 * WHY ARMING EXISTS
 *   Opening the box after a GRANTED unlock floods the sensor with light in
 *   exactly the way a break-in does. The monitor therefore disarms while the
 *   FSM is UNLOCKED and, after relocking, re-arms only once the lid has read
 *   closed for CFG_ARM_SETTLE_US. Without this the owner would be reported
 *   as a burglar every time they used their own box.
 *
 * TEMPERATURE
 *   Every second the reading is outside the item's band adds one second to
 *   temp_out_s. Any second outside = WARN; the item's limit = BROKEN.
 *   It counts in every state (locked, unlocked, lid open or shut), the
 *   same as the light dose, and resets only on a profile change.
 *   Seconds are what a person can check against a label ("not above 30 C
 *   for more than 20 s"), which a degree-seconds integral is not.
 */

#include "custody_monitor.h"
#include "app_config.h"
#include "app_temp.h"
#include "app_profile.h"
#include <stddef.h>

#define RING_SIZE        ((uint8_t)32U)     /* power of two, > window */
#define RING_MASK        ((uint8_t)(RING_SIZE - 1U))
#define TICK_US          ((uint32_t)1000000U)
#define EVT_QUEUE_SIZE   ((uint8_t)8U)
#define EVT_QUEUE_MASK   ((uint8_t)(EVT_QUEUE_SIZE - 1U))

static custody_record_t rec;

static uint16_t ring[RING_SIZE];
static uint8_t  ring_head   = 0U;
static uint8_t  ring_filled = 0U;
static uint32_t baseline_q8 = 0U;   /* baseline with 8 fractional bits */

static uint32_t arming_since = 0U;
static uint32_t closed_since = 0U;
static bool     closed_run   = false;
static uint32_t tick_ref     = 0U;
static bool     high_run     = false;
static uint32_t high_since   = 0U;
static uint32_t next_hold_us = 0U;
static bool     jump_sent    = false;
static bool     lid_closed   = false;   /* unknown at power-up: assume open */

static custody_event_t evt_queue[EVT_QUEUE_SIZE];
static uint8_t         evt_head = 0U;
static uint8_t         evt_tail = 0U;
static bool            heat_light = false;  /* lid open while too warm */
static uint16_t        dark_b     = 0U;     /* last dark level while arming */

/* ------------------------------------------------------------------------- */

static void push(custody_event_t e)
{
    const uint8_t next = (uint8_t)((evt_head + 1U) & EVT_QUEUE_MASK);

    if (next != evt_tail)
    {
        evt_queue[evt_head] = e;
        evt_head = next;
    }
}

/**
 * @brief Re-evaluate the verdict against the ACTIVE profile's limits.
 *
 * Built from the counters of the current item type plus an unanswered
 * break-in. Within one item type it can only get worse (the counters only
 * grow). It gets better in two cases only, both decided by the owner:
 * the key answers the alarm (break-in acknowledged), or a new item type
 * is chosen (its checks start from zero).
 */
static void update_verdict(void)
{
    const app_profile_t     *p = app_profile();
    custody_verdict_t        v = CUSTODY_INTACT;
    uint8_t                  r = 0U;
    const custody_verdict_t  old_v = rec.verdict;
    const uint8_t            old_r = rec.reasons;

    if (rec.breakin_open)
    {
        r |= CUST_R_TAMPER;
    }

    if (p->temp_watch && (rec.temp_out_s > 0U))
    {
        r |= (rec.temp_out_s >= (uint32_t)p->temp_limit_s)
           ? (uint8_t)(CUST_R_TEMP | CUST_R_TEMP_LIMIT)
           : CUST_R_TEMP;
    }

    if ((p->shock_limit > 0U) && (rec.shock_count >= (uint16_t)p->shock_limit))
    {
        r |= CUST_R_SHOCK;
    }

    if ((p->light_limit_s > 0U) && (rec.light_open_s >= (uint32_t)p->light_limit_s))
    {
        r |= CUST_R_LIGHT;
    }

    if ((r & (CUST_R_TAMPER | CUST_R_TEMP_LIMIT)) != 0U)
    {
        v = CUSTODY_BROKEN;
    }
    else if (r != 0U)
    {
        v = CUSTODY_WARN;
    }
    else
    {
        /* intact */
    }

    rec.reasons = r;
    rec.verdict = v;

    if ((v > old_v) || ((r & (uint8_t)~old_r) != 0U))
    {
        push(CUST_EVT_VERDICT);         /* worse, or a new reason: warn */
    }
    else if ((v < old_v) || (r != old_r))
    {
        push(CUST_EVT_CLEARED);         /* better: owner's decision      */
    }
    else
    {
        /* unchanged */
    }
}

/** @brief Zero the checks that belong to one item type. */
static void clear_item_checks(void)
{
    rec.temp_out_s    = 0U;
    rec.temp_max_dC   = -32768;
    rec.temp_min_dC   = 32767;
    rec.temp_out      = false;
    rec.shock_count   = 0U;
    rec.light_open_s  = 0U;
    heat_light        = false;
}

static void arm_seal(uint16_t baseline, uint32_t now_us)
{
    rec.arm         = CUSTODY_ARMED;
    rec.armed_at_us = now_us;
    baseline_q8     = (uint32_t)baseline << 8;
    rec.baseline    = baseline;
    closed_run      = false;
    high_run        = false;
    jump_sent       = false;
    push(CUST_EVT_ARMED);
}

static void start_arming(uint32_t now_us)
{
    rec.arm      = CUSTODY_ARMING;
    arming_since = now_us;
    closed_run   = false;
    high_run     = false;
    jump_sent    = false;
}

/** @brief Fresh record. Called at power-up only. */
static void clear_evidence(uint32_t now_us)
{
    clear_item_checks();
    rec.verdict         = CUSTODY_INTACT;
    rec.tamper_count    = 0U;
    rec.breakin_open    = false;
    rec.last_breakin_us = now_us;
    rec.temp_known      = false;   /* a new period has no readings yet */
    rec.sealed_at_us    = now_us;
    rec.reasons         = 0U;
    rec.armed_at_us     = now_us;
}

/* ------------------------------------------------------------------------- */

void custody_init(uint32_t now_us)
{
    clear_evidence(now_us);
    rec.temp_known = false;
    rec.brightness = 0U;
    rec.baseline   = 0U;
    ring_head      = 0U;
    ring_filled    = 0U;
    evt_head       = 0U;
    evt_tail       = 0U;
    heat_light     = false;
    tick_ref       = now_us;

    /* Power-up is treated like a relock: the seal is only trusted once the
     * lid has been seen closed, never assumed.                          */
    start_arming(now_us);
}

void custody_process_block(const drv_adc_block_t *block, uint32_t now_us)
{
    uint32_t sum = 0U;
    uint16_t n;
    uint16_t b;

    if (block == NULL)
    {
        return;
    }

    /* One brightness value per 8 ms block: averaging 16 samples removes
     * mains flicker and ADC noise before any decision is taken.        */
    for (n = 0U; n < block->set_count; n++)
    {
        sum += (uint32_t)block->samples[(n * DRV_ADC_CHANNELS) + DRV_ADC_IDX_LIGHT];
    }

    b = (uint16_t)(4095U - (sum / (uint32_t)block->set_count));
    rec.brightness = b;

    /* Lid state with hysteresis: two lines instead of one, so a level
     * sitting right at the line cannot make the lid "open" and "close"
     * on alternate blocks (and pause/resume the relock timer each time). */
    if (b <= CFG_LID_CLOSED_B)
    {
        lid_closed = true;
    }
    else if (b >= CFG_LID_OPEN_B)
    {
        lid_closed = false;
    }
    else
    {
        /* between the lines: keep the last state */
    }

    ring[ring_head] = b;
    ring_head = (uint8_t)((ring_head + 1U) & RING_MASK);
    if (ring_filled < RING_SIZE)
    {
        ring_filled++;
    }

    switch (rec.arm)
    {
        case CUSTODY_ARMING:
            /* Same lid test as the lock itself (hysteresis): a box the
             * lock calls shut must also be one the seal calls shut.    */
            if (lid_closed)
            {
                if (!closed_run)
                {
                    closed_run   = true;
                    closed_since = now_us;
                }
                dark_b = b;

                if ((uint32_t)(now_us - closed_since) >= CFG_ARM_SETTLE_US)
                {
                    /* Seal established: the current dark level becomes the
                     * reference that tampering is measured against.      */
                    arm_seal(b, now_us);
                }
            }
            else if (closed_run)
            {
                /* Shut after locking, open again before the seal settled:
                 * that is an opening too, not a reason to keep waiting.
                 * Seal at the last dark level; from the next block the
                 * ARMED rules see the light rise and report it.        */
                arm_seal(dark_b, now_us);
            }
            else
            {
                /* not shut since locking (e.g. powered up open): wait */
            }
            break;

        case CUSTODY_ARMED:
        {
            const uint8_t  back  = (uint8_t)((ring_head + RING_SIZE - 1U - CFG_TAMPER_WINDOW) & RING_MASK);
            const uint16_t then  = ring[back];
            const int32_t  delta = (int32_t)b - (int32_t)rec.baseline;
            const int32_t  rise  = (int32_t)b - (int32_t)then;
            /* Bright = well above the sealed level, OR past the lid-open
             * line. The second half matters in a dim room: a cloth at
             * 1500 and a room at 2300 is only +800, yet the lid is open. */
            const bool     high  = (delta > (int32_t)CFG_TAMPER_DELTA_MIN) || !lid_closed;

            /* The monitor no longer DECIDES that this is a break-in. It
             * reports what the light did, and threat_monitor weighs that
             * against the other sensors:
             *   LIGHT_JUMP  sudden rise (fast path), once per opening
             *   LIGHT_HOLD  still bright, every CFG_LIGHT_HOLD_US
             * A slow opening never jumps but still produces HOLD events,
             * so the slow-open hole stays closed.                       */
            if (high)
            {
                const bool fast = (ring_filled > CFG_TAMPER_WINDOW)
                               && (rise > (int32_t)CFG_TAMPER_RISE_MIN);

                if (!high_run)
                {
                    high_run     = true;
                    high_since   = now_us;
                    next_hold_us = now_us + CFG_LIGHT_HOLD_US;
                }
                else if ((uint32_t)(now_us - next_hold_us) < 0x80000000U)
                {
                    next_hold_us += CFG_LIGHT_HOLD_US;
                    push(CUST_EVT_LIGHT_HOLD);
                }
                else
                {
                    /* bright, next hold report not due yet */
                }

                if (fast && !jump_sent)
                {
                    jump_sent = true;
                    push(CUST_EVT_LIGHT_JUMP);
                }
            }
            else
            {
                high_run = false;
            }

            if (lid_closed
                && (delta < ((int32_t)CFG_TAMPER_DELTA_MIN / 2))
                && (delta > -((int32_t)CFG_TAMPER_DELTA_MIN / 2)))
            {
                /* Back near the sealed level: a new jump may be reported. */
                jump_sent = false;

                /* Follow SMALL drift only. Integer IIR with 8 fractional
                 * bits so small differences are not lost to truncation. */
                {
                    const int32_t target = (int32_t)((uint32_t)b << 8);
                    const int32_t diff   = target - (int32_t)baseline_q8;

                    baseline_q8  = (uint32_t)((int32_t)baseline_q8 + (diff >> CFG_BASELINE_SHIFT));
                    rec.baseline = (uint16_t)(baseline_q8 >> 8);
                }
            }
            else
            {
                /* large deviation: baseline frozen so an opening cannot
                 * drag the reference up behind it                      */
            }
            break;
        }

        case CUSTODY_DISARMED:
        default:
            break;
    }
}

void custody_on_lock_state(fsm_state_t state, uint32_t now_us)
{
    /* The owner is present while UNLOCKED and while enrolling (which now
     * can only be reached from UNLOCKED, or on a box with no pattern). The
     * lid may legitimately be open in both, so the seal is off.          */
    const bool owner_present = (state == FSM_WELCOME)
                            || (state == FSM_UNLOCKED)
                            || (state == FSM_PROFILE_SELECT)
                            || (state == FSM_ENROLL_FIRST)
                            || (state == FSM_ENROLL_CONFIRM);

    if (owner_present)
    {
        rec.arm    = CUSTODY_DISARMED;
        closed_run = false;
    }
    else if (rec.arm == CUSTODY_DISARMED)
    {
        start_arming(now_us);
    }
    else
    {
        /* already arming or armed: a state change inside the locked
         * states does not touch the seal                               */
    }
}

void custody_register_tamper(uint32_t now_us)
{
    rec.tamper_count++;
    rec.breakin_open    = true;
    rec.last_breakin_us = now_us;
    update_verdict();

    /* One break-in, one record: wait for the lid to close again before
     * reporting light from this opening as anything new.              */
    start_arming(now_us);
}

void custody_on_shock(uint32_t now_us)
{
    (void)now_us;

    if (rec.shock_count < 0xFFFFU)
    {
        rec.shock_count++;
    }

    push(CUST_EVT_SHOCK);
    update_verdict();
}

void custody_on_profile_change(void)
{
    clear_item_checks();
    update_verdict();
}

void custody_on_disarm(void)
{
    rec.breakin_open = false;
    update_verdict();
}

const char *custody_reason_text(uint8_t reasons)
{
    const char *s = "all in limits";

    if ((reasons & CUST_R_TAMPER) != 0U)
    {
        s = "break-in";
    }
    else if ((reasons & CUST_R_TEMP_LIMIT) != 0U)
    {
        s = "temp limit";
    }
    else if ((reasons & CUST_R_SHOCK) != 0U)
    {
        s = "shocks";
    }
    else if ((reasons & CUST_R_LIGHT) != 0U)
    {
        s = "light";
    }
    else if ((reasons & CUST_R_TEMP) != 0U)
    {
        s = "temp out";
    }
    else
    {
        /* nothing on record */
    }

    return s;
}

void custody_task(uint32_t now_us)
{

    if ((uint32_t)(now_us - tick_ref) >= TICK_US)
    {
        int16_t t = 0;

        tick_ref += TICK_US;   /* fixed step: no drift from loop jitter */

        /* Light reaching the contents, whoever opened the lid: for a
         * light-sensitive item the owner's own openings count too, and
         * the dose adds up over all of them.
         *
         * LDR + NTC: light and heat together break a drug down faster
         * than either alone, so a light-sensitive item that is also above
         * its temperature band takes two seconds of dose per second.   */
        if (!lid_closed)
        {
            const app_profile_t *pf  = app_profile();
            bool                 hot = false;

            if ((pf->light_limit_s > 0U) && pf->temp_watch && app_temp_get(&t))
            {
                hot = (t > pf->temp_hi_dC) || (t < pf->temp_lo_dC);
            }

            if (hot && !heat_light)
            {
                push(CUST_EVT_HEAT_LIGHT);
            }
            heat_light = hot;

            rec.light_open_s += hot ? 2U : 1U;

            if (pf->light_limit_s > 0U)
            {
                update_verdict();
            }
        }
        else
        {
            heat_light = false;
        }

        /* In every state, like the light dose: heat harms a drug whether
         * the box is locked or the owner has it open on the desk. Only a
         * profile change resets the count (custody_on_profile_change).
         * Profiles that do not watch temperature keep min/max for the
         * report but never count time outside the band.               */
        if (app_temp_get(&t))
        {
            const app_profile_t *p = app_profile();
            int32_t outside = 0;

            rec.temp_known = true;

            if (t > rec.temp_max_dC) { rec.temp_max_dC = t; }
            if (t < rec.temp_min_dC) { rec.temp_min_dC = t; }

            if (!p->temp_watch)
            {
                /* not part of this item's custody */
            }
            else if (t > p->temp_hi_dC)
            {
                outside = (int32_t)t - (int32_t)p->temp_hi_dC;
            }
            else if (t < p->temp_lo_dC)
            {
                outside = (int32_t)p->temp_lo_dC - (int32_t)t;
            }
            else
            {
                /* inside the band */
            }

            if ((outside > 0) && (rec.temp_out_s < 0xFFFFFFFFU))
            {
                rec.temp_out_s++;                /* one tick = one second */
            }
            update_verdict();

            /* Report the moment the temperature leaves the band (log). */
            if ((outside > 0) && !rec.temp_out)
            {
                push(CUST_EVT_TEMP_OUT);
            }
            rec.temp_out = (outside > 0);
        }
        else
        {
            rec.temp_out = false;
        }
    }
}

bool custody_pop_event(custody_event_t *event)
{
    bool available = false;

    if ((event != NULL) && (evt_tail != evt_head))
    {
        *event   = evt_queue[evt_tail];
        evt_tail = (uint8_t)((evt_tail + 1U) & EVT_QUEUE_MASK);
        available = true;
    }

    return available;
}

const custody_record_t *custody_record(void)
{
    return &rec;
}

bool custody_lid_closed(void)
{
    return lid_closed;
}

const char *custody_verdict_name(custody_verdict_t verdict)
{
    const char *s = "INTACT";

    if (verdict == CUSTODY_BROKEN)
    {
        s = "BROKEN";
    }
    else if (verdict == CUSTODY_WARN)
    {
        s = "WARN";
    }
    else
    {
        /* intact */
    }

    return s;
}

const char *custody_arm_name(custody_arm_t arm)
{
    const char *s = "ARMED";

    if (arm == CUSTODY_DISARMED)
    {
        s = "OPEN";
    }
    else if (arm == CUSTODY_ARMING)
    {
        s = "ARMING";
    }
    else
    {
        /* armed */
    }

    return s;
}
