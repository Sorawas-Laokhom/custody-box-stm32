/**
 * @file    drv_adc.h
 * @brief   ADC1 driver: TIM2-triggered, DMA fed, block delivered.
 *
 * The course forbids polling, but the deeper reason for this design is timing.
 * A knock peak has to be timestamped accurately, which means samples must
 * arrive at an exactly constant rate. Software-triggered conversions inherit
 * every jitter of the main loop, so TIM2 triggers the ADC in hardware at
 * 2 kHz and DMA moves the results without CPU involvement.
 *
 * Four channels are scanned per trigger:
 *   sequence 1 = ADC1_IN10 (PC0) : piezo knock sensor
 *   sequence 2 = ADC1_IN4  (PA4) : potentiometer, threshold strictness
 *   sequence 3 = ADC1_IN1  (PA1) : LDR, tamper detection inside the box
 *   sequence 4 = ADC1_IN0  (PA0) : NTC thermistor on the shield
 *
 * Total conversion time is 4 x 61.5 us = 246 us, still inside the 500 us
 * trigger period, so the extra channels cost no sample rate.
 *
 * Samples are handed to the Application in blocks, not one at a time. At
 * 2 kHz a per-sample callback would fire every 500 us; instead the DMA fills
 * half of a circular buffer (16 sample sets = 8 ms) and raises one interrupt.
 */

#ifndef DRV_ADC_H
#define DRV_ADC_H

#include <stdint.h>
#include <stdbool.h>

/** Sampling period of one sample set, in microseconds (2 kHz). */
#define DRV_ADC_PERIOD_US   ((uint32_t)500U)

/** Channels converted per trigger. Also the stride of the sample array. */
#define DRV_ADC_CHANNELS    ((uint16_t)4U)

/** Sample sets delivered in one block (half of the circular buffer). */
#define DRV_ADC_BLOCK_SETS  ((uint16_t)16U)

/** Index of each channel inside one sample set. */
#define DRV_ADC_IDX_PIEZO   ((uint16_t)0U)
#define DRV_ADC_IDX_POT     ((uint16_t)1U)
#define DRV_ADC_IDX_LIGHT   ((uint16_t)2U)
#define DRV_ADC_IDX_TEMP    ((uint16_t)3U)

/**
 * @brief One half-buffer handed over to the Application.
 *
 * samples is interleaved: [piezo0, pot0, light0, temp0, piezo1, ...].
 * The value of sample set n on channel c is
 * samples[(n * DRV_ADC_CHANNELS) + c].
 */
typedef struct
{
    const uint16_t *samples;      /**< interleaved sample sets             */
    uint16_t        set_count;    /**< number of sample sets in the block   */
    uint32_t        t_first_us;   /**< timestamp of sample set 0, in us     */
} drv_adc_block_t;

/**
 * @brief Configure GPIO analog pins, ADC1, DMA2 and TIM2, then start sampling.
 * @note  drv_timer_init() must have been called first: blocks are timestamped
 *        from the TIM5 timebase.
 */
void drv_adc_init(void);

/**
 * @brief Collect the next completed block, if one is ready.
 * @param block  filled in only when the function returns true.
 * @return true when a block was available.
 *
 * Must be called more often than once every 8 ms. If the main loop is late,
 * DMA overwrites the half still being read; see drv_adc_take_overrun().
 */
bool drv_adc_get_block(drv_adc_block_t *block);

/**
 * @brief Most recent potentiometer reading (0..4095).
 * @note  Updated once per block. Sets the strictness of the knock threshold.
 */
uint16_t drv_adc_get_pot(void);

/**
 * @brief Most recent light reading (0..4095).
 * @note  Updated once per block. Slow-moving value, used for the tamper
 *        baseline. Fast light transients are found by scanning the block
 *        itself, not by reading this.
 */
uint16_t drv_adc_get_light(void);

/**
 * @brief Read and clear the overrun flag.
 * @return true if at least one block was lost since the last call.
 */
bool drv_adc_take_overrun(void);

#endif /* DRV_ADC_H */
