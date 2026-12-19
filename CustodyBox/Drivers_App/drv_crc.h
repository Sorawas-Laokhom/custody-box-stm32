/**
 * @file    drv_crc.h
 * @brief   Hardware CRC unit (CRC-32, polynomial 0x04C11DB7).
 *
 * CRC = Cyclic Redundancy Check: a 32-bit fingerprint of a block of data.
 * Change any bit of the data and the fingerprint changes. Stored next to the
 * data, it tells on the next read whether the data is still what was
 * written (a power cut during programming, a worn cell, blank flash).
 *
 * The STM32 computes it in hardware, one 32-bit word per write to CRC->DR,
 * in 4 AHB clock cycles, so the CPU does not run the polynomial division.
 */

#ifndef DRV_CRC_H
#define DRV_CRC_H

#include <stdint.h>

/** @brief Enable the CRC peripheral clock. */
void drv_crc_init(void);

/** @brief CRC-32 of count words, starting from the reset value 0xFFFFFFFF. */
uint32_t drv_crc_compute(const uint32_t *words, uint16_t count);

#endif /* DRV_CRC_H */
