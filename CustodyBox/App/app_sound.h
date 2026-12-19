/**
 * @file    app_sound.h
 * @brief   Non-blocking sound cues built on drv_buzzer.
 *
 * APPLICATION LAYER. The driver can hold one tone; this module strings tones
 * into short cues and advances them from the main loop, so a melody never
 * stalls knock detection the way a delay loop would.
 *
 * Each cue has a distinct shape so it can be told apart without looking:
 * rising means success, a single low note means refusal, alternating means
 * alarm.
 */

#ifndef APP_SOUND_H
#define APP_SOUND_H

#include <stdint.h>
#include <stdbool.h>

typedef enum
{
    SND_KNOCK        = 0,   /* short tick: the knock was counted. Exempt
                               from the actuator guard, see below        */
    SND_GRANTED      = 1,   /* two rising notes                           */
    SND_DENIED       = 2,   /* one low note                               */
    SND_LOCKOUT      = 3,   /* alternating alarm                          */
    SND_ENROLL_START = 4,   /* three quick beeps                          */
    SND_ENROLL_STEP  = 5,   /* two beeps: first pass accepted             */
    SND_ENROLL_SAVED = 6,   /* three rising notes                         */
    SND_ENROLL_FAIL  = 7,   /* falling pair                               */
    SND_LOCKOUT_BEEP = 8,   /* one countdown beep; main loop spaces them  */
    SND_THREAT       = 9,   /* two short high chirps: threat level rose   */
    SND_SIREN        = 10,  /* break-in: fast two-tone siren, looped by
                               by app_sound_siren_task() while it lasts  */
    SND_SHOCK        = 11,  /* one low tick: a shock was counted          */
    SND_WARN         = 12,  /* long-short-long: the custody verdict got
                               worse (WARN, or BROKEN without a break-in) */
    SND_COUNT        = 13
} app_sound_t;

/** @brief Silence and reset the sequencer. */
void app_sound_init(void);

/** @brief Start a cue, replacing whatever is playing. */
void app_sound_play(app_sound_t sound);

/** @brief Stop whatever is playing, immediately. */
void app_sound_stop(void);

/** @brief True while the given cue is the one playing. */
bool app_sound_is_playing(app_sound_t sound);

/** @brief True while any cue is playing. */
bool app_sound_busy(void);

/** @brief Advance the current cue. Call every main loop iteration. */
void app_sound_task(uint32_t now_us);

/**
 * @brief True while a cue plays, or within guard_us after it ended.
 *
 * The buzzer and the piezo share the same bench. A buzzer is a vibrating
 * membrane, and its vibration can travel through the table into the piezo
 * and look exactly like a knock. The main loop uses this to discard knock
 * events that the system itself caused.
 */
bool app_sound_recently_active(uint32_t now_us, uint32_t guard_us);

/** What app_sound_siren_task() did this call. */
typedef enum
{
    SIREN_EV_NONE    = 0,
    SIREN_EV_PAUSED  = 1,   /* lid shut: quiet, listening for the key     */
    SIREN_EV_RESUMED = 2,   /* no key in time, or the lid opened again    */
    SIREN_EV_ENDED   = 3    /* CFG_SIREN_MAX_US reached                   */
} siren_event_t;

/**
 * @brief Siren after a break-in (the sound of threat level BREACH).
 *
 * Loud from the first moment and for at least CFG_SIREN_MIN_US, and as
 * long as the lid stays open. Once the lid is shut it goes QUIET for
 * CFG_SIREN_LISTEN_US: knocks cannot be heard over the buzzer (its
 * vibration reaches the piezo), so the owner needs silence to knock the
 * key. No key in that time, or the lid opened again, and it sounds
 * again. The whole sequence ends after CFG_SIREN_MAX_US.
 */
void app_sound_siren_start(uint32_t now_us);
void app_sound_siren_stop(void);

/** @brief True while the alarm sequence runs (loud or listening). */
bool app_sound_siren_on(void);

/** @brief True while the siren is paused, waiting for the key. */
bool app_sound_siren_listening(void);

/** @brief Seconds left in the current pause (0 when not paused). */
uint8_t app_sound_siren_listen_left_s(uint32_t now_us);

/** @brief Wrong key during a pause: sound again at once. */
void app_sound_siren_resume(uint32_t now_us);

/** @brief Run the sequence. Call every main loop. */
siren_event_t app_sound_siren_task(uint32_t now_us, bool lid_closed);

#endif /* APP_SOUND_H */
