/**
 * @file    knock_analyzer.h
 * @brief   Builds a sequence from knock events and compares rhythms.
 *
 * APPLICATION LAYER. The central idea of the project lives here.
 *
 * A pattern is stored as the SHARE each interval takes of the whole sequence,
 * not as absolute times:
 *
 *      knocks at  0, 300, 1200, 1500 ms
 *      intervals     300,  900,  300     total 1500
 *      shares       0.200, 0.600, 0.200
 *
 * The same rhythm performed twice as fast gives 150, 450, 150 with a total of
 * 750, and the shares are identical. A person cannot reproduce absolute
 * timings but reproduces relative rhythm well, which is what makes the lock
 * usable by a human instead of only by a machine.
 *
 * Why the total and not the shortest interval, which would be the obvious
 * choice: dividing by the shortest makes the whole vector depend on WHICH
 * interval happens to be smallest. Two intervals a few milliseconds apart can
 * swap places between attempts, and every number shifts at once even though
 * the rhythm barely changed. This was observed in testing: a stored
 * 1.00 : 2.48 : 1.10 came back as 1.39 : 3.74 : 1.00 because the anchor moved
 * to the last interval. The total changes smoothly and has no such tipping
 * point. It also puts every interval on one scale, so a percentage tolerance
 * means the same thing for a long interval as for a short one.
 *
 * A useful side effect: any drift of the 16 MHz HSI with temperature scales
 * every interval by the same factor, and the factor cancels in the division.
 * The lock therefore needs no temperature compensation of its clock.
 */

#ifndef KNOCK_ANALYZER_H
#define KNOCK_ANALYZER_H

#include <stdint.h>
#include <stdbool.h>
#include "knock_capture.h"
#include "app_config.h"

/** Intervals are one fewer than the knocks that produced them. */
#define KNOCK_INTERVAL_MAX  ((uint8_t)(CFG_KNOCK_MAX - 1U))

/** Shares are fixed point, scaled by 1000: 0.200 is stored as 200. */
#define KNOCK_SHARE_FULL    ((uint16_t)1000U)

/** @brief A normalised rhythm, independent of how fast it was performed. */
typedef struct
{
    uint8_t  knock_count;                       /**< knocks in the pattern */
    uint8_t  interval_count;                    /**< knock_count - 1       */
    uint16_t share_x1000[KNOCK_INTERVAL_MAX];   /**< shares, summing ~1000 */
} knock_pattern_t;

/** Why a comparison failed, for the audit log and the display. */
typedef enum
{
    KNOCK_MATCH        = 0,
    KNOCK_FAIL_COUNT   = 1,   /**< wrong number of knocks          */
    KNOCK_FAIL_RHYTHM  = 2,   /**< right count, an interval is off */
    KNOCK_FAIL_INVALID = 3    /**< sequence unusable               */
} knock_result_t;

/** @brief Discard the sequence being collected. */
void knock_analyzer_reset(void);

/**
 * @brief Add one detected knock to the current sequence.
 * @return false if the sequence is already full or the gap was too long.
 */
bool knock_analyzer_add(const knock_event_t *event);

/** @brief Knocks collected so far. */
uint8_t knock_analyzer_count(void);

/** @brief Timestamp of the most recent knock, for gap timing. */
uint32_t knock_analyzer_last_us(void);

/** @brief True once the silence after the last knock ends the sequence. */
bool knock_analyzer_is_complete(uint32_t now_us);

/**
 * @brief Silence that currently marks the end of the sequence.
 *
 * Scales with the rhythm being played, so a slow pattern is not cut short.
 * Exposed for the display: the user can be shown how long the system will
 * still wait.
 */
uint32_t knock_analyzer_end_timeout_us(void);

/**
 * @brief One interval's share, in tenths of a percent.
 *
 * This is the number the comparison actually uses. The ratio form below is
 * easier to read but can hide a large share difference behind two similar
 * looking ratios, so failure messages quote shares.
 */
uint16_t knock_analyzer_share_pct_x10(const knock_pattern_t *pattern, uint8_t index);

/**
 * @brief Normalise the collected sequence into a pattern.
 * @return false if there were too few knocks or an interval was out of range.
 */
bool knock_analyzer_build(knock_pattern_t *pattern);

/**
 * @brief Compare two patterns within CFG_TOLERANCE_PCT of each share.
 * @param fail_index  set to the first interval that differs, when relevant.
 */
knock_result_t knock_analyzer_compare(const knock_pattern_t *candidate,
                                      const knock_pattern_t *reference,
                                      uint8_t               *fail_index);

/**
 * @brief Average two matching patterns into one.
 *
 * Enrollment asks for the rhythm twice. Storing the mean of the two attempts
 * centres the pattern between them, so later attempts have tolerance on both
 * sides instead of being measured against one lucky performance.
 */
bool knock_analyzer_average(const knock_pattern_t *first,
                            const knock_pattern_t *second,
                            knock_pattern_t       *result);

/**
 * @brief Human-readable form of one interval: its ratio to the shortest one.
 *
 * Shares are what the comparison uses, but "1.00 : 3.00 : 1.00" is what a
 * person can read off a display. Presentation only; nothing decides on it.
 */
uint16_t knock_analyzer_ratio_x100(const knock_pattern_t *pattern, uint8_t index);

#endif /* KNOCK_ANALYZER_H */
