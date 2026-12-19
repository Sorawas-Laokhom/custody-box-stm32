/**
 * @file    app_config.h
 * @brief   Every tunable number of the application, in one place.
 *
 * Values marked MEASURED come from real sensor data, not from theory. The
 * figures below were derived from a session with the piezo module on PC0:
 *   quiet room  : mean 92, sigma 6..14, worst noise peak 151 (dev 59)
 *   real knocks : amplitude 576..1374 (dev 484..1282)
 *   false hits  : amplitude 146..248  (dev 54..156)
 */

#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdint.h>

/* ---- Knock detection ---------------------------------------------------- */

/** Statistical limit: mean + k*sigma, k fixed, in tenths (4.0 sigma). */
#define CFG_SIGMA_K_X10         ((uint32_t)40U)

/**
 * Potentiometer = sensitivity. It multiplies the NOISE-SAFE base threshold
 * (the largest of the three limits below) by 1.0x ... 4.0x, in tenths:
 *   fully counter-clockwise : 1.0x  most sensitive, still above the noise
 *   fully clockwise         : 4.0x  only firm knocks count
 *
 * The first design let the pot choose k in k*sigma instead. On the bench
 * that never mattered: sigma was ~14, so even k = 8 gave 112, always below
 * the "2 x worst noise" limit of ~170, and turning the pot changed nothing.
 * Scaling the final value means the pot always has an effect, and can never
 * push the threshold down into the noise.                               */
#define CFG_POT_MULT_MIN_X10    ((uint32_t)10U)
#define CFG_POT_MULT_MAX_X10    ((uint32_t)40U)

/**
 * MEASURED: smallest deviation from the resting level that may count as a
 * knock. The observed noise floor peaked 59 counts away from its mean while
 * the softest real knock was 484 away, so 150 sits well clear of the noise
 * and well below the weakest knock.
 *
 * This is the floor, not the threshold: a noisier room raises the threshold
 * above it automatically.
 */
#define CFG_MIN_DEVIATION       ((uint16_t)150U)

/**
 * Safety factor applied to the largest noise deviation actually observed,
 * in tenths. The measured noise is impulsive rather than Gaussian: it sits
 * at 7 sigma for most of the time and then spikes to 8 sigma, which is why
 * mean + k*sigma alone let false knocks through. Tracking the real peak and
 * doubling it handles the spikes that the sigma model does not predict.
 */
#define CFG_PEAK_MARGIN_X10     ((uint32_t)20U)

/** MEASURED: ringing after an impact. Tail hits arrived within ~50 ms at
 *  roughly a quarter of the peak, so the window is set well past that.     */
#define CFG_DEAD_TIME_US        ((uint32_t)120000U)

/** Signal must fall below this fraction of the threshold before a new knock
 *  can be accepted. Hysteresis stops a slowly decaying tail from re-arming
 *  the detector the moment the dead time ends.                             */
#define CFG_REARM_PCT           ((uint32_t)50U)

/** Noise learning stays frozen this long after a knock. Without it the decay
 *  tail enters the statistics: the observed mean fell from 92 to 57 and the
 *  threshold jumped to 373, which then swallowed the next real knock.      */
#define CFG_LEARN_HOLDOFF_US    ((uint32_t)400000U)

/** Samples per statistics window: 256 samples = 128 ms at 2 kHz. */
#define CFG_NOISE_WINDOW        ((uint16_t)256U)

/* ---- Knock pattern ------------------------------------------------------ */

/**
 * Longest pattern that may be enrolled. Nine is the practical ceiling here:
 * the 7-segment display is driven through a BCD decoder, so the live knock
 * counter can only show a single digit 0..9.
 */
#define CFG_KNOCK_MAX           ((uint8_t)9U)

/** Shortest pattern that carries any rhythm at all: three knocks give two
 *  intervals, which is the minimum needed for a ratio to exist.           */
#define CFG_KNOCK_MIN           ((uint8_t)3U)

/**
 * MEASURED: how far each normalised share may deviate, in percent.
 *
 * Shares put every interval on one scale, so this number now means the same
 * thing for a long interval as for a short one. That makes it stricter than
 * the same figure was under ratio normalisation, where a 2.48 interval was
 * allowed 0.62 of slack while a 1.00 interval got only 0.25.
 *
 * Tune it by knocking one pattern ten times and watching how far the shares
 * spread; set this a little above the worst spread observed.
 */
#define CFG_TOLERANCE_PCT       ((uint32_t)20U)

/**
 * End of sequence is decided RELATIVE to the rhythm being played, not by a
 * fixed delay.
 *
 * A constant timeout contradicts the whole design: a pattern whose longest
 * interval is 1.2 s at normal speed needs 2.4 s when performed half as fast,
 * and a fixed 1.5 s cut the sequence in half. Measuring the end-of-rhythm
 * silence against the rhythm's own longest interval keeps the lock genuinely
 * tempo independent.
 *
 *     timeout = (longest interval so far) * factor, clamped
 */
#define CFG_SEQ_END_FACTOR_X10  ((uint32_t)25U)        /* 2.5x            */
#define CFG_SEQ_END_MIN_US      ((uint32_t)800000U)    /* fast rhythms    */
#define CFG_SEQ_END_MAX_US      ((uint32_t)3000000U)   /* patience limit  */

/** Timeout applied after a single knock, when no interval exists yet. */
#define CFG_SEQ_END_FIRST_US    ((uint32_t)2500000U)

/** Longest accepted gap between two knocks of the same sequence. */
#define CFG_INTERVAL_MAX_US     ((uint32_t)2500000U)

/* ---- Lock behaviour ----------------------------------------------------- */

/** Wrong rhythms allowed before LOCKOUT (the item profile may lower it). */
#define CFG_FAIL_LIMIT          ((uint8_t)3U)

/** Wrong rhythms allowed while the threat level is ALERT or BREACH. */
#define CFG_ALERT_FAIL_LIMIT    ((uint8_t)1U)

/** Lockout staircase: the first lockout since the last correct key lasts
 *  BASE, each further one twice as long, never more than MAX:
 *  10 -> 20 -> 40 -> 80 s. Short for the demo; a real box would use minutes.
 *  Nothing ends a lockout early: a button that did would work for anyone. */
#define CFG_LOCKOUT_BASE_US     ((uint32_t)10000000U)   /* 10 s */
#define CFG_LOCKOUT_MAX_US      ((uint32_t)80000000U)   /* 80 s */

/** Relock countdown after opening. It counts only while the lid is CLOSED,
 *  and never with less than AFTER_CLOSE left once the lid shuts.       */
#define CFG_RELOCK_US             ((uint32_t)10000000U) /* 10 s */
#define CFG_RELOCK_AFTER_CLOSE_US ((uint32_t)3000000U)  /*  3 s */

/** Enrollment / item menu give up after this long with no input. */
#define CFG_ENROLL_IDLE_US      ((uint32_t)60000000U)   /* 60 s */
#define CFG_PROFILE_SELECT_US   ((uint32_t)20000000U)   /* 20 s */

/** CALIB while locked shows the custody report on the OLED this long. */
#define CFG_REPORT_HOLD_US      ((uint32_t)10000000U)   /* 10 s */

/** Lockout countdown beeps: the gap shrinks from SLOW to FAST as the
 *  lockout runs out, so the sound tells how close the lock is to opening. */
#define CFG_LOCKOUT_BEEP_SLOW_US ((uint32_t)1000000U)
#define CFG_LOCKOUT_BEEP_FAST_US ((uint32_t)120000U)

/* ---- Threat monitor (sensor fusion) ----------------------------------------
 * Evidence points. Tuned so that: one shake or one wrong rhythm -> CALM;
 * two of them close together -> ALERT; light alone -> ALERT; light that
 * stays 2 s, or light + shake together -> BREACH. Without light the score
 * stops below BREACH (threat_monitor.c), so carrying the box is ALERT.  */
#define CFG_PTS_SHAKE           ((uint8_t)30U)
#define CFG_PTS_DENIED          ((uint8_t)25U)
#define CFG_PTS_LIGHT_JUMP      ((uint8_t)50U)   /* VALUABLES: 80 */
#define CFG_PTS_LIGHT_HOLD      ((uint8_t)40U)
#define CFG_PTS_FUSION          ((uint8_t)30U)

#define CFG_THREAT_DECAY_PER_S  ((uint16_t)2U)   /* points lost per second */

/** Level lines (points): ALERT enters at 50, leaves below 25 (hysteresis)
 *  after at least MIN_DWELL; BREACH at 80, latched until the owner opens. */
#define CFG_THREAT_ALERT_ENTER  ((uint8_t)50U)
#define CFG_THREAT_ALERT_EXIT   ((uint8_t)25U)
#define CFG_THREAT_BREACH       ((uint8_t)80U)
#define CFG_THREAT_MIN_DWELL_US ((uint32_t)3000000U)

/** Piezo and LDR events closer than this count as agreeing. */
#define CFG_FUSION_WINDOW_US    ((uint32_t)5000000U)

/** Shake = this many piezo peaks inside the window: at least 5 a second,
 *  a drum-roll no knock rhythm uses (a key has gaps). It must fire before
 *  a 9th knock ends the sequence, so a shake is caught while its peaks
 *  are still an unfinished attempt and can be dropped, not judged.   */
#define CFG_SHAKE_PEAKS         ((uint8_t)6U)
#define CFG_SHAKE_WINDOW_US     ((uint32_t)1200000U)
#define CFG_SHAKE_COOLDOWN_US   ((uint32_t)2000000U)

/** While the lid stays bright, LIGHT_HOLD evidence repeats this often. */
#define CFG_LIGHT_HOLD_US       ((uint32_t)2000000U)

/** Siren after a break-in. It sounds at least MIN and as long as the lid
 *  is open. Once the lid is shut it goes quiet for LISTEN so the owner
 *  can knock the key (knocks are ignored while the buzzer sounds: its
 *  vibration reaches the piezo). Right key = alarm off, box stays locked;
 *  wrong key or no key in time = siren again. Closing the lid alone only
 *  buys LISTEN seconds of quiet. The whole cycle ends after MAX.       */
#define CFG_SIREN_MIN_US         ((uint32_t)5000000U)    /* 5 s   */
#define CFG_SIREN_LISTEN_US      ((uint32_t)15000000U)   /* 15 s  */
#define CFG_SIREN_MAX_US         ((uint32_t)120000000U)  /* 120 s */

/** After a shake, piezo peaks are not knocks until the box has been still
 *  this long: carrying the box must never count as a wrong rhythm.     */
#define CFG_SHAKE_QUIET_US       ((uint32_t)1000000U)    /* 1 s   */

/* ---- Actuators ----------------------------------------------------------- */

/**
 * Servo positions, set in DEGREES rather than raw pulse widths.
 *
 * Two calibration points describe this particular servo: the pulse width at
 * 0 degrees and at 180 degrees. Hobby servos disagree here: some reach the
 * full 180 degrees over 1.0-2.0 ms, others need 0.5-2.5 ms. Measured on the
 * bench, 1.0 -> 2.0 ms swung this unit about twice the wanted angle, which
 * matches the 1.0-2.0 ms = 180 degree calibration below.
 *
 * With the calibration in place, the lock positions read as what they mean.
 */
#define CFG_SERVO_US_0DEG       ((uint32_t)1000U)
#define CFG_SERVO_US_180DEG     ((uint32_t)2000U)

#define CFG_SERVO_LOCKED_DEG    ((uint32_t)0U)
#define CFG_SERVO_UNLOCKED_DEG  ((uint32_t)90U)

#define CFG_SERVO_DEG_TO_US(deg) \
    ((uint16_t)(CFG_SERVO_US_0DEG + \
     (((uint32_t)(deg) * (CFG_SERVO_US_180DEG - CFG_SERVO_US_0DEG)) / 180U)))

#define CFG_SERVO_LOCKED_US     CFG_SERVO_DEG_TO_US(CFG_SERVO_LOCKED_DEG)
#define CFG_SERVO_UNLOCKED_US   CFG_SERVO_DEG_TO_US(CFG_SERVO_UNLOCKED_DEG)

/** Knocks arriving while a sound cue plays, or this long after it, are
 *  discarded as self-induced vibration. The knock tick is 30 ms and the
 *  knock dead time is 120 ms, so 60 ms of guard never swallows a real knock
 *  inside a rhythm.                                                       */
#define CFG_SOUND_GUARD_US      ((uint32_t)60000U)

/** Knocks are ignored for this long after the servo is commanded to move.
 *  An SG90 needs roughly 150-300 ms for 90 degrees and the bench keeps
 *  ringing a little after it stops; its motion reaches the piezo through
 *  the table exactly like a knock does.                                   */
#define CFG_SERVO_GUARD_US      ((uint32_t)700000U)

/** Delay before the OLED is resynced after a state change, long enough for
 *  the servo's inrush current to have passed.                              */
#define CFG_OLED_RESYNC_US      ((uint32_t)400000U)

/* ---- Custody layer --------------------------------------------------------
 * Light is handled as BRIGHTNESS = 4095 - raw, because the LDR divider on the
 * shield reads HIGHER when darker. Working in brightness makes "the lid was
 * opened" a rise, which is how the tamper rule reads naturally.
 *
 * MEASURED from the bench log: room light raw ~1100 (brightness ~3000),
 * sensor covered by a hand raw ~3600-3800 (brightness ~300-500).         */

/** Brightness at or below this counts as "lid closed". Halfway between the
 *  measured covered and uncovered levels.                                */
#define CFG_LID_CLOSED_B        ((uint16_t)1600U)

/** Lid state for the relock timer and RESEAL: closed at or below
 *  CFG_LID_CLOSED_B, open again only at or above this. The gap is the
 *  hysteresis that keeps a hand hovering at the edge from toggling it. */
#define CFG_LID_OPEN_B          ((uint16_t)2000U)

/** Tamper = brightness rose this far above the learned dark baseline ... */
#define CFG_TAMPER_DELTA_MIN    ((uint16_t)800U)

/** ... AND rose at least this much within the slope window. The slope term
 *  rejects slow changes such as light leaking in as the room brightens. */
#define CFG_TAMPER_RISE_MIN     ((uint16_t)500U)

/** Slope window in ADC blocks: 25 x 8 ms = 200 ms. */
#define CFG_TAMPER_WINDOW       ((uint8_t)25U)

/** Baseline IIR shift, applied once per 8 ms block: time constant is
 *  2^10 x 8 ms = ~8 s, slow enough that opening a lid cannot drag the
 *  baseline up before the tamper rule has fired.                      */
#define CFG_BASELINE_SHIFT      ((uint32_t)10U)

/** Lid must read closed this long before the seal is armed. */
#define CFG_ARM_SETTLE_US       ((uint32_t)3000000U)

/** Safe storage band for the GENERAL profile, tenths of a degree C. The
 *  other profiles set their own (app_profile.c). 32.0 C leaves room
 *  above a warm Thai lab.                                              */
#define CFG_TEMP_HI_dC          ((int16_t)320)
#define CFG_TEMP_LO_dC          ((int16_t)150)

/** Seconds outside the band that make custody BROKEN under GENERAL
 *  (any second outside already makes it WARN).                         */
#define CFG_TEMP_LIMIT_S        ((uint16_t)60U)

/* ---- Watchdog ------------------------------------------------------------- */

/** IWDG timeout. The slowest main loop iteration is about 4 ms (one OLED
 *  page), so 250 ms is a wide margin, yet short enough that a hang while
 *  UNLOCKED closes the latch within a quarter of a second.             */
#define CFG_IWDG_TIMEOUT_MS     ((uint32_t)250U)

/** Bench test keys over UART (b, s, w). Set to 0 for a release build:
 *  'w' deliberately hangs the firmware to demonstrate the watchdog.     */
#define CFG_TEST_KEYS           (1)

#endif /* APP_CONFIG_H */
