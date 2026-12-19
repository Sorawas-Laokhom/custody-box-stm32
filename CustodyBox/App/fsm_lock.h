/**
 * @file    fsm_lock.h
 * @brief   The lock's state machine: 8 states, 19 transitions.
 *
 * APPLICATION LAYER. The FSM owns every decision about access. It does not
 * drive an LED, print a line or move a servo; it reports what happened
 * through a notification callback and lets the presentation layer decide how
 * to show it.
 *
 * Design rules that the transitions enforce:
 *
 *   Fail-secure     a reset with a key stored always lands in IDLE_LOCKED.
 *   No key, no lock a box with no key cannot be opened by anyone, so it is
 *                   not "locked": it starts in WELCOME, latch open, and the
 *                   only thing to do is to set a key.
 *   Changing the key or the item type needs the key
 *                   ENROLL and PROFILE_SELECT start from UNLOCKED (or from
 *                   WELCOME, when there is no key to prove yet).
 *   No knocking out of LOCKOUT
 *                   only the timer ends it; each lockout since the last
 *                   correct key is twice as long as the one before.
 *   Never lock an open box
 *                   the relock countdown only runs while the lid is shut,
 *                   and RESEAL (lock now) is refused while it is open.
 */

#ifndef FSM_LOCK_H
#define FSM_LOCK_H

#include <stdint.h>
#include <stdbool.h>
#include "knock_capture.h"
#include "knock_analyzer.h"
#include "drv_exti.h"

/** The eight states of the lock. */
typedef enum
{
    FSM_WELCOME        = 0,   /**< no key yet: latch open, set one        */
    FSM_IDLE_LOCKED    = 1,   /**< locked, waiting for a knock            */
    FSM_LISTENING      = 2,   /**< collecting a rhythm                    */
    FSM_UNLOCKED       = 3,   /**< open; relocks after the lid is shut    */
    FSM_LOCKOUT        = 4,   /**< knocking ignored for a while           */
    FSM_ENROLL_FIRST   = 5,   /**< new key, pass 1                        */
    FSM_ENROLL_CONFIRM = 6,   /**< new key, pass 2                        */
    FSM_PROFILE_SELECT = 7    /**< owner picks the item type              */
} fsm_state_t;

/** What the FSM reports to whoever is presenting it. */
typedef enum
{
    FSM_N_STATE_ENTER     = 0,  /**< a state was entered                  */
    FSM_N_KNOCK           = 1,  /**< a knock joined a sequence            */
    FSM_N_GRANTED         = 2,  /**< pattern matched                      */
    FSM_N_DENIED          = 3,  /**< pattern rejected, see result         */
    FSM_N_LOCKOUT         = 4,  /**< failure limit reached                */
    FSM_N_ENROLL_STEP     = 5,  /**< enrollment pass 1 accepted           */
    FSM_N_ENROLL_SAVED    = 6,  /**< both passes matched, key stored      */
    FSM_N_ENROLL_FAIL     = 7,  /**< a pass was unusable, start again     */
    FSM_N_DISCARDED       = 8,  /**< too few knocks to be an attempt      */
    FSM_N_DISARMED        = 9,  /**< right key during an alarm: alarm off,
                                     box stays locked                     */
    FSM_N_ENROLL_ABORT    = 10, /**< CANCEL or idle timeout, key kept     */
    FSM_N_ENROLL_REFUSED  = 11, /**< ENROLL held while locked             */
    FSM_N_RELOCK_PAUSED   = 12, /**< lid opened: relock countdown stops   */
    FSM_N_RELOCK_RESUMED  = 13, /**< lid closed: countdown continues      */
    FSM_N_RESEAL_REFUSED  = 14, /**< RESEAL pressed with the lid open     */
    FSM_N_PROFILE_NEXT    = 15, /**< CALIB: next item type offered        */
    FSM_N_PROFILE_SAVED   = 16, /**< RESEAL: offered type becomes active  */
    FSM_N_PROFILE_KEPT    = 17  /**< CANCEL / timeout: nothing changed    */
} fsm_notify_t;

/* fsm_info_t.fail_index carries extra detail for some notifications:
 *   FSM_N_DENIED                 which interval was off
 *   FSM_N_LOCKOUT                staircase step (1 = first lockout)
 *   FSM_N_DISCARDED              1 = a shake, 0 = too few knocks
 *   FSM_N_PROFILE_NEXT / SAVED   profile id
 *   FSM_N_ENROLL_ABORT / PROFILE_KEPT   FSM_ABORT_CANCEL or FSM_ABORT_IDLE */
#define FSM_ABORT_CANCEL    ((uint8_t)0U)   /* CANCEL pressed               */
#define FSM_ABORT_IDLE      ((uint8_t)1U)   /* timed out with no input      */

/** Detail attached to a notification. */
typedef struct
{
    fsm_state_t            state;
    knock_result_t         result;      /**< why a comparison failed     */
    uint8_t                fail_index;  /**< see the table above         */
    uint8_t                knock_count;
    uint8_t                fail_count;
    const knock_pattern_t *attempt;     /**< may be NULL                 */
    const knock_pattern_t *reference;   /**< may be NULL                 */
} fsm_info_t;

/** Notification callback type. */
typedef void (*fsm_notify_fn)(fsm_notify_t kind, const fsm_info_t *info);

/** @brief Register the presentation hook. Call before fsm_lock_init(). */
void fsm_lock_set_notify(fsm_notify_fn callback);

/**
 * @brief Start the lock (T19). With a key restored from flash it enters
 *        IDLE_LOCKED, without one WELCOME. Every reset, including a
 *        watchdog reset, comes through here.
 * @param pattern  key loaded from flash, or NULL when there is none.
 */
void fsm_lock_init(const knock_pattern_t *pattern);

/** @brief Feed one detected knock. */
void fsm_lock_on_knock(const knock_event_t *event);

/** @brief Feed one button event. */
void fsm_lock_on_button(drv_exti_event_t event);

/**
 * @brief Tell the FSM whether the lid is shut (LDR, with hysteresis).
 *        Call every loop, before fsm_lock_task().
 */
void fsm_lock_set_lid_closed(bool closed, uint32_t now_us);

/**
 * @brief Alarm latched (threat BREACH) or not. While it is, the right key
 *        switches the alarm off and the box stays locked (T18); the next
 *        right key opens it. Call every loop, before fsm_lock_task().
 */
void fsm_lock_set_alarm(bool active);

/**
 * @brief The piezo just saw a shake (box carried or struck). The peaks
 *        collected so far were not knocks: the attempt is dropped and
 *        never counted as a wrong rhythm.
 */
void fsm_lock_on_shake(void);

/** @brief Drive time-based transitions. Call every main loop iteration. */
void fsm_lock_task(uint32_t now_us);

/**
 * @brief Wrong rhythms allowed before LOCKOUT. Set by main.c from the
 *        item profile, lowered to 1 while the threat level is ALERT.
 */
void    fsm_lock_set_fail_limit(uint8_t limit);
uint8_t fsm_lock_fail_limit(void);

fsm_state_t fsm_lock_state(void);
uint8_t     fsm_lock_fail_count(void);
bool        fsm_lock_has_pattern(void);

/** @brief The enrolled key, read-only, or NULL if none (to re-save it). */
const knock_pattern_t *fsm_lock_pattern(void);

/** @brief Time left on the running timer (0 when none); frozen while the
 *         relock countdown is held by an open lid.                       */
uint32_t fsm_lock_remaining_us(uint32_t now_us);
uint8_t  fsm_lock_remaining_s(uint32_t now_us);

/** @brief True while UNLOCKED and the relock countdown is held. */
bool fsm_lock_relock_paused(void);

/** @brief Length of the running (or last) lockout, and its step. */
uint32_t fsm_lock_lockout_total_us(void);
uint8_t  fsm_lock_lockout_step(void);

/** @brief Profile currently offered in PROFILE_SELECT. */
uint8_t fsm_lock_profile_candidate(void);

#endif /* FSM_LOCK_H */
