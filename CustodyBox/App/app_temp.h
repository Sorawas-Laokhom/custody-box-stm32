/**
 * @file    app_temp.h
 * @brief   Box temperature from the shield's NTC thermistor (PA0, ADC1_IN0).
 *
 * APPLICATION LAYER. The driver only delivers raw ADC counts; turning counts
 * into degrees depends on the circuit (divider resistor, thermistor model),
 * which is knowledge about the board, not about the ADC.
 *
 * The NTC is sampled with the other channels by the same TIM2/DMA scan, so
 * reading temperature costs no extra interrupt and no polling.
 */

#ifndef APP_TEMP_H
#define APP_TEMP_H

#include <stdint.h>
#include <stdbool.h>
#include "drv_adc.h"

/** @brief Reset the filter. */
void app_temp_init(void);

/** @brief Feed one ADC block (every 8 ms). Averages and filters the NTC. */
void app_temp_process_block(const drv_adc_block_t *block);

/**
 * @brief Current temperature in tenths of a degree C.
 * @return false while no reading exists yet, or when the reading is outside
 *         the table: an open or shorted sensor must not be mistaken for a
 *         real temperature, or a broken wire would look like an excursion.
 */
bool app_temp_get(int16_t *t_dC);

/** @brief Filtered raw ADC value, for calibration printouts. */
uint16_t app_temp_raw(void);

#endif /* APP_TEMP_H */
