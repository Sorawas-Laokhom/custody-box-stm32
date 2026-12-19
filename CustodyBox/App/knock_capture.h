/**
 * @file    knock_capture.h
 * @brief   Turns a stream of ADC samples into timestamped knock events.
 *
 * APPLICATION LAYER. Knows nothing about registers; it consumes the blocks
 * that drv_adc produces and emits events the FSM can act on.
 *
 * Three jobs, in order:
 *   1. learn the noise floor of the room and derive a threshold from it
 *   2. find the peak of each impact
 *   3. suppress the ringing that follows an impact, so one knock is one event
 */

#ifndef KNOCK_CAPTURE_H
#define KNOCK_CAPTURE_H

#include <stdint.h>
#include <stdbool.h>
#include "drv_adc.h"

/** One detected knock. */
typedef struct
{
    uint32_t t_us;        /**< timestamp of the peak sample                */
    uint16_t amplitude;   /**< peak deviation from the resting level       */
} knock_event_t;

/** @brief Reset statistics and detector state. Call once at start-up. */
void knock_capture_init(void);

/**
 * @brief Feed one ADC block through the detector.
 * @param block  a block obtained from drv_adc_get_block().
 *
 * Runs in the main loop, not in an interrupt: it may take as long as it
 * needs without disturbing the sampling, which hardware keeps doing.
 */
void knock_capture_process(const drv_adc_block_t *block);

/**
 * @brief Pop the oldest detected knock.
 * @return true when an event was waiting.
 */
bool knock_capture_pop(knock_event_t *event);

/** @brief Current detection threshold, for display and for the audit log. */
uint16_t knock_capture_threshold(void);

/** @brief Learned mean of the noise floor. */
uint16_t knock_capture_noise_mean(void);

/** @brief Pot sensitivity multiplier in tenths (10 = 1.0x .. 40 = 4.0x). */
uint16_t knock_capture_sensitivity_x10(void);

/** @brief Learned standard deviation of the noise floor. */
uint16_t knock_capture_noise_sigma(void);

/** @brief Worst deviation seen while the room was quiet.
 *  Exposed because the threshold is derived from it, and because seeing it
 *  next to sigma is what reveals how non-Gaussian the noise really is.    */
uint16_t knock_capture_noise_peak(void);

#endif /* KNOCK_CAPTURE_H */
