/**
 * @file    app_display.c
 * @brief   Screen layouts for the 128x64 OLED.
 *
 * Every screen: header (name, threat tag, temperature), a rule at y = 10,
 * a large word (size 2) and at most two lines of detail. A result screen
 * (GRANTED, DENIED, ...) stays 2.5 s; GRANTED stays while the box is open.
 */

#include "app_display.h"
#include "app_config.h"
#include "drv_oled.h"
#include "drv_timer.h"
#include "app_temp.h"
#include "app_sound.h"
#include "app_profile.h"
#include "custody_monitor.h"
#include "threat_monitor.h"
#include <stddef.h>

#define RESULT_HOLD_US    ((uint32_t)2500000U)
#define REFRESH_US        ((uint32_t)1000000U)
#define BAR_X             ((uint8_t)4U)
#define BAR_W             ((uint8_t)120U)
#define BAR_H             ((uint8_t)6U)
#define LINE_A            ((uint8_t)40U)    /* first detail line  */
#define LINE_B            ((uint8_t)52U)    /* second detail line */

typedef enum
{
    RES_NONE = 0,
    RES_GRANTED,
    RES_DENIED,
    RES_ENROLL_STEP,
    RES_ENROLL_SAVED,
    RES_ENROLL_FAIL,
    RES_ENROLL_ABORT,
    RES_ENROLL_REFUSED,
    RES_RESEAL_REFUSED,
    RES_PROFILE_SAVED,
    RES_DISARMED
} result_view_t;

static fsm_state_t     state        = FSM_WELCOME;
static uint8_t         knocks       = 0U;
static result_view_t   result       = RES_NONE;
static knock_result_t  why          = KNOCK_MATCH;
static knock_pattern_t attempt;
static bool            have_attempt = false;
static uint32_t        result_since = 0U;
static bool            result_new   = false;
static uint8_t         report_page  = 0U;     /* 0 off, 1 checks, 2 history */
static uint32_t        report_since = 0U;
static bool            report_new   = false;
static uint32_t        shock_at     = 0U;
static bool            shock_shown  = false;

#define SHOCK_SHOW_US     ((uint32_t)3000000U)
static uint32_t        last_draw    = 0U;
static bool            need_draw    = true;

/* ------------------------------------------------------------------------- */
/* Text helpers: build a line in a small buffer, then draw it.               */
/* ------------------------------------------------------------------------- */

static uint8_t put_u(char *buf, uint8_t pos, uint32_t value)
{
    char     tmp[10];
    uint8_t  n = 0U;
    uint32_t v = value;

    do
    {
        tmp[n] = (char)('0' + (char)(v % 10U));
        v /= 10U;
        n++;
    } while ((v > 0U) && (n < 10U));

    while (n > 0U)
    {
        n--;
        buf[pos] = tmp[n];
        pos++;
    }

    buf[pos] = '\0';
    return pos;
}

static uint8_t put_s(char *buf, uint8_t pos, const char *s)
{
    while (*s != '\0')
    {
        buf[pos] = *s;
        pos++;
        s++;
    }

    buf[pos] = '\0';
    return pos;
}

/** @brief Tenths of a degree as "28.4". */
static uint8_t put_dC(char *buf, uint8_t pos, int16_t dC)
{
    uint8_t  p = pos;
    uint32_t m = (uint32_t)dC;

    if (dC < 0)
    {
        p = put_s(buf, p, "-");
        m = (uint32_t)(-(int32_t)dC);
    }

    p = put_u(buf, p, m / 10U);
    p = put_s(buf, p, ".");
    return put_u(buf, p, m % 10U);
}

/** @brief "<prefix><number><suffix>" on one line. */
static void line_num(uint8_t y, const char *prefix, uint32_t n, const char *suffix)
{
    char    line[24];
    uint8_t p = put_s(line, 0U, prefix);

    p = put_u(line, p, n);
    (void)put_s(line, p, suffix);
    drv_oled_text(4U, y, line, 1U);
}

/** @brief A rhythm as proportional segments, one per interval. */
static void draw_bar(uint8_t y, const knock_pattern_t *p)
{
    uint8_t x = BAR_X;
    uint8_t i;

    for (i = 0U; i < p->interval_count; i++)
    {
        uint8_t w = (uint8_t)(((uint32_t)p->share_x1000[i] * BAR_W) / 1000U);

        if (w < 3U)
        {
            w = 3U;
        }
        drv_oled_rect(x, y, (uint8_t)(w - 1U), BAR_H, true);
        x = (uint8_t)(x + w);
    }
}

static void draw_header(void)
{
    char    line[12];
    int16_t t = 0;

    drv_oled_text(0U, 1U, "CUSTODYBOX", 1U);

    if (threat_level() == THREAT_ALERT)
    {
        drv_oled_text(66U, 1U, "ALRT", 1U);
    }
    else if (threat_level() == THREAT_BREACH)
    {
        drv_oled_text(66U, 1U, "BRCH", 1U);
    }
    else
    {
        /* calm: no tag */
    }

    if (app_temp_get(&t))
    {
        uint8_t p = put_dC(line, 0U, t);
        (void)put_s(line, p, "C");
        drv_oled_text(94U, 1U, line, 1U);
    }

    drv_oled_rect(0U, 10U, 128U, 1U, true);
}

/** @brief Threat score as a bar beside the big word, marks at 50 and 80. */
static void draw_threat_meter(void)
{
    const uint8_t x = 84U, y = 18U, w = 42U, h = 10U;
    uint32_t      score = (uint32_t)threat_score();

    if (score > 100U)
    {
        score = 100U;
    }

    drv_oled_rect(x, y, w, h, false);
    if (score > 0U)
    {
        drv_oled_rect((uint8_t)(x + 1U), (uint8_t)(y + 1U),
                      (uint8_t)((score * (uint32_t)(w - 2U)) / 100U), (uint8_t)(h - 2U), true);
    }
    drv_oled_rect((uint8_t)(x + 1U + (((uint32_t)CFG_THREAT_ALERT_ENTER * (w - 2U)) / 100U)),
                  (uint8_t)(y + h + 1U), 1U, 3U, true);
    drv_oled_rect((uint8_t)(x + 1U + (((uint32_t)CFG_THREAT_BREACH * (w - 2U)) / 100U)),
                  (uint8_t)(y + h + 1U), 1U, 3U, true);
}

/** @brief "BROKEN: break-in" — the verdict and its most serious reason. */
static void draw_verdict(uint8_t y)
{
    const custody_record_t *r = custody_record();
    char                    line[24];
    uint8_t                 p = put_s(line, 0U, custody_verdict_name(r->verdict));

    if (r->verdict != CUSTODY_INTACT)
    {
        p = put_s(line, p, ": ");
        (void)put_s(line, p, custody_reason_text(r->reasons));
    }
    drv_oled_text(4U, y, line, 1U);
}

static void draw_relock_line(uint8_t y, uint8_t remaining_s)
{
    if (fsm_lock_relock_paused())
    {
        drv_oled_text(4U, y, "Lid open: timer held", 1U);
    }
    else
    {
        line_num(y, "Relock in ", remaining_s, " s");
    }
}

/* ------------------------------------------------------------------------- */
/* Screens                                                                    */
/* ------------------------------------------------------------------------- */

/** @brief Report page 1: only the checks of the active item type. */
static void draw_checks(void)
{
    const custody_record_t *r  = custody_record();
    const app_profile_t    *pf = app_profile();
    char                    line[24];
    uint8_t                 p;
    uint8_t                 y  = 34U;

    p = put_s(line, 0U, "CHECKS ");
    (void)put_s(line, p, pf->name);
    drv_oled_text(4U, 13U, line, 1U);
    drv_oled_rect(0U, 22U, 128U, 1U, true);

    draw_verdict(25U);

    if (pf->light_limit_s > 0U)
    {
        p = put_s(line, 0U, "Light ");
        p = put_u(line, p, r->light_open_s);
        p = put_s(line, p, "/");
        p = put_u(line, p, (uint32_t)pf->light_limit_s);
        (void)put_s(line, p, " s");
        drv_oled_text(4U, y, line, 1U);
        y = (uint8_t)(y + 9U);
    }

    if (pf->shock_limit > 0U)
    {
        p = put_s(line, 0U, "Shock ");
        p = put_u(line, p, (uint32_t)r->shock_count);
        p = put_s(line, p, "/");
        (void)put_u(line, p, (uint32_t)pf->shock_limit);
        drv_oled_text(4U, y, line, 1U);
        y = (uint8_t)(y + 9U);
    }

    if (pf->temp_watch)
    {
        int16_t t = 0;

        p = put_s(line, 0U, "T ");
        if (app_temp_get(&t))
        {
            p = put_dC(line, p, t);
        }
        p = put_s(line, p, " out ");
        p = put_u(line, p, r->temp_out_s);
        p = put_s(line, p, "/");
        p = put_u(line, p, (uint32_t)pf->temp_limit_s);
        (void)put_s(line, p, " s");
        drv_oled_text(4U, y, line, 1U);
        y = (uint8_t)(y + 9U);
    }

    if (y == 34U)
    {
        drv_oled_text(4U, 34U, "No item checks", 1U);
        drv_oled_text(4U, 43U, "Light = break-in", 1U);
    }

    drv_oled_text(4U, 56U, "CALIB > history", 1U);
}

/** @brief Report page 2: break-in history, kept until power-off. */
static void draw_history(void)
{
    const custody_record_t *r = custody_record();
    char                    line[24];
    uint8_t                 p;

    drv_oled_text(4U, 13U, "HISTORY", 1U);
    drv_oled_rect(0U, 22U, 128U, 1U, true);

    line_num(25U, "Break-ins: ", (uint32_t)r->tamper_count, "");

    if (r->tamper_count == 0U)
    {
        drv_oled_text(4U, 34U, "None since power-on", 1U);
    }
    else
    {
        const uint32_t ago_s = (uint32_t)(drv_timer_now_us() - r->last_breakin_us) / 1000000U;

        p = put_s(line, 0U, "Last: ");
        if (ago_s < 120U)
        {
            p = put_u(line, p, ago_s);
            (void)put_s(line, p, " s ago");
        }
        else
        {
            p = put_u(line, p, ago_s / 60U);
            (void)put_s(line, p, " min ago");
        }
        drv_oled_text(4U, 34U, line, 1U);
        drv_oled_text(4U, 43U, r->breakin_open ? "Alarm not answered" : "Answered by key", 1U);
    }
}

static void draw_profile_select(void)
{
    const uint8_t        c  = fsm_lock_profile_candidate();
    const app_profile_t *pf = app_profile_get(c);
    char                 line[24];
    uint8_t              p;

    p = put_s(line, 0U, "ITEM TYPE ");
    p = put_u(line, p, (uint32_t)c + 1U);
    p = put_s(line, p, "/");
    p = put_u(line, p, (uint32_t)APP_PROFILE_COUNT);
    (void)put_s(line, p, (c == app_profile_id()) ? " (now)" : "");
    drv_oled_text(4U, 13U, line, 1U);
    drv_oled_text(4U, 22U, pf->name, 2U);
    drv_oled_text(4U, 39U, pf->rule1, 1U);
    drv_oled_text(4U, 47U, pf->rule2, 1U);
    drv_oled_text(4U, 56U, "CALIB>  RESEAL=save", 1U);
}

static void draw_state(uint8_t remaining_s, uint8_t fail_count)
{
    char    line[24];
    uint8_t p;

    switch (state)
    {
        case FSM_WELCOME:
            drv_oled_text(4U, 16U, "WELCOME", 2U);
            drv_oled_text(4U, LINE_A, "No key yet", 1U);
            drv_oled_text(4U, LINE_B, "Hold ENROLL 3 s", 1U);
            break;

        case FSM_LISTENING:
            drv_oled_text(4U, 16U, "LISTEN", 2U);
            line_num(LINE_A, "Knocks: ", knocks, "");
            break;

        case FSM_UNLOCKED:
            drv_oled_text(4U, 16U, "OPEN", 2U);
            draw_relock_line(LINE_A, remaining_s);
            if (custody_record()->verdict != CUSTODY_INTACT)
            {
                draw_verdict(LINE_B);            /* e.g. "WARN: shocks" */
            }
            else
            {
                drv_oled_text(4U, LINE_B, fsm_lock_relock_paused() ? "Close lid to relock"
                                                                   : "RESEAL = lock now", 1U);
            }
            break;

        case FSM_LOCKOUT:
            drv_oled_text(4U, 16U, "LOCKOUT", 2U);
            p = put_s(line, 0U, "Wait ");
            p = put_u(line, p, (uint32_t)remaining_s);
            p = put_s(line, p, " s   #");
            (void)put_u(line, p, (uint32_t)fsm_lock_lockout_step());
            drv_oled_text(4U, LINE_A, line, 1U);
            drv_oled_text(4U, LINE_B, (app_sound_siren_on() && !app_sound_siren_listening())
                                      ? "SIREN ON" : "Knocking ignored", 1U);
            break;

        case FSM_ENROLL_FIRST:
        case FSM_ENROLL_CONFIRM:
            drv_oled_text(4U, 16U, "ENROLL", 2U);
            drv_oled_text(4U, LINE_A, (state == FSM_ENROLL_FIRST) ? "Pass 1 of 2" : "Pass 2 of 2", 1U);
            line_num(LINE_B, "Knocks: ", knocks, "");
            break;

        case FSM_PROFILE_SELECT:
            draw_profile_select();
            break;

        case FSM_IDLE_LOCKED:
        default:
            if (threat_level() == THREAT_BREACH)
            {
                drv_oled_text(4U, 16U, "ALARM", 2U);
                draw_threat_meter();
                line_num(LINE_A, "Break-in x", custody_record()->tamper_count, "");
                if (app_sound_siren_listening())
                {
                    line_num(LINE_B, "Knock key now: ",
                             app_sound_siren_listen_left_s(drv_timer_now_us()), " s");
                }
                else if (app_sound_siren_on())
                {
                    drv_oled_text(4U, LINE_B, "SIREN: shut the lid", 1U);
                }
                else
                {
                    drv_oled_text(4U, LINE_B, "Knock key: disarm", 1U);
                }
            }
            else
            {
                drv_oled_text(4U, 16U, "LOCKED", 2U);
                draw_threat_meter();
                if (custody_record()->verdict != CUSTODY_INTACT)
                {
                    draw_verdict(LINE_A);        /* e.g. "WARN: shocks" */
                }
                else
                {
                    p = put_s(line, 0U, "Item ");
                    (void)put_s(line, p, app_profile()->name);
                    drv_oled_text(4U, LINE_A, line, 1U);
                }
                if (shock_shown && ((uint32_t)(drv_timer_now_us() - shock_at) < SHOCK_SHOW_US))
                {
                    /* piezo + LDR: a shock with the lid shut is transport */
                    line_num(LINE_B, custody_lid_closed() ? "Moving: shock " : "Shock ",
                             custody_record()->shock_count, "");
                }
                else
                {
                    p = put_s(line, 0U, (threat_level() == THREAT_ALERT) ? "ALERT  tries " : "Tries ");
                    p = put_u(line, p, (uint32_t)fail_count);
                    p = put_s(line, p, "/");
                    (void)put_u(line, p, (uint32_t)fsm_lock_fail_limit());
                    drv_oled_text(4U, LINE_B, line, 1U);
                }
            }
            break;
    }
}

static void draw_result(uint8_t remaining_s)
{
    switch (result)
    {
        case RES_GRANTED:
            drv_oled_text(4U, 14U, "GRANTED", 2U);
            draw_verdict(32U);
            {
                char    line[24];
                uint8_t p = put_s(line, 0U, "Item ");
                (void)put_s(line, p, app_profile()->name);
                drv_oled_text(4U, 42U, line, 1U);
            }
            if (state == FSM_UNLOCKED)
            {
                draw_relock_line(55U, remaining_s);
            }
            break;

        case RES_DISARMED:
            drv_oled_text(4U, 14U, "DISARMED", 2U);
            drv_oled_text(4U, 32U, "Alarm off", 1U);
            drv_oled_text(4U, 42U, "Box stays locked", 1U);
            draw_verdict(54U);
            break;

        case RES_DENIED:
            drv_oled_text(4U, 14U, "DENIED", 2U);
            if (have_attempt)
            {
                draw_bar(LINE_A, &attempt);   /* the attempt only, never the key */
            }
            drv_oled_text(4U, LINE_B, (why == KNOCK_FAIL_COUNT) ? "Wrong knock count" : "Wrong rhythm", 1U);
            break;

        case RES_ENROLL_STEP:
            drv_oled_text(4U, 14U, "PASS 1 OK", 2U);
            if (have_attempt)
            {
                draw_bar(LINE_A, &attempt);
            }
            drv_oled_text(4U, LINE_B, "Knock it again", 1U);
            break;

        case RES_ENROLL_SAVED:
            drv_oled_text(4U, 14U, "KEY SAVED", 2U);
            if (have_attempt)
            {
                draw_bar(LINE_A, &attempt);
            }
            drv_oled_text(4U, LINE_B, "Close lid to lock", 1U);
            break;

        case RES_ENROLL_FAIL:
            drv_oled_text(4U, 14U, "TRY AGAIN", 2U);
            drv_oled_text(4U, LINE_A, (why == KNOCK_FAIL_RHYTHM) ? "Passes differed" : "Need 3-9 knocks", 1U);
            drv_oled_text(4U, LINE_B, "Knock pass 1 again", 1U);
            break;

        case RES_ENROLL_ABORT:
            drv_oled_text(4U, 14U, "CANCELLED", 2U);
            drv_oled_text(4U, LINE_A, "Key unchanged", 1U);
            break;

        case RES_ENROLL_REFUSED:
            drv_oled_text(4U, 14U, "REFUSED", 2U);
            drv_oled_text(4U, LINE_A, "Open the box first", 1U);
            break;

        case RES_RESEAL_REFUSED:
            drv_oled_text(4U, 14U, "LID OPEN", 2U);
            drv_oled_text(4U, LINE_A, "Close the lid first", 1U);
            break;

        case RES_PROFILE_SAVED:
        default:
            drv_oled_text(4U, 14U, "ITEM SET", 2U);
            drv_oled_text(4U, 34U, app_profile()->name, 1U);
            drv_oled_text(4U, 44U, app_profile()->rule1, 1U);
            drv_oled_text(4U, 54U, app_profile()->rule2, 1U);
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void app_display_init(void)
{
    state     = FSM_WELCOME;
    result    = RES_NONE;
    report_page = 0U;
    need_draw = true;
}

void app_display_on_state(fsm_state_t s)
{
    state     = s;
    knocks    = 0U;
    report_page = 0U;           /* a report belongs to the moment it was asked */

    if ((result == RES_GRANTED) && (s != FSM_UNLOCKED))
    {
        result = RES_NONE;
    }
    need_draw = true;
}

void app_display_on_knock(uint8_t count)
{
    knocks    = count;
    result    = RES_NONE;
    report_page = 0U;
    need_draw = true;
}

void app_display_on_result(fsm_notify_t kind, const fsm_info_t *info)
{
    result_view_t r;

    if (info == NULL)
    {
        return;
    }

    switch (kind)
    {
        case FSM_N_GRANTED:        r = RES_GRANTED;        break;
        case FSM_N_DENIED:         r = RES_DENIED;         break;
        case FSM_N_ENROLL_STEP:    r = RES_ENROLL_STEP;    break;
        case FSM_N_ENROLL_SAVED:   r = RES_ENROLL_SAVED;   break;
        case FSM_N_ENROLL_FAIL:    r = RES_ENROLL_FAIL;    break;
        case FSM_N_ENROLL_ABORT:   r = RES_ENROLL_ABORT;   break;
        case FSM_N_ENROLL_REFUSED: r = RES_ENROLL_REFUSED; break;
        case FSM_N_RESEAL_REFUSED: r = RES_RESEAL_REFUSED; break;
        case FSM_N_PROFILE_SAVED:  r = RES_PROFILE_SAVED;  break;
        case FSM_N_DISARMED:       r = RES_DISARMED;       break;
        case FSM_N_PROFILE_NEXT:   need_draw = true;       return;
        default:                                           return;
    }

    result       = r;
    why          = info->result;
    have_attempt = (info->attempt != NULL);
    if (have_attempt)
    {
        attempt = *info->attempt;      /* copy: it lives on the FSM's stack */
    }
    result_new = true;
    report_page = 0U;
    need_draw  = true;
}

void app_display_on_shock(uint32_t now_us)
{
    shock_at    = now_us;
    shock_shown = true;
    need_draw   = true;
}

void app_display_refresh(void)
{
    need_draw = true;
}

void app_display_show_report(void)
{
    report_page = (uint8_t)((report_page + 1U) % 3U);   /* off -> 1 -> 2 -> off */
    report_new  = true;
    result     = RES_NONE;
    need_draw  = true;
}

void app_display_task(uint32_t now_us, uint8_t remaining_s, uint8_t fail_count)
{
    if (!drv_oled_present())
    {
        return;
    }

    /* timed overlays: a result (except GRANTED) and the report */
    if (result_new)
    {
        result_new   = false;
        result_since = now_us;
    }
    else if ((result != RES_NONE) && (result != RES_GRANTED)
             && ((uint32_t)(now_us - result_since) >= RESULT_HOLD_US))
    {
        result    = RES_NONE;
        need_draw = true;
    }
    else
    {
        /* nothing expires */
    }

    if (report_new)
    {
        report_new   = false;
        report_since = now_us;
    }
    else if ((report_page != 0U) && ((uint32_t)(now_us - report_since) >= CFG_REPORT_HOLD_US))
    {
        report_page = 0U;
        need_draw = true;
    }
    else
    {
        /* nothing expires */
    }

    if ((uint32_t)(now_us - last_draw) >= REFRESH_US)
    {
        need_draw = true;      /* keep countdowns and temperature current */
    }

    if (need_draw)
    {
        need_draw = false;
        last_draw = now_us;

        drv_oled_clear();
        draw_header();

        if (report_page == 1U)
        {
            draw_checks();
        }
        else if (report_page == 2U)
        {
            draw_history();
        }
        else if (result != RES_NONE)
        {
            draw_result(remaining_s);
        }
        else
        {
            draw_state(remaining_s, fail_count);
        }

        drv_oled_show();
    }
}
