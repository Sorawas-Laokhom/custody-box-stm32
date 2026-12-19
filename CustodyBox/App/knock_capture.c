/**
 * @file    knock_capture.c
 * @brief   Adaptive threshold, bipolar peak detection and ringing suppression.
 *
 * Detection works on the DEVIATION from the resting level, |sample - mean|,
 * not on the raw sample. The sensor module biases its output near mid-rail
 * and swings both ways on impact, so a knock can push the reading down as
 * easily as up. Measured data confirmed this: the learned mean dropped from
 * 92 to 57 during a knock, which only happens if samples went below rest.
 *
 * The BASE threshold is the largest of three limits:
 *
 *   1. k * sigma                 statistical, k = CFG_SIGMA_K_X10 / 10
 *   2. 2 x worst observed noise  empirical, covers non-Gaussian spikes
 *   3. CFG_MIN_DEVIATION         absolute floor for a very quiet room
 *
 * The threshold actually used is BASE x sensitivity, where the sensitivity
 * (1.0x .. 4.0x) comes from the potentiometer and is re-read every block,
 * so turning the knob takes effect within 8 ms.
 *
 * Limit 2 exists because the measured noise is impulsive: sigma stayed
 * between 6 and 14 while single samples reached 8 sigma away from the mean.
 * A purely Gaussian model predicts that should almost never happen, so it
 * set the threshold too low and false knocks got through. Watching the real
 * peak instead of trusting the model is what fixed it.
 */

#include "knock_capture.h"
#include "app_config.h"
#include "drv_timer.h"
#include <stddef.h>

#define EVT_QUEUE_SIZE  ((uint8_t)8U)
#define EVT_QUEUE_MASK  ((uint8_t)(EVT_QUEUE_SIZE - 1U))

/* ------------------------------------------------------------------------- */
/* State                                                                      */
/* ------------------------------------------------------------------------- */

/* sum_sq worst case is 4095^2 * 256 = 4.29e9, at the very top of uint32_t,
 * so the accumulators are 64-bit.                                          */
static uint64_t noise_sum    = 0U;
static uint64_t noise_sum_sq = 0U;
static uint16_t noise_count  = 0U;

static uint16_t noise_mean     = 2048U;  /* mid-rail until the first window */
static uint16_t noise_sigma    = 0U;
static uint16_t noise_peak_dev = 0U;     /* worst deviation of last window  */
static uint16_t window_peak    = 0U;     /* worst deviation so far this one */
static uint16_t base_dev       = 4095U;  /* noise-safe limit, from the stats */
static uint16_t threshold_dev  = 4095U;  /* deaf until the first window     */

static bool     in_peak       = false;
static bool     armed         = true;
static uint16_t peak_dev      = 0U;
static uint32_t peak_time_us  = 0U;
static uint32_t dead_until_us = 0U;
static uint32_t learn_hold_us = 0U;
static bool     dead_active   = false;
static bool     hold_active   = false;

static uint32_t mult_x10 = CFG_POT_MULT_MIN_X10;   /* pot sensitivity */

static knock_event_t evt_queue[EVT_QUEUE_SIZE];
static uint8_t       evt_head = 0U;
static uint8_t       evt_tail = 0U;

/* ------------------------------------------------------------------------- */
/* Private helpers                                                            */
/* ------------------------------------------------------------------------- */

/** @brief Integer square root by Newton's method (no FPU on this part). */
static uint32_t isqrt_u32(uint32_t value)
{
    uint32_t result = 0U;

    if (value > 0U)
    {
        uint32_t guess = value;
        uint32_t next  = (guess + 1U) / 2U;

        while (next < guess)
        {
            guess = next;
            next  = (guess + (value / guess)) / 2U;
        }

        result = guess;
    }

    return result;
}

/** @brief Distance of one sample from the resting level, in either direction. */
static uint16_t deviation_of(uint16_t sample)
{
    uint16_t dev;

    if (sample > noise_mean)
    {
        dev = (uint16_t)(sample - noise_mean);
    }
    else
    {
        dev = (uint16_t)(noise_mean - sample);
    }

    return dev;
}

/** @brief True while a timestamp has not yet been reached. */
static bool before(uint32_t now_us, uint32_t deadline_us)
{
    /* Unsigned wrap-safe comparison: the difference stays in the lower half
     * of the range while now is still behind the deadline.                 */
    return ((uint32_t)(deadline_us - now_us) < 0x80000000U);
}

/** @brief threshold = base x pot sensitivity, saturated to the ADC range. */
static void apply_sensitivity(void)
{
    const uint32_t level = ((uint32_t)base_dev * mult_x10) / 10U;

    threshold_dev = (level > 4095U) ? (uint16_t)4095U : (uint16_t)level;
}

static void update_strictness(uint16_t pot)
{
    const uint32_t span = CFG_POT_MULT_MAX_X10 - CFG_POT_MULT_MIN_X10;

    mult_x10 = CFG_POT_MULT_MIN_X10 + (((uint32_t)pot * span) / 4095U);
    apply_sensitivity();
}

/** @brief Recompute the noise-safe base from the three competing limits. */
static void recompute_threshold(void)
{
    const uint32_t statistical = ((uint32_t)noise_sigma * CFG_SIGMA_K_X10) / 10U;
    const uint32_t empirical   = ((uint32_t)noise_peak_dev * CFG_PEAK_MARGIN_X10) / 10U;
    uint32_t       level       = (uint32_t)CFG_MIN_DEVIATION;

    if (statistical > level)
    {
        level = statistical;
    }

    if (empirical > level)
    {
        level = empirical;
    }

    base_dev = (level > 4095U) ? (uint16_t)4095U : (uint16_t)level;
    apply_sensitivity();
}

/**
 * @brief Fold one quiet sample into the noise statistics.
 *
 * Skipped entirely while the learning hold-off is active. The decay tail of
 * a knock is not noise, and letting it in corrupts both the mean and sigma.
 */
static void noise_accumulate(uint16_t sample, uint16_t dev)
{
    noise_sum    += (uint64_t)sample;
    noise_sum_sq += (uint64_t)sample * (uint64_t)sample;
    noise_count++;

    if (dev > window_peak)
    {
        window_peak = dev;
    }

    if (noise_count >= CFG_NOISE_WINDOW)
    {
        const uint64_t mean    = noise_sum / (uint64_t)noise_count;
        const uint64_t mean_sq = noise_sum_sq / (uint64_t)noise_count;
        uint64_t       var     = 0U;

        if (mean_sq > (mean * mean))
        {
            var = mean_sq - (mean * mean);
        }

        noise_mean  = (uint16_t)mean;
        noise_sigma = (uint16_t)isqrt_u32((uint32_t)var);

        /* Keep the worse of the last two windows so a single quiet window
         * cannot drop the guard immediately after a noisy one.            */
        noise_peak_dev = (window_peak > noise_peak_dev)
                       ? window_peak
                       : (uint16_t)((window_peak + noise_peak_dev) / 2U);
        window_peak = 0U;

        recompute_threshold();

        noise_sum    = 0U;
        noise_sum_sq = 0U;
        noise_count  = 0U;
    }
}

static void evt_push(uint32_t t_us, uint16_t amplitude)
{
    const uint8_t next = (uint8_t)((evt_head + 1U) & EVT_QUEUE_MASK);

    if (next != evt_tail)
    {
        evt_queue[evt_head].t_us      = t_us;
        evt_queue[evt_head].amplitude = amplitude;
        evt_head = next;
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void knock_capture_init(void)
{
    noise_sum      = 0U;
    noise_sum_sq   = 0U;
    noise_count    = 0U;
    noise_mean     = 2048U;
    noise_sigma    = 0U;
    noise_peak_dev = 0U;
    window_peak    = 0U;
    base_dev       = 4095U;
    threshold_dev  = 4095U;
    in_peak        = false;
    armed          = true;
    dead_active    = false;
    hold_active    = false;
    evt_head       = 0U;
    evt_tail       = 0U;
}

void knock_capture_process(const drv_adc_block_t *block)
{
    uint16_t n;

    if (block == NULL)
    {
        return;
    }

    update_strictness(drv_adc_get_pot());

    for (n = 0U; n < block->set_count; n++)
    {
        const uint16_t idx  = (uint16_t)((n * DRV_ADC_CHANNELS) + DRV_ADC_IDX_PIEZO);
        const uint16_t s    = block->samples[idx];
        const uint32_t t_us = block->t_first_us + ((uint32_t)n * DRV_ADC_PERIOD_US);
        const uint16_t dev  = deviation_of(s);

        /* Learning hold-off: the tail of a knock must not become statistics. */
        if (hold_active && !before(t_us, learn_hold_us))
        {
            hold_active = false;
        }

        /* Dead time: one impact, one event. */
        if (dead_active)
        {
            if (before(t_us, dead_until_us))
            {
                continue;
            }

            dead_active = false;
        }

        /* Hysteresis: after the dead time the signal must genuinely settle
         * before the detector will fire again. A tail decaying slowly past
         * the threshold would otherwise trigger a second event.           */
        if (!armed)
        {
            const uint16_t rearm = (uint16_t)(((uint32_t)threshold_dev
                                              * CFG_REARM_PCT) / 100U);

            if (dev < rearm)
            {
                armed = true;
            }
            else
            {
                continue;
            }
        }

        if (dev > threshold_dev)
        {
            if (!in_peak)
            {
                in_peak      = true;
                peak_dev     = dev;
                peak_time_us = t_us;
            }
            else if (dev > peak_dev)
            {
                /* Keep the highest point: the peak is the repeatable landmark
                 * of the impact, the first crossing is not.                */
                peak_dev     = dev;
                peak_time_us = t_us;
            }
            else
            {
                /* inside the peak, falling */
            }
        }
        else
        {
            if (in_peak)
            {
                in_peak       = false;
                armed         = false;
                dead_until_us = t_us + CFG_DEAD_TIME_US;
                dead_active   = true;
                learn_hold_us = t_us + CFG_LEARN_HOLDOFF_US;
                hold_active   = true;

                evt_push(peak_time_us, peak_dev);
            }
            else if (!hold_active)
            {
                noise_accumulate(s, dev);
            }
            else
            {
                /* quiet, but still inside the learning hold-off */
            }
        }
    }
}

bool knock_capture_pop(knock_event_t *event)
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

uint16_t knock_capture_threshold(void)
{
    return threshold_dev;
}

uint16_t knock_capture_sensitivity_x10(void)
{
    return (uint16_t)mult_x10;
}

uint16_t knock_capture_noise_mean(void)
{
    return noise_mean;
}

uint16_t knock_capture_noise_sigma(void)
{
    return noise_sigma;
}

uint16_t knock_capture_noise_peak(void)
{
    return noise_peak_dev;
}
