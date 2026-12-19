/**
 * @file    app_temp.c
 * @brief   NTC counts -> tenths of a degree C, by table and interpolation.
 *
 * CIRCUIT (course slides, ADC chapter 4.4): the NTC is the LOW side of a
 * divider, so   R_NTC = Rx * Vout / (Vcc - Vout)   and the ADC count FALLS
 * as the temperature rises.
 *
 * WHY A TABLE AND NOT THE BETA EQUATION AT RUN TIME
 * The Beta equation needs a logarithm. Doing it at run time means float
 * maths, libm and the FPU enabled in startup code. A 17-entry table built
 * offline from the same equation gives the same answer to within ~0.1 C
 * over 0..60 C with integer arithmetic only, no library, fixed timing.
 *
 * The table below was generated with Beta = 3950, R0 = 10 k at 25 C,
 * Rx = 10 k, 12-bit ADC. If the shield uses different parts, regenerate:
 *
 *   import math
 *   B, R0, Rx, T0 = 3950, 10000, 10000, 298.15
 *   for T in range(-10, 75, 5):
 *       R = R0 * math.exp(B * (1 / (T + 273.15) - 1 / T0))
 *       print(T, round(4095 * R / (R + Rx)))
 */

#include "app_temp.h"
#include <stddef.h>

#define TABLE_LEN       ((uint8_t)17U)
#define TABLE_T0_dC     ((int16_t)-100)   /* first entry: -10.0 C          */
#define TABLE_STEP_dC   ((int16_t)50)     /* 5.0 C between entries         */

/** ADC count at -10, -5, 0, ... 70 C. Strictly decreasing. */
static const uint16_t ntc_table[TABLE_LEN] =
{
    3495U, 3337U, 3156U, 2955U, 2738U, 2510U, 2278U, 2048U, 1825U,
    1614U, 1419U, 1241U, 1081U,  940U,  815U,  707U,  613U
};

/** Filter shift: 2^3 = 8 blocks x 8 ms = 64 ms time constant. */
#define FILTER_SHIFT    ((uint32_t)3U)

static uint32_t filt_q8 = 0U;     /* filtered raw count, 8 fractional bits */
static bool     primed  = false;

void app_temp_init(void)
{
    filt_q8 = 0U;
    primed  = false;
}

void app_temp_process_block(const drv_adc_block_t *block)
{
    if ((block != NULL) && (block->set_count > 0U))
    {
        uint32_t sum = 0U;
        uint16_t n;

        /* Averaging the whole block first removes the per-sample noise;
         * the IIR then removes the slower wander.                        */
        for (n = 0U; n < block->set_count; n++)
        {
            sum += (uint32_t)block->samples[(n * DRV_ADC_CHANNELS) + DRV_ADC_IDX_TEMP];
        }

        {
            const uint32_t avg_q8 = (sum << 8) / (uint32_t)block->set_count;

            if (!primed)
            {
                filt_q8 = avg_q8;   /* start at the first reading, not at 0 */
                primed  = true;
            }
            else
            {
                const int32_t diff = (int32_t)avg_q8 - (int32_t)filt_q8;

                filt_q8 = (uint32_t)((int32_t)filt_q8 + (diff >> FILTER_SHIFT));
            }
        }
    }
}

uint16_t app_temp_raw(void)
{
    return (uint16_t)(filt_q8 >> 8);
}

bool app_temp_get(int16_t *t_dC)
{
    bool           ok  = false;
    const uint16_t raw = app_temp_raw();

    /* Outside the table means an open circuit (reads near the top), a short
     * (near 0) or a temperature the table does not cover. All are faults. */
    if ((t_dC != NULL) && primed
        && (raw <= ntc_table[0]) && (raw >= ntc_table[TABLE_LEN - 1U]))
    {
        uint8_t i = 0U;

        /* Find the segment [i, i+1] with table[i] >= raw >= table[i+1]. */
        while ((i < (TABLE_LEN - 2U)) && (raw < ntc_table[i + 1U]))
        {
            i++;
        }

        {
            const int32_t hi   = (int32_t)ntc_table[i];        /* colder */
            const int32_t lo   = (int32_t)ntc_table[i + 1U];   /* warmer */
            const int32_t frac = (((hi - (int32_t)raw) * (int32_t)TABLE_STEP_dC)
                                  + ((hi - lo) / 2)) / (hi - lo);   /* rounded */

            *t_dC = (int16_t)((int32_t)TABLE_T0_dC
                              + ((int32_t)i * (int32_t)TABLE_STEP_dC) + frac);
        }

        ok = true;
    }

    return ok;
}
