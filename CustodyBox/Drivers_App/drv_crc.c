/**
 * @file    drv_crc.c
 * @brief   Register-level CRC driver (RM0383 section 4).
 */

#include "drv_crc.h"
#include "stm32f4xx.h"
#include <stddef.h>

void drv_crc_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_CRCEN;
}

uint32_t drv_crc_compute(const uint32_t *words, uint16_t count)
{
    uint16_t i;

    /* RESET reloads DR with 0xFFFFFFFF, so each computation starts clean
     * instead of continuing from the previous one.                     */
    CRC->CR = CRC_CR_RESET;

    if (words != NULL)
    {
        for (i = 0U; i < count; i++)
        {
            CRC->DR = words[i];   /* each write folds one word into DR */
        }
    }

    return CRC->DR;
}
