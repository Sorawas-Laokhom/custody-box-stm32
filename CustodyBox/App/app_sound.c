/**
 * @file    app_sound.c
 * @brief   Table-driven, non-blocking cue player.
 *
 * A cue is a list of {frequency, duration} steps; frequency 0 is a rest.
 * The table is const, so it lives in flash and costs no RAM.
 */

#include "app_sound.h"
#include "app_config.h"
#include "drv_buzzer.h"
#include "drv_timer.h"
#include <stddef.h>

typedef struct
{
    uint16_t freq_hz;   /* 0 = rest */
    uint16_t dur_ms;
} note_t;

#define CUE_MAX_NOTES   ((uint8_t)20U)

typedef struct
{
    uint8_t count;
    note_t  notes[CUE_MAX_NOTES];
} cue_t;

/* The knock tick is 45 ms at 2 kHz, the same pitch as the lockout countdown
 * beep, which is known to be clearly audible on this buzzer (2.7 kHz was
 * not). 45 ms is still well inside the 120 ms knock dead time.
 *
 * Every cue can be told apart by rhythm alone, not only by pitch: notes are
 * separated by rests. On an active buzzer, which has one fixed pitch, two
 * notes with no rest between them would merge into one long beep.        */
static const cue_t cues[SND_COUNT] =
{
    /* SND_KNOCK        */ { 1U, { {2000U,  45U} } },
    /* SND_GRANTED      */ { 3U, { {1319U,  90U}, {0U, 30U}, {1760U, 180U} } },
    /* SND_DENIED       */ { 1U, { { 330U, 380U} } },
    /* SND_LOCKOUT      */ { 6U, { { 880U, 120U}, {0U, 60U}, {660U, 120U},
                                   {   0U,  60U}, {880U, 120U}, {660U, 200U} } },
    /* SND_ENROLL_START */ { 5U, { {2000U,  50U}, {0U, 60U}, {2000U, 50U},
                                   {   0U,  60U}, {2000U, 50U} } },
    /* SND_ENROLL_STEP  */ { 3U, { {1568U,  70U}, {0U, 50U}, {1568U, 70U} } },
    /* SND_ENROLL_SAVED */ { 5U, { {1047U,  90U}, {0U, 20U}, {1319U, 90U},
                                   {   0U,  20U}, {1568U, 200U} } },
    /* SND_ENROLL_FAIL  */ { 3U, { { 440U, 150U}, {0U, 70U}, {294U, 280U} } },

    /* SND_LOCKOUT_BEEP: a single short beep. The countdown effect comes
     * from the main loop, which shortens the gap between beeps as the
     * lockout runs out, like a timer about to expire.                  */
    /* SND_LOCKOUT_BEEP */ { 1U, { {2000U,  60U} } },

    /* SND_THREAT: two quick high chirps, distinct from every other cue */
    /* SND_THREAT       */ { 3U, { {1600U,  50U}, {0U, 60U}, {1600U, 50U} } },

    /* SND_SIREN: high-low-high-low with short rests, four swaps a second.
     * 2 kHz is the pitch this buzzer is known to be loud at; the drop to
     * 1.2 kHz makes the "wee-woo" that people read as an alarm. The rests
     * keep it a rapid beeping even on an active (fixed-pitch) buzzer.   */
    /* SND_SIREN        */ { 8U, { {2000U,  90U}, {0U, 35U}, {1200U, 90U}, {0U, 35U},
                                   {2000U,  90U}, {0U, 35U}, {1200U, 90U}, {0U, 35U} } },

    /* SND_SHOCK: one low tick, lower than a knock (2 kHz) so the two can
     * be told apart while the box is being shaken.                     */
    /* SND_SHOCK        */ { 1U, { { 988U,  60U} } },

    /* SND_WARN: long-short-long at a middle pitch. Not an alarm: it says
     * "the contents may be damaged, check before you accept the box".  */
    /* SND_WARN         */ { 5U, { {1175U, 220U}, {0U, 80U}, {1175U, 80U},
                                   {   0U,  80U}, {1175U, 220U} } }
};

static const cue_t *current   = NULL;
static app_sound_t  current_id = SND_KNOCK;
static uint8_t      step      = 0U;
static uint32_t     step_end  = 0U;
static bool         playing   = false;
static uint32_t     ended_at  = 0U;      /* end of the last GUARDED cue  */
static bool         ever_played = false; /* a guarded cue has played     */

static bool         siren_on      = false;   /* alarm sequence running   */
static bool         siren_quiet   = false;   /* paused: listening for key */
static uint32_t     siren_start   = 0U;      /* sequence began            */
static uint32_t     sound_since   = 0U;      /* current loud phase began  */
static uint32_t     quiet_until   = 0U;      /* current pause ends        */

/** True for cues whose vibration the knock detector must be protected from. */
static bool is_guarded(app_sound_t sound)
{
    return (sound != SND_KNOCK);
}

/** Called whenever the current cue stops, for whatever reason. */
static void mark_ended(uint32_t now_us)
{
    if (playing && is_guarded(current_id))
    {
        ended_at    = now_us;
        ever_played = true;
    }
    playing = false;
}

static void start_step(uint32_t now_us)
{
    const note_t *n = &current->notes[step];

    drv_buzzer_tone(n->freq_hz);
    step_end = now_us + ((uint32_t)n->dur_ms * 1000U);
}

void app_sound_init(void)
{
    drv_buzzer_tone(0U);
    current     = NULL;
    playing     = false;
    ever_played = false;
}

void app_sound_play(app_sound_t sound)
{
    if ((uint32_t)sound < (uint32_t)SND_COUNT)
    {
        const uint32_t now = drv_timer_now_us();

        /* A cue cut short by a new one still shook the bench until now. */
        mark_ended(now);

        current    = &cues[sound];
        current_id = sound;
        step       = 0U;
        playing    = true;
        start_step(now);
    }
}

void app_sound_stop(void)
{
    if (playing)
    {
        drv_buzzer_tone(0U);
        mark_ended(drv_timer_now_us());
    }
}

bool app_sound_is_playing(app_sound_t sound)
{
    return (playing && (current_id == sound));
}

bool app_sound_busy(void)
{
    return playing;
}

void app_sound_task(uint32_t now_us)
{
    if (playing && ((uint32_t)(now_us - step_end) < 0x80000000U))
    {
        step++;

        if (step < current->count)
        {
            start_step(now_us);
        }
        else
        {
            drv_buzzer_tone(0U);
            mark_ended(now_us);
        }
    }
}

bool app_sound_recently_active(uint32_t now_us, uint32_t guard_us)
{
    bool active = (playing && is_guarded(current_id));

    if (!active && ever_played)
    {
        active = ((uint32_t)(now_us - ended_at) < guard_us);
    }

    return active;
}

/* ------------------------------------------------------------------------- */
/* Siren                                                                      */
/* ------------------------------------------------------------------------- */

static bool passed(uint32_t now_us, uint32_t deadline_us)
{
    return ((uint32_t)(now_us - deadline_us) < 0x80000000U);
}

static void siren_sound(uint32_t now_us)
{
    siren_quiet = false;
    sound_since = now_us;
    app_sound_play(SND_SIREN);
}

void app_sound_siren_start(uint32_t now_us)
{
    siren_on    = true;
    siren_start = now_us;
    siren_sound(now_us);
}

void app_sound_siren_stop(void)
{
    if (siren_on)
    {
        siren_on    = false;
        siren_quiet = false;
        if (app_sound_is_playing(SND_SIREN))
        {
            app_sound_stop();
        }
    }
}

bool app_sound_siren_on(void)
{
    return siren_on;
}

bool app_sound_siren_listening(void)
{
    return siren_on && siren_quiet;
}

uint8_t app_sound_siren_listen_left_s(uint32_t now_us)
{
    uint32_t left = 0U;

    if (siren_on && siren_quiet && !passed(now_us, quiet_until))
    {
        left = (uint32_t)(quiet_until - now_us);
    }

    return (uint8_t)((left + 999999U) / 1000000U);
}

void app_sound_siren_resume(uint32_t now_us)
{
    if (siren_on && siren_quiet)
    {
        siren_sound(now_us);
    }
}

siren_event_t app_sound_siren_task(uint32_t now_us, bool lid_closed)
{
    siren_event_t ev = SIREN_EV_NONE;

    if (!siren_on)
    {
        /* idle */
    }
    else if ((uint32_t)(now_us - siren_start) >= CFG_SIREN_MAX_US)
    {
        app_sound_siren_stop();
        ev = SIREN_EV_ENDED;
    }
    else if (siren_quiet)
    {
        /* Listening for the key. The lid opening again, or no key in
         * time, brings the siren back: shutting the lid is not enough. */
        if (!lid_closed || passed(now_us, quiet_until))
        {
            siren_sound(now_us);
            ev = SIREN_EV_RESUMED;
        }
    }
    else if (lid_closed && ((uint32_t)(now_us - sound_since) >= CFG_SIREN_MIN_US))
    {
        siren_quiet = true;
        quiet_until = now_us + CFG_SIREN_LISTEN_US;
        if (app_sound_is_playing(SND_SIREN))
        {
            app_sound_stop();
        }
        ev = SIREN_EV_PAUSED;
    }
    else if (!app_sound_is_playing(SND_SIREN))
    {
        app_sound_play(SND_SIREN);      /* the cue is short: loop it */
    }
    else
    {
        /* sounding */
    }

    return ev;
}
