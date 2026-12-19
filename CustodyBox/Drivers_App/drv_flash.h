/**
 * @file    drv_flash.h
 * @brief   Internal flash: sector erase and 32-bit word programming.
 *
 * Flash is not RAM. Programming can only turn bits from 1 to 0; the only way
 * back to 1 is erasing a whole sector. So data is never "overwritten": a new
 * copy is appended into blank space, and a sector is erased only when it is
 * full. See pattern_store.c for how the Application uses this.
 *
 * WHY SECTOR 7
 * The F411RE has 512 KB in 8 sectors. Code starts at sector 0 and grows
 * upward (this firmware uses under 32 KB). Sector 7, the last 128 KB at
 * 0x08060000, is as far from the code as possible. ST-Link programming only
 * erases the sectors the new image occupies, so sector 7 itself survives
 * re-flashing; pattern_store deliberately clears it on the first start of
 * a new image (see pattern_store.h).
 *
 * CPU STALL
 * While flash is busy, any instruction fetch from flash waits. Programming
 * a word takes ~16 us, harmless. Erasing a 128 KB sector takes 1-2 s, during
 * which the whole CPU is frozen, ISRs included. The caller must stretch the
 * watchdog first; drv_flash_erase_sector() cannot do it for itself because
 * it cannot run at all while the erase is in progress.
 */

#ifndef DRV_FLASH_H
#define DRV_FLASH_H

#include <stdint.h>
#include <stdbool.h>

/** Sector used for data storage and its address range. */
#define DRV_FLASH_DATA_SECTOR   ((uint8_t)7U)
#define DRV_FLASH_DATA_BASE     ((uint32_t)0x08060000U)
#define DRV_FLASH_DATA_SIZE     ((uint32_t)0x00020000U)   /* 128 KB */

/**
 * @brief Erase one sector (all bytes become 0xFF). Blocks for 1-2 s.
 * @return true on success, false on a flash error flag.
 */
bool drv_flash_erase_sector(uint8_t sector);

/**
 * @brief Program consecutive 32-bit words, then read them back to verify.
 * @param address  word aligned, inside flash, and currently erased.
 * @return true only if every word reads back exactly as written.
 */
bool drv_flash_program(uint32_t address, const uint32_t *words, uint16_t count);

#endif /* DRV_FLASH_H */
