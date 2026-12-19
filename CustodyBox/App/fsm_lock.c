/**
 * @file    fsm_lock.c
 * @brief   Transition table of the knock lock (8 states, 19 transitions).
 *
 *   Setting a key
 *   T1  WELCOME        -> ENROLL_FIRST    ENROLL held 3 s (box has no key)
 *   T2  UNLOCKED       -> ENROLL_FIRST    ENROLL held 3 s (owner changes key)
 *   T3  ENROLL_FIRST   -> ENROLL_CONFIRM  pass 1 usable (3-9 knocks)
 *   T4  ENROLL_FIRST   -> ENROLL_FIRST    pass 1 unusable, knock again
 *   T5  ENROLL_CONFIRM -> ENROLL_FIRST    the two passes differ, start over
 *   T6  ENROLL_CONFIRM -> UNLOCKED        passes match: key saved to flash
 *   T7  ENROLL_*       -> UNLOCKED or WELCOME
 *                                         CANCEL, or no knock for 60 s:
 *                                         back where it started, key unchanged
 *
 *   Opening
 *   T8  IDLE_LOCKED    -> LISTENING       first knock
 *   T9  LISTENING      -> LISTENING       next knock (at most 9)
 *   T10 LISTENING      -> UNLOCKED        silence, rhythm matches the key
 *   T11 LISTENING      -> IDLE_LOCKED     wrong rhythm below the fail limit,
 *                                         a 10th knock, or too few knocks
 *                                         (1-2 knocks, or a shake, are not
 *                                         counted)
 *   T12 LISTENING      -> LOCKOUT         wrong rhythm reaching the fail limit
 *   T13 LOCKOUT        -> IDLE_LOCKED     lockout time over
 *
 *   Using the open box
 *   T14 UNLOCKED       -> IDLE_LOCKED     lid closed for 10 s, or RESEAL with
 *                                         the lid closed
 *   T15 UNLOCKED       -> PROFILE_SELECT  CALIB
 *   T16 PROFILE_SELECT -> PROFILE_SELECT  CALIB: next item type
 *   T17 PROFILE_SELECT -> UNLOCKED        RESEAL saves, CANCEL / 20 s keeps
 *
 *   Protection
 *   T18 LISTENING      -> IDLE_LOCKED     rhythm matches during an alarm:
 *                                         alarm off, box stays locked
 *   T19 reset (any)    -> IDLE_LOCKED     key stored (fail-secure), or
 *                      -> WELCOME         no key
 *
 * WHY WELCOME AND NOT "LOCKED" WITHOUT A KEY
 * A locked box nobody can open is no use to anyone. Without a key the box
 * is empty and the latch stays open; the one thing to do is to set a key.
 * With a key, every reset (power, watchdog) lands in IDLE_LOCKED.
 *
 * WHY ENROLLMENT ENDS IN UNLOCKED (T6, T7)
 * The person enrolling is the owner, standing at an open box. Locking it
 * the moment the key is saved would lock it before anything is put in.
 * UNLOCKED relocks by itself once the lid has been shut for 10 s.
 *
 * WHY THE RELOCK TIMER WATCHES THE LID (T14)
 * It counts only lid-CLOSED time: it stops when light comes in and goes on
 * when the lid is shut again (never with less than 3 s left, so the latch
 * does not move under a hand still on the lid).
 *
 * WHY THE LOCKOUT IS A STAIRCASE (T12)
 * Each lockout since the last correct key lasts twice as long (10, 20, 40,
 * 80 s). An owner who slipped once waits 10 s; a patient guesser waits
 * longer every round. The correct key resets it. Nothing else ends a
 * lockout early: a button that did would work for anyone at the box.
 */

#include "fsm_lock.h"
#include "app_config.h"
#include "app_profile.h"
#include "drv_timer.h"
#include <stddef.h>

#define LOCKOUT_STEP_MAX     ((uint8_t)7U)

static fsm_state_t   state          = FSM_WELCOME;
static uint32_t      state_since_us = 0U;
static uint32_t      timer_span_us  = 0U;   /* 0 when no timer is running */

static uint8_t       fail_count = 0U;
static uint8_t       fail_limit = CFG_FAIL_LIMIT;

static uint8_t       lockout_step     = 0U;  /* lockouts since the key   */
static uint32_t      lockout_total_us = 0U;  /* length of the last one   */

static uint8_t       profile_candidate = 0U;
static bool          alarm_active      = false;

static bool          lid_closed     = true;
static bool          relock_paused  = false;
static uint32_t      relock_left_us = 0U;

static knock_pattern_t stored;
static bool            has_pattern = false;

static knock_pattern_t enroll_first;
static uint32_t        enroll_activity_us = 0U;  /* entry or latest knock */

static fsm_notify_fn notify = NULL;

/* ------------------------------------------------------------------------- */
/* Helpers                                                                    */
/* ------------------------------------------------------------------------- */

static void report(fsm_notify_t kind, knock_result_t result,
                   uint8_t detail, const knock_pattern_t *attempt)
{
    if (notify != NULL)
    {
        fsm_info_t info;

        info.state       = state;
        info.result      = result;
        info.fail_index  = detail;
        info.knock_count = knock_analyzer_count();
        info.fail_count  = fail_count;
        info.attempt     = attempt;
        info.reference   = has_pattern ? &stored : NULL;

        notify(kind, &info);
    }
}

/** @brief Enter a state, start its timer (0 = none) and announce it. */
static void enter(fsm_state_t next, uint32_t span_us)
{
    state              = next;
    state_since_us     = drv_timer_now_us();
    timer_span_us      = span_us;
    enroll_activity_us = state_since_us;
    relock_paused      = false;
    knock_analyzer_reset();     /* every state starts with no sequence */

    report(FSM_N_STATE_ENTER, KNOCK_MATCH, 0U, NULL);
}

/**
 * @brief Time from ref to now, never "negative". A button handled in the
 *        same loop can stamp a state with a clock reading later than the
 *        loop's own "now"; plain unsigned subtraction would then wrap to
 *        ~4295 s and fire every timeout at once.
 */
static uint32_t since(uint32_t ref, uint32_t now)
{
    const uint32_t d = (uint32_t)(now - ref);

    return (d < 0x80000000U) ? d : 0U;
}

/** @brief Lockout number (step + 1) lasts BASE x 2^step, capped at MAX. */
static uint32_t lockout_span(uint8_t step)
{
    uint32_t span = CFG_LOCKOUT_BASE_US;
    uint8_t  i;

    for (i = 0U; (i < step) && (span < CFG_LOCKOUT_MAX_US); i++)
    {
        span *= 2U;
    }

    return (span > CFG_LOCKOUT_MAX_US) ? CFG_LOCKOUT_MAX_US : span;
}

/** @brief T12: next step of the staircase. */
static void start_lockout(fsm_notify_t why)
{
    lockout_total_us = lockout_span(lockout_step);

    if (lockout_step < LOCKOUT_STEP_MAX)
    {
        lockout_step++;
    }

    report(why, KNOCK_FAIL_INVALID, lockout_step, NULL);
    enter(FSM_LOCKOUT, lockout_total_us);
}

static void pause_relock(uint32_t now_us)
{
    if (!relock_paused)
    {
        const uint32_t elapsed = since(state_since_us, now_us);

        relock_left_us = (elapsed < timer_span_us) ? (timer_span_us - elapsed) : 0U;
        relock_paused  = true;
        report(FSM_N_RELOCK_PAUSED, KNOCK_MATCH, 0U, NULL);
    }
}

static void resume_relock(uint32_t now_us)
{
    if (relock_paused)
    {
        relock_paused  = false;
        state_since_us = now_us;
        timer_span_us  = (relock_left_us > CFG_RELOCK_AFTER_CLOSE_US)
                       ? relock_left_us
                       : CFG_RELOCK_AFTER_CLOSE_US;
        report(FSM_N_RELOCK_RESUMED, KNOCK_MATCH, 0U, NULL);
    }
}

/** @brief UNLOCKED with a fresh relock countdown, held if the lid is open. */
static void enter_unlocked(void)
{
    enter(FSM_UNLOCKED, CFG_RELOCK_US);

    if (!lid_closed)
    {
        pause_relock(state_since_us);
    }
}

/** @brief T7: leave enrollment where it started, key unchanged. */
static void leave_enrollment(void)
{
    if (has_pattern)
    {
        enter_unlocked();                 /* came from UNLOCKED */
    }
    else
    {
        enter(FSM_WELCOME, 0U);           /* came from WELCOME  */
    }
}

/* ------------------------------------------------------------------------- */
/* Sequence evaluation                                                        */
/* ------------------------------------------------------------------------- */

/** @brief LISTENING finished: T10, T11 or T12. */
static void evaluate_attempt(void)
{
    knock_pattern_t attempt;
    uint8_t         fail_index = 0U;
    knock_result_t  result;

    if (!knock_analyzer_build(&attempt))
    {
        /* One or two knocks carry no rhythm and reveal nothing about the
         * key, so they are not a guess and not a failure. Counting them
         * would only let a bumped table push the owner to a lockout.  */
        report(FSM_N_DISCARDED, KNOCK_FAIL_INVALID, 0U, NULL);
        enter(FSM_IDLE_LOCKED, 0U);                         /* T11 */
        return;
    }

    result = knock_analyzer_compare(&attempt, &stored, &fail_index);

    if (result == KNOCK_MATCH)
    {
        fail_count   = 0U;
        lockout_step = 0U;              /* the right key resets the stairs */

        if (alarm_active)
        {
            /* The owner answers the alarm: it stops, the box stays shut.
             * Opening is a separate decision (knock again).          */
            report(FSM_N_DISARMED, result, 0U, &attempt);
            enter(FSM_IDLE_LOCKED, 0U);                     /* T18 */
        }
        else
        {
            report(FSM_N_GRANTED, result, 0U, &attempt);
            enter_unlocked();                               /* T10 */
        }
        return;
    }

    fail_count++;
    report(FSM_N_DENIED, result, fail_index, &attempt);

    if (fail_count >= fail_limit)
    {
        start_lockout(FSM_N_LOCKOUT);                       /* T12 */
    }
    else
    {
        enter(FSM_IDLE_LOCKED, 0U);                         /* T11 */
    }
}

/** @brief ENROLL_FIRST finished: T3 or T4. */
static void evaluate_enroll_first(void)
{
    if (knock_analyzer_build(&enroll_first))
    {
        report(FSM_N_ENROLL_STEP, KNOCK_MATCH, 0U, &enroll_first);
        enter(FSM_ENROLL_CONFIRM, 0U);                      /* T3 */
    }
    else
    {
        report(FSM_N_ENROLL_FAIL, KNOCK_FAIL_INVALID, 0U, NULL);
        enter(FSM_ENROLL_FIRST, 0U);                        /* T4 */
    }
}

/** @brief ENROLL_CONFIRM finished: T5 or T6. */
static void evaluate_enroll_confirm(void)
{
    knock_pattern_t second;
    knock_pattern_t averaged;
    uint8_t         fail_index = 0U;

    if (!knock_analyzer_build(&second))
    {
        report(FSM_N_ENROLL_FAIL, KNOCK_FAIL_INVALID, 0U, NULL);
        enter(FSM_ENROLL_FIRST, 0U);                        /* T5 */
    }
    else if ((knock_analyzer_compare(&second, &enroll_first, &fail_index) != KNOCK_MATCH)
             || !knock_analyzer_average(&enroll_first, &second, &averaged))
    {
        /* Both passes are dropped: storing a rhythm shown only once risks
         * locking the owner out with a mistyped key.                     */
        report(FSM_N_ENROLL_FAIL, KNOCK_FAIL_RHYTHM, fail_index, &second);
        enter(FSM_ENROLL_FIRST, 0U);                        /* T5 */
    }
    else
    {
        /* The key sits between the two performances, so later attempts
         * get tolerance on both sides instead of one lucky take.         */
        stored       = averaged;
        has_pattern  = true;
        fail_count   = 0U;
        lockout_step = 0U;
        report(FSM_N_ENROLL_SAVED, KNOCK_MATCH, 0U, &stored);
        enter_unlocked();                                   /* T6 */
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void fsm_lock_set_notify(fsm_notify_fn callback)
{
    notify = callback;
}

void fsm_lock_init(const knock_pattern_t *pattern)
{
    fail_count       = 0U;
    lockout_step     = 0U;
    lockout_total_us = 0U;
    has_pattern      = (pattern != NULL);

    if (has_pattern)
    {
        stored = *pattern;
        enter(FSM_IDLE_LOCKED, 0U);       /* T19: fail-secure */
    }
    else
    {
        enter(FSM_WELCOME, 0U);           /* T19: nothing to protect yet */
    }
}

void fsm_lock_on_knock(const knock_event_t *event)
{
    if (event == NULL)
    {
        return;
    }

    switch (state)
    {
        case FSM_IDLE_LOCKED:
            enter(FSM_LISTENING, 0U);                       /* T8 */
            if (knock_analyzer_add(event))
            {
                report(FSM_N_KNOCK, KNOCK_MATCH, 0U, NULL);
            }
            break;

        case FSM_LISTENING:
        case FSM_ENROLL_FIRST:
        case FSM_ENROLL_CONFIRM:
            if (knock_analyzer_add(event))
            {
                enroll_activity_us = event->t_us;
                report(FSM_N_KNOCK, KNOCK_MATCH, 0U, NULL); /* T9 */
            }
            else if (state == FSM_LISTENING)
            {
                /* A 10th knock cannot belong to any key: reject now. */
                fail_count++;
                report(FSM_N_DENIED, KNOCK_FAIL_COUNT, 0U, NULL);

                if (fail_count >= fail_limit)
                {
                    start_lockout(FSM_N_LOCKOUT);           /* T12 */
                }
                else
                {
                    enter(FSM_IDLE_LOCKED, 0U);             /* T11 */
                }
            }
            else
            {
                /* enrollment overflow: judged when the sequence ends */
            }
            break;

        default:
            /* WELCOME, UNLOCKED, PROFILE_SELECT: nothing to open.
             * LOCKOUT: knocking is ignored, which is the whole defence. */
            break;
    }
}

void fsm_lock_set_alarm(bool active)
{
    alarm_active = active;
}

void fsm_lock_on_shake(void)
{
    if (state == FSM_LISTENING)
    {
        report(FSM_N_DISCARDED, KNOCK_FAIL_INVALID, 1U, NULL);
        enter(FSM_IDLE_LOCKED, 0U);                         /* T11, not counted */
    }
    else if ((state == FSM_ENROLL_FIRST) || (state == FSM_ENROLL_CONFIRM))
    {
        knock_analyzer_reset();         /* drop the shaken pass, keep the state */
    }
    else
    {
        /* nothing being collected */
    }
}

void fsm_lock_on_button(drv_exti_event_t event)
{
    switch (event)
    {
        case BTN_EVT_ENROLL_LONG:
            if ((state == FSM_WELCOME) || (state == FSM_UNLOCKED))
            {
                enter(FSM_ENROLL_FIRST, 0U);                /* T1 / T2 */
            }
            else if (state == FSM_IDLE_LOCKED)
            {
                /* Changing the key needs the key: open the box first. */
                report(FSM_N_ENROLL_REFUSED, KNOCK_FAIL_INVALID, 0U, NULL);
            }
            else
            {
                /* ignored */
            }
            break;

        case BTN_EVT_CALIB:
            if (state == FSM_UNLOCKED)
            {
                profile_candidate = app_profile_id();
                enter(FSM_PROFILE_SELECT, CFG_PROFILE_SELECT_US);   /* T15 */
            }
            else if (state == FSM_PROFILE_SELECT)
            {
                profile_candidate = (uint8_t)((profile_candidate + 1U) % APP_PROFILE_COUNT);
                state_since_us    = drv_timer_now_us();     /* restart 20 s */
                report(FSM_N_PROFILE_NEXT, KNOCK_MATCH, profile_candidate, NULL);  /* T16 */
            }
            else
            {
                /* locked states: main.c shows the custody report */
            }
            break;

        case BTN_EVT_CANCEL:
            if ((state == FSM_ENROLL_FIRST) || (state == FSM_ENROLL_CONFIRM))
            {
                report(FSM_N_ENROLL_ABORT, KNOCK_FAIL_INVALID, FSM_ABORT_CANCEL, NULL);
                leave_enrollment();                         /* T7 */
            }
            else if (state == FSM_PROFILE_SELECT)
            {
                report(FSM_N_PROFILE_KEPT, KNOCK_MATCH, FSM_ABORT_CANCEL, NULL);
                enter_unlocked();                           /* T17 */
            }
            else
            {
                /* nothing to cancel; a lockout cannot be cut short */
            }
            break;

        case BTN_EVT_RESEAL:
            if (state == FSM_UNLOCKED)
            {
                if (lid_closed)
                {
                    enter(FSM_IDLE_LOCKED, 0U);             /* T14 */
                }
                else
                {
                    report(FSM_N_RESEAL_REFUSED, KNOCK_FAIL_INVALID, 0U, NULL);
                }
            }
            else if (state == FSM_PROFILE_SELECT)
            {
                report(FSM_N_PROFILE_SAVED, KNOCK_MATCH, profile_candidate, NULL);
                enter_unlocked();                           /* T17 */
            }
            else
            {
                /* nothing to lock or confirm */
            }
            break;

        default:
            break;
    }
}

void fsm_lock_task(uint32_t now_us)
{
    const uint32_t elapsed = since(state_since_us, now_us);

    switch (state)
    {
        case FSM_LISTENING:
            if (knock_analyzer_is_complete(now_us))
            {
                evaluate_attempt();                         /* T10-T12 */
            }
            break;

        case FSM_ENROLL_FIRST:
        case FSM_ENROLL_CONFIRM:
            if ((knock_analyzer_count() > 0U) && knock_analyzer_is_complete(now_us))
            {
                if (state == FSM_ENROLL_FIRST)
                {
                    evaluate_enroll_first();                /* T3 / T4 */
                }
                else
                {
                    evaluate_enroll_confirm();              /* T5 / T6 */
                }
            }
            else if ((knock_analyzer_count() == 0U)
                     && (since(enroll_activity_us, now_us) >= CFG_ENROLL_IDLE_US))
            {
                report(FSM_N_ENROLL_ABORT, KNOCK_FAIL_INVALID, FSM_ABORT_IDLE, NULL);
                leave_enrollment();                         /* T7 */
            }
            else
            {
                /* waiting for knocks */
            }
            break;

        case FSM_UNLOCKED:
            if (!relock_paused && (elapsed >= timer_span_us))
            {
                enter(FSM_IDLE_LOCKED, 0U);                 /* T14 */
            }
            break;

        case FSM_LOCKOUT:
            if (elapsed >= timer_span_us)
            {
                fail_count = 0U;
                enter(FSM_IDLE_LOCKED, 0U);                 /* T13 */
            }
            break;

        case FSM_PROFILE_SELECT:
            if (elapsed >= timer_span_us)
            {
                report(FSM_N_PROFILE_KEPT, KNOCK_MATCH, FSM_ABORT_IDLE, NULL);
                enter_unlocked();                           /* T17 */
            }
            break;

        default:
            /* WELCOME, IDLE_LOCKED: wait for an event */
            break;
    }
}

void fsm_lock_set_lid_closed(bool closed, uint32_t now_us)
{
    if (closed != lid_closed)
    {
        lid_closed = closed;

        if (state == FSM_UNLOCKED)
        {
            if (closed)
            {
                resume_relock(now_us);
            }
            else
            {
                pause_relock(now_us);
            }
        }
    }
}

void fsm_lock_set_fail_limit(uint8_t limit)
{
    fail_limit = (limit == 0U) ? 1U : limit;    /* never "lock before trying" */
}

uint8_t fsm_lock_fail_limit(void)
{
    return fail_limit;
}

fsm_state_t fsm_lock_state(void)
{
    return state;
}

uint8_t fsm_lock_fail_count(void)
{
    return fail_count;
}

bool fsm_lock_has_pattern(void)
{
    return has_pattern;
}

const knock_pattern_t *fsm_lock_pattern(void)
{
    return has_pattern ? &stored : NULL;
}

uint32_t fsm_lock_remaining_us(uint32_t now_us)
{
    uint32_t remaining = 0U;

    if ((state == FSM_UNLOCKED) && relock_paused)
    {
        remaining = relock_left_us;
    }
    else if (timer_span_us > 0U)
    {
        const uint32_t elapsed = since(state_since_us, now_us);

        if (elapsed < timer_span_us)
        {
            remaining = timer_span_us - elapsed;
        }
    }

    return remaining;
}

uint8_t fsm_lock_remaining_s(uint32_t now_us)
{
    /* rounded up: the display reaches 0 when the state ends, not before */
    return (uint8_t)((fsm_lock_remaining_us(now_us) + 999999U) / 1000000U);
}

bool fsm_lock_relock_paused(void)
{
    return (state == FSM_UNLOCKED) && relock_paused;
}

uint32_t fsm_lock_lockout_total_us(void)
{
    return lockout_total_us;
}

uint8_t fsm_lock_lockout_step(void)
{
    return lockout_step;
}

uint8_t fsm_lock_profile_candidate(void)
{
    return profile_candidate;
}
