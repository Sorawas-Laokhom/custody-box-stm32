/**
 * @file    custody_monitor.h
 * @brief   Custody layer: is the box sealed, and are the contents still good.
 *
 * APPLICATION LAYER. Runs in parallel with the access FSM, not inside it.
 * The FSM answers "may this person open the box"; this module answers "was
 * the box interfered with, and are the contents still good". Folding it into
 * the FSM would multiply the states (6 x 3) and make the transitions
 * impossible to review, so the two talk through two narrow calls only:
 * the FSM's state tells custody when to arm, and custody tells the FSM
 * whether the lid is shut (relock timer, RESEAL).
 */

#ifndef CUSTODY_MONITOR_H
#define CUSTODY_MONITOR_H

#include <stdint.h>
#include <stdbool.h>
#include "drv_adc.h"
#include "fsm_lock.h"

typedef enum
{
    CUSTODY_DISARMED = 0,   /* box legitimately open: light is expected   */
    CUSTODY_ARMING   = 1,   /* relocked, waiting for the lid to close     */
    CUSTODY_ARMED    = 2    /* sealed: any sudden light is a tamper       */
} custody_arm_t;

typedef enum
{
    CUSTODY_INTACT = 0,
    CUSTODY_WARN   = 1,     /* a rule of the item was touched             */
    CUSTODY_BROKEN = 2      /* break-in, or temperature limit exceeded    */
} custody_verdict_t;

typedef enum
{
    CUST_EVT_ARMED      = 0,  /* seal established                         */
    CUST_EVT_LIGHT_JUMP = 1,  /* sudden light rise while sealed           */
    CUST_EVT_LIGHT_HOLD = 2,  /* still bright, repeated while it lasts    */
    CUST_EVT_VERDICT    = 3,  /* verdict changed                          */
    CUST_EVT_TEMP_OUT   = 4,  /* temperature just left the safe band      */
    CUST_EVT_SHOCK      = 5,  /* box shaken or struck (shake detector)    */
    CUST_EVT_HEAT_LIGHT = 6,  /* lid open while too warm: light counts x2 */
    CUST_EVT_CLEARED    = 7   /* verdict got better: alarm answered by the
                                 key, or the item type changed            */
} custody_event_t;

/* Why the verdict is what it is. Bits only ever get set: a reason, once
 * on the record, stays there (switching profile cannot remove it).     */
#define CUST_R_TAMPER       ((uint8_t)0x01U)  /* break-in (BROKEN)          */
#define CUST_R_TEMP         ((uint8_t)0x02U)  /* temperature left the band  */
#define CUST_R_TEMP_LIMIT   ((uint8_t)0x04U)  /* ... for too long (BROKEN)   */
#define CUST_R_SHOCK        ((uint8_t)0x08U)  /* shock limit reached (WARN) */
#define CUST_R_LIGHT        ((uint8_t)0x10U)  /* light limit reached (WARN) */

/** @brief Everything the custody layer knows, for display and logging. */
typedef struct
{
    custody_arm_t     arm;
    custody_verdict_t verdict;
    uint16_t          tamper_count;
    uint32_t          temp_out_s;      /* seconds outside the item's band    */
    bool              temp_known;      /* false: no sensor, no data          */
    bool              temp_out;        /* outside the safe band right now    */
    int16_t           temp_max_dC;
    int16_t           temp_min_dC;
    uint32_t          sealed_at_us;
    uint16_t          brightness;      /* latest block average, 0..4095      */
    uint16_t          baseline;        /* learned sealed brightness          */
    uint16_t          shock_count;     /* shakes / strikes since power-up    */
    uint32_t          light_open_s;    /* seconds the lid was open, in total */
    uint8_t           reasons;         /* CUST_R_* bits                       */
    uint32_t          armed_at_us;     /* when the seal last armed           */
    bool              breakin_open;    /* break-in not yet answered by key   */
    uint32_t          last_breakin_us; /* time of the latest break-in        */
} custody_record_t;

/** @brief Start a fresh record, waiting for the lid to close. */
void custody_init(uint32_t now_us);

/** @brief Feed one ADC block (the light channel is read from it). */
void custody_process_block(const drv_adc_block_t *block, uint32_t now_us);

/** @brief Follow the lock: UNLOCKED disarms, anything else re-arms. */
void custody_on_lock_state(fsm_state_t state, uint32_t now_us);

/**
 * @brief A break-in was confirmed (threat level BREACH): put it on record.
 *
 * Counts the tamper, sets the verdict to BROKEN and waits for the lid to be
 * closed again before any further light is reported.
 */
void custody_register_tamper(uint32_t now_us);

/**
 * @brief The owner answered the alarm with the key (T18). The break-in
 *        stops counting in the verdict (the owner knows) but stays in the
 *        history: tamper_count and last_breakin_us are kept for the
 *        report until power-off.
 */
void custody_on_disarm(void);

/*
 * Nothing else clears a break-in. RESEAL, CANCEL and the item menu cannot:
 * anyone who got the box open could otherwise wipe the proof of how they
 * got in. Only the right key (the owner) acknowledges it.
 */

/**
 * @brief Lid state from the light level, with hysteresis.
 * @return true = closed (dark), false = open (light).
 *
 * Valid in every arming state, unlike the tamper rules, which only run
 * while ARMED. Used by the relock timer, RESEAL and the siren.
 */
bool custody_lid_closed(void);

/**
 * @brief The shake detector fired (box shaken or struck). Recorded in every
 *        state; it changes the verdict only for profiles with a shock limit.
 */
void custody_on_shock(uint32_t now_us);

/**
 * @brief The owner chose a different item type. The old type's checks
 *        (shocks, light dose, temperature) no longer apply to what is in
 *        the box now, so they start again from zero; break-in history is
 *        kept. Call only when the type really changed.
 */
void custody_on_profile_change(void);

/** @brief Most serious reason as a short phrase ("break-in", "too hot"). */
const char *custody_reason_text(uint8_t reasons);

/** @brief Timers and temperature integration. Call every main loop. */
void custody_task(uint32_t now_us);

/** @brief Pop the oldest pending event. */
bool custody_pop_event(custody_event_t *event);

/** @brief Read-only view of the current record. */
const custody_record_t *custody_record(void);

/** @brief Short name of a verdict, for logs and the display. */
const char *custody_verdict_name(custody_verdict_t verdict);

/** @brief Short name of an arming state. */
const char *custody_arm_name(custody_arm_t arm);

#endif /* CUSTODY_MONITOR_H */
