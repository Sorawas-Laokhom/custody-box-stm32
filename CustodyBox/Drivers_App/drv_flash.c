/**
 * @file    drv_flash.c
 * @brief   Register-level flash erase/program (RM0383 section 3.6).
 *
 * Sequence for every operation:
 *   1. wait until BSY = 0
 *   2. clear stale error flags (they are sticky and would fail the check)
 *   3. unlock FLASH_CR with the two-key sequence
 *   4. set the operation bits, start it, wait for BSY = 0
 *   5. clear the operation bits and lock FLASH_CR again
 *
 * PSIZE = x32 is the parallelism allowed for 2.7-3.6 V supply; the Nucleo
 * runs at 3.3 V.
 */

#include "drv_flash.h"
#include "stm32f4xx.h"
#include <stddef.h>

#define FLASH_KEY1          ((uint32_t)0x45670123U)
#define FLASH_KEY2          ((uint32_t)0xCDEF89ABU)

/* FLASH_SR error bits, written out from RM0383 section 3.8.4 instead of
 * taken from the CMSIS header: header versions disagree on the names
 * (bit 1 is OPERR in newer headers and SOP in older ones), and the bit
 * positions are what the hardware actually checks.                     */
#define SR_OPERR            ((uint32_t)1U << 1)   /* operation error          */
#define SR_WRPERR           ((uint32_t)1U << 4)   /* write protection error   */
#define SR_PGAERR           ((uint32_t)1U << 5)   /* alignment error          */
#define SR_PGPERR           ((uint32_t)1U << 6)   /* parallelism error        */
#define SR_PGSERR           ((uint32_t)1U << 7)   /* sequence error           */
#define SR_RDERR            ((uint32_t)1U << 8)   /* read protection error    */

#define FLASH_ERR_MASK      (SR_OPERR | SR_WRPERR | SR_PGAERR \
                             | SR_PGPERR | SR_PGSERR | SR_RDERR)

#define FLASH_SECTOR_COUNT  ((uint8_t)8U)

static void wait_not_busy(void)
{
    while ((FLASH->SR & FLASH_SR_BSY) != 0U)
    {
        /* bounded by the operation time in the datasheet */
    }
}

static void unlock(void)
{
    if ((FLASH->CR & FLASH_CR_LOCK) != 0U)
    {
        /* Any other write, or the wrong order, locks FLASH_CR until the
         * next reset: this is the protection against runaway code.     */
        FLASH->KEYR = FLASH_KEY1;
        FLASH->KEYR = FLASH_KEY2;
    }
}

static void lock(void)
{
    FLASH->CR |= FLASH_CR_LOCK;
}

/** @brief Error flags are write-1-to-clear. */
static void clear_errors(void)
{
    FLASH->SR = FLASH_ERR_MASK | FLASH_SR_EOP;
}

/**
 * @brief Drop anything the data cache still holds for the changed area.
 * Without this, a read right after an erase can return the OLD contents.
 */
static void flush_data_cache(void)
{
    if ((FLASH->ACR & FLASH_ACR_DCEN) != 0U)
    {
        FLASH->ACR &= ~FLASH_ACR_DCEN;
        FLASH->ACR |= FLASH_ACR_DCRST;
        FLASH->ACR &= ~FLASH_ACR_DCRST;
        FLASH->ACR |= FLASH_ACR_DCEN;
    }
}

bool drv_flash_erase_sector(uint8_t sector)
{
    bool ok = false;

    if (sector < FLASH_SECTOR_COUNT)
    {
        wait_not_busy();
        clear_errors();
        unlock();

        FLASH->CR &= ~(FLASH_CR_PSIZE | FLASH_CR_SNB | FLASH_CR_PG);
        FLASH->CR |= FLASH_CR_PSIZE_1                          /* x32 */
                   | FLASH_CR_SER
                   | ((uint32_t)sector << FLASH_CR_SNB_Pos);
        FLASH->CR |= FLASH_CR_STRT;

        wait_not_busy();   /* the CPU is stalled for most of this anyway */

        FLASH->CR &= ~(FLASH_CR_SER | FLASH_CR_SNB);
        ok = ((FLASH->SR & FLASH_ERR_MASK) == 0U);
        lock();
        flush_data_cache();
    }

    return ok;
}

bool drv_flash_program(uint32_t address, const uint32_t *words, uint16_t count)
{
    bool     ok = true;
    uint16_t i;

    if ((words == NULL) || ((address & 3U) != 0U))
    {
        return false;
    }

    wait_not_busy();
    clear_errors();
    unlock();

    FLASH->CR &= ~(FLASH_CR_PSIZE | FLASH_CR_SER);
    FLASH->CR |= FLASH_CR_PSIZE_1 | FLASH_CR_PG;

    for (i = 0U; (i < count) && ok; i++)
    {
        volatile uint32_t *dst = (volatile uint32_t *)(address + ((uint32_t)i * 4U));

        *dst = words[i];          /* with PG set, a write IS the program op */
        wait_not_busy();

        ok = ((FLASH->SR & FLASH_ERR_MASK) == 0U);
    }

    FLASH->CR &= ~FLASH_CR_PG;
    lock();
    flush_data_cache();

    /* Verify: a flag-free program can still fail to hold (worn cell,
     * area not erased first). Only the read-back proves the data.      */
    for (i = 0U; (i < count) && ok; i++)
    {
        const volatile uint32_t *src =
            (const volatile uint32_t *)(address + ((uint32_t)i * 4U));

        ok = (*src == words[i]);
    }

    return ok;
}
