/**
 * @file    app_log.c
 * @brief   UART presentation: SHOW view for people, DEBUG view for the console.
 *
 * ASCII only: multi-byte UTF-8 characters can be split between two received
 * chunks and turn into garbage in some terminals.
 *
 * SHOW line:   [mm:ss.t] TAG       message
 * DEBUG line:  [12345ms] EVENT ...  (parsed by custodybox_console.html)
 */

#include "app_log.h"
#include "drv_uart.h"
#include "drv_timer.h"
#include "knock_analyzer.h"
#include "knock_capture.h"
#include "app_temp.h"
#include "app_sound.h"
#include "app_profile.h"
#include "app_config.h"
#include <stddef.h>

#define BAR_WIDTH       ((uint32_t)40U)
#define WAV_BATCH       ((uint8_t)12U)       /* 12 blocks x 8 ms = 96 ms */
#define TLM_PERIOD_US   ((uint32_t)250000U)  /* 4 lines a second         */

static log_mode_t mode = LOG_SHOW;

/* ------------------------------------------------------------------------- */
/* Text helpers                                                               */
/* ------------------------------------------------------------------------- */

static void w(const char *text)  { (void)drv_uart_write(text); }
static void u(uint32_t value)    { (void)drv_uart_write_u32(value); }
static void nl(void)             { w("\r\n"); }

static void u2(uint32_t value)
{
    if (value < 10U)
    {
        w("0");
    }
    u(value);
}

/** @brief Signed tenths as "-12.3". */
static void tenths(int32_t value)
{
    uint32_t mag = (uint32_t)value;

    if (value < 0)
    {
        w("-");
        mag = (uint32_t)(-value);
    }
    u(mag / 10U);
    w(".");
    u(mag % 10U);
}

/** @brief A phrase as one token: spaces become '_' (for TLM). */
static void token(const char *s)
{
    while (*s != '\0')
    {
        (void)drv_uart_write_byte((uint8_t)((*s == ' ') ? '_' : *s));
        s++;
    }
}

static void pct_x10(uint16_t share_x1000)
{
    u((uint32_t)share_x1000 / 10U);
    w(".");
    u((uint32_t)share_x1000 % 10U);
    w("%");
}

/** @brief SHOW: "[mm:ss.t] TAG      " with the tag padded to 9 columns. */
static void tag(const char *name)
{
    const uint32_t ds  = drv_timer_now_us() / 100000U;
    const uint32_t sec = ds / 10U;
    uint8_t        len = 0U;

    w("[");
    u2((sec / 60U) % 100U);
    w(":");
    u2(sec % 60U);
    w(".");
    u(ds % 10U);
    w("] ");
    w(name);

    while ((name[len] != '\0') && (len < 9U))
    {
        len++;
    }
    while (len < 9U)
    {
        w(" ");
        len++;
    }
    w(" ");
}

static void indent(void)
{
    w("                    ");
}

/** @brief DEBUG: "[12345ms] " */
static void ms_stamp(void)
{
    w("[");
    u(drv_timer_now_us() / 1000U);
    w("ms] ");
}

/** @brief Rhythm as |===|==|=====| : segment length = share of the time. */
static void rhythm_bar(const knock_pattern_t *p)
{
    uint8_t i;

    if (p == NULL)
    {
        return;
    }

    w("|");
    for (i = 0U; i < p->interval_count; i++)
    {
        uint32_t len = ((uint32_t)p->share_x1000[i] * BAR_WIDTH + 500U) / 1000U;
        uint32_t k;

        for (k = 1U; k < ((len == 0U) ? 1U : len); k++)
        {
            w("=");
        }
        w("|");
    }
}

static const char *state_name(fsm_state_t s)
{
    const char *name;

    switch (s)
    {
        case FSM_WELCOME:        name = "WELCOME";        break;
        case FSM_IDLE_LOCKED:    name = "IDLE_LOCKED";    break;
        case FSM_LISTENING:      name = "LISTENING";      break;
        case FSM_UNLOCKED:       name = "UNLOCKED";       break;
        case FSM_LOCKOUT:        name = "LOCKOUT";        break;
        case FSM_ENROLL_FIRST:   name = "ENROLL_FIRST";   break;
        case FSM_ENROLL_CONFIRM: name = "ENROLL_CONFIRM"; break;
        case FSM_PROFILE_SELECT: name = "PROFILE_SELECT"; break;
        default:                 name = "?";              break;
    }

    return name;
}

/** @brief "   attempt  4 knocks  2.17 : 1.00 : 1.22   [49.4% 22.8% 27.8%]" */
static void dbg_pattern(const char *label, const knock_pattern_t *p)
{
    uint8_t i;

    if (p == NULL)
    {
        return;
    }

    w(label);
    u((uint32_t)p->knock_count);
    w(" knocks  ");
    for (i = 0U; i < p->interval_count; i++)
    {
        const uint16_t r = knock_analyzer_ratio_x100(p, i);

        w((i > 0U) ? " : " : "");
        u((uint32_t)(r / 100U));
        w(((r % 100U) < 10U) ? ".0" : ".");
        u((uint32_t)(r % 100U));
    }
    w("   [");
    for (i = 0U; i < p->interval_count; i++)
    {
        w((i > 0U) ? " " : "");
        pct_x10(knock_analyzer_share_pct_x10(p, i));
    }
    w("]\r\n");
}

/* ------------------------------------------------------------------------- */
/* DEBUG view                                                                 */
/* ------------------------------------------------------------------------- */

static void dbg_fsm(fsm_notify_t kind, const fsm_info_t *info, uint16_t knock_dev)
{
    const custody_record_t *r = custody_record();

    ms_stamp();

    switch (kind)
    {
        case FSM_N_STATE_ENTER:
            w("STATE ");
            w(state_name(info->state));
            nl();
            break;

        case FSM_N_KNOCK:
            w("knock ");
            u((uint32_t)info->knock_count);
            w(" dev=");
            u((uint32_t)knock_dev);
            nl();
            break;

        case FSM_N_GRANTED:
            w("GRANTED\r\n   custody  ");
            w(custody_verdict_name(r->verdict));
            w("  tamper=");
            u((uint32_t)r->tamper_count);
            w("  item=");
            w(app_profile()->name);
            w("  shocks=");
            u((uint32_t)r->shock_count);
            w("  lid_open_s=");
            u(r->light_open_s);
            w("  temp_out_s=");
            u(r->temp_out_s);
            w("  why=");
            token(custody_reason_text(r->reasons));
            nl();
            dbg_pattern("   attempt  ", info->attempt);
            break;

        case FSM_N_DENIED:
            w("DENIED ");
            w((info->result == KNOCK_FAIL_COUNT) ? "wrong knock count" : "wrong rhythm");
            w("  fails=");
            u((uint32_t)info->fail_count);
            nl();
            break;

        case FSM_N_LOCKOUT:
            w("LOCKOUT ");
            u(fsm_lock_lockout_total_us() / 1000000U);
            w("s #");
            u((uint32_t)info->fail_index);
            nl();
            break;

        case FSM_N_DISARMED:
            w("DISARMED alarm off by the key, box stays locked\r\n");
            dbg_pattern("   attempt  ", info->attempt);
            break;

        case FSM_N_ENROLL_STEP:
            w("ENROLL pass 1 accepted, knock it again\r\n");
            dbg_pattern("   pass1    ", info->attempt);
            break;

        case FSM_N_ENROLL_SAVED:
            w("ENROLL saved\r\n");
            dbg_pattern("   pattern  ", info->attempt);
            break;

        case FSM_N_ENROLL_FAIL:
            w("ENROLL failed, start again from pass 1\r\n");
            break;

        case FSM_N_ENROLL_ABORT:
            w((info->fail_index == FSM_ABORT_IDLE)
              ? "ENROLL cancelled (no knock for 60 s), key unchanged\r\n"
              : "ENROLL cancelled (CANCEL), key unchanged\r\n");
            break;

        case FSM_N_ENROLL_REFUSED:
            w("ENROLL refused: unlock first\r\n");
            break;

        case FSM_N_DISCARDED:
            w((info->fail_index == 1U) ? "DISCARDED shake, not a knock: not counted\r\n"
                                       : "DISCARDED too few knocks, not counted\r\n");
            break;

        case FSM_N_RELOCK_PAUSED:
            w("RELOCK held, lid open (");
            u((uint32_t)fsm_lock_remaining_s(drv_timer_now_us()));
            w("s left)\r\n");
            break;

        case FSM_N_RELOCK_RESUMED:
            w("RELOCK running, lid closed (");
            u((uint32_t)fsm_lock_remaining_s(drv_timer_now_us()));
            w("s)\r\n");
            break;

        case FSM_N_RESEAL_REFUSED:
            w("RESEAL refused: lid open\r\n");
            break;

        case FSM_N_PROFILE_NEXT:
        case FSM_N_PROFILE_SAVED:
            w((kind == FSM_N_PROFILE_NEXT) ? "PROFILE offer " : "PROFILE set ");
            u((uint32_t)info->fail_index + 1U);
            w(" ");
            w(app_profile_get(info->fail_index)->name);
            nl();
            break;

        case FSM_N_PROFILE_KEPT:
            w((info->fail_index == FSM_ABORT_IDLE)
              ? "PROFILE unchanged (timeout)\r\n" : "PROFILE unchanged (CANCEL)\r\n");
            break;

        default:
            w("?\r\n");
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* SHOW view                                                                  */
/* ------------------------------------------------------------------------- */

static void show_state(fsm_state_t s)
{
    switch (s)
    {
        case FSM_WELCOME:
            tag("WELCOME");
            w("no key yet - hold ENROLL 3 s to set one\r\n");
            break;

        case FSM_IDLE_LOCKED:
            tag("LOCKED");
            w("latch closed, listening for knocks\r\n");
            break;

        case FSM_UNLOCKED:
            tag("OPEN");
            w("latch open - relocks 10 s after the lid is closed (RESEAL = now)\r\n");
            break;

        case FSM_LOCKOUT:
            tag("LOCKOUT");
            w("knocking ignored for ");
            u(fsm_lock_lockout_total_us() / 1000000U);
            w(" s (lockout #");
            u((uint32_t)fsm_lock_lockout_step());
            w(")\r\n");
            break;

        case FSM_ENROLL_FIRST:
            tag("ENROLL");
            w("pass 1/2 - knock the new rhythm (3-9 knocks)\r\n");
            break;

        case FSM_ENROLL_CONFIRM:
            tag("ENROLL");
            w("pass 2/2 - the same rhythm again\r\n");
            break;

        case FSM_PROFILE_SELECT:
            tag("ITEM");
            w("CALIB = next, RESEAL = save, CANCEL = back\r\n");
            break;

        case FSM_LISTENING:
        default:
            break;      /* the knock lines show it */
    }
}

static void show_fsm(fsm_notify_t kind, const fsm_info_t *info)
{
    switch (kind)
    {
        case FSM_N_STATE_ENTER:
            show_state(info->state);
            break;

        case FSM_N_KNOCK:
        {
            uint8_t i;

            tag("KNOCK");
            for (i = 0U; i < info->knock_count; i++)
            {
                w("o ");
            }
            nl();
            break;
        }

        case FSM_N_GRANTED:
        {
            const custody_record_t *r = custody_record();

            tag("ACCESS");
            w(">>> GRANTED <<<\r\n");
            indent();
            rhythm_bar(info->attempt);
            nl();
            indent();
            w(app_profile()->name);
            w(": ");
            w(custody_verdict_name(r->verdict));
            if (r->verdict != CUSTODY_INTACT)
            {
                w(" (");
                w(custody_reason_text(r->reasons));
                w(")");
            }
            nl();
            break;
        }

        case FSM_N_DENIED:
            tag("ACCESS");
            w("xxx DENIED xxx   ");
            w((info->result == KNOCK_FAIL_COUNT) ? "wrong number of knocks" : "wrong rhythm");
            w("   strike ");
            u((uint32_t)info->fail_count);
            w("/");
            u((uint32_t)fsm_lock_fail_limit());
            nl();
            break;

        case FSM_N_DISARMED:
            tag("ALARM");
            w("disarmed by the owner's key - box stays locked, evidence kept\r\n");
            break;

        case FSM_N_LOCKOUT:
            tag("LOCKOUT");
            w("!! too many wrong rhythms - lockout ");
            u(fsm_lock_lockout_total_us() / 1000000U);
            w(" s\r\n");
            break;

        case FSM_N_ENROLL_STEP:
            tag("ENROLL");
            w("pass 1 ok\r\n");
            indent();
            rhythm_bar(info->attempt);
            nl();
            break;

        case FSM_N_ENROLL_SAVED:
            tag("ENROLL");
            w(">>> NEW KEY SET <<<  close the lid to lock\r\n");
            indent();
            rhythm_bar(info->attempt);
            nl();
            break;

        case FSM_N_ENROLL_FAIL:
            tag("ENROLL");
            w((info->result == KNOCK_FAIL_RHYTHM) ? "passes did not match - start again\r\n"
                                                  : "need 3-9 knocks - start again\r\n");
            break;

        case FSM_N_ENROLL_ABORT:
            tag("ENROLL");
            w("cancelled - key unchanged\r\n");
            break;

        case FSM_N_ENROLL_REFUSED:
            tag("ENROLL");
            w("refused - open the box first\r\n");
            break;

        case FSM_N_RELOCK_PAUSED:
            tag("LID");
            w("open - relock countdown held\r\n");
            break;

        case FSM_N_RELOCK_RESUMED:
            tag("LID");
            w("closed - relocking in ");
            u((uint32_t)fsm_lock_remaining_s(drv_timer_now_us()));
            w(" s\r\n");
            break;

        case FSM_N_RESEAL_REFUSED:
            tag("RESEAL");
            w("refused - close the lid first\r\n");
            break;

        case FSM_N_PROFILE_NEXT:
        {
            const app_profile_t *pf = app_profile_get(info->fail_index);

            tag("ITEM");
            u((uint32_t)info->fail_index + 1U);
            w(" ");
            w(pf->name);
            w(" - ");
            w(pf->rule1);
            w(", ");
            w(pf->rule2);
            nl();
            break;
        }

        case FSM_N_PROFILE_SAVED:
            tag("ITEM");
            w(">>> ");
            w(app_profile_get(info->fail_index)->name);
            w(" <<<\r\n");
            break;

        case FSM_N_PROFILE_KEPT:
            tag("ITEM");
            w("unchanged\r\n");
            break;

        default:
            break;      /* DISCARDED: one or two stray taps */
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void app_log_set_mode(log_mode_t m)
{
    mode = m;
}

log_mode_t app_log_mode(void)
{
    return mode;
}

void app_log_boot(bool by_watchdog, bool oled_found, store_status_t store, uint8_t stored_knocks)
{
    w("\r\n\r\n  +--------------------------------------------------+\r\n");
    w("  |   C U S T O D Y B O X    ::  acoustic key vault  |\r\n");
    w("  +--------------------------------------------------+\r\n");

    w("   boot     ");
    w(by_watchdog ? "WATCHDOG RESET - latch forced closed" : "power on");
    nl();

    w("   key      ");
    if (store == STORE_LOADED)
    {
        w("restored from flash, ");
        u((uint32_t)stored_knocks);
        w(" knocks");
    }
    else if (store == STORE_NEW_FIRMWARE)
    {
        w("NEW FIRMWARE - old key erased, hold ENROLL 3 s");
    }
    else
    {
        w("none yet - hold ENROLL 3 s to set one");
    }
    nl();

    w("   item     ");
    w(app_profile()->name);
    nl();
    w("   display  ");
    w(oled_found ? "OLED ok" : "no OLED");
    nl();
    w("  ----------------------------------------------------\r\n");

    if (mode == LOG_DEBUG)
    {
        if (by_watchdog)
        {
            w("RESET CAUSE: WATCHDOG -> restarted locked\r\n");
        }
        if (store == STORE_NEW_FIRMWARE)
        {
            w("FLASH new firmware: old key erased\r\n");
        }
    }
}

void app_log_fsm(fsm_notify_t kind, const fsm_info_t *info, uint16_t knock_dev)
{
    if (info != NULL)
    {
        if (mode == LOG_DEBUG)
        {
            dbg_fsm(kind, info, knock_dev);
        }
        else
        {
            show_fsm(kind, info);
        }
    }
}

void app_log_custody(custody_event_t event)
{
    const custody_record_t *r = custody_record();

    if (mode == LOG_DEBUG)
    {
        switch (event)
        {
            case CUST_EVT_LIGHT_JUMP:
            case CUST_EVT_LIGHT_HOLD:
                w((event == CUST_EVT_LIGHT_JUMP) ? "LIGHT jump " : "LIGHT hold ");
                u((uint32_t)r->brightness);
                w(" over sealed baseline ");
                u((uint32_t)r->baseline);
                nl();
                break;

            case CUST_EVT_TEMP_OUT:
                w("TEMP out of band\r\n");
                break;

            case CUST_EVT_ARMED:
                w("SEAL armed, sealed brightness ");
                u((uint32_t)r->baseline);
                nl();
                break;

            case CUST_EVT_SHOCK:
                w("SHOCK ");
                u((uint32_t)r->shock_count);
                nl();
                break;

            case CUST_EVT_HEAT_LIGHT:
                w("HEATLIGHT lid open while too warm: light dose x2\r\n");
                break;

            case CUST_EVT_CLEARED:
                w("CUSTODY cleared verdict ");
                w(custody_verdict_name(r->verdict));
                w(" why=");
                token(custody_reason_text(r->reasons));
                w(" breakins=");
                u((uint32_t)r->tamper_count);
                nl();
                break;

            case CUST_EVT_VERDICT:
            default:
                w("CUSTODY verdict ");
                w(custody_verdict_name(r->verdict));
                w(" why=");
                token(custody_reason_text(r->reasons));
                nl();
                break;
        }
    }
    else
    {
        switch (event)
        {
            case CUST_EVT_ARMED:
                tag("SEAL");
                w("armed - lid closed and dark\r\n");
                break;

            case CUST_EVT_TEMP_OUT:
                tag("TEMP");
                w("outside the safe band for ");
                w(app_profile()->name);
                nl();
                break;

            case CUST_EVT_SHOCK:
                tag("SHOCK");
                w("box shaken or struck #");
                u((uint32_t)r->shock_count);
                nl();
                break;

            case CUST_EVT_HEAT_LIGHT:
                tag("LIGHT");
                w("open while too warm - light dose counts double\r\n");
                break;

            case CUST_EVT_CLEARED:
                tag("CUSTODY");
                w("now ");
                w(custody_verdict_name(r->verdict));
                w(" (break-ins on record: ");
                u((uint32_t)r->tamper_count);
                w(")\r\n");
                break;

            case CUST_EVT_VERDICT:
                tag("CUSTODY");
                w(custody_verdict_name(r->verdict));
                w(" (");
                w(custody_reason_text(r->reasons));
                w(")\r\n");
                break;

            default:
                break;      /* light events appear as threat EVIDENCE */
        }
    }
}

void app_log_threat(const threat_note_t *n)
{
    if (n == NULL)
    {
        return;
    }

    if (mode == LOG_DEBUG)
    {
        w("THREAT ");
        if (n->is_level_change)
        {
            w(threat_level_name(n->from));
            w("->");
            w(threat_level_name(n->to));
        }
        else
        {
            w("+");
            u((uint32_t)n->points);
            w(" ");
            w(threat_evidence_name(n->evidence));
        }
        w(" score=");
        u((uint32_t)n->score);
        nl();
    }
    else if (n->is_level_change)
    {
        tag("THREAT");
        w(threat_level_name(n->from));
        w(" -> ");
        w(threat_level_name(n->to));
        w((n->to == THREAT_ALERT) ? "   (one wrong rhythm = lockout)\r\n" : "\r\n");
    }
    else
    {
        tag("EVIDENCE");
        w("+");
        u((uint32_t)n->points);
        w(" ");
        w(threat_evidence_name(n->evidence));
        w("   score ");
        u((uint32_t)n->score);
        nl();
    }
}

void app_log_store(bool ok)
{
    if (mode == LOG_DEBUG)
    {
        w(ok ? "FLASH pattern saved, slot " : "FLASH save FAILED, slot ");
        u((uint32_t)pattern_store_slots_used());
        nl();
    }
    else
    {
        tag("FLASH");
        w(ok ? "saved - survives power loss\r\n" : "!! save failed - kept in RAM until reset\r\n");
    }
}

void app_log_alarm(bool siren_on)
{
    const uint16_t n = custody_record()->tamper_count;

    if (mode == LOG_DEBUG)
    {
        ms_stamp();
        if (siren_on)
        {
            w("ALARM siren ON, break-in #");
            u((uint32_t)n);
            nl();
        }
        else
        {
            w("ALARM siren off\r\n");
        }
    }
    else
    {
        tag("ALARM");
        if (siren_on)
        {
            w("!!! BREAK-IN #");
            u((uint32_t)n);
            w(" - SIREN !!!\r\n");
        }
        else
        {
            w("siren off - knock the key to clear\r\n");
        }
    }
}

void app_log_knock_ignored(void)
{
    if (mode == LOG_DEBUG)
    {
        w("  (knock ignored: own actuator)\r\n");
    }
}

void app_log_status(void)
{
    const custody_record_t *r  = custody_record();
    const app_profile_t    *pf = app_profile();
    int16_t                 t  = 0;

    if (mode == LOG_DEBUG)
    {
        w("noise mean=");
        u((uint32_t)knock_capture_noise_mean());
        w("  sigma=");
        u((uint32_t)knock_capture_noise_sigma());
        w("  peak=");
        u((uint32_t)knock_capture_noise_peak());
        w("  thr=");
        u((uint32_t)knock_capture_threshold());
        nl();

        w("REPORT item=");
        w(pf->name);
        w(" verdict=");
        w(custody_verdict_name(r->verdict));
        w(" tamper=");
        u((uint32_t)r->tamper_count);
        w(" shocks=");
        u((uint32_t)r->shock_count);
        w(" lid_open_s=");
        u(r->light_open_s);
        w(" temp_out_s=");
        u(r->temp_out_s);
        nl();
    }
    else
    {
        tag("REPORT");
        w(pf->name);
        w(": ");
        w(custody_verdict_name(r->verdict));
        w(" (");
        w(custody_reason_text(r->reasons));
        w(")\r\n");
        indent();
        w("break-ins ");
        u((uint32_t)r->tamper_count);
        w(", shocks ");
        u((uint32_t)r->shock_count);
        w(", lid open ");
        u(r->light_open_s);
        w(" s");
        if (pf->temp_watch && app_temp_get(&t))
        {
            w(", temp ");
            tenths((int32_t)t);
            w(" C, out of band ");
            u(r->temp_out_s);
            w(" s");
        }
        nl();
    }
}

void app_log_event(const char *name, const char *text)
{
    if (mode == LOG_DEBUG)
    {
        ms_stamp();
        w(name);
        w(" ");
    }
    else
    {
        tag(name);
    }
    w(text);
    nl();
}

void app_log_note(const char *text)
{
    if (mode == LOG_SHOW)
    {
        tag("TEST");
    }
    w(text);
    nl();
}

/* ------------------------------------------------------------------------- */
/* Console streams (DEBUG view only)                                          */
/* ------------------------------------------------------------------------- */

static uint16_t wav_buf[WAV_BATCH];
static uint8_t  wav_n   = 0U;
static uint32_t tlm_ref = 0U;

void app_log_wave(uint16_t peak_dev)
{
    if (mode != LOG_DEBUG)
    {
        wav_n = 0U;
        return;
    }

    wav_buf[wav_n] = peak_dev;
    wav_n++;

    if (wav_n >= WAV_BATCH)
    {
        uint8_t i;

        w("WAV");
        for (i = 0U; i < WAV_BATCH; i++)
        {
            w(" ");
            u((uint32_t)wav_buf[i]);
        }
        nl();
        wav_n = 0U;
    }
}

void app_log_telemetry(uint32_t now_us)
{
    const custody_record_t *r = custody_record();
    int16_t                 t = 0;

    if ((mode != LOG_DEBUG) || ((uint32_t)(now_us - tlm_ref) < TLM_PERIOD_US))
    {
        return;
    }
    tlm_ref = now_us;

    /* key=value pairs: the console ignores keys it does not know */
    w("TLM st=");    w(state_name(fsm_lock_state()));
    w(" lvl=");      w(threat_level_name(threat_level()));
    w(" sc=");       u((uint32_t)threat_score());
    w(" ldr=");      u((uint32_t)r->brightness);
    w(" base=");     u((uint32_t)r->baseline);
    w(" arm=");      w(custody_arm_name(r->arm));
    w(" ver=");      w(custody_verdict_name(r->verdict));
    w(" tam=");      u((uint32_t)r->tamper_count);
    w(" bo=");       w(r->breakin_open ? "1" : "0");
    w(" t=");
    if (app_temp_get(&t))
    {
        tenths((int32_t)t);
    }
    else
    {
        w("na");
    }
    w(" fl=");       u((uint32_t)fsm_lock_fail_count());
    w(" lim=");      u((uint32_t)fsm_lock_fail_limit());
    w(" rem=");      u((uint32_t)fsm_lock_remaining_s(now_us));
    w(" key=");      w(fsm_lock_has_pattern() ? "1" : "0");
    w(" thr=");      u((uint32_t)knock_capture_threshold());
    w(" sens=");     u((uint32_t)knock_capture_sensitivity_x10());
    w(" lid=");      w(custody_lid_closed() ? "1" : "0");
    w(" hold=");     w(fsm_lock_relock_paused() ? "1" : "0");
    w(" lks=");      u((uint32_t)fsm_lock_lockout_step());
    w(" lkt=");      u(fsm_lock_lockout_total_us() / 1000000U);
    w(" sir=");      w(!app_sound_siren_on() ? "0" : (app_sound_siren_listening() ? "2" : "1"));
    w(" prof=");     w(app_profile()->name);
    w(" cand=");     w(app_profile_get(fsm_lock_profile_candidate())->name);
    w(" shk=");      u((uint32_t)r->shock_count);
    w(" lexp=");     u(r->light_open_s);
    w(" tout=");     u(r->temp_out_s);
    w(" why=");      token(custody_reason_text(r->reasons));
    nl();
}
