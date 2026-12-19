/**
 * @file    main.c
 * @brief   CustodyBox: knock-authenticated custody box. Wiring only.
 *
 * Layering, top to bottom:
 *
 *   main.c            wiring: moves events between modules, decides nothing
 *   fsm_lock          every access decision (8 states)
 *   threat_monitor    piezo + LDR fusion -> CALM / ALERT / BREACH
 *   custody_monitor   seal, lid state, temperature, shocks, verdict
 *   app_profile       the rules of the item that is stored
 *   knock_*           threshold, peaks, rhythm comparison
 *   app_ui / app_display / app_sound / app_log   presentation only
 *   drv_*             registers
 *
 * Buttons:
 *   ENROLL (hold 3 s)  set a key: from WELCOME (no key) or UNLOCKED
 *   CALIB              locked: custody report on the OLED
 *                      open:   choose the item type (CALIB = next)
 *   RESEAL             open: lock now (lid must be closed) / save item type
 *   CANCEL             leave enrollment or the item menu
 * UART keys: p = show view, v = debug view (Web Serial console),
 *            b = beep, s = stop sound, w = hang (watchdog demo)
 */

#include "drv_gpio.h"
#include "drv_timer.h"
#include "drv_uart.h"
#include "drv_adc.h"
#include "drv_exti.h"
#include "drv_buzzer.h"
#include "drv_servo.h"
#include "drv_i2c.h"
#include "drv_oled.h"
#include "drv_iwdg.h"
#include "knock_capture.h"
#include "knock_analyzer.h"
#include "fsm_lock.h"
#include "custody_monitor.h"
#include "threat_monitor.h"
#include "app_profile.h"
#include "pattern_store.h"
#include "app_temp.h"
#include "app_ui.h"
#include "app_display.h"
#include "app_sound.h"
#include "app_log.h"
#include "app_config.h"
#include <stddef.h>

/* Amplitude of the knock being reported, for the log and the console. */
static uint16_t last_knock_dev = 0U;

/* Servo bookkeeping: the knock guard only opens when the horn moves. */
static uint16_t servo_pos_us    = CFG_SERVO_LOCKED_US;
static uint32_t servo_moved_at  = 0U;
static bool     servo_has_moved = false;

static uint32_t lockout_next_beep_us = 0U;

/**
 * @brief The owner is at the box: no key yet, open, choosing, enrolling.
 *        In these states the latch is open, the seal is off and the threat
 *        monitor does not guard. Every other state closes the latch by
 *        default, including any state added later.
 */
static bool owner_present(fsm_state_t s)
{
    return (s == FSM_WELCOME) || (s == FSM_UNLOCKED) || (s == FSM_PROFILE_SELECT)
        || (s == FSM_ENROLL_FIRST) || (s == FSM_ENROLL_CONFIRM);
}

/**
 * @brief Break-in confirmed (threat BREACH, or a new opening while BREACH
 *        is latched): on the record for good and siren at once. The lock
 *        keeps working: the owner shuts the lid and knocks the key to
 *        switch the alarm off (T18).
 */
static void on_breach(uint32_t now_us)
{
    custody_register_tamper(now_us);
    app_sound_siren_start(now_us);
    app_log_alarm(true);
    app_display_refresh();
}

static uint32_t shake_quiet_until = 0U;
static bool     shake_quiet       = false;

/** @brief True while piezo peaks still belong to a shake, not to knocks. */
static bool in_shake(uint32_t now_us)
{
    if (shake_quiet && ((uint32_t)(now_us - shake_quiet_until) < 0x80000000U))
    {
        shake_quiet = false;            /* still for CFG_SHAKE_QUIET_US */
    }

    return shake_quiet;
}

/** @brief Largest piezo deviation in one ADC block, for the console scope. */
static uint16_t block_peak_dev(const drv_adc_block_t *b)
{
    const uint16_t mean = knock_capture_noise_mean();
    uint16_t       peak = 0U;
    uint16_t       n;

    for (n = 0U; n < b->set_count; n++)
    {
        const uint16_t x = b->samples[(n * DRV_ADC_CHANNELS) + DRV_ADC_IDX_PIEZO];
        const uint16_t d = (x > mean) ? (uint16_t)(x - mean) : (uint16_t)(mean - x);

        if (d > peak)
        {
            peak = d;
        }
    }

    return peak;
}

static void servo_to(uint16_t pulse_us)
{
    if (pulse_us != servo_pos_us)
    {
        servo_pos_us    = pulse_us;
        servo_moved_at  = drv_timer_now_us();
        servo_has_moved = true;
        drv_servo_set_pulse_us(pulse_us);
    }
}

/** @brief True while the buzzer or the servo may be shaking the bench. */
static bool actuators_busy(uint32_t now_us)
{
    bool busy = app_sound_recently_active(now_us, CFG_SOUND_GUARD_US);

    if (!busy && servo_has_moved)
    {
        busy = ((uint32_t)(now_us - servo_moved_at) < CFG_SERVO_GUARD_US);
    }

    return busy;
}

/** @brief Everything the FSM reports goes to the log, the display and the
 *         actuators from here. */
static void on_notify(fsm_notify_t kind, const fsm_info_t *info)
{
    app_display_on_result(kind, info);
    app_log_fsm(kind, info, last_knock_dev);

    switch (kind)
    {
        case FSM_N_STATE_ENTER:
            app_ui_on_state(info->state);
            app_display_on_state(info->state);
            servo_to(owner_present(info->state) ? CFG_SERVO_UNLOCKED_US : CFG_SERVO_LOCKED_US);
            custody_on_lock_state(info->state, drv_timer_now_us());
            threat_set_guarding(!owner_present(info->state), drv_timer_now_us());
            drv_oled_request_resync(CFG_OLED_RESYNC_US);

            if (info->state == FSM_LOCKOUT)
            {
                lockout_next_beep_us = drv_timer_now_us();
            }
            else if (app_sound_is_playing(SND_LOCKOUT_BEEP))
            {
                app_sound_stop();
            }
            else
            {
                /* nothing to stop */
            }

            if (info->state == FSM_ENROLL_FIRST)
            {
                app_sound_play(SND_ENROLL_START);
            }
            break;

        case FSM_N_KNOCK:
            app_ui_on_knock(info->knock_count);
            app_display_on_knock(info->knock_count);
            app_sound_play(SND_KNOCK);
            break;

        case FSM_N_GRANTED:
            app_ui_on_result(true);
            app_sound_play(SND_GRANTED);
            break;

        case FSM_N_DENIED:
            app_ui_on_result(false);
            threat_on_evidence(EV_DENIED, drv_timer_now_us());

            if (app_sound_siren_listening())
            {
                /* wrong key while the alarm listens: siren straight back */
                app_sound_siren_resume(drv_timer_now_us());
                app_log_event("ALARM", "siren back on: wrong key");
            }
            else
            {
                app_sound_play(SND_DENIED);
            }
            break;

        case FSM_N_DISARMED:
            /* T18: the owner answered the alarm. Siren off, threat CALM,
             * box still locked; the custody record keeps BROKEN.      */
            app_sound_siren_stop();
            threat_clear(drv_timer_now_us());
            custody_on_disarm();            /* owner knows: verdict clears,
                                               history keeps the break-in  */
            app_ui_on_result(true);
            app_sound_play(SND_GRANTED);
            break;

        case FSM_N_LOCKOUT:
            app_sound_play(SND_LOCKOUT);
            break;

        case FSM_N_ENROLL_STEP:
            app_sound_play(SND_ENROLL_STEP);
            break;

        case FSM_N_ENROLL_SAVED:
            /* The FSM decided; main.c moves the key to flash (~0.1 ms). */
            app_log_store(pattern_store_save(info->attempt, app_profile_id()));
            app_sound_play(SND_ENROLL_SAVED);
            break;

        case FSM_N_PROFILE_NEXT:
            app_sound_play(SND_KNOCK);
            break;

        case FSM_N_PROFILE_SAVED:
            if (info->fail_index != app_profile_id())
            {
                /* a different item is in the box: its checks start over */
                app_profile_set(info->fail_index);
                custody_on_profile_change();
            }
            app_log_store(pattern_store_save(fsm_lock_pattern(), app_profile_id()));
            app_sound_play(SND_ENROLL_SAVED);
            break;

        case FSM_N_ENROLL_FAIL:
        case FSM_N_ENROLL_ABORT:
        case FSM_N_ENROLL_REFUSED:
        case FSM_N_PROFILE_KEPT:
            app_sound_play(SND_ENROLL_FAIL);
            break;

        case FSM_N_RESEAL_REFUSED:
            app_sound_play(SND_DENIED);
            break;

        case FSM_N_RELOCK_PAUSED:
        case FSM_N_RELOCK_RESUMED:
            app_display_refresh();
            break;

        default:
            /* DISCARDED: logged only */
            break;
    }
}

/** @brief Lockout countdown: beeps that speed up as the lockout runs out. */
static void lockout_beeper(uint32_t now_us)
{
    if ((fsm_lock_state() == FSM_LOCKOUT) && !app_sound_busy()
        && ((uint32_t)(now_us - lockout_next_beep_us) < 0x80000000U))
    {
        const uint32_t left  = fsm_lock_remaining_us(now_us);
        const uint32_t total = fsm_lock_lockout_total_us();
        const uint32_t span  = CFG_LOCKOUT_BEEP_SLOW_US - CFG_LOCKOUT_BEEP_FAST_US;
        uint32_t       gap   = CFG_LOCKOUT_BEEP_FAST_US;

        if (total > 0U)
        {
            gap += (uint32_t)(((uint64_t)span * left) / total);
        }
        if (gap > CFG_LOCKOUT_BEEP_SLOW_US)
        {
            gap = CFG_LOCKOUT_BEEP_SLOW_US;
        }

        app_sound_play(SND_LOCKOUT_BEEP);
        lockout_next_beep_us = now_us + gap;
    }
}

/** @brief UART keys for the console and the bench. */
static void uart_keys(void)
{
    uint8_t rx = 0U;

    if (drv_uart_read_byte(&rx))
    {
        if (rx == (uint8_t)'p')
        {
            app_log_set_mode(LOG_SHOW);
        }
        else if (rx == (uint8_t)'v')
        {
            app_log_set_mode(LOG_DEBUG);
        }
        else if (rx == (uint8_t)'b')
        {
            app_sound_play(SND_GRANTED);
        }
        else if (rx == (uint8_t)'s')
        {
            app_sound_stop();
        }
#if (CFG_TEST_KEYS == 1)
        else if (rx == (uint8_t)'w')
        {
            /* Deliberate hang to show T19: open the box, press w, and the
             * watchdog must reset the chip with the latch closed.      */
            app_log_note("simulating a firmware hang...");
            while (drv_uart_tx_busy())
            {
                /* let the message out first */
            }
            for (;;)
            {
                /* no kick: the IWDG resets the chip */
            }
        }
#endif
        else
        {
            /* other keys ignored */
        }
    }
}

int main(void)
{
    drv_adc_block_t  block;
    drv_exti_event_t event;
    knock_event_t    knock;
    knock_pattern_t  saved_pattern;
    store_status_t   store;
    uint8_t          saved_profile = 0U;
    bool             oled_found;

    /* Read before anything else: the flag is cleared on read. */
    const bool reset_by_watchdog = drv_iwdg_caused_reset();

    /* Latch closed first: after a watchdog reset this is the first thing
     * the latch sees (the physical half of fail-secure).               */
    drv_servo_init(CFG_SERVO_LOCKED_US);

    drv_gpio_init();
    drv_timer_init();
    drv_uart_init();
    drv_adc_init();
    drv_exti_init();
    drv_buzzer_init();
    drv_i2c_init();
    oled_found = drv_oled_init();      /* optional: the lock works without it */

    app_display_init();
    app_ui_init();
    app_sound_init();
    app_temp_init();
    knock_capture_init();
    knock_analyzer_reset();

    /* Key and item type back from flash (CRC-checked). On the first start
     * after flashing new firmware the store forgets them instead.       */
    store = pattern_store_load(&saved_pattern, &saved_profile);
    app_profile_set(saved_profile);

    custody_init(drv_timer_now_us());
    threat_init(drv_timer_now_us());
    app_log_boot(reset_by_watchdog, oled_found, store,
                 (store == STORE_LOADED) ? saved_pattern.knock_count : 0U);

    /* T19: with a key -> IDLE_LOCKED, without -> WELCOME. Started last so
     * every module it notifies is ready.                               */
    fsm_lock_set_notify(&on_notify);
    fsm_lock_init((store == STORE_LOADED) ? &saved_pattern : NULL);

    app_sound_play(SND_ENROLL_STEP);   /* start-up chirp: buzzer path works */

    /* Watchdog last: the slow start-up steps are behind us. */
    drv_iwdg_start(CFG_IWDG_TIMEOUT_MS);

    for (;;)
    {
        const uint32_t now = drv_timer_now_us();

        /* 1  sensors: one ADC block every 8 ms (DMA) */
        if (drv_adc_get_block(&block))
        {
            knock_capture_process(&block);
            custody_process_block(&block, now);
            app_temp_process_block(&block);
            app_log_wave(block_peak_dev(&block));
        }

        /* 2  knocks: one peak feeds the rhythm (FSM) and the shake
         *    detector (threat, custody); peaks the lock caused itself
         *    (buzzer, servo) are dropped                               */
        while (knock_capture_pop(&knock))
        {
            if (actuators_busy(now))
            {
                app_log_knock_ignored();
            }
            else
            {
                const bool lid_shut = custody_lid_closed();
                const bool shaking  = in_shake(now);

                last_knock_dev = knock.amplitude;

                if (threat_on_vibration(now, lid_shut))
                {
                    /* Piezo: a force hit the box. LDR: dark means it is
                     * being carried, light means someone is at the lid. */
                    custody_on_shock(now);
                    fsm_lock_on_shake();        /* not a wrong rhythm */
                    shake_quiet       = true;
                    shake_quiet_until = now + CFG_SHAKE_QUIET_US;
                    app_display_on_shock(now);

                    if (lid_shut && !owner_present(fsm_lock_state()))
                    {
                        app_log_event("TRANSIT", "shock with the lid shut: box carried, no threat");
                    }
                }
                else if (shaking)
                {
                    shake_quiet_until = now + CFG_SHAKE_QUIET_US;  /* still shaking */
                }
                else
                {
                    fsm_lock_on_knock(&knock);
                }
            }
        }

        /* 3  buttons and timers; the lid state first, RESEAL and the
         *    relock countdown depend on it                             */
        drv_exti_task();
        fsm_lock_set_lid_closed(custody_lid_closed(), now);
        fsm_lock_set_alarm(threat_level() == THREAT_BREACH);

        if (drv_exti_get_event(&event))
        {
            /* CALIB with the box shut = custody report (display only);
             * with the box open it is the FSM's item menu (T15/T16).  */
            const bool shut = !owner_present(fsm_lock_state());

            fsm_lock_on_button(event);

            if ((event == BTN_EVT_CALIB) && shut)
            {
                app_display_show_report();
                app_log_status();
            }
        }

        fsm_lock_task(now);
        custody_task(now);

        /* 4  custody -> threat: light is evidence, temperature is not */
        {
            custody_event_t ce;

            while (custody_pop_event(&ce))
            {
                app_log_custody(ce);

                if (ce == CUST_EVT_LIGHT_JUMP)
                {
                    /* A new opening while BREACH is still latched is a
                     * further break-in: counted, siren again.          */
                    const bool already = (threat_level() == THREAT_BREACH);

                    threat_on_evidence(EV_LIGHT_JUMP, now);
                    if (already)
                    {
                        on_breach(now);
                    }
                }
                else if (ce == CUST_EVT_LIGHT_HOLD)
                {
                    threat_on_evidence(EV_LIGHT_HOLD, now);
                }
                else if ((ce == CUST_EVT_SHOCK) && !app_sound_siren_on())
                {
                    app_sound_play(SND_SHOCK);       /* counted: 1, 2, 3 */
                }
                else if (ce == CUST_EVT_CLEARED)
                {
                    app_display_refresh();
                }
                else if (ce == CUST_EVT_VERDICT)
                {
                    /* A break-in already has the siren; anything else that
                     * makes the verdict worse gets its own warning.     */
                    if (!app_sound_siren_on())
                    {
                        app_sound_play(SND_WARN);
                    }
                    app_display_refresh();
                }
                else
                {
                    /* logged only */
                }
            }
        }

        threat_task(now);
        {
            threat_note_t tn;

            while (threat_pop_note(&tn))
            {
                app_log_threat(&tn);

                if (tn.is_level_change)
                {
                    app_ui_set_threat(tn.to);
                    app_display_refresh();

                    if (tn.to == THREAT_BREACH)
                    {
                        on_breach(now);
                    }
                    else if (tn.to == THREAT_ALERT)
                    {
                        app_sound_play(SND_THREAT);   /* one warning chirp */
                    }
                    else
                    {
                        app_sound_siren_stop();       /* owner is back    */
                    }
                }
            }
        }

        /* 5  sensors change the rules: under ALERT one wrong rhythm locks */
        fsm_lock_set_fail_limit((threat_level() != THREAT_CALM)
                                ? CFG_ALERT_FAIL_LIMIT
                                : app_profile()->fail_limit);

        {
            const siren_event_t se = app_sound_siren_task(now, custody_lid_closed());

            if (se == SIREN_EV_PAUSED)
            {
                app_log_event("ALARM", "siren paused, lid shut: knock the key (15 s)");
                app_display_refresh();
            }
            else if (se == SIREN_EV_RESUMED)
            {
                app_log_event("ALARM", "siren back on: no key in time");
                app_display_refresh();
            }
            else if (se == SIREN_EV_ENDED)
            {
                app_log_alarm(false);
                app_display_refresh();
            }
            else
            {
                /* no change */
            }
        }

        /* 6  presentation */
        lockout_beeper(now);
        app_sound_task(now);
        app_ui_task(now, fsm_lock_remaining_s(now));
        app_display_task(now, fsm_lock_remaining_s(now), fsm_lock_fail_count());
        (void)drv_oled_task();          /* at most one OLED page (~3 ms) */
        app_log_telemetry(now);
        uart_keys();

        /* 7  reached only if every step above returned: otherwise the IWDG
         *    resets the chip and T19 closes the latch                   */
        drv_iwdg_kick();
    }
}
