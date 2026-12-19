/**
 * @file    knock_analyzer.c
 * @brief   Sequence assembly, share normalisation and rhythm comparison.
 */

#include "knock_analyzer.h"
#include <stddef.h>

static uint32_t knock_us[CFG_KNOCK_MAX];
static uint8_t  knock_n = 0U;

/* Longest interval seen in the sequence being collected. The end-of-rhythm
 * timeout is derived from it, so a slow rhythm is given proportionally more
 * silence before it is considered finished.                               */
static uint32_t longest_us = 0U;

void knock_analyzer_reset(void)
{
    knock_n    = 0U;
    longest_us = 0U;
}

bool knock_analyzer_add(const knock_event_t *event)
{
    bool accepted = false;

    if ((event != NULL) && (knock_n < CFG_KNOCK_MAX))
    {
        if (knock_n == 0U)
        {
            knock_us[0] = event->t_us;
            knock_n     = 1U;
            accepted    = true;
        }
        else
        {
            const uint32_t gap = (uint32_t)(event->t_us - knock_us[knock_n - 1U]);

            /* An interval longer than the limit means the user paused rather
             * than played a rhythm; the sequence stops growing.            */
            if (gap <= CFG_INTERVAL_MAX_US)
            {
                knock_us[knock_n] = event->t_us;
                knock_n++;
                accepted = true;

                if (gap > longest_us)
                {
                    longest_us = gap;
                }
            }
        }
    }

    return accepted;
}

uint8_t knock_analyzer_count(void)
{
    return knock_n;
}

uint32_t knock_analyzer_last_us(void)
{
    return (knock_n > 0U) ? knock_us[knock_n - 1U] : 0U;
}

uint32_t knock_analyzer_end_timeout_us(void)
{
    uint32_t timeout = CFG_SEQ_END_FIRST_US;

    if (longest_us > 0U)
    {
        timeout = (longest_us * CFG_SEQ_END_FACTOR_X10) / 10U;

        if (timeout < CFG_SEQ_END_MIN_US)
        {
            timeout = CFG_SEQ_END_MIN_US;
        }
        else if (timeout > CFG_SEQ_END_MAX_US)
        {
            timeout = CFG_SEQ_END_MAX_US;
        }
        else
        {
            /* inside the range */
        }
    }

    return timeout;
}

bool knock_analyzer_is_complete(uint32_t now_us)
{
    bool complete = false;

    if (knock_n > 0U)
    {
        const uint32_t silence = (uint32_t)(now_us - knock_us[knock_n - 1U]);

        complete = (silence >= knock_analyzer_end_timeout_us());
    }

    /* A full sequence needs no waiting: nothing more can be added. */
    if (knock_n >= CFG_KNOCK_MAX)
    {
        complete = true;
    }

    return complete;
}

uint16_t knock_analyzer_share_pct_x10(const knock_pattern_t *pattern, uint8_t index)
{
    uint16_t pct = 0U;

    if ((pattern != NULL) && (index < pattern->interval_count))
    {
        pct = (uint16_t)(pattern->share_x1000[index] / 1U);
    }

    return pct;
}

bool knock_analyzer_build(knock_pattern_t *pattern)
{
    bool ok = false;

    if ((pattern != NULL) && (knock_n >= CFG_KNOCK_MIN))
    {
        const uint8_t n_int = (uint8_t)(knock_n - 1U);
        uint32_t      interval[KNOCK_INTERVAL_MAX];
        uint32_t      total = 0U;
        uint8_t       i;

        ok = true;

        for (i = 0U; i < n_int; i++)
        {
            interval[i] = (uint32_t)(knock_us[i + 1U] - knock_us[i]);

            if (interval[i] > CFG_INTERVAL_MAX_US)
            {
                ok = false;
            }

            total += interval[i];
        }

        /* Guard against a division by zero. The dead time makes a zero total
         * impossible in practice, but the alternative to checking is a fault
         * at run time.                                                     */
        if (total == 0U)
        {
            ok = false;
        }

        if (ok)
        {
            pattern->knock_count    = knock_n;
            pattern->interval_count = n_int;

            for (i = 0U; i < n_int; i++)
            {
                /* Scale before dividing: the other order truncates to zero.
                 * Adding half the divisor rounds to nearest instead of down,
                 * which keeps the shares summing to very close to 1000.   */
                pattern->share_x1000[i] =
                    (uint16_t)(((interval[i] * (uint32_t)KNOCK_SHARE_FULL)
                                + (total / 2U)) / total);
            }
        }
    }

    return ok;
}

knock_result_t knock_analyzer_compare(const knock_pattern_t *candidate,
                                      const knock_pattern_t *reference,
                                      uint8_t               *fail_index)
{
    knock_result_t result = KNOCK_FAIL_INVALID;

    if ((candidate != NULL) && (reference != NULL))
    {
        if (candidate->knock_count != reference->knock_count)
        {
            /* Cheapest test, and the most useful message: "you knocked four
             * times, not five".                                           */
            result = KNOCK_FAIL_COUNT;
        }
        else
        {
            uint8_t i;

            result = KNOCK_MATCH;

            for (i = 0U; (i < reference->interval_count) && (result == KNOCK_MATCH); i++)
            {
                const uint32_t ref   = (uint32_t)reference->share_x1000[i];
                const uint32_t cand  = (uint32_t)candidate->share_x1000[i];
                const uint32_t limit = (ref * CFG_TOLERANCE_PCT) / 100U;
                const uint32_t diff  = (cand > ref) ? (cand - ref) : (ref - cand);

                if (diff > limit)
                {
                    result = KNOCK_FAIL_RHYTHM;

                    if (fail_index != NULL)
                    {
                        *fail_index = i;
                    }
                }
            }
        }
    }

    return result;
}

bool knock_analyzer_average(const knock_pattern_t *first,
                            const knock_pattern_t *second,
                            knock_pattern_t       *result)
{
    bool ok = false;

    if ((first != NULL) && (second != NULL) && (result != NULL)
        && (first->knock_count == second->knock_count))
    {
        uint8_t i;

        result->knock_count    = first->knock_count;
        result->interval_count = first->interval_count;

        for (i = 0U; i < first->interval_count; i++)
        {
            const uint32_t sum = (uint32_t)first->share_x1000[i]
                               + (uint32_t)second->share_x1000[i];

            result->share_x1000[i] = (uint16_t)(sum / 2U);
        }

        ok = true;
    }

    return ok;
}

uint16_t knock_analyzer_ratio_x100(const knock_pattern_t *pattern, uint8_t index)
{
    uint16_t ratio = 0U;

    if ((pattern != NULL) && (index < pattern->interval_count))
    {
        uint16_t smallest = pattern->share_x1000[0];
        uint8_t  i;

        for (i = 1U; i < pattern->interval_count; i++)
        {
            if (pattern->share_x1000[i] < smallest)
            {
                smallest = pattern->share_x1000[i];
            }
        }

        if (smallest > 0U)
        {
            ratio = (uint16_t)(((uint32_t)pattern->share_x1000[index] * 100U)
                               / (uint32_t)smallest);
        }
    }

    return ratio;
}
