/**
 * @file    drv_i2c.h
 * @brief   I2C1 master on PB8 (SCL) / PB9 (SDA), 400 kHz fast mode.
 *
 * The bus serves the OLED (0x3C). Other devices on the shield's I2C socket
 * could share it, because each answers only to its own address.
 *
 * Transfers are blocking, but every wait is bounded by a timeout, and the
 * callers are designed never to send more than a few milliseconds at once.
 * A blocking call with a known upper bound is easier to reason about than an
 * interrupt-driven state machine, as long as the bound stays below the 8 ms
 * the main loop has before the next ADC block must be collected.
 *
 * All I2C traffic happens in the main loop. Nothing here may be called from
 * an interrupt: two contexts driving one bus would corrupt both transfers.
 */

#ifndef DRV_I2C_H
#define DRV_I2C_H

#include <stdint.h>
#include <stdbool.h>

typedef enum
{
    DRV_I2C_OK      = 0,
    DRV_I2C_NACK    = 1,   /**< no device answered at that address  */
    DRV_I2C_TIMEOUT = 2,   /**< bus stuck or device holding SCL     */
    DRV_I2C_BUSY    = 3,   /**< bus did not become free             */
    DRV_I2C_PARAM   = 4    /**< invalid length or pointer           */
} drv_i2c_status_t;

/** @brief Recover a stuck bus if needed, then configure I2C1. */
void drv_i2c_init(void);

/** @brief True if a device acknowledges its address. */
bool drv_i2c_probe(uint8_t addr7);

/**
 * @brief Write one prefix byte followed by a payload, in one transaction.
 *
 * Many devices expect a control or register byte in front of the data. The
 * OLED needs 0x00 before commands and 0x40 before pixels; sending the prefix
 * separately here avoids copying 128 bytes of framebuffer into a temporary
 * array just to put one byte in front of them.
 */
drv_i2c_status_t drv_i2c_write_prefixed(uint8_t addr7, uint8_t prefix,
                                        const uint8_t *data, uint16_t len);

/** @brief Plain write of len bytes. */
drv_i2c_status_t drv_i2c_write(uint8_t addr7, const uint8_t *data, uint16_t len);

/** @brief Read len bytes (1 or more). */
drv_i2c_status_t drv_i2c_read(uint8_t addr7, uint8_t *data, uint16_t len);

#endif /* DRV_I2C_H */
